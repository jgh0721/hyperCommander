#pragma once

#include "UniqueLibs/workspace/workspaceState.hpp"

// 실제 갱신 파일 없이도 업데이트 인계 직전까지 창 닫기와 디스크 저장을 거친다.
// 인계 실패 뒤 창을 되살려야 하며, 다음 실제 앱 프로세스에서 같은 이름을 다시 확인한다.
inline void WorkspaceRestartSmoke(QMainUI* Main)
{
    const auto Config = qEnvironmentVariable("HC_TEST_CONFIG_DIR");
    if (qEnvironmentVariable("HC_RESTART_PHASE") != "update" || Config.isEmpty())
        QSKIP("restart-run.ps1 -Tests life");
    const auto Path = hc::settings::WorkspaceSettings().FileName();
    QCOMPARE(QFileInfo(Path).absoluteDir(), QDir(Config));
    auto* Update = dynamic_cast<hc::update::UpdateController*>(Main->findChild<QObject*>("hc.update.controller"));
    auto* Left = Main->findChild<CmpPanel*>("cmpLeftPanel");
    QVERIFY(Update && Left);
    const auto Index = Left->CurrentTabIndex();
    QVERIFY(Index >= 0);
    const auto Before = Left->CaptureWorkspace(Index);
    QCOMPARE(Before.tabs_.size(), 1);
    const auto Id = Before.tabs_.first().id_;
    const QString Name = "update-restart-check";
    QVERIFY(Before.tabs_.first().name_ != Name);
    Left->RenameTab(Index, Name, 3);
    const auto Quit = qApp->quitOnLastWindowClosed();
    qApp->setQuitOnLastWindowClosed(false);
    const auto Restore = qScopeGuard([&] {
        hc::update::UpdateControllerTest::Request(Update, false);
        qApp->setQuitOnLastWindowClosed(Quit);
    });
    hc::update::UpdateControllerTest::Request(Update, true);
    QVERIFY(!Main->close());
    QTRY_VERIFY_WITH_TIMEOUT(!Update->RestartRequested() && Main->isVisible(), 5000);
    hc::settings::JsonStore Store(Path);
    const auto State = hc::workspace::LoadSession(Store);
    QVERIFY2(State.writable_ && !State.damaged_, qPrintable(State.error_));
    bool Found = false;
    for (const auto& Page : State.state_.workspaces_)
        for (const auto& Panel : Page.panels_)
            for (const auto& Tab : Panel.tabs_)
                if (Tab.id_ == Id) {
                    QCOMPARE(Tab.name_, Name);
                    QCOMPARE(Tab.color_, 3);
                    Found = true;
                }
    QVERIFY(Found);
}
