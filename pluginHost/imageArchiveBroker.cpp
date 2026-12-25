#include "imageArchiveBroker.hpp"
#include "archiveCodec.hpp"
#include "approvedWcxBackend.hpp"
#include "pipeChannel.hpp"
#include "UniqueLibs/qtArchivePassword.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#include <QLocalServer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>
#include <map>
#include <list>
#include <QSet>
#include <atomic>
#include <algorithm>
#include <future>
#include <mutex>
#include <thread>
#include <cstring>
#include <QScopeGuard>
namespace hc::plugins
{
using namespace storage;
namespace
{
constexpr std::size_t MaximumSessions = 16, MaximumResources = 32;

// A listing or page stream between two requests of the viewer.
struct ArchiveResource
{
    std::mutex use_;
    std::unique_ptr<ImageArchiveCatalog> listing_;
    std::unique_ptr<IArchiveReadSession> stream_;
    std::uint32_t last_ = 0;
    // How long it stays without a request of the viewer.
    std::chrono::seconds idle_ = std::chrono::minutes(2);
    // Set once the viewer has confirmed the reply; guarded by the epoch mutex.
    std::chrono::steady_clock::time_point expiry_ = std::chrono::steady_clock::time_point::max();
};

// Everything opened between two Clear calls. Its last user closes the workers, so
// clearing never waits for them and never reaches what was opened afterwards.
struct ArchiveEpoch
{
    std::stop_source stop_;
    std::mutex mutex_;
    std::map<ImageArchiveKind, std::shared_ptr<IArchiveBackend>> backends_;
    std::map<QString, std::shared_ptr<ArchiveResource>> resources_;

    ~ArchiveEpoch()
    {
        resources_.clear();
        for (const auto &[Kind, Backend] : backends_) CloseApprovedWcxBackend(Backend);
    }
    std::shared_ptr<IArchiveBackend> Backend(ImageArchiveKind Kind)
    {
        std::lock_guard Lock(mutex_);
        auto &Value = backends_[Kind];
        if (!Value) Value = MakeBuiltinImageArchiveBackend(Kind, PromptArchivePassword);
        return Value;
    }
    QString Insert(std::shared_ptr<ArchiveResource> Resource)
    {
        const auto Id = QUuid::createUuid().toString(QUuid::Id128);
        std::lock_guard Lock(mutex_);
        if (resources_.size() >= MaximumResources) return {};
        resources_.emplace(Id, std::move(Resource));
        return Id;
    }
    std::shared_ptr<ArchiveResource> Find(const QString &Id)
    {
        std::lock_guard Lock(mutex_);
        const auto At = resources_.find(Id);
        return At == resources_.end() ? nullptr : At->second;
    }
    void Confirm(const QString &Id)
    {
        std::lock_guard Lock(mutex_);
        if (const auto At = resources_.find(Id); At != resources_.end())
            At->second->expiry_ = std::chrono::steady_clock::now() + At->second->idle_;
    }
    // The returned value releases the worker's side outside the lock.
    std::shared_ptr<ArchiveResource> Take(const QString &Id)
    {
        std::lock_guard Lock(mutex_);
        const auto At = resources_.find(Id);
        if (At == resources_.end()) return {};
        auto Value = std::move(At->second);
        resources_.erase(At);
        return Value;
    }
    std::vector<std::shared_ptr<ArchiveResource>> Expired()
    {
        std::vector<std::shared_ptr<ArchiveResource>> Out;
        const auto Now = std::chrono::steady_clock::now();
        std::lock_guard Lock(mutex_);
        for (auto At = resources_.begin(); At != resources_.end();)
            if (At->second->expiry_ < Now)
            {
                Out.push_back(std::move(At->second));
                At = resources_.erase(At);
            }
            else
                ++At;
        return Out;
    }
};

// Keeps the access control of QLocalServer but hands over the pipe itself: a
// connection is then served by its own thread for as long as the viewer keeps it.
class PipeServer final : public QLocalServer
{
  public:
    std::function<void(HANDLE)> accepted_;

  protected:
    void incomingConnection(quintptr Pipe) override { accepted_(reinterpret_cast<HANDLE>(Pipe)); }
};

// Page bytes pass through one read-only section per connection instead of being
// copied through the pipe. Only the verified client receives a handle to it.
class SharedPayload final
{
  public:
    ~SharedPayload()
    {
        if (view_) UnmapViewOfFile(view_);
    }
    QString Offer(std::uint32_t Client)
    {
        if (view_) return {};
        WinHandle Section(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(ImageArchivePayload), nullptr));
        if (!Section.Valid()) return {};
        client_ = WinHandle(OpenProcess(PROCESS_DUP_HANDLE, FALSE, Client));
        if (!client_.Valid() || !DuplicateHandle(GetCurrentProcess(), Section.Get(), client_.Get(), &remote_, FILE_MAP_READ, FALSE, 0)) return {};
        view_ = static_cast<char *>(MapViewOfFile(Section.Get(), FILE_MAP_WRITE, 0, 0, ImageArchivePayload));
        if (!view_) Withdraw();
        return remote_ ? QString::number(reinterpret_cast<quintptr>(remote_)) : QString();
    }
    void Withdraw()
    {
        if (remote_) DuplicateHandle(client_.Get(), std::exchange(remote_, nullptr), nullptr, nullptr, 0, FALSE, DUPLICATE_CLOSE_SOURCE);
    }
    void Confirm()
    {
        remote_ = nullptr;
        ready_ = view_ != nullptr;
        client_.Reset();
    }
    bool Put(const QByteArray &Bytes)
    {
        // Small replies are cheaper in the same packet as their description.
        if (!ready_ || Bytes.size() < 64 * 1024) return false;
        std::memcpy(view_, Bytes.constData(), std::size_t(Bytes.size()));
        return true;
    }

  private:
    WinHandle client_;
    HANDLE remote_ = nullptr;
    char *view_ = nullptr;
    bool ready_ = false;
};
} // namespace

struct ImageArchiveBroker::State
{
    QString address_ = QStringLiteral("hc-image-") + QUuid::createUuid().toString(QUuid::Id128),
            token_ = QUuid::createUuid().toString(QUuid::Id128);
    std::mutex mutex_;
    QSet<QString> roots_, files_;
    // Paths already resolved to an allowed file. On a server each resolution takes several round trips.
    QSet<QString> resolved_;
    std::shared_ptr<ArchiveEpoch> epoch_ = std::make_shared<ArchiveEpoch>();
    std::vector<std::shared_ptr<ArchiveEpoch>> retired_;
    std::list<std::pair<HANDLE, std::stop_source>> active_;
    std::atomic<std::uint32_t> client_{0};
    std::jthread worker_;

    bool allowed(const QString &Path)
    {
        {
            std::lock_guard Lock(mutex_);
            if (resolved_.contains(Path)) return true;
        }
        const QFileInfo File(Path);
        const auto Canonical = File.canonicalFilePath();
        if (Canonical.isEmpty() || !File.isFile())
            return false;
        std::lock_guard Lock(mutex_);
        if (!files_.contains(Canonical.toCaseFolded()) &&
            !roots_.contains(QFileInfo(Canonical).absolutePath().toCaseFolded()))
            return false;
        resolved_.insert(Path);
        return true;
    }
    bool trusted(HANDLE Pipe) const
    {
        ULONG Pid = 0;
        const auto Client = client_.load();
        return Client && GetNamedPipeClientProcessId(Pipe, &Pid) && Pid == Client;
    }
    void run(std::stop_token Stop, std::promise<bool> Started);
    void cancelAbandoned();
    void serve(std::stop_token Stop, HANDLE Pipe);
    bool answer(std::stop_token Stop, ImageArchivePipe &Pipe, SharedPayload &Payload, const QJsonObject &Request, OperationContext Context);
};

namespace
{
class ExtractedPage final : public IArchiveReadSession
{
public:
    Result<Unit> Open(IArchiveBackend &Backend, const QString &Path, const ArchiveHeader &Header, OperationContext Context)
    {
        if (Header.directory_ || Header.size_ > std::uint64_t(INT64_MAX))
            return Error{ErrorCategory::InvalidRequest, "image-archive-entry"};
        if (Context.workload_.IsAutomatic() && Header.size_ > Context.workload_.automaticFileBytes_)
            return Error{ErrorCategory::BudgetExceeded, "image-archive-preview-size"};
        if (!temporary_.isValid()) return Error{ErrorCategory::Unavailable, "image-archive-stage-directory"};
        const auto Output = temporary_.filePath("entry.bin");
        auto Extracted = Backend.Extract(Path.toStdString(), Header, Output.toStdString(), Context);
        if (!Extracted.HasValue()) return Extracted.Failure();
        file_.setFileName(Output);
        if (!file_.open(QIODevice::ReadOnly) || std::uint64_t(file_.size()) != Header.size_)
            return Error{ErrorCategory::Unavailable, "image-archive-stage-size"};
        return Unit{};
    }

    Result<ReadChunk> Read(std::uint32_t Ordinal, std::size_t Count, OperationContext Context) override
    {
        if (auto Stop = Context.Check({"image-archive"})) return *Stop;
        if (Ordinal != 0) return Error{ErrorCategory::InvalidRequest, "image-archive-ordinal"};
        ReadChunk Chunk;
        Chunk.bytes_.resize(Count);
        const auto Read = file_.read(reinterpret_cast<char *>(Chunk.bytes_.data()), qint64(Count));
        if (Read < 0) return Error{ErrorCategory::Unavailable, "image-archive-stage-read"};
        Chunk.bytes_.resize(std::size_t(Read));
        Chunk.eof_ = file_.atEnd();
        return Chunk;
    }

private:
    QTemporaryDir temporary_;
    QFile file_;
};
} // namespace

void ImageArchiveBroker::State::run(std::stop_token Stop, std::promise<bool> Started)
{
    struct Session
    {
        std::jthread thread_;
        std::shared_ptr<std::atomic_bool> done_ = std::make_shared<std::atomic_bool>(false);
    };
    std::list<Session> Sessions;
    PipeServer Server;
    Server.setSocketOptions(QLocalServer::UserAccessOption);
    Server.accepted_ = [&](HANDLE Pipe) {
        auto &Value = Sessions.emplace_back();
        Value.thread_ = std::jthread([this, Pipe, Done = Value.done_](std::stop_token Ended) {
            serve(Ended, Pipe);
            *Done = true;
        });
    };
    const bool Listening = Server.listen(address_);
    Started.set_value(Listening);
    if (!Listening)
        return;
    while (!Stop.stop_requested())
    {
        decltype(retired_) Retired;
        std::shared_ptr<ArchiveEpoch> Epoch;
        bool Busy = false;
        {
            std::lock_guard Lock(mutex_);
            Retired.swap(retired_);
            Epoch = epoch_;
            Busy = !active_.empty();
        }
        Retired.clear();
        Epoch->Expired();
        Epoch.reset();
        cancelAbandoned();
        std::erase_if(Sessions, [](const Session &Item) { return Item.done_->load(); });
        // Further viewers wait at the pipe until a connection ends.
        if (Sessions.size() < MaximumSessions) Server.waitForNewConnection(Busy ? 25 : 50);
        else std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    Server.close();
    for (auto &Item : Sessions) Item.thread_.request_stop();
    Sessions.clear();
    decltype(retired_) Retired;
    {
        std::lock_guard Lock(mutex_);
        Retired.swap(retired_);
        Retired.push_back(std::exchange(epoch_, std::make_shared<ArchiveEpoch>()));
    }
}

// A viewer that ends or gives up a request closes its connection.
void ImageArchiveBroker::State::cancelAbandoned()
{
    std::vector<std::stop_source> Abandoned;
    {
        std::lock_guard Lock(mutex_);
        for (const auto &[Pipe, Operation] : active_)
            if (!PeekNamedPipe(Pipe, nullptr, 0, nullptr, nullptr, nullptr)) Abandoned.push_back(Operation);
    }
    for (auto &Operation : Abandoned) Operation.request_stop();
}

void ImageArchiveBroker::State::serve(std::stop_token Stop, HANDLE Raw)
{
    ImageArchivePipe Pipe(Raw);
    SharedPayload Payload;
    while (trusted(Raw))
    {
        OperationContext Idle;
        Idle.stopToken_ = Stop;
        Idle.deadline_ = std::chrono::steady_clock::now() + std::chrono::minutes(1);
        char Prefix[4];
        if (!Pipe.Read(Prefix, sizeof(Prefix), Idle).HasValue() || !trusted(Raw)) return;
        OperationContext Context;
        Context.stopToken_ = Stop;
        Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        Context.passwordPrompt_ = PromptArchivePassword;
        const auto Size = qFromLittleEndian<quint32>(Prefix);
        if (Size > 64 * 1024) return;
        QByteArray Body(qsizetype(Size), Qt::Uninitialized);
        if (!Pipe.Read(Body.data(), Size, Context).HasValue()) return;
        const auto Document = QJsonDocument::fromJson(Body);
        if (!Document.isObject()) return;
        const auto Request = Document.object();
        if (Request["token"].toString() != token_) return;
        if (Request["automatic"].toBool()) ConfigureImagePreviewRead(Context);
        const auto Front = Request.contains("front") ? WireUnsigned(Request["front"]) : Result<std::uint64_t>(std::uint64_t(0));
        if (!Front.HasValue()) return;
        // The viewer may ask for less than the policy of this program, never name a folder.
        if (Front.Value() || Request["private"].toBool())
            Context.contentCache_ = ContentCachePolicy{{}, 0, false, Request["private"].toBool(), Front.Value()};
        if (!answer(Stop, Pipe, Payload, Request, std::move(Context))) return;
    }
}

bool ImageArchiveBroker::State::answer(std::stop_token Stop, ImageArchivePipe &Pipe, SharedPayload &Payload,
                                       const QJsonObject &Request, OperationContext C)
{
    std::shared_ptr<ArchiveEpoch> Epoch;
    std::stop_source Operation;
    std::list<std::pair<HANDLE, std::stop_source>>::iterator Active;
    {
        std::lock_guard Lock(mutex_);
        Epoch = epoch_;
        Active = active_.emplace(active_.end(), Pipe.Handle(), Operation);
    }
    const auto Idle = qScopeGuard([&] {
        std::lock_guard Lock(mutex_);
        active_.erase(Active);
    });
    const std::stop_callback Closing(Stop, [&] { Operation.request_stop(); });
    const std::stop_callback Cleared(Epoch->stop_.get_token(), [&] { Operation.request_stop(); });
    C.stopToken_ = Operation.get_token();

    // A finished stream closes its worker's side after the reply, not before it.
    std::shared_ptr<ArchiveResource> Value;
    QJsonObject Reply;
    QByteArray Bytes;
    QString Resource;
    bool Shares = false;
    // A reply that the viewer never confirmed leaves nothing behind.
    auto Rollback = qScopeGuard([&] {
        if (!Resource.isEmpty()) Epoch->Take(Resource);
        if (Shares) Payload.Withdraw();
    });
    const auto Fail = [&](const Error &E) {
        Reply = {{"error", QString::fromStdString(E.code_)}, {"category", int(E.category_)}, {"retryable", E.retryable_}};
    };
    const auto Denied = [&] { Reply = {{"error", "image-archive-source-denied"}}; };
    const auto Add = [&](const std::shared_ptr<ArchiveResource> &Opened) {
        Resource = Epoch->Insert(Opened);
        if (Resource.isEmpty()) Denied();
        else Reply["id"] = Resource;
    };
    const auto Op = Request["op"].toString(), Id = Request["id"].toString(), Path = Request["path"].toString();
    if (Op == "open" || Op == "stream" || Op == "extract")
    {
        const auto Kind = ImageArchiveKindForPath(Path);
        Value = std::make_shared<ArchiveResource>();
        // Text previews need only the endpoint; initialize archive support on its first use.
        const auto Allowed = Kind != ImageArchiveKind::None && allowed(Path);
        const auto Backend = Allowed ? Epoch->Backend(Kind) : nullptr;
        if (!Allowed) Denied();
        else if (!Backend) Fail(Error{ErrorCategory::Unavailable, "image-book-backend-unavailable"});
        else if (Op == "open") {
            auto Opened = ImageArchiveCatalog::Open(Path, [&](OperationContext Inner) {
                return Backend->Enumerate(Path.toUtf8().toStdString(), false, std::move(Inner));
            }, C);
            if (!Opened.HasValue()) Fail(Opened.Failure());
            else {
                Value->listing_ = std::move(Opened.Value());
                Add(Value);
            }
        } else if (Op == "extract") {
            auto Header = DecodeArchiveHeader(Request["expected"].toObject());
            if (!Header.HasValue()) Fail(Header.Failure());
            else {
                // WCX/UnEGG may offer only whole-entry extraction. The viewer receives bytes
                // through the broker; it never chooses the host's private output path.
                auto Page = std::make_unique<ExtractedPage>();
                auto Opened = Page->Open(*Backend, Path, Header.Value(), C);
                if (!Opened.HasValue()) Fail(Opened.Failure());
                else {
                    Value->stream_ = std::move(Page);
                    Add(Value);
                }
            }
        } else {
            auto Indices=Request["ordinals"].toArray();
            if(Indices.isEmpty() && Request.contains("ordinal"))Indices.append(Request["ordinal"]);
            std::vector<std::uint32_t> Ordinals;bool Valid=!Indices.isEmpty() && Indices.size()<=128;
            for(const auto& Item:Indices){auto Ordinal=WireUnsigned(Item);
                if(!Ordinal.HasValue() || Ordinal.Value()>UINT32_MAX || (!Ordinals.empty() && Ordinal.Value()<=Ordinals.back())){Valid=false;break;}
                Ordinals.push_back(std::uint32_t(Ordinal.Value()));}
            if (!Valid) Reply = {{"error", "image-archive-ordinal"}};
            else {
                Value->last_ = Ordinals.back();
                // An open stream keeps the archive from being renamed or deleted. On this computer
                // the next page opens it again just as fast.
                if (!native::ServerLocation({LocatorKind::Local, Path.toStdString()})) Value->idle_ = std::chrono::seconds(30);
                auto Opened = Backend->OpenReadSession(Path.toUtf8().toStdString(), std::move(Ordinals), C);
                if (!Opened.HasValue()) Fail(Opened.Failure());
                else {
                    Value->stream_ = std::move(Opened.Value());
                    Add(Value);
                }
            }
        }
    }
    else if (Op == "next" || Op == "read")
    {
        Value = Epoch->Find(Id);
        std::unique_lock<std::mutex> Use;
        if (Value) Use = std::unique_lock(Value->use_, std::try_to_lock);
        if (!Use.owns_lock() || (Op == "next" ? !Value->listing_ : !Value->stream_))
            Reply = {{"error", "image-archive-operation"}};
        else if (Op == "next")
        {
            Resource = Id;
            auto Page = Value->listing_->Next(std::size_t(std::clamp(Request["count"].toInt(), 1, 65536)), C);
            if (!Page.HasValue()) Fail(Page.Failure());
            else {
                Bytes = std::move(Page.Value().bytes_);
                Reply["end"] = Page.Value().end_;
            }
            if (!Page.HasValue() || Page.Value().end_) Epoch->Take(Id);
        }
        else
        {
            Resource = Id;
            auto Ordinal = WireUnsigned(Request["ordinal"]);
            if (!Ordinal.HasValue() || Ordinal.Value() > UINT32_MAX)
                Reply = {{"error", "image-archive-ordinal"}};
            else
            {
                auto Chunk = Value->stream_->Read(std::uint32_t(Ordinal.Value()),
                                                  std::size_t(std::clamp(Request["count"].toInt(), 1, int(ImageArchivePayload))), C);
                if (!Chunk.HasValue()) Fail(Chunk.Failure());
                else {
                    Reply["eof"] = Chunk.Value().eof_;
                    const auto &Data = Chunk.Value().bytes_;
                    Bytes = QByteArray(reinterpret_cast<const char *>(Data.data()), qsizetype(Data.size()));
                }
                if (!Chunk.HasValue() || (Chunk.Value().eof_ && Ordinal.Value() == Value->last_)) Epoch->Take(Id);
            }
        }
    }
    else if (Op == "release")
    {
        Epoch->Take(Id);
        Reply["released"] = true;
    }
    else if (Op == "section")
    {
        Shares = true;
        Reply["section"] = Payload.Offer(client_);
    }
    else
        Reply = {{"error", "image-archive-operation"}};

    if (Bytes.size() > qsizetype(ImageArchivePayload)) return false;
    Reply["bytes"] = Bytes.size();
    const bool Shared = Payload.Put(Bytes);
    if (Shared) Reply["shared"] = true;
    const auto Json = QJsonDocument(Reply).toJson(QJsonDocument::Compact);
    if (Json.size() > 1024 * 1024) return false;
    QByteArray Packet(4, Qt::Uninitialized);
    qToLittleEndian<quint32>(quint32(Json.size()), Packet.data());
    Packet += Json;
    if (!Shared) Packet += Bytes;
    char Accepted = 0;
    if (!Pipe.Write(Packet.constData(), std::size_t(Packet.size()), C).HasValue() || !Pipe.Read(&Accepted, 1, C).HasValue() || Accepted != 6)
        return false;
    if (Shares) Payload.Confirm();
    if (!Resource.isEmpty()) Epoch->Confirm(Resource);
    Rollback.dismiss();
    return true;
}

ImageArchiveBroker::ImageArchiveBroker(std::shared_ptr<State> Value) : state_(std::move(Value))
{
}
Result<std::unique_ptr<ImageArchiveBroker>> ImageArchiveBroker::Start()
{
    auto Shared = std::make_shared<State>();
    std::promise<bool> Started;
    auto Ready = Started.get_future();
    // The broker joins this thread before it lets go of the state.
    Shared->worker_ = std::jthread([State = Shared.get(), Started = std::move(Started)](std::stop_token Stop) mutable {
        State->run(Stop, std::move(Started));
    });
    if (!Ready.get())
    {
        if (Shared->worker_.joinable())
            Shared->worker_.join();
        return Error{ErrorCategory::Unavailable, "image-archive-listen"};
    }
    return std::unique_ptr<ImageArchiveBroker>(new ImageArchiveBroker(Shared));
}
ImageArchiveBroker::~ImageArchiveBroker()
{
    state_->worker_.request_stop();
    if (state_->worker_.joinable())
        state_->worker_.join();
}
QJsonObject ImageArchiveBroker::Endpoint() const
{
    return {{"address", state_->address_}, {"token", state_->token_}};
}
void ImageArchiveBroker::Clear()
{
    std::stop_source Stop(std::nostopstate);
    {
        std::lock_guard Lock(state_->mutex_);
        state_->files_.clear();
        state_->roots_.clear();
        state_->resolved_.clear();
        Stop = state_->epoch_->stop_;
        state_->retired_.push_back(std::exchange(state_->epoch_, std::make_shared<ArchiveEpoch>()));
    }
    Stop.request_stop();
}
void ImageArchiveBroker::BindClient(std::uint32_t Process)
{
    state_->client_ = Process;
}
void ImageArchiveBroker::Allow(const QString &Path)
{
    const QFileInfo File(Path);
    const auto Canonical = File.canonicalFilePath();
    if (Canonical.isEmpty())
        return;
    std::lock_guard Lock(state_->mutex_);
    state_->files_.insert(Canonical.toCaseFolded());
    state_->roots_.insert(QFileInfo(Canonical).absolutePath().toCaseFolded());
}
} // namespace hc::plugins
