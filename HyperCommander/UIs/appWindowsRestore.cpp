#include "stdafx.h"
#include "appWindows.hpp"

/// 모듈

/// UIs
#include "dlgMain.hpp"
#include "panelSet.hpp"
#include "previewFullscreen.hpp"
#include "soloMode.hpp"
#include "workspaceDrafts.hpp"
#include "workspaceList.hpp"
#include "workspaceManager.hpp"
#include "workspacePage.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/automation/backgroundController.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/startupTrace.hpp"
#include "UniqueLibs/workspace/sessionWriter.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/windowGeometry.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QScreen>
#include <QScopedValueRollback>
#include <QTimer>

namespace
{
hc::workspace::WorkArea Work( const QScreen* Screen )
{
    return { Screen->serialNumber().isEmpty() ? Screen->name() : Screen->serialNumber(), Screen->availableGeometry() };
}

QRect Normal( const QMainUI* Main )
{
    return ( Main->isMaximized() || Main->isMinimized() || Main->isFullScreen() ) && Main->normalGeometry().isValid()
        ? Main->normalGeometry() : Main->geometry();
}

QMargins Border( const QMainUI* Main )
{
    const auto Frame = Main->frameGeometry();
    const auto Body = Main->geometry();
    return { Body.left() - Frame.left(), Body.top() - Frame.top(), Frame.right() - Body.right(), Frame.bottom() - Body.bottom() };
}
}

// 저장 파일의 current는 이전 버전용 첫 창이다. 이번 실행에서 먼저 그릴 창은 최근 순서로 고른다.
void CAppWindows::prepareRestore( QMainUI* Main, hc::workspace::Session& Saved, QString& First, bool All, bool New )
{
    if( !Main->restoreWorkspaceOnStartup_ || Saved.windows_.isEmpty() )
    {
        Main->windowState_.geometry_ = Saved.geometry_;
        return;
    }
    auto Plan = Saved.windows_;
    if( !All )
    {
        for( const auto& Item : Saved.windows_ )
            if( Item.first_ ) { Plan = { Item }; break; }
        Plan.resize( 1 );
    }
    auto& Lead = Main->windowState_;
    if( New && All )
    {
        Lead.id_ = CWorkspaceManager::NewId();
        Lead.source_ = Plan.first().id_;
        Lead.current_ = First;
    }
    else
    {
        auto At = 0;
        for( int I = 0; I < Plan.size(); ++I )
            if( Plan[I].current_ == First ) { At = I; break; }
        Lead = Plan.takeAt( At );
        if( !First.isEmpty() && First != Lead.current_ )
            for( const auto& Page : Saved.workspaces_ )
                if( Page.id_ == First )
                {
                    Lead.previous_ = Lead.current_;
                    Lead.current_ = First;
                    break;
                }
    }
    First = Saved.current_ = Lead.current_;
    Saved.previous_ = Lead.previous_;
    Main->restoreOthers_ = std::move( Plan );
}

bool CAppWindows::restorePlace( QMainUI* Main )
{
    const auto& State = Main->windowState_;
    const bool Ok = State.geometry_.isEmpty() || hc::ui::RestoreWindowGeometry( *Main, State.geometry_ );
    if( !State.position_.frame_.isValid() ) return Ok;
    QVector<hc::workspace::WorkArea> Areas;
    for( auto* Screen : QGuiApplication::screens() ) Areas.append( Work( Screen ) );
    // Qt의 저장값은 최대화와 원래 크기를 갖는다. 화면이 그대로면 실제 테두리를 포함한 Qt 배치를 쓴다.
    if( Ok && !State.geometry_.isEmpty() && Areas.contains( State.position_.work_ )
        && State.position_.work_.area_.contains( State.position_.frame_ ) ) return true;
    const auto Place = hc::workspace::PlaceWindow( Main->frameGeometry(), Areas, State.position_ );
    const bool Maximized = Main->isMaximized();
    if( Maximized ) Main->setWindowState( Qt::WindowNoState );
    (void)Main->winId();
    hc::ui::SetWindowGeometryInWorkArea( *Main, Place.visible_.frame_.marginsRemoved( Border( Main ) ) );
    if( Place.missing_ ) Main->fallbackGeometry_ = Main->geometry();
    if( Maximized ) Main->setWindowState( Qt::WindowMaximized );
    return Ok;
}

void CAppWindows::restoreWindows()
{
    if( restore_.isEmpty() || !list_ || !Recent() ) return;
    if( !tray_.isEmpty() || !Recent()->isVisible() ) { restoreQueued_ = false; return; }
    if( step_ != Step::Idle || moving_ || localClosing_ )
    {
        QTimer::singleShot( 100, list_, [this] { restoreWindows(); } );
        return;
    }
    const QScopedValueRollback<bool> Moving( moving_, true );
    const QPointer<QMainUI> Front = Recent();
    QList<QPointer<QMainUI>> Frames;
    while( !restore_.isEmpty() )
    {
        const auto State = restore_.takeFirst();
        auto* Page = list_->Find( State.current_ );
        if( !Page || list_->Showing( Page ) ) continue;
        auto* Window = new QMainUI( nullptr, {}, {}, Page );
        owned_.append( Window );
        Window->windowState_ = State;
        Window->Workspaces()->previous_ = State.previous_;
        Window->deferOpen_ = true;
        Window->setAttribute( Qt::WA_DeleteOnClose );
        Window->setAttribute( Qt::WA_ShowWithoutActivating );
        restorePlace( Window );
        Window->initialize();
        Window->syncWindowTitle();
        if( State.minimized_ ) Window->setWindowState( Window->windowState() | Qt::WindowMinimized );
        Window->show();
        recent_.removeAll( Window );
        recent_.append( Window );
        Frames.append( Window );
    }
    if( Frames.isEmpty() ) return;
    if( drafts_ ) drafts_->Attach( Front );
    if( Front && !Front->isMinimized() && Front->isVisible() ) Front->raise();
    emit windowsChanged();
    hc::startup::Record( "windows.frames" );
    // 모든 틀을 띄운 뒤 탭을 연다. 하나를 읽는 동안 다른 창의 첫 그림이 기다리지 않게 한다.
    for( const auto& Window : Frames ) if( Window )
        QTimer::singleShot( 0, Window, [this, Window] {
            if( !Window || !recent_.contains( Window ) || !Window->deferOpen_ ) return;
            Window->setAttribute( Qt::WA_ShowWithoutActivating, false );
            Window->deferOpen_ = false;
            CommandScope Scope( Commands(), { Commands().For( Window ) } );
            Window->openInitialPage();
            if( drafts_ ) drafts_->Queue();
            hc::startup::Record( "windows.tabs" );
        } );
    // 플랫폼에 따라 show()에 따른 활성화가 뒤늦게 온다. 사용자가 다른 창을 골랐으면 건드리지 않는다.
    QTimer::singleShot( 0, list_, [this, Front, Frames] {
        if( !Front || Recent() != Front || Front->isMinimized() || !Front->isVisible() ) return;
        auto* Active = qobject_cast<QMainUI*>( QApplication::activeWindow() );
        if( Active && Frames.contains( Active ) ) Front->activateWindow();
    } );
}

bool CAppWindows::eventFilter( QObject* Object, QEvent* Event )
{
    auto* Main = qobject_cast<QMainUI*>( Object );
    if( !Main || !recent_.contains( Main ) ) return false;
    if( !restoreQueued_ && ( Event->type() == QEvent::Paint || ( Event->type() == QEvent::Show && Main->isMinimized() ) ) )
    {
        restoreQueued_ = true;
        if( Event->type() == QEvent::Paint ) hc::startup::Record( "windows.firstPaint" );
        // 첫 창의 비동기 폴더 목록과 색칠에 먼저 기회를 준다.
        if( !restore_.isEmpty() ) QTimer::singleShot( 250, list_, [this] { restoreWindows(); } );
    }
    if( Event->type() == QEvent::Show && !tray_.isEmpty() )
    {
        const auto Hidden = std::exchange( tray_, {} );
        for( const auto& Other : Hidden ) if( Other && Other != Main && recent_.contains( Other ) )
        {
            Other->setAttribute( Qt::WA_ShowWithoutActivating );
            Other->show();
            Other->setAttribute( Qt::WA_ShowWithoutActivating, false );
        }
    }
    if( writer_ && step_ == Step::Idle && ( Event->type() == QEvent::Move || Event->type() == QEvent::Resize
        || Event->type() == QEvent::WindowStateChange ) )
        writer_->Changed( hc::workspace::SessionWriter::Change::View );
    return false;
}

void CAppWindows::HideWindows()
{
    if( QApplication::activeModalWidget() || recent_.isEmpty() || step_ != Step::Idle ) return;
    auto* Background = hc::rules::BackgroundController::Instance();
    if( !Background || !Background->HideToTray() ) return;
    qApp->setQuitOnLastWindowClosed( false );
    Commands().HideVideoToTray();
    tray_ = recent_;
    for( const auto& Window : tray_ ) if( Window ) Window->hide();
}

hc::workspace::Session CAppWindows::captureSession() const
{
    auto Result = session_.state_;
    list_->Capture( Result );
    captureCloses( Result );
    Result.commandHistory_ = history_;
    Result.windows_.clear();
    Result.implicitWindow_.reset();
    const auto Settings = hc::workspace::ReadSettings( hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject() );
    for( const auto& Main : recent_ ) if( Main )
    {
        auto State = Main->windowState_;
        auto* View = Main->Workspaces();
        State.current_ = View->Current()->Id();
        State.previous_ = View->Previous() ? View->Previous()->Id() : QString{};
        // 사라진 모니터 대신 맞춘 창을 사용자가 옮기기 전까지는 원래 자리를 보관한다.
        if( !Main->fallbackGeometry_.isValid() || Main->fallbackGeometry_ != Normal( Main ) )
        {
            State.geometry_ = Main->solo_->Fullscreen().WindowGeometry();
            if( auto* Screen = Main->screen() )
                State.position_ = { Normal( Main ).marginsAdded( Border( Main ) ), Work( Screen ) };
        }
        State.minimized_ = Main->isMinimized();
        if( !State.first_ && Settings.rememberPosition_ )
            for( auto& Item : Result.workspaces_ ) if( Item.id_ == State.current_ )
            {
                Item.position_ = State.position_;
                Item.window_ = State.geometry_;
            }
        if( State.first_ || Result.windows_.isEmpty() )
        {
            Result.current_ = State.current_;
            Result.previous_ = State.previous_;
            Result.geometry_ = State.geometry_;
        }
        Result.windows_.append( State );
    }
    // 첫 화면이 그려지기 전에 강제 저장해도 아직 만들지 않은 창까지 포함한다.
    for( const auto& State : restore_ )
    {
        if( !list_->Find( State.current_ ) || Showing( State.current_ ) ) continue;
        Result.windows_.append( State );
        if( State.first_ )
        {
            Result.current_ = State.current_;
            Result.previous_ = State.previous_;
            Result.geometry_ = State.geometry_;
        }
    }
    // 단일 기본 창은 종전 형식 3의 최상위 geometry만 쓴다.
    if( Result.windows_.size() == 1 && Result.windows_.first().first_ && Result.closed_.isEmpty() )
        Result.windows_.first().position_ = {};
    return Result;
}

void CAppWindows::startSession( QMainUI* Main )
{
    Main->installEventFilter( this );
    if( drafts_ ) return;
    connect( this, &CAppWindows::windowsChanged, list_, [this] { updateUndo(); } );
    restore_ = std::move( Main->restoreOthers_ );
    restoreQueued_ = false;
    tray_.clear();
    if( Main->windowState_.minimized_ ) Main->setWindowState( Main->windowState() | Qt::WindowMinimized );
    // 최소화 등으로 그리기 이벤트가 오지 않아도 나머지 창은 나타나야 한다.
    if( !restore_.isEmpty() ) QTimer::singleShot( 600, list_, [this] { restoreWindows(); } );
    if( session_.writable_ )
    {
        writer_ = new hc::workspace::SessionWriter( hc::settings::WorkspaceSettings().FileName(), session_, [this] {
            writing_ = retiring_;
            writingCount_ = discarded_.size();
            return captureSession();
        }, this );
        writer_->setObjectName( "hc.sessionWriter" );
        connect( writer_, &hc::workspace::SessionWriter::saved, this, &CAppWindows::saved );
        if( session_.migrated_ || !discarded_.isEmpty() ) writer_->Changed();
    }
    drafts_ = new CWorkspaceDrafts( Main, Main->Workspaces() );
    drafts_->setParent( this );
    connect( drafts_, &CWorkspaceDrafts::changed, this, [this] {
        if( writer_ ) writer_->Changed( hc::workspace::SessionWriter::Change::View );
    } );
}
