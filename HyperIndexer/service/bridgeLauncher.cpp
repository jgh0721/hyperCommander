#include "stdafx.h"
#include "bridgeLauncher.hpp"

/// 기타 헤더파일
#include "compat/sdk2.hpp"
#include "indexLog.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QScopeGuard>
#include <QTimer>
#include <userenv.h>
#include <wtsapi32.h>

#ifndef WTS_SESSION_TERMINATE
#define WTS_SESSION_TERMINATE 0xB
#endif

namespace hc::index::service
{
    BridgeLauncher::BridgeLauncher(const QString& Root, QString Data, QObject* Parent)
        : QObject(Parent), root_(Root), data_(std::move(Data)), registry_(QDir(Root).filePath("hc-indexd.exe"))
    {
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
        Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (job_ && !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits))) {
            CloseHandle(job_);
            job_ = nullptr;
        }
    }

    BridgeLauncher::~BridgeLauncher()
    {
        stopAll();
        if (job_) CloseHandle(job_);
    }

    void BridgeLauncher::Configure(bool Enabled, const QString& Instance, const QString& LogLevel)
    {
        level_ = LogLevel;
        const bool Renamed = Instance != instance_;
        enabled_ = Enabled;
        instance_ = Instance;
        if (!Enabled || Renamed) stopAll();
        if (!Enabled) return;
        WTS_SESSION_INFOW* Sessions = nullptr;
        DWORD Count = 0;
        if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &Sessions, &Count)) {
            log({{"event", "evbridge"}, {"state", "enumerate-failed"}, {"win32", qint64(GetLastError())}}, true);
            return;
        }
        const auto Free = qScopeGuard([&] { WTSFreeMemory(Sessions); });
        // Sessions without a logged-on user have no token and are skipped by ensure().
        for (DWORD I = 0; I < Count; ++I) if (Sessions[I].SessionId) ensure(Sessions[I].SessionId, true);
    }

    void BridgeLauncher::SessionChanged(DWORD Event, DWORD Session)
    {
        switch (Event) {
        case WTS_CONSOLE_CONNECT:
        case WTS_REMOTE_CONNECT:
        case WTS_SESSION_LOGON:
        case WTS_SESSION_UNLOCK:
            ensure(Session, true);
            // The user token can be unavailable right at the logon notification.
            if (enabled_ && !running(Session)) QTimer::singleShot(3000, this, [this, Session] { ensure(Session, false); });
            break;
        case WTS_SESSION_LOGOFF:
        case WTS_SESSION_TERMINATE:
            stop(Session);
            retries_.erase(Session);
            break;
        default:
            break;
        }
    }

    int BridgeLauncher::Count() const
    {
        int Alive = 0;
        for (const auto& [Session, Process] : registry_.Processes()) Alive += WaitForSingleObject(Process, 0) == WAIT_TIMEOUT;
        return Alive;
    }

    bool BridgeLauncher::running(DWORD Session) const
    {
        const auto Process = registry_.Process(Session);
        return Process && WaitForSingleObject(Process, 0) == WAIT_TIMEOUT;
    }

    void BridgeLauncher::ensure(DWORD Session, bool Reset)
    {
        if (!enabled_ || !Session || !job_) return;
        if (Reset) retries_.erase(Session);
        if (running(Session)) return;
        unwatch(Session);
        registry_.Forget(Session);
        HANDLE Token = nullptr;
        if (!WTSQueryUserToken(Session, &Token)) return;
        const auto CloseToken = qScopeGuard([&] { CloseHandle(Token); });
        void* Environment = nullptr;
        if (!CreateEnvironmentBlock(&Environment, Token, FALSE)) Environment = nullptr;
        const auto FreeEnvironment = qScopeGuard([&] { if (Environment) DestroyEnvironmentBlock(Environment); });
        const auto Image = QDir::toNativeSeparators(QDir(root_).filePath("hc-indexd.exe")).toStdWString();
        const auto Directory = QDir::toNativeSeparators(root_).toStdWString();
        // The instance name passed the configuration pattern [A-Za-z0-9_.-]{0,64}.
        auto Command = L"\"" + Image + L"\" evbridge";
        if (!instance_.isEmpty()) Command += L" --instance " + instance_.toStdWString();
        wchar_t Desktop[] = L"winsta0\\default";
        STARTUPINFOW Startup{};
        Startup.cb = sizeof(Startup);
        Startup.lpDesktop = Desktop;
        PROCESS_INFORMATION Child{};
        if (!CreateProcessAsUserW(Token, Image.c_str(), Command.data(), nullptr, nullptr, FALSE,
            CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, Environment, Directory.c_str(), &Startup, &Child)) {
            log({{"event", "evbridge"}, {"session", qint64(Session)}, {"state", "start-failed"}, {"win32", qint64(GetLastError())}}, true);
            return;
        }
        if (!AssignProcessToJobObject(job_, Child.hProcess) || ResumeThread(Child.hThread) == DWORD(-1)) {
            log({{"event", "evbridge"}, {"session", qint64(Session)}, {"state", "job-failed"}, {"win32", qint64(GetLastError())}}, true);
            TerminateProcess(Child.hProcess, 1);
            WaitForSingleObject(Child.hProcess, 5000);
            CloseHandle(Child.hThread);
            CloseHandle(Child.hProcess);
            return;
        }
        CloseHandle(Child.hThread);
        registry_.Track(Session, Child.hProcess);
        auto Entry = std::make_unique<Watch>(Watch{this, Session, Child.hProcess});
        if (!RegisterWaitForSingleObject(&Entry->wait_, Child.hProcess, exitedCallback, Entry.get(), INFINITE, WT_EXECUTEONLYONCE))
            Entry->wait_ = nullptr;
        watches_[Session] = std::move(Entry);
        log({{"event", "evbridge"}, {"session", qint64(Session)}, {"state", "started"}, {"pid", qint64(Child.dwProcessId)}}, false);
    }

    void CALLBACK BridgeLauncher::exitedCallback(void* Context, BOOLEAN)
    {
        const auto* Entry = static_cast<const Watch*>(Context);
        QMetaObject::invokeMethod(Entry->self_, [Self = Entry->self_, Session = Entry->session_, Process = Entry->process_] {
            Self->exited(Session, Process);
        }, Qt::QueuedConnection);
    }

    void BridgeLauncher::unwatch(DWORD Session)
    {
        const auto It = watches_.find(Session);
        if (It == watches_.end()) return;
        // Waits for a running callback, so the entry and the handle outlive it.
        if (It->second->wait_) UnregisterWaitEx(It->second->wait_, INVALID_HANDLE_VALUE);
        watches_.erase(It);
    }

    void BridgeLauncher::exited(DWORD Session, HANDLE Expected)
    {
        const auto Process = registry_.Process(Session);
        if (!Process || Process != Expected || WaitForSingleObject(Process, 0) != WAIT_OBJECT_0) return;
        DWORD Code = 0;
        GetExitCodeProcess(Process, &Code);
        unwatch(Session);
        registry_.Forget(Session);
        log({{"event", "evbridge"}, {"session", qint64(Session)}, {"state", "exited"}, {"code", qint64(Code)}}, Code != 0);
        // A name held by another program (for example Everything itself) does not change by retrying.
        if (!enabled_ || Code == DWORD(compat::BridgeNameInUse) || ++retries_[Session] > 3) return;
        QTimer::singleShot(5000, this, [this, Session] { ensure(Session, false); });
    }

    void BridgeLauncher::stop(DWORD Session)
    {
        const auto Process = registry_.Process(Session);
        if (!Process) return;
        unwatch(Session);
        if (WaitForSingleObject(Process, 0) == WAIT_TIMEOUT) {
            TerminateProcess(Process, 0);
            WaitForSingleObject(Process, 3000);
            log({{"event", "evbridge"}, {"session", qint64(Session)}, {"state", "stopped"}}, false);
        }
        registry_.Forget(Session);
    }

    void BridgeLauncher::stopAll()
    {
        std::vector<DWORD> Sessions;
        for (const auto& [Session, Process] : registry_.Processes()) Sessions.push_back(Session);
        for (const auto Session : Sessions) stop(Session);
    }

    void BridgeLauncher::log(QJsonObject Entry, bool Failure) const
    {
        if (level_ == "off" || (level_ == "error" && !Failure)) return;
        AppendIndexLog(data_, std::move(Entry));
    }
}
