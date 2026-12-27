#include "imageArchiveTransport.hpp"
#include "archiveCodec.hpp"
#include "pipeChannel.hpp"
#include "HyperCommanderBuiltInPlugin/AlzEgg/builtinUnEgg.hpp"
#include "HyperCommanderBuiltInPlugin/IsoImage/builtinIso.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/builtinSevenZip.hpp"
#include "UniqueLibs/document/comicCache.hpp"
#include "UniqueLibs/nativeFilePath.hpp"
#include "UniqueLibs/nativeStorageRevision.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "commonLibs/plugins/archiveVolumeNames.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QThreadPool>
#include <QtEndian>
#include <cstring>
#include <algorithm>
#include <list>
#include <mutex>
namespace hc::plugins
{
using namespace storage;

ImageArchiveKind ImageArchiveKindForPath(const QString &Path)
{
    const QFileInfo File(Path);
    const auto Suffix = File.suffix().toLower().toStdString();
    if (Suffix == "iso") return ImageArchiveKind::Iso;
    if (Suffix == "alz" || Suffix == "egg") return ImageArchiveKind::AlzEgg;
    const auto &Extensions = document::ImageBookExtensions;
    if (std::find(Extensions.begin(), Extensions.end(), Suffix) != Extensions.end() || IsArchiveVolumeName(File.fileName()))
        return ImageArchiveKind::SevenZip;
    return ImageArchiveKind::None;
}

std::shared_ptr<IArchiveBackend> MakeBuiltinImageArchiveBackend(ImageArchiveKind Kind, PasswordPrompt Prompt)
{
    ApprovedWcxOptions Options;
    switch (Kind) {
        case ImageArchiveKind::SevenZip: Options = BuiltinSevenZipOptions(); break;
        case ImageArchiveKind::Iso: Options = BuiltinIsoOptions(); break;
        case ImageArchiveKind::AlzEgg: Options = BuiltinUnEggOptions(); break;
        case ImageArchiveKind::None: return {};
    }
    if (!Options.approval_.approved_) return {};
    Options.passwordPrompt_ = std::move(Prompt);
    Options.contentCache_ = hc::document::ComicCachePolicy();
    return MakeApprovedWcxBackend(std::move(Options));
}

void ConfigureImagePreviewRead(OperationContext &Context)
{
    Context.workload_.intent_ = WorkloadIntent::Automatic;
    Context.passwordPrompt_ = [](const std::string &, unsigned, const OperationContext &) -> Result<Password> {
        return Error{ErrorCategory::AccessDenied, "image-preview-password-required"};
    };
}

namespace
{
Error Failure(const char *Code)
{
    return {ErrorCategory::Unavailable, Code, {"image-archive"}};
}
// The connection failed, not the archive.
Error Disconnected(const char *Code)
{
    return {ErrorCategory::Unavailable, Code, {"image-archive"}, {}, true, "retry"};
}
} // namespace

ImageArchivePipe::ImageArchivePipe(void *Handle)
    : pipe_(Handle), completed_(CreateEventW(nullptr, TRUE, FALSE, nullptr)), cancelled_(CreateEventW(nullptr, TRUE, FALSE, nullptr))
{
}
ImageArchivePipe::~ImageArchivePipe()
{
    for (auto *Handle : {pipe_, completed_, cancelled_})
        if (Handle && Handle != INVALID_HANDLE_VALUE) CloseHandle(Handle);
}
bool ImageArchivePipe::Connected() const
{
    return PeekNamedPipe(pipe_, nullptr, 0, nullptr, nullptr, nullptr);
}
Result<Unit> ImageArchivePipe::Read(char *Data, std::size_t Size, const OperationContext &Context)
{
    return transfer(Data, Size, false, Context);
}
Result<Unit> ImageArchivePipe::Write(const char *Data, std::size_t Size, const OperationContext &Context)
{
    return transfer(const_cast<char *>(Data), Size, true, Context);
}
Result<Unit> ImageArchivePipe::transfer(char *Data, std::size_t Size, bool Write, const OperationContext &Context)
{
    if (!completed_ || !cancelled_) return Failure("image-archive-pipe-event");
    ResetEvent(cancelled_);
    std::stop_callback Wake(Context.stopToken_, [this] { SetEvent(cancelled_); });
    std::size_t Done = 0;
    while (Done < Size)
    {
        if (const auto Stop = Context.Check({"image-archive"})) return *Stop;
        OVERLAPPED Pending{};
        Pending.hEvent = completed_;
        ResetEvent(completed_);
        DWORD Count = 0;
        const auto Wanted = static_cast<DWORD>(Size - Done);
        const bool Started = Write ? WriteFile(pipe_, Data + Done, Wanted, nullptr, &Pending)
                                   : ReadFile(pipe_, Data + Done, Wanted, nullptr, &Pending);
        if (!Started && GetLastError() != ERROR_IO_PENDING) return Disconnected("image-archive-disconnected");
        for (;;)
        {
            // A stall clock can pause and expire without an event, so it is sampled.
            auto Wait = std::chrono::milliseconds(Context.progressClock_ ? 20 : 1000);
            if (Context.deadline_ != std::chrono::steady_clock::time_point::max())
                Wait = std::clamp(std::chrono::ceil<std::chrono::milliseconds>(Context.deadline_ - std::chrono::steady_clock::now()),
                                  std::chrono::milliseconds(0), Wait);
            HANDLE Handles[]{completed_, cancelled_};
            if (WaitForMultipleObjects(2, Handles, FALSE, static_cast<DWORD>(Wait.count())) == WAIT_OBJECT_0) break;
            if (const auto Stop = Context.Check({"image-archive"}))
            {
                // The buffer must outlive the operation, so wait for the cancellation itself.
                CancelIoEx(pipe_, &Pending);
                GetOverlappedResult(pipe_, &Pending, &Count, TRUE);
                return *Stop;
            }
        }
        if (!GetOverlappedResult(pipe_, &Pending, &Count, FALSE) || !Count) return Disconnected("image-archive-disconnected");
        Done += Count;
    }
    return Unit{};
}

namespace
{
class BrokerConnection final
{
  public:
    explicit BrokerConnection(HANDLE Pipe) : pipe_(Pipe) {}
    ~BrokerConnection()
    {
        if (view_) UnmapViewOfFile(view_);
    }
    Result<ImageArchiveReply> Exchange(const QByteArray &Packet, const OperationContext &Context, bool &Taken);
    bool MapPayload(const QJsonObject &Endpoint);
    bool Connected() const { return pipe_.Connected(); }
    std::chrono::steady_clock::time_point used_{};

  private:
    ImageArchivePipe pipe_;
    const char *view_ = nullptr;
};

QByteArray RequestPacket(const QJsonObject &Request)
{
    const auto Json = QJsonDocument(Request).toJson(QJsonDocument::Compact);
    if (Json.size() > 64 * 1024) return {};
    QByteArray Packet(4, Qt::Uninitialized);
    qToLittleEndian<quint32>(quint32(Json.size()), Packet.data());
    return Packet + Json;
}

Result<ImageArchiveReply> BrokerConnection::Exchange(const QByteArray &Packet, const OperationContext &Context, bool &Taken)
{
    auto Sent = pipe_.Write(Packet.constData(), std::size_t(Packet.size()), Context);
    if (!Sent.HasValue()) return Sent.Failure();
    Taken = true;
    char Prefix[4];
    auto Received = pipe_.Read(Prefix, sizeof(Prefix), Context);
    if (!Received.HasValue()) return Received.Failure();
    const auto Size = qFromLittleEndian<quint32>(Prefix);
    if (Size > 1024 * 1024) return Failure("image-archive-response");
    QByteArray Body(qsizetype(Size), Qt::Uninitialized);
    Received = pipe_.Read(Body.data(), Size, Context);
    if (!Received.HasValue()) return Received.Failure();
    const auto Document = QJsonDocument::fromJson(Body);
    if (!Document.isObject()) return Failure("image-archive-response");
    ImageArchiveReply Reply{Document.object(), {}};
    const auto BinarySize = Reply.json_["bytes"].toInteger(-1);
    if (BinarySize < 0 || BinarySize > qint64(ImageArchivePayload)) return Failure("image-archive-response");
    if (Reply.json_["shared"].toBool())
    {
        // The broker reuses the section for its next reply on this connection,
        // which it can only send after the acknowledgement below.
        if (!view_) return Failure("image-archive-response");
        Reply.bytes_ = QByteArray(view_, qsizetype(BinarySize));
    }
    else if (BinarySize)
    {
        Reply.bytes_.resize(qsizetype(BinarySize));
        Received = pipe_.Read(Reply.bytes_.data(), std::size_t(BinarySize), Context);
        if (!Received.HasValue()) return Received.Failure();
    }
    const char Accepted = 6;
    Sent = pipe_.Write(&Accepted, 1, Context);
    if (!Sent.HasValue()) return Sent.Failure();
    return Reply;
}

// False only if the broker shared a section that cannot be mapped here.
bool BrokerConnection::MapPayload(const QJsonObject &Endpoint)
{
    // Finish this exchange even when the caller is cancelled meanwhile: the reply
    // names a handle that already belongs to this process.
    OperationContext Context;
    Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool Taken = false;
    const auto Reply = Exchange(RequestPacket({{"op", "section"}, {"token", Endpoint["token"]}}), Context, Taken);
    if (!Reply.HasValue()) return true;
    const auto Section = reinterpret_cast<HANDLE>(static_cast<quintptr>(Reply.Value().json_["section"].toString().toULongLong()));
    if (!Section) return true;
    view_ = static_cast<const char *>(MapViewOfFile(Section, FILE_MAP_READ, 0, 0, ImageArchivePayload));
    CloseHandle(Section);
    return view_;
}

class ConnectionPool final
{
  public:
    static ConnectionPool &Instance()
    {
        static ConnectionPool Pool;
        return Pool;
    }
    std::unique_ptr<BrokerConnection> Take(const QString &Address)
    {
        const auto Now = std::chrono::steady_clock::now();
        std::unique_ptr<BrokerConnection> Found;
        std::lock_guard Lock(mutex_);
        for (auto At = idle_.begin(); At != idle_.end();)
        {
            // The broker closes a connection after a minute without requests.
            if (Now - At->second->used_ > std::chrono::seconds(30) || !At->second->Connected())
                At = idle_.erase(At);
            else if (!Found && At->first == Address)
            {
                Found = std::move(At->second);
                At = idle_.erase(At);
            }
            else
                ++At;
        }
        return Found;
    }
    void Return(const QString &Address, std::unique_ptr<BrokerConnection> Connection)
    {
        Connection->used_ = std::chrono::steady_clock::now();
        std::lock_guard Lock(mutex_);
        idle_.emplace_front(Address, std::move(Connection));
        if (idle_.size() > 4) idle_.pop_back();
    }

  private:
    std::mutex mutex_;
    std::list<std::pair<QString, std::unique_ptr<BrokerConnection>>> idle_;
};

Result<std::unique_ptr<BrokerConnection>> Connect(const QJsonObject &Endpoint, const OperationContext &Context)
{
    const auto Name = (QStringLiteral(R"(\\.\pipe\)") + Endpoint["address"].toString()).toStdWString();
    for (bool Share = true;;)
    {
        if (const auto Stop = Context.Check({"image-archive"})) return *Stop;
        // The broker identifies this process by its ID and never acts on its behalf.
        const auto Pipe = CreateFileW(Name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (Pipe != INVALID_HANDLE_VALUE)
        {
            auto Connection = std::make_unique<BrokerConnection>(Pipe);
            if (!Share || Connection->MapPayload(Endpoint)) return Connection;
            Share = false;
            continue;
        }
        if (GetLastError() != ERROR_PIPE_BUSY) return Disconnected("image-archive-connect");
        WaitNamedPipeW(Name.c_str(), 50);
    }
}

void ReleaseImageArchive(const QJsonObject &Endpoint, const QString &Id)
{
    OperationContext Context;
    Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    CallImageArchive(Endpoint, {{"op", "release"}, {"id", Id}}, Context);
}
class Listing final : public IArchiveListing
{
  public:
    Listing(QJsonObject Endpoint, QString Id) : endpoint_(std::move(Endpoint)), id_(std::move(Id))
    {
    }
    ~Listing() override
    {
        if (!end_) ReleaseImageArchive(endpoint_, id_);
    }
    Result<ArchivePage> Next(std::size_t Count, OperationContext C) override
    {
        if (!Count) return Error{ErrorCategory::InvalidRequest, "zero-page-size", {"image-archive"}};
        if (end_) return ArchivePage{{}, true};
        auto Reply = CallImageArchive(endpoint_,
                                      {{"op", "next"}, {"id", id_}, {"count", qint64((std::min)(Count, size_t(1000000)))}}, C);
        if (!Reply.HasValue()) return Reply.Failure();
        auto Entries = DecodeArchiveRecords(Reply.Value().bytes_);
        if (!Entries.HasValue()) return Entries.Failure();
        end_ = Reply.Value().json_["end"].toBool();
        if (Entries.Value().size() > Count || (Entries.Value().empty() && !end_)) return Failure("image-archive-page");
        return ArchivePage{std::move(Entries.Value()), end_};
    }

  private:
    QJsonObject endpoint_;
    QString id_;
    bool end_ = false;
};
class Stream final : public IArchiveReadSession
{
  public:
    Stream(QJsonObject Endpoint, QString Id, std::uint32_t Last)
        : endpoint_(std::move(Endpoint)), id_(std::move(Id)), last_(Last)
    {
    }
    ~Stream() override
    {
        if (!end_) ReleaseImageArchive(endpoint_, id_);
    }
    Result<ReadChunk> Read(std::uint32_t Ordinal, std::size_t Count, OperationContext C) override
    {
        auto Reply = CallImageArchive(endpoint_,
                                      {{"op", "read"},
                                       {"id", id_},
                                       {"ordinal", QString::number(Ordinal)},
                                       {"count", qint64((std::min)(Count, ImageArchivePayload))}},
                                      C);
        if (!Reply.HasValue())
            return Reply.Failure();
        ReadChunk Out;
        const auto &Bytes = Reply.Value().bytes_;
        const auto *First = reinterpret_cast<const std::byte *>(Bytes.constData());
        Out.bytes_.assign(First, First + Bytes.size());
        Out.eof_ = Reply.Value().json_["eof"].toBool();
        end_ = Out.eof_ && Ordinal == last_;
        return Out;
    }

  private:
    QJsonObject endpoint_;
    QString id_;
    std::uint32_t last_;
    bool end_ = false;
};
// HyperCommander names the files that it hands to the viewer. A file opened inside the viewer is
// refused until this process shows the broker that it can read the file itself.
Result<ImageArchiveReply> CallForFile(const QJsonObject &Endpoint, const QJsonObject &Request, const OperationContext &Context)
{
    auto Reply = CallImageArchive(Endpoint, Request, Context);
    if (Reply.HasValue() || Reply.Failure().code_ != "image-archive-source-denied") return Reply;
    const auto Path = Request["path"].toString();
    const WinHandle File(CreateFileW(native::FilePath(Path).toStdWString().c_str(), GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!File.Valid()) return Reply;
    const auto Admitted = CallImageArchive(Endpoint, {{"op", "admit"}, {"path", Path},
                                                      {"file", QString::number(reinterpret_cast<quintptr>(File.Get()))}}, Context);
    return Admitted.HasValue() ? CallImageArchive(Endpoint, Request, Context) : Reply;
}
class Backend final : public IArchiveBackend
{
  public:
    explicit Backend(QJsonObject Endpoint) : endpoint_(std::move(Endpoint))
    {
    }
    Result<std::unique_ptr<IArchiveListing>> Enumerate(std::string Path, bool, OperationContext C) override
    {
        auto Reply = CallForFile(endpoint_, {{"op", "open"}, {"path", QString::fromStdString(Path)}}, C);
        if (!Reply.HasValue())
            return Reply.Failure();
        return std::unique_ptr<IArchiveListing>(new Listing(endpoint_, Reply.Value().json_["id"].toString()));
    }
    Result<std::unique_ptr<IArchiveReadSession>> OpenReadSession(std::string Path, std::vector<std::uint32_t> Ordinals,
                                                                 OperationContext C) override
    {
        if (Ordinals.empty() || Ordinals.size()>128)
            return Failure("image-archive-single-entry");
        const auto Last = Ordinals.back();
        QJsonArray Indices;for(const auto Ordinal:Ordinals)Indices.append(QString::number(Ordinal));
        auto Reply = CallForFile(
            endpoint_,
            {{"op", "stream"}, {"path", QString::fromStdString(Path)}, {"ordinals",Indices}},
            C);
        if (!Reply.HasValue())
            return Reply.Failure();
        return std::unique_ptr<IArchiveReadSession>(new Stream(endpoint_, Reply.Value().json_["id"].toString(), Last));
    }
    Result<Unit> Extract(std::string Path, ArchiveHeader Expected, std::string Output, OperationContext Context) override
    {
        auto Reply = CallForFile(endpoint_, {{"op", "extract"}, {"path", QString::fromStdString(Path)},
                                                   {"expected", EncodeArchiveHeader(Expected)}}, Context);
        if (!Reply.HasValue()) return Reply.Failure();
        Stream Input(endpoint_, Reply.Value().json_["id"].toString(), 0);
        QSaveFile File(QString::fromStdString(Output));
        if (!File.open(QIODevice::WriteOnly)) return Failure("image-archive-stage-open");
        std::uint64_t Written = 0;
        for (;;) {
            auto Chunk = Input.Read(0, ImageArchivePayload, Context);
            if (!Chunk.HasValue()) return Chunk.Failure();
            const auto &Bytes = Chunk.Value().bytes_;
            if (Bytes.size() > Expected.size_ - Written ||
                File.write(reinterpret_cast<const char *>(Bytes.data()), qsizetype(Bytes.size())) != qsizetype(Bytes.size()))
                return Failure("image-archive-stage-write");
            Written += Bytes.size();
            if (Chunk.Value().eof_) break;
            if (Bytes.empty()) return Failure("image-archive-stage-progress");
        }
        if (Written != Expected.size_ || !File.commit()) return Failure("image-archive-stage-size");
        return Unit{};
    }
    Result<Unit> Update(ArchiveUpdate, OperationContext) override
    {
        return Error{ErrorCategory::Unsupported, "image-archive-read-only"};
    }

  private:
    QJsonObject endpoint_;
};
} // namespace
Result<ImageArchiveReply> CallImageArchive(const QJsonObject &Endpoint, QJsonObject Request, OperationContext Context)
{
    if (auto Stop = Context.Check({"image-archive"}))
        return *Stop;
    Context.deadline_ = (std::min)(Context.deadline_, std::chrono::steady_clock::now() + std::chrono::seconds(35));
    const auto Address = Endpoint["address"].toString();
    Request["token"] = Endpoint["token"];
    if (Context.workload_.IsAutomatic()) Request["automatic"] = true;
    if (Context.contentCache_) {
        if (Context.contentCache_->privateReading_) Request["private"] = true;
        if (Context.contentCache_->frontBytes_) Request["front"] = QString::number(Context.contentCache_->frontBytes_);
    }
    const auto Packet = RequestPacket(Request);
    if (Packet.isEmpty()) return Failure("image-archive-request");
    auto Connection = ConnectionPool::Instance().Take(Address);
    for (bool Reused = bool(Connection);; Reused = false)
    {
        if (!Connection)
        {
            auto Opened = Connect(Endpoint, Context);
            if (!Opened.HasValue()) return Opened.Failure();
            Connection = std::move(Opened.Value());
        }
        bool Taken = false;
        auto Reply = Connection->Exchange(Packet, Context, Taken);
        if (!Reply.HasValue())
        {
            // An idle connection may have ended unnoticed. Nothing was requested on it yet.
            Connection.reset();
            if (Reused && !Taken && !Context.Check({"image-archive"})) continue;
            return Reply.Failure();
        }
        ConnectionPool::Instance().Return(Address, std::move(Connection));
        const auto &Json = Reply.Value().json_;
        if (Json.contains("error")) {
            const int Category = Json["category"].toInt(int(ErrorCategory::Unavailable));
            return Error{ErrorCategory(qBound(int(ErrorCategory::InvalidRequest), Category, int(ErrorCategory::Internal))),
                         Json["error"].toString().toStdString(), {"image-archive"}, {}, Json["retryable"].toBool()};
        }
        return Reply;
    }
}
std::shared_ptr<IArchiveBackend> MakeImageArchiveClient(QJsonObject Endpoint)
{
    return std::make_shared<Backend>(std::move(Endpoint));
}

namespace
{
// A listing is reused only where it depends on this one file and the file system
// reports a dependable identity for it.
QByteArray CatalogIdentity(const QString &Path)
{
    const QFileInfo File(Path);
    const auto Suffix = File.suffix().toLower();
    if (!QStringList{"zip", "cbz", "rar", "cbr", "7z", "cb7"}.contains(Suffix) || IsArchiveVolumeName(File.fileName())) return {};
    const auto Stem = File.dir().filePath(File.completeBaseName());
    if (QFileInfo::exists(Stem + ".z01") || QFileInfo::exists(Stem + ".r00")) return {};
    const auto Native = native::FilePath(Path).toStdWString();
    if (native::IsRedirectedPath(Native)) return {};
    const WinHandle Handle(CreateFileW(Native.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr, OPEN_EXISTING, 0, nullptr));
    BY_HANDLE_FILE_INFORMATION Info{};
    FILE_BASIC_INFO Basic{};
    if (!Handle.Valid() || !GetFileInformationByHandle(Handle.Get(), &Info)
        || !GetFileInformationByHandleEx(Handle.Get(), FileBasicInfo, &Basic, sizeof(Basic)) || !Basic.ChangeTime.QuadPart
        || (!Info.nFileIndexHigh && !Info.nFileIndexLow)) return {};
    // The change time also reveals an overwrite whose size and write time were restored.
    return QByteArray::fromStdString(native::HandleRevision(Info).token_) + ':' + QByteArray::number(Basic.ChangeTime.QuadPart);
}

class CatalogStore final
{
  public:
    static constexpr qsizetype EntryLimit = 16 * 1024 * 1024, TotalLimit = 32 * 1024 * 1024;
    static CatalogStore &Instance()
    {
        static CatalogStore Store;
        return Store;
    }
    bool Contains(const QString &Path)
    {
        std::lock_guard Lock(mutex_);
        return std::ranges::any_of(books_, [&](const Book &Item) { return Item.path_ == Path; });
    }
    std::optional<QByteArray> Find(const QString &Path, const QByteArray &Identity, std::size_t Limit)
    {
        std::lock_guard Lock(mutex_);
        const auto At = std::find_if(books_.begin(), books_.end(), [&](const Book &Item) { return Item.path_ == Path; });
        if (At == books_.end()) return {};
        if (At->identity_ != Identity)
        {
            remove(At);
            return {};
        }
        // The archive worker reports a listing beyond the caller's budget.
        if (At->count_ > Limit) return {};
        books_.splice(books_.begin(), books_, At);
        return At->entries_;
    }
    void Insert(const QString &Path, const QByteArray &Identity, QByteArray Entries, std::size_t Count)
    {
        if (Entries.size() > EntryLimit) return;
        Entries.squeeze();
        std::lock_guard Lock(mutex_);
        const auto At = std::find_if(books_.begin(), books_.end(), [&](const Book &Item) { return Item.path_ == Path; });
        if (At != books_.end()) remove(At);
        bytes_ += Entries.size();
        books_.push_front({Path, Identity, std::move(Entries), Count});
        while (books_.size() > 32 || bytes_ > TotalLimit) remove(std::prev(books_.end()));
    }

  private:
    struct Book
    {
        QString path_;
        QByteArray identity_, entries_;
        std::size_t count_;
    };
    void remove(std::list<Book>::iterator At)
    {
        bytes_ -= At->entries_.size();
        books_.erase(At);
    }
    std::mutex mutex_;
    std::list<Book> books_;
    qsizetype bytes_ = 0;
};
QString CatalogKey(const QString &Path)
{
    return QDir::cleanPath(QFileInfo(Path).absoluteFilePath()).toCaseFolded();
}
} // namespace

constexpr auto ReplyBudget = qsizetype(ImageArchivePayload - ArchiveRecordLimit);
ImageArchiveCatalog::~ImageArchiveCatalog() = default;
Result<std::unique_ptr<ImageArchiveCatalog>> ImageArchiveCatalog::Open(const QString &Path, const Enumerate &Live, OperationContext Context)
{
    std::unique_ptr<ImageArchiveCatalog> Out(new ImageArchiveCatalog);
    Out->path_ = CatalogKey(Path);
    // On a file server every question about the file is a round trip. Without a
    // stored listing to compare with, the reader does not wait for the answers.
    const bool Remote = native::ServerLocation({LocatorKind::Local, Path.toStdString()});
    if (Remote && !CatalogStore::Instance().Contains(Out->path_)) {
        auto Answer = std::make_shared<std::promise<QByteArray>>();
        Out->remoteIdentity_ = Answer->get_future().share();
        QThreadPool::globalInstance()->start([Path, Answer] { Answer->set_value(CatalogIdentity(Path)); });
    } else Out->identity_ = CatalogIdentity(Path);
    if (!Out->identity_.isEmpty())
        if (auto Stored = CatalogStore::Instance().Find(Out->path_, Out->identity_, Context.EnumerationLimit()))
        {
            // Nobody needs to look at the front of an archive whose whole listing is here.
            if (Context.contentCache_ && Context.contentCache_->frontBytes_) return Failure("image-archive-listing-known");
            Out->entries_ = std::move(*Stored);
            Out->complete_ = true;
            return Out;
        }
    // Names learned with a password stay with the reader that asked for it.
    Out->protected_ = std::make_shared<std::atomic_bool>(false);
    // The front of an archive is not its listing.
    if (!Context.passwordPrompt_ || (Context.contentCache_ && Context.contentCache_->frontBytes_)) Out->forget();
    auto Opened = Live(Out->watched(std::move(Context)));
    if (!Opened.HasValue()) return Opened.Failure();
    Out->live_ = std::move(Opened.Value());
    return Out;
}
void ImageArchiveCatalog::forget()
{
    identity_.clear();
    remoteIdentity_ = {};
}
OperationContext ImageArchiveCatalog::watched(OperationContext Context) const
{
    if (Context.passwordPrompt_)
        Context.passwordPrompt_ = [Prompt = std::move(Context.passwordPrompt_), Protected = protected_](
                                      const std::string &Archive, unsigned Attempt, const OperationContext &Inner) {
            *Protected = true;
            return Prompt(Archive, Attempt, Inner);
        };
    return Context;
}
// Reads until a reply of Count entries is full. A page may be larger than one reply.
void ImageArchiveCatalog::receive(std::size_t Count, OperationContext Context)
{
    Context = watched(std::move(Context));
    Context.maxPageItems_ = 4096;
    const auto Started = std::chrono::steady_clock::now();
    while (!complete_ && !failure_ && total_ - delivered_ < Count && entries_.size() - offset_ < ReplyBudget)
    {
        auto Page = live_->Next((std::min)(Count - (total_ - delivered_), Context.maxPageItems_), Context);
        if (!Page.HasValue())
        {
            failure_ = Page.Failure();
            break;
        }
        for (const auto &Entry : Page.Value().entries_)
        {
            if (Entry.encrypted_ || Entry.rebuildEncrypted_) forget();
            auto Added = AppendArchiveRecord(Entry, entries_);
            if (!Added.HasValue())
            {
                failure_ = Added.Failure();
                break;
            }
            ++total_;
        }
        complete_ = Page.Value().end_ && !failure_;
        // A slow archive still shows how far it has got.
        if (std::chrono::steady_clock::now() - Started > std::chrono::milliseconds(40)) break;
    }
    if (failure_ || *protected_ || entries_.size() > CatalogStore::EntryLimit) forget();
    if (complete_ && remoteIdentity_.valid())
        QThreadPool::globalInstance()->start([Path = path_, Entries = entries_, Count = total_, Before = std::exchange(remoteIdentity_, {})] {
            const auto Identity = Before.get();
            if (!Identity.isEmpty() && CatalogIdentity(Path) == Identity) CatalogStore::Instance().Insert(Path, Identity, Entries, Count);
        });
    if (complete_ && !identity_.isEmpty() && CatalogIdentity(path_) == identity_)
        CatalogStore::Instance().Insert(path_, identity_, entries_, total_);
}
Result<ImageArchiveEntries> ImageArchiveCatalog::Next(std::size_t Count, OperationContext Context)
{
    if (!complete_ && !failure_) receive(Count, std::move(Context));
    ImageArchiveEntries Out;
    const char *const Data = entries_.constData();
    auto End = offset_;
    while (End < entries_.size() && Out.count_ < Count && End - offset_ < ReplyBudget)
    {
        End += qFromLittleEndian<quint32>(Data + End);
        ++Out.count_;
    }
    // Entries read before the damage stay usable. The next call reports it.
    if (!Out.count_ && failure_) return *failure_;
    Out.bytes_ = entries_.mid(offset_, End - offset_);
    Out.end_ = complete_ && End == entries_.size();
    offset_ = End;
    delivered_ += Out.count_;
    // Nothing keeps what will not be stored.
    if (identity_.isEmpty() && !remoteIdentity_.valid()) entries_.remove(0, std::exchange(offset_, 0));
    return Out;
}

Result<std::unique_ptr<IArchiveListing>> EnumerateImageArchive(const std::shared_ptr<IArchiveBackend> &Backend, const QString &Path,
                                                              OperationContext Context)
{
    class Local final : public IArchiveListing
    {
      public:
        explicit Local(std::unique_ptr<ImageArchiveCatalog> Catalog) : catalog_(std::move(Catalog)) {}
        Result<ArchivePage> Next(std::size_t Count, OperationContext Inner) override
        {
            auto Page = catalog_->Next(Count, std::move(Inner));
            if (!Page.HasValue()) return Page.Failure();
            auto Entries = DecodeArchiveRecords(Page.Value().bytes_);
            if (!Entries.HasValue()) return Entries.Failure();
            return ArchivePage{std::move(Entries.Value()), Page.Value().end_};
        }

      private:
        std::unique_ptr<ImageArchiveCatalog> catalog_;
    };
    auto Catalog = ImageArchiveCatalog::Open(Path, [&](OperationContext Inner) {
        return Backend->Enumerate(Path.toUtf8().toStdString(), false, std::move(Inner));
    }, std::move(Context));
    if (!Catalog.HasValue()) return Catalog.Failure();
    return std::unique_ptr<IArchiveListing>(new Local(std::move(Catalog.Value())));
}
} // namespace hc::plugins
