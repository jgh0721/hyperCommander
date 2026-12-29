#include "stdafx.h"
#include "workspaceDrafts.hpp"

/// 모듈

/// UIs
#include "Components/cmpEnvironmentDetailView.hpp"
#include "Components/cmpEnvironmentView.hpp"
#include "Components/cmpRegistryDetailView.hpp"
#include "Components/cmpRegistryView.hpp"
#include "Components/cmpSystemView.hpp"
#include "cmpPanel.hpp"
#include "cmpPanelGit.hpp"
#include "dlgMain.hpp"
#include "panelSet.hpp"
#include "workspaceManager.hpp"
#include "workspacePage.hpp"
#include "workspaceList.hpp"
#include "panelTree.hpp"
#include "workspaceUi.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/qtViewerSurface.hpp"
#include "UniqueLibs/qtWorkspaceState.hpp"
#include "UniqueLibs/tag/tagDetailView.hpp"
#include "UniqueLibs/tag/tagView.hpp"
#include "UniqueLibs/workspace/draftKeeper.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QStatusBar>

#include <algorithm>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY( workspaceDraftLog, "hc.workspace.draft" )

using hc::workspace::Draft;
using hc::workspace::DraftKey;
using hc::workspace::DraftKeeper;

namespace
{
constexpr auto Registry = "registry", Environment = "environment", System = "system", Tag = "tag", Document = "document", Git = "git";

// 상세 화면의 종류와 따라가는 목록.
struct Detail
{
    const char* type_ = nullptr;
    QWidget*    view_ = nullptr;
    QWidget*    source_ = nullptr;
    QJsonObject state_;
    bool        edited_ = false;
};

Detail DetailAt( const CmpPanel* Panel, int Index )
{
    auto* View = Panel->GetFocusView( Index );
    if( auto* It = qobject_cast<CRegistryDetailView*>( View ) ) return { Registry, It, It->Source(), It->CaptureView(), It->CaptureDraft().has_value() };
    if( auto* It = qobject_cast<CEnvironmentDetailView*>( View ) ) return { Environment, It, It->Source(), It->CaptureView(), It->CaptureDraft().has_value() };
    if( auto* It = qobject_cast<CSystemDetailView*>( View ) ) return { System, It, It->Source(), It->CaptureView() };
    if( auto* It = qobject_cast<hc::tag::TagDetailView*>( View ) ) return { Tag, It, It->Source(), It->CaptureView() };
    return {};
}

// 그 탭의 도구 화면. 상세 화면을 옆에 열 수 있는 것만.
QWidget* ToolAt( const CmpPanel* Panel, int Index )
{
    if( Index < 0 || Index >= Panel->TabCount() ) return nullptr;
    if( auto* View = Panel->RegistryView( Index ) ) return View;
    if( auto* View = Panel->EnvironmentView( Index ) ) return View;
    if( auto* View = Panel->SystemView( Index ) ) return View;
    return Panel->TagEditor( Index );
}

const char* TypeOf( const QWidget* Tool )
{
    if( qobject_cast<const CRegistryView*>( Tool ) ) return Registry;
    if( qobject_cast<const CEnvironmentView*>( Tool ) ) return Environment;
    if( qobject_cast<const CSystemView*>( Tool ) ) return System;
    return Tag;
}

Detail DetailFor( const CPanelSet* Set, const QWidget* Tool )
{
    for( const auto* Panel : Set->Shown() )
        for( int Index = 0; Index < Panel->TabCount(); ++Index )
            if( const auto Found = DetailAt( Panel, Index ); Found.view_ && Found.source_ == Tool ) return Found;
    return {};
}

QString TabOf( const QWidget* Tool )
{
    const auto* Set = Tool ? CPanelSet::Owner( Tool ) : nullptr;
    const auto* Panel = Set ? Set->PanelOf( Tool ) : nullptr;
    for( int Index = 0; Panel && Index < Panel->TabCount(); ++Index )
        if( ToolAt( Panel, Index ) == Tool ) return Panel->TabIds().value( Index );
    return {};
}

// 빠른 보기에서 고치던, 뷰어가 다시 열 수 있는 문서. 파일을 고른 목록의 탭에 적는다.
struct OpenDocument
{
    CmpPanel*   source_ = nullptr;
    QString     tab_, session_;
    QJsonObject detail_;
};

std::optional<OpenDocument> DocumentAt( const CPanelSet* Set )
{
    const auto& Quick = Set->Quick();
    const auto Unsaved = Quick.view_ && Quick.source_ ? Quick.view_->Unsaved() : std::nullopt;
    if( !Unsaved ) return {};
    const auto IsFiles = [&Quick]( int Index ) { return !ToolAt( Quick.source_, Index ) && qobject_cast<CGridView*>( Quick.source_->GetFocusView( Index ) ); };
    // 문서를 연 뒤에 목록이 다른 탭으로 바뀌었을 수 있다.
    int At = Quick.source_->CurrentTabIndex();
    for( int Index = 0; !IsFiles( At ); ++Index )
        if( ( At = Index ) >= Quick.source_->TabCount() ) return {};
    OpenDocument Result{ Quick.source_, Quick.source_->TabIds().value( At ), Unsaved->session_ };
    Result.detail_ = { { "type", Document }, { "edited", true }, { "view", QJsonObject{ { "location", hc::workspace::EncodeLocation( Unsaved->at_ ) }, { "session", Unsaved->session_ } } } };
    if( const auto* Panel = Set->PanelOf( Quick.view_ ); Panel && !Panel->IsTemporary() )
        for( int Index = 0; Index < Panel->TabCount(); ++Index )
            if( Panel->GetFocusView( Index ) == Quick.view_ )
            {
                Result.detail_["panel"] = Panel->Id();
                Result.detail_["at"] = Panel->TabIds().value( Index );
            }
    return Result;
}

// 저장한 상세를 다시 열 패널. 그 자리가 지금 다른 것을 보이고 있으면 nullptr 이며, 바뀌면 다시 온다.
CmpPanel* PlaceFor( CPanelSet* Set, const CmpPanel* Panel, const QJsonObject& Saved )
{
    auto* Into = CWorkspaceDrafts::SavedPlace( Set, Panel );
    // 상세가 덮던 탭이 앞에 있을 때만 연다. 그 사이에 사용자가 연 탭을 덮지 않는다.
    const auto At = Saved["at"].toString();
    if( Into && !At.isEmpty() && Into->TabIds().value( Into->CurrentTabIndex() ) != At ) return nullptr;
    if( !Into ) Into = Set->TargetOrTemporary( Panel );
    // 고치던 태그가 있는 화면을 덮으면 그것부터 닫아야 한다.
    return !Into || Into->HasOverlay() || ( Into->TagEditor() && Into->TagEditor()->Dirty() ) ? nullptr : Into;
}

QString Slot( const QString& Tab, const QString& Kind ) { return Kind + QLatin1Char( ':' ) + Tab; }

QJsonObject GeneralSettings() { return hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject(); }
}

CWorkspaceDrafts::CWorkspaceDrafts( QMainUI* Main, CWorkspaceManager* Manager )
    : QObject( Main ), main_( Main ), manager_( Manager ), days_( hc::workspace::ReadSettings( GeneralSettings() ).draftDays_ ), known_( Manager->TabIds() )
{
    const auto Folder = QFileInfo( hc::settings::WorkspaceSettings().FileName() ).absoluteDir();
    keeper_ = new DraftKeeper( Folder.filePath( QStringLiteral( "recovery/workspace-drafts.dat" ) ), days_, this );
    scan_.setSingleShot( true );
    connect( &scan_, &QTimer::timeout, this, &CWorkspaceDrafts::scan );
    // 지운 것과 열 수 없는 것의 신호가 뒤따라오므로 바로 훑지 않는다.
    connect( keeper_, &DraftKeeper::loaded, this, [this] {
        loaded_ = true;
        for( const auto* Page : manager_->Pages() )
            for( const auto& Panel : Page->Capture().panels_ )
                for( const auto& Each : Panel.tabs_ )
                    for( const auto* Kind : { Registry, Environment, Tag } ) restored_ += find( Kind, Page->Id(), Each.id_ ).has_value();
        Queue();
        // 아직 열지 않은 워크스페이스의 표시는 이제 알 수 있다.
        if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->Workspaces() ) Bridge->Workspaces()->Refresh();
    } );
    connect( keeper_, &DraftKeeper::expired, this, [this]( const Draft& Name, int Days ) { expired_[Slot( Name.key_.tab_, Name.key_.kind_ )] = { Name, Days }; } );
    connect( keeper_, &DraftKeeper::unreadable, this, [this]( int Found ) { unreadable_ = Found; } );
    connect( keeper_, &DraftKeeper::failed, this, [this]( const QString& Error ) {
        // 끝낼 때 다시 묻는다. 고칠 때마다 되풀이하지 않는다.
        qCWarning( workspaceDraftLog ) << "Drafts were not kept:" << Error;
        if( !std::exchange( told_, true ) ) main_->statusBar()->showMessage( tr( "고치던 값을 보관하지 못했습니다. HC를 끝낼 때 확인합니다." ), 10000 );
    } );
    connect( manager_->List(), &CWorkspaceList::changed, this, &CWorkspaceDrafts::Queue );
    connect( manager_->List(), &CWorkspaceList::pageRemoving, this, [this]( CWorkspacePage* Page ) {
        if( closing_ ) return;
        // 다른 워크스페이스로 옮긴 탭의 값은 아직 이 워크스페이스의 것으로 적혀 있을 수 있으므로 탭으로 지운다.
        const auto Open = manager_->TabIds();
        for( const auto& Panel : Page->Capture().panels_ ) for( const auto& Each : Panel.tabs_ )
            if( !Open.contains( Each.id_ ) ) keeper_->RemoveTab( Each.id_ );
    } );
    // 문서는 다시 여는 동안 상태가 바뀐다. 열기 전에 센다.
    for( const auto* Page : manager_->Pages() )
        for( const auto& Panel : Page->Capture().panels_ )
            for( const auto& Each : Panel.tabs_ ) restored_ += hc::workspace::HoldsDocument( Each );
    Attach( Main );
    keeper_->Start( known_.values() );
}

void CWorkspaceDrafts::Attach( QMainUI* Main )
{
    if( main_ ) main_->removeEventFilter( this );
    if( manager_ ) disconnect( manager_, &CWorkspaceManager::switched, this, &CWorkspaceDrafts::Queue );
    main_ = Main;
    manager_ = Main->Workspaces();
    main_->installEventFilter( this );
    connect( manager_, &CWorkspaceManager::switched, this, &CWorkspaceDrafts::Queue );
}

void CWorkspaceDrafts::Forget( const QSet<QString>& Tabs )
{
    for( const auto& Tab : Tabs ) keeper_->RemoveTab( Tab );
    known_ = manager_->TabIds();
    keeper_->SetOpenTabs( known_.values() );
}

bool CWorkspaceDrafts::eventFilter( QObject* Object, QEvent* Event )
{
    if( Object == main_ && Event->type() == QEvent::Show && restored_ ) Queue();
    return QObject::eventFilter( Object, Event );
}

void CWorkspaceDrafts::greet()
{
    if( !restored_ || !main_->isVisible() ) return;
    const int Found = std::exchange( restored_, 0 );
    // 설정이나 저장에 문제가 있다는 알림을 덮지 않는다.
    if( auto* Status = main_->statusBar(); Status->currentMessage().isEmpty() )
        Status->showMessage( tr( "지난번 상태로 열었습니다 · 저장하지 않은 변경 %1개" ).arg( Found ), 8000 );
}

void CWorkspaceDrafts::CaptureDetails( const CPanelSet* Set, hc::workspace::Workspace& Into )
{
    const auto Write = [&Into]( const QString& Tab, const QJsonObject& Value ) {
        for( auto& Each : Into.panels_ )
            for( auto& Saved : Each.tabs_ ) if( Saved.id_ == Tab ) hc::workspace::SetDetail( Saved, Value );
    };
    // 태그는 상세가 아니라 목록 쪽에서 고친다. 상세를 닫아 두어도 다시 켤 때 그 화면이 돌아와야 한다.
    for( const auto* Panel : Set->Panels() )
        for( int Index = 0; Index < Panel->TabCount(); ++Index )
            if( const auto* Tags = Panel->TagEditor( Index ); Tags && Tags->CaptureDraft() ) Write( Panel->TabIds().value( Index ), { { "type", Tag }, { "edited", true } } );
    for( const auto* Panel : Set->Shown() )
        for( int Index = 0; Index < Panel->TabCount(); ++Index )
        {
            const auto Found = DetailAt( Panel, Index );
            const auto Tab = Found.source_ ? TabOf( Found.source_ ) : QString{};
            if( Tab.isEmpty() ) continue;
            const auto* Tags = qobject_cast<const hc::tag::TagView*>( Found.source_ );
            Write( Tab, { { "type", Found.type_ }, { "view", Found.state_ }, { "panel", Panel->Id() }, { "at", Panel->TabIds().value( Index ) },
                { "edited", Found.edited_ || ( Tags && Tags->CaptureDraft() ) } } );
        }
    if( const auto Found = DocumentAt( Set ) ) Write( Found->tab_, Found->detail_ );
    // Git 의 차이 화면은 고른 것을 따라가므로 자리만 적는다.
    for( const auto* Panel : Set->Panels() )
        if( auto* Diff = Panel->Git() ? Panel->Git()->Preview() : nullptr )
            if( const auto* Beside = Set->PanelOf( Diff ); Beside && Beside->GetFocusView( Beside->CurrentTabIndex() ) == Diff )
                Write( Panel->TabIds().value( Panel->CurrentTabIndex() ), { { "type", Git }, { "view", QJsonObject{ { "diff", Panel->Git()->DiffKey() } } }, { "panel", Beside->Id() }, { "at", Beside->TabIds().value( Beside->CurrentTabIndex() ) } } );
}

CmpPanel* CWorkspaceDrafts::SavedPlace( const CPanelSet* Set, const CmpPanel* Source )
{
    const auto Saved = Source->SavedDetail( Source->CurrentTabIndex() );
    for( auto* Panel : Set->Panels() )
        if( Panel != Source && Panel->Id() == Saved["panel"].toString() ) return Panel;
    return nullptr;
}

void CWorkspaceDrafts::Queue()
{
    if( !scan_.isActive() ) scan_.start( 0 );
}

void CWorkspaceDrafts::SetDays( int Days )
{
    if( std::exchange( days_, Days ) != Days ) keeper_->SetDays( Days );
}

int CWorkspaceDrafts::Count() const
{
    int Found = std::max( unreadable_, 0 );
    for( const auto* Page : manager_->Pages() )
        for( const auto& Panel : Page->Capture().panels_ )
            for( const auto& Each : Panel.tabs_ )
                for( const auto* Kind : { Registry, Environment, Tag } ) Found += find( Kind, Page->Id(), Each.id_ ).has_value();
    return Found;
}

void CWorkspaceDrafts::Clear()
{
    unreadable_ = 0;
    keeper_->Clear();
}

std::optional<Draft> CWorkspaceDrafts::find( const QString& Kind, const QString& Workspace, const QString& Tab ) const
{
    if( auto Item = keeper_->Get( { Workspace, Tab, Kind } ) ) return Item;
    for( const auto* Page : manager_->Pages() )
        if( auto Item = Page->Id() == Workspace ? std::nullopt : keeper_->Get( { Page->Id(), Tab, Kind } ) ) return Item;
    return {};
}

void CWorkspaceDrafts::scan()
{
    // 뷰어가 문서를 보관하는 중이다. 마치면 창이 닫히거나 다시 온다.
    if( ( closing_ && !main_->isVisible() ) || main_->property( "hc.viewer.closePending" ).toBool() ) return;
    closing_ = false;
    const auto* Page = manager_->Current();
    if( !Page || !Page->IsOpened() ) return;
    auto* Set = Page->Panels();
    for( auto* Panel : Set->Panels() ) restoreDetail( Set, Panel );
    // 고치기 시작하자마자 다른 워크스페이스로 갔을 수 있으므로 숨은 것까지 살핀다.
    for( const auto* Each : manager_->Pages() ) if( Each->IsOpened() ) followDocument( Each->Panels() );
    if( !loaded_ ) return;
    greet();
    // 열어 보지 않고 닫은 탭은 편집 화면이 없어 따로 알리지 않는다. 옮긴 탭과 되돌리기를 기다리는 탭은 남아 있다.
    const auto Open = manager_->TabIds();
    for( const auto& Tab : std::as_const( known_ ) )
        if( !Open.contains( Tab ) && ( find( Registry, {}, Tab ) || find( Environment, {}, Tab ) || find( Tag, {}, Tab ) ) ) keeper_->RemoveTab( Tab );
    known_ = Open;
    keeper_->SetOpenTabs( Open.values() );
    for( const auto* Each : manager_->List()->LivePages() )
    {
        if( !Each->IsOpened() ) continue;
        for( const auto* Panel : Each->Panels()->Shown() )
            for( int Index = 0; Index < Panel->TabCount(); ++Index )
            {
                auto* View = Panel->GetFocusView( Index );
                if( auto* Item = qobject_cast<CRegistryDetailView*>( View ) ) adopt( Item, Registry, Each->Id(), TabOf( Item->Source() ) );
                else if( auto* Item = qobject_cast<CEnvironmentDetailView*>( View ) ) adopt( Item, Environment, Each->Id(), TabOf( Item->Source() ) );
                if( auto* Item = Panel->TagEditor( Index ) ) adopt( Item, Tag, Each->Id(), Panel->TabIds().value( Index ) );
            }
    }
}

void CWorkspaceDrafts::restoreDetail( CPanelSet* Set, CmpPanel* Panel )
{
    const int Index = Panel->CurrentTabIndex();
    const auto Saved = Panel->SavedDetail( Index );
    if( Saved["type"] == QLatin1String( Document ) )
    {
        restoreDocument( Set, Panel, Index, Saved );
        return;
    }
    if( Saved["type"] == QLatin1String( Git ) )
    {
        restoreDiff( Set, Panel, Index, Saved );
        return;
    }
    auto* Tool = Saved.isEmpty() ? nullptr : ToolAt( Panel, Index );
    if( !Tool ) return;
    const auto Type = Saved["type"].toString();
    if( Type != QLatin1String( TypeOf( Tool ) ) )
    {
        Panel->TakeDetail( Index );
        return;
    }
    auto Open = DetailFor( Set, Tool );
    if( !Open.view_ )
    {
        // 태그 화면은 되살아나면서 스스로 상세를 연다. 열리면 다시 온다.
        if( Type == Tag ) return;
        auto* Into = PlaceFor( Set, Panel, Saved );
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        if( !Into || !Bridge ) return;
        const bool Focused = Into == Set->Active() && main_->focusWidget() && Into->isAncestorOf( main_->focusWidget() );
        Set->Quietly( [&] { Bridge->OpenToolDetail( Tool, Into ); } );
        if( Focused ) Into->SetFocusView( Into->CurrentTabIndex() );
        Open = DetailFor( Set, Tool );
        if( !Open.view_ ) return;
    }
    Panel->TakeDetail( Index );
    const auto View = Saved["view"].toObject();
    if( auto* Item = qobject_cast<CRegistryDetailView*>( Open.view_ ) ) Item->RestoreView( View );
    else if( auto* Item = qobject_cast<CEnvironmentDetailView*>( Open.view_ ) ) Item->RestoreView( View );
    else if( auto* Item = qobject_cast<CSystemDetailView*>( Open.view_ ) ) Item->RestoreView( View );
    else if( auto* Item = qobject_cast<hc::tag::TagDetailView*>( Open.view_ ) ) Item->RestoreView( View );
}

void CWorkspaceDrafts::restoreDiff( CPanelSet* Set, CmpPanel* Panel, int Index, const QJsonObject& Saved )
{
    constexpr int Tries = 40, Wait = 500;
    auto* View = Panel->Git();
    const auto Tab = Panel->TabIds().value( Index );
    const auto Wanted = Saved["view"].toObject()["diff"].toString();
    const bool Found = View && !Wanted.isEmpty() && View->DiffKey() == Wanted;
    if( View && !View->Preview() && !Wanted.isEmpty() && !Found && ++waited_[Tab] <= Tries )
    {
        // 저장소를 읽고 고른 것이 돌아올 때까지 둔다. 끝났다고 알리는 신호가 화면마다 다르다.
        QTimer::singleShot( Wait, this, &CWorkspaceDrafts::Queue );
        return;
    }
    // 저장소나 고른 커밋이 없어졌으면 이력만 남기고 알리지 않는다.
    if( Found && !View->Preview() )
    {
        auto* Into = PlaceFor( Set, Panel, Saved );
        if( !Into ) return;
        const bool Focused = Into == Set->Active() && main_->focusWidget() && Into->isAncestorOf( main_->focusWidget() );
        Set->Quietly( [&] { View->ShowPreview( Into ); } );
        if( Focused ) Into->SetFocusView( Into->CurrentTabIndex() );
    }
    waited_.remove( Tab );
    Panel->TakeDetail( Index );
}

void CWorkspaceDrafts::followDocument( CPanelSet* Set )
{
    auto* View = Set->Quick().view_.data();
    if( !View ) return;
    // 고치기 시작하면 세션 id 를 바로 저장한다. 강제로 끝나도 마지막 복구 사본까지 되살린다.
    connect( View, &CQuickView::Changed, this, &CWorkspaceDrafts::changed, Qt::UniqueConnection );
}

void CWorkspaceDrafts::restoreDocument( CPanelSet* Set, CmpPanel* Panel, int Index, const QJsonObject& Saved )
{
    const auto View = Saved["view"].toObject();
    const auto Session = View["session"].toString();
    const auto At = hc::workspace::DecodeLocation( View["location"].toObject() );
    if( !At || Session.isEmpty() )
    {
        Panel->TakeDetail( Index );
        return;
    }
    if( opened_.contains( Session ) || !qobject_cast<CGridView*>( Panel->GetFocusView( Index ) ) ) return;
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    // 이미 연 빠른 보기가 있으면 그 자리에 연다.
    auto* Into = Set->Quick().view_ ? nullptr : PlaceFor( Set, Panel, Saved );
    if( !Bridge || ( !Into && !Set->Quick().view_ ) ) return;
    const bool Focused = Into && Into == Set->Active() && main_->focusWidget() && Into->isAncestorOf( main_->focusWidget() );
    bool Opened = false;
    Set->Quietly( [&] { Opened = Bridge->ResumeDocument( Panel, Into, *At, Session ); } );
    if( !Opened ) return;
    opened_.insert( Session );
    if( Focused ) Into->SetFocusView( Into->CurrentTabIndex() );
    const auto Forget = [this, Set = QPointer<CPanelSet>( Set ), Panel = QPointer<CmpPanel>( Panel ), Tab = Panel->TabIds().value( Index ), Session] {
        const int At = Panel ? Panel->FindTab( Tab ) : -1;
        if( At >= 0 && Panel->SavedDetail( At )["view"].toObject()["session"] == Session ) Panel->TakeDetail( At );
        emit changed();
    };
    auto* Quick = Set->Quick().view_.data();
    connect( Quick, &CQuickView::Resumed, this, [this, Set = QPointer<CPanelSet>( Set ), Session, Name = QString::fromStdString( At->root_ ), Forget]( const QString& Error ) {
        if( !Error.isEmpty() )
        {
            qCWarning( workspaceDraftLog ) << "Document session was not reopened:" << Error;
            main_->statusBar()->showMessage( tr( "고치던 문서를 다시 열지 못했습니다. 다음에 켤 때 다시 엽니다. %1 · %2" ).arg( QDir::toNativeSeparators( Name ), hc::ui::ErrorText( Error ) ), 10000 );
            return;
        }
        // 여기부터는 열린 문서의 상태를 저장한다. 원본에 닿지 못해 사본만 연 것은 사용자가 닫을 때까지 자리를 남긴다.
        const auto Now = Set ? DocumentAt( Set ) : std::nullopt;
        if( Now && Now->session_ == Session ) Forget();
    }, Qt::SingleShotConnection );
    connect( Quick, &CQuickView::Released, this, [this, Forget] {
        if( !closing_ && !main_->property( "hc.viewer.closePending" ).toBool() ) Forget();
    }, Qt::SingleShotConnection );
}

std::function<void()> CWorkspaceDrafts::Place( const QtViewerSurface* Surface )
{
    if( !main_->KeepsSession() ) return {};
    for( const auto* Page : manager_->List()->LivePages() )
    {
        if( !Page->IsOpened() || !Page->Panels()->Quick().view_ || !Page->Panels()->Quick().view_->Shows( Surface ) ) continue;
        const auto Found = DocumentAt( Page->Panels() );
        if( !Found || !comesBack( Page, Found->tab_ ) ) return {};
        return [this, View = Page->Panels()->Quick().view_, Panel = QPointer<CmpPanel>( Found->source_ ), Tab = Found->tab_, Detail = Found->detail_, Session = Found->session_] {
            opened_.remove( Session );
            // 뷰어에서는 이미 닫혔다. 닫기가 그만둬지면 여기에 다시 연다.
            if( View ) View->CloseView();
            if( Panel ) Panel->KeepDetail( Panel->FindTab( Tab ), Detail );
        };
    }
    return {};
}

void CWorkspaceDrafts::Reveal( const QtViewerSurface* Surface )
{
    if( const auto* Page = manager_->Owner( Surface ) ) main_->Windows().Select( Page->Id(), main_ );
}

template <class T> void CWorkspaceDrafts::watch( T* Item )
{
    // 다시 켤 때 탭이 돌아오지 않으면 보관해도 열 곳이 없다. 닫을 때 묻는다.
    if( !main_->KeepsSession() ) return;
    auto& Entry = editors_[Item];
    Entry.watched_ = true;
    keeper_->Watch( Entry.key_, [Item = QPointer<T>( Item )] { return Item ? Item->CaptureDraft() : std::nullopt; }, Item );
}

template <class T> void CWorkspaceDrafts::adopt( T* Item, const QString& Kind, const QString& Workspace, const QString& Tab )
{
    if( Tab.isEmpty() ) return;
    if( const auto Known = editors_.find( Item ); Known != editors_.end() )
    {
        if( Known->key_.workspace_ != Workspace ) keeper_->MoveTab( Tab, Workspace );
        Known->key_.workspace_ = Workspace;
        return;
    }
    const DraftKey Key{ Workspace, Tab, Kind };
    auto Saved = find( Kind, Workspace, Tab );
    if( Saved && Saved->key_.workspace_ != Workspace ) keeper_->MoveTab( Tab, Workspace );
    editors_.insert( Item, { Key, false } );
    connect( Item, &QObject::destroyed, this, [this, Object = static_cast<QObject*>( Item )] { forget( Object ); } );
    connect( Item, &T::draftChanged, this, [this, Item] {
        // 되살리지 못한 보관본은 사용자가 새로 고치기 시작할 때 비로소 바꾼다.
        if( !editors_[Item].watched_ && Item->CaptureDraft() ) watch( Item );
        auto& Entry = editors_[Item];
        if( Entry.watched_ ) keeper_->Changed( Entry.key_.tab_, Entry.key_.kind_ );
        // '정한 탭만' 여는 워크스페이스에서도 이 탭은 지금 모습으로 돌아와야 한다.
        if( const bool Edited = Item->CaptureDraft().has_value(); std::exchange( Entry.edited_, Edited ) != Edited ) emit changed();
    } );
    connect( Item, &T::removeUnreadableRequested, this, &CWorkspaceDrafts::Clear );
    if( Saved && Item->RestoreDraft( *Saved ) )
    {
        keeper_->Touch( Key );
        watch( Item );
    }
    else if( !Saved ) watch( Item );
    // 상세를 연 뒤 훑기 전에 이미 고치기 시작했을 수 있다.
    if( Item->CaptureDraft() )
    {
        keeper_->Changed( Tab, Kind );
        editors_[Item].edited_ = true;
        emit changed();
    }
    if( const auto Gone = expired_.find( Slot( Tab, Kind ) ); Gone != expired_.end() )
    {
        if( !Saved ) Item->ShowExpired( Gone->first, Gone->second );
        expired_.erase( Gone );
    }
    else if( unreadable_ && !Saved ) Item->ShowUnreadable( unreadable_ );
}

void CWorkspaceDrafts::forget( QObject* Item )
{
    const auto Entry = editors_.take( Item );
    // 닫을 때 버리겠다고 답했거나 고친 것이 없던 화면이다.
    if( !closing_ && Entry.watched_ && !manager_->List()->ProtectedTab( Entry.key_.tab_ ) ) keeper_->RemoveTab( Entry.key_.tab_ );
}

bool CWorkspaceDrafts::comesBack( const CWorkspacePage* Page, const QString& Tab ) const
{
    if( !Page->IsFixed() ) return true;
    // 다시 켤 때 정한 탭만 여는 워크스페이스에서는 그 탭만 돌아온다.
    for( const auto& Panel : hc::workspace::AtStartup( Page->Capture() ).panels_ )
        for( const auto& Each : Panel.tabs_ ) if( Each.id_ == Tab ) return true;
    return false;
}

template <class T> bool CWorkspaceDrafts::keeps( const T* Item, const QString& Tab, const QList<DraftKey>& Lost ) const
{
    const auto Entry = editors_.value( const_cast<T*>( Item ) );
    const auto* Page = manager_->Owner( Item );
    return Item->Park() && Page && main_->KeepsSession() && Entry.watched_ && Entry.key_.tab_ == Tab && !Lost.contains( Entry.key_ ) && comesBack( Page, Tab );
}

template <class F> bool CWorkspaceDrafts::each( F Visit ) const
{
    for( const auto* Page : manager_->List()->LivePages() )
    {
        if( !Page->IsOpened() || !Page->Tree() ) continue;
        for( auto* Item : Page->Tree()->findChildren<CRegistryDetailView*>() ) if( !Visit( Item, TabOf( Item->Source() ) ) ) return false;
        for( auto* Item : Page->Tree()->findChildren<CEnvironmentDetailView*>() ) if( !Visit( Item, TabOf( Item->Source() ) ) ) return false;
        for( const auto* Panel : Page->Panels()->Panels() )
            for( int Index = 0; Index < Panel->TabCount(); ++Index )
                if( auto* Item = Panel->TagEditor( Index ); Item && !Visit( Item, Panel->TabIds().value( Index ) ) ) return false;
    }
    return true;
}

QList<CWorkspaceDrafts::LostValue> CWorkspaceDrafts::Losing()
{
    // 방금 연 화면도 보관 대상에 넣는다.
    if( scan_.isActive() )
    {
        scan_.stop();
        scan();
    }
    const auto Lost = keeper_->FlushNow() ? QList<DraftKey>{} : keeper_->Unkept();
    QList<LostValue> Result;
    (void)each( [&]( auto* Item, const QString& Tab ) {
        if( const auto Now = Item->CaptureDraft(); Now && !keeps( Item, Tab, Lost ) )
        {
            const auto Content = CmpPanel::UnsavedOf( *Now, Tab );
            if( !main_->Windows().answeredClose( Content ) ) Result.append( { Item, Now->title_, Content } );
        }
        return true;
    } );
    return Result;
}

void CWorkspaceDrafts::Drop( const QList<LostValue>& Items )
{
    dropped_.clear();
    for( const auto& Item : Items ) dropped_.append( Item.content_ );
}

hc::ui::UnsavedItems CWorkspaceDrafts::Held( const CWorkspacePage* Page, const QStringList& Panels, bool Quitting ) const
{
    // 화면이 열려 있는 것은 그 화면이 안다.
    QSet<QString> Live;
    for( const auto& Entry : editors_ ) Live.insert( Entry.key_.tab_ );
    const auto Now = Page->IsOpened() ? DocumentAt( Page->Panels() ) : std::nullopt;
    hc::ui::UnsavedItems Found;
    for( const auto& Panel : Page->Capture().panels_ )
        for( const auto& Tab : Panel.tabs_ )
        {
            if( !Panels.isEmpty() && !Panels.contains( Panel.id_ ) ) continue;
            const auto* Into = Page->IsOpened() ? Page->Panel( Panel.id_ ) : nullptr;
            const int At = Into ? Into->FindTab( Tab.id_ ) : -1;
            if( Tab.provider_ == "hc.document" )
            {
                // 열린 패널의 문서 탭은 아직 보지 않은 것까지 패널이 센다(CmpPanel::DescribeWork).
                if( !Page->IsOpened() || ( Quitting && Into && !Into->Document( At ) ) ) Found += CmpPanel::UnsavedOf( Tab );
            }
            // 저장할 값에는 지금 빠른 보기에서 고치는 문서도 적힌다. 그것은 화면이 알므로, 열린 패널에서는 탭에 보관해 둔 것만 본다.
            else for( const auto& Item : Into ? Into->KeptOf( At ) : CmpPanel::UnsavedOf( Tab ) ) if( !Now || Item.id_ != Now->session_ ) Found.append( Item );
            if( Live.contains( Tab.id_ ) ) continue;
            for( const auto* Kind : { Registry, Environment, Tag } )
                if( const auto Item = find( Kind, Page->Id(), Tab.id_ ) ) Found.append( CmpPanel::UnsavedOf( *Item, Tab.id_ ) );
        }
    return Found;
}

int CWorkspaceDrafts::TabsOf( const hc::ui::UnsavedItems& Items )
{
    QSet<QString> Tabs;
    for( const auto& Item : Items ) Tabs.insert( Item.tab_ );
    return int( Tabs.size() );
}

QList<CWorkspaceDrafts::KeptItem> CWorkspaceDrafts::Kept( const CWorkspacePage* Page ) const
{
    QList<KeptItem> Result;
    QSet<QString> Live;
    for( const auto& Entry : editors_ ) Live.insert( Entry.key_.tab_ );
    const auto Value = [&]( const QString& Tab ) {
        std::optional<Draft> Item;
        for( const auto* Kind : { Registry, Environment, Tag } ) if( !Item && !Live.contains( Tab ) ) Item = find( Kind, Page->Id(), Tab );
        return Item;
    };
    if( Page->IsOpened() )
    {
        // 표시를 새로 할 때마다 불린다. 열린 화면을 모두 읽지 않고 탭 id 와 적어 둔 문서만 본다. 문서 탭은 패널이 센다.
        // 빠른 보기에서 고치던 문서는 그것이 덮던 탭이 앞에 올 때까지 열리지 않는다. 열어서 고치고 있으면 그 화면이 센다.
        const auto* Quick = Page->Panels()->Quick().view_.data();
        const bool Editing = Quick && Quick->HasChanges();
        for( const auto* Panel : Page->Panels()->Panels() )
        {
            const auto Tabs = Panel->TabIds();
            for( int Index = 0; Index < Tabs.size(); ++Index )
            {
                const auto Item = Value( Tabs[Index] );
                const auto Session = [&] { return Panel->SavedDetail( Index )["view"].toObject()["session"].toString(); };
                if( Item || ( Panel->KeepsDocument( Index ) && !( Editing && opened_.contains( Session() ) ) ) )
                    Result.append( { Panel->Id(), Tabs[Index], Item ? Item->title_ : QString{}, {} } );
            }
        }
        return Result;
    }
    const auto Saved = Page->Capture();
    for( const auto& Panel : Saved.panels_ )
        for( const auto& Tab : Panel.tabs_ )
        {
            const auto Item = Value( Tab.id_ );
            if( !Item && !hc::workspace::HoldsDocument( Tab ) ) continue;
            KeptItem Each{ Panel.id_, Tab.id_, Item ? Item->title_ : QString{}, {} };
            const auto Detail = hc::workspace::DetailOf( Tab );
            const auto Place = std::ranges::find( Saved.panels_, Detail["panel"].toString(), &hc::workspace::Panel::id_ );
            if( Item && Item->key_.kind_ != QLatin1String( Tag ) && Place != Saved.panels_.end() )
            {
                const auto At = std::ranges::find( Place->tabs_, Detail["at"].toString(), &hc::workspace::TabState::id_ );
                Each.at_ = At == Place->tabs_.end() ? Place->tabs_.value( Place->active_ ).id_ : At->id_;
            }
            Result.append( Each );
        }
    return Result;
}

bool CWorkspaceDrafts::ConfirmClose()
{
    QHash<const QObject*, hc::ui::UnsavedItem> Lost;
    for( const auto& Item : Losing() ) Lost.insert( Item.view_, Item.content_ );
    return each( [&]( auto* Item, const QString& ) {
        // 저장이 끝나지 않은 화면은 그 화면이 기다리라고 알린다.
        if( Item->Park() && ( !Lost.contains( Item ) || dropped_.contains( Lost.value( Item ) ) ) ) return true;
        if( const auto* Page = manager_->Owner( Item ) ) main_->Windows().Select( Page->Id(), main_ );
        return Item->RequestClose();
    } );
}

bool CWorkspaceDrafts::FlushNow( QDeadlineTimer Until ) { return keeper_->FlushNow( Until ); }

void CWorkspaceDrafts::Finish()
{
    closing_ = true;
    if( dropped_.isEmpty() ) return;
    for( const auto& Item : std::as_const( dropped_ ) ) if( !manager_->List()->ProtectedTab( Item.tab_ ) ) keeper_->RemoveTab( Item.tab_ );
    dropped_.clear();
    keeper_->FlushNow();
}
