#include "stdafx.h"
#include "workspaceManager.hpp"

/// 모듈

/// UIs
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

CWorkspaceManager::CWorkspaceManager( QMainWindow* Window, QStackedWidget* Stack )
    : QObject( Window ), window_( Window ), stack_( Stack )
{
    setObjectName( "hc.workspaceManager" );
    sleep_.setInterval( 60 * 1000 );
    connect( &sleep_, &QTimer::timeout, this, &CWorkspaceManager::RestIdle );
}

CWorkspaceManager::~CWorkspaceManager()
{
    // 화면은 창의 자식이라 먼저 없어졌을 수 있다. 페이지는 그때도 스스로 정리한다.
    for( const auto& Item : std::as_const( removed_ ) ) delete Item.page_;
    qDeleteAll( pages_ );
}

QString CWorkspaceManager::NewId() { return QUuid::createUuid().toString( QUuid::WithoutBraces ); }

int CWorkspaceManager::IndexOf( const QString& Id ) const
{
    for( int Index = 0; Index < pages_.size(); ++Index ) if( pages_[Index]->Id() == Id ) return Index;
    return -1;
}

CWorkspacePage* CWorkspaceManager::Previous() const
{
    auto* Page = Find( previous_ );
    return Page == current_ ? nullptr : Page;
}

QSet<QString> CWorkspaceManager::TabIds() const
{
    QStringList Result;
    for( const auto* Page : pages_ ) Result += Page->TabIds();
    for( const auto& Item : removed_ ) Result += Item.page_->TabIds();
    return { Result.begin(), Result.end() };
}

CWorkspacePage* CWorkspaceManager::Owner( const QWidget* Any ) const
{
    for( auto* Page : pages_ ) if( Any && Page->Tree() && ( Page->Tree() == Any || Page->Tree()->isAncestorOf( Any ) ) ) return Page;
    return nullptr;
}

void CWorkspaceManager::Load( const Session& Saved, const QString& First )
{
    Q_ASSERT( pages_.isEmpty() );
    defaults_ = Saved.defaults_;
    for( const auto& Item : Saved.workspaces_ ) pages_.append( new CWorkspacePage( window_, stack_, hc::workspace::AtStartup( Item ), this ) );
    if( pages_.isEmpty() ) return;
    current_ = Find( First );
    if( !current_ ) current_ = Find( Saved.current_ );
    if( !current_ ) current_ = pages_.first();
    // 정해 둔 것으로 시작하면 마지막에 보던 것이 '바로 전'이다.
    previous_ = current_->Id() == Saved.current_ ? Saved.previous_ : Saved.current_;
    // 신호를 받을 메인 창이 아직 준비되지 않았다. 창이 스스로 잇는다.
    current_->Build();
}

void CWorkspaceManager::Open()
{
    ready_ = true;
    if( current_ ) current_->Open( defaults_ );
}

void CWorkspaceManager::Capture( Session& Into ) const
{
    Into.workspaces_.clear();
    for( const auto* Page : pages_ ) Into.workspaces_.append( Page->Capture() );
    Into.current_ = current_ ? current_->Id() : QString{};
    Into.previous_ = Find( previous_ ) ? previous_ : QString{};
    Into.defaults_ = defaults_;
}

void CWorkspaceManager::build( CWorkspacePage* Page )
{
    if( Page->IsBuilt() ) return;
    Page->Build();
    emit pageBuilt( Page );
}

bool CWorkspaceManager::Switch( const QString& Id )
{
    auto* Next = Find( Id );
    if( !Next || switching_ || !stack_ ) return false;
    if( Next == current_ ) return true;
    const QScopedValueRollback<bool> Switching( switching_, true );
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
    Old->focus_ = Focus && Old->Tree() && Old->Tree()->isAncestorOf( Focus ) ? Focus : nullptr;
    emit leaving( Old );
    if( pictures_ ) Old->TakePicture();
    // 터미널과 문서는 자기 창 핸들이 키 입력을 잡고 있다. 숨기기 전에 최상위 창이 받는다.
    if( window_->isActiveWindow() ) SetFocus( reinterpret_cast<HWND>( window_->winId() ) );
    window_->setUpdatesEnabled( false );
    // 남겨 두면 QStackedWidget 이 새 화면의 아무 위젯에나 키 입력을 준다.
    if( auto* Left = QApplication::focusWidget(); Left && Old->Tree()->isAncestorOf( Left ) ) Left->clearFocus();
    Old->SetAway( true );
    previous_ = Old->Id();
    Old->hiddenAt_ = clock_.msecsSinceReference();
    current_ = Next;
    build( Next );
    show( Next );
    window_->setUpdatesEnabled( true );
    switched_ = clock_.nsecsElapsed() / 1000;
    // 새 화면의 첫 그리기까지가 사용자가 기다리는 시간이다.
    Next->Tree()->installEventFilter( this );
    focus( Next );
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
    if( ready_ ) Page->Open( defaults_ );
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

CWorkspacePage* CWorkspaceManager::Add( Workspace Value, int At, int Leaving )
{
    if( Room() + Leaving <= 0 || Value.panels_.isEmpty() ) return nullptr;
    if( Value.id_.isEmpty() || Find( Value.id_ ) ) Value.id_ = NewId();
    auto* Page = new CWorkspacePage( window_, stack_, Value, this );
    pages_.insert( At < 0 || At > pages_.size() ? pages_.size() : At, Page );
    emit changed();
    return Page;
}

Workspace CWorkspaceManager::Copy( const QString& Id, const QString& Name ) const
{
    const auto* Page = Find( Id );
    if( !Page ) return {};
    auto Result = Page->Capture();
    Result.id_ = NewId();
    Result.name_ = FreeName( Name.isEmpty() ? Result.name_ : Name );
    Result.startup_ = hc::workspace::Startup::Last;
    Result.fixed_.clear();
    QHash<QString, QString> Ids, Tabs;
    auto& Settings = hc::settings::AppSettings();
    const auto Before = Settings.Read( hc::settings::Section::Columns ).toObject();
    auto Columns = Before;
    for( auto& Panel : Result.panels_ )
    {
        const auto New = NewId();
        Ids.insert( Panel.id_, New );
        Panel.id_ = New;
        const auto Key = QStringLiteral( "panel-" ) + New;
        Columns = hc::columns::CopyPane( Columns, Panel.columnKey_, Key );
        Panel.columnKey_ = Key;
        // 같은 문서는 원래 탭에서만 편집한다. 문서만 있던 패널에는 기본 위치를 둔다.
        for( int At = Panel.tabs_.size() - 1; At >= 0; --At )
            if( Panel.tabs_.at( At ).provider_ == "hc.document" )
            {
                Panel.tabs_.removeAt( At );
                if( At < Panel.active_ ) --Panel.active_;
            }
        if( Panel.tabs_.isEmpty() ) Panel.tabs_.append( hc::workspace::DefaultSession().workspaces_.first().panels_.first().tabs_.first() );
        Panel.active_ = qBound( 0, Panel.active_, int( Panel.tabs_.size() ) - 1 );
        // 고치던 값과 문서 세션은 원래 탭의 것이다. 셸은 새로 연결한다.
        for( auto& Tab : Panel.tabs_ )
        {
            const auto Old = std::exchange( Tab.id_, NewId() );
            Tabs.insert( Old, Tab.id_ );
            hc::workspace::SetViewerSession( Tab, {} );
            if( hc::workspace::DetailOf( Tab )["type"] == QLatin1String( "document" ) ) hc::workspace::SetDetail( Tab, {} );
        }
    }
    // 옆에 연 상세 화면의 자리도 새 id 로 바꾼다.
    for( auto& Panel : Result.panels_ )
        for( auto& Tab : Panel.tabs_ )
            if( auto Detail = hc::workspace::DetailOf( Tab ); !Detail.isEmpty() )
            {
                Detail["panel"] = Ids.value( Detail["panel"].toString() );
                Detail["at"] = Tabs.value( Detail["at"].toString() );
                hc::workspace::SetDetail( Tab, Detail );
            }
    QStringList Panels;
    for( const auto& Panel : std::as_const( Result.panels_ ) ) Panels.append( Panel.id_ );
    if( const auto Layout = Renamed( Result.layout_, Ids, Panels ) ) Result.layout_ = *Layout;
    else return {};
    Result.activePanel_ = Ids.value( Result.activePanel_, Panels.value( 0 ) );
    Result.target_ = Ids.value( Result.target_ );
    if( Columns != Before )
    {
        const auto Previous = Settings.Object();
        if( !Settings.Put( hc::settings::Section::Columns, Columns ) || !Settings.Commit() ) Settings.Replace( Previous );
    }
    return Result;
}

void CWorkspaceManager::SetLook( const QString& Id, const QString& Name, const QString& Icon )
{
    auto* Page = Find( Id );
    if( !Page || ( Page->Name() == Name && Page->Icon() == Icon ) ) return;
    Page->SetLook( Name, Icon );
    emit changed();
}

void CWorkspaceManager::Reorder( const QStringList& Ids )
{
    QList<CWorkspacePage*> Next;
    for( const auto& Id : Ids ) if( auto* Page = Find( Id ); Page && !Next.contains( Page ) ) Next.append( Page );
    // 목록에 없는 것은 잃지 않고 뒤에 둔다.
    for( auto* Page : std::as_const( pages_ ) ) if( !Next.contains( Page ) ) Next.append( Page );
    if( Next == pages_ ) return;
    pages_ = Next;
    emit changed();
}

bool CWorkspaceManager::Remove( const QString& Id )
{
    const int At = IndexOf( Id );
    if( At < 0 || Count() < 2 ) return false;
    if( pages_[At] == current_ )
    {
        auto* Next = Previous();
        if( !Next ) Next = pages_[At + 1 < Count() ? At + 1 : At - 1];
        if( !Switch( Next->Id() ) ) return false;
    }
    removed_.append( { pages_.takeAt( At ), At } );
    if( previous_ == Id ) previous_.clear();
    emit changed();
    return true;
}

bool CWorkspaceManager::Restore( const QString& Id )
{
    for( int Index = 0; Index < removed_.size(); ++Index )
        if( removed_[Index].page_->Id() == Id )
        {
            const auto Item = removed_.takeAt( Index );
            pages_.insert( qMin( Item.at_, Count() ), Item.page_ );
            emit changed();
            return true;
        }
    return false;
}

QString CWorkspaceManager::Discard( const QString& Id, const hc::ui::UnsavedItems& Approved, QDeadlineTimer Until )
{
    const auto Find = [&] {
        for( int Index = 0; Index < removed_.size(); ++Index ) if( removed_[Index].page_->Id() == Id ) return Index;
        return -1;
    };
    int At = Find();
    if( At < 0 ) return {};
    if( auto* Set = removed_[At].page_->IsOpened() ? removed_[At].page_->Panels() : nullptr )
    {
        if( const auto Why = Set->SettleQuick( Approved, Until ); !Why.isEmpty() )
        {
            Restore( Id );
            return Why;
        }
        // 답을 기다리는 동안 목록이 바뀌었을 수 있다.
        At = Find();
        if( At < 0 ) return {};
        // 시스템 도구에서 고치던 값은 문서와 달리 되돌려 놓을 탭이 없다. 답하지 않은 것이 있으면 없애지 않는다.
        for( const auto* Panel : Set->Shown() )
            for( int Index = 0; Index < Panel->TabCount(); ++Index )
                for( const auto& Item : Panel->UnsavedOf( Index ) )
                    if( Item.kind_ == hc::ui::UnsavedItem::Kind::Draft && !Approved.contains( Item ) )
                    {
                        Restore( Id );
                        return tr( "저장하지 않은 내용이 있어 삭제하지 않았습니다." );
                    }
    }
    auto* Page = removed_.takeAt( At ).page_;
    emit pageRemoving( Page );
    CmpPanel::DiscardDocuments( window_, Page, Approved );
    delete Page;
    return {};
}

QList<hc::workspace::TabState> CWorkspaceManager::RemovedTabs( const QString& Id ) const
{
    for( const auto& Item : removed_ ) if( Item.page_->Id() == Id ) return ClosedTabs( Item.page_->Capture().panels_ );
    return {};
}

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

void CWorkspaceManager::SetPictures( bool On )
{
    pictures_ = On;
    if( !On ) for( auto* Page : std::as_const( pages_ ) ) Page->ClearPicture();
}

std::optional<PanelLayout> CWorkspaceManager::Renamed( const PanelLayout& From, const QHash<QString, QString>& Ids, const QStringList& Panels )
{
    auto Layout = From.Encode();
    Rename( Layout, Ids );
    return PanelLayout::Decode( Layout, Panels );
}

void CWorkspaceManager::SetSleep( int Minutes )
{
    sleepMinutes_ = Minutes;
    if( Minutes > 0 ) sleep_.start();
    else sleep_.stop();
}

void CWorkspaceManager::RestIdle()
{
    QElapsedTimer Now;
    Now.start();
    for( auto* Page : std::as_const( pages_ ) )
        if( Page != current_ && Page->IsOpened() && !Page->IsResting() && Page->hiddenAt_ && sleepMinutes_ > 0
            && Now.msecsSinceReference() - Page->hiddenAt_ >= qint64( sleepMinutes_ ) * 60 * 1000 )
            Page->Rest( busyPanel_ ? busyPanel_( Page ) : QString{} );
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

QString CWorkspaceManager::FreeName( const QString& Wanted ) const
{
    const auto Used = [this]( const QString& Name ) {
        return std::ranges::any_of( pages_, [&]( const auto* Page ) { return Page->Name().compare( Name, Qt::CaseInsensitive ) == 0; } );
    };
    if( !Used( Wanted ) ) return Wanted;
    for( int Number = 2;; ++Number )
        if( const auto Name = QStringLiteral( "%1 %2" ).arg( Wanted ).arg( Number ); !Used( Name ) ) return Name;
}
