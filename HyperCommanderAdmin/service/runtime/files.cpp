#include "stdafx.h"
#include "service.hpp"

/// 공통 라이브러리
#include "commonLibs/operations/fileElevation.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <aclapi.h>
#include <sddl.h>
#include "UniqueLibs/remote/peer/policy/handles.hpp"
#include "UniqueLibs/fileBatchOperations.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"

namespace hc::remote::admin
{
using Action = operations::FileElevationAction;

using namespace paths;
using namespace operations;
using namespace storage;

bool Allowed(int Op) { return Op >= int(Action::Copy) && Op <= int(Action::Metadata); }

QByteArray RootId(const QString& Path)
{
    Pins Handles;
    return openRoot(Path, Handles) ? identity(Handles.back().value_) : QByteArray();
}

bool Policy::CheckRoots() const
{
    for (int I = 0; I <= additional_.size(); ++I) {
        auto [Path, Id] = Root(I);
        if (Id.isEmpty() || RootId(Path) != Id) return false;
    }
    return true;
}

namespace
{
bool grantRead(HANDLE H, const QByteArray& Sid, const QString& Backup)
{
    PSID User{};
    if (!ConvertStringSidToSidW(QString::fromLatin1(Sid).toStdWString().c_str(), &User)) return false;
    auto Free = qScopeGuard([&] { LocalFree(User); });
    PSECURITY_DESCRIPTOR Old{};
    PACL Previous{}, Updated{};
    if (GetSecurityInfo(H, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &Previous, nullptr, &Old))
        return false;
    auto Release = qScopeGuard([&] { LocalFree(Old); });
    EXPLICIT_ACCESSW Rule{};
    Rule.grfAccessPermissions = FILE_GENERIC_READ;
    Rule.grfAccessMode = GRANT_ACCESS;
    BuildTrusteeWithSidW(&Rule.Trustee, User);
    if (!Previous || SetEntriesInAclW(1, &Rule, Previous, &Updated)) return false;
    auto Cleanup = qScopeGuard([&] { LocalFree(Updated); });
    QSaveFile Save(Backup);
    const int Size = int(GetSecurityDescriptorLength(Old));
    if (!Save.open(QIODevice::WriteOnly) || Save.write(static_cast<char*>(Old), Size) != Size || !Save.commit()) return false;
    return SetSecurityInfo(H, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, Updated, nullptr) == ERROR_SUCCESS;
}

struct Leaf
{
    HANDLE parent_ = nullptr;
    Handle file_;
    QString path_;
    bool folder_ = false;
    std::vector<Leaf> children_;
};

bool scan(Leaf& L, bool Removing, bool Moving, int Depth, int& Budget, const std::function<bool()>& Live)
{
    if (Depth > 64) return false;
    QByteArray Buffer(65536, 0);
    while (GetFileInformationByHandleEx(L.file_.value_, FileIdBothDirectoryInfo, Buffer.data(), DWORD(Buffer.size()))) {
        auto* Entry = reinterpret_cast<FILE_ID_BOTH_DIR_INFO*>(Buffer.data());
        for (;;) {
            auto Part = QString::fromWCharArray(Entry->FileName, Entry->FileNameLength / 2);
            if (Part != "." && Part != "..") {
                if (--Budget < 0 || !Live()) return false;
                auto& Next = L.children_.emplace_back();
                Next.folder_ = Entry->FileAttributes & FILE_ATTRIBUTE_DIRECTORY;
                Next.path_ = L.path_ + '/' + Part;
                Next.parent_ = L.file_.value_;
                Next.file_ = relative(Next.parent_, Part, (Removing || (Moving && Next.folder_) ? DELETE : 0)
                    | (Next.folder_ ? FILE_LIST_DIRECTORY : 0), Next.folder_);
                FILE_STANDARD_INFO Info{};
                if (identity(Next.file_.value_).isEmpty()
                    || !GetFileInformationByHandleEx(Next.file_.value_, FileStandardInfo, &Info, sizeof Info)
                    || bool(Info.Directory) != Next.folder_
                    || (Next.folder_ && !scan(Next, Removing, Moving, Depth + 1, Budget, Live))) return false;
            }
            if (!Entry->NextEntryOffset) break;
            Entry = reinterpret_cast<FILE_ID_BOTH_DIR_INFO*>(reinterpret_cast<char*>(Entry) + Entry->NextEntryOffset);
        }
    }
    return GetLastError() == ERROR_NO_MORE_FILES;
}

bool check(const Policy& P, Pins& Hold, Leaf& L, int Root, const QStringList& Parts, DWORD Rights,
    bool ParentOnly, bool Execute, QByteArray& Id, QByteArray& Rev)
{
    const auto [Path, Expected] = P.Root(Root);
    if (Root < 0 || Root > 63 || Parts.isEmpty() || Parts.size() > 128 || !component(Parts.last())
        || Expected.isEmpty() || !openRoot(Path, Hold) || identity(Hold.back().value_) != Expected) return false;
    L.parent_ = descend(Hold, Hold.back().value_, Parts.sliced(0, Parts.size() - 1));
    if (!L.parent_) return false;
    L.path_ = QDir(Path).filePath(Parts.join('/'));
    HANDLE H = L.parent_;
    if (ParentOnly) {
        bool Absent = false;
        auto Existing = relative(H, Parts.last(), 0, false, false, &Absent);
        if (!Absent) return false;
    } else {
        L.file_ = relative(L.parent_, Parts.last(), Rights, false);
        H = L.file_.value_;
        FILE_STANDARD_INFO Info{};
        if (!GetFileInformationByHandleEx(H, FileStandardInfo, &Info, sizeof Info)) return false;
        L.folder_ = Info.Directory;
    }
    QByteArray Revision;
    auto Actual = identity(H, &Revision);
    if (Actual.isEmpty() || ((Execute || !Id.isEmpty()) && Id != Actual)
        || ((Execute || !Rev.isEmpty()) && Rev != Revision)) return false;
    Id = Actual;
    Rev = Revision;
    return true;
}

bool erase(Leaf& L, const std::function<bool()>& Live, bool AfterCopy = false)
{
    for (auto& Child : L.children_) if (!erase(Child, Live, AfterCopy)) return false;
    if (AfterCopy && !L.folder_) {
        // The copy engine requires read-only sharing. Reacquire DELETE on the
        // same file ID and revision under the pinned parent after verification.
        QByteArray Before, After;
        auto Id = identity(L.file_.value_, &Before);
        L.file_ = Handle();
        L.file_ = relative(L.parent_, L.path_.section('/', -1), DELETE, false);
        if (Id.isEmpty() || identity(L.file_.value_, &After) != Id || Before != After) return false;
    }
    FILE_DISPOSITION_INFO Info{TRUE};
    if (!Live() || identity(L.file_.value_).isEmpty()
        || !SetFileInformationByHandle(L.file_.value_, FileDispositionInfo, &Info, sizeof Info)) return false;
    L.file_ = Handle();
    return true;
}

bool renameTo(Leaf& L, HANDLE Parent, const QString& Part)
{
    QByteArray Data(sizeof(FILE_RENAME_INFO) + Part.size() * 2, 0);
    auto* Info = reinterpret_cast<FILE_RENAME_INFO*>(Data.data());
    Info->RootDirectory = Parent;
    Info->FileNameLength = DWORD(Part.size() * 2);
    memcpy(Info->FileName, Part.utf16(), Info->FileNameLength);
    using SetFn = NTSTATUS(NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);
    static auto Set = reinterpret_cast<SetFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetInformationFile"));
    IO_STATUS_BLOCK Status{};
    return Set && Set(L.file_.value_, &Status, Info, ULONG(Data.size()), FILE_INFORMATION_CLASS(10)) >= 0;
}

Locator local(const QString& Path) { return {LocatorKind::Local, Path.toStdString()}; }

struct Execution
{
    std::shared_ptr<IStorageProvider> reader_ = MakeNativeReadProvider(LocatorKind::Local);
    std::shared_ptr<IWritableStorage> writer_ = MakeNativeWritableStorage(LocatorKind::Local, reader_);
    int index_ = 0;
    qint64 bytes_ = 0;
    Progress notify_;
    bool Live() const { return !notify_ || notify_(index_, bytes_, 0, {}); }

    bool Run(std::unique_ptr<IJobTask> Task)
    {
        auto Final = JobState::Cancelled;
        auto Cleanup = qScopeGuard([&] { Task->Finalize(Final); });
        bool Commit = false;
        auto Base = bytes_;
        while (Live()) {
            auto Step = Task->Advance({"approved", {}, {}, 0, Commit});
            if (Step.progress_) bytes_ = Base + qint64(Step.progress_->bytesDone_);
            if (Step.error_ || Step.interaction_ || Step.next_ == JobState::WaitingForUser) return false;
            if (IsTerminal(Step.next_)) {
                Final = Step.next_;
                return Final == JobState::Completed;
            }
            Commit = Step.next_ == JobState::Committing;
            if (Step.deferFor_.count()) Sleep(DWORD(std::min<qint64>(50, Step.deferFor_.count())));
        }
        return false;
    }

    bool Copy(Leaf& From, HANDLE Parent, const QString& Path, Leaf* Existing)
    {
        if (!Live() || identity(From.file_.value_).isEmpty()) return false;
        auto Name = Path.section('/', -1);
        if (From.folder_) {
            if (Existing) return false;
            auto New = relative(Parent, Name, FILE_TRAVERSE, true, true);
            if (!New || identity(New.value_).isEmpty()) return false;
            for (auto& Child : From.children_)
                if (!Copy(Child, New.value_, Path + '/' + Child.path_.section('/', -1), nullptr)) return false;
            return true;
        }
        auto Source = writer_->Inspect(local(From.path_), {});
        if (!Source.HasValue() || !Source.Value() || Source.Value()->directory_) return false;
        FileOperationRequest Request;
        Request.sources_ = {{*Source.Value(), reader_, {}}};
        Request.destinationWriter_ = writer_;
        Request.destination_ = local(QFileInfo(Path).absolutePath());
        Request.destinationName_ = Name.toStdString();
        Request.conflict_ = ConflictPolicy::Replace;
        DestinationExpectation Target;
        Target.exists_ = Existing != nullptr;
        if (Existing) {
            auto Snapshot = writer_->Inspect(local(Path), {});
            if (!Snapshot.HasValue() || !Snapshot.Value()) return false;
            Target.revision_ = Snapshot.Value()->id_.revision_;
            if (!Target.revision_) return false;
            // The native writer reopens for DELETE and compares the approved revision on that handle.
            Existing->file_ = Handle();
        }
        Request.approvedDestination_ = Target;
        Request.copyOptions_ = {true, true, false, false};
        auto Prepared = PrepareFileOperation(std::move(Request), {});
        return Prepared.HasValue() && Run(std::move(Prepared.Value().task_));
    }
};

bool metadata(HANDLE H, const QByteArray& Payload)
{
    auto M = Decode(Payload);
    if (!M || M->size() != 2 || !M->value(1).isInteger() || !M->value(2).isInteger()) return false;
    auto Flags = M->value(1).toInteger(), Time = M->value(2).toInteger();
    if ((Flags & ~qint64(FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NORMAL))
        || Time < 0 || (!Flags && !Time)) return false;
    FILE_BASIC_INFO Info{};
    Info.FileAttributes = DWORD(Flags);
    Info.LastWriteTime.QuadPart = Time;
    return !H || SetFileInformationByHandle(H, FileBasicInfo, &Info, sizeof Info);
}
}

bool Inspect(const Policy& P, Job& Request, bool Execute, Progress Notify)
{
    if (!Allowed(Request.action_) || !(P.actions_ & (1 << Request.action_)) || Request.EncodeJob().isEmpty()) return false;
    const auto Op = Action(Request.action_);
    const bool Source = Op != Action::MakeDirectory && Op != Action::CreateContent;
    const bool Target = !Source || Op == Action::Copy || Op == Action::Rename;
    const bool Acl = Op == Action::SecurityChange || Op == Action::SecurityRestore;
    const int Mask = Op == Action::Copy ? Tree | Replace | Move
        : Op == Action::Remove || Op == Action::Recycle || Op == Action::Rename ? Tree : 0;
    Pins Hold;
    std::vector<Leaf> From(Request.items_.size()), To(From.size());
    int Budget = 32768;
    Execution E;
    E.notify_ = std::move(Notify);
    auto Live = [&] { return E.Live(); };
    for (int N = 0; N < Request.items_.size(); ++N) {
        auto& I = Request.items_[N];
        auto& L = From[N];
        bool Moving = I.options_ & Move;
        if (Moving && !(P.actions_ & (1 << int(Action::Remove)))) return false;
        if (!Live() || (I.options_ & ~Mask) || (!Source && (!I.source_.isEmpty() || !I.sourceId_.isEmpty()
                || !I.sourceRevision_.isEmpty() || I.sourceRoot_)) || (!Target && (!I.target_.isEmpty()
                || !I.targetId_.isEmpty() || !I.targetRevision_.isEmpty() || I.targetRoot_))
            || (Op == Action::Metadata ? !metadata(nullptr, I.payload_) : Op != Action::CreateContent && !I.payload_.isEmpty())
            || I.acl_ != (Op == Action::SecurityChange ? "grant-read:" + P.context_.sid_
                : Op == Action::SecurityRestore ? "restore:" + P.context_.sid_ : QByteArray())) return false;
        DWORD Rights = Acl ? WRITE_DAC | READ_CONTROL : Op == Action::Metadata ? FILE_WRITE_ATTRIBUTES :
            Op == Action::Rename || Op == Action::Remove || (Moving && (I.options_ & Tree)) ? DELETE : 0;
        if (Source && (!check(P, Hold, L, I.sourceRoot_, I.source_, Rights | ((I.options_ & Tree) ? FILE_LIST_DIRECTORY : 0),
                false, Execute, I.sourceId_, I.sourceRevision_) || L.folder_ != bool(I.options_ & Tree))) return false;
        if (Target && !check(P, Hold, To[N], I.targetRoot_, I.target_, 0, !(I.options_ & Replace), Execute,
                I.targetId_, I.targetRevision_)) return false;
        if ((I.options_ & Replace) && (L.folder_ || To[N].folder_ || I.sourceId_ == I.targetId_)) return false;
        if (L.folder_ && Target && (To[N].path_ + '/').startsWith(L.path_ + '/', Qt::CaseInsensitive)) return false;
        if (Execute && L.folder_ && !scan(L, Op == Action::Remove, Moving, 0, Budget, Live)) return false;
    }
    if (!Execute) return true;
    for (int N = 0; N < Request.items_.size(); ++N) {
        E.index_ = N;
        const auto& I = Request.items_[N];
        auto& L = From[N];
        auto& T = To[N];
        if (!Live()) return false;
        const auto Apply = [&]() -> bool {
            switch (Op) {
            case Action::MakeDirectory: return bool(relative(T.parent_, I.target_.last(), FILE_TRAVERSE, true, true));
            case Action::CreateContent:
                return E.Run(std::make_unique<filetools::CreateTask>(E.writer_, local(T.path_), I.payload_));
            case Action::Remove: return erase(L, Live);
            case Action::Rename: return renameTo(L, T.parent_, I.target_.last());
            case Action::Copy:
                return E.Copy(L, T.parent_, T.path_, I.options_ & Replace ? &T : nullptr)
                    && (!(I.options_ & Move) || erase(L, Live, true));
            case Action::Metadata: return metadata(L.file_.value_, I.payload_);
            case Action::Recycle: {
                auto Snapshot = E.writer_->Inspect(local(L.path_), {});
                if (!Snapshot.HasValue() || !Snapshot.Value()) return false;
                L.file_ = Handle();
                return E.writer_->Recycle(*Snapshot.Value(), {}).HasValue();
            }
            case Action::SecurityChange:
            case Action::SecurityRestore: {
                const auto Backup = DataRoot() + '/' + QString::fromLatin1(QCryptographicHash::hash(
                    P.context_.install_ + P.context_.a_ + I.sourceId_, QCryptographicHash::Sha256).toHex()) + ".acl";
                if (Op == Action::SecurityChange)
                    return !QFile::exists(Backup) && grantRead(L.file_.value_, P.context_.sid_, Backup);
                QFile File(Backup);
                if (!File.open(QIODevice::ReadOnly) || File.size() > 65536) return false;
                auto Data = File.readAll();
                File.close();
                return !Data.isEmpty() && IsValidSecurityDescriptor(Data.data())
                    && SetKernelObjectSecurity(L.file_.value_, DACL_SECURITY_INFORMATION, Data.data()) && File.remove();
            }
            default: return false;
            }
        };
        const bool Ok = Apply();
        if (E.notify_) E.notify_(N, E.bytes_, Ok ? 1 : -1, {});
        if (!Ok) return false;
    }
    return true;
}
}
