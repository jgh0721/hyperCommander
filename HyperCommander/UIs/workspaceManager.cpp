#include "stdafx.h"
#include "workspaceManager.hpp"

/// 모듈

/// UIs
#include "workspaceList.hpp"
#include "cmpPanel.hpp"
#include "panelSet.hpp"
#include "panelTree.hpp"
#include "soloMode.hpp"
#include "workspacePage.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/columns/columnProfileStorage.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QMainWindow>
#include <QMenu>
#include <QScopedValueRollback>
#include <QStackedWidget>
#include <qt_windows.h>

DECLARE_CMNLIBSV2_NAMESPACE

using hc::workspace::PanelLayout;
using hc::workspace::Session;
using hc::workspace::Workspace;

namespace
{
// 배치의 패널 id 를 바꾼다. 비율과 방향은 그대로다.
void Rename( QJsonObject& Node, const QHash<QString, QString>& Ids )
{
    if( const auto Panel = Node.value( "panel" ); Panel.isString() ) Node["panel"] = Ids.value( Panel.toString() );
    if( !Node.contains( "children" ) ) return;
    auto Children = Node["children"].toArray();
    for( int Index = 0; Index < Children.size(); ++Index )
    {
        auto Child = Children[Index].toObject();
        Rename( Child, Ids );
        Children[Index] = Child;
    }
    Node["children"] = Children;
}
}

CWorkspaceManager::CWorkspaceManager( QMainWindow* Window, QStackedWidget* Stack, CWorkspaceList* List )
    : QObject( Window ), window_( Window ), stack_( Stack ), list_( nullptr )
{
    setObjectName( "hc.workspaceManager" );
    Attach( List ? List : new CWorkspaceList( this ), nullptr );
}

CWorkspaceManager::~CWorkspaceManager() = default;

void CWorkspaceManager::Attach( CWorkspaceList* List, CWorkspacePage* Page )
{
    if( list_ != List )
    {
        if( auto* Old = std::exchange( list_, List ) )
        {
            Old->views_.removeAll( this );
            disconnect( Old, nullptr, this, nullptr );
            if( Old->parent() == this ) delete Old;
        }
        List->views_.append( this );
        connect( List, &CWorkspaceList::changed, this, &CWorkspaceManager::changed );
        connect( List, &CWorkspaceList::pageRemoving, this, [this]( CWorkspacePage* Removed ) {
            if( Removed->Attached() == window_ ) emit pageRemoving( Removed );
        } );
    }
    current_ = Page;
    previous_.clear();
    if( !Page ) return;
    Page->Rehost( window_, stack_ );
    Page->Build();
    stack_->setCurrentWidget( Page->Tree() );
    Page->hiddenAt_ = 0;
    Page->SetAway( false );
}

QString CWorkspaceManager::NewId() { return QUuid::createUuid().toString( QUuid::WithoutBraces ); }

CWorkspacePage* CWorkspaceManager::Previous() const
{
    auto* Page = Find( previous_ );
    return Page == current_ ? nullptr : Page;
}

void CWorkspaceManager::Load( const Session& Saved, const QString& First )
{
    list_->Load( Saved, window_, stack_ );
    if( Pages().isEmpty() ) return;
    current_ = Find( First );
    if( !current_ ) current_ = Find( Saved.current_ );
    if( !current_ ) current_ = Pages().first();
    // 정해 둔 것으로 시작하면 마지막에 보던 것이 '바로 전'이다.
    previous_ = current_->Id() == Saved.current_ ? Saved.previous_ : Saved.current_;
    // 신호를 받을 메인 창이 아직 준비되지 않았다. 창이 스스로 잇는다.
    current_->Build();
}

void CWorkspaceManager::Open()
{
    ready_ = true;
    if( current_ ) current_->Open( list_->defaults_ );
}

void CWorkspaceManager::Capture( Session& Into ) const
{
    list_->Capture( Into );
    Into.current_ = current_ ? current_->Id() : QString{};
    Into.previous_ = Find( previous_ ) ? previous_ : QString{};
}

void CWorkspaceManager::build( CWorkspacePage* Page )
{
    if( Page->IsBuilt() ) return;
    Page->Build();
    emit pageBuilt( Page );
}

void CWorkspaceManager::retire()
{
    list_->views_.removeAll( this );
    disconnect( list_, nullptr, this, nullptr );
    current_ = nullptr;
    previous_.clear();
    busyPanel_ = {};
    ready_ = false;
}

bool CWorkspaceManager::Switch( const QString& Id )
{
    return switchTo( Id, false );
}

bool CWorkspaceManager::switchTo( const QString& Id, bool Moving, CWorkspaceManager* Donor )
{
    auto* Next = Find( Id );
    if( !Next || switching_ || !stack_ ) return false;
    if( Next == current_ ) return true;
    if( auto* Other = list_->Showing( Next ); Other && Other != Donor )
    {
        if( Donor ) return false;
        if( Other->window_->isMinimized() ) Other->window_->setWindowState( Other->window_->windowState() & ~Qt::WindowMinimized );
        Other->window_->show();
        Other->window_->raise();
        Other->window_->activateWindow();
        return true;
    }
    const QScopedValueRollback<bool> Switching( switching_, true );
    Next->Rehost( window_, stack_ );
    clock_.start();
    painted_ = 0;
    auto* Old = current_;
    // 떠 있는 메뉴와 팝업은 숨을 화면의 것이다. 닫히면서 키 입력을 돌려주므로 화면을 바꾸기 전에 닫는다.
    while( auto* Popup = QApplication::activePopupWidget() )
    {
        Popup->close();
        if( QApplication::activePopupWidget() == Popup ) break;
    }
    // 거두는 동안 키 입력이 옮겨 가므로 먼저 적어 둔다.
    auto* Focus = QApplication::focusWidget();
    if( !Moving )
    {
        if( Focus && Old->Tree() && Old->Tree()->isAncestorOf( Focus ) ) Old->focus_ = Focus;
        emit leaving( Old );
        if( list_->pictures_ ) Old->TakePicture();
    }
    // 터미널과 문서는 자기 창 핸들이 키 입력을 잡고 있다. 숨기기 전에 최상위 창이 받는다.
    if( window_->isActiveWindow() ) SetFocus( reinterpret_cast<HWND>( window_->winId() ) );
    window_->setUpdatesEnabled( false );
    // 남겨 두면 QStackedWidget 이 새 화면의 아무 위젯에나 키 입력을 준다.
    if( auto* Left = QApplication::focusWidget(); Left && Old->Tree()->isAncestorOf( Left ) ) Left->clearFocus();
    if( !Moving ) Old->SetAway( true );
    previous_ = Old->Id();
    Old->hiddenAt_ = clock_.msecsSinceReference();
    current_ = Next;
    build( Next );
    show( Next );
    window_->setUpdatesEnabled( true );
    switched_ = clock_.nsecsElapsed() / 1000;
    // 새 화면의 첫 그리기까지가 사용자가 기다리는 시간이다.
    Next->Tree()->installEventFilter( this );
    if( !Moving && !Next->IsMoving() ) focus( Next );
    emit switched( Next );
    emit changed();
    return true;
}

void CWorkspaceManager::show( CWorkspacePage* Page )
{
    Page->hiddenAt_ = 0;
    stack_->setCurrentWidget( Page->Tree() );
    Page->SetAway( false );
    // 단독 모드가 나눌 자리를 재려면 크기가 정해져 있어야 한다.
    Page->Settle();
    emit arrived( Page );
    if( ready_ ) Page->Open( list_->defaults_ );
}

void CWorkspaceManager::focus( CWorkspacePage* Page )
{
    auto* Target = Page->focus_.data();
    if( Target && Page->Tree()->isAncestorOf( Target ) && Target->isVisible() && Target->isEnabled() ) { Target->setFocus( Qt::OtherFocusReason ); return; }
    if( auto* Panel = Page->Panels()->Active() ) Panel->SetFocusView( Panel->CurrentTabIndex() );
}

bool CWorkspaceManager::eventFilter( QObject* Object, QEvent* Event )
{
    if( Event->type() == QEvent::Paint && current_ && Object == current_->Tree() )
    {
        Object->removeEventFilter( this );
        // 이 그리기에 딸린 패널들도 그린 뒤다. 0초 타이머는 뒤이은 그리기와 배치까지 끝나야 와서 그 시간이 함께 재진다.
        QMetaObject::invokeMethod( this, [this] { if( !painted_ ) painted_ = clock_.nsecsElapsed() / 1000; }, Qt::QueuedConnection );
    }
    return QObject::eventFilter( Object, Event );
}

const QList<CWorkspacePage*>& CWorkspaceManager::Pages() const { return list_->Pages(); }
int CWorkspaceManager::Room() const { return list_->Room(); }
int CWorkspaceManager::IndexOf( const QString& Id ) const { return list_->IndexOf( Id ); }
QSet<QString> CWorkspaceManager::TabIds() const { return list_->TabIds(); }
CWorkspacePage* CWorkspaceManager::Owner( const QWidget* Any ) const { return list_->Owner( Any ); }
CWorkspacePage* CWorkspaceManager::Add( Workspace Value, int At, int Leaving )
{
    return list_->Add( window_, stack_, std::move( Value ), At, Leaving );
}
Workspace CWorkspaceManager::Copy( const QString& Id, const QString& Name ) const { return list_->Copy( Id, Name ); }
QString CWorkspaceManager::FreeName( const QString& Wanted ) const { return list_->FreeName( Wanted ); }
void CWorkspaceManager::SetLook( const QString& Id, const QString& Name, const QString& Icon ) { list_->SetLook( Id, Name, Icon ); }
void CWorkspaceManager::Reorder( const QStringList& Ids ) { list_->Reorder( Ids ); }
bool CWorkspaceManager::Remove( const QString& Id ) { return list_->Remove( Id ); }
bool CWorkspaceManager::Restore( const QString& Id ) { return list_->Restore( Id ); }
QString CWorkspaceManager::Discard( const QString& Id, const hc::ui::UnsavedItems& Approved, QDeadlineTimer Until )
{
    return list_->Discard( Id, Approved, Until );
}
QList<hc::workspace::TabState> CWorkspaceManager::RemovedTabs( const QString& Id ) const { return list_->RemovedTabs( Id ); }
void CWorkspaceManager::SetPictures( bool On ) { list_->SetPictures( On ); }
void CWorkspaceManager::SetSleep( int Minutes ) { list_->SetSleep( Minutes ); }
void CWorkspaceManager::RestIdle() { list_->RestIdle(); }

QList<hc::workspace::TabState> CWorkspaceManager::ClosedTabs( const QList<hc::workspace::Panel>& Panels )
{
    QList<hc::workspace::TabState> Result;
    for( const auto& Panel : Panels )
        for( auto Tab : Panel.tabs_ )
        {
            if( hc::workspace::TerminalOf( Tab ) ) continue;
            // 보관한 문서는 버렸거나 문서 탭으로 돌아온다. 여기에 남기면 다시 연 탭이 없어진 세션을 찾는다.
            CmpPanel::ForgetDocument( Tab );
            Result.append( Tab );
        }
    return Result;
}

std::optional<PanelLayout> CWorkspaceManager::Renamed( const PanelLayout& From, const QHash<QString, QString>& Ids, const QStringList& Panels )
{
    auto Layout = From.Encode();
    Rename( Layout, Ids );
    return PanelLayout::Decode( Layout, Panels );
}

Workspace CWorkspaceManager::Blank( const QString& Name, const QString& Icon, PanelLayout::Preset Kind )
{
    Workspace Result;
    Result.id_ = NewId();
    Result.name_ = Name;
    Result.icon_ = Icon;
    QStringList Ids;
    for( int Index = 0; Index < PanelLayout::PresetCount( Kind ); ++Index )
    {
        hc::workspace::Panel Panel;
        Panel.id_ = NewId();
        Panel.columnKey_ = QStringLiteral( "panel-" ) + Panel.id_;
        Ids.append( Panel.id_ );
        Result.panels_.append( Panel );
    }
    Result.layout_ = PanelLayout::Make( Kind, Ids );
    Result.activePanel_ = Ids.first();
    return Result;
}
