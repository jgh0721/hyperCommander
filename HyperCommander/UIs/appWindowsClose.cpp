#include "stdafx.h"
#include "appWindows.hpp"

/// 모듈

/// UIs
#include "Components/documentPage.hpp"
#include "cmpPanel.hpp"
#include "dlgMain.hpp"
#include "panelSet.hpp"
#include "workspaceList.hpp"
#include "workspaceUi.hpp"
#include "workspaceManager.hpp"
#include "workspacePage.hpp"
#include "workspaceDrafts.hpp"
#include "soloMode.hpp"
#include "previewFullscreen.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/qtViewerSurface.hpp"
#include "UniqueLibs/document/documentOpenController.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/comic/comicUi.hpp"
#include "HyperCommanderUpdater/updateController.hpp"
#include "UniqueLibs/automation/backgroundController.hpp"
#include "UniqueLibs/documentTabs.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"
#include "UniqueLibs/workspace/sessionWriter.hpp"
#include "UniqueLibs/workspace/ui/windowClose.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/windowGeometry.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QStatusBar>
#include <QScopedValueRollback>
#include <QTimer>
#include <QScreen>

namespace
{
using hc::ui::workspace::RunningItem;
using hc::ui::workspace::CWindowCloseDialog;
using hc::document::DocumentTab;

struct Interrupted
{
    hc::ui::UnsavedItems contents_;
    QStringList shells_;
    QList<QPointer<DocumentTab>> documents_;
};

Interrupted Inspect( const CWorkspacePage* Page, CWorkspaceDrafts* Drafts )
{
    Interrupted Result;
    const auto Add = [&]( const hc::ui::UnsavedItems& Items, DocumentTab* Tab ) {
        for( const auto& Item : Items )
        {
            if( Result.contents_.contains( Item ) ) continue;
            Result.contents_.append( Item );
            Result.documents_.append( Tab );
        }
    };
    if( Page->IsOpened() )
        for( auto* Panel : Page->Panels()->Shown() )
            for( int Index = 0; Index < Panel->TabCount(); ++Index )
            {
                if( Panel->DescribeWork( Index ).shell_ )
                    Result.shells_.append( Panel->TabIds().value( Index ) );
                auto* View = Panel->Document( Index );
                Add( Panel->UnsavedOf( Index ), View ? View->Document() : nullptr );
            }
    if( Drafts ) Add( Drafts->Held( Page, {} ), nullptr );
    return Result;
}

QString ClosedToken( const hc::workspace::ClosedWorkspace& Item )
{
    return Item.workspace_.id_ + '/' + QString::number( Item.closedAt_.toMSecsSinceEpoch() );
}

int ClosedLimit()
{
    return hc::workspace::ReadSettings( hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject() ).closedLimit_;
}

// 닫기만으로 최소화를 풀지 않는다. 모두 최소화된 경우에는 최근 창이 알림만 맡는다.
QMainUI* NoticeWindow( const CAppWindows& App, const QMainUI* Except = nullptr )
{
    for( auto* Window : App.All() )
        if( Window != Except && !Window->isMinimized() ) return Window;
    return App.Recent( Except );
}
}

struct CAppWindows::PendingClose : QObject
{
    QString token_;
    hc::workspace::ClosedWorkspace item_;
    hc::ui::UnsavedItems approved_;
    QPointer<CWorkspacePage> page_;
    QPointer<QMainUI> notice_;
    QRect client_;
    QPointer<QtViewerSurface> parking_;
    std::function<void()> kept_;
    QDeadlineTimer parkUntil_;

    // 빠른 보기의 세션도 문서 탭처럼 보관한다. 답을 기다리는 동안 GUI 이벤트 루프를 중첩하지 않는다.
    QtViewerSurface::Exit ParkQuick( CWorkspaceDrafts* Drafts )
    {
        using Exit = QtViewerSurface::Exit;
        if( kept_ )
        {
            if( !parking_ ) return Exit::Refused;
            const auto Reply = parking_->ExitState();
            if( Reply == Exit::Kept ) kept_();
            if( Reply == Exit::Waiting && parkUntil_.hasExpired() ) return Exit::Refused;
            return Reply;
        }
        if( !Drafts || !page_->IsOpened() || !ClosedLimit() ) return Exit::Clean;
        auto* View = page_->Panels()->Quick().view_.data();
        if( !View || !View->Unsaved() ) return Exit::Clean;
        parking_ = View->findChild<QtViewerSurface*>();
        if( !parking_ || !View->Shows( parking_ ) ) return Exit::Refused;
        kept_ = Drafts->Place( parking_ );
        if( !kept_ || !parking_->PrepareExit() ) return Exit::Refused;
        parkUntil_ = QDeadlineTimer( 5000 );
        return Exit::Waiting;
    }

    QTimer timer_;
    bool expired_ = false;
    QString deleted_;
    QPointer<CWorkspaceUi> ui_;
    QPointer<hc::ui::workspace::CUndoLine> line_;

    void Withdraw()
    {
        auto* Ui = ui_.data();
        ui_.clear();
        auto* Line = line_.data();
        line_.clear();
        if( Line && Line->Shows( token_ ) )
        {
            Line->Withdraw();
            if( Ui ) Ui->updateUndoHeight();
        }
    }
};

bool CAppWindows::answeredClose( const hc::ui::UnsavedItem& Item ) const
{
    for( const auto& Pending : undoClose_ )
        if( Pending->page_ && Pending->approved_.contains( Item ) ) return true;
    return false;
}

bool CAppWindows::Closing() const { return localClosing_ || step_ != Step::Idle; }

void CAppWindows::UndoDelete( const QString& Id, QMainUI* From, const QString& Name )
{
    if( !list_ || list_->Find( Id ) ) return;
    for( auto* Page : list_->LivePages() )
        if( Page->Id() == Id )
        {
            auto Pending = std::make_shared<PendingClose>();
            Pending->page_ = Page;
            Pending->token_ = CWorkspaceManager::NewId();
            Pending->deleted_ = CWorkspaceUi::tr( "‘%1’ 워크스페이스를 삭제했습니다" ).arg( Name );
            beginUndo( Pending, From );
            return;
        }
}

void CAppWindows::beginUndo( const std::shared_ptr<PendingClose>& Pending, QMainUI* Target )
{
    Pending->notice_ = Target;
    undoClose_.append( Pending );
    // 이 타이머만 시한을 가진다. 상태 줄은 빌려서 남은 시간을 표시하거나 잠시 멈춘다.
    auto& Timer = Pending->timer_;
    Timer.setTimerType( Qt::PreciseTimer );
    Timer.setSingleShot( true );
    connect( &Timer, &QTimer::timeout, this, [this, Token = Pending->token_] { expireClose( Token ); }, Qt::QueuedConnection );
    Timer.start( hc::ui::workspace::CUndoLine::Keep );
    updateUndo();
    if( writer_ ) writer_->Changed();
}

void CAppWindows::updateUndo()
{
    // 창을 합치면 그 창의 알림도 옮긴다. 같은 창에 여러 개가 겹치면 가장 최근 것만 표시한다.
    if( !list_ ) { undoClose_.clear(); return; }
    QSet<QMainUI*> Shown;
    for( auto I = undoClose_.crbegin(); I != undoClose_.crend(); ++I )
    {
        auto& Pending = **I;
        if( !Pending.notice_ || !recent_.contains( Pending.notice_ ) ) Pending.notice_ = NoticeWindow( *this );
        auto* Main = Pending.notice_.data();
        if( Pending.expired_ || !Pending.page_ || Shown.contains( Main ) ) Main = nullptr;
        if( Pending.line_ && ( !Pending.ui_ || Pending.ui_->main_ != Main ) ) Pending.Withdraw();
        if( !Main ) continue;
        Shown.insert( Main );
        if( Pending.line_ && Pending.line_->Shows( Pending.token_ ) ) continue;
        CommandScope Scope( Commands(), { Commands().For( Main ) } );
        auto* Ui = Commands().Workspaces();
        if( !Ui || !Ui->undo_ ) continue;
        Pending.ui_ = Ui;
        Pending.line_ = Ui->undo_;
        Main->statusBar()->clearMessage();
        const bool Closed = Pending.deleted_.isEmpty();
        Ui->undo_->Present( Pending.token_, Closed ? Pending.page_->Name() : Pending.deleted_, Closed, &Pending.timer_ );
        Ui->updateUndoHeight();
    }
}

bool CAppWindows::DeleteShowing( const QString& Id, QMainUI* From, const hc::ui::UnsavedItems& Approved )
{
    auto* Main = Showing( Id );
    if( !Main || !From || Closing() || moving_ || CmpPanel::Settling() || !Recent( Main ) ) return false;
    if( From == Main && replacement( Main ) ) return false;
    if( !hc::ui::AllAnswered( Approved, Inspect( Main->Workspaces()->Current(), drafts_ ).contents_ ) ) return false;
    return closeWindow( Main, true );
}

bool CAppWindows::closeWindow( QMainUI* Main, bool Delete )
{
    QScopedValueRollback<bool> Guard( localClosing_, true );
    QPointer<QMainUI> Target = NoticeWindow( *this, Main );
    if( !Target ) return false;
    const auto Retire = [&] {
        RetireWindow( Main );
        if( recent_.contains( Main ) ) return false;
        if( !Target || !recent_.contains( Target ) || Target->isMinimized() ) Target = NoticeWindow( *this );
        return Target != nullptr;
    };
    const auto BringForward = [&] {
        if( QApplication::activeModalWidget() || !Target || Target->isMinimized() ) return;
        QScopedValueRollback<bool> Allow( localClosing_, false );
        ShowMain( {}, Target );
    };
    if( IsFirst( Main ) && !Delete )
    {
        if( !Retire() ) return false;
        BringForward();
        return true;
    }
    auto& Bridge = Commands();
    CommandScope Scope( Bridge, { Bridge.For( Main ) } );
    QPointer<CWorkspacePage> Page = Main->Workspaces()->Current();
    const auto Id = Page->Id();
    const auto Before = Inspect( Page, drafts_ );
    QList<RunningItem> Work;
    for( int I = 0; I < Before.contents_.size(); ++I )
    {
        const auto& Item = Before.contents_[I];
        Work.append( { RunningItem::Kind::Document, Id, "document", Item.name_.isEmpty() ? Page->Name() : Item.name_,
            tr( "저장하지 않은 변경이 있습니다" ), false, Before.documents_[I] && Before.documents_[I]->Running() } );
    }
    if( !Before.shells_.isEmpty() )
    {
        QStringList Names;
        for( auto* Panel : Page->Panels()->Shown() )
            for( int I = 0; I < Panel->TabCount(); ++I )
                if( Panel->DescribeWork( I ).shell_ ) Names.append( Panel->DescribeTab( I ).title_ );
        Work.append( { RunningItem::Kind::Shell, Id, "terminal", Names.join( ", " ),
            tr( "셸 %1개가 실행 중이며 닫으면 끝납니다" ).arg( Names.size() ) } );
    }
    if( !Delete && !Work.isEmpty() )
    {
        hc::ui::workspace::Entry Value;
        for( const auto& Entry : Bridge.Workspaces()->Entries() ) if( Entry.id_ == Id ) { Value = Entry; break; }
        CWindowCloseDialog Dialog( Value, Work, Main );
        QSet<int> Saving;
        connect( &Dialog, &CWindowCloseDialog::saveRequested, &Dialog, [&]( int I ) {
            auto Tab = Before.documents_.value( I );
            if( !Tab || !Tab->Save() ) Dialog.SaveFinished( I, false );
            else Saving.insert( I );
        } );
        // 저장 명령을 보낸 것과 실제 쓰기가 끝난 것은 다르다. 셸도 묻는 동안 끝날 수 있다.
        QTimer Watch;
        connect( &Watch, &QTimer::timeout, &Dialog, [&] {
            if( !Page || Showing( Id ) != Main ) { Dialog.reject(); return; }
            const auto Pending = Saving;
            for( int I : Pending )
            {
                auto Tab = Before.documents_[I];
                if( Tab && Tab->Busy() ) continue;
                Saving.remove( I );
                Dialog.SaveFinished( I, Tab && Tab->Known() && !Tab->HasChanges() );
            }
            if( !Before.shells_.isEmpty() )
            {
                for( const auto* Panel : Page->Panels()->Shown() )
                    for( int I = 0; I < Panel->TabCount(); ++I )
                        if( Panel->DescribeWork( I ).shell_ ) return;
                Dialog.SaveFinished( int( Work.size() ) - 1, true );
            }
        } );
        Watch.start( 100 );
        const int Reply = Dialog.exec();
        if( !Page || Showing( Id ) != Main || !recent_.contains( Target ) ) return false;
        if( Reply == CWindowCloseDialog::Merge )
        {
            // 합치기는 분리한 원래 창을 우선한다. 알림 창은 마지막에 쓴 창이다.
            QScopedValueRollback<bool> Allow( localClosing_, false );
            return Merge( Id ) != nullptr;
        }
        if( Reply != QDialog::Accepted || !Saving.isEmpty() ) return false;
    }
    const auto Now = Inspect( Page, drafts_ );
    if( !hc::ui::AllAnswered( Before.contents_, Now.contents_ ) ) return false;
    for( const auto& Tab : Now.shells_ ) if( !Before.shells_.contains( Tab ) ) return false;

    if( auto* Tabs = DocumentsIfCreated() ) Tabs->CheckpointNow();
    auto Pending = std::make_shared<PendingClose>();
    Pending->page_ = Page;
    Pending->approved_ = Now.contents_;
    Pending->token_ = CWorkspaceManager::NewId();
    Pending->item_ = { QDateTime::currentDateTimeUtc(), Page->Capture(), Main->solo_->Fullscreen().WindowGeometry(), Main->windowState_.position_ };
    if( auto* Screen = Main->screen() )
        Pending->item_.position_ = { Main->frameGeometry(),
            { Screen->serialNumber().isEmpty() ? Screen->name() : Screen->serialNumber(), Screen->availableGeometry() } };
    if( !Main->isMaximized() && !Main->isFullScreen() && !Main->isMinimized() ) Pending->client_ = Main->geometry();
    if( !Retire() || !list_->Remove( Id ) ) return false;
    beginUndo( Pending, Target );
    BringForward();
    return true;
}

void CAppWindows::captureCloses( hc::workspace::Session& State ) const
{
    // 자동 저장과 Windows 종료 중에도 되돌리기 대기 중인 창이 사라지지 않게 한다.
    if( undoClose_.isEmpty() ) return;
    const auto Limit = ClosedLimit();
    for( const auto& Pending : undoClose_ )
        if( Pending->page_ && Pending->deleted_.isEmpty() ) hc::workspace::RememberClosed( State, Pending->item_, Limit );
}

void CAppWindows::expireClose( const QString& Token )
{
    if( !list_ ) return;
    if( localClosing_ || CmpPanel::Settling() || step_ == Step::Asking || step_ == Step::Approved || step_ == Step::Draining )
    {
        QTimer::singleShot( 200, this, [this, Token] { expireClose( Token ); } );
        return;
    }
    QScopedValueRollback<bool> Guard( localClosing_, true );
    for( int I = 0; I < undoClose_.size(); ++I )
    {
        if( undoClose_[I]->token_ != Token ) continue;
        const auto Pending = undoClose_[I];
        if( !Pending->expired_ )
        {
            Pending->expired_ = true;
            Pending->Withdraw();
            Pending->timer_.stop();
            updateUndo();
        }
        if( !Pending->page_ ) { undoClose_.removeAt( I ); return; }
        const auto Id = Pending->page_->Id();
        if( !Pending->deleted_.isEmpty() )
        {
            undoClose_.removeAt( I );
            auto* Main = Pending->notice_ && recent_.contains( Pending->notice_ ) ? Pending->notice_.data() : Recent();
            CommandScope Scope( Commands(), { Commands().For( Main ) } );
            if( auto* Ui = Commands().Workspaces() ) Ui->discard( Id );
            else list_->Discard( Id, {}, QDeadlineTimer( 5000 ) );
            return;
        }
        if( step_ != Step::Committing )
        {
            const auto Reply = Pending->ParkQuick( drafts_ );
            if( Reply == QtViewerSurface::Exit::Waiting )
            {
                QTimer::singleShot( 50, this, [this, Token] { expireClose( Token ); } );
                return;
            }
            if( Reply != QtViewerSurface::Exit::Clean && Reply != QtViewerSurface::Exit::Kept )
            {
                undoClose_.removeAt( I );
                list_->Restore( Id );
                if( auto* Main = Recent() ) Main->statusBar()->showMessage( tr( "빠른 보기 문서를 보관하지 못해 ‘%1’을 다시 표시했습니다." ).arg( Pending->page_->Name() ), 10000 );
                return;
            }
        }
        undoClose_.removeAt( I );
        auto& State = session_.state_;
        // Discard가 편집 화면을 없애기 전에 복구 사본을 보호한다. 거절하면 기존 목록도 그대로 둔다.
        State.closed_.prepend( Pending->item_ );
        list_->Protect( hc::workspace::ClosedIds( State ).tabs_ + retiring_.tabs_, int( session_.skipped_.size() ) );
        const auto Why = list_->Discard( Id, Pending->approved_, QDeadlineTimer( 5000 ) );
        if( list_->Find( Id ) )
        {
            State.closed_.removeFirst();
            if( auto* Main = Recent() ) Main->statusBar()->showMessage( tr( "‘%1’ 워크스페이스를 다시 표시했습니다. %2" ).arg( Pending->page_->Name(), Why ), 10000 );
        }
        TrimClosed();
        if( writer_ ) writer_->Changed();
        emit windowsChanged();
        return;
    }
}

bool CAppWindows::finishCloses()
{
    while( !undoClose_.isEmpty() )
    {
        const auto Next = undoClose_.first();
        expireClose( Next->token_ );
        if( Next->page_ ) return false;
    }
    return true;
}

QList<CAppWindows::ClosedEntry> CAppWindows::ClosedEntries() const
{
    QList<ClosedEntry> Result;
    for( const auto& Item : session_.state_.closed_ )
    {
        const auto& W = Item.workspace_;
        int Tabs = 0;
        for( const auto& Panel : W.panels_ ) Tabs += int( Panel.tabs_.size() );
        Result.append( { ClosedToken( Item ), W.name_, W.icon_, Item.closedAt_, int( W.panels_.size() ), Tabs } );
    }
    return Result;
}

void CAppWindows::ClearClosed()
{
    if( !list_ || localClosing_ || step_ != Step::Idle || !session_.writable_ ) return;
    auto& State = session_.state_;
    list_->Capture( State );
    discarded_ += State.closed_;
    const auto Removed = hc::workspace::ClearClosed( State );
    retiring_.tabs_.unite( Removed.tabs_ );
    retiring_.viewers_.unite( Removed.viewers_ );
    TrimClosed();
    emit windowsChanged();
}

QMainUI* CAppWindows::Reopen( const QString& Token, QMainUI* From )
{
    if( !From || !list_ || moving_ || localClosing_ || step_ != Step::Idle || CmpPanel::Settling() ) return nullptr;
    QScopedValueRollback<bool> Guard( localClosing_, true );
    for( int I = 0; I < undoClose_.size(); ++I )
    {
        const auto Pending = undoClose_[I];
        if( Pending->token_ != Token || !Pending->page_ || Pending->expired_ ) continue;
        const auto& Item = Pending->item_;
        const auto Id = Pending->page_->Id();
        if( !list_->Restore( Id ) ) return nullptr;
        undoClose_.removeAt( I );
        Pending->Withdraw();
        QScopedValueRollback<bool> Allow( localClosing_, false );
        auto* Window = Pending->deleted_.isEmpty() ? OpenWindow( Id, From, Item.position_, Item.geometry_ ) : Select( Id, From );
        // 실제 테두리 두께는 생성하기 전의 예상값과 다를 수 있다.
        if( Window && Pending->deleted_.isEmpty() && Window->screen() && Window->screen()->availableGeometry() == Item.position_.work_.area_ )
        {
            if( Pending->client_.isValid() ) hc::ui::SetWindowGeometryInWorkArea( *Window, Pending->client_ );
            else hc::ui::RestoreWindowGeometry( *Window, Item.geometry_ );
        }
        if( !Window && list_->Remove( Id ) ) undoClose_.insert( I, Pending );
        updateUndo();
        return Window;
    }

    auto& State = session_.state_;
    for( int I = 0; I < State.closed_.size(); ++I )
    {
        if( ClosedToken( State.closed_[I] ) != Token ) continue;
        auto Copy = State;
        list_->Capture( Copy );
        const auto Item = hc::workspace::ReopenClosed( Copy, I );
        if( !Item ) return nullptr;
        auto* Manager = From->Workspaces();
        auto* Page = Manager->Add( Item->workspace_ );
        if( !Page ) return nullptr;
        const auto Id = Page->Id();
        QScopedValueRollback<bool> Allow( localClosing_, false );
        auto* Window = OpenWindow( Id, From, Item->position_, Item->geometry_ );
        if( !Window )
        {
            if( Manager->Remove( Id ) ) Manager->Discard( Id );
            return nullptr;
        }
        if( Window->screen() && Window->screen()->availableGeometry() == Item->position_.work_.area_ )
            hc::ui::RestoreWindowGeometry( *Window, Item->geometry_ );
        State.closed_.removeAt( I );
        TrimClosed();
        if( writer_ ) writer_->Changed();
        emit windowsChanged();
        return Window;
    }
    return nullptr;
}

bool CAppWindows::RequestExit( QMainUI* From )
{
    auto* Main = From ? From : Recent();
    if( Main )
    {
        QScopedValueRollback<bool> Exit( Main->exiting_, true );
        return Main->close();
    }
    if( auto* Background = hc::rules::BackgroundController::Instance() )
    {
        if( !Background->ConfirmExit( nullptr ) ) return false;
        Background->Stop();
    }
    return true;
}

bool CAppWindows::allowClose( QMainUI* Main )
{
    if( localClosing_ || moving_ ) return false;
    // 앞선 Close가 창의 필터에서 거절됐다. 다음 이벤트가 같은 주소로 바로 올 수 있다.
    if( step_ == Step::Approved ) abandonClose();
    if( step_ == Step::Committing ) return closing_ != Main;
    if( step_ == Step::Asking || ( step_ == Step::Draining && ( !retrying_ || closing_ != Main ) ) ) return false;
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    if( !Bridge || !Bridge->For( Main ) ) return true;
    CommandScope Scope( *Bridge, { Bridge->For( Main ) } );
    auto* Opener = Bridge->DocumentOpener();
    const bool Again = step_ == Step::Draining;
    const bool Updating = Main->update_ && Main->update_->RestartRequested();
    if( !Again )
    {
        if( !Updating && !Main->exiting_ && Recent( Main ) && !Main->sessionEnding_ )
            return !QApplication::activeModalWidget() && !CmpPanel::Settling();
        reason_ = Updating ? Reason::Update : Main->exiting_ ? Reason::Exit : Main->goesToTray() ? Reason::Tray : Reason::Last;
        closing_ = Main;
        ++attempt_;
        if( drafts_ ) drafts_->Attach( Main );
    }
    step_ = Step::Asking;
    const bool Tray = reason_ == Reason::Tray;
    if( !Tray && !Opener->CanClose() )
    {
        Opener->Drain( Main ); // 임대 또는 준비 중인 문서의 거절 사유를 알린다.
        abandonClose();
        return false;
    }
    if( ( Updating && !Main->canRestartForUpdate() ) || !Main->allowClose() )
    {
        abandonClose();
        return false;
    }
    if( !Again && !Tray && !Main->sessionEnding_ )
        for( auto* Window : All() )
        {
            CommandScope Owner( *Bridge, { Bridge->For( Window ) } );
            if( auto* Comics = Bridge->Comics(); Comics && !Comics->RequestClose() )
            {
                abandonClose();
                return false;
            }
        }
    // 이 뒤에도 개별 창에 달린 필터가 Close를 취소할 수 있다.
    step_ = Step::Approved;
    return true;
}

bool CAppWindows::drainClose( QMainUI* Main )
{
    if( step_ != Step::Approved || Main != closing_ ) return false;
    const bool Tray = reason_ == Reason::Tray;
    auto* Opener = Commands().DocumentOpener();
    auto* Host = Commands().Viewers();
    auto* Jobs = Commands().FileJobs();
    // 창까지 이벤트가 도착한 뒤에만 문서를 보관하고 실행 중인 작업을 중단한다.
    step_ = Step::Draining;
    const auto Retry = [this, Attempt = attempt_] { return retryClose( Attempt ); };
    if( !Tray && !Opener->Drain( Main ) ) { abandonClose(); return false; }
    if( !Host->Drain( Main ) )
    {
        if( Main->property( "hc.viewer.closePending" ).toBool() ) Host->retryClose_ = Retry;
        else abandonClose();
        return false;
    }
    if( !Tray && !Jobs->Drain( Main ) )
    {
        Jobs->retryClose_ = Retry;
        return false;
    }
    step_ = Step::Committing;
    return true;
}

bool CAppWindows::retryClose( quint64 Attempt )
{
    if( step_ != Step::Draining || Attempt != attempt_ || !closing_ ) return false;
    const bool Exit = reason_ == Reason::Exit;
    QScopedValueRollback<bool> Retry( retrying_, true );
    const bool Closed = Exit ? RequestExit( closing_ ) : closing_->close();
    if( Closed && Exit ) qApp->quit();
    if( !Closed && ( step_ == Step::Approved || step_ == Step::Committing ) ) abandonClose();
    return Closed;
}

void CAppWindows::abandonClose()
{
    if( step_ == Step::Idle ) return;
    auto Window = closing_;
    closing_.clear();
    step_ = Step::Idle;
    if( Window )
    {
        Window->saveSkipped_ = Window->quitConfirmed_ = false;
        if( reason_ == Reason::Update && Window->update_ ) Window->update_->CancelRestart();
    }
    if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() )
    {
        auto* Jobs = Bridge->FileJobs();
        Jobs->retryClose_ = {};
        Jobs->Reopen();
        Bridge->Viewers()->retryClose_ = {};
        Bridge->Viewers()->Drop( {} );
    }
    if( drafts_ ) { drafts_->Drop( {} ); drafts_->Queue(); }
}

void CAppWindows::closeOthers( QMainUI* Main )
{
    const auto Windows = recent_;
    for( const auto& Window : Windows ) if( Window && Window != Main ) Window->close();
    closing_.clear();
    step_ = Step::Idle;
}
