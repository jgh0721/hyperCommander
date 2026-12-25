#include "stdafx.h"
#include "updateTransaction.hpp"
#include "updateOwnershipPolicy.hpp"
#include "commonLibs/layout/productLayout.hpp"

#include <TlHelp32.h>
#include <algorithm>

namespace hc::update {
namespace {
void Require(bool Value, const char* Error) { if (!Value) throw std::runtime_error(Error); }
[[noreturn]] void FailFile(const char* Code, const Path& File) {
    const auto Error = GetLastError();
    throw std::runtime_error(std::string(Code) + ": " + Utf8(File.wstring()) + " (win32=" + std::to_string(Error) + ")");
}
// A process keeps the spelling it was started with, including 8.3 names.
std::wstring LongName(std::wstring Text) {
    if (Text.find(L'~') == std::wstring::npos) return Text;
    std::wstring Long(32768, L'\0'); const auto Size = GetLongPathNameW(Text.c_str(), Long.data(), DWORD(Long.size()));
    if (!Size || Size >= Long.size()) return Text;
    Long.resize(Size); return Long;
}
struct Handle {
    HANDLE value_ = INVALID_HANDLE_VALUE;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& Other) noexcept : value_(Other.value_) { Other.value_ = INVALID_HANDLE_VALUE; }
    ~Handle() { if (value_ != INVALID_HANDLE_VALUE && value_ != nullptr) CloseHandle(value_); }
};
bool Same(std::wstring_view A, std::wstring_view B) {
    return CompareStringOrdinal(A.data(), int(A.size()), B.data(), int(B.size()), TRUE) == CSTR_EQUAL;
}
bool Under(const Path& File, const Path& Root) {
    const auto A = File.lexically_normal().wstring(), B = Root.lexically_normal().wstring() + L"\\";
    return A.size() > B.size() && Same(std::wstring_view(A).substr(0, B.size()), B);
}
Path Canonical(const Path& Value) {
    Require(Value.is_absolute(), "update-absolute-path"); CheckPlainPath(Value);
    return std::filesystem::weakly_canonical(Value);
}
void CheckTransaction(const Path& Root, const Path& Tx) {
    Require(Tx.parent_path() == Root / L".update", "update-transaction-location");
    const auto Name = Tx.filename().wstring(); Require(Name.size() == 36, "update-transaction-name");
    for (std::size_t Index = 0; Index < Name.size(); ++Index)
        Require((Index == 8 || Index == 13 || Index == 18 || Index == 23) ? Name[Index] == '-' :
            (Name[Index] >= '0' && Name[Index] <= '9') || (Name[Index] >= 'a' && Name[Index] <= 'f'), "update-transaction-name");
    CheckPlainPath(Tx);
}
Path Active(const Path& Root) {
    const auto Name = ParseJson(ReadBounded(Root / L".update/active.json", 4096)).At("transaction", Json::Kind::String).text_;
    const auto Tx = Root / L".update" / Wide(Name); CheckTransaction(Root, Tx); return Tx;
}
// Cleanup, health checks and the helper take the same lock for a short time.
// Wait for it instead of failing an apply because cleanup happened to run.
Handle LockFile(const Path& Root, DWORD WaitMs = 10000) {
    std::filesystem::create_directories(Root / L".update"); CheckPlainPath(Root / L".update/lock");
    const auto Until = GetTickCount64() + WaitMs;
    for (;;) {
        Handle Result; Result.value_ = CreateFileW((Root / L".update/lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, nullptr);
        if (Result.value_ != INVALID_HANDLE_VALUE) return Result;
        Require(GetLastError() == ERROR_SHARING_VIOLATION && GetTickCount64() < Until, "update-root-locked");
        Sleep(50);
    }
}
Handle Lock(const Path& Root, DWORD WaitMs = 10000) { CheckInstallRoot(Root); return LockFile(Root, WaitMs); }
struct Entry { std::string name_, original_, replacement_; std::uint64_t size_ = 0; bool existed_ = false; };
// promoted_ holds ROOT copies the product placed while this transaction awaited its
// health check at paths the journal does not list. Earlier updaters ignore the key
// and leave those copies as unlisted files; this rollback deletes them.
struct Journal { std::string state_; std::vector<Entry> files_; std::vector<RootCopy> promoted_; };
void Save(const Path& Tx, const Journal& Value) {
    std::string Bytes = "{\"schema\":1,\"state\":" + QuoteJson(Value.state_) + ",\"files\":[";
    for (const auto& Entry : Value.files_) {
        if (Bytes.back() != '[') Bytes += ',';
        Bytes += "{\"path\":" + QuoteJson(Entry.name_) + ",\"existed\":" + (Entry.existed_ ? "true" : "false")
            + ",\"original\":" + QuoteJson(Entry.original_) + ",\"replacement\":" + QuoteJson(Entry.replacement_) + ",\"size\":" + std::to_string(Entry.size_) + '}';
    }
    Bytes += ']';
    if (!Value.promoted_.empty()) {
        Bytes += ",\"promoted\":[";
        for (const auto& Copy : Value.promoted_) {
            if (Bytes.back() != '[') Bytes += ',';
            Bytes += "{\"path\":" + QuoteJson(Copy.name_) + ",\"sha256\":" + QuoteJson(Copy.hash_) + '}';
        }
        Bytes += ']';
    }
    Bytes += '}'; ParseJson(Bytes); DurableWrite(Tx / L"journal.json", Bytes);
}
bool ValidHash(std::string_view Text) {
    if (Text.size() != 64) return false;
    return std::all_of(Text.begin(), Text.end(), [](char Ch) { return (Ch >= '0' && Ch <= '9') || (Ch >= 'a' && Ch <= 'f'); });
}
Journal Load(const Path& Tx) {
    const auto Value = ParseJson(ReadBounded(Tx / L"journal.json", 1048576)); Journal Result;
    Require(Value.At("schema", Json::Kind::Number).number_ == 1, "update-journal-schema");
    Result.state_ = Value.At("state", Json::Kind::String).text_;
    std::set<std::wstring> Seen;
    for (const auto& Item : Value.At("files", Json::Kind::Array).array_) {
        Require(Result.files_.size() < 4096, "update-journal-count");
        Entry Entry{Item.At("path", Json::Kind::String).text_, Item.At("original", Json::Kind::String).text_,
            Item.At("replacement", Json::Kind::String).text_, Item.At("size", Json::Kind::Number).number_, Item.At("existed", Json::Kind::Boolean).boolean_};
        CheckProductRelative(Entry.name_); auto Name = Wide(Entry.name_); CharLowerBuffW(Name.data(), DWORD(Name.size()));
        Require(Seen.insert(Name).second && Entry.size_ <= 536870912 && (Entry.existed_ ? ValidHash(Entry.original_) : Entry.original_.empty())
            && (Entry.replacement_.empty() || ValidHash(Entry.replacement_)), "update-journal-entry");
        Result.files_.push_back(std::move(Entry));
    }
    Require(!Result.files_.empty() && Result.files_.back().name_ == "product-inventory.json", "update-journal-inventory");
    if (Value.object_.contains("promoted")) {
        for (const auto& Item : Value.At("promoted", Json::Kind::Array).array_) {
            RootCopy Copy{Item.At("path", Json::Kind::String).text_, Item.At("sha256", Json::Kind::String).text_};
            CheckProductRelative(Copy.name_); auto Name = Wide(Copy.name_); CharLowerBuffW(Name.data(), DWORD(Name.size()));
            Require(Result.promoted_.size() < 64 && Copy.name_.find('/') == std::string::npos && ValidHash(Copy.hash_) && Seen.insert(Name).second, "update-journal-promoted");
            Result.promoted_.push_back(std::move(Copy));
        }
    }
    return Result;
}
void Move(const Path& From, const Path& To, bool Replace = false) {
    CheckPlainPath(From); CheckPlainPath(To); std::filesystem::create_directories(To.parent_path()); CheckPlainPath(To);
    if (!Retried([&] { return MoveFileExW(From.c_str(), To.c_str(), MOVEFILE_WRITE_THROUGH | (Replace ? MOVEFILE_REPLACE_EXISTING : 0)) != FALSE; })) {
        const auto Error = GetLastError();
        throw std::runtime_error("update-move-failed: " + Utf8(From.wstring()) + " -> " + Utf8(To.wstring())
            + " (win32=" + std::to_string(Error) + ")");
    }
}
void Rollback(const Path& Root, const Path& Tx, Journal& Journal) {
    Journal.state_ = "rollingBack"; Save(Tx, Journal);
    // A recorded ROOT copy the product placed is removed; a changed file is the user's.
    for (const auto& Copy : Journal.promoted_) {
        const auto Destination = Root / Wide(Copy.name_); CheckPlainPath(Destination);
        if (std::filesystem::exists(Destination) && HashFile(Destination) == Copy.hash_
            && !Retried([&] { return DeleteFileW(Destination.c_str()) != FALSE; })) FailFile("update-rollback-delete", Destination);
    }
    for (std::size_t Count = Journal.files_.size(); Count; --Count) {
        const auto Index = Count - 1; const auto& Entry = Journal.files_[Index];
        const auto Destination = Root / Wide(Entry.name_), Backup = Tx / L"backup" / std::to_wstring(Index);
        CheckPlainPath(Destination); CheckPlainPath(Backup);
        if (std::filesystem::exists(Backup)) {
            Require(Entry.existed_ && HashFile(Backup) == Entry.original_, "update-backup-modified");
            if (std::filesystem::exists(Destination)) {
                const auto Hash = HashFile(Destination); Require(Hash == Entry.replacement_ || Hash == Entry.original_, "update-rollback-user-file-conflict");
            }
            Move(Backup, Destination, true);
        } else if (Entry.existed_) {
            Require(std::filesystem::exists(Destination) && HashFile(Destination) == Entry.original_, "update-backup-missing");
        } else if (std::filesystem::exists(Destination)) {
            Require(!Entry.replacement_.empty() && HashFile(Destination) == Entry.replacement_, "update-rollback-user-file-conflict");
            if (!Retried([&] { return DeleteFileW(Destination.c_str()) != FALSE; })) FailFile("update-rollback-delete", Destination);
        }
    }
    Journal.state_ = "rolledBack"; Save(Tx, Journal);
    Require(DeleteFileW((Root / L".update/active.json").c_str()), "update-active-remove");
}
void WaitParent(const Path& Root, unsigned Pid, std::uint64_t Created, std::wstring_view Handoff, bool* HandoffReady) {
    Require(Pid != 0 && Created != 0 && Pid != GetCurrentProcessId(), "update-parent-invalid");
    Handle Parent; Parent.value_ = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
    if (!Parent.value_) { Require(Handoff.empty() && GetLastError() == ERROR_INVALID_PARAMETER, "update-parent-open"); return; }
    // An exited process object can remain queryable while another handle is
    // retained, but its image path may already be unavailable.
    if (WaitForSingleObject(Parent.value_, 0) == WAIT_OBJECT_0) { Require(Handoff.empty(), "update-parent-exited-before-handoff"); return; }
    FILETIME Creation{}, Exit{}, Kernel{}, User{}; wchar_t Name[32768]{}; DWORD Length = DWORD(std::size(Name));
    Require(GetProcessTimes(Parent.value_, &Creation, &Exit, &Kernel, &User), "update-parent-query");
    // Verification can outlive the parent. Windows may already have reused
    // its PID; a different creation time proves that the original exited.
    // ApplyTransaction still checks every process under Root before writing.
    if (((std::uint64_t(Creation.dwHighDateTime) << 32) | Creation.dwLowDateTime) != Created) { Require(Handoff.empty(), "update-parent-changed-before-handoff"); return; }
    const bool Queried = QueryFullProcessImageNameW(Parent.value_, 0, Name, &Length);
    if (WaitForSingleObject(Parent.value_, 0) == WAIT_OBJECT_0) { Require(Handoff.empty(), "update-parent-exited-before-handoff"); return; }
    Require(Queried && Same(LongName(std::wstring(Name, Length)), (Root / L"HyperCommander.exe").wstring()), "update-parent-identity");
    if (!Handoff.empty()) {
        constexpr std::wstring_view Prefix = L"Local\\HyperCommander.Update.";
        Require(Handoff.starts_with(Prefix) && Handoff.size() == Prefix.size() + 36, "update-handoff-name");
        for (std::size_t Index = Prefix.size(); Index < Handoff.size(); ++Index) {
            const auto Ch = Handoff[Index];
            Require(Ch == '-' || Ch >= '0' && Ch <= '9' || Ch >= 'a' && Ch <= 'f', "update-handoff-name");
        }
        Handle Ready, Cancel;
        Ready.value_ = OpenEventW(EVENT_MODIFY_STATE, FALSE, (std::wstring(Handoff) + L".ready").c_str());
        Cancel.value_ = OpenEventW(SYNCHRONIZE, FALSE, (std::wstring(Handoff) + L".cancel").c_str());
        Require(Ready.value_ && Cancel.value_, "update-handoff-open");
        Require(WaitForSingleObject(Cancel.value_, 0) == WAIT_TIMEOUT, "update-handoff-cancelled");
        // All signed update inputs and the live parent have been checked. The
        // GUI may now close; cancellation must still prevent a delayed apply.
        Require(SetEvent(Ready.value_), "update-handoff-ready");
        if (HandoffReady) *HandoffReady = true;
        const HANDLE Waits[]{Cancel.value_, Parent.value_};
        const auto Result = WaitForMultipleObjects(DWORD(std::size(Waits)), Waits, FALSE, 30000);
        Require(Result != WAIT_OBJECT_0, "update-handoff-cancelled");
        Require(Result == WAIT_OBJECT_0 + 1, "update-parent-still-running");
        return;
    }
    Require(WaitForSingleObject(Parent.value_, 30000) == WAIT_OBJECT_0, "update-parent-still-running");
}
struct ProcessWindows { DWORD pid_; bool visible_ = false; };
BOOL CALLBACK FindVisibleProcessWindow(HWND Window, LPARAM Data) {
    auto& Query = *reinterpret_cast<ProcessWindows*>(Data);
    DWORD Pid = 0; GetWindowThreadProcessId(Window, &Pid);
    if (Pid == Query.pid_ && IsWindowVisible(Window)) Query.visible_ = true;
    return !Query.visible_;
}
BOOL CALLBACK FindProcessWindows(HWND Window, LPARAM Data) {
    auto& Query = *reinterpret_cast<ProcessWindows*>(Data);
    if (IsWindowVisible(Window)) {
        FindVisibleProcessWindow(Window, Data);
        if (!Query.visible_) EnumChildWindows(Window, FindVisibleProcessWindow, Data);
    }
    return !Query.visible_;
}
bool HasVisibleWindows(DWORD Pid) {
    ProcessWindows Query{Pid};
    Require(EnumWindows(FindProcessWindows, reinterpret_cast<LPARAM>(&Query)) || Query.visible_, "update-window-list");
    return Query.visible_;
}
void WaitProductExit(const Path& Root) {
    // The parent's job handles close during shutdown. Give its plugin hosts
    // time to exit, then retain the strict check before any file replacement.
    const auto Until = GetTickCount64() + 5000;
    while (OtherProductProcesses(Root)) {
        Require(GetTickCount64() < Until, "update-close-product-processes");
        Sleep(50);
    }
}
void CleanAcknowledged(const Path& Root, const Path& Tx, bool Retire) {
    CheckTransaction(Root, Tx); const auto Journal = Load(Tx); Require(Journal.state_ == "completed", "update-clean-state");
    const auto Release = ParseManifest(AuthenticateManifest(Tx / L"update-manifest.cat", Tx / L"update-manifest.json"));
    if (std::filesystem::exists(Tx / L"staging")) VerifyTree(Tx / L"staging", Release);
    if (std::filesystem::exists(Tx / L"portable.zip")) Require(HashFile(Tx / L"portable.zip", 1073741824) == Release.zipHash_, "update-clean-zip");
    std::set<Path> Allowed{Tx / L"journal.json", Tx / L"update-manifest.json", Tx / L"update-manifest.cat", Tx / L"restart.json", Tx / L"hc-updater.exe", Tx / L"HyperCommanderUpdater.exe", Tx / L"portable.zip"};
    if (std::filesystem::exists(Tx / L"hc-updater.exe")) VerifyProductSignature(Tx / L"hc-updater.exe");
    if (std::filesystem::exists(Tx / L"HyperCommanderUpdater.exe")) VerifyProductSignature(Tx / L"HyperCommanderUpdater.exe");
    for (std::size_t Index = 0; Index < Journal.files_.size(); ++Index) {
        const auto& Entry = Journal.files_[Index];
        const auto Backup = Tx / L"backup" / std::to_wstring(Index); Allowed.insert(Backup);
        if (std::filesystem::exists(Backup)) Require(Entry.existed_ && HashFile(Backup) == Entry.original_, "update-clean-backup");
        if (!Entry.replacement_.empty()) Allowed.insert(Tx / L"staging" / Wide(Entry.name_));
    }
    std::vector<Path> Files, Directories;
    for (const auto& Entry : std::filesystem::recursive_directory_iterator(Tx)) {
        CheckPlainPath(Entry.path()); Require(Under(Entry.path(), Tx), "update-clean-boundary");
        if (Entry.is_directory()) { if (Retire || Under(Entry.path(), Tx / L"staging") || Entry.path() == Tx / L"staging") Directories.push_back(Entry.path()); }
        else {
            Require(Allowed.contains(Entry.path()), "update-clean-unrecognized-file");
            if (Retire || Under(Entry.path(), Tx / L"staging") || Entry.path() == Tx / L"portable.zip") Files.push_back(Entry.path());
        }
    }
    for (const auto& File : Files) { CheckPlainPath(File); Require(DeleteFileW(File.c_str()), "update-clean-delete"); }
    std::sort(Directories.begin(), Directories.end(), [](const auto& A, const auto& B) { return A.native().size() > B.native().size(); });
    for (const auto& Directory : Directories) { CheckPlainPath(Directory); std::filesystem::remove(Directory); }
    if (Retire) std::filesystem::remove(Tx);
}
// Removes a transaction that never reached ApplyTransaction: its manifests,
// archive and staging tree. Any other content keeps the whole transaction.
void DiscardUnapplied(const Path& Tx, std::optional<std::filesystem::file_time_type> Cutoff) {
    if (std::filesystem::exists(Tx / L"journal.json")) return;
    const std::wstring_view Downloads[]{L"update-manifest.json", L"update-manifest.cat", L"portable.zip", L"HyperCommanderUpdater.exe"};
    std::vector<Path> Files, Directories; auto Newest = std::filesystem::last_write_time(Tx);
    for (const auto& Entry : std::filesystem::recursive_directory_iterator(Tx)) {
        const auto& Item = Entry.path(); CheckPlainPath(Item); Require(Under(Item, Tx), "update-clean-boundary");
        Newest = std::max(Newest, Entry.last_write_time());
        const bool Staged = Item == Tx / L"staging" || Under(Item, Tx / L"staging");
        if (Entry.is_directory()) { Require(Staged, "update-clean-unrecognized-file"); Directories.push_back(Item); continue; }
        // An interrupted QSaveFile leaves its temporary copy beside the target.
        const auto Name = Item.filename().wstring();
        const bool Download = Item.parent_path() == Tx && std::ranges::any_of(Downloads, [&](std::wstring_view Base) { return Name.starts_with(Base); });
        Require(Staged || Download, "update-clean-unrecognized-file"); Files.push_back(Item);
    }
    if (Cutoff && Newest > *Cutoff) return;
    for (const auto& File : Files) Require(DeleteFileW(File.c_str()), "update-clean-delete");
    std::sort(Directories.begin(), Directories.end(), [](const auto& A, const auto& B) { return A.native().size() > B.native().size(); });
    for (const auto& Directory : Directories) std::filesystem::remove(Directory);
    std::filesystem::remove(Tx);
}
}
// Antivirus and indexing scanners briefly open new files without sharing them.
// Retry those errors for a few seconds before the transaction rolls back.
bool Retried(const std::function<bool()>& Attempt, bool RetryAccessDenied) {
    const auto Until = GetTickCount64() + 5000; DWORD Delay = 50;
    for (;;) {
        if (Attempt()) return true;
        const auto Error = GetLastError();
        const bool Transient = Error == ERROR_SHARING_VIOLATION || Error == ERROR_LOCK_VIOLATION || (RetryAccessDenied && Error == ERROR_ACCESS_DENIED);
        if (!Transient || GetTickCount64() >= Until) { SetLastError(Error); return false; }
        Sleep(Delay); Delay = std::min<DWORD>(Delay * 2, 500);
    }
}
void CheckProductRelative(std::string_view Relative) {
    CheckRelative(Relative);
    // A client accepts only the paths its own build owned. Extend ownership in
    // update-contract.json; packages derive their oldest client from it.
    const auto Owned = [&] {
        const auto Full = Wide(Relative);
        for (const auto Directory : policy::ExcludedDirectories)
            if (Same(Full.substr(0, Directory.size()), Wide(Directory))) return false;
        if (Relative.starts_with(std::string(layout::HyperTagPackage) + '/') || Relative.starts_with(std::string(layout::HyperSshPackage) + '/'))
            return std::ranges::find(policy::CarriedRootFiles, Relative) != policy::CarriedRootFiles.end();
        if (Relative.find('/') != std::string_view::npos)
            return std::ranges::any_of(policy::OwnedDirectories, [&](std::string_view Directory) { return Relative.starts_with(Directory); });
        return std::ranges::find(policy::OwnedRootFiles, Relative) != std::end(policy::OwnedRootFiles)
            || (Relative.ends_with(".dll") && std::ranges::any_of(policy::OwnedRootDllPrefixes, [&](std::string_view Prefix) { return Relative.starts_with(Prefix); }));
    }();
    if (!Owned) throw std::runtime_error("update-unowned-path: " + std::string(Relative));
}
void CheckInstallRoot(const Path& Root) {
    Require(Root.is_absolute() && Root == Canonical(Root) && std::filesystem::is_directory(Root), "update-install-root");
    wchar_t Volume[32768]{}, Type[32]{};
    Require(GetVolumePathNameW(Root.c_str(), Volume, DWORD(std::size(Volume))) && GetDriveTypeW(Volume) != DRIVE_REMOTE
        && GetVolumeInformationW(Volume, nullptr, 0, nullptr, nullptr, nullptr, Type, DWORD(std::size(Type))) && (Same(Type, L"NTFS") || Same(Type, L"ReFS")), "update-requires-local-ntfs-or-refs");
    Handle Token; TOKEN_ELEVATION Elevation{}; DWORD Size = 0;
    Require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token.value_) && GetTokenInformation(Token.value_, TokenElevation, &Elevation, sizeof(Elevation), &Size)
        && !Elevation.TokenIsElevated, "update-elevated-process");
}
Path InstallRoot(const Path& Launched) {
    // Launch spellings can differ from the stored names in letter case and 8.3
    // names. Only those differences are normalized; a junction or SUBST root
    // keeps its spelling, so CheckInstallRoot still rejects it.
    try {
        const auto Stored = std::filesystem::weakly_canonical(Launched);
        auto Spelled = Launched.lexically_normal(); Spelled.make_preferred();
        if (Same(LongName(Spelled.wstring()), Stored.lexically_normal().wstring())) return Stored;
    } catch (const std::exception&) {}
    return Launched;
}
Path ExecutableRoot() {
    wchar_t Image[32768]{}; const auto Length = GetModuleFileNameW(nullptr, Image, DWORD(std::size(Image)));
    Require(Length && Length < std::size(Image), "update-executable-root"); return InstallRoot(Path(Image).parent_path());
}
void DurableWrite(const Path& File, std::string_view Bytes) {
    CheckPlainPath(File); const auto Temp = Path(File.wstring() + L".new"); CheckPlainPath(Temp);
    Handle Output; Output.value_ = CreateFileW(Temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Require(Output.value_ != INVALID_HANDLE_VALUE, "update-journal-open"); DWORD Written = 0;
    Require(Bytes.size() <= 1048576 && WriteFile(Output.value_, Bytes.data(), DWORD(Bytes.size()), &Written, nullptr) && Written == Bytes.size()
        && FlushFileBuffers(Output.value_), "update-journal-flush");
    CloseHandle(Output.value_); Output.value_ = INVALID_HANDLE_VALUE; Move(Temp, File, true);
}
bool StartupAllowed(const Path& Root) {
    try {
        CheckPlainPath(Root / L".update/active.json"); if (!std::filesystem::exists(Root / L".update/active.json")) return true;
        const auto State = Load(Active(Root)).state_; return State == "installed" || State == "completed" || State == "rolledBack";
    } catch (...) { return false; }
}
bool OtherProductProcesses(const Path& Root, unsigned IgnorePid, ProductProcessCheck Check) {
    Handle Snapshot; Snapshot.value_ = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); Require(Snapshot.value_ != INVALID_HANDLE_VALUE, "update-process-list");
    PROCESSENTRY32W Entry{sizeof(Entry)};
    if (!Process32FirstW(Snapshot.value_, &Entry)) return false;
    do {
        if (Entry.th32ProcessID == GetCurrentProcessId() || Entry.th32ProcessID == IgnorePid) continue;
        Handle Process; Process.value_ = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Entry.th32ProcessID);
        wchar_t Name[32768]{}; DWORD Size = DWORD(std::size(Name));
        if (Process.value_ && QueryFullProcessImageNameW(Process.value_, 0, Name, &Size)) {
            const auto Image = LongName(std::wstring(Name, Size));
            if (!Under(Image, Root)) continue;
            // Only our own windowless plugin host belongs to normal app
            // shutdown. Other instances and visible/embedded viewers still block.
            if (Check == ProductProcessCheck::BeforeRestart && Entry.th32ParentProcessID == GetCurrentProcessId()
                && Same(Path(Image).lexically_normal().wstring(), (Root / L"hc-plugin-host-x64.exe").lexically_normal().wstring())
                && !HasVisibleWindows(Entry.th32ProcessID)) continue;
            return true;
        }
        else if (Same(Entry.szExeFile, L"HyperCommander.exe") || Same(Entry.szExeFile, L"HyperCommanderAdmin.exe") || Same(Entry.szExeFile, L"HyperEditor.exe")) return true;
    } while (Process32NextW(Snapshot.value_, &Entry)); return false;
}
bool ImageRunning(const Path& File, bool IncludeUnqueryable) {
    Handle Snapshot; Snapshot.value_ = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); Require(Snapshot.value_ != INVALID_HANDLE_VALUE, "update-process-list");
    const auto Expected = File.lexically_normal().wstring(), Base = File.filename().wstring();
    PROCESSENTRY32W Entry{sizeof(Entry)};
    if (!Process32FirstW(Snapshot.value_, &Entry)) return false;
    do {
        Handle Process; Process.value_ = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Entry.th32ProcessID);
        wchar_t Name[32768]{}; DWORD Size = DWORD(std::size(Name));
        if (Process.value_ && QueryFullProcessImageNameW(Process.value_, 0, Name, &Size)) {
            if (Same(Path(LongName(std::wstring(Name, Size))).lexically_normal().wstring(), Expected)) return true;
        }
        // An image another account runs cannot be queried; its name decides.
        else if (IncludeUnqueryable && Same(Entry.szExeFile, Base)) return true;
    } while (Process32NextW(Snapshot.value_, &Entry)); return false;
}
bool PlaceWithinTransaction(const Path& Root, const std::vector<RootCopy>& Copies, const std::function<void()>& Place) {
    // No install-root check: the copy runs without one when nothing is active, and the
    // apply that created the transaction already proved the root updatable.
    auto RootLock = LockFile(Root); CheckPlainPath(Root / L".update/active.json");
    if (!std::filesystem::exists(Root / L".update/active.json")) return false;
    const auto Tx = Active(Root); auto Journal = Load(Tx);
    Require(Journal.state_ == "installed", "update-promotion-pending");
    // A listed name gets the copy as its replacement, so every helper's rollback,
    // including v2026.10.27.1 and later, accepts and restores it. Earlier helpers
    // reject unlisted names in a journal, so those go to promoted_ instead.
    bool Changed = false;
    for (const auto& Copy : Copies) {
        // Legacy helpers reject nested promoted names, even if a transaction
        // appeared between the promotion check and taking the journal lock.
        Require(Copy.name_.find('/') == std::string::npos, "update-promotion-pending");
        const auto Listed = std::ranges::find_if(Journal.files_, [&](const Entry& Item) { return Same(Wide(Item.name_), Wide(Copy.name_)); });
        if (Listed != Journal.files_.end()) {
            if (Listed->replacement_ == Copy.hash_) continue;
            Require(Listed->replacement_.empty(), "update-promotion-pending");
            Listed->replacement_ = Copy.hash_; Changed = true;
        } else if (std::ranges::none_of(Journal.promoted_, [&](const RootCopy& Item) { return Same(Wide(Item.name_), Wide(Copy.name_)) && Item.hash_ == Copy.hash_; })) {
            std::erase_if(Journal.promoted_, [&](const RootCopy& Item) { return Same(Wide(Item.name_), Wide(Copy.name_)); });
            Journal.promoted_.push_back(Copy); Changed = true;
        }
    }
    // The journal is durable before any ROOT file changes. A rollback that finds the
    // copy missing still restores the original from the backup.
    if (Changed) Save(Tx, Journal);
    Place(); return true;
}
void ApplyTransaction(const Path& InputRoot, const Path& InputTx, unsigned ParentPid, std::uint64_t ParentCreated, std::wstring_view Handoff, bool* HandoffReady) {
    if (HandoffReady) *HandoffReady = false;
    const auto Root = Canonical(InputRoot), Tx = Canonical(InputTx); CheckTransaction(Root, Tx); auto RootLock = Lock(Root);
    Require(!std::filesystem::exists(Root / L".update/active.json"), "update-recovery-required");
    const auto Manifest = ParseManifest(AuthenticateManifest(Tx / L"update-manifest.cat", Tx / L"update-manifest.json"));
    const auto Next = VerifyTree(Tx / L"staging", Manifest); const auto OriginalBytes = ReadBounded(Root / L"product-inventory.json", 1048576);
    const auto Old = ParseInventory(OriginalBytes); VerifyImageVersion(Root / L"HyperCommander.exe", Old.version_);
    Require(ParseVersion(Old.version_) >= ParseVersion(Manifest.minimum_) && ParseVersion(Old.version_) < ParseVersion(Manifest.version_), "update-version-order");
    std::map<std::string, ProductFile> Originals, Replacements;
    for (const auto& File : Old.files_) { CheckProductRelative(File.path_); Originals.emplace(File.path_, File); }
    for (const auto& File : Next.files_) { CheckProductRelative(File.path_); Replacements.emplace(File.path_, File); }
    Originals.emplace("product-inventory.json", ProductFile{"product-inventory.json", HashBytes(OriginalBytes), OriginalBytes.size()});
    const auto NextBytes = ReadBounded(Tx / L"staging/product-inventory.json", 1048576);
    Replacements.emplace("product-inventory.json", ProductFile{"product-inventory.json", Manifest.inventoryHash_, NextBytes.size()});
    // The ROOT copy of each carried file this updater knows changes and rolls back with
    // the runtime it was built with. A product-signed copy the old inventory does not
    // list is an original; any other copy is a user file and stays, as do unknown names.
    std::map<std::string, Path> Carriers;
    for (const auto Known : policy::CarriedRootFiles) {
        const std::string Name(Known); const auto Carried = Replacements.find(std::string(layout::RootCarrier) + '/' + Name);
        if (Carried == Replacements.end()) continue;
        const auto Copy = Root / Wide(Name); CheckPlainPath(Copy);
        // After carrier retirement the previous inventory still authenticates the installed
        // JSON and DLL copies. Never adopt an unlisted file from a user's WDX directory.
        if (Name.find('/') != Name.npos) {
            const auto Prior = Originals.find(Carried->first);
            if (Prior != Originals.end()) Originals.emplace(Name, ProductFile{Name, Prior->second.hash_, Prior->second.size_});
            else if (std::filesystem::exists(Copy)) throw std::runtime_error("update-user-file-conflict");
        }
        if (!Originals.contains(Name) && std::filesystem::exists(Copy)) {
            try { VerifyProductSignature(Copy, Name); } catch (const std::exception&) { continue; }
            Originals.emplace(Name, ProductFile{Name, HashFile(Copy), std::filesystem::file_size(Copy)});
        }
        Replacements.emplace(Name, ProductFile{Name, Carried->second.hash_, Carried->second.size_});
        Carriers.emplace(Name, Tx / L"staging" / Wide(Carried->first));
    }
    WaitParent(Root, ParentPid, ParentCreated, Handoff, HandoffReady); WaitProductExit(Root);
    std::map<std::string, int> Names;
    for (const auto& [Name, File] : Originals) Names.emplace(Name, 0);
    for (const auto& [Name, File] : Replacements) Names.emplace(Name, 0);
    Names.erase("product-inventory.json"); std::vector<std::string> Ordered;
    for (const auto& [Name, Index] : Names) Ordered.push_back(Name); Ordered.push_back("product-inventory.json");
    Require(Ordered.size() <= 4096, "update-journal-count"); Journal Journal{"prepared", {}};
    for (const auto& Name : Ordered) {
        const auto Destination = Root / Wide(Name); CheckPlainPath(Destination); const bool Exists = std::filesystem::exists(Destination);
        const auto Original = Originals.find(Name), Replacement = Replacements.find(Name);
        Require(!Exists || Original != Originals.end(), "update-user-file-conflict");
        if (Exists) VerifyProductFile(Destination, Name, Original->second.hash_, Original->second.size_);
        Journal.files_.push_back({Name, Exists ? Original->second.hash_ : "", Replacement == Replacements.end() ? "" : Replacement->second.hash_,
            Exists ? Original->second.size_ : 0, Exists});
    }
    std::filesystem::create_directories(Tx / L"backup"); Require(std::filesystem::is_empty(Tx / L"backup"), "update-backup-not-empty");
    Save(Tx, Journal); DurableWrite(Root / L".update/active.json", "{\"transaction\":" + QuoteJson(Utf8(Tx.filename().wstring())) + "}");
    try {
        Require(!OtherProductProcesses(Root), "update-close-product-processes"); Journal.state_ = "applying"; Save(Tx, Journal);
        for (std::size_t Index = 0; Index < Journal.files_.size(); ++Index) {
            const auto& Entry = Journal.files_[Index]; const auto Destination = Root / Wide(Entry.name_);
            if (Entry.existed_) { Require(HashFile(Destination) == Entry.original_, "update-product-changed"); Move(Destination, Tx / L"backup" / std::to_wstring(Index)); }
            if (!Entry.replacement_.empty()) {
                const auto& File = Replacements.at(Entry.name_); const auto Temp = Tx / L"replacement.tmp"; CheckPlainPath(Temp);
                const auto Carrier = Carriers.find(Entry.name_);
                const auto Source = Carrier != Carriers.end() ? Carrier->second : Tx / L"staging" / Wide(Entry.name_);
                if (!Retried([&] { return CopyFileW(Source.c_str(), Temp.c_str(), FALSE) != FALSE; })) FailFile("update-copy-failed", Source);
                VerifyProductFile(Temp, Entry.name_, File.hash_, File.size_);
                Handle Flush; Flush.value_ = CreateFileW(Temp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                Require(Flush.value_ != INVALID_HANDLE_VALUE && FlushFileBuffers(Flush.value_), "update-product-flush");
                CloseHandle(Flush.value_); Flush.value_ = INVALID_HANDLE_VALUE; Move(Temp, Destination);
            }
        }
        VerifyTree(Root, Manifest, false);
        for (const auto& [Name, Carrier] : Carriers) { const auto& File = Replacements.at(Name); VerifyProductFile(Root / Wide(Name), Name, File.hash_, File.size_); }
        Journal.state_ = "installed"; Save(Tx, Journal);
    } catch (...) { const auto Error = std::current_exception(); Rollback(Root, Tx, Journal); std::rethrow_exception(Error); }
}
bool SearchRestartPending(const Path& Transaction) {
    // 일반 실행이나 오래된 수동 복구에서 과거의 상주 프로그램을 다시 띄우지 않는다.
    try {
        const auto File = Transaction / L"restart.json";
        CheckPlainPath(File);
        const auto Age = std::filesystem::file_time_type::clock::now() - std::filesystem::last_write_time(File);
        if (Age < std::chrono::seconds::zero() || Age > std::chrono::minutes(15)) return false;
        const auto Data = ParseJson(ReadBounded(File, 32768));
        return Data.object_.contains("hyperSearchDirectories")
            && !Data.At("hyperSearchDirectories", Json::Kind::Array).array_.empty()
            && Path(Wide(Data.At("configDirectory", Json::Kind::String).text_)).is_absolute();
    } catch (const std::exception&) { return false; }
}
Path RecoverTransaction(const Path& InputRoot) {
    const auto Root = Canonical(InputRoot); auto RootLock = Lock(Root); const auto Tx = Active(Root);
    Require(!OtherProductProcesses(Root), "update-close-product-processes"); auto Journal = Load(Tx);
    Require(Journal.state_ != "completed", "update-already-acknowledged"); Rollback(Root, Tx, Journal);
    return Tx;
}
void AcknowledgeTransaction(const Path& InputRoot) {
    const auto Root = Canonical(InputRoot); auto RootLock = Lock(Root);
    if (!std::filesystem::exists(Root / L".update/active.json")) return;
    const auto Tx = Active(Root); auto Journal = Load(Tx); Require(Journal.state_ == "installed" || Journal.state_ == "completed", "update-not-installed");
    const auto Manifest = ParseManifest(AuthenticateManifest(Tx / L"update-manifest.cat", Tx / L"update-manifest.json")); VerifyTree(Root, Manifest, false);
    Journal.state_ = "completed"; Save(Tx, Journal); Require(DeleteFileW((Root / L".update/active.json").c_str()), "update-active-remove");
    // A healthy version retains one original-file backup. Unknown or modified
    // transaction contents are preserved instead of recursively deleted.
    try {
        const auto Ready = Root / L".update/ready.json";
        if (std::filesystem::exists(Ready) && ParseJson(ReadBounded(Ready, 4096)).At("transaction", Json::Kind::String).text_ == Utf8(Tx.filename().wstring())) DeleteFileW(Ready.c_str());
        CleanAcknowledged(Root, Tx, false);
        for (const auto& Entry : std::filesystem::directory_iterator(Root / L".update")) {
            if (!Entry.is_directory() || Entry.path() == Tx) continue;
            try { CleanAcknowledged(Root, Entry.path(), true); } catch (...) {}
        }
    } catch (...) {}
}
void PruneTransactions(const Path& InputRoot, const Path& Own, std::chrono::seconds MinimumAge) {
    // Cleanup is optional: skip it rather than wait while an update holds the root.
    const auto Root = Canonical(InputRoot); auto RootLock = Lock(Root, 0);
    // Prepared and applied transactions stay. An unreadable reference stops pruning.
    std::set<std::wstring> Referenced;
    for (const auto Name : {L"active.json", L"ready.json"}) {
        const auto File = Root / L".update" / Name;
        if (std::filesystem::exists(File)) Referenced.insert(Wide(ParseJson(ReadBounded(File, 4096)).At("transaction", Json::Kind::String).text_));
    }
    // Other instances may still be downloading; only the caller's own earlier
    // transaction is removed regardless of age.
    const auto Cutoff = std::filesystem::file_time_type::clock::now() - MinimumAge;
    for (const auto& Entry : std::filesystem::directory_iterator(Root / L".update")) {
        const auto Name = Entry.path().filename().wstring();
        if (!Entry.is_directory() || Referenced.contains(Name)) continue;
        try {
            CheckTransaction(Root, Entry.path());
            DiscardUnapplied(Entry.path(), !Own.empty() && Name == Own.filename().wstring() ? std::nullopt : std::optional(Cutoff));
        } catch (const std::exception&) {}
    }
}
}
