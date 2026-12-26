#include "stdafx.h"
#include "policy.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QSet>

namespace hc::remote::peer::policy
{
namespace
{
using namespace paths;
QString device(const QString& Path)
{
    wchar_t Name[32768];
    if (!QueryDosDeviceW(Path.left(2).toStdWString().c_str(), Name, DWORD(std::size(Name)))) return {};
    auto Result = QString::fromWCharArray(Name);
    return Result.startsWith("\\Device\\", Qt::CaseInsensitive) ? Result : QString();
}

QString finalName(HANDLE H)
{
    wchar_t Name[32768];
    auto N = GetFinalPathNameByHandleW(H, Name, DWORD(std::size(Name)), FILE_NAME_NORMALIZED);
    return N && N < std::size(Name) ? QString::fromWCharArray(Name, N) : QString();
}

std::optional<Root> capture(const QString& Path, Pins& Pins, bool List = false, bool Share = false)
{
    if (Path.size() < 3 || Path.size() > 32760 || Path.count('/') > 128 || Path[2] != '/' || !Path.isValidUtf16()) return {};
    auto Device = device(Path);
    if (Device.isEmpty() || !openRoot(Path, Pins, true, List, Share)) return {};
    auto H = Pins.back().value_;
    auto Final = finalName(H);
    auto Id = identity(H, nullptr, true);
    if (Final.isEmpty() || Id.size() != 24 || Device != device(Path)) return {};
    return Root{Path, Final, Device, Id};
}

bool matches(const Grant& G, const pair::Pending& P)
{
    if (G.key_ != P.peer_.user_ || G.peer_ != P.peer_.id_ || G.generation_ != P.local_.generation_
        || (G.manage_ && !P.local_.manage_) || (G.terminal_ && !P.local_.terminal_)
        || (G.permanent_ && !G.manage_) || G.roots_.size() > 64) return false;
    if (G.allDrives_) return G.roots_.isEmpty() && P.local_.roots_ == QStringList{"*"};
    if (G.roots_.isEmpty()) return false;
    QSet<QString> Unique;
    for (const auto& R : G.roots_) {
        if (!P.local_.roots_.contains(R.path_) || Unique.contains(R.path_)) return false;
        Unique.insert(R.path_);
    }
    return true;
}
}

Error FileError(DWORD Code)
{
    using E = storage::ErrorCategory;
    switch (Code) {
    case ERROR_SUCCESS: return {E::AccessDenied, "peer.scope"};
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND: return {E::NotFound, "file.missing", false, {}, Code};
    case ERROR_WRITE_PROTECT: return {E::AccessDenied, "file.readonly", false, "confirm-readonly", Code};
    case ERROR_PRIVILEGE_NOT_HELD:
    case ERROR_ACCESS_DENIED: return {E::AccessDenied, "admin.required", false, "check-permission", Code};
    case ERROR_LOCK_VIOLATION:
    case ERROR_SHARING_VIOLATION:
    case ERROR_USER_MAPPED_FILE: return {E::Unavailable, "file.locked", true, "retry", Code};
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return {E::StaleRevision, "file.exists", false, "resolve-conflict", Code};
    case ERROR_REVISION_MISMATCH: return {E::StaleRevision, "save.changed", false, {}, Code};
    case ERROR_HANDLE_DISK_FULL:
    case ERROR_DISK_FULL: return {E::Unavailable, "file.full", false, "free-space", Code};
    case ERROR_OPERATION_ABORTED: return {E::Cancelled, "cancel", false, {}, Code};
    default: return {E::Unavailable, "file.failed", false, {}, Code};
    }
}

struct Authority::State
{
    Grant grant_;
    std::stop_source stop_;
    std::unique_ptr<std::stop_callback<std::function<void()>>> registration_;
};

std::optional<Root> Root::Capture(const QString& Path)
{
    paths::Pins Pins;
    return capture(Path, Pins);
}

bool Authority::Install(Grant Value)
{
    auto Active = registry_.Active(Value.peer_);
    if (!Active || !matches(Value, *Active)) return false;
    for (const auto& Root : Value.roots_) if (Root::Capture(Root.path_) != Root) return false;
    auto Registration = registry_.Watch(Value.peer_, Value.key_, Value.generation_);
    if (!Registration.stop_possible()) return false;
    auto Next = std::make_shared<State>();
    Next->grant_ = std::move(Value);
    Next->registration_ = std::make_unique<std::stop_callback<std::function<void()>>>(Registration,
        [Source = Next->stop_]() mutable { Source.request_stop(); });
    std::shared_ptr<State> Old;
    {
        std::lock_guard Guard(mutex_);
        if (Next->stop_.stop_requested() || (state_ && !state_->stop_.stop_requested() && state_->grant_.generation_ >= Next->grant_.generation_)) return false;
        Old = std::exchange(state_, std::move(Next));
    }
    if (Old) Old->stop_.request_stop();
    return true;
}

void Authority::Revoke()
{
    std::shared_ptr<State> Old;
    {
        std::lock_guard Guard(mutex_);
        Old = std::exchange(state_, {});
    }
    if (Old) Old->stop_.request_stop();
}

std::shared_ptr<Authority::State> Authority::current(const Principal& Caller) const
{
    if (Caller.address_ || Caller.session_.size() < 32 || Caller.session_.size() > 64) return {};
    std::lock_guard Guard(mutex_);
    if (!state_ || state_->stop_.stop_requested()) return {};
    const auto& G = state_->grant_;
    if (Caller.peer_ != G.peer_ || Caller.key_ != G.key_ || Caller.generation_ != G.generation_) return {};
    return state_;
}

QMap<int, QString> Authority::Locations(const Principal& Caller) const
{
    QMap<int, QString> Result;
    auto S = current(Caller);
    if (!S) return Result;
    if (S->grant_.allDrives_) {
        auto Mask = GetLogicalDrives();
        for (int I = 0; I < 26; ++I)
            if (Mask & (1u << I)) Result.insert(I, QString(QChar('A' + I)) + ":/");
    } else {
        for (const auto& R : S->grant_.roots_) Result.insert(int(Result.size()), R.path_);
    }
    return Result;
}

bool Authority::Allows(const Principal& Caller, Right Need) const
{
    auto S = current(Caller);
    if (!S) return false;
    const auto& G = S->grant_;
    switch (Need) {
    case Right::Read: return true;
    case Right::Manage: return G.manage_;
    case Right::Permanent: return G.manage_ && G.permanent_;
    case Right::Password: return G.password_;
    case Right::Terminal: return G.terminal_;
    }
    return false;
}

std::optional<Resolved> Authority::Resolve(const Principal& Caller, const Path& At, Intent How, DWORD* Failure) const
{
    if (Failure) *Failure = 0;
    auto S = current(Caller);
    if (!S) return {};
    DWORD Access = 0;
    switch (How) {
    case Intent::Pin:
    case Intent::Read:
    case Intent::List: Access = FILE_READ_DATA; break;
    case Intent::Link:
    case Intent::Inspect:
    case Intent::Create: break;
    case Intent::Write: Access = FILE_WRITE_DATA; break;
    case Intent::Metadata: Access = FILE_WRITE_ATTRIBUTES; break;
    case Intent::Upload: Access = DELETE | FILE_WRITE_ATTRIBUTES | WRITE_DAC; break;
    case Intent::Rename: Access = DELETE; break;
    case Intent::Publish: break;
    case Intent::Remove:
        if (!S->grant_.permanent_) return {};
        Access = DELETE;
        break;
    default: return {};
    }
    Roots Held;
    return resolve(S, At, How, Access, Held, Failure);
}

std::optional<Resolved> Authority::resolve(const std::shared_ptr<State>& S, const Path& At, Intent How, DWORD Access, Roots& Held, DWORD* Failure, bool AskReadOnly) const
{
    if (S->stop_.stop_requested() || At.root_ < 0 || At.root_ >= (S->grant_.allDrives_ ? 26 : S->grant_.roots_.size()) || !Path::Parse(At.Fields())) return {};
    const bool Pin = How == Intent::Pin || How == Intent::PinDirectory;
    const bool Mutate = !Pin && How != Intent::Link && How != Intent::Inspect && How != Intent::Read && How != Intent::List;
    if (Mutate && (!S->grant_.manage_ || At.segments_.isEmpty() || !At.hops_.isEmpty())) return {};
    for (const auto& Segment : At.segments_) if (!component(Segment, true)) return {};
    if (How == Intent::Create && !component(At.segments_.last())) return {};
    for (const auto& Hop : At.hops_) for (const auto& Part : Hop.split('/')) if (!component(Part)) return {};
    auto Selected = S->grant_.allDrives_ ? Root::Capture(QString(QChar('A' + At.root_)) + ":/")
                                         : std::optional<Root>(S->grant_.roots_[At.root_]);
    if (!Selected) return {};
    const auto& Root = *Selected;
    const bool Share = !Mutate && !Pin;
    const bool Follow = How != Intent::Link && How != Intent::Upload && How != Intent::Remove && How != Intent::Rename && How != Intent::Publish && How != Intent::Pin;
    Resolved R;
    R.stop_ = S->stop_.get_token();
    const bool List = (How == Intent::Read || How == Intent::List || How == Intent::PinDirectory) && At.segments_.isEmpty();
    auto& Pinned = Held[At.root_ + (List ? 64 : 0) + (Share ? 128 : 0)];
    if (!Pinned) {
        auto Pins = std::make_shared<paths::Pins>();
        if (capture(Root.path_, *Pins, List, Share) != Root) return {};
        Pinned = std::move(Pins);
    }
    R.rootPins_ = Pinned;
    HANDLE H = Pinned->back().value_;
    R.hops_ = At.hops_;
    auto Report = [&](DWORD Code) {
        if (!Failure || !R.parent_) return;
        auto Parent = finalName(R.parent_);
        auto Prefix = Root.final_.endsWith('\\') ? Root.final_ : Root.final_ + '\\';
        if (Parent == Root.final_ || Parent.startsWith(Prefix)) *Failure = Code;
    };
    DWORD OpenError{};
    if (!At.segments_.isEmpty()) {
        R.parent_ = H;
        for (int I = 0; I + 1 < At.segments_.size(); ++I) {
            auto Next = relative(R.parent_, At.segments_[I], FILE_TRAVERSE, true, false, nullptr, true, true, Share, &OpenError);
            if (!Next) { Report(OpenError); return {}; }
            R.parent_ = Next.value_;
            R.held_.push_back(std::move(Next));
        }
        R.leaf_ = At.segments_.last();
        if (!R.parent_) return {};
        if (How == Intent::Create) {
            bool Absent = false;
            auto Existing = relative(R.parent_, R.leaf_, 0, false, false, &Absent, true, false, true, &OpenError);
            if (!Absent) { Report(Existing ? ERROR_FILE_EXISTS : OpenError); return {}; }
            // A later creator must use FILE_CREATE against this pinned parent.
            H = R.parent_;
        } else {
            R.held_.push_back(relative(R.parent_, R.leaf_, Access, How == Intent::List || How == Intent::PinDirectory, false, nullptr, true, Follow, Share, &OpenError, AskReadOnly));
            if (!R.held_.back()) { Report(OpenError); return {}; }
            H = R.held_.back().value_;
        }
    }
    FILE_STANDARD_INFO Info{};
    R.id_ = identity(H, &R.revision_, true, !Follow);
    if (!GetFileInformationByHandleEx(H, FileStandardInfo, &Info, sizeof Info)) { Report(GetLastError()); return {}; }
    if (Info.DeletePending) { Report(ERROR_FILE_NOT_FOUND); return {}; }
    if (R.id_.isEmpty()
        || ((How == Intent::Write || How == Intent::Metadata || How == Intent::Upload) && !Info.Directory && Info.NumberOfLinks != 1)
        || (Info.Directory && !At.hops_.isEmpty())
        || (!Info.Directory && (How == Intent::List || How == Intent::PinDirectory))) return {};
    R.directory_ = Info.Directory;
    if (How != Intent::Create) R.object_ = H;
    auto Actual = finalName(H);
    if (Actual.isEmpty() || device(Root.path_) != Root.device_ || S->stop_.stop_requested()) return {};
    // Use the spelling returned by the filesystem. A case-sensitive folder
    // may have a sibling differing only in case, so compare boundaries exactly.
    auto Within = [&](const policy::Root& Allowed) {
        auto Prefix = Allowed.final_;
        if (!Prefix.endsWith('\\')) Prefix += '\\';
        return Actual == Allowed.final_ || Actual.startsWith(Prefix);
    };
    if (!Within(Root)) {
        bool Found = false;
        auto Others = S->grant_.roots_;
        if (S->grant_.allDrives_ && Actual.startsWith("\\\\?\\") && Actual.size() >= 7 && Actual[5] == ':') {
            auto Other = policy::Root::Capture(Actual.mid(4, 2) + "/");
            if (Other) Others << *Other;
        }
        for (const auto& Other : Others) {
            if (!Within(Other)) continue;
            paths::Pins Pins;
            if (capture(Other.path_, Pins, false, Share) != Other) continue;
            for (auto& Pin : Pins) R.held_.push_back(std::move(Pin));
            Found = true;
            break;
        }
        if (!Found) return {};
    }
    if (!At.expected_.isEmpty() && At.expected_ != R.Expected()) {
        if (Failure) *Failure = ERROR_REVISION_MISMATCH;
        return {};
    }
    R.actual_ = Actual;
    if (How != Intent::Create && !At.segments_.isEmpty()) R.leaf_ = Actual.section('\\', -1);
    return R;
}

std::optional<Checked> Authority::Check(const Principal& Caller, const JobSpec& Request, DWORD* Failure) const
{
    if (Failure) *Failure = 0;
    auto S = current(Caller);
    if (!S || !Request.Valid()) return {};
    auto Op = Request.op_;
    if (Op != "hash" && Op != "size" && !S->grant_.manage_) return {};
    if ((Op == "delete" || Op == "removeArchive") && !S->grant_.permanent_) return {};
    if (Op == "createArchive" && !S->grant_.formats_.contains(Request.options_.value(10).toString())) return {};
    Checked C;
    C.spec_ = Request;
    C.stop_ = S->stop_.get_token();
    const bool Adding = Op == "addArchive", Taking = Adding && Request.options_.value(18).toBool();
    Roots Held;
    qsizetype Budget = 65536;
    for (const auto& P : Request.sources_) {
        Budget -= P.segments_.size() + 1;
        if (Budget < 0) return {};
        // A member leaves its archive when the archive is rewritten. The container itself stays.
        const bool Remove = Op == "delete" || Op == "recycle" || Op == "move" || Op == "rename" || (Taking && P.hops_.isEmpty());
        const DWORD Access = !Remove ? FILE_READ_DATA : Op == "move" || Taking ? DELETE | FILE_READ_DATA : DELETE;
        const bool Pin = Op == "copy" || Op == "extract" || Op == "createArchive" || Op == "addArchive" || Op == "removeArchive";
        auto Source = resolve(S, P, Remove ? Intent::Remove : Pin ? Intent::Pin : Intent::Read, Access, Held, Failure, Remove);
        if (!Source) return {};
        C.sources_.push_back(std::move(*Source));
    }
    if (Request.destination_) {
        const bool Combined = Op == "createArchive" && !Request.options_.value(12).toBool();
        auto How = Op == "rename" || Op == "mkdir" || Combined ? Intent::Create :
            Adding ? Intent::Publish : Intent::PinDirectory;
        // The archive file is what changes. The folder inside it is only a name for its new members.
        auto At = *Request.destination_;
        const auto Inside = std::exchange(At.hops_, {});
        for (const auto& Hop : Inside) for (const auto& Part : Hop.split('/')) if (!component(Part)) return {};
        C.destination_ = resolve(S, At, How, How == Intent::PinDirectory ? FILE_LIST_DIRECTORY : 0, Held, Failure);
        if (C.destination_) C.destination_->hops_ = Inside;
        if (!C.destination_ && Combined) {
            // An existing archive is a conflict for the creation job. Never
            // follow a reparse point, and keep the verified parent pinned.
            C.destination_ = resolve(S, *Request.destination_, Intent::Publish, 0, Held, Failure);
        }
        if (!C.destination_ || ((Combined || Adding) && C.destination_->object_ && C.destination_->directory_)) return {};
    }
    if (C.stop_.stop_requested()) return {};
    return C;
}
}
