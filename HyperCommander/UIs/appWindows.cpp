#include "stdafx.h"
#include "appWindows.hpp"

/// 모듈

/// UIs
#include "dlgMain.hpp"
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
#include "UniqueLibs/colorSchemeMgr.hpp"
#include "UniqueLibs/solFavoriteDirMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/SHChangeNotify.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/document/documentOpenController.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/comic/comicUi.hpp"
#include "HyperCommanderUpdater/updateController.hpp"
#include "UniqueLibs/automation/backgroundController.hpp"
#include "UniqueLibs/documentTabs.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/workspace/taskbarMenu.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmwidgets/CommandLine.h>
#include <fmstyle/ThemeManager.h>
#include <QApplication>
#include <QShortcut>
#include <QStatusBar>
#include <QScreen>
#include <QWindow>
#include "commonLibs/Qt/windowGeometry.hpp"
#include <QScopedValueRollback>
#include <QStackedWidget>
#include <qt_windows.h>

namespace
{
QPointer<CAppWindows> instance;

// 삭제 예약이 실행되기 전에 테마가 바뀔 수 있다. 직접 소유한 창은 닫힌 뒤에도 살아 있다.
void DisconnectWindow( QMainUI* Main )
{
    auto* Keys = TyStCommandMgr::GetInstance();
    Keys->disconnect( Main );
    for( auto* Key : Main->findChildren<QShortcut*>() ) Keys->disconnect( Key );
    fm::style::ThemeManager::instance().disconnect( Main );
    TyStColorSchemeMgr::GetInstance()->disconnect( Main );
    TyStFavoriteDirMgr::GetInstance()->disconnect( Main );
    QObject::disconnect( qApp, &QGuiApplication::applicationStateChanged, Main, nullptr );
    Main->Windows().disconnect( Main );
    Main->Workspaces()->disconnect( Main );
}

auto MoveSettings()
{
    return hc::workspace::ReadSettings( hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject() );
}

hc::workspace::WorkArea Area( QScreen* Screen )
{
    return { Screen->serialNumber().isEmpty() ? Screen->name() : Screen->serialNumber(), Screen->availableGeometry() };
}

hc::workspace::WindowPosition Position( QMainUI* Main )
{
    return { Main->frameGeometry(), Area( Main->screen() ) };
}
}

hc::workspace::Workspace CAppWindows::blank( const QString& Name )
{
    auto Value = CWorkspaceManager::Blank( Name, "folder", hc::workspace::PanelLayout::Preset::SideBySide );
    for( auto& Panel : Value.panels_ )
    {
        hc::workspace::TabState Home;
        Home.id_ = CWorkspaceManager::NewId();
        Home.location_ = { hc::storage::LocatorKind::Local, QDir::toNativeSeparators( QDir::homePath() ).toStdString() };
        Panel.tabs_ = { Home };
    }
    return Value;
}

CAppWindows::CAppWindows( QObject* Parent ) : QObject( Parent )
{
}

CAppWindows& CAppWindows::Ensure()
{
    if( !instance ) instance = new CAppWindows( qApp );
    return *instance;
}

CAppWindows* CAppWindows::Existing() { return instance; }
CommandUiBridge& CAppWindows::Commands() const { return *TyStCommandMgr::GetInstance()->Bridge(); }
hc::document::DocumentTabs* CAppWindows::DocumentsIfCreated() const
{
    return findChild<hc::document::DocumentTabs*>( QString(), Qt::FindDirectChildrenOnly );
}

QList<QMainUI*> CAppWindows::All() const
{
    QList<QMainUI*> Result;
    for( const auto& Main : recent_ ) if( Main ) Result.append( Main.data() );
    return Result;
}

QSHChangeNotify* CAppWindows::Shell()
{
    if( !shell_ )
    {
        shell_ = new QSHChangeNotify;
        shell_->setAttribute( Qt::WA_QuitOnClose, false );
        shell_->hide();
        shell_->StartWatching();
    }
    return shell_;
}

QMainUI* CAppWindows::Recent( const QMainUI* Except ) const
{
    for( const auto& Main : recent_ ) if( Main && Main != Except ) return Main;
    return pending_ != Except ? pending_.data() : nullptr;
}

QMainUI* CAppWindows::Showing( const QString& Id ) const
{
    for( const auto& Main : recent_ )
        if( Main && Main->Workspaces()->Current()->Id() == Id ) return Main;
    return nullptr;
}

QMainUI* CAppWindows::Owner( const QObject* Object ) const
{
    for( auto* Parent = Object; Parent; Parent = Parent->parent() )
        for( const auto& Main : recent_ ) if( Main && Parent == Main.data() ) return Main;
    return nullptr;
}

QMainUI* CAppWindows::RequestTarget( QMainUI* Preferred ) const
{
    // deleteLater 전에 등록이 먼저 풀릴 수 있다.
    return Preferred && recent_.contains( Preferred ) ? Preferred : Recent();
}

CWorkspacePage* CAppWindows::Previous( const QMainUI* Main ) const
{
    auto* View = Main->Workspaces();
    for( const auto& Id : used_ )
        if( auto* Page = View->Find( Id ); Page && Page != View->Current() ) return Page;
    return View->Previous();
}

void CAppWindows::recordUse( QMainUI* Main )
{
    const auto Id = Main->Workspaces()->Current()->Id();
    if( !used_.isEmpty() && used_.front() == Id ) return;
    used_.removeAll( Id );
    used_.prepend( Id );
    while( used_.size() > CWorkspaceManager::MaxWorkspaces ) used_.removeLast();
}

void CAppWindows::Activate( QMainUI* Main )
{
    const auto Index = recent_.indexOf( Main );
    if( Index < 0 ) return;
    recordUse( Main );
    if( Index == 0 ) return;
    recent_.move( Index, 0 );
    if( drafts_ && !closing_ ) drafts_->Attach( Main );
    if( writer_ ) writer_->Changed();
    emit windowsChanged();
}

QMainUI* CAppWindows::ShowMain( const Request& Start, QMainUI* Preferred )
{
    if( Closing() ) return nullptr;
    using Action = hc::settings::InstanceRequest::Action;
    auto* Main = Start.action_ == Action::Workspace ? Showing( Start.workspace_ ) : RequestTarget( Preferred );
    if( !Main ) Main = Recent();
    if( auto* Background = hc::rules::BackgroundController::Instance() ) Background->Window( true );
    if( !Main )
    {
        Main = new QMainUI( nullptr, {}, Start );
        pending_ = Main;
        owned_.append( Main );
        if( hc::rules::BackgroundController::Instance() ) Main->setAttribute( Qt::WA_DeleteOnClose );
    }
    else
    {
        if( Start.action_ == Action::Workspace && Main->Workspaces()->Find( Start.workspace_ ) )
            return Select( Start.workspace_, Main );
        if( Start.action_ == Action::NewWindow ) return OpenWindow( Main );
    }
    if( Main->isMinimized() ) Main->setWindowState( Main->windowState() & ~Qt::WindowMinimized );
    Main->show();
    Main->raise();
    Main->activateWindow();
    Activate( Main );
    return Main;
}

bool CAppWindows::IsFirst( const QMainUI* Main ) const { return Main && Main->windowState_.first_; }

CWorkspacePage* CAppWindows::replacement( const QMainUI* Main ) const
{
    auto* Previous = Main->Workspaces()->Previous();
    if( Previous && !list_->Showing( Previous ) ) return Previous;
    CWorkspacePage* Last = nullptr;
    for( auto* Page : list_->Pages() )
        if( !list_->Showing( Page ) && ( !Last || Last->hiddenAt_ < Page->hiddenAt_ ) ) Last = Page;
    return Last;
}

bool CAppWindows::CanDetach( const QString& Id, const QMainUI* From ) const
{
    if( !From || !recent_.contains( From ) || !list_ || !list_->Find( Id ) || From->Workspaces()->switching_ ) return false;
    const auto* Source = Showing( Id );
    return !Source || ( Source == From && replacement( From ) );
}

QMainUI* CAppWindows::Select( const QString& Id, QMainUI* From, bool Alternate )
{
    if( Closing() || !From || !recent_.contains( From ) || moving_ || !list_ || !list_->Find( Id ) || QApplication::activeModalWidget() ) return nullptr;
    const auto Settings = MoveSettings();
    if( auto* Source = Showing( Id ) )
    {
        if( Source == From && Alternate ) return Detach( Id, From );
        if( Source != From && Settings.bringHere_ != Alternate ) return Merge( Id, From );
        return ShowMain( {}, Source );
    }
    if( Settings.newWindow_ != Alternate ) return Detach( Id, From );
    QScopedValueRollback<bool> Guard( moving_, true );
    remember( From );
    return From->Workspaces()->Switch( Id ) ? ShowMain( {}, From ) : nullptr;
}

void CAppWindows::remember( QMainUI* Main )
{
    if( IsFirst( Main ) || !MoveSettings().rememberPosition_ ) return;
    auto* Page = Main->Workspaces()->Current();
    Page->saved_.position_ = Main->windowState_.position_ = Position( Main );
    Page->saved_.window_ = Main->solo_->Fullscreen().WindowGeometry();
}

QMainUI* CAppWindows::Detach( const QString& Id, QMainUI* From, const QPoint* Drop )
{
    if( Closing() || moving_ || !CanDetach( Id, From ) || QApplication::activeModalWidget() ) return nullptr;
    auto* Page = list_->Find( Id );
    const auto At = MoveSettings().rememberPosition_ ? Page->saved_.position_ : hc::workspace::WindowPosition{};
    return separate( Page, From, At, {}, Drop );
}

QMainUI* CAppWindows::OpenWindow( QMainUI* From )
{
    if( Closing() || !From || !recent_.contains( From ) || !list_ || moving_ || QApplication::activeModalWidget() ) return nullptr;
    if( auto* Page = From->Workspaces()->Add( blank( From->Workspaces()->FreeName( tr( "새 워크스페이스" ) ) ) ) )
        return separate( Page, From, {}, {}, nullptr );
    return nullptr;
}

QMainUI* CAppWindows::OpenWindow( const QString& Id, QMainUI* From, const hc::workspace::WindowPosition& At, const QByteArray& Geometry )
{
    if( Closing() || moving_ || !CanDetach( Id, From ) || QApplication::activeModalWidget() ) return nullptr;
    return separate( list_->Find( Id ), From, At, Geometry, nullptr );
}

QMainUI* CAppWindows::separate( CWorkspacePage* Page, QMainUI* From, const hc::workspace::WindowPosition& At,
                               const QByteArray& Geometry, const QPoint* Drop )
{
    QScopedValueRollback<bool> Guard( moving_, true );
    QScopedValueRollback<bool> Moving( Page->moving_, true );
    if( Page == From->Workspaces()->Current() )
    {
        auto* Next = replacement( From );
        if( !Next ) return nullptr;
        From->saveMoveFocus( Page );
        if( !From->Workspaces()->switchTo( Next->Id(), true ) ) return nullptr;
    }
    QVector<hc::workspace::WorkArea> Areas;
    for( auto* Screen : QGuiApplication::screens() ) Areas.append( Area( Screen ) );
    const auto Place = hc::workspace::PlaceWindow( From->frameGeometry(), Areas, At,
        Drop ? std::optional<QPoint>( *Drop ) : std::nullopt );
    auto* Main = new QMainUI( nullptr, {}, {}, Page );
    owned_.append( Main );
    Main->windowState_.source_ = From->windowState_.id_;
    Main->windowState_.position_ = Place.missing_.value_or( Place.visible_ );
    Main->setAttribute( Qt::WA_DeleteOnClose );
    if( !Geometry.isEmpty() && !At.frame_.isValid() ) hc::ui::RestoreWindowGeometry( *Main, Geometry );
    else if( const auto Frame = Place.visible_.frame_; Frame.isValid() )
    {
        Main->winId();
        Main->setGeometry( Frame.marginsRemoved( Main->windowHandle()->frameMargins() ) );
    }
    Main->initialize();
    present( Main, Page );
    return Main;
}

QMainUI* CAppWindows::present( QMainUI* Main, CWorkspacePage* Page )
{
    Main->resetInputFocus();
    Main->focusAfterMove_ = Page;
    ShowMain( {}, Main );
    if( drafts_ ) drafts_->Attach( Main );
    if( writer_ ) writer_->Changed();
    Main->requestInputFocusRestore();
    emit windowsChanged();
    return Main;
}

QMainUI* CAppWindows::Merge( const QString& Id, QMainUI* Target )
{
    auto* Source = Showing( Id );
    if( Closing() || !Source || moving_ || QApplication::activeModalWidget() ) return nullptr;
    if( !Target )
    {
        for( auto* Main : All() )
            if( Main != Source && Main->windowState_.id_ == Source->windowState_.source_ ) Target = Main;
        if( !Target ) for( auto* Main : All() ) if( Main != Source && IsFirst( Main ) ) Target = Main;
        if( !Target ) Target = Recent( Source );
    }
    if( !Target || !recent_.contains( Target ) || Source == Target || Target->Workspaces()->switching_ || Source->Workspaces()->switching_ ) return nullptr;
    auto* Next = IsFirst( Source ) ? replacement( Source ) : nullptr;
    if( IsFirst( Source ) && !Next ) return nullptr;
    auto* Page = Source->Workspaces()->Current();
    QScopedValueRollback<bool> Guard( moving_, true );
    QScopedValueRollback<bool> Moving( Page->moving_, true );
    remember( Source );
    remember( Target );
    Source->saveMoveFocus( Page );
    if( Next )
    {
        if( !Source->Workspaces()->switchTo( Next->Id(), true ) ) return nullptr;
    }
    Target->resetInputFocus();
    // 대상에서 페이지를 실제로 받은 뒤에만 원 창의 목록 연결을 끊는다.
    auto* View = Target->Workspaces();
    if( !View->switchTo( Id, false, Next ? nullptr : Source->Workspaces() ) || View->Current() != Page )
    {
        if( Next ) Source->Workspaces()->switchTo( Id, true );
        return nullptr;
    }
    if( !Next ) RetireWindow( Source );
    return present( Target, Page );
}

QMainUI* CAppWindows::GatherAll( QMainUI* Into )
{
    if( Closing() || !Into || !recent_.contains( Into ) || moving_ || QApplication::activeModalWidget() ) return nullptr;
    QScopedValueRollback<bool> Guard( moving_, true );
    Activate( Into );
    for( auto* Main : All() ) if( Main != Into ) RetireWindow( Main );
    return ShowMain( {}, Into );
}

void CAppWindows::RetireWindow( QMainUI* Main )
{
    if( !Main || !recent_.contains( Main ) || !Recent( Main ) ) return;
    const bool Owned = owned_.contains( Main );
    auto* Page = Main->Workspaces()->Current();
    if( !Page->moving_ )
    {
        remember( Main );
        Main->saveMoveFocus( Page );
        Main->leavePage( Page );
        Page->SetAway( true );
        QElapsedTimer Clock;
        Clock.start();
        Page->hiddenAt_ = Clock.msecsSinceReference();
    }
    Main->setAttribute( Qt::WA_DeleteOnClose, false );
    qApp->removeEventFilter( Main );
    qApp->removeNativeEventFilter( Main );
    unregisterWindow( Main );
    Main->hide();
    if( Owned ) Main->deleteLater();
}


void CAppWindows::SetTaskbar( hc::workspace::TaskbarMenu* Menu )
{
    menu_ = Menu;
}

void CAppWindows::UpdateTaskbar( bool Closing )
{
    if( !menu_ || !list_ ) return;
    QVector<hc::workspace::TaskbarMenu::Item> Items;
    for( auto* Page : list_->Pages() )
        Items.append( { Page->Id(), Page->Name(), Page->Icon(), !Closing && Showing( Page->Id() ) } );
    menu_->Update( Items );
    if( Closing ) menu_->Flush();
}

void CAppWindows::Shutdown()
{
    // QApplication이 스타일과 화면을 해제하기 전에 페이지와 표시 객체를 정리한다.
    // 호출자가 직접 만든 창은 그쪽이 소유한다.
    const auto Owned = std::exchange( owned_, {} );
    for( const auto& Main : Owned ) delete Main.data();
}

void CAppWindows::registerWindow( QMainUI* Main )
{
    auto* View = Main->Workspaces();
    if( !list_ )
    {
        qApp->installNativeEventFilter( this );
        session_ = Main->session_;
        list_ = View->List();
        list_->setParent( this );
        if( Main->restoreWorkspaceOnStartup_ ) history_ = session_.state_.commandHistory_;
        connect( list_, &CWorkspaceList::changed, this, [this] {
            if( writer_ ) writer_->Changed();
            UpdateTaskbar();
        } );
        TrimClosed();
    }
    if( Main == pending_ ) pending_.clear();
    recent_.prepend( Main );
    auto& State = Main->windowState_;
    if( State.id_.isEmpty() )
    {
        State.id_ = CWorkspaceManager::NewId();
        State.first_ = recent_.size() == 1;
    }
    if( recent_.size() == 1 ) recordUse( Main );
    connect( View, &CWorkspaceManager::switched, this, [this, Main] {
        if( Recent() == Main && !moving_ ) recordUse( Main );
        UpdateTaskbar();
    } );
    UpdateTaskbar();
    emit windowsChanged();
}

void CAppWindows::unregisterWindow( QMainUI* Main )
{
    owned_.removeAll( Main );
    if( !recent_.removeAll( Main ) ) return;
    Main->Workspaces()->retire();
    auto* Next = Recent();
    if( closing_ == Main ) abandonClose();
    if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() )
    {
        Bridge->Viewers()->ReleaseWindow( Main, Next );
        Bridge->DocumentOpener()->SetMain( Next );
        Bridge->FileJobs()->DetachWindow( Main, Next );
    }
    if( auto* Tabs = DocumentsIfCreated() ) Tabs->ReleaseWindow( Main, Next );
    if( Next )
    {
        if( recent_.size() == 1 )
        {
            Next->windowState_.first_ = true;
            Next->windowState_.source_.clear();
        }
        for( auto* Tab : Main->findChildren<hc::document::DocumentTab*>( QString(), Qt::FindDirectChildrenOnly ) )
            Tab->setParent( Next );
        for( auto* Page : list_->LivePages() )
            if( Page->Attached() == Main )
            {
                Page->Rehost( Next, Next->ui.workspaces );
            }
        // Rehost가 탭 기록과 패널 연결을 다 넘긴 뒤에만 이전 창의 참조를 끊는다.
        Main->usePage( nullptr );
        DisconnectWindow( Main );
        if( Main->shlChangeNotify ) std::exchange( Main->shlChangeNotify, nullptr )->disconnect( Main );
        if( Main->writer_ ) Main->writer_->disconnect( Main );
        Main->writer_.clear();
        Main->drafts_ = nullptr;
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        auto* Owner = Bridge ? Bridge->For( Main ) : nullptr;
        if( auto* Ui = Owner ? Owner->Workspaces() : nullptr )
        {
            Ui->refresh_.stop();
            Ui->tick_.stop();
            disconnect( this, nullptr, Ui, nullptr );
            TyStCommandMgr::GetInstance()->disconnect( Ui );
        }
        Next->usePage( Next->Workspaces()->Current() );
        if( hc::rules::BackgroundController::Instance() )
            hc::update::UpdateController::Attach( Next, [Window = QPointer( Next )] { return Window && Window->canRestartForUpdate(); } );
        if( drafts_ ) drafts_->Attach( Next );
        UpdateTaskbar();
        if( writer_ ) writer_->Changed();
    }
    else
    {
        // 소멸 중인 화면은 캡처하지 않는다. 진행 중인 쓰기를 마친 뒤 다음 UI를 허용한다.
        qApp->removeNativeEventFilter( this );
        UpdateTaskbar( true );
        delete std::exchange( shell_, nullptr );
        delete std::exchange( writer_, nullptr );
        if( drafts_ )
        {
            drafts_->StopWatching();
            std::exchange( drafts_, nullptr )->setParent( Main );
        }
        std::exchange( list_, nullptr )->setParent( Main->Workspaces() );
        if( auto* Tabs = DocumentsIfCreated() ) Tabs->setParent( Main );
        session_ = {};
        history_.clear();
        used_.clear();
        writingCount_ = 0;
        discarded_.clear();
        writing_ = {};
        retiring_ = {};
        ending_ = retry_ = false;
    }
    TyStCommandMgr::GetInstance()->Detach( Main, Next );
    emit windowsChanged();
}

void CAppWindows::setHistory( const QStringList& Values )
{
    if( Values == history_ ) return;
    history_ = Values;
    for( const auto& Main : recent_ ) if( Main ) Main->commandLine_->SetHistory( Values );
    if( writer_ ) writer_->Changed();
}


void CAppWindows::TrimClosed()
{
    if( !list_ ) return;
    const auto Settings = hc::workspace::ReadSettings( hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject() );
    auto& State = session_.state_;
    if( session_.writable_ && State.closed_.size() > Settings.closedLimit_ )
    {
        // 탭 ID를 대조해야 하는 것은 실제로 닫은 기록을 줄일 때뿐이다.
        if( writer_ ) list_->Capture( State );
        for( auto Index = State.closed_.size(); Index > Settings.closedLimit_; --Index ) discarded_.append( State.closed_[Index - 1] );
        const auto Removed = hc::workspace::TrimClosed( State, Settings.closedLimit_ );
        retiring_.tabs_.unite( Removed.tabs_ );
        retiring_.viewers_.unite( Removed.viewers_ );
    }
    if( session_.writable_ && writer_ && !discarded_.isEmpty() ) writer_->Changed();
    list_->Protect( hc::workspace::ClosedIds( State ).tabs_ + retiring_.tabs_, int( session_.skipped_.size() ) );
}

bool CAppWindows::ProtectsViewer( const QString& Id ) const
{
    return !Id.isEmpty() && ( retiring_.viewers_.contains( Id ) || hc::workspace::ClosedIds( session_.state_ ).viewers_.contains( Id ) );
}

void CAppWindows::saved()
{
    if( !writingCount_ || !drafts_ ) return;
    retiring_.tabs_.subtract( writing_.tabs_ );
    retiring_.viewers_.subtract( writing_.viewers_ );
    list_->Protect( hc::workspace::ClosedIds( session_.state_ ).tabs_ + retiring_.tabs_, int( session_.skipped_.size() ) );
    drafts_->Forget( writing_.tabs_ - list_->TabIds() );
    const auto Removed = discarded_.first( writingCount_ );
    discarded_.remove( 0, writingCount_ );
    writingCount_ = 0;
    auto Viewers = std::exchange( writing_, {} ).viewers_;
    for( const auto& Item : Removed )
        for( const auto* Panels : { &Item.workspace_.panels_, &Item.workspace_.fixed_ } )
            for( const auto& Panel : *Panels )
                for( const auto& Tab : Panel.tabs_ )
                    if( Viewers.remove( hc::workspace::ViewerSessionOf( Tab ) ) )
                        CmpPanel::DiscardSaved( Recent(), Item.workspace_.id_, { Tab }, {} );
}

bool CAppWindows::nativeEventFilter( const QByteArray& Type, void* Message, qintptr* )
{
    if( Type != "windows_generic_MSG" || recent_.isEmpty() ) return false;
    const auto* Native = static_cast<MSG*>( Message );
    if( Native->message != WM_QUERYENDSESSION && Native->message != WM_ENDSESSION ) return false;
    const bool End = Native->message == WM_ENDSESSION;
    const bool Commit = !End || Native->wParam;
    for( const auto& Main : recent_ ) if( Main ) Main->sessionEnding_ = Commit;
    if( !Commit ) ending_ = retry_ = false;
    else if( !std::exchange( ending_, true ) ) retry_ = !Recent()->keepForSessionEnd();
    else if( End && std::exchange( retry_, false ) ) (void)Recent()->keepForSessionEnd();
    return false;
}
