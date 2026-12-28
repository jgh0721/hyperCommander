#include "stdafx.h"
#include "panelCommands.hpp"

/// 모듈

/// UIs
#include "cmpPanel.hpp"
#include "panelTree.hpp"
#include "tabTransfer.hpp"
#include "soloMode.hpp"
#include "Components/terminalPage.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/PanelTabStrip.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTimer>

namespace PanelsUi = hc::ui::workspace;
using PanelsUi::MoveRules;
using PanelsUi::SendMode;
using hc::workspace::PanelLayout;

namespace
{
using Edge = hc::workspace::Edge;
using Command = PanelsUi::CPanelMenu::Command;

const QHash<QString, Edge> Directions{
    { "hc.panel.focusLeft", Edge::Left }, { "hc.panel.focusRight", Edge::Right },
    { "hc.panel.focusUp", Edge::Top }, { "hc.panel.focusDown", Edge::Bottom }
};
const QHash<Command, QString> Commands{
    { Command::Rename, "hc.panel.rename" }, { Command::Pin, "hc.panel.pinTarget" },
    { Command::SplitRight, "hc.panel.splitRight" }, { Command::SplitDown, "hc.panel.splitDown" },
    { Command::Equalize, "hc.panel.equalize" }, { Command::Close, "hc.panel.close" },
    { Command::Detach, "hc.panel.toWorkspace" }
};

QString Key( const CPanelCommands::Hooks& Actions, const QString& Id, const QString& Fallback )
{
    return Actions.key_ ? Actions.key_( Id ) : Fallback;
}
}

CPanelCommands::CPanelCommands( CPanelSet* Set, CSoloMode* Solo, Hooks Actions )
    : QObject( Set ), set_( Set ), solo_( Solo )
{
    SetHooks( std::move( Actions ) );
    connect( Set, &CPanelSet::panelAdded, this, &CPanelCommands::attach );
    connect( Set, &CPanelSet::panelRemoving, this, [this]( CmpPanel* Panel ) { heads_.remove( Panel ); } );
    connect( Set, &CPanelSet::panelsChanged, this, &CPanelCommands::refresh );
    connect( Set, &CPanelSet::activeChanged, this, &CPanelCommands::refresh );
    connect( Set, &CPanelSet::targetChanged, this, &CPanelCommands::refresh );
    connect( Set->Tree(), &CPanelTree::layoutChanged, this, &CPanelCommands::changed );
    Set->Tree()->installEventFilter( this );
    for( auto* Panel : Set->Panels() ) attach( Panel );
    refresh();
}

void CPanelCommands::SetHooks( Hooks Actions )
{
    Q_ASSERT( set_ && !Actions.workspace_.isEmpty() );
    if( !Actions.merge_ ) Actions.merge_ = &CTabTransfer::Merge;
    if( !Actions.transfer_ )
    {
        Actions.transfer_ = [this]( const Plan& Request ) {
            if( Request.route_.intoWorkspace_ != actions_.workspace_ ) return tr( "받는 워크스페이스를 먼저 여세요." );
            return CTabTransfer::Apply( set_, set_, Request );
        };
        if( !Actions.newProblem_ ) Actions.newProblem_ = [] { return tr( "새 워크스페이스를 만들 수 없습니다." ); };
    }
    actions_ = std::move( Actions );
    emit changed();
}

void CPanelCommands::attach( CmpPanel* Panel )
{
    if( Panel->IsTemporary() || heads_.value( Panel ) ) return;
    auto* Head = PanelsUi::CPanelHead::Attach( Panel->TabStrip() );
    if( !Head ) return;
    heads_[Panel] = Head;
    connect( Panel, &CmpPanel::sigContentChanged, this, &CPanelCommands::changed );
    const QPointer<CmpPanel> Owner = Panel;
    connect( Head, &PanelsUi::CPanelHead::renameRequested, this, [this, Owner]( const QString& Name ) {
        if( Owner && set_->IndexOf( Owner ) >= 0 ) set_->Rename( Owner, Name );
    } );
    connect( Head, &PanelsUi::CPanelHead::menuRequested, this, [this, Owner]( QPoint At ) {
        if( Owner ) Menu( Owner, At );
    } );
}

void CPanelCommands::refresh()
{
    const auto* Target = set_->Target();
    for( auto* Panel : set_->Panels() )
        if( auto Head = heads_.value( Panel ) ) Head->SetPanel( Panel->Name(), set_->Count(), Target == Panel, set_->Pinned() == Panel );
    emit changed();
}

CmpPanel* CPanelCommands::find( const QString& Id ) const
{
    for( auto* Panel : set_->Panels() ) if( Panel->Id() == Id ) return Panel;
    return nullptr;
}

CmpPanel* CPanelCommands::neighbor( const CmpPanel* Panel, Edge Where ) const
{
    auto* Tree = set_->Tree();
    return find( Tree->Layout().Neighbor( Panel->Id(), Where, Tree->rect() ) );
}

bool CPanelCommands::eventFilter( QObject* Object, QEvent* Event )
{
    if( Event->type() == QEvent::Resize && Object == set_->Tree() ) emit changed();
    return QObject::eventFilter( Object, Event );
}

QString CPanelCommands::splitProblem( CmpPanel* Panel, Edge Where ) const
{
    if( const auto Why = set_->SplitProblem( Panel, Where ); !Why.isEmpty() ) return Why;
    // 가로로 나눌 때도 높이를 지켜야 한다. 끌기에서 보이는 가장자리와 같은 조건이다.
    const auto* Tree = set_->Tree();
    const auto Placed = Tree->Layout().Arrange( Tree->rect(), Tree->HandleWidth(), [Tree]( const QString& Id ) { return Tree->MinimumOf( Id ); } );
    const auto Area = Placed.panels_.value( Panel->Id() );
    if( !Placed.fits_ || Area.height() < PanelLayout::SplitHeight || Area.width() < PanelLayout::SplitWidth )
        return tr( "나눈 뒤 너비가 %1, 높이가 %2 이상이어야 합니다." ).arg( PanelLayout::SplitWidth ).arg( PanelLayout::SplitHeight );
    return {};
}

CPanelCommands::State CPanelCommands::Query( const QString& Id, CmpPanel* Panel ) const
{
    if( !Commands.values().contains( Id ) && !Directions.contains( Id ) && Id != "hc.panel.layout" && Id != "hc.tab.sendTo" ) return {};
    if( !Panel ) Panel = set_->Active();
    State Value{ true };
    if( set_->IndexOf( Panel ) < 0 ) Value.problem_ = tr( "목록 패널을 먼저 고르세요." );
    else if( Id == "hc.panel.splitRight" || Id == "hc.panel.splitDown" )
        Value.problem_ = splitProblem( Panel, Id.endsWith( "Right" ) ? Edge::Right : Edge::Bottom );
    else if( Directions.contains( Id ) )
    {
        if( !neighbor( Panel, Directions.value( Id ) ) ) Value.problem_ = tr( "그쪽에 패널이 없습니다." );
    }
    else if( Id == "hc.tab.sendTo" )
    {
        const auto Tab = Panel->DescribeTab( Panel->CurrentTabIndex() );
        if( Tab.id_.isEmpty() || !actions_.transfer_ ) Value.problem_ = tr( "탭을 옮길 수 없습니다." );
        else Value.problem_ = MoveRules::Blocked( Tab.preview_, false, false );
    }
    else if( Id == "hc.panel.rename" )
    {
        if( !heads_.value( Panel ) ) Value.problem_ = tr( "패널 이름을 편집할 수 없습니다." );
    }
    else if( Id != "hc.panel.layout" )
    {
        Value.checked_ = Id == "hc.panel.pinTarget" && set_->Pinned() == Panel;
        if( set_->Count() == 1 ) Value.problem_ = tr( "패널이 하나뿐입니다." );
        else if( Id == "hc.panel.toWorkspace" )
        {
            if( actions_.newProblem_ ) Value.problem_ = actions_.newProblem_();
            if( Value.problem_.isEmpty() && !actions_.detach_ ) Value.problem_ = tr( "새 워크스페이스를 만들 수 없습니다." );
        }
    }
    return Value;
}

bool CPanelCommands::result( const QString& Error )
{
    if( Error.isEmpty() ) return true;
    emit notice( Error );
    return false;
}

void CPanelCommands::blocked( CmpPanel* Panel, Edge Where, const QString& Why )
{
    if( notice_ ) notice_->close();
    const auto Other = Where == Edge::Right ? Edge::Bottom : Edge::Right;
    auto* Tree = set_->Tree();
    auto* Box = new PanelsUi::CSplitNotice( Where, Why, splitProblem( Panel, Other ).isEmpty(), Tree );
    notice_ = Box;
    Box->setAttribute( Qt::WA_DeleteOnClose );
    Box->resize( qMin( 700, Tree->width() ), Box->sizeHint().height() );
    if( Box->hasHeightForWidth() ) Box->resize( Box->width(), Box->heightForWidth( Box->width() ) );
    Box->move( ( Tree->width() - Box->width() ) / 2, 8 );
    connect( Box, &PanelsUi::CSplitNotice::splitRequested, this, [this, Box, From = QPointer<CmpPanel>( Panel )]( Edge Side ) {
        Box->close();
        if( From && set_->IndexOf( From ) >= 0 ) Execute( Side == Edge::Right ? "hc.panel.splitRight" : "hc.panel.splitDown", From );
    } );
    Box->show();
    Box->raise();
    QTimer::singleShot( 8000, Box, &QWidget::close );
}

bool CPanelCommands::Execute( const QString& Id, CmpPanel* Panel )
{
    if( !Panel ) Panel = set_->Active();
    const auto Value = Query( Id, Panel );
    if( !Value.known_ ) return false;
    const bool Split = Id == "hc.panel.splitRight" || Id == "hc.panel.splitDown";
    const auto Side = Id == "hc.panel.splitRight" ? Edge::Right : Edge::Bottom;
    if( !Value.Enabled() )
    {
        if( Split && set_->IndexOf( Panel ) >= 0 ) blocked( Panel, Side, Value.problem_ );
        return result( Value.problem_ );
    }
    if( Split ) return set_->Split( Panel, Side ) != nullptr;
    if( Id == "hc.panel.close" ) return closePanel( Panel );
    if( Id == "hc.panel.toWorkspace" )
    {
        const QPointer<CPanelCommands> Self = this;
        const auto Detach = actions_.detach_;
        const auto Error = Detach( Panel );
        return Self ? result( Error ) : Error.isEmpty();
    }
    if( Id == "hc.tab.sendTo" ) Choose( Panel, Panel->CurrentTabIndex() );
    else if( Id == "hc.panel.layout" ) Menu( Panel, Panel->mapToGlobal( QPoint( 0, Panel->TabStrip()->height() ) ), true );
    else if( Id == "hc.panel.rename" ) heads_.value( Panel )->BeginRename();
    else if( Id == "hc.panel.pinTarget" ) set_->Pin( Value.checked_ ? nullptr : Panel );
    else if( Id == "hc.panel.equalize" ) set_->Equalize();
    else if( auto* Next = neighbor( Panel, Directions.value( Id ) ) )
    {
        set_->SetActive( Next );
        emit set_->focusRequested( Next );
    }
    return true;
}

QString CPanelCommands::LayoutProblem( Preset Kind ) const
{
    const int Wanted = PanelLayout::PresetCount( Kind );
    if( Wanted <= 0 ) return tr( "배치를 선택하세요." );
    if( const auto Why = set_->ArrangeProblem( Kind ); !Why.isEmpty() ) return Why;
    if( Wanted > 1 )
    {
        QStringList Ids;
        for( int I = 0; I < Wanted; ++I ) Ids.append( QString::number( I ) );
        auto* Tree = set_->Tree();
        const auto Minimum = PanelLayout::Make( Kind, Ids ).MinimumSize( Tree->HandleWidth(), []( const QString& ) {
            return QSize( PanelLayout::SplitWidth, PanelLayout::SplitHeight );
        } );
        if( Tree->width() < Minimum.width() || Tree->height() < Minimum.height() )
            return tr( "창을 %1 × %2 이상으로 키우세요." ).arg( Minimum.width() ).arg( Minimum.height() );
    }
    return {};
}

bool CPanelCommands::Arrange( Preset Kind )
{
    if( !result( LayoutProblem( Kind ) ) ) return false;
    return set_->Arrange( Kind ) || result( tr( "탭을 모두 옮길 수 없어 배치를 바꾸지 못했습니다." ) );
}

void CPanelCommands::Menu( CmpPanel* Panel, QPoint At, bool LayoutOnly )
{
    if( set_->IndexOf( Panel ) < 0 ) return;
    PanelsUi::PanelMenuState State;
    State.count_ = set_->Count();
    State.solo_ = solo_ && solo_->Active();
    State.pinned_ = set_->Pinned() == Panel;
    State.soloKey_ = Key( actions_, "hc.panel.toggleSolo", "F11" );
    State.swapKey_ = Key( actions_, "hc.panel.swapPosition", "Ctrl+Alt+/" );
    State.newProblem_ = Query( "hc.panel.toWorkspace", Panel ).problem_;
    State.rightProblem_ = Query( "hc.panel.splitRight", Panel ).problem_;
    State.downProblem_ = Query( "hc.panel.splitDown", Panel ).problem_;
    if( solo_ && !solo_->CanExchange() ) State.exchangeProblem_ = tr( "모든 패널을 보이게 한 뒤 자리를 바꾸세요." );
    State.preset_ = set_->Tree()->Layout().Matches();
    for( const auto Kind : { Preset::One, Preset::SideBySide, Preset::NarrowWide, Preset::Stacked, Preset::OneAndTwo, Preset::Four } )
        State.disabled_.insert( Kind, LayoutProblem( Kind ) );

    const QPointer<CmpPanel> Owner = Panel;
    PanelsUi::CPanelMenu Popup( State );
    connect( &Popup, &PanelsUi::CPanelMenu::requested, this, [this, Owner]( Command Which ) {
        if( !Owner || set_->IndexOf( Owner ) < 0 ) return;
        if( Which == Command::Solo )
        {
            if( !solo_ ) return;
            if( solo_->Active() ) solo_->ShowBoth(); else solo_->ShowOnly( Owner );
        }
        else if( Which == Command::Exchange )
        {
            if( !solo_ || solo_->CanExchange() ) set_->Exchange( Owner, set_->Target( Owner ) );
        }
        else Execute( Commands.value( Which ), Owner );
    } );
    connect( &Popup, &PanelsUi::CPanelMenu::layoutRequested, this, [this]( Preset Kind ) { Arrange( Kind ); } );
    if( LayoutOnly ) Popup.Layouts()->exec( At ); else Popup.exec( At );
}

int CPanelCommands::shells( CmpPanel* Panel ) const
{
    int Count = 0;
    for( int I = 0; I < Panel->TabCount(); ++I )
        if( const auto* Page = Panel->Terminal( I ); Page && ( Page->CurrentState() == CTerminalPage::State::Open
            || Page->CurrentState() == CTerminalPage::State::Opening ) ) ++Count;
    return Count;
}

QString CPanelCommands::mergeProblem( CmpPanel* Panel, CmpPanel* To ) const
{
    if( !To ) return tr( "받을 패널이 없습니다." );
    if( auto Why = MoveRules::Capacity( To->TabCount(), Panel->TabCount() ); !Why.isEmpty() ) return Why;
    for( int I = 0; I < Panel->TabCount(); ++I )
    {
        if( Panel->DescribeTab( I ).preview_ ) return MoveRules::Blocked( true, false, false );
        if( actions_.moveProblem_ )
            if( auto Why = actions_.moveProblem_( Panel, I ); !Why.isEmpty() ) return Why;
    }
    return actions_.merge_ ? QString{} : tr( "이 패널의 탭을 한꺼번에 옮길 수 없습니다." );
}

bool CPanelCommands::closePanel( CmpPanel* Panel )
{
    const QPointer<CmpPanel> From = Panel, To = set_->Target( Panel );
    const auto Tabs = Panel->TabIds();
    const auto Shells = shells( Panel );
    if( Tabs.size() > 1 || Shells > 0 )
    {
        QString Workspace;
        for( const auto& Value : entries() ) if( Value.id_ == actions_.workspace_ ) Workspace = Value.name_;
        PanelsUi::CPanelCloseDialog Dialog( Workspace, set_->DisplayName( Panel ), int( Tabs.size() ), set_->DisplayName( To ),
            nullptr, mergeProblem( Panel, To ), Shells );
        const QPointer<CPanelCommands> Self = this;
        if( Dialog.exec() != QDialog::Accepted || !Self ) return false;
        // 대화상자가 떠 있는 동안 닫힌 패널이나 새로 열린 셸에는 앞서 받은 동의를 적용하지 않는다.
        if( !From || set_->IndexOf( From ) < 0 || From->TabIds() != Tabs || shells( From ) > Shells )
            return result( tr( "패널의 내용이 바뀌었습니다. 다시 확인하세요." ) );
        if( Dialog.MoveTabs() )
        {
            if( !To || set_->IndexOf( To ) < 0 ) return result( tr( "받을 패널이 닫혔습니다." ) );
            if( !result( mergeProblem( From, To ) ) ) return false;
            const auto Merge = actions_.merge_;
            const auto Error = Merge( From, To, Tabs );
            if( Self && Error.isEmpty() ) emit transferred();
            return Self ? result( Error ) : Error.isEmpty();
        }
    }
    // Close → RequestClose가 sigTabClosed를 한 번씩 보내고 CTabManager가 최근 목록에 넣는다.
    return set_->Close( From );
}

QList<CPanelCommands::Entry> CPanelCommands::entries() const
{
    auto Values = actions_.entries_ ? actions_.entries_() : QList<Entry>{};
    auto It = std::find_if( Values.begin(), Values.end(), [this]( const Entry& E ) { return E.id_ == actions_.workspace_; } );
    if( It == Values.end() )
    {
        Entry Local;
        Local.id_ = actions_.workspace_;
        Local.name_ = tr( "이 워크스페이스" );
        Local.current_ = true;
        Values.append( Local );
        It = Values.end() - 1;
    }
    // 다른 작업공간은 저장된 목록을 쓴다. 출발 쪽은 탭의 실제 순서와 소속을 다시 읽는다.
    QSet<QString> Unsaved;
    for( const auto& P : std::as_const( It->panels_ ) )
        for( const auto& T : P.tabs_ ) if( T.unsaved_ ) Unsaved.insert( T.id_ );
    It->panels_.clear();
    auto* Tree = set_->Tree();
    const auto Places = Tree->Layout().Arrange( { 0, 0, 1000, 1000 }, 0, {} );
    for( auto* Panel : set_->Panels() )
    {
        PanelsUi::PanelEntry P;
        P.id_ = Panel->Id();
        P.name_ = set_->DisplayName( Panel );
        const auto Area = Places.panels_.value( P.id_ );
        P.area_ = QRectF( Area.x() / 1000., Area.y() / 1000., Area.width() / 1000., Area.height() / 1000. );
        P.active_ = Panel->CurrentTabIndex();
        P.current_ = Panel == set_->Active();
        P.target_ = Panel == set_->Target();
        P.pinned_ = Panel == set_->Pinned();
        P.full_ = Panel->TabCount() >= Panel->TabLimit();
        for( int I = 0; I < Panel->TabCount(); ++I )
        {
            const auto Tab = Panel->DescribeTab( I );
            P.tabs_.append( PanelsUi::TabEntry{ Tab.id_, Tab.title_, Tab.place_, Tab.icon_, Tab.color_, Tab.tool_, Unsaved.contains( Tab.id_ ) } );
        }
        It->panels_.append( P );
    }
    return Values;
}

CPanelCommands::Options CPanelCommands::Destinations( CmpPanel* Panel, int Index ) const
{
    Options Value;
    if( set_->IndexOf( Panel ) < 0 || Index < 0 || Index >= Panel->TabCount() )
    {
        Value.copyProblem_ = Value.newProblem_ = tr( "보낼 탭이 닫혔습니다." );
        return Value;
    }
    const auto Tab = Panel->DescribeTab( Index );
    Value.workspace_ = actions_.workspace_;
    Value.panel_ = Panel->Id();
    Value.title_ = Tab.title_;
    if( actions_.newProblem_ ) Value.newProblem_ = actions_.newProblem_();
    for( const auto& E : entries() ) if( E.id_ == Value.workspace_ )
        for( const auto& P : E.panels_ ) if( P.id_ == Value.panel_ )
            Value.copyProblem_ = MoveRules::Blocked( Tab.preview_, P.tabs_.value( Index ).unsaved_, true );
    if( Value.copyProblem_.isEmpty() && !CTabTransfer::CanCopy( Panel, Index ) ) Value.copyProblem_ = tr( "폴더와 터미널 탭만 복사할 수 있습니다." );
    return Value;
}

CPanelCommands::Plan CPanelCommands::Check( const Route& Request ) const
{
    auto* From = find( Request.panel_ );
    const int Index = From ? From->FindTab( Request.tab_ ) : -1;
    Plan Value{ Request };
    if( Request.workspace_ != actions_.workspace_ || Index < 0 )
    {
        Value.problem_ = tr( "보낼 탭이 닫혔거나 다른 패널로 옮겨졌습니다." );
        return Value;
    }
    Value = MoveRules::Decide( entries(), Request, From->DescribeTab( Index ).preview_,
        hc::workspace::ReadSettings( hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject() ) );
    if( Value.Allowed() && Request.mode_ == SendMode::Copy && !CTabTransfer::CanCopy( From, Index ) )
        Value.problem_ = tr( "폴더와 터미널 탭만 복사할 수 있습니다." );
    if( Value.Allowed() && actions_.moveProblem_ ) Value.problem_ = actions_.moveProblem_( From, Index );
    if( Value.Allowed() && Request.newWorkspace_ && actions_.newProblem_ ) Value.problem_ = actions_.newProblem_();
    if( Value.Allowed() && Request.split_ && Request.intoWorkspace_ == actions_.workspace_ )
        Value.problem_ = splitProblem( find( Value.route_.intoPanel_ ), *Request.split_ );
    if( Value.Allowed() && !actions_.transfer_ ) Value.problem_ = tr( "탭을 옮길 수 없습니다." );
    return Value;
}

bool CPanelCommands::Send( const Route& Request )
{
    const auto Value = Check( Request );
    if( !result( Value.problem_ ) ) return false;
    const QPointer<CPanelCommands> Self = this;
    const auto Transfer = actions_.transfer_;
    const auto Error = Transfer( Value );
    if( Self && Error.isEmpty() ) emit transferred();
    if( Self ) emit notice( Error.isEmpty() ? Value.message_ : Error );
    return Error.isEmpty();
}

CPanelCommands::Route CPanelCommands::FromDrop( const Options& Source, const QString& Tab, const QString& Workspace,
                                                const PanelsUi::TabDrop& Drop, bool Copy )
{
    if( !Drop.Allowed() ) return {};
    Route Request{ Source.workspace_, Source.panel_, Tab, Workspace, Drop.panel_, Copy ? SendMode::Copy : SendMode::Move };
    if( Drop.kind_ == PanelsUi::TabDrop::Kind::Insert ) Request.insertion_ = Drop.insertion_;
    if( Drop.kind_ == PanelsUi::TabDrop::Kind::Split ) Request.split_ = Drop.edge_;
    return Request;
}

PanelsUi::CTabSendMenu* CPanelCommands::SendMenu( CmpPanel* Panel, int Index, QWidget* Parent )
{
    const auto Source = Destinations( Panel, Index );
    if( Source.panel_.isEmpty() || Panel->DescribeTab( Index ).preview_ ) return nullptr;
    const auto Id = Panel->DescribeTab( Index ).id_;
    auto* Popup = new PanelsUi::CTabSendMenu( entries(), Source, splitProblem( Panel, Edge::Right ),
        splitProblem( Panel, Edge::Bottom ), Parent, Key( actions_, "hc.tab.sendTo", "Ctrl+Alt+Shift+/" ) );
    connect( Popup, &PanelsUi::CTabSendMenu::selected, this, [this, Source, Id]( const QString& W, const QString& P, SendMode Mode ) {
        Send( { Source.workspace_, Source.panel_, Id, W, P, Mode } );
    } );
    connect( Popup, &PanelsUi::CTabSendMenu::splitRequested, this, [this, Source, Id]( Qt::Orientation Axis, SendMode Mode ) {
        Send( { Source.workspace_, Source.panel_, Id, Source.workspace_, Source.panel_, Mode, -1,
                Axis == Qt::Horizontal ? Edge::Right : Edge::Bottom } );
    } );
    connect( Popup, &PanelsUi::CTabSendMenu::newRequested, this, [this, Source, Id]( SendMode Mode ) {
        Send( { Source.workspace_, Source.panel_, Id, {}, {}, Mode, -1, {}, true } );
    } );
    connect( Popup, &PanelsUi::CTabSendMenu::pickerRequested, this, [this, Source, Id]( bool Follow ) {
        if( auto* From = find( Source.panel_ ) ) Choose( From, From->FindTab( Id ), Follow );
    } );
    return Popup;
}

void CPanelCommands::Choose( CmpPanel* Panel, int Index, bool Follow )
{
    const auto Source = Destinations( Panel, Index );
    if( Source.panel_.isEmpty() ) { emit notice( Source.copyProblem_ ); return; }
    const auto Tab = Panel->DescribeTab( Index );
    if( Tab.preview_ ) { emit notice( Source.copyProblem_ ); return; }
    PanelsUi::CTabSendDialog Picker( entries(), Source );
    const auto Mode = [Follow]( SendMode Which ) { return Follow && Which == SendMode::Move ? SendMode::Follow : Which; };
    connect( &Picker, &PanelsUi::CTabSendDialog::selected, this, [this, Source, Id = Tab.id_, Mode]( const QString& W, const QString& P, SendMode Which ) {
        Send( { Source.workspace_, Source.panel_, Id, W, P, Mode( Which ) } );
    } );
    connect( &Picker, &PanelsUi::CTabSendDialog::newRequested, this, [this, Source, Id = Tab.id_, Mode]( SendMode Which ) {
        Send( { Source.workspace_, Source.panel_, Id, {}, {}, Mode( Which ), -1, {}, true } );
    } );
    Picker.exec();
}
