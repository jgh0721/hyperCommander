#pragma once

#include "documentTabsUi.hpp"
#include "HyperCommander/UIs/Components/terminalPage.hpp"
#include "HyperCommander/UIs/workspaceList.hpp"
#include "UniqueLibs/workspace/ui/windowClose.hpp"

namespace hc::tests
{
struct MultiWindowClose
{
    using Dialog = ui::workspace::CWindowCloseDialog;

    static void Minimized( QMainUI* Main, int Count )
    {
        auto& App = Main->Windows();
        auto* Previous = Count == 1 ? Main : App.OpenWindow( Main );
        QVERIFY( Previous );
        auto* Closing = App.OpenWindow( Main );
        QVERIFY( Closing );
        const auto Id = Previous->Workspaces()->Current()->Id();
        if( Count != 2 ) Main->showMinimized();
        if( Previous != Main ) Previous->showMinimized();
        App.ShowMain( {}, Closing );
        QTRY_VERIFY( Previous->isMinimized() && ( Count == 2 || Main->isMinimized() ) );
        // 플랫폼이 비활성화 이벤트를 보내는 순서와 관계없이 직전 창은 최소화한 창이다.
        App.Activate( Previous );
        App.Activate( Closing );
        QCOMPARE( App.Recent( Closing ), Previous );
        QVERIFY( Closing->close() );
        QTest::qWait( 150 );
        QVERIFY( Previous->isMinimized() );
        if( Count == 2 )
        {
            QCOMPARE( App.Recent(), Main );
            QVERIFY( !Main->isMinimized() && UndoButton( Main )->isVisible() );
            QVERIFY( !UndoButton( Previous )->isVisible() );
        }
        else
        {
            QVERIFY( Main->isMinimized() );
            QCOMPARE( App.Recent(), Previous );
        }
        // 사용자가 직접 고르면 최소화가 풀리고, 모두 숨겨졌을 때 맡은 알림도 남아 있다.
        QCOMPARE( App.Select( Id, Previous ), Previous );
        QTRY_VERIFY( !Previous->isMinimized() );
        if( Count != 2 ) QTRY_VERIFY( UndoButton( Previous )->isVisible() );
    }

    static QAbstractButton* UndoButton( QMainUI* Window )
    {
        return Window->findChild<QAbstractButton*>( "hc.workspace.undo.button" );
    }

    static void DeleteNotice( QMainUI* Main )
    {
        auto& App = Main->Windows();
        auto* B = App.OpenWindow( Main );
        auto* C = App.OpenWindow( Main );
        QVERIFY( B && C );
        QPointer<CWorkspacePage> Hidden = Main->Workspaces()->Current();
        QVERIFY( Main->close() );
        const auto Room = App.List()->Room();
        {
            CommandScope Scope( App.Commands(), { App.Commands().For( B ) } );
            App.Commands().Workspaces()->Delete( Hidden->Id() );
        }
        QVERIFY( UndoButton( B )->isVisible() );
        QTest::qWait( 2500 );
        QFocusEvent Focus( QEvent::FocusIn );
        QApplication::sendEvent( UndoButton( B ), &Focus );
        QVERIFY( App.Merge( B->Workspaces()->Current()->Id(), C ) );
        QTRY_VERIFY( UndoButton( C )->isVisible() );
        QTest::qWait( 8200 );
        QVERIFY( !Hidden );
        QCOMPARE( App.List()->Room(), Room + 1 );
        QVERIFY( !UndoButton( C )->isVisible() );
        QVERIFY( App.ClosedEntries().isEmpty() );
    }

    static void Hold( QMainUI* Main )
    {
        auto& App = Main->Windows();
        auto* B = App.OpenWindow( Main );
        QVERIFY( B );
        QPointer<CWorkspacePage> Page = B->Workspaces()->Current();
        const auto Id = Page->Id();
        QPointer<CTerminalPage> Terminal = new CTerminalPage( {}, {}, {} );
        QVERIFY( B->Panels()->Active()->OpenToolTab( Terminal, "terminal" ) >= 0 );
        QTimer Answer;
        QObject::connect( &Answer, &QTimer::timeout, Main, [] {
            if( auto* Box = qobject_cast<Dialog*>( QApplication::activeModalWidget() ) ) Box->accept();
        } );
        Answer.start( 30 );
        QVERIFY( B->close() );
        Answer.stop();
        auto* Button = UndoButton( Main );
        QVERIFY( Button && Button->isVisible() );
        QFocusEvent Focus( QEvent::FocusIn );
        QApplication::sendEvent( Button, &Focus );
        QTest::qWait( 10500 );
        QVERIFY( Button->isVisible() && Page && Terminal && Terminal->Running() );
        QVERIFY( App.ClosedEntries().isEmpty() );
        Button->click();
        QTRY_VERIFY( App.Showing( Id ) );
        QCOMPARE( App.Showing( Id )->Workspaces()->Current(), Page.data() );
        QVERIFY( Terminal && Terminal->Running() );
        QVERIFY( Page->Panels()->Active()->CloseToolTab( Terminal ) );
    }

    static void DeleteCurrent( QMainUI* Main )
    {
        auto& App = Main->Windows();
        auto* B = App.OpenWindow( Main );
        QVERIFY( B );
        const auto Id = B->Workspaces()->Current()->Id();
        QVERIFY( App.DeleteShowing( Id, B ) );
        QCOMPARE( App.All().size(), 1 );
        QVERIFY( !App.List()->Find( Id ) && UndoButton( Main )->isVisible() );
        UndoButton( Main )->click();
        QTRY_VERIFY( App.Showing( Id ) );
    }

    static void Notices( QMainUI* Main, bool Stack )
    {
        auto& App = Main->Windows();
        auto* B = App.OpenWindow( Main );
        auto* C = App.OpenWindow( Main );
        QVERIFY( B && C );
        const auto First = B->Workspaces()->Current()->Id(), Second = C->Workspaces()->Current()->Id();
        App.ShowMain( {}, Stack ? Main : C );
        App.ShowMain( {}, B );
        QVERIFY( B->close() );
        if( !Stack )
        {
            QCOMPARE( App.Recent(), C );
            QVERIFY( UndoButton( C )->isVisible() && !UndoButton( Main )->isVisible() );
            return;
        }
        QVERIFY( C->close() );
        auto* Button = UndoButton( Main );
        QVERIFY( Button->isVisible() );
        Button->click();
        QTRY_VERIFY( App.Showing( Second ) );
        QTRY_VERIFY( Button->isVisible() );
        Button->click();
        QTRY_VERIFY( App.Showing( First ) );
        QCOMPARE( App.All().size(), 3 );
    }

    static void ClosingGuard( QMainUI* Main )
    {
        auto& App = Main->Windows();
        auto* B = App.OpenWindow( Main );
        QVERIFY( B );
        const auto Id = B->Workspaces()->Current()->Id();
        bool Called = false, Rejected = false;
        QObject Once;
        QObject::connect( App.List(), &CWorkspaceList::changed, &Once, [&] {
            if( Called || App.List()->Find( Id ) ) return;
            Called = true;
            Rejected = !App.OpenWindow( Main ) && !App.GatherAll( Main ) && !App.ShowMain();
        } );
        QVERIFY( B->close() );
        QVERIFY( Called && Rejected );
        QCOMPARE( App.All().size(), 1 );
        QVERIFY( App.OpenWindow( Main ) );
    }

    static void Undo( QMainUI* Main )
    {
        auto& App = Main->Windows();
        App.ClearClosed();
        auto* Other = App.OpenWindow( Main );
        QVERIFY( Other && Other != Main );
        auto* Page = Other->Workspaces()->Current();
        auto* Panels = Page->Panels();
        const auto Id = Page->Id();
        const auto Room = Other->screen()->availableGeometry().size() - QSize( 80, 100 );
        Other->resize( QSize( 1100, 730 ).boundedTo( Room ) );
        const auto Size = Other->size();
        QVERIFY( Other->close() );
        QVERIFY( !App.List()->Find( Id ) );
        QVERIFY( App.ClosedEntries().isEmpty() );
        auto* Button = Main->findChild<QAbstractButton*>( "hc.workspace.undo.button" );
        QVERIFY( Button && Button->isVisible() );
        Button->click();
        QTRY_VERIFY( App.Showing( Id ) );
        QCOMPARE( App.List()->Find( Id ), Page );
        QCOMPARE( App.Showing( Id )->Panels(), Panels );
        QCOMPARE( App.Showing( Id )->size(), Size );
        QPointer<CWorkspacePage> Previous = Page;
        QVERIFY( App.DeleteShowing( Id, Main ) );
        QVERIFY( !App.List()->Find( Id ) );
        QVERIFY( App.ClosedEntries().isEmpty() );
        QTRY_VERIFY_WITH_TIMEOUT( !App.ClosedEntries().isEmpty(), 13000 );
        QVERIFY( !Previous );
        const auto Entry = App.ClosedEntries().first();
        QVERIFY( Entry.panels_ && Entry.tabs_ );
        auto* Again = App.Reopen( Entry.id_, Main );
        QVERIFY( Again && Again != Main );
        QCOMPARE( Again->Workspaces()->Current()->Id(), Id );
        QCOMPARE( App.List()->Pages().last()->Id(), Id );
        QVERIFY( App.ClosedEntries().isEmpty() );
        QVERIFY( !App.Reopen( Entry.id_, Main ) );
        QVERIFY( App.Merge( Id, Main ) );
    }

    static void Shell( QMainUI* Main )
    {
        auto& App = Main->Windows();
        auto* Other = App.OpenWindow( Main );
        QVERIFY( Other );
        auto* Panel = Other->Panels()->Active();
        const auto Id = Other->Workspaces()->Current()->Id();
        // 연결하지 않은 셸도 Opening 상태에서 실행 중인 것으로 취급한다.
        QPointer<CTerminalPage> Terminal = new CTerminalPage( {}, {}, {} );
        QVERIFY( Panel->OpenToolTab( Terminal, "terminal" ) >= 0 );
        QVERIFY( Terminal->Running() );
        int Asked = 0;
        bool Blocked = false;
        QTimer Answer;
        QObject::connect( &Answer, &QTimer::timeout, Main, [&] {
            auto* Box = qobject_cast<QDialog*>( QApplication::activeModalWidget() );
            if( !Box ) return;
            ++Asked;
            if( Asked == 1 && qobject_cast<Dialog*>( Box ) )
            {
                QCloseEvent Again;
                QApplication::sendEvent( Other, &Again );
                Blocked = !Again.isAccepted() && !Main->close();
            }
            if( Asked == 2 && Box->objectName() == "hc.quit" )
            {
                if( auto* Button = Box->findChild<QAbstractButton*>( "hc.quit.show.1" ) ) { Button->click(); return; }
            }
            if( Asked == 3 && qobject_cast<Dialog*>( Box ) ) { Box->accept(); return; }
            if( Asked == 4 && qobject_cast<Dialog*>( Box ) ) { Box->done( Dialog::Merge ); return; }
            Box->reject();
        } );
        Answer.start( 30 );
        QVERIFY( !Other->close() );
        QVERIFY( Blocked && Asked == 1 && App.Showing( Id ) == Other );
        App.ShowMain( {}, Main );
        QTRY_COMPARE( App.Recent(), Main );
        QVERIFY( !App.RequestExit( Main ) );
        QCOMPARE( Asked, 2 );
        QCOMPARE( App.All().size(), 2 );
        // 종료를 거절한 뒤에만 ‘보기’ 대상 창으로 갈 수 있다.
        QTRY_COMPARE( App.Recent(), Other );
        QVERIFY( Other->close() );
        QCOMPARE( Asked, 3 );
        QVERIFY( !App.List()->Find( Id ) && Terminal && Terminal->Running() );
        auto* Button = Main->findChild<QAbstractButton*>( "hc.workspace.undo.button" );
        QVERIFY( Button && Button->isVisible() );
        Button->click();
        Other = App.Showing( Id );
        QVERIFY( Other && Terminal && Terminal->Running() && Other->isAncestorOf( Terminal ) );
        QVERIFY( Other->close() );
        QCOMPARE( Asked, 4 );
        QCOMPARE( App.Showing( Id ), Main );
        QVERIFY( Terminal && Terminal->Running() );
        Answer.stop();
        QVERIFY( Panel->CloseToolTab( Terminal ) );
    }

    static void Ended( QMainUI* Main )
    {
        auto& App = Main->Windows();
        auto* Other = App.OpenWindow( Main );
        QVERIFY( Other );
        auto* Panel = Other->Panels()->Active();
        auto* Terminal = new CTerminalPage( {}, {}, {} );
        QVERIFY( Panel->OpenToolTab( Terminal, "terminal" ) >= 0 );
        bool Removed = false, Changed = false;
        QTimer Watch;
        QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
            auto* Box = qobject_cast<Dialog*>( QApplication::activeModalWidget() );
            if( !Box ) return;
            Watch.stop();
            auto* Close = Box->findChild<QPushButton*>( "hc.workspace.close.accept" );
            if( !Close ) { Box->reject(); return; }
            const auto Before = Close->text();
            Removed = Panel->CloseToolTab( Terminal );
            QTimer::singleShot( 300, Box, [&, Box, Close, Before] {
                Changed = Close->text() != Before;
                Box->accept();
            } );
        } );
        Watch.start( 30 );
        QVERIFY( Other->close() );
        QVERIFY( Removed && Changed );
    }

    static void Save( QMainUI* Main )
    {
        DocumentHarness H( Main );
        QVERIFY( H.Start() );
        auto& App = Main->Windows();
        const auto Id = H.Current();
        auto* First = H.OpenFile( "in-docs.txt" );
        QVERIFY( H.Edit( First, "first edit" ) );
        auto* Second = H.OpenFile( "b.txt" );
        QVERIFY( H.Edit( Second, "second edit" ) );
        auto* Other = App.Detach( Id, Main );
        QVERIFY( Other );
        // 편집 중 원본이 외부에서 바뀌었다. 저장에 실패한 줄과 다른 문서는 남아야 한다.
        QVERIFY( H.Put( H.Path( "docs/b.txt" ), "outside" ) );
        int Stage = 0;
        QTimer Save;
        QObject::connect( &Save, &QTimer::timeout, Main, [&] {
            auto* Box = qobject_cast<Dialog*>( QApplication::activeModalWidget() );
            if( !Box ) return;
            auto* A = Box->findChild<QPushButton*>( "hc.workspace.save.0" );
            auto* B = Box->findChild<QPushButton*>( "hc.workspace.save.1" );
            if( !A || !B ) { Box->reject(); return; }
            if( Stage == 0 ) { B->click(); ++Stage; return; }
            if( Stage == 1 && B->isEnabled() )
            {
                if( !B->isVisible() || !First->Dirty() || !Second->Dirty() ) { Box->reject(); return; }
                A->click();
                ++Stage;
                return;
            }
            if( Stage == 2 && !A->isVisible() && B->isVisible() ) { ++Stage; Box->reject(); }
        } );
        Save.start( 50 );
        QVERIFY( !Other->close() );
        Save.stop();
        QCOMPARE( Stage, 3 );
        QVERIFY( !First->Dirty() && Second->Dirty() );
        QCOMPARE( App.Showing( Id ), Other );
        QVERIFY( App.Merge( Id, Main ) );
    }

    static void Veto( QMainUI* Main )
    {
        using namespace hc::operations;
        auto& App = Main->Windows();
        // 종료 확인에서 같은 항목을 두 번 고른다. 먼저 다른 창, 이어 합쳐서 숨은 워크스페이스다.
        {
            const auto Initial = Main->Workspaces()->Current()->Id();
            auto* Shown = App.OpenWindow( Main );
            QVERIFY( Shown );
            auto* Panel = Shown->Panels()->Active();
            const auto Id = Shown->Workspaces()->Current()->Id();
            QPointer<CTerminalPage> Terminal = new CTerminalPage( {}, {}, {} );
            QVERIFY( Panel->OpenToolTab( Terminal, "terminal" ) >= 0 );
            int Selected = 0;
            QTimer View;
            QObject::connect( &View, &QTimer::timeout, Main, [&] {
                auto* Box = qobject_cast<QDialog*>( QApplication::activeModalWidget() );
                if( !Box ) return;
                if( Box->objectName() == "hc.quit" )
                    if( auto* Button = Box->findChild<QAbstractButton*>( "hc.quit.show.1" ) )
                    {
                        ++Selected;
                        Button->click();
                        return;
                    }
                Box->reject();
            } );
            View.start( 30 );
            App.ShowMain( {}, Main );
            QTRY_COMPARE( App.Recent(), Main );
            QVERIFY( !App.RequestExit( Main ) );
            QCOMPARE( Selected, 1 );
            QTRY_COMPARE( App.Recent(), Shown );
            QCOMPARE( App.Showing( Id ), Shown );
            QVERIFY( App.GatherAll( Main ) );
            QVERIFY( !App.Showing( Id ) );
            QVERIFY( !App.RequestExit( Main ) );
            QCOMPARE( Selected, 2 );
            QTRY_COMPARE( App.Showing( Id ), Main );
            QCOMPARE( App.Recent(), Main );
            QVERIFY( Terminal && Terminal->Running() && Panel->CloseToolTab( Terminal ) );
            QVERIFY( Main->Workspaces()->Switch( Initial ) );
        }
        auto* Other = App.OpenWindow( Main );
        QVERIFY( Other );
        auto* Jobs = App.Commands().FileJobs();
        struct Copy final : IJobTask
        {
            JobStep Advance( JobStepContext ) override { return JobStep{ JobState::Completed }; }
            std::vector<hc::storage::Error> Finalize( JobState ) override { return {}; }
        };
        PreparedJob Job;
        Job.request_.deferred_ = true;
        Job.request_.resourceLanes_ = { "close-veto" };
        Job.request_.metadata_.kind_ = JobKind::Copy;
        Job.task_ = std::make_unique<Copy>();
        auto Started = Jobs->Submit( std::move( Job ), "copy", {}, {}, true, false );
        QVERIFY( Started.HasValue() );
        const auto Id = Started.Value().id_;
        const auto Cancel = qScopeGuard( [&] { (void)Jobs->Scheduler().Cancel( Id ); } );
        int Prompts = 0;
        QTimer Answer;
        QObject::connect( &Answer, &QTimer::timeout, Main, [&] {
            if( auto* Box = qobject_cast<QDialog*>( QApplication::activeModalWidget() ) )
            {
                if( ++Prompts == 1 && Box->objectName() == "hc.quit" ) Box->accept();
                else Box->reject();
            }
        } );
        Answer.start( 30 );
        QVERIFY( Other->close() );
        QCOMPARE( Prompts, 0 );
        QVERIFY( Jobs->IsUiPending( Id ) );
        struct Filter : QObject
        {
            bool seen_ = false;
            bool eventFilter( QObject*, QEvent* Event ) override
            {
                if( Event->type() != QEvent::Close || std::exchange( seen_, true ) ) return false;
                Event->ignore();
                return true;
            }
        } Swallow;
        Main->installEventFilter( &Swallow );
        // 첫 이벤트는 창에 붙은 필터가 삼킨다. 같은 주소에 곧바로 다시 온 X는 새 질문이다.
        alignas( QCloseEvent ) std::byte Place[sizeof( QCloseEvent )];
        for( int I = 0; I < 2; ++I )
        {
            auto* Event = new( Place ) QCloseEvent;
            QCoreApplication::sendEvent( Main, Event );
            const bool Accepted = Event->isAccepted();
            std::destroy_at( Event );
            QVERIFY( !Accepted );
        }
        QVERIFY( Swallow.seen_ );
        QCOMPARE( Prompts, 2 );
        QVERIFY( Main->isVisible() && !Jobs->IsClosing() && Jobs->IsUiPending( Id ) );
        QVERIFY( !Jobs->Scheduler().Snapshot( Id ).Value().cancelRequested_ );
        (void)Jobs->Scheduler().Cancel( Id );
        QTRY_VERIFY( !Jobs->IsUiPending( Id ) );
    }

    static void Exit( QMainUI* Main )
    {
        auto& App = Main->Windows();
        const auto Original = Main->Workspaces()->Current()->Id();
        auto* Other = App.OpenWindow( Main );
        QVERIFY( Other );
        auto* Last = App.OpenWindow( Other );
        QVERIFY( Last );
        const auto Id = Last->Workspaces()->Current()->Id();
        QVERIFY( Main->close() );
        QVERIFY( App.List()->Find( Original ) && !App.Showing( Original ) );
        QVERIFY( Last->close() );
        QVERIFY( !App.List()->Find( Id ) && App.ClosedEntries().isEmpty() );
        QCOMPARE( App.All().size(), 1 );
        QString Refused;
        QTimer Dismiss;
        QObject::connect( &Dismiss, &QTimer::timeout, Other, [&] {
            if( auto* Box = qobject_cast<QDialog*>( QApplication::activeModalWidget() ) )
            {
                Refused = Box->objectName();
                if( auto* Message = qobject_cast<QMessageBox*>( Box ) ) Refused += Message->text();
                Box->reject();
            }
        } );
        Dismiss.start( 100 );
        QVERIFY2( App.RequestExit( Other ), qPrintable( Refused ) );
        QVERIFY( !App.ClosedEntries().isEmpty() );
        App.ClearClosed();
        QVERIFY( App.ClosedEntries().isEmpty() );
    }
};
}

#define HC_MULTI_WINDOW_CLOSE_SLOTS \
    void multiWindowCloseOnlyMinimizedUi() { hc::tests::MultiWindowClose::Minimized( main_, 1 ); } \
    void multiWindowCloseSkipMinimizedUi() { hc::tests::MultiWindowClose::Minimized( main_, 2 ); } \
    void multiWindowCloseAllMinimizedUi() { hc::tests::MultiWindowClose::Minimized( main_, 3 ); } \
    void multiWindowCloseDeleteNoticeUi() { hc::tests::MultiWindowClose::DeleteNotice( main_ ); } \
    void multiWindowCloseHoldUi() { hc::tests::MultiWindowClose::Hold( main_ ); } \
    void multiWindowCloseDeleteCurrentUi() { hc::tests::MultiWindowClose::DeleteCurrent( main_ ); } \
    void multiWindowCloseRecentUi() { hc::tests::MultiWindowClose::Notices( main_, false ); } \
    void multiWindowCloseStackUi() { hc::tests::MultiWindowClose::Notices( main_, true ); } \
    void multiWindowCloseGuardUi() { hc::tests::MultiWindowClose::ClosingGuard( main_ ); } \
    void multiWindowCloseUi() { hc::tests::MultiWindowClose::Undo( main_ ); } \
    void multiWindowCloseShellUi() { hc::tests::MultiWindowClose::Shell( main_ ); } \
    void multiWindowCloseEndedUi() { hc::tests::MultiWindowClose::Ended( main_ ); } \
    void multiWindowCloseSaveUi() { hc::tests::MultiWindowClose::Save( main_ ); } \
    void multiWindowCloseVetoUi() { hc::tests::MultiWindowClose::Veto( main_ ); } \
    void multiWindowCloseExitUi() { hc::tests::MultiWindowClose::Exit( main_ ); }
