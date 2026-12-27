#include "stdafx.h"
#include "browse.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/path/location.hpp"
#include "commonLibs/Qt/sha256.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QScopeGuard>
#include <QSet>
#include <QUuid>

namespace hc::remote::peer
{
namespace
{
using namespace policy;
using storage::ErrorCategory;
using Publish = Options::Publish;
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
Frame failed(quint64 Id, QString Code, ErrorCategory Category)
{
    return {Kind::Error, Id, 0, 0, Encode(Error{Category, Code}.Fields())};
}
Frame ok(quint64 Id, QCborMap Map = {}) { return {Kind::Response, Id, 0, 0, Encode(Map)}; }
QByteArray token(const QByteArray& Expected) { return crypto::Sha256::Hash(Expected).toHex(); }

std::optional<Path> locate(const QString& UriText, const QMap<int, QString>& Roots)
{
    auto L = Parse(UriText);
    if (!L || !UriText.startsWith("hc://") || Uri(*L) != UriText) return {};
    auto Name = QString::fromUtf8(QByteArray::fromPercentEncoding(
        QString::fromStdString(L->root_).section('/', 3).toUtf8()));
    if (Name.size() == 2) Name += '/';
    Path At;
    qsizetype Length = 0;
    for (auto I = Roots.begin(); I != Roots.end(); ++I) {
        auto Base = I.value();
        if (Length >= Base.size()) continue;
        auto Prefix = Base.endsWith('/') ? Base : Base + '/';
        if (!Name.startsWith(Prefix, Qt::CaseInsensitive) && Name.compare(Base, Qt::CaseInsensitive)) continue;
        Length = Base.size();
        At.root_ = I.key();
        At.segments_ = Name.mid(Prefix.size()).split('/', Qt::SkipEmptyParts);
    }
    for (const auto& H : L->nesting_) At.hops_ << QString::fromStdString(H.entry_);
    return Path::Parse(At.Fields());
}

QCborMap row(const QString& Name, qint64 Size, qint64 Modified, DWORD Attr, qint64 Created, int Root,
    const QByteArray& Expected)
{
    return {{1, Name.toUtf8()}, {2, Size}, {3, Modified}, {4, Attr & FILE_ATTRIBUTE_DIRECTORY ? 2 : 1},
        {5, qint64(Attr)}, {6, Created}, {7, Root}, {8, Expected}, {11, token(Expected)}};
}

QCborMap snapshot(const Resolved& Item, int Root, const QString& Name, DWORD* Code)
{
    FILE_BASIC_INFO Basic{};
    FILE_STANDARD_INFO Size{};
    if (!GetFileInformationByHandleEx(Item.object_, FileBasicInfo, &Basic, sizeof Basic)
        || !GetFileInformationByHandleEx(Item.object_, FileStandardInfo, &Size, sizeof Size)) {
        if (Code) *Code = GetLastError();
        return {};
    }
    auto Time = [](LARGE_INTEGER V) { return V.QuadPart / 10000 - 11644473600000LL; };
    return row(Name, Size.EndOfFile.QuadPart, Time(Basic.LastWriteTime), Basic.FileAttributes,
        Time(Basic.CreationTime), Root, Item.Expected());
}


QCborMap visibleRow(Authority& Auth, const Principal& Who, const Path& At, const Resolved& Target,
    const QString& Name, DWORD* Code = nullptr)
{
    auto Row = snapshot(Target, At.root_, Name, Code);
    if (Row.isEmpty() || At.segments_.isEmpty()) return Row;
    auto Original = Auth.Resolve(Who, At, Intent::Link, Code);
    if (!Original) return {};
    auto Link = snapshot(*Original, At.root_, Original->leaf_, Code);
    if (Link.isEmpty()) return {};
    if (!(Link.value(5).toInteger() & FILE_ATTRIBUTE_REPARSE_POINT)) return Row;
    // Display and mutation refer to the directory entry. A read still pins
    // and checks the resolved object, whose revision accompanies this row.
    Link.insert(10, Target.directory_);
    Link.insert(17, token(Target.Expected()));
    Link.insert(18, Target.id_);
    auto Actual = Target.actual_;
    if (Actual.startsWith("\\\\?\\")) Actual.remove(0, 4);
    if (Actual.size() >= 3 && Actual.at(1) == ':')
        Link.insert(9, "/" + QDir::fromNativeSeparators(Actual));
    return Link;
}

Frame ioFailure(quint64 Id, DWORD Code)
{
    return {Kind::Error, Id, 0, 0, Encode(FileError(Code).Fields())};
}

Frame nativeFailure(quint64 Id, const storage::Error& Error)
{
    auto Code = QString::fromStdString(Error.code_);
    const auto Native = Code.lastIndexOf("win32:");
    if (Native >= 0 && Code.mid(Native + 6).toUInt()) return ioFailure(Id, Code.mid(Native + 6).toUInt());
    if (Error.category_ == ErrorCategory::StaleRevision) return ioFailure(Id, ERROR_REVISION_MISMATCH);
    auto Fields = remote::Error{Error.category_, Code, Error.retryable_}.Fields();
    if (remote::Error::Parse(Fields)) return {Kind::Error, Id, 0, 0, Encode(Fields)};
    return failed(Id, "file.failed", Error.category_);
}

DWORD renameHandle(HANDLE File, HANDLE Parent, const QString& Name, bool Replace);

// Transfer only the previous destination's metadata to the uploaded stage.
// The data stream stays on the same file ID through publication.
Frame overwrite(quint64 Id, Resolved& Source, Resolved& Target, std::stop_token Stop, const Publish& Emit)
{
    FILE_BASIC_INFO Old{}, New{};
    if (!GetFileInformationByHandleEx(Target.object_, FileBasicInfo, &Old, sizeof Old)
        || !GetFileInformationByHandleEx(Source.object_, FileBasicInfo, &New, sizeof New)) return ioFailure(Id, GetLastError());
    if ((Old.FileAttributes | New.FileAttributes) & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
    auto Path = Target.actual_;
    if (Path.startsWith("\\\\?\\UNC\\")) Path = "\\\\" + Path.mid(8);
    else if (Path.startsWith("\\\\?\\")) Path.remove(0, 4);
    const auto Kind = Path.startsWith("\\\\") ? storage::LocatorKind::Smb : storage::LocatorKind::Local;
    storage::Locator At{Kind, Path.toStdString()};
    auto Reader = storage::MakeNativeReadProvider(Kind);
    auto Writer = storage::MakeNativeWritableStorage(Kind, Reader);
    storage::OperationContext C;
    std::stop_source Cancel;
    auto Interrupt = [&] { Cancel.request_stop(); };
    std::stop_callback User(Stop, Interrupt);
    std::stop_callback Revoked(Source.stop_, Interrupt);
    C.stopToken_ = Cancel.get_token();
    auto Existing = Writer->Inspect(At, C);
    if (!Existing.HasValue()) return nativeFailure(Id, Existing.Failure());
    if (!Existing.Value() || !Existing.Value()->id_.revision_) return ioFailure(Id, ERROR_REVISION_MISMATCH);
    auto Next = GetTickCount64() + 1000;
    auto Progress = [&] {
        if (C.stopToken_.stop_requested()) return false;
        if (GetTickCount64() < Next) return true;
        Next = GetTickCount64() + 1000;
        return Emit({{1, "fs.progress"}});
    };
    if (Old.FileAttributes & FILE_ATTRIBUTE_READONLY) return ioFailure(Id, ERROR_WRITE_PROTECT);
    auto Extras = storage::CopyNativeReplacementExtras(*Existing.Value(), Source.object_, C, Progress);
    if (!Extras.HasValue()) return nativeFailure(Id, Extras.Failure());
    FILE_BASIC_INFO Metadata{};
    Metadata.CreationTime = Old.CreationTime;
    Metadata.LastWriteTime = New.LastWriteTime;
    Metadata.FileAttributes = Old.FileAttributes & (FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    if (!Metadata.FileAttributes) Metadata.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    if (!SetFileInformationByHandle(Source.object_, FileBasicInfo, &Metadata, sizeof Metadata)) return ioFailure(Id, GetLastError());
    if (Target.held_.empty() || Target.object_ != Target.held_.back().value_) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
    QByteArray Revision;
    if (paths::identity(Target.object_, &Revision, true) != Target.id_ || Revision != Target.revision_)
        return ioFailure(Id, ERROR_REVISION_MISMATCH);
    if (C.stopToken_.stop_requested()) return ioFailure(Id, ERROR_OPERATION_ABORTED);
    Target.held_.pop_back();
    Target.object_ = nullptr;
    auto Code = renameHandle(Source.object_, Target.parent_, Target.leaf_, true);
    return Code ? ioFailure(Id, Code) : ok(Id);
}

DWORD renameHandle(HANDLE File, HANDLE Parent, const QString& Name, bool Replace)
{
    QByteArray Buffer(sizeof(FILE_RENAME_INFO) + Name.size() * 2, 0);
    auto Info = reinterpret_cast<FILE_RENAME_INFO*>(Buffer.data());
    Info->ReplaceIfExists = Replace;
    Info->RootDirectory = Parent;
    Info->FileNameLength = DWORD(Name.size() * 2);
    memcpy(Info->FileName, Name.utf16(), Info->FileNameLength);
    using SetFn = NTSTATUS(NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);
    static auto Set = reinterpret_cast<SetFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetInformationFile"));
    IO_STATUS_BLOCK Result{};
    if (!Set) return ERROR_NOT_SUPPORTED;
    auto Status = Set(File, &Result, Info, ULONG(Buffer.size()), FILE_INFORMATION_CLASS(10));
    return Status < 0 ? paths::dosError(Status) : ERROR_SUCCESS;
}

struct Listing
{
    QString uri_;
    Resolved held_;
    std::unique_ptr<storage::IEntryCursor> cursor_;
};
struct Stage
{
    Resolved held_;
    Handle created_;
    QString uri_;
    std::mutex lock_;
    HANDLE File() const { return created_ ? created_.value_ : held_.object_; }
};
struct Upload
{
    std::shared_ptr<Stage> stage_;
    qint64 offset_, end_;
};
struct Download
{
    QByteArray data_;
    quint64 begin_;
    QString epoch_;
    std::stop_token stop_;
    bool ended_ = false;
};
struct Session
{
    std::mutex mutex_;
    QHash<QString, std::shared_ptr<Listing>> lists_;
    QHash<QString, std::shared_ptr<Stage>> files_;
    struct Ownership {
        QString uri_;
        QByteArray id_;
        std::weak_ptr<Stage> open_;
    };
    QList<Ownership> owned_; // oldest first, accessed under mutex_
    bool Owns(const QString& Uri, const QByteArray& Id) const
    {
        return std::any_of(owned_.cbegin(), owned_.cend(), [&](const auto& E) { return E.uri_ == Uri && E.id_ == Id; });
    }
    void Track(const std::shared_ptr<Stage>& File, const QByteArray& Id)
    {
        if (Id.isEmpty() || (!File->created_ && !Owns(File->uri_, Id))) return;
        owned_.removeIf([&](const auto& E) { return E.uri_ == File->uri_; });
        owned_.append(Ownership{File->uri_, Id, File});
        if (owned_.size() > 128) {
            auto Old = std::find_if(owned_.begin(), owned_.end(), [](const auto& E) { return E.open_.expired(); });
            if (Old != owned_.end()) owned_.erase(Old);
        }
    }
    void Forget(const QString& Uri, const QByteArray& Id)
    {
        std::lock_guard Guard(mutex_);
        owned_.removeIf([&](const auto& E) { return E.uri_ == Uri && E.id_ == Id; });
    }
    QHash<quint64, Upload> uploads_;
    QHash<quint64, Download> reads_;
    QHash<qint64, std::shared_ptr<Handle>> copyPins_;
    struct Member {
        Resolved pin_;
        std::shared_ptr<storage::IStorageProvider> reader_;
        std::shared_ptr<storage::IReadStream> stream_;
        QString uri_;
        quint64 position_ = 0;
        std::mutex mutex_;
    };
    QHash<qint64, std::shared_ptr<Member>> members_;
};

// One completion port for all subscriptions. Only the port thread issues
// requests or retires OVERLAPPED buffers, including after CancelIoEx.
class Watches
{
    using Wake = std::stop_callback<std::function<void()>>;
    struct Subscription
    {
        Resolved held_;
        Handle directory_;
        std::stop_token stop_;
        std::unique_ptr<Wake> cancel_, revoked_;
        Options::Publish emit_;
        Options::Finish finish_;
        quint64 id_ = 0, due_ = 0;
        bool armed_ = false, closing_ = false, refresh_ = false;
        OVERLAPPED op_{};
        alignas(DWORD) char data_[65536];
        QSet<QString> changed_, deleted_;

        bool Arm()
        {
            op_ = {};
            return ReadDirectoryChangesW(directory_.value_, data_, sizeof data_, FALSE,
                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE |
                FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_ATTRIBUTES, nullptr, &op_, nullptr);
        }

        void Add(DWORD Size)
        {
            if (!due_) due_ = GetTickCount64() + 100;
            if (!Size || Size > sizeof data_) refresh_ = true;
            for (DWORD Pos = 0; !refresh_;) {
                constexpr auto Header = offsetof(FILE_NOTIFY_INFORMATION, FileName);
                if (Pos > Size || Size - Pos < Header) { refresh_ = true; break; }
                auto Info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(data_ + Pos);
                if (Info->FileNameLength > Size - Pos - Header || Info->FileNameLength % 2) { refresh_ = true; break; }
                auto Name = QString::fromWCharArray(Info->FileName, Info->FileNameLength / 2);
                if (paths::component(Name, true)) {
                    if (Info->Action == FILE_ACTION_REMOVED || Info->Action == FILE_ACTION_RENAMED_OLD_NAME) {
                        changed_.remove(Name);
                        deleted_.insert(Name);
                    } else {
                        deleted_.remove(Name);
                        changed_.insert(Name);
                    }
                }
                if (deleted_.size() + changed_.size() > 1024) refresh_ = true;
                if (!Info->NextEntryOffset) break;
                if (Info->NextEntryOffset > Size - Pos || Info->NextEntryOffset % 4) { refresh_ = true; break; }
                Pos += Info->NextEntryOffset;
            }
        }

        void Deliver()
        {
            // Directory notifications are hints. The consumer resolves each
            // changed entry with fs.stat before displaying it.
            if (refresh_) { deleted_.clear(); changed_.clear(); }
            bool Sent = (changed_.isEmpty() && deleted_.isEmpty() && !refresh_)
                || emit_({{1, "fs.changed"}, {2, QCborArray::fromStringList(changed_.values())},
                    {3, QCborArray::fromStringList(deleted_.values())}, {4, refresh_}});
            due_ = Sent ? 0 : GetTickCount64() + 100;
            refresh_ = !Sent;
            deleted_.clear();
            changed_.clear();
        }
    };
    Handle port_{CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1)};
    std::mutex mutex_;
    QList<std::shared_ptr<Subscription>> waiting_;
    std::jthread thread_;

    void Run(std::stop_token Stop)
    {
        QHash<OVERLAPPED*, std::shared_ptr<Subscription>> Live;
        DWORD Timeout = INFINITE;
        for (;;) {
            DWORD Size{};
            ULONG_PTR Key{};
            OVERLAPPED* Op{};
            auto Ok = GetQueuedCompletionStatus(port_.value_, &Size, &Key, &Op, Timeout);
            auto Code = GetLastError();
            if (auto S = Live.value(Op)) {
                if (!S->closing_ && (Ok || Code == ERROR_NOTIFY_ENUM_DIR)) {
                    S->Add(Ok ? Size : 0);
                    if (!S->Arm()) S->closing_ = true;
                } else S->closing_ = true;
                if (S->closing_) {
                    Live.remove(Op);
                    S->finish_(failed(S->id_, S->stop_.stop_requested() ? "cancel" : "watch.closed",
                        S->stop_.stop_requested() ? ErrorCategory::Cancelled : ErrorCategory::Unavailable));
                }
            }
            QList<std::shared_ptr<Subscription>> New;
            {
                std::lock_guard Guard(mutex_);
                New.swap(waiting_);
            }
            for (auto& S : New) {
                if (Stop.stop_requested() || S->stop_.stop_requested() || !S->Arm()) {
                    S->finish_(failed(S->id_, "watch.unavailable", ErrorCategory::Unavailable));
                    continue;
                }
                Live.insert(&S->op_, S);
                S->due_ = GetTickCount64();
            }
            Timeout = INFINITE;
            for (auto& S : Live) {
                if (S->closing_) continue;
                bool Close = Stop.stop_requested() || S->stop_.stop_requested() || S->held_.stop_.stop_requested();
                if (!Close && S->due_) {
                    auto Now = GetTickCount64();
                    if (Now >= S->due_) {
                        if (!S->armed_) S->armed_ = S->emit_({{1, "fs.watch"}});
                        if (!S->armed_) S->due_ = Now + 100;
                        else S->Deliver();
                    }
                    if (S->due_) Timeout = std::min(Timeout, DWORD(S->due_ > Now ? S->due_ - Now : 0));
                }
                if (Close) {
                    S->closing_ = true;
                    CancelIoEx(S->directory_.value_, &S->op_);
                }
            }
            if (Stop.stop_requested() && Live.isEmpty()) return;
        }
    }

public:
    ~Watches()
    {
        thread_.request_stop();
        if (port_) PostQueuedCompletionStatus(port_.value_, 0, 0, nullptr);
    }

    bool Subscribe(std::shared_ptr<Authority> Auth, const Principal& Who, const Path& At, quint64 Id,
        std::stop_token Stop, Options::Publish Emit, Options::Finish Finish)
    {
        if (!port_) return false;
        auto Folder = Auth->Resolve(Who, At, Intent::List);
        if (!Folder) return false;
        auto S = std::make_shared<Subscription>();
        // ReOpenFile can reject directory handles. Keep the policy handle
        // alive and match the asynchronous handle before arming any I/O.
        S->directory_ = Handle(CreateFileW(Folder->actual_.toStdWString().c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!S->directory_ || paths::identity(S->directory_.value_, nullptr, true) != Folder->id_
            || !CreateIoCompletionPort(S->directory_.value_, port_.value_, 0, 1)) return false;
        S->held_ = std::move(*Folder);
        S->id_ = Id;
        S->stop_ = Stop;
        S->emit_ = std::move(Emit);
        S->finish_ = std::move(Finish);
        auto Signal = [Port = port_.value_] { PostQueuedCompletionStatus(Port, 0, 0, nullptr); };
        S->cancel_ = std::make_unique<Wake>(Stop, Signal);
        S->revoked_ = std::make_unique<Wake>(S->held_.stop_, Signal);
        std::lock_guard Guard(mutex_);
        if (!thread_.joinable()) thread_ = std::jthread([this](std::stop_token End) { Run(End); });
        waiting_.append(S);
        Signal();
        return true;
    }
};
}

struct Browse::State
{
    Watches watches_;
    Lookup find_;
    ArchiveCursor archive_;
    Members members_;
    std::shared_ptr<Vault> vault_;
    std::mutex mutex_;
    QHash<QByteArray, std::shared_ptr<Session>> sessions_;

    Frame List(Authority& Auth, Session& S, const Principal& Who, quint64 Id, const QCborMap& M,
        const QString& UriText, std::stop_token Stop, const Publish& Emit)
    {
        auto Roots = Auth.Locations(Who);
        auto Full = Parse(UriText);
        auto Epoch = QString::number(Who.generation_);
        if (!Full || !UriText.startsWith("hc://")) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
        if (UriText.endsWith('/')) {
            QCborArray Rows;
            for (auto I = Roots.begin(); I != Roots.end(); ++I) {
                if (Stop.stop_requested()) return failed(Id, "cancel", ErrorCategory::Cancelled);
                // Resolve the volume label and capacity only on an explicit
                // request for this drive. Offline mappings stay navigable.
                auto Base = I.value().left(2) + "\\";
                auto Drive = row(I.value().left(2), 0, 0, FILE_ATTRIBUTE_DIRECTORY, 0, I.key(), {});
                Drive.insert(12, I.value());
                Drive.insert(14, int(GetDriveTypeW(Base.toStdWString().c_str())));
                Rows.append(Drive);
            }
            if (!Emit({{1, "fs.list"}, {2, Rows}})) return ioFailure(Id, ERROR_OPERATION_ABORTED);
            return ok(Id, {{1, Epoch}, {2, ""}});
        }
        auto At = locate(UriText, Roots);
        const bool Archive = At && (!At->hops_.isEmpty() || M.value(5).toBool());
        auto Count = M.value(3).toInteger(256);
        auto Cursor = M.value(4).toString();
        if (!At) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
        if (Count < 0 || Count > 256) return failed(Id, "file.range", ErrorCategory::InvalidRequest);
        storage::OperationContext Context;
        Context.workerRead_ = true;
        Context.stopToken_ = Stop;
        std::shared_ptr<Listing> L;
        if (Cursor.isEmpty()) {
            DWORD Code{};
            auto Folder = Auth.Resolve(Who, *At, Archive ? Intent::Pin : Intent::List, &Code);
            if (!Folder) return ioFailure(Id, Code);
            if (Archive && Folder->directory_) return failed(Id, "file.directory", ErrorCategory::InvalidRequest);
            L = std::make_shared<Listing>();
            L->uri_ = UriText;
            L->held_ = std::move(*Folder);
            if (!Archive) L->cursor_ = storage::NativeDirectoryCursor(L->held_.object_,
                {storage::LocatorKind::Local, L->held_.actual_.toStdString()});
            else if (archive_) {
                auto Hops = At->hops_;
                if (M.value(5).toBool()) Hops << QString();
                L->cursor_ = archive_(Who, Auth, L->held_, Hops, Context);
                if (Stop.stop_requested()) return failed(Id, "cancel", ErrorCategory::Cancelled);
            }
            if (!L->cursor_) return failed(Id, "permission.unsupported", ErrorCategory::Unsupported);
            Cursor = uuid();
        } else {
            std::lock_guard Lock(S.mutex_);
            L = S.lists_.take(Cursor);
            if (!Count) return ok(Id);
            if (!L || L->uri_ != UriText || M.value(2).toString() != Epoch) return failed(Id, "stream.stale", ErrorCategory::StaleRevision);
        }
        auto Page = L->cursor_->Next(size_t(Count), Context).get();
        if (!Page.HasValue()) return nativeFailure(Id, Page.Failure());
        QCborArray Rows;
        for (const auto& Item : Page.Value().entries_) {
            if (Stop.stop_requested() || L->held_.stop_.stop_requested()) return failed(Id, "cancel", ErrorCategory::Cancelled);
            auto Name = QString::fromStdString(Item.name_);
            if (!paths::component(Name, true)) continue;
            auto Revision = Item.hints_.find("handleRevision");
            if (Archive) {
                if (Item.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) continue;
                Rows.append(row(Name, Item.size_, Item.modifiedUtcMs_, Item.attributes_, Item.createdUtcMs_, At->root_,
                    L->held_.Expected()));
            } else if (Revision == Item.hints_.end() || (Item.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) {
                auto Child = *At;
                Child.segments_ << Name;
                auto Checked = Auth.Resolve(Who, Child, Intent::Inspect);
                if (!Checked) continue;
                auto Value = visibleRow(Auth, Who, Child, *Checked, Name);
                if (!Value.isEmpty()) Rows.append(Value);
            } else Rows.append(row(Name, Item.size_, Item.modifiedUtcMs_, Item.attributes_, Item.createdUtcMs_,
                At->root_, QByteArray::fromStdString(Revision->second)));
        }
        // Opt-in keeps old callers working. Relays validate only the outer frame,
        // and the consuming endpoint validates the entire inner map before use.
        QCborValue Payload = M.value(6).toBool() ? QCborValue(Encode({{1, Rows}})) : QCborValue(Rows);
        if (!Emit({{1, "fs.list"}, {2, Payload}})) return ioFailure(Id, ERROR_OPERATION_ABORTED);
        if (!Page.Value().end_) {
            std::lock_guard Lock(S.mutex_);
            if (S.lists_.size() >= 32) return failed(Id, "limit", ErrorCategory::BudgetExceeded);
            S.lists_.insert(Cursor, L);
        } else Cursor.clear();
        return ok(Id, {{1, Epoch}, {2, Cursor}});
    }
    Frame Write(Authority& Auth, Session& S, const Principal& Who, quint64 Id, const QCborMap& M,
        const QString& UriText, const Path& At)
    {
        DWORD Code{};
        auto Action = M.value(3).toInteger();
        auto Epoch = QString::number(Who.generation_);
        if (Action == 4 || Action == 1 || Action == 7) {
            auto Place = Auth.Resolve(Who, At, Action == 7 ? Intent::Write : Intent::Create, &Code);
            if (!Place) return ioFailure(Id, Code);
            if (Place->stop_.stop_requested()) return ioFailure(Id, ERROR_OPERATION_ABORTED);
            auto File = std::make_shared<Stage>();
            File->held_ = std::move(*Place);
            File->uri_ = UriText;
            if (Action == 4) {
                auto Created = paths::relative(File->held_.parent_, File->held_.leaf_, 0, true, true, nullptr, true, false, false, &Code);
                return Created ? ok(Id) : ioFailure(Id, Code);
            }
            if (!At.segments_.last().endsWith(".hc-part")) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
            if (Action == 1) {
                File->created_ = paths::relative(File->held_.parent_, File->held_.leaf_, FILE_WRITE_DATA | DELETE, false, true, nullptr, true, false, false, &Code);
                if (!File->created_) return ioFailure(Id, Code);
            } else if (File->held_.directory_ || token(File->held_.Expected()) != M.value(5).toByteArray())
                return ioFailure(Id, ERROR_REVISION_MISMATCH);
            auto Identity = Action == 1 ? paths::identity(File->File(), nullptr, true) : File->held_.id_;
            std::unique_lock Lock(S.mutex_);
            if (S.files_.size() >= 32 || Identity.isEmpty()) {
                Lock.unlock();
                if (File->created_) {
                    FILE_DISPOSITION_INFO Delete{TRUE};
                    SetFileInformationByHandle(File->File(), FileDispositionInfo, &Delete, sizeof Delete);
                }
                if (Identity.isEmpty()) return ioFailure(Id, ERROR_GEN_FAILURE);
                return failed(Id, "limit", ErrorCategory::BudgetExceeded);
            }
            auto Key = uuid();
            S.Track(File, Identity);
            S.files_.insert(Key, File);
            return ok(Id, {{1, Epoch}, {2, Key}});
        }
        if (Action == 5) {
            auto File = Auth.Resolve(Who, At, Intent::Rename, &Code);
            if (!File) return ioFailure(Id, Code);
            if (!Auth.Allows(Who, Right::Permanent)) {
                std::lock_guard Guard(S.mutex_);
                if (!S.Owns(UriText, File->id_)) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
            }
            if (File->stop_.stop_requested()) return ioFailure(Id, ERROR_OPERATION_ABORTED);
            if (token(File->Expected()) != M.value(5).toByteArray()) return ioFailure(Id, ERROR_REVISION_MISMATCH);
            FILE_DISPOSITION_INFO Delete{TRUE};
            if (!SetFileInformationByHandle(File->object_, FileDispositionInfo, &Delete, sizeof Delete)) {
                Code = GetLastError();
                FILE_BASIC_INFO Basic{};
                if (Code == ERROR_ACCESS_DENIED && GetFileInformationByHandleEx(File->object_, FileBasicInfo, &Basic, sizeof Basic)
                    && (Basic.FileAttributes & FILE_ATTRIBUTE_READONLY) && !(Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    Code = ERROR_WRITE_PROTECT;
                return ioFailure(Id, Code);
            }
            S.Forget(UriText, File->id_);
            return ok(Id);
        }
        auto Key = M.value(4).toString();
        std::shared_ptr<Stage> File;
        {
            std::lock_guard Lock(S.mutex_);
            File = S.files_.value(Key);
            if (!File || File->uri_ != UriText || File->held_.stop_.stop_requested() || M.value(2).toString() != Epoch)
                return failed(Id, "stream.stale", ErrorCategory::StaleRevision);
            if (Action == 2) {
                auto Offset = M.value(5).toInteger(-1), Count = M.value(6).toInteger();
                if (Offset < 0 || Count < 1 || Count > FileWindow || Offset > INT64_MAX - Count || S.uploads_.size() >= 16)
                    return failed(Id, "file.range", ErrorCategory::InvalidRequest);
                S.uploads_.insert(Id, {File, Offset, Offset + Count});
                return {Kind::Open, Id, Id, quint64(Offset), Encode({{2, Count}, {5, "receive"}})};
            }
            if (Action != 3 && Action != 6) return failed(Id, "file.action", ErrorCategory::InvalidRequest);
            if (Action == 3 && File.use_count() > 2) return failed(Id, "file.busy", ErrorCategory::InvalidRequest);
            S.files_.remove(Key);
        }
        QByteArray Identity;
        {
            std::lock_guard Guard(File->lock_);
            if (Action == 6) return ok(Id);
            if (M.value(9).toBool(true) && !FlushFileBuffers(File->File())) return ioFailure(Id, GetLastError());
            if (!M.contains(8)) return ok(Id);
            Identity = paths::identity(File->File(), nullptr, true);
        }
        // Final write time and revision settle at handle close. Verify that
        // each reopen still names our stage before applying or returning it.
        File.reset();
        const auto Time = M.value(8).toInteger(-2);
        if (Time < -1 || Time > INT64_MAX / 10000 - 11644473600000LL)
            return failed(Id, "file.attrs", ErrorCategory::InvalidRequest);
        if (Time >= 0) {
            auto Stage = Auth.Resolve(Who, At, Intent::Metadata, &Code);
            if (!Stage) return ioFailure(Id, Code);
            if (Stage->id_ != Identity || Stage->stop_.stop_requested()) return ioFailure(Id, ERROR_REVISION_MISMATCH);
            FILE_BASIC_INFO Basic{};
            Basic.LastWriteTime.QuadPart = (Time + 11644473600000LL) * 10000;
            if (!SetFileInformationByHandle(Stage->object_, FileBasicInfo, &Basic, sizeof Basic)) return ioFailure(Id, GetLastError());
        }
        auto Stage = Auth.Resolve(Who, At, Intent::Link, &Code);
        if (!Stage) return ioFailure(Id, Code);
        if (Stage->id_ != Identity || Stage->stop_.stop_requested()) return ioFailure(Id, ERROR_REVISION_MISMATCH);
        auto Row = snapshot(*Stage, At.root_, Stage->leaf_, &Code);
        return Row.isEmpty() ? ioFailure(Id, Code) : ok(Id, {{1, Epoch}, {2, Row}});
    }

    Frame Input(Session& S, const Frame& F)
    {
        auto Id = F.request_;
        std::unique_lock Guard(S.mutex_);
        auto I = S.uploads_.find(Id);
        if (I == S.uploads_.end() || I->stage_->held_.stop_.stop_requested() || F.seq_ != quint64(I->offset_))
            return failed(Id, "stream.stale", ErrorCategory::StaleRevision);
        if (F.kind_ == Kind::End) {
            bool Complete = I->offset_ == I->end_;
            S.uploads_.erase(I);
            return Complete ? ok(Id) : failed(Id, "stream.incomplete", ErrorCategory::InvalidRequest);
        }
        if (F.kind_ != Kind::Data || F.body_.size() > I->end_ - I->offset_) return failed(Id, "file.range", ErrorCategory::InvalidRequest);
        auto File = I->stage_;
        I->offset_ += F.body_.size();
        Guard.unlock();
        std::lock_guard Lock(File->lock_);
        LARGE_INTEGER Offset{};
        Offset.QuadPart = F.seq_;
        DWORD Count{};
        if (!SetFilePointerEx(File->File(), Offset, nullptr, FILE_BEGIN)
            || !WriteFile(File->File(), F.body_.constData(), DWORD(F.body_.size()), &Count, nullptr)) return ioFailure(Id, GetLastError());
        if (Count != F.body_.size()) return ioFailure(Id, ERROR_WRITE_FAULT);
        return {Kind::Credit, Id, F.stream_, F.seq_ + Count, Encode({{1, qint64(Count)}})};
    }

    Frame Execute(const Principal& Who, const Frame& F, std::stop_token Stop, const Publish& Emit)
    {
        auto Id = F.request_;
        auto Auth = find_(Who);
        if (!Auth || !Auth->Allows(Who, Right::Read)) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
        std::shared_ptr<Session> State;
        {
            std::lock_guard Lock(mutex_);
            if (Stop.stop_requested()) return failed(Id, "cancel", ErrorCategory::Cancelled);
            auto& Slot = sessions_[Who.session_];
            if (!Slot) Slot = std::make_shared<Session>();
            State = Slot;
        }
        auto& S = *State;
        if (F.kind_ != Kind::Request) return Input(S, F);
        auto R = Request::Parse(F.Fields());
        if (!R) return failed(Id, "protocol.version", ErrorCategory::InvalidRequest);
        auto M = R->args_;
        auto Text = M.value(1).toString();
        auto Op = R->op_;
        DWORD Code{};
        if (Op == "fs.list") return List(*Auth, S, Who, Id, M, Text, Stop, Emit);
        auto Roots = Auth->Locations(Who);
        auto At = locate(Text, Roots);
        if (At && !At->hops_.isEmpty() && members_ && (Op == "fs.stat" || Op == "fs.read")) {
            const auto Key = M.value(6).toInteger();
            const auto Offset = M.value(3).toInteger(-1);
            const auto Count = M.value(4).toInteger(-1);
            auto Epoch = QString::number(Who.generation_);
            std::shared_ptr<Session::Member> File;
            if (Op == "fs.read") {
                if (Offset < 0 || Count < 0 || Count > FileWindow) return ioFailure(Id, ERROR_INVALID_PARAMETER);
                std::lock_guard Lock(S.mutex_);
                File = S.members_.value(Key);
                if (File && File->uri_ != Text) return ioFailure(Id, ERROR_REVISION_MISMATCH);
                if (!Count) {
                    S.members_.remove(Key);
                    return ok(Id);
                }
            }
            storage::OperationContext C;
            C.stopToken_ = Stop;
            C.maxReadBytes_ = FileWindow;
            if (!File) {
                auto Pinned = Auth->Resolve(Who, *At, Intent::Pin, &Code);
                if (!Pinned) return ioFailure(Id, Code);
                File = std::make_shared<Session::Member>();
                File->uri_ = Text;
                File->pin_ = std::move(*Pinned);
                storage::Locator Member;
                File->reader_ = members_(Who, *Auth, File->pin_, Member);
                if (!File->reader_) return failed(Id, "permission.unsupported", ErrorCategory::Unsupported);
                auto Item = File->reader_->Resolve(Member, C).get();
                if (!Item.HasValue()) return nativeFailure(Id, Item.Failure());
                auto& E = Item.Value();
                if (E.locator_ != Member || (E.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) || File->pin_.stop_.stop_requested())
                    return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
                if (Op == "fs.stat") return ok(Id, {{1, Epoch}, {2, row(QString::fromStdString(E.name_), E.size_,
                    E.modifiedUtcMs_, E.attributes_, E.createdUtcMs_, At->root_, File->pin_.Expected())}});
                if (token(File->pin_.Expected()) != M.value(5).toByteArray()) return ioFailure(Id, ERROR_REVISION_MISMATCH);
                auto Stream = File->reader_->OpenRead(E.id_, C).get();
                if (!Stream.HasValue()) return nativeFailure(Id, Stream.Failure());
                File->stream_ = Stream.Value();
                std::lock_guard Lock(S.mutex_);
                if (S.members_.size() >= 16 || S.members_.contains(Key)) return failed(Id, "limit", ErrorCategory::BudgetExceeded);
                S.members_.insert(Key, File);
            }
            std::lock_guard Guard(File->mutex_);
            // A stream that failed stays failed. The next request opens a new one, for example with the password it asked for.
            const auto Drop = [&](const storage::Error& Reason) {
                std::lock_guard Lock(S.mutex_);
                if (S.members_.value(Key) == File) S.members_.remove(Key);
                return nativeFailure(Id, Reason);
            };
            if (File->pin_.stop_.stop_requested() || token(File->pin_.Expected()) != M.value(5).toByteArray())
                return ioFailure(Id, ERROR_REVISION_MISMATCH);
            if (quint64(Offset) != File->position_) {
                auto Seek = File->stream_->Seek(Offset, C).get();
                if (!Seek.HasValue()) return Drop(Seek.Failure());
                File->position_ = Offset;
            }
            auto Read = File->stream_->Read(size_t(Count), C).get();
            if (!Read.HasValue()) return Drop(Read.Failure());
            const auto& Data = Read.Value().bytes_;
            if (Data.empty() || Data.size() > Count || File->pin_.stop_.stop_requested()) return ioFailure(Id, ERROR_REVISION_MISMATCH);
            File->position_ += Data.size();
            QByteArray Bytes(reinterpret_cast<const char*>(Data.data()), Data.size());
            std::lock_guard Lock(S.mutex_);
            if (S.reads_.size() >= 16) return failed(Id, "limit", ErrorCategory::BudgetExceeded);
            S.reads_.insert(Id, {Bytes, quint64(Offset), Epoch, File->pin_.stop_});
            return {Kind::Open, Id, Id, quint64(Offset), Encode({{2, Bytes.size()}, {5, "send"}})};
        }
        if (!At || !At->hops_.isEmpty()) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
        if (Op == "fs.watch") return failed(Id, "watch.unavailable", ErrorCategory::Unavailable);
        if (Op == "fs.unlock") {
            // Whether the password fits is known only when the archive is read again.
            const auto Bytes = M.value(2).toByteArray();
            if (!vault_) return failed(Id, "permission.unsupported", ErrorCategory::Unsupported);
            if (M.size() != 2 || !M.value(2).isByteArray() || Bytes.size() > 4 * 4096 || Bytes.contains('\0'))
                return failed(Id, "protocol.version", ErrorCategory::InvalidRequest);
            auto Archive = Auth->Resolve(Who, *At, Intent::Pin, &Code);
            if (!Archive) return ioFailure(Id, Code);
            if (Archive->directory_) return failed(Id, "file.directory", ErrorCategory::InvalidRequest);
            vault_->Keep(Who.session_, Archive->actual_, storage::Password(Bytes.toStdString()));
            return ok(Id);
        }
        auto Epoch = QString::number(Who.generation_);
        if (Op == "fs.stat") {
            auto Item = Auth->Resolve(Who, *At, Intent::Inspect, &Code);
            if (!Item) return ioFailure(Id, Code);
            if (M.value(7).toBool() && At->segments_.isEmpty()) {
                auto Base = Roots[At->root_].left(2);
                auto Drive = row(Base, 0, 0, FILE_ATTRIBUTE_DIRECTORY, 0, At->root_, Item->Expected());
                wchar_t Label[261]{};
                GetVolumeInformationByHandleW(Item->object_, Label, 261, nullptr, nullptr, nullptr, nullptr, 0);
                Drive.insert(12, Roots[At->root_]);
                Drive.insert(13, QString::fromWCharArray(Label));
                Drive.insert(14, int(GetDriveTypeW((Base + "\\").toStdWString().c_str())));
                ULARGE_INTEGER Free{}, Total{};
                if (GetDiskFreeSpaceExW(Item->actual_.toStdWString().c_str(), &Free, &Total, nullptr)) {
                    Drive.insert(15, qint64(Free.QuadPart));
                    Drive.insert(16, qint64(Total.QuadPart));
                }
                return ok(Id, {{1, Epoch}, {2, Drive}});
            }
            auto Row = visibleRow(*Auth, Who, *At, *Item, At->segments_.isEmpty() ? Roots[At->root_] : Item->leaf_, &Code);
            if (Row.isEmpty()) return ioFailure(Id, Code);
            return ok(Id, {{1, Epoch}, {2, Row}});
        }
        if (Op == "fs.read" || Op == "fs.hash") {
            auto Hash = Op == "fs.hash";
            auto FileId = M.value(6).toInteger();
            if (!Hash && M.value(4).toInteger(-1) == 0) {
                std::lock_guard Guard(S.mutex_);
                S.copyPins_.remove(FileId);
                return ok(Id);
            }
            auto Item = Auth->Resolve(Who, *At, Intent::Read, &Code);
            if (!Item) return ioFailure(Id, Code);
            if (Item->directory_) return failed(Id, "file.directory", ErrorCategory::InvalidRequest);
            const bool Live = !Hash && !M.value(7).toBool() && M.value(8).toByteArray() == Item->id_;
            if (!Live && token(Item->Expected()) != M.value(5).toByteArray())
                return failed(Id, "save.changed", ErrorCategory::StaleRevision);
            if (!Hash && M.value(7).toBool()) {
                auto Pin = std::make_shared<Handle>(ReOpenFile(Item->object_, GENERIC_READ, FILE_SHARE_READ, 0));
                if (!*Pin) return ioFailure(Id, GetLastError());
                std::lock_guard Guard(S.mutex_);
                if (!S.copyPins_.contains(FileId) && S.copyPins_.size() >= 32)
                    return failed(Id, "limit", ErrorCategory::BudgetExceeded);
                S.copyPins_.insert(FileId, Pin);
            }
            LARGE_INTEGER Size{}, Offset{};
            if (!GetFileSizeEx(Item->object_, &Size)) return ioFailure(Id, GetLastError());
            Offset.QuadPart = Hash ? 0 : M.value(3).toInteger(-1);
            auto Count = Hash ? M.value(6).toInteger(Size.QuadPart) : M.value(4).toInteger();
            if (Offset.QuadPart < 0 || Count < 0 || (!Hash && Count > FileWindow))
                return failed(Id, "file.range", ErrorCategory::InvalidRequest);
            if (Count > Size.QuadPart - Offset.QuadPart) {
                if (!Live) return ioFailure(Id, ERROR_REVISION_MISMATCH);
                Count = std::max<qint64>(0, Size.QuadPart - Offset.QuadPart);
            }
            if (Count && !SetFilePointerEx(Item->object_, Offset, nullptr, FILE_BEGIN)) return ioFailure(Id, GetLastError());
            QByteArray Bytes(Hash ? MaxData : Count, Qt::Uninitialized);
            crypto::Sha256 Digest;
            for (qint64 I = 0; I < Count;) {
                DWORD Got{};
                if (Stop.stop_requested() || Item->stop_.stop_requested()) return ioFailure(Id, ERROR_OPERATION_ABORTED);
                if (!ReadFile(Item->object_, Bytes.data() + (Hash ? 0 : I), DWORD(std::min<qint64>(MaxData, Count - I)),
                    &Got, nullptr)) return ioFailure(Id, GetLastError());
                if (!Got) {
                    if (!Live) return ioFailure(Id, ERROR_REVISION_MISMATCH);
                    Count = I;
                    Bytes.resize(I);
                    break;
                }
                I += Got;
                if (Hash) {
                    Digest.AddData(QByteArrayView(Bytes.constData(), Got));
                    if (!(I % (32 << 20)) && !Emit({{1, "fs.progress"}})) return ioFailure(Id, ERROR_OPERATION_ABORTED);
                }
            }
            QByteArray Revision;
            if (paths::identity(Item->object_, &Revision, true) != Item->id_ || (!Live && Revision != Item->revision_))
                return failed(Id, "save.changed", ErrorCategory::StaleRevision);
            if (Hash) return ok(Id, {{1, Epoch}, {2, Digest.Result().toHex()}});
            if (!Count) return ok(Id, {{1, Epoch}});
            std::lock_guard Lock(S.mutex_);
            if (S.reads_.size() >= 16) return failed(Id, "limit", ErrorCategory::BudgetExceeded);
            S.reads_.insert(Id, {Bytes, quint64(Offset.QuadPart), Epoch, Item->stop_});
            return {Kind::Open, Id, Id, quint64(Offset.QuadPart), Encode({{2, Count}, {5, "send"}})};
        }
        if (R->operationId_.isEmpty() || !Auth->Allows(Who, Right::Manage)) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
        if (Op == "fs.write") return Write(*Auth, S, Who, Id, M, Text, *At);
        if (Op == "fs.attrs") {
            auto Item = Auth->Resolve(Who, *At, Intent::Metadata, &Code);
            if (!Item) return ioFailure(Id, Code);
            if (token(Item->Expected()) != M.value(5).toByteArray()) return ioFailure(Id, ERROR_REVISION_MISMATCH);
            FILE_BASIC_INFO Basic{};
            auto Time = M.value(4).toInteger(-1), Set = M.value(6).toInteger(), Clear = M.value(7).toInteger();
            if ((Set | Clear) & ~qint64(0x27) || Time > (INT64_MAX / 10000 - 11644473600000LL)) return failed(Id, "file.attrs", ErrorCategory::InvalidRequest);
            if (Time >= 0) Basic.LastWriteTime.QuadPart = (Time + 11644473600000LL) * 10000;
            if (Set || Clear) {
                FILE_BASIC_INFO Old{};
                if (!GetFileInformationByHandleEx(Item->object_, FileBasicInfo, &Old, sizeof Old)) return ioFailure(Id, GetLastError());
                Basic.FileAttributes = DWORD((Old.FileAttributes | Set) & ~Clear);
                if (!Basic.FileAttributes) Basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
            }
            if (Item->stop_.stop_requested()) return ioFailure(Id, ERROR_OPERATION_ABORTED);
            return SetFileInformationByHandle(Item->object_, FileBasicInfo, &Basic, sizeof Basic)
                ? ok(Id) : ioFailure(Id, GetLastError());
        }
        if (Op == "fs.rename") {
            auto To = locate(M.value(3).toString(), Roots);
            auto Replace = M.value(4).toByteArray();
            auto PublishData = M.value(6).toBool() && !Replace.isEmpty();
            if (!To || (PublishData && !Text.endsWith(".hc-part"))) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
            auto Source = Auth->Resolve(Who, *At, PublishData ? Intent::Upload : Intent::Rename, &Code);
            if (!Source) return ioFailure(Id, Code);
            if (token(Source->Expected()) != M.value(5).toByteArray()) return ioFailure(Id, ERROR_REVISION_MISMATCH);
            auto Target = Auth->Resolve(Who, *To, Replace.isEmpty() ? Intent::Create : Intent::Publish, &Code);
            if (!Target) return ioFailure(Id, Code);
            if (!Replace.isEmpty() && (Target->directory_ || token(Target->Expected()) != Replace))
                return ioFailure(Id, ERROR_REVISION_MISMATCH);
            if (Source->stop_.stop_requested() || Target->stop_.stop_requested()) return ioFailure(Id, ERROR_OPERATION_ABORTED);
            if (PublishData) {
                auto Result = overwrite(Id, *Source, *Target, Stop, Emit);
                if (Result.kind_ == Kind::Response) S.Forget(Text, Source->id_);
                return Result;
            }
            if (!Replace.isEmpty()) {
                if (Target->held_.empty() || Target->object_ != Target->held_.back().value_) return failed(Id, "peer.scope", ErrorCategory::AccessDenied);
                Target->held_.pop_back();
            }
            Code = renameHandle(Source->object_, Target->parent_, Target->leaf_, !Replace.isEmpty());
            if (!Code) S.Forget(Text, Source->id_);
            // Piggyback the ordinary post-copy stat when requested. Release
            // rename handles before inspecting by name, just as a separate
            // fs.stat would. On failure the client retries only the stat.
            if (!Code && M.value(7).toBool() && Replace.isEmpty()) {
                Source.reset();
                Target.reset();
                auto Item = Auth->Resolve(Who, *To, Intent::Inspect, &Code);
                if (Item) {
                    auto Row = visibleRow(*Auth, Who, *To, *Item, Item->leaf_, &Code);
                    if (!Row.isEmpty()) return ok(Id, {{1, Epoch}, {2, Row}});
                }
                return ok(Id);
            }
            return Code ? ioFailure(Id, Code) : ok(Id);
        }
        return failed(Id, "permission.unsupported", ErrorCategory::Unsupported);
    }

    std::optional<Frame> Next(const Principal& Who, quint64 Id, quint64 Stream, quint64 Offset, quint32 Max)
    {
        std::shared_ptr<Session> S;
        {
            std::lock_guard Guard(mutex_);
            S = sessions_.value(Who.session_);
        }
        if (!S) return failed(Id, "stream.stale", ErrorCategory::StaleRevision);
        std::lock_guard Guard(S->mutex_);
        auto I = S->reads_.find(Id);
        if (I == S->reads_.end() || I->stop_.stop_requested() || Offset < I->begin_) return failed(Id, "stream.stale", ErrorCategory::StaleRevision);
        auto Pos = Offset - I->begin_;
        if (Pos < I->data_.size())
            return Frame{Kind::Data, Id, Stream, Offset, I->data_.sliced(Pos, std::min<qsizetype>(Max, I->data_.size() - Pos))};
        if (!I->ended_) {
            I->ended_ = true;
            return Frame{Kind::End, Id, Stream, Offset, Encode({})};
        }
        auto Epoch = I->epoch_;
        S->reads_.erase(I);
        return ok(Id, {{1, Epoch}});
    }
};

Browse::Browse(Lookup Find, ArchiveCursor Archive) : state_(std::make_shared<State>())
{
    state_->find_ = std::move(Find);
    state_->archive_ = std::move(Archive);
}

void Browse::SetMembers(Members Open) { state_->members_ = std::move(Open); }
void Browse::SetVault(std::shared_ptr<Vault> Keys) { state_->vault_ = std::move(Keys); }

void Browse::Bind(Options& Config)
{
    Config.features_ << "fs.list" << "fs.stat" << "fs.unlock" << "fs.watch" << "fs.read" << "fs.hash" << "fs.write" << "fs.rename" << "fs.attrs";
    Config.drive_ = [](const Principal&, const Request& R) {
        if (R.op_ == "job.submit") return QStringLiteral("jobs");
        auto Uri = R.args_.value(1).toString();
        return Uri.startsWith("hc://") ? Uri.section('/', 3, 3).toUpper() : QString();
    };
    Config.defer_ = [S = state_, Previous = Config.defer_](const Principal& Who, const Frame& F,
        std::stop_token Stop, Options::Publish Emit, Options::Finish Finish) {
        auto R = Request::Parse(F.Fields());
        if (!R || R->op_ != "fs.watch") return Previous && Previous(Who, F, Stop, Emit, Finish);
        auto Auth = S->find_(Who);
        if (!Auth || R->generation_ != Who.generation_) return false;
        auto At = locate(R->args_.value(1).toString(), Auth->Locations(Who));
        return At && At->hops_.isEmpty() && S->watches_.Subscribe(Auth, Who, *At, F.request_, Stop, Emit, Finish);
    };
    Config.execute_ = [S = state_](const Principal& Who, const QString&, const Frame& F, std::stop_token Stop, const Publish& Emit) {
        return S->Execute(Who, F, Stop, Emit);
    };
    Config.next_ = [S = state_](const Principal& Who, const QString&, quint64 Id, quint64 Stream, quint64 Offset, quint32 Max) {
        return S->Next(Who, Id, Stream, Offset, Max);
    };
    Config.aborted_ = [S = state_, Previous = Config.aborted_](const Principal& Who, const QString& Name, quint64 Id) {
        if (Previous) Previous(Who, Name, Id);
        if (Name != "hc-data-v1") return;
        std::lock_guard Guard(S->mutex_);
        if (auto Session = S->sessions_.value(Who.session_)) {
            std::lock_guard Lock(Session->mutex_);
            Session->reads_.remove(Id);
            Session->uploads_.remove(Id);
        }
    };
    Config.closed_ = [S = state_, Previous = Config.closed_](const Principal& Who) {
        if (Previous) Previous(Who);
        if (S->vault_) S->vault_->Close(Who.session_);
        std::lock_guard Guard(S->mutex_);
        S->sessions_.remove(Who.session_);
    };
}
}
