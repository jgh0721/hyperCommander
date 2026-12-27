#include "stdafx.h"
#include "HyperCommander.hpp"
#ifdef HC_INSPECTOR_ENABLED
#include "HyperInspector/probe.hpp"
#endif
#include "UniqueLibs/fonts/startupFontWarmup.hpp"
#include "UniqueLibs/startupTrace.hpp"
#include "UniqueLibs/indexStartup.hpp"
#include "commonLibs/win/restrictedEnvironment.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include <QTimer>
#include "HyperCommanderUpdater/updateTransaction.hpp"
#include <QtWidgets/QApplication>

#include <combaseapi.h>

#include "ipc/ipc.hpp"
#include "win32api/W32API_NtDll.hpp"

#include "UniqueLibs/builtInVolumeModel.hpp"

int main( int argc, char* argv[] )
{
    hc::win::DropViewerEnvironment();
    hc::fonts::StartupFontWarmup FontWarmup(argc, argv);
    hc::startup::Record("main.enter");
    if (!hc::update::StartupAllowed(hc::update::ExecutableRoot())) {
        MessageBoxW(nullptr, QObject::tr("업데이트가 진행 중이거나 복구가 필요합니다. 모든 제품 창을 닫고 HyperCommanderUpdater.exe --recover <설치 폴더>를 실행하십시오.").toStdWString().c_str(), QObject::tr("HyperCommander 업데이트").toStdWString().c_str(), MB_OK | MB_ICONWARNING);
        return ERROR_BUSY;
    }
    int Ret = 0;
    CoInitializeEx( 0, COINIT_APARTMENTTHREADED );

    SetEnvironmentVariableW( L"QT_ENABLE_HIGHDPI_SCALING", L"1" );
    QCoreApplication::setAttribute( Qt::AA_EnableHighDpiScaling, true );
    QCoreApplication::setAttribute( Qt::AA_UseHighDpiPixmaps, true );

    HyperCommanderApp app( argc, argv );
    FontWarmup.WatchFirstWindow();

    do
    {
        if (app.ShouldRun()) {
            hc::index::ClientLifetime IndexLifetime;
            HANDLE Active = nullptr;
            const auto Mark = [&](Qt::ApplicationState State) {
                if (State == Qt::ApplicationActive) {
                    if (!Active) Active = CreateMutexExW(nullptr, hc::index::ActiveWindowMarker().c_str(), 0, SYNCHRONIZE);
                } else if (Active) CloseHandle(std::exchange(Active, nullptr));
            };
            const auto Focus = QObject::connect(&app, &QGuiApplication::applicationStateChanged, &app, Mark);
            const auto Release = qScopeGuard([&] { QObject::disconnect(Focus); if (Active) CloseHandle(Active); });
            Mark(app.applicationState());
            QTimer::singleShot(0, &app, [] {
                if (!hc::index::UserCanLaunch() || !QFileInfo(hc::index::IndexExecutable()).isFile()) return;
                const auto Mode = hc::index::UserStartupMode();
                const auto Launch = hc::index::SyncStartupOnLaunch(Mode, QCoreApplication::arguments(),
                    hc::defaults::ConfigDirectory(QCoreApplication::applicationDirPath()));
                if (Launch == hc::index::LaunchIndexer::Resident) hc::index::StartUserIndexer(Mode);
                else if (Launch == hc::index::LaunchIndexer::OnDemand) hc::index::StartUserIndexer(hc::index::StartupMode::OnDemand);
            });
#ifdef HC_INSPECTOR_ENABLED
            hc::inspector::Install(&app);
#endif
            Ret = app.exec();
        } else {
            Ret = app.StartupExitCode();
        }

    } while( false );

    hc::startup::Flush();
    CoUninitialize();
    return Ret;
}

/*!

    추상화 계층
        FileSource
            모든 항목의 기초 클래스

        FileSystem
            모든 파일시스템의 기초 클래스

        CFSNTFS : public FileSystem



 */

