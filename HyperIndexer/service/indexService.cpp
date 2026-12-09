#include "stdafx.h"
#include "indexService.hpp"
#include "serviceAccess.hpp"
#include "servicePipe.hpp"
#include "bridgeLauncher.hpp"
#include "indexServer.hpp"
#include "indexLog.hpp"
#include "commonLibs/index/serviceProtection.hpp"
#include "commonLibs/system/serviceControl.hpp"
#include "UniqueLibs/document/sqlite/sqliteRuntime.hpp"
#include <QScopeGuard>
#include <QLockFile>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace hc::index::service
{
    namespace
    {
        struct ServiceContext {
            std::mutex mutex_;
            std::condition_variable wake_;
            SERVICE_STATUS_HANDLE handle_ = nullptr;
            DWORD state_ = SERVICE_START_PENDING;
            DWORD checkpoint_ = 0;
            DWORD result_ = ERROR_SUCCESS;
            bool ready_ = false;
            bool finished_ = false;
            // Set while the bridge launcher lives; called on the dispatcher thread.
            std::function<void(DWORD, DWORD)> session_;

            void report(DWORD State)
            {
                state_ = State;
                SERVICE_STATUS Status{};
                Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
                Status.dwCurrentState = State;
                Status.dwControlsAccepted = State == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PRESHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE : 0;
                if (State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING) {
                    Status.dwCheckPoint = ++checkpoint_;
                    Status.dwWaitHint = 10000;
                } else checkpoint_ = 0;
                if (State == SERVICE_STOPPED) Status.dwWin32ExitCode = result_;
                SetServiceStatus(handle_, &Status);
            }
        };

        ServiceContext Context;

        DWORD WINAPI OnControl(DWORD Code, DWORD Event, void* Data, void*)
        {
            std::lock_guard Lock(Context.mutex_);
            if (Code == SERVICE_CONTROL_INTERROGATE) return NO_ERROR;
            if (Code == SERVICE_CONTROL_SESSIONCHANGE) {
                const auto* Change = static_cast<const WTSSESSION_NOTIFICATION*>(Data);
                if (Change && Context.session_) Context.session_(Event, Change->dwSessionId);
                return NO_ERROR;
            }
            // 알려진 한계: 사용자 정의 제어 권한이 있는 모든 대화형 사용자가 128로 서비스를 중지할 수 있다.
            if (Code != SERVICE_CONTROL_STOP && Code != SERVICE_CONTROL_PRESHUTDOWN && Code != PrepareUpdate)
                return ERROR_CALL_NOT_IMPLEMENTED;
            if (Context.state_ == SERVICE_STOP_PENDING) return NO_ERROR;
            if (Context.state_ != SERVICE_RUNNING) return ERROR_SERVICE_CANNOT_ACCEPT_CTRL;
            Context.report(SERVICE_STOP_PENDING);
            Context.wake_.notify_all();
            QMetaObject::invokeMethod(qApp, &QCoreApplication::quit, Qt::QueuedConnection);
            return NO_ERROR;
        }

        // 위험 동의로 등록한 쓰기 가능 설치는 시작할 때마다 경고를 남긴다(색인 로그와 응용 프로그램 이벤트 로그).
        void WarnWritableInstall(const QString& Data, const QString& Root, const std::filesystem::path& Writable)
        {
            const auto Message = QStringLiteral("일반 사용자가 바꿀 수 있는 설치 폴더(관리자가 아닌 사용자의 쓰기 권한 또는 소유자)에서 색인 서비스를 SYSTEM 권한으로 시작했습니다. "
                "이 폴더에 쓸 수 있는 프로그램은 hc-indexd.exe나 DLL을 바꿔 SYSTEM 권한을 얻을 수 있습니다. "
                "관리자만 쓸 수 있는 폴더로 옮기거나 사용자 모드를 사용하십시오. 설치: %1, 처음 발견한 경로: %2")
                .arg(QDir::toNativeSeparators(Root), QString::fromStdWString(Writable.wstring()));
            AppendIndexLog(Data, QJsonObject{{"level", "warning"}, {"event", "writable-install"},
                {"root", QDir::toNativeSeparators(Root)}, {"path", QString::fromStdWString(Writable.wstring())}, {"message", Message}});
            if (const auto Source = RegisterEventSourceW(nullptr, ServiceName)) {
                const auto Text = Message.toStdWString();
                const wchar_t* Strings[]{Text.c_str()};
                ReportEventW(Source, EVENTLOG_WARNING_TYPE, 0, 1, nullptr, 1, 0, Strings, nullptr);
                DeregisterEventSource(Source);
            }
        }

        DWORD Serve()
        {
            const auto Root = QCoreApplication::applicationDirPath();
            std::filesystem::path Writable;
            bool Accepted = false;
            if (ServiceInstallationFailure(NativeInstallRoot(Root), Writable, &Accepted)) return ERROR_ACCESS_DENIED;
            if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) return GetLastError();
            QCoreApplication::setLibraryPaths({QDir(Root).filePath("Libs")});
            if (!hc::sqlite::Runtime::LoadInstalled()) return ERROR_MOD_NOT_FOUND;
            const auto Data = PrivateDataDirectory();
            if (Data.isEmpty()) return ERROR_ACCESS_DENIED;
            QLockFile Writer(QDir(Data).filePath("writer.lock"));
            Writer.setStaleLockTime(0);
            if (!Writer.tryLock() || ConfiguredDataDirectory().compare(Data, Qt::CaseInsensitive)) return ERROR_LOCK_VIOLATION;
            if (Accepted) WarnWritableInstall(Data, Root, Writable);
            IndexConfig Config(QDir(Root).filePath("HyperIndexer.json"));
            if (!Config.Load()) return ERROR_INVALID_DATA;
            IndexCatalog Catalog(true);
            // Declared before the server: the server keeps a pointer for the relay gate.
            BridgeLauncher Bridges(Root, Data);
            IndexServer Server(Catalog, Config, true);
            {
                std::lock_guard Lock(Context.mutex_);
                Context.session_ = [&Bridges](DWORD Event, DWORD Session) {
                    QMetaObject::invokeMethod(&Bridges, [&Bridges, Event, Session] { Bridges.SessionChanged(Event, Session); }, Qt::QueuedConnection);
                };
            }
            const auto Detach = qScopeGuard([] {
                std::lock_guard Lock(Context.mutex_);
                Context.session_ = nullptr;
            });
            ServicePipe Pipe;
            if (!Pipe.Listen([&Server](HANDLE Handle) { Server.AcceptServicePeer(Handle); })) return ERROR_PIPE_BUSY;
            Server.AttachBridges(&Bridges);
            Catalog.Start({}, Data, Config.Value());
            {
                std::lock_guard Lock(Context.mutex_);
                Context.report(SERVICE_RUNNING);
                Context.wake_.notify_all();
            }
            // The event loop lives on the Qt application thread. Its return destroys the
            // pipe and joins all catalog writers before ServiceMain reports STOPPED.
            return QCoreApplication::exec() == 0 ? ERROR_SUCCESS : ERROR_PROCESS_ABORTED;
        }

        void WINAPI ServiceMain(DWORD, wchar_t**)
        {
            std::unique_lock Lock(Context.mutex_);
            Context.handle_ = RegisterServiceCtrlHandlerExW(ServiceName, OnControl, nullptr);
            if (!Context.handle_) Context.result_ = GetLastError();
            Context.ready_ = true;
            Context.wake_.notify_all();
            if (!Context.handle_) return;
            Context.report(SERVICE_START_PENDING);
            while (!Context.finished_) {
                if (Context.state_ == SERVICE_RUNNING)
                    Context.wake_.wait(Lock, [] { return Context.state_ != SERVICE_RUNNING || Context.finished_; });
                else if (Context.wake_.wait_for(Lock, std::chrono::seconds(2)) == std::cv_status::timeout && !Context.finished_ &&
                    Context.state_ != SERVICE_RUNNING)
                    Context.report(Context.state_);
            }
            Context.report(SERVICE_STOPPED);
        }
    }

    int RunService()
    {
        wchar_t Name[] = L"HyperCommanderIndex";
        SERVICE_TABLE_ENTRYW Table[]{{Name, ServiceMain}, {nullptr, nullptr}};
        std::thread Dispatcher([&] {
            if (!StartServiceCtrlDispatcherW(Table)) {
                const auto Error = GetLastError();
                std::lock_guard Lock(Context.mutex_);
                Context.result_ = Error;
                Context.ready_ = true;
                Context.wake_.notify_all();
            }
        });
        {
            std::unique_lock Lock(Context.mutex_);
            Context.wake_.wait(Lock, [] { return Context.ready_; });
            if (Context.handle_) {
                Lock.unlock();
                const DWORD Result = Serve();
                Lock.lock();
                Context.result_ = Result;
                Context.finished_ = true;
                Context.wake_.notify_all();
            }
        }
        Dispatcher.join();
        return int(Context.result_);
    }

    int ChangeRegistration(bool Install, bool AcceptWritableRisk)
    {
        const auto Root = QCoreApplication::applicationDirPath();
        const auto Native = NativeInstallRoot(Root);
        const auto Image = QDir::toNativeSeparators(QDir(Root).filePath("hc-indexd.exe"));
        const auto Command = L"\"" + Image.toStdWString() + L"\" service";
        if (!Install) {
            const auto Removed = system::RemoveMatchingService(ServiceName, Command);
            // SCM deletes the service key with its Parameters; clearing is for a key that outlives it.
            if (Removed == ERROR_SUCCESS) ClearWritableInstall();
            return int(Removed);
        }
        const auto Report = ReportInstallation(Native);
        const bool Writable = Report.reason_ && Report.overridable_;
        const auto Path = QDir::fromNativeSeparators(QString::fromStdWString(Report.failed_.wstring()));
        if (Report.reason_ && !(Writable && AcceptWritableRisk)) {
            const QJsonObject Error{{"reason", QString::fromLatin1(Report.reason_)}, {"path", Path}, {"overridable", Writable},
                {"message", Writable ? QStringLiteral("일반 사용자가 설치 폴더나 그 안의 파일을 바꿀 수 있습니다(관리자가 아닌 사용자의 쓰기 권한 또는 관리자가 아닌 소유자). 이 폴더에 쓸 수 있는 프로그램은 "
                    "hc-indexd.exe나 DLL을 바꿔 SYSTEM 권한을 얻을 수 있습니다. 관리자만 쓸 수 있는 폴더로 옮기거나 사용자 모드를 쓰십시오. "
                    "위험을 이해하고 그래도 등록하려면 --accept-writable-install-risk를 붙이십시오.")
                    : QStringLiteral("이 사유는 위험 동의로 넘길 수 없습니다. 정션·심볼릭 링크, 해석할 수 없는 권한, 고정 볼륨이 아닌 경로 등을 바로잡은 뒤 다시 등록하십시오.")}};
            fprintf(stderr, "%s\n", QJsonDocument(Error).toJson(QJsonDocument::Compact).constData());
            return ERROR_ACCESS_DENIED;
        }
        if (PrivateDataDirectory().isEmpty()) return ERROR_ACCESS_DENIED;
        const auto Created = system::RegisterDelayedService(ServiceName, L"HyperCommander File Index", Command);
        if (Created) return int(Created);
        // The service start check and the updater honour the acceptance only when it names this root.
        if (const auto Recorded = Writable ? RecordWritableInstall(Native) : ClearWritableInstall()) {
            system::RemoveMatchingService(ServiceName, Command);
            fprintf(stderr, "%s\n", QJsonDocument(QJsonObject{{"reason", "index-service-acceptance"}, {"win32", qint64(Recorded)}})
                .toJson(QJsonDocument::Compact).constData());
            return int(Recorded);
        }
        if (Writable) {
            const QJsonObject Warning{{"warning", "index-service-writable-install"}, {"path", Path},
                {"message", QStringLiteral("쓰기 가능한 설치 폴더에서 서비스를 등록했습니다. 서비스는 시작할 때마다 경고를 기록합니다.")}};
            fprintf(stderr, "%s\n", QJsonDocument(Warning).toJson(QJsonDocument::Compact).constData());
        }
        return 0;
    }
}
