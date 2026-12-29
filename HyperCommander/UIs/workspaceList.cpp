#include "stdafx.h"
#include "workspaceList.hpp"

/// 모듈

/// UIs
#include "workspaceManager.hpp"
#include "cmpPanel.hpp"
#include "panelSet.hpp"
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

CWorkspaceList::CWorkspaceList( QObject* Parent ) : QObject( Parent )
{
    sleep_.setInterval( 60 * 1000 );
    connect( &sleep_, &QTimer::timeout, this, &CWorkspaceList::RestIdle );
}

CWorkspaceList::~CWorkspaceList()
{
    // 화면은 창의 자식이라 먼저 없어졌을 수 있다. 페이지는 그때도 스스로 정리한다.
    for( const auto& Item : std::as_const( removed_ ) ) delete Item.page_;
    qDeleteAll( pages_ );
}

void CWorkspaceList::Load( const Session& Saved, QMainWindow* Window, QStackedWidget* Stack )
{
    Q_ASSERT( pages_.isEmpty() );
    defaults_ = Saved.defaults_;
    for( const auto& Item : Saved.workspaces_ )
        pages_.append( new CWorkspacePage( Window, Stack, hc::workspace::AtStartup( Item ), this ) );
}

void CWorkspaceList::Capture( Session& Into ) const
{
    Into.workspaces_.clear();
    for( const auto* Page : pages_ ) Into.workspaces_.append( Page->Capture() );
    Into.defaults_ = defaults_;
}

void CWorkspaceList::Protect( QSet<QString> Closed, int Skipped )
{
    closed_ = std::move( Closed );
    skipped_ = Skipped;
}

QList<CWorkspacePage*> CWorkspaceList::LivePages() const
{
    auto Result = pages_;
    for( const auto& Item : removed_ ) Result.append( Item.page_ );
    return Result;
}

CWorkspaceManager* CWorkspaceList::Showing( const CWorkspacePage* Page ) const
{
    for( const auto& View : views_ ) if( View && Page && View->Current() == Page ) return View;
    return nullptr;
}

int CWorkspaceList::IndexOf( const QString& Id ) const
{
    for( int Index = 0; Index < pages_.size(); ++Index ) if( pages_[Index]->Id() == Id ) return Index;
    return -1;
}

QSet<QString> CWorkspaceList::TabIds() const
{
    QStringList Result;
    for( const auto* Page : pages_ ) Result += Page->TabIds();
    for( const auto& Item : removed_ ) Result += Item.page_->TabIds();
    return closed_ + QSet<QString>( Result.begin(), Result.end() );
}

CWorkspacePage* CWorkspaceList::Owner( const QWidget* Any ) const
{
    for( auto* Page : pages_ ) if( Any && Page->Tree() && ( Page->Tree() == Any || Page->Tree()->isAncestorOf( Any ) ) ) return Page;
    return nullptr;
}

CWorkspacePage* CWorkspaceList::Add( QMainWindow* Window, QStackedWidget* Stack, Workspace Value, int At, int Leaving )
{
    if( Room() + Leaving <= 0 || Value.panels_.isEmpty() ) return nullptr;
    if( Value.id_.isEmpty() || Find( Value.id_ ) ) Value.id_ = CWorkspaceManager::NewId();
    auto* Page = new CWorkspacePage( Window, Stack, Value, this );
    pages_.insert( At < 0 || At > pages_.size() ? pages_.size() : At, Page );
    emit changed();
    return Page;
}

Workspace CWorkspaceList::Copy( const QString& Id, const QString& Name ) const
{
    const auto* Page = Find( Id );
    if( !Page ) return {};
    auto Result = Page->Capture();
    Result.id_ = CWorkspaceManager::NewId();
    Result.name_ = FreeName( Name.isEmpty() ? Result.name_ : Name );
    Result.startup_ = hc::workspace::Startup::Last;
    Result.fixed_.clear();
    QHash<QString, QString> Ids, Tabs;
    auto& Settings = hc::settings::AppSettings();
    const auto Before = Settings.Read( hc::settings::Section::Columns ).toObject();
    auto Columns = Before;
    for( auto& Panel : Result.panels_ )
    {
        const auto New = CWorkspaceManager::NewId();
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
            const auto Old = std::exchange( Tab.id_, CWorkspaceManager::NewId() );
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
    if( const auto Layout = CWorkspaceManager::Renamed( Result.layout_, Ids, Panels ) ) Result.layout_ = *Layout;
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

void CWorkspaceList::SetLook( const QString& Id, const QString& Name, const QString& Icon )
{
    auto* Page = Find( Id );
    if( !Page || ( Page->Name() == Name && Page->Icon() == Icon ) ) return;
    Page->SetLook( Name, Icon );
    emit changed();
}

void CWorkspaceList::Reorder( const QStringList& Ids )
{
    QList<CWorkspacePage*> Next;
    for( const auto& Id : Ids ) if( auto* Page = Find( Id ); Page && !Next.contains( Page ) ) Next.append( Page );
    // 목록에 없는 것은 잃지 않고 뒤에 둔다.
    for( auto* Page : std::as_const( pages_ ) ) if( !Next.contains( Page ) ) Next.append( Page );
    if( Next == pages_ ) return;
    pages_ = Next;
    emit changed();
}

bool CWorkspaceList::Remove( const QString& Id )
{
    const int At = IndexOf( Id );
    if( At < 0 || Count() < 2 ) return false;
    if( auto* View = Showing( pages_[At] ) )
    {
        auto* Next = View->Previous();
        if( !Next || Showing( Next ) )
            for( int Step = 1; Step < Count(); ++Step )
                if( auto* Other = pages_[( At + Step ) % Count()]; !Showing( Other ) ) { Next = Other; break; }
        if( !Next || Showing( Next ) || !View->Switch( Next->Id() ) ) return false;
    }
    // Switch의 leaving · switched 수신자가 동기적으로 순서를 바꿀 수 있다.
    const int Now = IndexOf( Id );
    if( Now < 0 || Count() < 2 || Showing( pages_[Now] ) ) return false;
    removed_.append( { pages_.takeAt( Now ), Now } );
    for( const auto& View : views_ ) if( View && View->previous_ == Id ) View->previous_.clear();
    emit changed();
    return true;
}

bool CWorkspaceList::Restore( const QString& Id )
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

QString CWorkspaceList::Discard( const QString& Id, const hc::ui::UnsavedItems& Approved, QDeadlineTimer Until )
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
    CmpPanel::DiscardDocuments( Page->Attached(), Page, Approved );
    delete Page;
    return {};
}

QList<hc::workspace::TabState> CWorkspaceList::RemovedTabs( const QString& Id ) const
{
    for( const auto& Item : removed_ ) if( Item.page_->Id() == Id ) return CWorkspaceManager::ClosedTabs( Item.page_->Capture().panels_ );
    return {};
}

void CWorkspaceList::SetPictures( bool On )
{
    pictures_ = On;
    if( !On ) for( auto* Page : std::as_const( pages_ ) ) Page->ClearPicture();
}

void CWorkspaceList::SetSleep( int Minutes )
{
    sleepMinutes_ = Minutes;
    if( Minutes > 0 ) sleep_.start();
    else sleep_.stop();
}

void CWorkspaceList::RestIdle()
{
    QElapsedTimer Now;
    Now.start();
    for( auto* Page : std::as_const( pages_ ) )
        if( !Showing( Page ) && Page->IsOpened() && !Page->IsResting() && Page->hiddenAt_ && sleepMinutes_ > 0
            && Now.msecsSinceReference() - Page->hiddenAt_ >= qint64( sleepMinutes_ ) * 60 * 1000 )
        {
            QString Busy;
            for( const auto& View : views_ )
                if( View && View->busyPanel_ && !( Busy = View->busyPanel_( Page ) ).isEmpty() ) break;
            Page->Rest( Busy );
        }
}

QString CWorkspaceList::FreeName( const QString& Wanted ) const
{
    const auto Used = [this]( const QString& Name ) {
        return std::ranges::any_of( pages_, [&]( const auto* Page ) { return Page->Name().compare( Name, Qt::CaseInsensitive ) == 0; } );
    };
    if( !Used( Wanted ) ) return Wanted;
    for( int Number = 2;; ++Number )
        if( const auto Name = QStringLiteral( "%1 %2" ).arg( Wanted ).arg( Number ); !Used( Name ) ) return Name;
}
