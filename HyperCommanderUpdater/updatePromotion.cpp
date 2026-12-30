#include "stdafx.h"
#include "updatePromotion.hpp"

/// 기타 헤더파일
#include "updateIndexService.hpp"
#include "updateOwnershipPolicy.hpp"
#include "updateTransaction.hpp"

/// 고유 라이브러리
#include "commonLibs/layout/productLayout.hpp"
#include "commonLibs/index/serviceProtection.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <algorithm>

namespace hc::update {
namespace {
struct Failure : std::runtime_error {
    Failure(const char* Code, const Path& File, DWORD Error)
        : std::runtime_error(std::string(Code) + ": " + Utf8(File.wstring()) + " (win32=" + std::to_string(Error) + ")"), win32_(Error) {}
    DWORD win32_;
};
[[noreturn]] void Fail(const char* Code, const Path& File) { throw Failure(Code, File, GetLastError()); }
struct Handle {
    HANDLE value_ = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
};
struct Carried { std::string name_, relative_, hash_; std::uint64_t size_ = 0; Path carrier_, target_; };
// Debug builds are unsigned; their inventory hash alone ties a copy to the build.
void VerifyCarried(const Path& File, const Carried& Item, std::string_view Relative) {
#ifdef _DEBUG
    CheckRelative(Relative);
    if (std::filesystem::file_size(File) != Item.size_ || HashFile(File) != Item.hash_) throw std::runtime_error("update-file-hash: " + std::string(Relative));
#else
    VerifyProductFile(File, Relative, Item.hash_, Item.size_);
#endif
}
bool ProductSigned(const Path& File, std::string_view Name) {
#ifdef _DEBUG
    // A differing copy in a Debug build folder is a fresh build of the program: keep it.
    return false;
#else
    try { VerifyProductSignature(File, Name); return true; } catch (const std::exception&) { return false; }
#endif
}
bool Elevated() {
    Handle Token; TOKEN_ELEVATION Elevation{}; DWORD Size = 0;
    return OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token.value_)
        && GetTokenInformation(Token.value_, TokenElevation, &Elevation, sizeof(Elevation), &Size) && Elevation.TokenIsElevated;
}
// Instances of one installation take turns; other installations do not wait.
std::wstring MutexName(const Path& Root) {
    auto Text = Root.lexically_normal().wstring(); CharLowerBuffW(Text.data(), DWORD(Text.size()));
    return L"Local\\HyperCommander.RootPromotion." + Wide(HashBytes(Utf8(Text)).substr(0, 32));
}
// The copy is verified again where it lands, so a carrier changed after the first
// check never reaches ROOT. The rename is atomic on NTFS and ReFS. Aside: the target may
// stay mapped by another account's user-mode indexer (accepted writable service installation).
void Place(const Carried& Item, bool ProtectedService, bool Aside) {
    CheckPlainPath(Item.target_.parent_path());
    std::filesystem::create_directories(Item.target_.parent_path());
    CheckPlainPath(Item.target_.parent_path());
    auto Temp = Path(Item.target_.wstring() + L".hc-promote"); CheckPlainPath(Temp);
    const bool Nested = Item.name_.find('/') != std::string::npos;
    // Leave a pre-existing WFX scratch file alone, including after an interrupted copy.
    if (Item.name_.starts_with(std::string(layout::HyperSshPackage) + '/') && std::filesystem::is_regular_file(Temp)) {
        Temp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
        CheckPlainPath(Temp);
    }
    if (!Item.name_.starts_with(std::string(layout::HyperSshPackage) + '/') && std::filesystem::exists(Temp) && !Retried([&] { return DeleteFileW(Temp.c_str()) != FALSE; })) Fail("update-promote-temp", Temp);
    // A read-only folder fails at once instead of after the transient-lock retries.
    { Handle Probe; Probe.value_ = CreateFileW(Temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (Probe.value_ == INVALID_HANDLE_VALUE) Fail("update-promote-access", Temp); }
    try {
        if (!Retried([&] { return CopyFileW(Item.carrier_.c_str(), Temp.c_str(), FALSE) != FALSE; })) Fail("update-promote-copy", Temp);
        VerifyCarried(Temp, Item, Item.name_);
        if (ProtectedService) {
            using namespace index::service;
            if (const auto Reason = FailureAt(Temp, Check::Product)) throw std::runtime_error(Reason);
        }
        { Handle Flush; Flush.value_ = CreateFileW(Temp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
          if (Flush.value_ == INVALID_HANDLE_VALUE || !FlushFileBuffers(Flush.value_)) Fail("update-promote-flush", Temp); }
        if (!Retried([&] { return MoveFileExW(Temp.c_str(), Item.target_.c_str(), (Nested ? 0 : MOVEFILE_REPLACE_EXISTING) | MOVEFILE_WRITE_THROUGH) != FALSE; })) {
            if (!Aside || GetLastError() != ERROR_ACCESS_DENIED) Fail("update-promote-move", Item.target_);
            MoveOverRunningImage(Temp, Item.target_);
        }
    } catch (...) { DeleteFileW(Temp.c_str()); throw; }
}
}
void MoveOverRunningImage(const Path& Prepared, const Path& Target) {
    CheckPlainPath(Prepared); CheckPlainPath(Target);
    wchar_t Id[32]{}; swprintf_s(Id, L"%08lx%016llx", GetCurrentProcessId(), GetTickCount64());
    const auto Retired = Path(Target.wstring() + L".hc-retired-" + Id); CheckPlainPath(Retired);
    if (!MoveFileExW(Target.c_str(), Retired.c_str(), MOVEFILE_WRITE_THROUGH)) Fail("update-promote-aside", Target);
    if (!MoveFileExW(Prepared.c_str(), Target.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const auto Error = GetLastError();
        MoveFileExW(Retired.c_str(), Target.c_str(), MOVEFILE_WRITE_THROUGH);
        throw Failure("update-promote-move", Target, Error);
    }
    // Succeeds once the other process has exited; otherwise a later promotion removes it.
    DeleteFileW(Retired.c_str());
}
std::size_t RemoveRetiredImages(const Path& Target) {
    std::size_t Removed = 0;
    std::error_code Error;
    const auto Prefix = Target.filename().wstring() + L".hc-retired-";
    for (std::filesystem::directory_iterator It(Target.parent_path(), Error), End; !Error && It != End; It.increment(Error)) {
        const auto Name = It->path().filename().wstring();
        if (Name.size() <= Prefix.size() || CompareStringOrdinal(Name.c_str(), int(Prefix.size()), Prefix.c_str(), int(Prefix.size()), TRUE) != CSTR_EQUAL) continue;
        if (It->is_regular_file(Error) && !(GetFileAttributesW(It->path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) && DeleteFileW(It->path().c_str())) ++Removed;
    }
    return Removed;
}
const char* PromotionStatusName(PromotionStatus Status) {
    switch (Status) {
    case PromotionStatus::Done: return "done";
    case PromotionStatus::Pending: return "pending";
    case PromotionStatus::Busy: return "busy";
    case PromotionStatus::Foreign: return "foreign";
    case PromotionStatus::Failed: return "failed";
    }
    return "unknown";
}
PromotionResult PromoteRootFiles(const Path& InputRoot) {
    PromotionResult Result;
    const auto Stop = [&](PromotionStatus Status) { Result.status_ = Status; return Result; };
    try {
        // No install-root check: manual ZIP installations on FAT, exFAT, network or
        // elevated runs also need HyperCompare. Links are still refused.
        const auto Root = InstallRoot(InputRoot);
        if (!Root.is_absolute()) throw std::runtime_error("update-install-root");
        CheckPlainPath(Root);
        Handle Mutex; Mutex.value_ = CreateMutexW(nullptr, FALSE, MutexName(Root).c_str());
        // An elevated instance's mutex refuses this token; it is promoting right now.
        if (!Mutex.value_) return Stop(PromotionStatus::Busy);
        const auto Waited = WaitForSingleObject(Mutex.value_, 15000);
        if (Waited != WAIT_OBJECT_0 && Waited != WAIT_ABANDONED) return Stop(PromotionStatus::Busy);
        struct Release { HANDLE value_; ~Release() { ReleaseMutex(value_); } } Unlock{Mutex.value_};
        // Old indexer images moved aside while another account still ran them.
        RemoveRetiredImages(Root / L"hc-indexd.exe");

        const auto Inventory = ParseJson(ReadBounded(Root / L"product-inventory.json", 1048576));
        const auto& Files = Inventory.At("files", Json::Kind::Array).array_;
        CheckPluginCarriers(Files);
        std::vector<Carried> Bundle;
        // A legacy updater rejects nested names in its promoted[] journal. Keep plugin
        // carriers intact until acknowledgement. New updaters journal the targets during apply.
        const bool Active = std::filesystem::exists(Root / L".update/active.json");
        for (const auto Known : policy::CarriedRootFiles) {
            const std::string Name(Known), Relative = std::string(layout::RootCarrier) + '/' + Name;
            const auto Listed = std::ranges::find_if(Files, [&](const Json& Entry) { return Entry.At("path", Json::Kind::String).text_ == Relative; });
            if (Listed == Files.end() || (Active && Name.find('/') != Name.npos)) continue;
            Bundle.push_back({Name, Relative, Listed->At("sha256", Json::Kind::String).text_, Listed->At("size", Json::Kind::Number).number_,
                Root / Wide(Relative), Root / Wide(Name)});
        }
        // The contract lists each program before its worker. Workers change first, so a
        // program that starts meanwhile never finds a worker older than itself.
        std::ranges::reverse(Bundle);
        std::vector<const Carried*> Stale;
        for (const auto& Item : Bundle) {
            CheckPlainPath(Item.target_);
            if (!std::filesystem::exists(Item.target_) || HashFile(Item.target_) != Item.hash_) Stale.push_back(&Item);
        }
        if (Stale.empty()) return Result;
        for (const auto* Item : Stale)
            if (std::filesystem::exists(Item->target_) && (Item->name_.find('/') != std::string::npos || !ProductSigned(Item->target_, Item->name_))) return Stop(PromotionStatus::Foreign);
        for (const auto* Item : Stale) VerifyCarried(Item->carrier_, *Item, Item->relative_);
        const auto Indexer = std::ranges::find_if(Stale, [](const Carried* Item) { return Item->name_ == "hc-indexd.exe"; });
        const bool ChangesIndexer = Indexer != Stale.end();
        const auto Service = ChangesIndexer ? InstalledIndexService(Root) : IndexServiceKind::None;
        const bool ProtectedService = Service == IndexServiceKind::Protected;
        if (ProtectedService) {
            VerifyProductFile((*Indexer)->carrier_, (*Indexer)->relative_, (*Indexer)->hash_, (*Indexer)->size_);
            if (std::filesystem::exists(Root / L".update/active.json")) return Stop(PromotionStatus::Pending);
        }
        // A protected service needs the elevated helper. An accepted writable installation is replaced with
        // this token after the caller stopped the service with control code 128 (UpdateStoppedIndexService).
        switch (PlanIndexServiceUpdate(Service, Service == IndexServiceKind::AcceptedWritable && !IndexServiceStopped(Root), Elevated())) {
        case IndexServiceStep::Elevate: return {PromotionStatus::Pending, {}, "update-index-service-elevation"};
        case IndexServiceStep::StopService: return {PromotionStatus::Pending, {}, "update-index-service-stop"};
        case IndexServiceStep::Replace: break;
        }
        if (ProtectedService && CompareStringOrdinal(ExecutableRoot().c_str(), -1, Root.c_str(), -1, TRUE) != CSTR_EQUAL)
            return {PromotionStatus::Failed, {}, "update-index-service-root"};
        // 이전 업데이터가 모르는 플러그인은 상태 확인 뒤에 처음 설치한다. 이때 이미 최신인
        // HyperSearch가 자동 실행되어도 막지 않는다. 실행 파일을 바꿀 때는 종전처럼 묶음 전체를 검사한다.
        const bool PluginsOnly = std::ranges::all_of(Stale, [](const Carried* Item) {
            return Item->name_.find('/') != std::string::npos;
        });
        bool IndexerAside = false;
        for (const auto& Item : Bundle) {
            if (PluginsOnly && Item.name_ == "HyperSearch.exe") continue;
            if (Item.name_ == "hc-indexd.exe") {
                if (!ChangesIndexer) continue;
                const bool Stopped = Service != IndexServiceKind::None && IndexServiceStopped(Root);
                switch (PlanIndexImage(Service, Stopped, ImageRunning(Item.target_, false), ImageRunning(Item.target_))) {
                case IndexImageStep::CloseUserInstance: return {PromotionStatus::Busy, {}, "update-index-user-running"};
                case IndexImageStep::PlaceAside: IndexerAside = true; continue;
                case IndexImageStep::Place: continue;
                }
            }
            if (!ImageRunning(Item.target_)) continue;
            return Stop(PromotionStatus::Busy);
        }
        // An accepted writable installation takes the same atomic placement as any portable copy: the new
        // file belongs to this user, which its recorded acceptance covers (index-service-owner).
        const auto PlaceAll = [&] {
            std::vector<const Carried*> Created;
            Created.reserve(Stale.size());
            try {
                for (const auto* Item : Stale) {
                    Place(*Item, ProtectedService, IndexerAside && Item->name_ == "hc-indexd.exe");
                    if (Item->name_.find('/') != std::string::npos) Created.push_back(Item);
                }
            } catch (...) {
                // Nested targets were created exclusively. Preserve any subsequent user change.
                for (const auto* Item : Created) {
                    try {
                        CheckPlainPath(Item->target_);
                        if (HashFile(Item->target_) == Item->hash_) DeleteFileW(Item->target_.c_str());
                    } catch (const std::exception&) {}
                }
                throw;
            }
        };
        if (std::filesystem::exists(Root / L".update/active.json")) {
            // An elevated process never changes a transaction (update-contract.json elevatedInstall).
            if (Elevated()) return Stop(PromotionStatus::Pending);
            std::vector<RootCopy> Copies;
            for (const auto* Item : Stale) Copies.push_back({Item->name_, Item->hash_});
            try { if (!PlaceWithinTransaction(Root, Copies, PlaceAll)) PlaceAll(); }
            catch (const Failure&) { throw; }
            catch (const std::runtime_error& Error) {
                const std::string_view Code(Error.what());
                if (Code.starts_with("update-promotion-pending") || Code.starts_with("update-root-locked")) return Stop(PromotionStatus::Pending);
                throw;
            }
        } else PlaceAll();
        for (const auto* Item : Stale) Result.promoted_.push_back(Item->name_);
        return Result;
    } catch (const Failure& Error) {
        Result.status_ = PromotionStatus::Failed; Result.error_ = Error.what(); Result.win32_ = Error.win32_;
    } catch (const std::exception& Error) {
        Result.status_ = PromotionStatus::Failed; Result.error_ = Error.what();
    } catch (...) {
        Result.status_ = PromotionStatus::Failed; Result.error_ = "update-promote-failed";
    }
    return Result;
}
RetireResult RetireCarriers(const Path& InputRoot) {
    RetireResult Result;
    try {
        const auto Root = InstallRoot(InputRoot);
        if (!Root.is_absolute()) throw std::runtime_error("update-install-root");
        CheckPlainPath(Root);
        // The same lock as promotion: another instance may be copying from these carriers.
        Handle Mutex; Mutex.value_ = CreateMutexW(nullptr, FALSE, MutexName(Root).c_str());
        if (!Mutex.value_) return Result;
        const auto Waited = WaitForSingleObject(Mutex.value_, 15000);
        if (Waited != WAIT_OBJECT_0 && Waited != WAIT_ABANDONED) return Result;
        struct Release { HANDLE value_; ~Release() { ReleaseMutex(value_); } } Unlock{Mutex.value_};
        // The health check of an applied update verifies every inventory file, carriers included.
        if (std::filesystem::exists(Root / L".update/active.json")) return Result;
        const auto Inventory = ParseJson(ReadBounded(Root / L"product-inventory.json", 1048576));
        const auto& Files = Inventory.At("files", Json::Kind::Array).array_;
        CheckPluginCarriers(Files);
        struct Listed { std::string relative_, hash_; };
        std::vector<Listed> Carriers;
        for (const auto Known : policy::CarriedRootFiles) {
            const std::string Name(Known), Relative = std::string(layout::RootCarrier) + '/' + Name;
            const auto Entry = std::ranges::find_if(Files, [&](const Json& Item) { return Item.At("path", Json::Kind::String).text_ == Relative; });
            if (Entry == Files.end()) continue;
            const auto Hash = Entry->At("sha256", Json::Kind::String).text_;
            const auto Target = Root / Wide(Name); CheckPlainPath(Target);
            // A carrier is the only source of its ROOT copy until that copy is current.
            if (!std::filesystem::exists(Target) || HashFile(Target) != Hash) return Result;
            Carriers.push_back({Relative, Hash});
        }
        // A protected installation (Program Files) denies a standard token at once and on every start; the elevated
        // --promote retires its carriers there. Waiting the denial out like a scanner's lock cost about 5 s per
        // carrier on each HC start, so only an elevated token retries ERROR_ACCESS_DENIED.
        const bool Privileged = Elevated();
        for (const auto& Item : Carriers) {
            const auto Carrier = Root / Wide(Item.relative_); CheckPlainPath(Carrier);
            if (!std::filesystem::exists(Carrier) || HashFile(Carrier) != Item.hash_) continue;
            // A scanner holding the file briefly is waited for; a lasting lock leaves it for the next start.
            if (Retried([&] { return DeleteFileW(Carrier.c_str()) != FALSE; }, Privileged)) Result.removed_.push_back(Item.relative_);
            else if (!Privileged && GetLastError() == ERROR_ACCESS_DENIED) Result.error_ = "update-retire-access-denied";
        }
        std::error_code Ignored;
        const auto Folder = Root / Wide(std::string(layout::RootCarrier));
        for (const auto Package : {layout::HyperTagPackage, layout::HyperSshPackage}) {
            for (auto Dir = Folder / Wide(Package); Dir != Folder; Dir = Dir.parent_path()) {
                CheckPlainPath(Dir);
                if (!std::filesystem::is_directory(Dir, Ignored) || !std::filesystem::is_empty(Dir, Ignored)) break;
                RemoveDirectoryW(Dir.c_str());
            }
        }
        if (std::filesystem::is_directory(Folder, Ignored) && std::filesystem::is_empty(Folder, Ignored)) std::filesystem::remove(Folder, Ignored);
        Result.retired_ = true;
    } catch (const std::exception& Error) {
        Result.error_ = Error.what();
    } catch (...) {
        Result.error_ = "update-retire-failed";
    }
    return Result;
}
}
