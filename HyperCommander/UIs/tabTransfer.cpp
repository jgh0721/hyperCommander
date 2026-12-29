#include "stdafx.h"
#include "tabTransfer.hpp"

/// 모듈

/// UIs
#include "appWindows.hpp"
#include "cmpPanel.hpp"
#include "cmpPanelGit.hpp"
#include "panelSet.hpp"
#include "panelTree.hpp"
#include "workspaceManager.hpp"
#include "workspacePage.hpp"
#include "Components/terminalPage.hpp"
#include "Components/documentPage.hpp"
#include "Components/cmpEnvironmentView.hpp"
#include "Components/cmpRegistryView.hpp"
#include "Components/cmpSystemView.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QPointer>
#include <QSignalBlocker>
#include <QUuid>

namespace
{
using namespace hc::ui::workspace;

CmpPanel* Find( CPanelSet* Set, const QString& Id )
{
    if( Set ) for( auto* Panel : Set->Panels() ) if( Panel->Id() == Id ) return Panel;
    return nullptr;
}

bool SharesList( CmpPanel* From, CmpPanel* To )
{
    if( From->window() == To->window() ) return true;
    const auto Owner = []( CmpPanel* Panel ) -> CWorkspaceManager* {
        auto* Set = CPanelSet::Owner( Panel );
        auto* Page = Set ? qobject_cast<CWorkspacePage*>( Set->parent() ) : nullptr;
        auto* Manager = Page ? Page->Manager() : nullptr;
        return Manager && Manager->Find( Page->Id() ) == Page ? Manager : nullptr;
    };
    auto* Source = Owner( From );
    auto* Target = Owner( To );
    return Source && Target && Source->List() == Target->List();
}

bool CloseEmpty( CPanelSet* Set )
{
    if( !Set || Set->Count() < 3 ) return false;
    const auto General = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject();
    return MoveRules::Last( Set->Count(), 1, true, hc::workspace::ReadSettings( General ) ) == EmptyPanel::Close;
}
}

// 패널에서 떼어 낸 탭 하나.
struct CTabTransfer::Page
{
    int index_;
    CmpPanel::TySpTabState state_;
    QWidget* widget_;
    QString text_, tip_, toolFrom_;
};

bool CTabTransfer::place( CmpPanel* Owner, const Page& Item, int At )
{
    auto* Tabs = Owner->ui.tabWidget;
    Owner->vecTabStates.insert( At, Item.state_ );
    Owner->renumberTabs();
    const int Inserted = Tabs->insertTab( At, Item.widget_, Item.text_ );
    Tabs->setTabToolTip( Inserted, Item.tip_ );
    // 탭 밑에 가려진 보기도 새 스택의 자식이어야 옛 패널을 닫아도 살아남는다.
    for( auto* View : { Item.state_->View, Item.state_->SystemView, Item.state_->QuickView } )
        if( View && View != Item.widget_ ) View->setParent( Item.widget_->parentWidget() );
    return Inserted == At;
}

CTabTransfer::Tab CTabTransfer::folder( CmpPanel* From, int Index )
{
    // 새 탭에 검색 · 선택 · 이동 기록 · 잠금이나 도구의 세션을 물려주지 않는다.
    const auto Original = From->CopyAsFolder( Index );
    Tab Result;
    Result.id_ = QUuid::createUuid().toString( QUuid::WithoutBraces );
    Result.location_ = Original.location_;
    Result.provider_ = Original.provider_;
    Result.nativeRoot_ = Original.nativeRoot_;
    Result.name_ = Original.name_;
    Result.color_ = Original.color_;
    QJsonArray Sorts;
    for( const auto& Item : Original.view_.value( "columnOrderV2" ).toArray() )
    {
        auto Column = Item.toObject();
        Column.remove( "position" );
        Sorts.append( Column );
    }
    if( !Sorts.isEmpty() ) Result.view_.insert( "columnOrderV2", Sorts );
    return Result;
}

bool CTabTransfer::CanCopy( CmpPanel* From, int Index )
{
    if( !From || Index < 0 || Index >= From->TabCount() ) return false;
    const auto Info = From->DescribeTab( Index );
    return !Info.preview_ && ( !Info.tool_ || From->Terminal( Index )
        || hc::workspace::TerminalOf( From->vecTabStates.at( Index )->workspace_ ) );
}

QString CTabTransfer::Copy( CmpPanel* From, CmpPanel* To, int Index, int At )
{
    if( !From || !To || !SharesList( From, To ) || From->IsTemporary() || To->IsTemporary()
        || Index < 0 || Index >= From->TabCount() || At < -1 || At > To->TabCount() )
        return tr( "보낼 탭이나 받을 자리가 바뀌었습니다." );
    if( const auto Why = MoveRules::Capacity( To->TabCount(), 1 ); !Why.isEmpty() ) return Why;
    if( const auto* Document = From->Document( Index ) ) return Document->CopyProblem();
    if( !CanCopy( From, Index ) ) return tr( "폴더와 터미널 탭만 복사할 수 있습니다." );
    const auto State = From->vecTabStates.at( Index );
    if( State->tool_ )
    {
        // 새 셸은 같은 연결과 폴더에서 시작한다. 원래 셸의 입력과 출력은 넘기지 않는다.
        const auto* Page = From->Terminal( Index );
        const auto& Tab = State->workspace_;
        auto* Added = To->OpenTerminal( Page ? Page->Folder() : Tab.location_ );
        if( !Added ) return tr( "같은 연결에 새 터미널을 열지 못했습니다." );
        const int IndexOfShell = To->ToolTab( Added );
        To->moveTab( IndexOfShell, At < 0 ? To->TabCount() - 1 : At );
        To->RenameTab( To->ToolTab( Added ), Tab.name_, Tab.color_ );
    }
    else if( To->InsertTab( folder( From, Index ), At, true ) < 0 ) return tr( "탭을 복사하지 못했습니다." );
    if( From != To )
    {
        emit From->sig_NotifyPanelActivated();
        From->SetFocusView( From->CurrentTabIndex() );
    }
    return {};
}

QString CTabTransfer::Move( CmpPanel* From, CmpPanel* To, int Index, int At, bool KeepPanel )
{
    if( !From || !To || Index < 0 || Index >= From->TabCount() || At < -1 || At > To->TabCount() )
        return tr( "보낼 탭이나 받을 자리가 바뀌었습니다." );
    if( From == To )
    {
        // 끼워 넣을 곳은 빼기 전의 탭 순서다.
        if( At >= 0 )
        {
            From->moveTab( Index, At > Index ? At - 1 : At );
            From->syncPanelChrome();
            emit From->sigViewSettingsChanged();
        }
        return {};
    }
    const bool Close = !KeepPanel && From->TabCount() == 1 && CloseEmpty( CPanelSet::Owner( From ) );
    return movePages( From, To, { From->TabIds().at( Index ) }, At, 0, Close );
}

QString CTabTransfer::Merge( CmpPanel* From, CmpPanel* To, const QStringList& Ids )
{
    if( !From || !To || From == To || From->TabIds() != Ids ) return tr( "옮길 탭 목록이 바뀌었습니다." );
    return movePages( From, To, Ids, -1, From->CurrentTabIndex(), true );
}

QString CTabTransfer::MoveAll( const QList<std::pair<CmpPanel*, CmpPanel*>>& Moves, bool Try )
{
    struct Step
    {
        CmpPanel *from_, *to_;
        QStringList left_, right_;
        int front_;
        QPointer<CmpPanel> source_;
        QList<Page> pages_;
    };
    QList<Step> Done;
    // 되돌리기까지 실패하면 탭이 든 패널을 잃는다. 떼어 낸 탭을 처음 자리에 그대로 끼운다.
    const auto GiveBack = []( const Step& Each ) {
        auto *From = Each.from_, *To = Each.to_;
        const auto Seeds = From->TabIds();
        const auto Shown = To->TabIds().value( To->CurrentTabIndex() );
        {
            QSignalBlocker FromTabs( From->ui.tabWidget ), ToTabs( To->ui.tabWidget ), Source( From ), Target( To );
            for( auto Item : Each.pages_ )
            {
                const int At = int( To->vecTabStates.indexOf( Item.state_ ) );
                if( At < 0 ) continue;
                Item.widget_ = To->ui.tabWidget->widget( At );
                To->ui.tabWidget->removeTab( At );
                To->vecTabStates.removeAt( At );
                To->renumberTabs();
                place( From, Item, qMin( Item.index_, From->TabCount() ) );
            }
            From->ui.tabWidget->setCurrentIndex( Each.front_ );
            To->ui.tabWidget->setCurrentIndex( qMax( 0, To->FindTab( Shown ) ) );
        }
        // 자리를 채운 빈 탭은 원래 탭이 돌아온 뒤에 뺀다.
        if( From->TabCount() > Seeds.size() ) for( const auto& Id : Seeds ) removeSeed( From, Id );
        for( const auto& Item : Each.pages_ )
        {
            Item.state_->toolFrom_ = Item.toolFrom_;
            if( const int At = int( From->vecTabStates.indexOf( Item.state_ ) ); At >= 0 ) bind( To, From, At );
        }
        if( auto* Set = CPanelSet::Owner( From ) ) Set->Quick().source_ = Each.source_;
        for( auto* Panel : { To, From } )
        {
            Panel->on_tabWidget_currentChanged( Panel->ui.tabWidget->currentIndex() );
            emit Panel->sigViewSettingsChanged();
        }
        if( From->isVisible() ) From->SetFocusView( From->CurrentTabIndex() );
        From->recent_ = Each.left_;
        To->recent_ = Each.right_;
    };
    QString Why;
    for( const auto& [From, To] : Moves )
    {
        if( !From || !To || From == To ) { Why = tr( "보낼 탭이나 받을 패널이 닫혔습니다." ); break; }
        const auto* Set = CPanelSet::Owner( From );
        Step Each{ From, To, From->recent_, To->recent_, From->CurrentTabIndex(), Set ? Set->Quick().source_ : nullptr, {} };
        for( int I = 0; I < From->TabCount(); ++I )
        {
            const auto& State = From->vecTabStates.at( I );
            Each.pages_.append( { I, State, nullptr, From->ui.tabWidget->tabText( I ), From->ui.tabWidget->tabToolTip( I ), State->toolFrom_ } );
        }
        Why = movePages( From, To, From->TabIds(), -1, -1, false );
        if( !Why.isEmpty() ) break;
        // 받는 패널에서 쓰던 순서가 먼저다. 옮겨 온 탭은 그 뒤에 원래 순서로 붙는다.
        To->recent_ = Each.right_ + Each.left_;
        Done.append( Each );
    }
    if( Why.isEmpty() && !Try ) return {};
    // 뒤에 옮긴 것이 앞에서 받은 탭을 품고 있을 수 있으므로 거꾸로 되돌린다.
    while( !Done.isEmpty() ) GiveBack( Done.takeLast() );
    return Why;
}

void CTabTransfer::bind( CmpPanel* From, CmpPanel* To, int Index )
{
    const auto State = To->vecTabStates.at( Index );
    // 목록 · 모델 사이의 연결과 도구 자체의 세션은 유지한다. 패널이 받는 신호만 다시 잇는다.
    if( State->Model ) State->Model->disconnect( From );
    for( auto* View : { State->View, State->SystemView, State->QuickView } )
        if( View ) View->disconnect( From );
    if( State->View )
    {
        static_cast<CGridView*>( State->View )->SetPanelActive( To->activePanel_ );
        To->bindTabViews( State );
    }
    if( To->TagEditor( Index ) ) To->bindTagView( State );
    else if( auto* Page = State->SystemView )
    {
        To->bindSystemView( Page );
        if( auto* View = qobject_cast<CSystemView*>( Page ) ) View->SetPanelActive( To->activePanel_ );
        if( auto* View = qobject_cast<CEnvironmentView*>( Page ) ) View->SetPanelActive( To->activePanel_ );
        if( auto* View = qobject_cast<CRegistryView*>( Page ) ) View->SetPanelActive( To->activePanel_ );
    }
    if( auto* Page = State->QuickView )
    {
        QObject::connect( Page, &CViewT::sig_NotifyViewActivated, To, &CmpPanel::sig_NotifyPanelActivated );
        if( auto* Quick = qobject_cast<CQuickView*>( Page ) )
            QObject::connect( Quick, &CQuickView::Changed, To, &CmpPanel::syncPanelChrome );
        if( auto* Terminal = To->Terminal( Index ) ) To->bindTerminal( Terminal );
        if( auto* Document = To->Document( Index ) ) To->bindDocument( Document );
        if( auto* Set = CPanelSet::Owner( To ) ) Set->QuickMoved( Page, From, To );
    }
}

QString CTabTransfer::movePages( CmpPanel* From, CmpPanel* To, const QStringList& Ids, int At, int Show, bool Close )
{
    // To가 비어 있으면 Store가 만들어 둔 저장 사본으로 넘긴다.
    auto* Set = CPanelSet::Owner( From );
    if( Ids.isEmpty() || From->IsTemporary() || ( To && ( To->IsTemporary() || !SharesList( From, To ) ) ) )
        return tr( "같은 워크스페이스 목록의 일반 패널 사이에서만 옮길 수 있습니다." );
    const auto Problem = [&]() -> QString {
        if( Close && ( !Set || Set->Count() < 2 || From->TabIds() != Ids ) ) return tr( "마지막 패널은 닫을 수 없습니다." );
        if( !To ) return {};
        if( const auto Why = MoveRules::Capacity( To->TabCount(), int( Ids.size() ) ); !Why.isEmpty() ) return Why;
        return At < -1 || At > To->TabCount() ? tr( "놓을 자리가 바뀌었습니다." ) : QString{};
    };
    if( const auto Why = Problem(); !Why.isEmpty() ) return Why;
    auto* Into = To ? CPanelSet::Owner( To ) : nullptr;
    const bool Leaves = Show >= 0 && Set && Set != Into && Set->Quick().source_ == From && Set->Quick().view_
        && Ids.contains( From->TabIds().value( From->CurrentTabIndex() ) );
    if( Close || Leaves )
    {
        // 다른 집합으로 가는 앞 탭은 원래 집합의 미리 보기가 따라갈 수 없다.
        // 탭을 떼기 전에 답을 받고, 기다리는 동안 패널이나 탭이 바뀌었으면 멈춘다.
        const QPointer<CmpPanel> Source = From, Target = To;
        const QPointer<CPanelSet> Origin = Set, Destination = Into;
        const auto Front = From->TabIds().value( From->CurrentTabIndex() );
        const auto Before = To ? To->TabIds() : QStringList{};
        const auto Same = [&] {
            return Source && Origin && CPanelSet::Owner( Source ) == Origin
                && Source->TabIds().value( Source->CurrentTabIndex() ) == Front
                && ( !To || ( Target && Destination && CPanelSet::Owner( Target ) == Destination
                              && Target->TabIds() == Before && SharesList( Source, Target ) ) );
        };
        const auto Quick = Set->Quick();
        bool Accepted = false;
        if( Close ) Accepted = Set->CloseFollowers( From );
        else if( Quick.panel_ )
        {
            int Index = 0;
            while( Index < Quick.panel_->TabCount() && Quick.panel_->GetFocusView( Index ) != Quick.view_ ) ++Index;
            if( Index == Quick.panel_->TabCount() ) return tr( "옮길 탭 목록이 바뀌었습니다." );
#ifdef QT_TESTLIB_LIB
            if( askPreviewForTest_ ) Accepted = askPreviewForTest_();
            else
#endif
                Accepted = Quick.panel_->CloseCover( Index );
        }
        if( !Accepted ) return tr( "저장하지 않은 내용이 있어 배치를 바꾸지 않았습니다." );
        if( !Same() ) return tr( "옮길 탭 목록이 바뀌었습니다." );
        if( !Close && Set->Quick().view_ == Quick.view_ ) Set->Quick() = {};
        if( const auto Why = Problem(); !Why.isEmpty() ) return Why;
    }
    if( To && At == -1 ) At = To->TabCount();
    auto* Left = From->ui.tabWidget;
    auto* Right = To ? To->ui.tabWidget : nullptr;
    QList<Page> Pages;
    int Last = -1;
    for( const auto& Id : Ids )
    {
        const int I = From->FindTab( Id );
        if( I <= Last || ( To && To->FindTab( Id ) >= 0 ) || !Left->widget( I ) ) return tr( "옮길 탭 목록이 바뀌었습니다." );
        Last = I;
        const auto State = From->vecTabStates.at( I );
        if( From->DescribeTab( I ).preview_ && ( Close || !To || Set != CPanelSet::Owner( To ) ) )
            return MoveRules::Blocked( true, false, false );
        Pages.append( { I, State, Left->widget( I ), Left->tabText( I ), Left->tabToolTip( I ), State->toolFrom_ } );
    }
    const int Front = Left->currentIndex();
    const int Other = Right ? Right->currentIndex() : -1;
    const auto FrontId = From->TabIds().value( Front );
    const bool MovingFront = Ids.contains( FrontId );
    const auto ReturnTo = To ? To->TabIds().value( Other ) : QString{};
    const bool NeedsBlank = !Close && Ids.size() == From->TabCount();
    Tab Blank;
    if( NeedsBlank )
    {
        Blank = folder( From, Front );
        Blank.name_.clear();
        Blank.color_ = 0;
    }
    {
        QSignalBlocker SourceTabs( Left ), Source( From );
        QSignalBlocker TargetTabs( Right ), Target( To );
        int Count = 0;
        const auto Undo = [&] {
            // 1개 이상을 넘긴 뒤의 실패도 원래 순서, 양쪽의 현재 탭과 부모를 모두 되돌린다.
            for( int I = 0; I < Count; ++I )
            {
                const auto& Item = Pages.at( I );
                if( Right )
                {
                    Right->removeTab( Right->indexOf( Item.widget_ ) );
                    To->vecTabStates.removeOne( Item.state_ );
                    To->renumberTabs();
                }
                place( From, Item, Item.index_ );
            }
            Left->setCurrentIndex( Front );
            if( Right ) Right->setCurrentIndex( Other );
        };
        for( const auto& Item : std::as_const( Pages ) )
        {
            const int I = Item.index_ - Count;
            Left->removeTab( I );
            From->vecTabStates.removeAt( I );
            From->renumberTabs();
            const bool Inserted = !To || place( To, Item, At + Count );
            ++Count;
#ifdef QT_TESTLIB_LIB
            if( failAfterForTest_ == Count ) { Undo(); return tr( "시험용 탭 이동 중단" ); }
#endif
            if( !Inserted ) { Undo(); return tr( "탭을 끼워 넣지 못했습니다." ); }
        }
        if( MovingFront && Left->count() ) Left->setCurrentIndex( From->tabAfterClose( Front ) );
        if( Right && Show >= 0 ) Right->setCurrentIndex( At + Show );
        if( Close && !Set->Close( From ) ) { Undo(); return tr( "패널을 닫지 않아 탭을 원래 자리로 돌려놓았습니다." ); }
    }

    // 여럿을 옮길 때( Show 가 -1 )는 뒤의 것이 실패해 되돌아올 수 있다. 따라가던 화면은 다 옮긴 뒤에 CPanelSet 이 닫는다.
    if( MovingFront && Show >= 0 && From->Git() ) From->Git()->TabLeaving( FrontId );
    if( MovingFront && Show >= 0 && Set && Set->Quick().source_ == From && Set->Quick().view_ )
    {
        auto& Quick = Set->Quick();
        if( To && CPanelSet::Owner( To ) == Set && Quick.panel_ != To ) Quick.source_ = To;
        else if( Quick.panel_ )
        {
            for( int I = 0; I < Quick.panel_->TabCount(); ++I )
                if( Quick.panel_->GetFocusView( I ) == Quick.view_ && Quick.panel_->CloseQuickView( I ) ) { Quick = {}; break; }
        }
    }
    for( const auto& Item : std::as_const( Pages ) )
    {
        const auto& State = Item.state_;
        From->recent_.removeAll( State->workspace_.id_ );
        if( To )
        {
            if( State->tool_ && !Ids.contains( State->toolFrom_ ) ) State->toolFrom_ = ReturnTo;
            bind( From, To, State->Index );
        }
        else
        {
            if( State->Model ) State->Model->disconnect( From );
            Item.widget_->disconnect( From );
            Item.widget_->deleteLater();
        }
    }
    if( !Close )
    {
        From->ClearLockNotice();
        if( NeedsBlank ) From->InsertTab( Blank, 0, true );
        else From->on_tabWidget_currentChanged( Left->currentIndex() );
        emit From->sigViewSettingsChanged();
    }
    if( To )
    {
        To->on_tabWidget_currentChanged( Right->currentIndex() );
        emit To->sigViewSettingsChanged();
        if( To->isVisible() ) To->SetFocusView( To->CurrentTabIndex() );
        else if( !Close ) From->SetFocusView( From->CurrentTabIndex() );
    }
    return {};
}

void CTabTransfer::removeSeed( CmpPanel* To, const QString& Id )
{
    // Split이 열어 준 첫 폴더는 사용자가 닫은 탭이 아니다.
    const int Index = To->FindTab( Id );
    if( Index < 0 ) return;
    auto* Tabs = To->ui.tabWidget;
    QSignalBlocker Block( Tabs );
    auto* Page = Tabs->widget( Index );
    const auto State = To->vecTabStates.takeAt( Index );
    if( State->Model ) State->Model->disconnect( To );
    Page->disconnect( To );
    Tabs->removeTab( Index );
    Page->deleteLater();
    To->recent_.removeAll( Id );
    To->renumberTabs();
    if( To->TabCount() ) To->syncPanelChrome();
}

QString CTabTransfer::Dispatch( CWorkspaceManager* Manager, const Plan& Request )
{
    if( !Request.Allowed() ) return Request.problem_;
    auto Work = Request;
    auto& Route = Work.route_;
    const QPointer<CWorkspacePage> Source = Manager ? Manager->Find( Route.workspace_ ) : nullptr;
    if( !Source || !Source->IsOpened() ) return tr( "보낼 워크스페이스가 닫혔습니다." );
    if( Route.intoWorkspace_ == Route.workspace_ ) return Apply( Source->Panels(), Source->Panels(), Work );

    const QPointer<CWorkspaceManager> Guard = Manager;
    const QString Previous = Manager->Current()->Id();
    const bool New = Route.newWorkspace_;
    if( New )
    {
        auto Blank = CWorkspaceManager::Blank( Manager->FreeName( tr( "새 워크스페이스" ) ), {}, hc::workspace::PanelLayout::Preset::One );
        Route.intoPanel_ = Blank.activePanel_;
        auto* Added = Manager->Add( std::move( Blank ) );
        if( !Added ) return tr( "워크스페이스는 32개까지 만들 수 있습니다." );
        Route.intoWorkspace_ = Added->Id();
        Route.newWorkspace_ = false;
    }
    const QPointer<CWorkspacePage> Page = Manager->Find( Route.intoWorkspace_ );
    if( !Page ) return tr( "받을 워크스페이스가 닫혔습니다." );

    // 열지 않은 곳에 폴더만 보내면 화면을 만들지 않는다. 도구와 '따라가기'는 먼저 창에 연결한다.
    hc::workspace::Workspace Saved;
    Panel* Sleeping = nullptr;
    if( !Page->IsOpened() )
    {
        Saved = Page->Capture();
        for( auto& Each : Saved.panels_ ) if( Each.id_ == Route.intoPanel_ ) Sleeping = &Each;
    }
    QString Seed;
    const bool Follow = Route.mode_ == SendMode::Follow;
    const auto Why = SendTo( Source->Panels(), Sleeping, Work, [&]() -> CPanelSet* {
        if( !Page ) return nullptr;
        // 이미 보이는 창은 전송이 성공하기 전까지 앞으로 가져오지 않는다.
        auto* Owner = Page->Manager();
        if( ( !Page->IsOpened() || ( Follow && ( !Owner || Owner->Current() != Page ) ) )
            && !Manager->Switch( Route.intoWorkspace_ ) ) return nullptr;
        if( !Page || !Page->IsOpened() ) return nullptr;
        if( New ) if( auto* Target = Page->Panel( Route.intoPanel_ ) ) Seed = Target->TabIds().value( 0 );
        return Page->Panels();
    } );
    if( Why.isEmpty() && Page )
    {
        if( !Page->IsOpened() ) Page->Prepare( Saved );
        else if( auto* Target = Page->Panel( Route.intoPanel_ ) )
        {
            if( !Seed.isEmpty() ) removeSeed( Target, Seed );
            if( Follow )
            {
                const QPointer<CmpPanel> Received = Target;
                if( auto* App = CAppWindows::Existing() )
                    if( auto* Window = App->Showing( Page->Id() ) ) App->ShowMain( {}, Window );
                if( Page && Received && Page->Panel( Route.intoPanel_ ) == Received )
                    emit Page->Panels()->focusRequested( Received );
            }
        }
    }
    if( !Guard ) return Why;
    if( ( !Follow || !Why.isEmpty() ) && Manager->Current() == Page ) Manager->Switch( Previous );
    if( New && !Why.isEmpty() && Manager->Remove( Route.intoWorkspace_ ) ) Manager->Discard( Route.intoWorkspace_ );
    return Why;
}

QString CTabTransfer::Apply( CPanelSet* Source, CPanelSet* Destination, const Plan& Request )
{
    if( !Request.Allowed() ) return Request.problem_;
    const auto& Route = Request.route_;
    const QPointer<CmpPanel> From = Find( Source, Route.panel_ );
    auto* To = Find( Destination, Route.intoPanel_ );
    const int Index = From ? From->FindTab( Route.tab_ ) : -1;
    if( !To || Index < 0 || !SharesList( From, To ) ) return tr( "보낼 탭이나 받을 패널이 닫혔습니다." );
    const auto Info = From->DescribeTab( Index );
    const bool Duplicate = Route.mode_ == SendMode::Copy;
    if( Info.preview_ ) return MoveRules::Blocked( true, false, false );
    if( Duplicate && From->Document( Index ) ) return From->Document( Index )->CopyProblem();
    if( Duplicate && !CanCopy( From, Index ) ) return tr( "폴더와 터미널 탭만 복사할 수 있습니다." );
    const QPointer<CmpPanel> Before = Destination->Active();
    QString Seed;
    if( Route.split_ )
    {
        if( const auto Why = Destination->SplitProblem( To, *Route.split_ ); !Why.isEmpty() ) return Why;
        To = Destination->Split( To, *Route.split_ );
        if( !To ) return tr( "패널을 나누지 못했습니다." );
        Seed = To->TabIds().value( 0 );
    }
    const auto Current = From && Source->IndexOf( From ) >= 0 ? From->FindTab( Route.tab_ ) : -1;
    const QPointer<CPanelSet> Receiving = Destination;
    const QPointer<CmpPanel> Kept = To;
    const auto Why = Duplicate ? Copy( From, To, Current, Route.insertion_ ) : Move( From, To, Current, Route.insertion_ );
    if( !Kept || !Receiving || CPanelSet::Owner( Kept ) != Receiving ) return Why;
    if( !Seed.isEmpty() ) removeSeed( To, Seed );
    if( !Why.isEmpty() && Route.split_ )
    {
        Destination->Close( To );
        if( Before && Destination->IndexOf( Before ) >= 0 )
        {
            Destination->SetActive( Before );
            emit Destination->focusRequested( Before );
        }
    }
    return Why;
}

bool CTabTransfer::NeedsPage( CmpPanel* From, int Index, const Plan& Request )
{
    if( !From || Index < 0 || Index >= From->TabCount() || Request.route_.split_ || Request.route_.mode_ == SendMode::Follow )
        return true;
    const auto State = From->vecTabStates.at( Index );
    // 실행 중인 세션, 저장 전 편집기, 검색 결과 등은 직렬화한 폴더 정보로 바꾸지 않는다.
    return State->tool_ || State->QuickView || State->SystemView || State->searchOrigin_
        || !From->pendingSystemKind( Index ).isEmpty() || hc::workspace::TerminalOf( State->workspace_ )
        || !hc::workspace::ViewerSessionOf( State->workspace_ ).isEmpty();
}

QString CTabTransfer::SendTo( CPanelSet* Source, Panel* Sleeping, const Plan& Request, const Open& EnsurePage )
{
    if( !Request.Allowed() ) return Request.problem_;
    const auto& Route = Request.route_;
    auto* From = Find( Source, Route.panel_ );
    const int Index = From ? From->FindTab( Route.tab_ ) : -1;
    if( Index < 0 ) return tr( "보낼 탭이 닫혔습니다." );
    if( Sleeping && !NeedsPage( From, Index, Request ) ) return Store( Source, *Sleeping, Request );
    const QPointer<CPanelSet> Guard = Source;
    auto* Destination = EnsurePage ? EnsurePage() : nullptr;
    if( !Destination || !Guard ) return tr( "받는 워크스페이스를 열지 못했습니다." );
    return Apply( Guard, Destination, Request );
}

QString CTabTransfer::Store( CPanelSet* Source, Panel& Destination, const Plan& Request )
{
    if( !Request.Allowed() ) return Request.problem_;
    const auto& Route = Request.route_;
    auto* From = Find( Source, Route.panel_ );
    const int Index = From ? From->FindTab( Route.tab_ ) : -1;
    if( Index < 0 || Destination.id_.isEmpty() || Destination.id_ != Route.intoPanel_ )
        return tr( "보낼 탭이나 받을 패널이 닫혔습니다." );
    if( NeedsPage( From, Index, Request ) ) return tr( "받는 워크스페이스를 먼저 여세요." );
    if( const auto Why = MoveRules::Capacity( int( Destination.tabs_.size() ), 1 ); !Why.isEmpty() ) return Why;
    if( Route.insertion_ < -1 || Route.insertion_ > Destination.tabs_.size() ) return tr( "놓을 자리가 바뀌었습니다." );
    const int At = Route.insertion_ < 0 ? int( Destination.tabs_.size() ) : Route.insertion_;
    const bool Duplicate = Route.mode_ == SendMode::Copy;
    auto Tab = Duplicate ? folder( From, Index ) : From->CaptureWorkspace( Index ).tabs_.value( 0 );
    if( Tab.id_.isEmpty() || ( !Duplicate && Tab.id_ != Route.tab_ ) ) return tr( "탭의 위치를 저장하지 못했습니다." );
    for( const auto& Item : std::as_const( Destination.tabs_ ) )
        if( Item.id_ == Tab.id_ ) return tr( "받는 패널에 이미 있는 탭입니다." );
    auto Staged = Destination.tabs_;
    Staged.insert( At, std::move( Tab ) );
    if( !Duplicate )
    {
        const bool Close = From->TabCount() == 1 && CloseEmpty( Source );
        if( const auto Why = movePages( From, nullptr, { Route.tab_ }, -1, 0, Close ); !Why.isEmpty() ) return Why;
    }
    Destination.tabs_ = std::move( Staged );
    Destination.active_ = At;
    return {};
}
