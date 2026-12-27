#include "imageArchiveBroker.hpp"
#include "commonLibs/remote/view/ranges.hpp"
#include "commonLibs/storage/materializedContent.hpp"
#include "commonLibs/remote/storage/read.hpp"
#include "commonLibs/remote/storage/computers.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "archiveCodec.hpp"
#include "approvedWcxBackend.hpp"
#include "pipeChannel.hpp"
#include "UniqueLibs/qtArchivePassword.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#include "UniqueLibs/nativeFilePath.hpp"
#include <QDir>
#include <QLocalServer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>
#include <deque>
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

QString FinalPath(HANDLE File)
{
    std::wstring Name(32768, L'\0');
    for (const DWORD Form : {FILE_NAME_NORMALIZED, FILE_NAME_OPENED})
        if (const auto Length = GetFinalPathNameByHandleW(File, Name.data(), DWORD(Name.size()), Form); Length && Length < Name.size())
            return QString::fromWCharArray(Name.data(), Length);
    return {};
}

// The viewer's explorer shows the registered PCs. The viewer never names a path, a peer or a
// revision: it can only return the numbers handed out here. Numbers list a folder or open one
// file for reading; nothing here writes, watches or runs anything on the other PC.
class RemoteTree final
{
  public:
    QJsonArray Places()
    {
        QJsonArray Result;
        for (const auto &Pc : remote::peer::Computers(settings::Paths().directory_))
        {
            const auto Uri = QStringLiteral("hc://%1/").arg(Pc.id_);
            std::lock_guard Lock(mutex_);
            Result.append(QJsonObject{{"node", number(Uri, true)}, {"uri", Uri}});
        }
        return Result;
    }
    // One page of a folder. The cursor belongs to the other PC, which checks it against the folder.
    Result<QByteArray> List(const std::shared_ptr<remote::Client> &Client, qint64 Id, const QString &Token, const OperationContext &C)
    {
        const auto Folder = find(Id, true);
        if (Folder.isEmpty()) return denied();
        const auto Server = endpoint(Client, Folder);
        auto Page = Server.Call("fs.list", {{1, Folder}, {2, Token.section('\n', 0, 0)}, {3, 256}, {4, Token.section('\n', 1)}, {6, true}}, C);
        if (!Page.HasValue()) return Page.Failure();
        const auto At = remote::Parse(Folder);
        QCborArray Rows;
        for (const auto &Value : std::as_const(Page.Value().rows_))
        {
            const auto Row = Value.toMap();
            auto Child = At;
            if (!Folder.endsWith('/')) Child = remote::Child(*At, Row.value(1).toByteArray());
            else for (const auto &Name : Row.value(12).toString().split('/', Qt::SkipEmptyParts)) if (Child) Child = remote::Child(*Child, Name.toUtf8());
            if (!Child) return Error{ErrorCategory::InvalidRequest, "name.invalid"};
            const bool Link = Row.value(5).toInteger() & FILE_ATTRIBUTE_REPARSE_POINT;
            const bool Directory = Link ? Row.value(10).toBool() : Row.value(4).toInteger() == 2;
            const auto Uri = remote::Uri(*Child);
            std::lock_guard Lock(mutex_);
            Rows.append(QCborMap{{1, Uri}, {2, Row.value(12).isString() ? Row.value(12).toString() : QString::fromUtf8(Row.value(1).toByteArray())},
                {3, Directory}, {4, Row.value(5)}, {5, Row.value(2)}, {6, Row.value(3)}, {7, number(Uri, Directory)}});
        }
        const auto Next = Page.Value().fields_.value(2).toString();
        return remote::Encode({{1, Rows}, {2, Next.isEmpty() ? QString() : Page.Value().fields_.value(1).toString() + '\n' + Next}});
    }
    Result<std::shared_ptr<IContentSource>> Open(const std::shared_ptr<remote::Client> &Client, qint64 Id, const OperationContext &C)
    {
        const auto Path = find(Id, false);
        if (Path.isEmpty()) return denied();
        auto Reader = remote::MakeReader(endpoint(Client, Path));
        auto Entry = Reader->Resolve(*remote::Parse(Path), C).get();
        if (!Entry.HasValue()) return Entry.Failure();
        if (Entry.Value().directory_ || Entry.Value().size_ > INT64_MAX) return denied();
        std::shared_ptr<IContentSource> Source = std::make_shared<ProviderContentSource>(std::move(Reader), Entry.Value());
        std::lock_guard Lock(mutex_);
        opened_.push_back(Source);
        if (opened_.size() > 256) opened_.pop_front();
        return Source;
    }
    // The peer whose folder this number names; empty when it was never handed out.
    QString Peer(qint64 Id) { return find(Id, true).section('/', 2, 2); }

  private:
    struct Node
    {
        QString uri_;
        bool folder_ = false;
    };
    static Error denied() { return Error{ErrorCategory::AccessDenied, "peer.scope"}; }
    static remote::Endpoint endpoint(const std::shared_ptr<remote::Client> &Client, const QString &Uri)
    {
        remote::Endpoint Server{Client, Uri.section('/', 2, 2)};
        Server.peer_ = true;
        return Server;
    }
    qint64 number(const QString &Uri, bool Folder)
    {
        auto &Id = known_[Uri];
        if (!Id) Id = ++last_;
        nodes_[Id] = {Uri, Folder};
        return Id;
    }
    // A PC that was removed since is no longer served.
    QString find(qint64 Id, bool Folder)
    {
        Node Found;
        {
            std::lock_guard Lock(mutex_);
            Found = nodes_.value(Id);
        }
        if (Found.uri_.isEmpty() || Found.folder_ != Folder) return {};
        const auto Peer = Found.uri_.section('/', 2, 2);
        for (const auto &Pc : remote::peer::Computers(settings::Paths().directory_))
            if (Pc.id_ == Peer) return Found.uri_;
        return {};
    }
    std::mutex mutex_;
    QHash<qint64, Node> nodes_;
    QHash<QString, qint64> known_;
    qint64 last_ = 0;
    std::deque<std::shared_ptr<IContentSource>> opened_;
};
} // namespace

struct ImageArchiveBroker::State
{
    QString address_ = QStringLiteral("hc-image-") + QUuid::createUuid().toString(QUuid::Id128),
            token_ = QUuid::createUuid().toString(QUuid::Id128);
    std::mutex mutex_;
    QSet<QString> roots_, files_;
    struct Binding
    {
        std::weak_ptr<IContentSource> owner_;
        std::shared_ptr<IContentSource> refreshed_;
        qint64 generation_ = 0;
    };
    QHash<QString, Binding> sources_;
    std::shared_ptr<remote::Client> lines_;
    RemoteTree tree_;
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
    // The viewer also opens files that nobody handed to it, for example from its recent documents.
    // A name alone opens nothing: the viewer shows a handle with which it already reads this very
    // file, so the broker gives away only what that process could read itself.
    bool admit(const QString &Path, const QString &Shown)
    {
        if (ImageArchiveKindForPath(Path) == ImageArchiveKind::None || !QDir::isAbsolutePath(Path) || Path.contains(QChar::Null)) return false;
        const WinHandle Client(OpenProcess(PROCESS_DUP_HANDLE, FALSE, client_));
        HANDLE Raw = nullptr;
        if (!Client.Valid() || !DuplicateHandle(Client.Get(), reinterpret_cast<HANDLE>(quintptr(Shown.toULongLong())), GetCurrentProcess(),
            &Raw, 0, FALSE, DUPLICATE_SAME_ACCESS)) return false;
        const WinHandle Held(Raw);
        char Byte = 0;
        DWORD Count = 0;
        if (GetFileType(Held.Get()) != FILE_TYPE_DISK || !ReadFile(Held.Get(), &Byte, 1, &Count, nullptr) || !Count) return false;
        const WinHandle Named(CreateFileW(native::FilePath(Path).toStdWString().c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
        const auto Target = Named.Valid() ? FinalPath(Named.Get()) : QString();
        const auto Canonical = QFileInfo(Path).canonicalFilePath();
        if (Target.isEmpty() || Canonical.isEmpty() || Target != FinalPath(Held.Get())) return false;
        std::lock_guard Lock(mutex_);
        files_.insert(Canonical.toCaseFolded());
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
        if (Resource.isEmpty()) Fail(Error{ErrorCategory::Unavailable, "image-archive-resource-limit", {"image-archive"}, {}, true, "retry"});
        else Reply["id"] = Resource;
    };
    const auto Op = Request["op"].toString(), Id = Request["id"].toString(), Path = Request["path"].toString();
    const bool Picture = Op == "view.tile" || Op == "view.pdf";
    if (Picture || Op == "view.read" || Op == "view.lines" || Op == "view.page" || Op == "view.reload")
    {
        std::shared_ptr<IContentSource> Source;
        std::shared_ptr<remote::Client> Lines;
        {
            std::lock_guard Guard(mutex_);
            const auto Binding = sources_.value(Id);
            auto Original = Binding.owner_.lock();
            if (Original && (Op == "view.reload" || Request["generation"].toInteger() == Binding.generation_))
                Source = Binding.refreshed_ ? Binding.refreshed_ : std::move(Original);
            if (Source && (Picture || Op == "view.lines" || Op == "view.page"))
            {
                if (!lines_) lines_ = std::make_shared<remote::Client>(settings::Paths().directory_);
                Lines = lines_;
            }
        }
        const auto Offset = Request["offset"].toInteger(-1);
        if (!Source || Offset < 0 || quint64(Offset) > Source->Describe().size_) Denied();
        else if (Op == "view.reload")
        {
            // A reload may change the revision but never the path or provider.
            auto Provider = std::dynamic_pointer_cast<ProviderContentSource>(Source);
            if (!Provider || !Provider->ReadProvider()) Denied();
            else {
                auto Entry = Provider->ReadProvider()->Resolve(Provider->Describe().locator_, C).get();
                if (!Entry.HasValue()) Fail(Entry.Failure());
                else if (Entry.Value().directory_ || Entry.Value().size_ > INT64_MAX) Denied();
                else {
                    std::lock_guard Guard(mutex_);
                    auto It = sources_.find(Id);
                    if (It == sources_.end() || It->owner_.expired()) Denied();
                    else {
                        It->refreshed_ = std::make_shared<ProviderContentSource>(Provider->ReadProvider(), Entry.Value());
                        Reply["length"] = qint64(Entry.Value().size_);
                        Reply["generation"] = ++It->generation_;
                    }
                }
            }
        }
        else if (Op == "view.read")
        {
            auto Range = remote::ReadRange(*Source, Offset, Request["count"].toInt(), C);
            if (!Range.HasValue()) Fail(Range.Failure());
            else Bytes = std::move(Range.Value());
        }
        else
        {
            const auto Entry = Source->Describe();
            const auto Uri = QString::fromStdString(Entry.locator_.root_);
            remote::Endpoint Server{Lines, Uri.section('/', 2, 2)};
            Server.peer_ = Picture || Op == "view.page";
            if (!Entry.id_.revision_ || !Server.Owns(Entry.locator_)) Denied();
            else if (Server.peer_) {
                // The guest supplies a position, never a path, peer id or revision.
                auto Token = Entry.hints_.contains("linkReadToken") ? Entry.hints_.at("linkReadToken") : Entry.id_.revision_->token_;
                auto Page = Picture ? Server.Call(Op, {{1, Uri}, {3, Request["width"].toInt(-1)}, {4, Request["height"].toInt(-1)},
                    {5, QByteArray::fromStdString(Token)}, {6, Request["x"].toInt(-1)}, {7, Request["y"].toInt(-1)},
                    {8, Request["page"].toInt(-1)}, {9, Request["dx"].toInt(-1)}, {10, Request["dy"].toInt(-1)}}, C)
                    : Server.Call("view.lines", {{1, Uri}, {3, Offset}, {4, Request["encoding"].toString()},
                    {5, QByteArray::fromStdString(Token)}, {6, Request["pattern"].toString()}, {7, Request["ignoreCase"].toBool()}}, C);
                if (!Page.HasValue()) Fail(Page.Failure());
                else Bytes = remote::Encode(Page.Value().fields_);
            }
            else
            {
                auto Count = Server.Call("view.lines", {{1, Uri}, {3, Offset},
                    {5, QByteArray::fromStdString(Entry.id_.revision_->token_)}}, C);
                if (!Count.HasValue()) Fail(Count.Failure());
                else Reply["lines"] = Count.Value().fields_.value(1).toInteger(-1);
            }
        }
    }
    else if (Op.startsWith("tree."))
    {
        std::shared_ptr<remote::Client> Client;
        {
            std::lock_guard Guard(mutex_);
            if (!lines_) lines_ = std::make_shared<remote::Client>(settings::Paths().directory_);
            Client = lines_;
        }
        const auto Node = Request["node"].toInteger();
        if (Op == "tree.places") Reply["places"] = tree_.Places();
        else if (Op == "tree.list")
        {
            auto Page = tree_.List(Client, Node, Request["cursor"].toString(), C);
            if (!Page.HasValue()) Fail(Page.Failure());
            else Bytes = std::move(Page.Value());
        }
        else if (Op == "tree.open")
        {
            auto Source = tree_.Open(Client, Node, C);
            if (!Source.HasValue()) Fail(Source.Failure());
            else {
                const auto Entry = Source.Value()->Describe();
                const auto Shared = QUuid::createUuid().toString(QUuid::Id128);
                std::lock_guard Guard(mutex_);
                sources_.removeIf([](auto It) { return It.value().owner_.expired(); });
                sources_.insert(Shared, Binding{Source.Value()});
                Reply = {{"remoteId", Shared}, {"remoteUri", QString::fromStdString(Entry.locator_.root_)},
                    {"name", QString::fromStdString(Entry.name_)}, {"length", qint64(Entry.size_)}};
            }
        }
        else if (Op == "tree.link" || Op == "tree.retry")
        {
            const auto Peer = tree_.Peer(Node);
            if (Peer.isEmpty()) Denied();
            else if (Op == "tree.retry") Client->Retry();
            else {
                const auto Links = Client->Wait(Client->Submit({"links", {}, 0, 5000}));
                if (Links.kind_ == remote::Kind::Response)
                    for (const auto &Value : Links.Fields().value(1).toArray())
                        if (Value.toArray().at(0).toString() == Peer) Reply["state"] = Value.toArray().at(1).toInteger();
            }
        }
        else Reply = {{"error", "image-archive-operation"}};
    }
    else if (Op == "open" || Op == "stream" || Op == "extract")
    {
        const auto Kind = ImageArchiveKindForPath(Path);
        Value = std::make_shared<ArchiveResource>();
        // Text previews need only the endpoint; initialize archive support on its first use.
        const auto Allowed = Kind != ImageArchiveKind::None && allowed(Path);
        const auto Backend = Allowed ? Epoch->Backend(Kind) : nullptr;
        if (!Allowed) Fail(Error{ErrorCategory::AccessDenied, "image-archive-source-denied"});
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
    else if (Op == "admit")
    {
        if (!admit(Path, Request["file"].toString())) Fail(Error{ErrorCategory::AccessDenied, "image-archive-source-denied"});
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
        state_->sources_.clear();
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
QString ImageArchiveBroker::Share(const std::shared_ptr<IContentSource> &Source)
{
    const auto Id = QUuid::createUuid().toString(QUuid::Id128);
    std::lock_guard Lock(state_->mutex_);
    state_->sources_.removeIf([](auto It) { return It.value().owner_.expired(); });
    state_->sources_.insert(Id, State::Binding{Source});
    return Id;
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
