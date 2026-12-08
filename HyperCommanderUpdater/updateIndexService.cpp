#include "stdafx.h"
#include "updateIndexService.hpp"
#include "updateTransaction.hpp"
#include "commonLibs/index/serviceProtection.hpp"
#include "HyperIndexer/service/indexService.hpp"
#include <TlHelp32.h>

namespace hc::update
{
    namespace
    {
        using namespace hc::index::service;
        struct ServiceHandle {
            SC_HANDLE value_ = nullptr;
            ServiceHandle() = default;
            ServiceHandle(const ServiceHandle&) = delete;
            ~ServiceHandle() { if (value_) CloseServiceHandle(value_); }
        };

        // 전체 업데이트 때 멈춘 서비스를 다시 시작할 HC에게 남기는 표식(사용자별, 설치 경로).
        constexpr wchar_t RestartKey[] = L"Software\\HyperCommander\\Indexer";
        constexpr wchar_t RestartValue[] = L"RestartServiceAfterUpdate";

        void WinFailure(const char* Reason, DWORD Code = GetLastError())
        {
            throw std::runtime_error(std::string(Reason) + ": win32=" + std::to_string(Code));
        }

        // 관리자 보호 설치이거나, 권한·소유자 사유만 있고 등록 때 위험 동의가 기록된 설치만 통과한다.
        IndexServiceKind RequireServiceInstall(const Path& Root)
        {
            Path Failed;
            bool Writable = false;
            if (const auto Reason = ServiceInstallationFailure(Root, Failed, &Writable)) throw std::runtime_error(Reason);
            return Writable ? IndexServiceKind::AcceptedWritable : IndexServiceKind::Protected;
        }

        // The controller passes its root with '/' separators. The registered command always uses '\\' (hc-indexd and
        // HyperCommanderAdmin write QDir::toNativeSeparators), so every entry point works on the lexically normal
        // spelling without a trailing separator.
        Path ServiceRoot(const Path& Root)
        {
            return Path(InstallRootText(Root));
        }

        // Missing: no service of that name (ERROR_SERVICE_DOES_NOT_EXIST). Other: registered with another command.
        enum class Registration { Missing, Other, Matching };
        Registration OpenRegistration(const Path& Root, ServiceHandle& Service, DWORD Access)
        {
            ServiceHandle Manager;
            Manager.value_ = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
            if (!Manager.value_) WinFailure("update-index-service-manager");
            Service.value_ = OpenServiceW(Manager.value_, ServiceName, SERVICE_QUERY_CONFIG | Access);
            if (!Service.value_) {
                if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) return Registration::Missing;
                WinFailure("update-index-service-open");
            }
            DWORD Size = 0;
            QueryServiceConfigW(Service.value_, nullptr, 0, &Size);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || Size == 0) WinFailure("update-index-service-config");
            std::vector<BYTE> Buffer(Size);
            auto* Config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(Buffer.data());
            if (!QueryServiceConfigW(Service.value_, Config, Size, &Size)) WinFailure("update-index-service-config");
            return Config->lpBinaryPathName && MatchesServiceCommand(Root, Config->lpBinaryPathName) ? Registration::Matching : Registration::Other;
        }

        // True when the service is registered with exactly this installation's command.
        bool OpenMatching(const Path& Root, ServiceHandle& Service, DWORD Access)
        {
            return OpenRegistration(Root, Service, Access) == Registration::Matching;
        }

        IndexServiceKind MatchingService(const Path& Root, ServiceHandle& Service, DWORD Access)
        {
            return OpenMatching(Root, Service, Access) ? RequireServiceInstall(Root) : IndexServiceKind::None;
        }

        DWORD State(SC_HANDLE Service)
        {
            SERVICE_STATUS Status{};
            if (!QueryServiceStatus(Service, &Status)) WinFailure("update-index-service-status");
            return Status.dwCurrentState;
        }

        void Wait(SC_HANDLE Service, DWORD Target)
        {
            const auto Deadline = GetTickCount64() + 30000;
            for (;;) {
                const auto Current = State(Service);
                if (Current == Target) return;
                if (Target == SERVICE_RUNNING && Current == SERVICE_STOPPED) WinFailure("update-index-service-start", ERROR_SERVICE_NOT_ACTIVE);
                if (GetTickCount64() >= Deadline) WinFailure("update-index-service-timeout", WAIT_TIMEOUT);
                Sleep(100);
            }
        }

        // True while the service process or a process it started (its evbridge) still exists. The snapshot needs no
        // access to the SYSTEM process, which a standard user may not open even for SYNCHRONIZE.
        bool ServiceTreeAlive(DWORD Pid)
        {
            if (!Pid) return false;
            const HANDLE Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (Snapshot == INVALID_HANDLE_VALUE) WinFailure("update-process-list");
            struct CloseSnapshot { HANDLE h_; ~CloseSnapshot() { CloseHandle(h_); } } Close{Snapshot};
            PROCESSENTRY32W Entry{sizeof(Entry)};
            for (bool More = Process32FirstW(Snapshot, &Entry) != FALSE; More; More = Process32NextW(Snapshot, &Entry) != FALSE) {
                if ((Entry.th32ProcessID == Pid || Entry.th32ParentProcessID == Pid)
                    && CompareStringOrdinal(Entry.szExeFile, -1, L"hc-indexd.exe", -1, TRUE) == CSTR_EQUAL) return true;
            }
            return false;
        }

        // 128(업데이트 준비)로 정상 종료시키고, 그 서비스 프로세스와 그것이 띄운 evbridge가 내려갈 때까지만 기다린다.
        // *ControlSent는 128을 보낸 뒤 true다: 그 뒤의 실패는 호출한 쪽이 서비스를 다시 시작해야 한다.
        void PrepareStopped(SC_HANDLE Service, bool Protected, bool* ControlSent)
        {
            SERVICE_STATUS_PROCESS Before{};
            DWORD Needed = 0;
            if (!QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&Before), sizeof(Before), &Needed))
                WinFailure("update-index-service-status");
            const auto Process = Protected && Before.dwProcessId ? OpenProcess(SYNCHRONIZE, FALSE, Before.dwProcessId) : nullptr;
            struct CloseProcess { HANDLE h_; ~CloseProcess() { if (h_) CloseHandle(h_); } } Close{Process};
            SERVICE_STATUS Status{};
            if (!ControlService(Service, PrepareUpdate, &Status)) WinFailure("update-index-service-prepare");
            if (ControlSent) *ControlSent = true;
            Wait(Service, SERVICE_STOPPED);
            if (Protected) {
                // The dispatcher joins the bridge job before reporting STOPPED. SCM-only clients
                // may lack SYNCHRONIZE on SYSTEM; signed placement then reports any remaining lock.
                if (Process && WaitForSingleObject(Process, 30000) != WAIT_OBJECT_0) WinFailure("update-index-service-image-busy", WAIT_TIMEOUT);
                return;
            }
            // Only this service's own process tree is waited for. Another account's user-mode indexer from the
            // same folder keeps running; the placement moves the image it still maps aside.
            const auto Deadline = GetTickCount64() + 30000;
            while (ServiceTreeAlive(Before.dwProcessId)) {
                if (GetTickCount64() >= Deadline) WinFailure("update-index-service-image-busy", WAIT_TIMEOUT);
                Sleep(50);
            }
        }

        // Starts the service again after control 128, waiting out STOP_PENDING first. Never throws.
        bool StartAgain(SC_HANDLE Service)
        {
            try {
                const auto Deadline = GetTickCount64() + 30000;
                while (State(Service) == SERVICE_STOP_PENDING) {
                    if (GetTickCount64() >= Deadline) return false;
                    Sleep(100);
                }
                if (State(Service) != SERVICE_RUNNING && !StartServiceW(Service, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
                    return false;
                Wait(Service, SERVICE_RUNNING);
                return true;
            } catch (const std::exception&) {
                return false;
            }
        }

        std::wstring RestartMarker()
        {
            wchar_t Text[32768]{};
            DWORD Size = sizeof(Text) - sizeof(wchar_t), Type = 0;
            if (RegGetValueW(HKEY_CURRENT_USER, RestartKey, RestartValue, RRF_RT_REG_SZ, &Type, Text, &Size) != ERROR_SUCCESS) return {};
            return Text;
        }
        void RecordRestart(const Path& Root, bool Protected)
        {
            auto Text = InstallRootText(Root);
            if (Protected) Text.insert(0, L"protected|");
            if (const auto Error = RegSetKeyValueW(HKEY_CURRENT_USER, RestartKey, RestartValue, REG_SZ, Text.c_str(),
                DWORD((Text.size() + 1) * sizeof(wchar_t)))) WinFailure("update-index-service-marker", Error);
        }
        void ClearRestart()
        {
            RegDeleteKeyValueW(HKEY_CURRENT_USER, RestartKey, RestartValue);
        }
    }

    bool MatchesServiceCommand(const Path& Root, std::wstring_view Registered)
    {
        // lexically_normal turns every '/' into '\\'; a drive root keeps its separator ("C:\\hc-indexd.exe").
        const auto Command = L"\"" + (ServiceRoot(Root) / L"hc-indexd.exe").wstring() + L"\" service";
        return CompareStringOrdinal(Command.c_str(), int(Command.size()), Registered.data(), int(Registered.size()), TRUE) == CSTR_EQUAL;
    }

    IndexServiceKind InstalledIndexService(const Path& InputRoot)
    {
        ServiceHandle Service;
        return MatchingService(ServiceRoot(InputRoot), Service, 0);
    }
    bool IndexServiceStopped(const Path& InputRoot)
    {
        ServiceHandle Service;
        return OpenMatching(ServiceRoot(InputRoot), Service, SERVICE_QUERY_STATUS) && State(Service.value_) == SERVICE_STOPPED;
    }

    PromotionResult UpdateStoppedIndexService(const Path& InputRoot, const std::function<PromotionResult()>& Promote)
    {
        const auto Root = ServiceRoot(InputRoot);
        bool ControlSent = false, Protected = false;
        try {
            ServiceHandle Service;
            const auto Kind = MatchingService(Root, Service, SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_USER_DEFINED_CONTROL);
            if (Kind == IndexServiceKind::None)
                throw std::runtime_error("update-index-service-changed");
            const auto Current = State(Service.value_);
            if (Current == SERVICE_STOPPED) return Promote();
            if (Current != SERVICE_RUNNING) return {PromotionStatus::Busy, {}, "update-index-service-transition"};
            Protected = Kind == IndexServiceKind::Protected;
            PromotionResult Result;
            try {
                PrepareStopped(Service.value_, Protected, &ControlSent);
                Result = Promote();
            }
            catch (const std::exception& Error) {
                // Once control 128 went out, every failure ends in the restart below.
                if (!ControlSent) throw;
                Result = {PromotionStatus::Failed, {}, Error.what()};
            }
            // A declined UAC prompt or failed verification leaves the previous file in place. The restarted
            // service must still be a protected installation or an accepted writable one.
            if (RequireServiceInstall(Root) != Kind) throw std::runtime_error("update-index-service-changed");
            if (!StartAgain(Service.value_)) throw std::runtime_error("update-index-service-start");
            return Result;
        } catch (const std::exception& Error) {
            // A service stopped by this update and not running again leaves the HKCU marker; the next HC start retries.
            if (ControlSent) {
                try { RecordRestart(Root, Protected); }
                catch (const std::exception& Marker) { return {PromotionStatus::Failed, {}, std::string(Error.what()) + ", " + Marker.what()}; }
            }
            return {PromotionStatus::Failed, {}, Error.what()};
        }
    }


    bool StopWritableIndexServiceForUpdate(const Path& InputRoot)
    {
        const auto Root = ServiceRoot(InputRoot);
        // A full update reaches this point only when this token can write the installation folder, so a
        // running service of this installation is a writable one. Its protection is not checked here:
        // an installation that lost it must not block the product update, and is refused at the next start.
        ServiceHandle Service;
        if (!OpenMatching(Root, Service, SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_USER_DEFINED_CONTROL)) return false;
        const auto Current = State(Service.value_);
        if (Current == SERVICE_STOPPED) return false;
        if (Current != SERVICE_RUNNING) throw std::runtime_error("update-index-service-transition");
        // The marker is written first: a failure after the stop still lets the next HC start restart it.
        RecordRestart(Root, false);
        bool ControlSent = false;
        try {
            PrepareStopped(Service.value_, false, &ControlSent);
        } catch (const std::exception&) {
            // The update does not go ahead. Nothing stopped: drop the marker. Stopped: start it again now and
            // keep the marker only when that fails.
            if (!ControlSent || StartAgain(Service.value_)) ClearRestart();
            throw;
        }
        return true;
    }

    bool IndexRestartMarked()
    {
        return !RestartMarker().empty();
    }

    bool RestartIndexServiceAfterUpdate(const Path& InputRoot)
    {
        try {
            const auto Root = ServiceRoot(InputRoot);
            auto Marker = RestartMarker();
            const bool Protected = Marker.starts_with(L"protected|");
            if (Protected) Marker.erase(0, 10);
            if (Marker.empty() || !SameInstallRoot(Marker, InstallRootText(Root))) return false;
            ServiceHandle Service;
            switch (OpenRegistration(Root, Service, SERVICE_QUERY_STATUS | SERVICE_START)) {
            // Nothing left to restart: the service was removed.
            case Registration::Missing: ClearRestart(); return false;
            // Registered with another command (re-registered elsewhere, or a spelling this build does not match):
            // the service this update stopped may still be this installation's, so a later start retries.
            case Registration::Other: return false;
            case Registration::Matching: break;
            }
            const auto Kind = RequireServiceInstall(Root);
            if (Protected && Kind != IndexServiceKind::Protected) return false;
            // The marker goes only once the service is confirmed RUNNING; otherwise the next HC start retries.
            if (!StartAgain(Service.value_)) return false;
            ClearRestart();
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }
}
