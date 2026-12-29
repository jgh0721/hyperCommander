#include "stdafx.h"
#include "panelSet.hpp"

/// 모듈

/// UIs
#include "cmpPanel.hpp"
#include "dlgMain.hpp"
#include "cmpPanelGit.hpp"
#include "panelTree.hpp"
#include "soloMode.hpp"
#include "tabTransfer.hpp"
#include "Components/cmpEnvironmentDetailView.hpp"
#include "Components/cmpRegistryDetailView.hpp"
#include "Components/cmpView.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/comic/comicDetailView.hpp"
#include "UniqueLibs/comic/comicPanes.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/tag/tagView.hpp"
#include "UniqueLibs/workspace/ui/workspaceConfirm.hpp"

/// 공통 라이브러리
#include "commonLibs/columns/columnProfileStorage.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QDir>
#include <QJsonArray>
#include <QScopeGuard>
#include <QUuid>

#include <ranges>

DECLARE_CMNLIBSV2_NAMESPACE

using hc::workspace::Edge;
using hc::workspace::PanelLayout;

namespace
{
// 만든 순서. 화면 스레드에서만 쓴다.
QList<CPanelSet*>& Sets()
{
    static QList<CPanelSet*> Value;
    return Value;
}

QString NewId() { return QUuid::createUuid().toString( QUuid::WithoutBraces ); }

// 같은 가지의 두 형제면 몫도 맞바꾼다. 너비는 패널을 따라간다.
bool SwapShares( QJsonObject& Branch, const QString& A, const QString& B )
{
    auto Children = Branch["children"].toArray(), Ratio = Branch["ratio"].toArray();
    int  First = -1, Second = -1;
    for( int Index = 0; Index < Children.size(); ++Index )
    {
        auto Child = Children[Index].toObject();
        if( Child["panel"] == A ) First = Index;
        else if( Child["panel"] == B ) Second = Index;
        else if( SwapShares( Child, A, B ) )
        {
            Children[Index] = Child;
            Branch["children"] = Children;
            return true;
        }
    }
    if( First < 0 || Second < 0 ) return false;
    const QJsonValue Share = Ratio[First];
    Ratio[First] = QJsonValue( Ratio[Second] );
    Ratio[Second] = Share;
    Branch["ratio"] = Ratio;
    return true;
}

// 열 너비와 기본 열 세트를 고쳐 저장한다. 실패하면 저장한 값을 그대로 둔다.
template<typename Change> void EditColumns( Change&& Apply )
{
    auto&      Settings = hc::settings::AppSettings();
    const auto Before = Settings.Read( hc::settings::Section::Columns ).toObject();
    const auto After = Apply( Before );
    if( After == Before ) return;
    const auto Previous = Settings.Object();
    if( !Settings.Put( hc::settings::Section::Columns, After ) || !Settings.Commit() ) Settings.Replace( Previous );
}
}

CPanelSet::CPanelSet( CPanelTree* Tree, QObject* Parent ) : QObject( Parent ), tree_( Tree )
{
    Sets().append( this );
    connect( tree_, &CPanelTree::layoutChanged, this, &CPanelSet::notifyTarget );
}

CPanelSet::~CPanelSet() { Sets().removeOne( this ); }

CmpPanel*   CPanelSet::Active() const { return active_; }
CmpPanel*   CPanelSet::Temporary() const { return temporary_; }
CmpPanel*   CPanelSet::Pinned() const { return pinned_; }
CPanelTree* CPanelSet::Tree() const { return tree_; }
bool        CPanelSet::has( const CmpPanel* Panel ) const { return Panel && ( Panel == temporary_ || IndexOf( Panel ) >= 0 ); }

CPanelSet* CPanelSet::Of( const QWidget* Any )
{
    // 대화상자와 팝업은 그것을 연 창에서 찾는다.
    for( const auto* Window = Any ? Any->window() : nullptr; Window; Window = Window->parentWidget() ? Window->parentWidget()->window() : nullptr )
    {
        if( const auto* Main = qobject_cast<const QMainUI*>( Window ) )
            if( auto* Active = Main->Panels(); Active && Sets().contains( Active ) && Active->tree_ && Active->tree_->window() == Window ) return Active;
        CPanelSet* Found = nullptr;
        for( auto* Set : Sets() )
            if( Set->tree_ && Set->tree_->window() == Window && ( !Found || Set->tree_->isVisibleTo( Window ) ) ) Found = Set;
        if( Found ) return Found;
    }
    return nullptr;
}

CPanelSet* CPanelSet::Owner( const QWidget* Any )
{
    for( auto* Widget = Any; Widget; Widget = Widget->parentWidget() )
        if( const auto* Panel = qobject_cast<const CmpPanel*>( Widget ) )
            for( auto* Set : Sets() ) if( Set->has( Panel ) ) return Set;
    return nullptr;
}

QList<CmpPanel*> CPanelSet::All( const QWidget* Any )
{
    const auto* First = Of( Any );
    if( !First ) return {};
    auto Result = First->Shown();
    for( const auto* Set : Sets() ) if( Set != First && Set->tree_ && Set->tree_->window() == First->tree_->window() ) Result += Set->Shown();
    return Result;
}

QList<CPanelSet::Seat> CPanelSet::FirstSeats()
{
    return { { NewId(), {}, QStringLiteral( "cmpLeftPanel" ) }, { NewId(), {}, QStringLiteral( "cmpRightPanel" ) } };
}

CmpPanel* CPanelSet::make( const Seat& Which )
{
    auto* Panel = new CmpPanel( tree_ );
    Panel->SetIdentity( Which.id_, Which.columnKey_ );
    Panel->SetName( Which.name_ );
    tree_->Insert( Which.id_, Panel );
    return Panel;
}

bool CPanelSet::Create( const PanelLayout& Layout, const QList<Seat>& Seats )
{
    const auto Ids = Layout.Ids();
    QSet<QString> Seen;
    for( const auto& Which : Seats ) if( Ids.contains( Which.id_ ) && !tree_->Widget( Which.id_ ) ) Seen.insert( Which.id_ );
    if( Count() > 0 || Ids.isEmpty() || Ids.size() != Seats.size() || Seen.size() != Seats.size() ) return false;
    QList<CmpPanel*> Made;
    for( const auto& Which : Seats ) Made.append( make( Which ) );
    if( !tree_->SetLayout( Layout ) )
    {
        for( auto* Panel : Made ) { tree_->Forget( Panel->Id() ); delete Panel; }
        return false;
    }
    for( auto* Panel : Made ) emit panelAdded( Panel );
    // 처음에는 쓴 기록이 없다. 활성 패널만 정한다.
    SetActive( At( 0 ) );
    emit panelsChanged();
    return true;
}

QList<CmpPanel*> CPanelSet::Panels() const
{
    QList<CmpPanel*> Result;
    if( !tree_ ) return Result;
    for( const auto& Id : tree_->Layout().Ids() )
        if( auto* Panel = qobject_cast<CmpPanel*>( tree_->Widget( Id ) ) ) Result.append( Panel );
    return Result;
}

QList<CmpPanel*> CPanelSet::Shown() const
{
    auto Result = Panels();
    if( temporary_ ) Result.append( temporary_ );
    return Result;
}

int CPanelSet::IndexOf( const CmpPanel* Panel ) const
{
    return Panel ? int( Panels().indexOf( const_cast<CmpPanel*>( Panel ) ) ) : -1;
}

CmpPanel* CPanelSet::PanelOf( const QObject* Inside ) const
{
    for( auto* Object = Inside; Object; Object = Object->parent() )
    {
        if( const auto* Panel = qobject_cast<const CmpPanel*>( Object ) ) return has( Panel ) ? const_cast<CmpPanel*>( Panel ) : nullptr;
        if( Object->isWidgetType() && static_cast<const QWidget*>( Object )->isWindow() ) return nullptr;
    }
    return nullptr;
}

void CPanelSet::SetActive( CmpPanel* Panel )
{
    if( active_ == Panel || !has( Panel ) ) return;
    active_ = Panel;
    if( Panel != temporary_ )
    {
        recent_.removeAll( Panel );
        recent_.prepend( Panel );
    }
    emit activeChanged( Panel );
    notifyTarget();
}

CmpPanel* CPanelSet::Target( const CmpPanel* From ) const
{
    if( !From ) From = active_;
    const auto Listed = Panels();
    const bool Beside = From && From == temporary_;
    if( Listed.isEmpty() || ( Listed.size() < 2 && !Beside ) ) return nullptr;
    // 다른 워크스페이스의 패널에는 여기 대상이 없다. 엉뚱한 폴더로 보내지 않는다.
    if( From && !Beside && !Listed.contains( From ) ) return nullptr;
    const auto Usable = [&]( const CmpPanel* Panel ) { return Panel && Panel != From && Panel != temporary_ && Listed.contains( Panel ); };
    if( Usable( pinned_ ) ) return pinned_;
    for( const auto& Panel : recent_ ) if( Usable( Panel ) ) return Panel;
    // 워크스페이스를 처음 열어 쓴 기록이 없다.
    const QRect Area = tree_->size().isEmpty() ? QRect( 0, 0, 1920, 1000 ) : tree_->rect();
    if( From )
        if( auto* Panel = qobject_cast<CmpPanel*>( tree_->Widget( tree_->Layout().LongestBorder( From->Id(), Area ) ) ); Usable( Panel ) ) return Panel;
    for( auto* Panel : Listed ) if( Usable( Panel ) ) return Panel;
    return nullptr;
}

CmpPanel* CPanelSet::TargetOrTemporary( const CmpPanel* From )
{
    if( auto* Panel = Target( From ) ) return Panel;
    auto* Beside = At( 0 );
    if( !Beside ) return nullptr;
    if( !temporary_ )
    {
        auto* Panel = make( { NewId(), {}, QStringLiteral( "default" ) } );
        Panel->SetTemporary();
        temporary_ = Panel;
        tree_->SetTemporary( Panel->Id(), Beside->Id() );
        emit panelAdded( Panel );
        connect( Panel, &CmpPanel::sigContentChanged, this, &CPanelSet::checkTemporary, Qt::QueuedConnection );
        emit panelsChanged();
    }
    // 부른 쪽이 끝내 아무것도 열지 않았으면 빈 칸을 남기지 않는다.
    QMetaObject::invokeMethod( this, &CPanelSet::checkTemporary, Qt::QueuedConnection );
    return temporary_;
}

void CPanelSet::checkTemporary()
{
    if( temporary_ && !temporary_->HasOverlay() ) drop( temporary_, nullptr );
}

bool CPanelSet::CloseTemporary()
{
    if( !temporary_ ) return true;
    const QPointer<CmpPanel> Panel = temporary_;
    if( !Panel->RequestClose() ) return false;
    if( Panel && Panel == temporary_ ) drop( Panel, nullptr );
    return true;
}

void CPanelSet::Pin( CmpPanel* Panel )
{
    if( pinned_ == Panel || ( Panel && IndexOf( Panel ) < 0 ) ) return;
    pinned_ = Panel;
    notifyTarget();
    emit panelsChanged();
}

QString CPanelSet::DisplayName( const CmpPanel* Panel ) const
{
    if( !Panel || !tree_ ) return {};
    if( !Panel->Name().isEmpty() ) return Panel->Name();
    return tree_->Shown().PlaceName( Panel->Id() );
}

void CPanelSet::Rename( CmpPanel* Panel, const QString& Name )
{
    if( IndexOf( Panel ) < 0 || Panel->Name() == Name.trimmed() ) return;
    Panel->SetName( Name.trimmed() );
    emit panelsChanged();
}

void CPanelSet::notifyTarget()
{
    auto* Now = Target();
    if( lastTarget_ == Now ) return;
    lastTarget_ = Now;
    emit targetChanged();
}

QString CPanelSet::SplitProblem( const CmpPanel* From, Edge Where ) const
{
    if( IndexOf( From ) < 0 ) return tr( "나눌 패널이 없습니다." );
    if( Count() >= PanelLayout::MaxPanels ) return tr( "패널은 여섯 개까지 둘 수 있습니다." );
    const bool Beside = Where == Edge::Left || Where == Edge::Right;
    // 단독 모드에서는 패널이 넓어져 있다. 모두 보일 때의 크기로 잰다.
    const auto Gap = tree_->HandleWidth();
    const auto Area = tree_->Layout().Arrange( tree_->rect(), Gap, [this]( const QString& Id ) { return tree_->MinimumOf( Id ); } ).panels_.value( From->Id() );
    if( Beside && ( Area.width() - Gap ) / 2 < PanelLayout::SplitWidth )
        return tr( "패널 너비는 %1입니다. 나누면 %2보다 좁아집니다." ).arg( Area.width() ).arg( PanelLayout::SplitWidth );
    if( !Beside && ( Area.height() - Gap ) / 2 < PanelLayout::SplitHeight )
        return tr( "패널 높이는 %1입니다. 나누면 %2보다 낮아집니다." ).arg( Area.height() ).arg( PanelLayout::SplitHeight );
    return {};
}

CmpPanel* CPanelSet::makeLike( const QString& Id, const CmpPanel* From )
{
    const Seat Which{ Id, {}, QStringLiteral( "panel-" ) + Id };
    EditColumns( [&]( const QJsonObject& Columns ) { return hc::columns::CopyPane( Columns, From->ColumnKey(), Which.columnKey_ ); } );
    return make( Which );
}

void CPanelSet::openLike( CmpPanel* Panel, const CmpPanel* From )
{
    // 같은 폴더의 새 탭이다. 이름 · 색 · 잠금과 시스템 보기는 원래 탭의 것이다.
    auto Tab = From->CopyAsFolder( From->CurrentTabIndex() );
    if( Tab.id_.isEmpty() ) return;
    Tab.id_ = NewId();
    Tab.name_.clear();
    Tab.color_ = 0;
    Tab.lock_ = {};
    Tab.view_.remove( "system" );
    Panel->RestoreWorkspace( { { Tab }, 0 }, From->WorkspaceDefaults() );
}

CmpPanel* CPanelSet::Split( CmpPanel* From, Edge Where )
{
    const QPointer<CmpPanel> Beside = From;
    // 임시 칸을 닫느라 묻거나 기다리는 동안 배치가 바뀌었을 수 있다.
    if( CmpPanel::Settling() || !SplitProblem( From, Where ).isEmpty() || !CloseTemporary() || !SplitProblem( Beside, Where ).isEmpty() ) return nullptr;
    const auto Id = NewId();
    auto       Layout = tree_->Layout();
    if( !Layout.Split( From->Id(), Where, Id ) ) return nullptr;
    auto* Panel = makeLike( Id, From );
    tree_->SetLayout( Layout );
    emit panelAdded( Panel );
    openLike( Panel, From );
    SetActive( Panel );
    emit panelsChanged();
    emit focusRequested( Panel );
    return Panel;
}

bool CPanelSet::Close( CmpPanel* Panel )
{
    if( Panel && Panel == temporary_ ) return CloseTemporary();
    auto Layout = tree_->Layout();
    if( CmpPanel::Settling() || IndexOf( Panel ) < 0 || !Layout.Remove( Panel->Id() ) ) return false;
    const QPointer<CmpPanel> Kept = Panel;
    if( !CloseFollowers( Panel ) || !Kept || !Panel->RequestClose() || !Kept ) return false;
    // 임시 칸을 닫느라 기다리는 동안 이 패널에 새로 열린 탭은 묻지 않았다.
    const auto Ids = Panel->TabIds();
    if( !CloseTemporary() || !Kept || Panel->TabIds() != Ids ) return false;
    // 묻는 동안 배치가 바뀌었을 수 있다.
    Layout = tree_->Layout();
    if( !Layout.Remove( Panel->Id() ) ) return false;
    drop( Panel, &Layout );
    return true;
}

// Panel 의 목록이나 화면을 따라가던 미리 보기와 상세는 그것과 함께 닫는다. 원본이 먼저 없어지면 고치던 값을 저장할 곳이 없다.
// 저장하지 않은 내용을 남기겠다고 하면 false.
bool CPanelSet::CloseFollowers( const CmpPanel* Panel )
{
    // 하나를 닫으며 기다리는 동안 다음 것의 패널이나 이 집합이 없어질 수 있다.
    const QPointer<CPanelSet> Guard = this;
    QList<std::pair<QPointer<CmpPanel>, QString>> Closing;
    for( const auto& [Beside, Id] : followers( Panel, false ) ) Closing.append( { Beside, Id } );
    for( const auto& [Beside, Id] : std::as_const( Closing ) )
    {
        const int Index = Beside ? Beside->FindTab( Id ) : -1;
        if( Index < 0 ) continue;
        const QPointer<CViewT> View = Beside->GetFocusView( Index );
        if( !Beside->CloseCover( Index ) || !Guard ) return false;
        if( View && quick_.view_ == View ) quick_ = {};
    }
    return true;
}

QList<QPointer<CViewT>> CPanelSet::followerViews( const CmpPanel* Panel, bool Moving ) const
{
    QList<QPointer<CViewT>> Result;
    for( const auto& [Beside, Id] : followers( Panel, Moving ) ) Result.append( Beside->GetFocusView( Beside->FindTab( Id ) ) );
    return Result;
}

void CPanelSet::closeViews( const QList<QPointer<CViewT>>& Views )
{
    for( const auto& View : Views )
    {
        auto* Panel = View ? PanelOf( View ) : nullptr;
        for( int Index = 0; Panel && Index < Panel->TabCount(); ++Index )
        {
            if( Panel->GetFocusView( Index ) != View ) continue;
            const auto Front = Panel->TabIds().value( Panel->CurrentTabIndex() );
            if( quick_.view_ == View ) quick_ = {};
            Panel->CloseQuickView( Index, false );
            if( const int At = Panel->FindTab( Front ); At >= 0 && At != Panel->CurrentTabIndex() ) Panel->ActivateTab( At );
            break;
        }
    }
}

QList<std::pair<CmpPanel*, QString>> CPanelSet::followers( const CmpPanel* Panel, bool Moving ) const
{
    QList<std::pair<CmpPanel*, QString>> Result;
    for( auto* Beside : Shown() )
        if( Beside != Panel || Moving )
            for( int Index = 0; Index < Beside->TabCount(); ++Index )
            {
                const auto* View = Beside->GetFocusView( Index );
                const auto* Source = CSoloMode::DetailSource( View );
                const bool  Follows = View && View == quick_.view_.data() ? quick_.source_ == Panel || Beside == Panel
                    : ( !Moving && Source && Panel->isAncestorOf( Source ) ) || ( View && Panel->Git() && Panel->Git()->Preview() == View );
                if( Follows ) Result.append( { Beside, Beside->TabIds().value( Index ) } );
            }
    return Result;
}

QList<CPanelSet::Doomed> CPanelSet::losing( const QList<CmpPanel*>& Moved, const QList<CmpPanel*>& Shut ) const
{
    QList<Doomed> Result;
    const auto Follow = [&]( const CmpPanel* Panel, bool Moving ) {
        for( const auto& [Beside, Id] : followers( Panel, Moving ) ) Result.append( { Beside, Id, true } );
    };
    for( auto* Panel : Shut )
    {
        for( const auto& Id : Panel->TabIds() ) Result.append( { Panel, Id, false } );
        Follow( Panel, false );
    }
    for( const auto* Panel : Moved ) Follow( Panel, true );
    if( temporary_ ) for( const auto& Id : temporary_->TabIds() ) Result.append( { temporary_, Id, false } );
    return Result;
}

QString CPanelSet::SettleQuick( const hc::ui::UnsavedItems& Approved, QDeadlineTimer Until )
{
    const QPointer<CPanelSet>  Alive = this;
    const QPointer<CQuickView> Quick = quick_.view_;
    if( !Quick || !Quick->NeedsReply() ) return {};
    if( const auto Why = CmpPanel::SettleQuick( Quick, Approved, Until ); !Why.isEmpty() ) return Why;
    // 뷰어에서는 문서가 닫혔다. 이 뒤에 그만두더라도 빈 미리 보기를 남기지 않는다.
    if( Alive && Quick ) Quietly( [&] { closeViews( { Quick.data() } ); } );
    return {};
}

QString CPanelSet::settle( const QList<CmpPanel*>& Moved, const QList<CmpPanel*>& Shut, Answers& Given, const std::function<QString()>& Try )
{
    const QPointer<CQuickView> Quick = quick_.view_;
    if( !Quick || !Quick->NeedsReply() ) return {};
    const auto Closing = losing( Moved, Shut );
    if( std::ranges::none_of( Closing, [&]( const auto& Each ) { return Each.panel_->GetFocusView( Each.panel_->FindTab( Each.tab_ ) ) == Quick; } ) ) return {};
    if( const auto Why = Try(); !Why.isEmpty() ) return Why;
    const QPointer<CPanelSet> Alive = this;
    QList<QPointer<CmpPanel>> Leaving;
    for( auto* Panel : Moved + Shut ) Leaving.append( Panel );
    // 사라질 탭. 답을 받을 빠른 보기는 그동안 닫히므로 넣지 않는다.
    const auto Doom = [&] {
        QList<std::pair<QString, QString>> Result;
        for( const auto& [Panel, Id, Cover] : losing( Moved, Shut ) )
            if( !Cover || !Quick || Panel->GetFocusView( Panel->FindTab( Id ) ) != Quick ) Result.append( { Panel->Id(), Id } );
        return Result;
    };
    const auto Before = Doom();
    const auto Same = [&] { return Alive && std::ranges::all_of( Leaving, [&]( const auto& Panel ) { return Panel && IndexOf( Panel ) >= 0; } ) && Doom() == Before; };
    const auto Changed = tr( "그 사이에 패널이 바뀌어 배치를 바꾸지 않았습니다." );
    if( const auto Why = SettleQuick( Given.approved_ ); !Why.isEmpty() ) return Why;
    if( !Same() ) return Changed;
    // 기다리는 동안 다른 화면에서 고친 것은 사용자가 보지 못했다. 그런 것이 없으면 묻지 않는다.
    if( !confirm( Moved, Shut, Given ) ) return tr( "저장하지 않은 내용이 있어 배치를 바꾸지 않았습니다." );
    return Same() ? QString{} : Changed;
}

namespace
{
// 만화 정보에서 저장하지 않은 것. 버리기로 한 뒤에 더 고쳤는지 이것으로 가린다.
QByteArray ComicEdits( const hc::comic::ComicSession& Session )
{
    QByteArray Result;
    for( const auto& Path : Session.Touched() )
        if( const auto* Item = Session.Item( Path ) )
            Result += Path.toUtf8() + '\n' + Session.Document( Path ) + Item->invalid_.values().join( '\n' ).toUtf8() + ( Item->cover_ ? Item->cover_->bytes_ : QByteArray{} ) + ( Item->replace_ ? "\n1\n" : "\n0\n" );
    return Result;
}
}

bool CPanelSet::confirm( const QList<CmpPanel*>& Moved, const QList<CmpPanel*>& Shut, Answers& Given )
{
    using namespace hc::ui::workspace;
    using hc::comic::ComicBar;
    using hc::comic::ComicDetailView;
    const auto Lost = losing( Moved, Shut );
    // 저장하는 중이면 그 화면이 기다리라고 알린다.
    const auto Saving = []( auto* View ) { return View && !View->Park() && !View->RequestClose(); };
    for( bool Comics = false;; )
    {
        hc::ui::UnsavedItems New;
        QList<RunningItem> Work;
        for( const auto& [Panel, Id, Cover] : Lost )
        {
            const int Index = Panel->FindTab( Id );
            if( Index < 0 ) continue;
            auto* View = Panel->GetFocusView( Index );
            if( Saving( qobject_cast<CRegistryDetailView*>( View ) ) || Saving( qobject_cast<CEnvironmentDetailView*>( View ) ) || Saving( Panel->TagEditor( Index ) ) ) return false;
            // 저장했는지 알리지 않는 플러그인은 그 화면이 묻는다. 고친 것이 없는 문서는 들어갔더라도 묻지 않는다.
            if( auto* Quick = qobject_cast<CQuickView*>( View ); Quick && Quick->AsksItself() )
            {
                if( !Quick->RequestClose() ) return false;
                Given.asked_.append( Quick );
            }
            // 한 탭에 따로 버릴 것이 둘 있으면 어느 것인지 알 수 있게 그 이름으로 적는다.
            const auto Held = Panel->UnsavedOf( Index, Cover );
            for( const auto& Item : Held )
            {
                if( Given.approved_.contains( Item ) || New.contains( Item ) ) continue;
                New.append( Item );
                Work.append( { RunningItem::Kind::Document, Id, QStringLiteral( "document" ), Held.size() == 1 ? Panel->DescribeTab( Index ).title_ : Item.name_,
                    CmpPanel::tr( "저장하지 않은 내용은 닫으면 사라집니다." ) } );
            }
        }
        if( Work.isEmpty() )
        {
            if( Comics ) return true;
            // 만화 정보는 저장까지 할 수 있는 창으로 따로 묻는다. 저장은 곧바로 하므로 맨 뒤에 묻고, 묻는 동안 고친 것이 있는지 한 번 더 본다.
            Comics = true;
            const auto Drop = [&]( const std::shared_ptr<hc::comic::ComicSession>& Session, const QStringList& Books ) {
                if( !Books.isEmpty() ) Given.comics_.append( { Session, Books, ComicEdits( *Session ) } );
            };
            const auto Known = [&]( const std::shared_ptr<hc::comic::ComicSession>& Session ) {
                return std::ranges::any_of( Given.comics_, [&]( const auto& Each ) { return Each.session_ == Session && Each.edits_ == ComicEdits( *Session ); } );
            };
            for( auto* Panel : Moved + Shut )
                if( auto* Bar = qobject_cast<ComicBar*>( Panel->BottomPane() ) )
                {
                    QStringList Books;
                    Bar->Form()->Commit();
                    if( Known( Bar->Session() ) ) continue;
                    if( !hc::comic::LeaveSession( Bar, *Bar->Session(), &Books ) ) return false;
                    Drop( Bar->Session(), Books );
                }
            for( const auto& [Panel, Id, Cover] : Lost )
                if( auto* Comic = qobject_cast<ComicDetailView*>( Panel->GetFocusView( Panel->FindTab( Id ) ) ); Comic && !Known( Comic->Session() ) )
                {
                    QStringList Books;
                    if( !Comic->RequestClose( &Books ) ) return false;
                    Drop( Comic->Session(), Books );
                }
            continue;
        }
        Entry Value;
        Value.name_ = CmpPanel::tr( "패널" );
        for( const auto* Panel : Shut )
        {
            PanelEntry Part;
            Part.tabs_.resize( Panel->TabCount() );
            Value.panels_.append( Part );
        }
        CWorkspaceDeleteDialog Dialog( Value, Work, QApplication::activeModalWidget() ? QApplication::activeModalWidget() : tree_->window() );
        if( Dialog.exec() != QDialog::Accepted ) return false;
        Given.approved_ += New;
    }
}

void CPanelSet::QuickMoved( const CViewT* View, CmpPanel* From, CmpPanel* To )
{
    if( !View || quick_.view_ != View ) return;
    quick_.panel_ = To;
    // 따라가던 목록 쪽으로 옮기면 그 목록을 덮는다. 미리 보기가 있던 쪽의 목록과 짝을 바꾼다.
    if( quick_.source_ == To ) quick_.source_ = From;
}

void CPanelSet::drop( CmpPanel* Panel, const PanelLayout* Next )
{
    if( active_ == Panel )
    {
        auto* Other = Target( Panel );
        SetActive( Other ? Other : At( 0 ) );
    }
    emit panelRemoving( Panel );
    recent_.removeAll( Panel );
    if( pinned_ == Panel ) pinned_.clear();
    if( quick_.panel_ == Panel || quick_.source_ == Panel ) quick_ = {};
    if( Next ) tree_->SetLayout( *Next );
    else
    {
        temporary_.clear();
        tree_->SetTemporary( {} );
    }
    tree_->Forget( Panel->Id() );
    // 나눌 때 복사한 열 설정은 이 패널만 쓴다. 처음 두 패널의 것은 남긴다.
    if( Panel->ColumnKey().startsWith( "panel-" ) )
        EditColumns( [&]( const QJsonObject& Columns ) { return hc::columns::RemovePane( Columns, Panel->ColumnKey() ); } );
    // 이 패널이 보낸 신호를 처리하는 중일 수 있다.
    Panel->deleteLater();
    notifyTarget();
    emit panelsChanged();
}

bool CPanelSet::Exchange( CmpPanel* A, CmpPanel* B )
{
    auto Layout = tree_->Layout();
    if( CmpPanel::Settling() || IndexOf( A ) < 0 || IndexOf( B ) < 0 || A == B || !Layout.Exchange( A->Id(), B->Id() ) ) return false;
    if( auto Saved = Layout.Encode(); SwapShares( Saved, A->Id(), B->Id() ) )
        if( const auto Next = PanelLayout::Decode( Saved, Layout.Ids() ) ) Layout = *Next;
    tree_->SetLayout( Layout );
    notifyTarget();
    emit panelsChanged();
    return true;
}

namespace
{
bool HasTools( const CmpPanel* Panel )
{
    for( int Index = 0; Index < Panel->TabCount(); ++Index ) if( Panel->IsToolTab( Index ) ) return true;
    return false;
}
}

QList<CmpPanel*> CPanelSet::kept( int Wanted ) const
{
    QList<CmpPanel*> Result;
    const auto Keep = [&]( CmpPanel* Panel ) { if( IndexOf( Panel ) >= 0 && Result.size() < Wanted && !Result.contains( Panel ) ) Result.append( Panel ); };
    Keep( active_ );
    // 터미널이나 문서가 있는 패널을 먼저 남긴다. 옮겨도 끊기지 않지만 되도록 보던 자리에 둔다.
    for( auto* Panel : Panels() ) if( HasTools( Panel ) ) Keep( Panel );
    for( const auto& Panel : recent_ ) Keep( Panel );
    for( auto* Panel : Panels() ) Keep( Panel );
    return Result;
}

QString CPanelSet::ArrangeProblem( PanelLayout::Preset Kind ) const
{
    const auto Kept = kept( PanelLayout::PresetCount( Kind ) );
    if( Kept.isEmpty() ) return tr( "나눌 패널이 없습니다." );
    int Tabs = Kept.last()->TabCount();
    for( const auto* Panel : Panels() ) if( !Kept.contains( Panel ) ) Tabs += Panel->TabCount();
    return Tabs > CmpPanel::MaxTabs ? tr( "한 패널의 탭이 %1개를 넘습니다. 쓰지 않는 탭을 먼저 닫아 주세요." ).arg( CmpPanel::MaxTabs ) : QString{};
}

bool CPanelSet::Arrange( PanelLayout::Preset Kind )
{
    if( CmpPanel::Settling() || !ArrangeProblem( Kind ).isEmpty() ) return false;
    const int  Wanted = PanelLayout::PresetCount( Kind );
    const auto Kept = kept( Wanted );
    // 먼저 모두 묻는다. 옮기다가 하나가 남으면 탭이 반만 옮겨진 배치가 된다.
    auto Moved = Panels();
    Moved.removeIf( [&]( auto* Panel ) { return Kept.contains( Panel ); } );
    Answers Given;
    auto    Reopen = qScopeGuard( [&] { for( const auto& View : std::as_const( Given.asked_ ) ) if( View ) View->KeepOpen(); } );
    if( !confirm( Moved, {}, Given ) ) return false;
    // 묻는 동안 패널이나 탭이 바뀌었을 수 있다.
    const auto Changed = [&] { return kept( Wanted ) != Kept || !ArrangeProblem( Kind ).isEmpty(); };
    if( Changed() ) return false;
    QList<std::pair<CmpPanel*, CmpPanel*>> Moves;
    for( auto* Panel : Panels() ) if( !Kept.contains( Panel ) ) Moves.emplaceBack( Panel, Kept.last() );
    const auto Try = [&] {
        QString Why;
        Quietly( [&] { Why = CTabTransfer::MoveAll( Moves, true ); } );
        return Why;
    };
    if( !settle( Moved, {}, Given, Try ).isEmpty() || Changed() || !gather( Moves, Given ).isEmpty() ) return false;
    Reopen.dismiss();
    auto Ids = tree_->Layout().Ids();
    QList<CmpPanel*> Made;
    auto* const From = Active();
    const auto  Recent = recent_;
    while( Ids.size() < Wanted )
    {
        const auto Id = NewId();
        Made.append( makeLike( Id, From ) );
        Ids.append( Id );
    }
    tree_->SetLayout( PanelLayout::Make( Kind, Ids ) );
    for( auto* Panel : Made )
    {
        emit panelAdded( Panel );
        openLike( Panel, From );
    }
    // 새 패널과 탭을 받은 패널은 포커스를 가져간다. 배치를 바꾼 것만으로 활성과 대상이 달라지지 않게 되돌린다.
    if( !Made.isEmpty() || !Moves.isEmpty() )
    {
        SetActive( From );
        recent_ = Recent;
        // 답을 기다리는 동안 다른 워크스페이스로 갔으면 그곳의 키 입력을 가져오지 않는다.
        if( tree_->isVisibleTo( tree_->window() ) ) emit focusRequested( From );
    }
    notifyTarget();
    emit panelsChanged();
    return true;
}

QString CPanelSet::TooManyTabs( int Count )
{
    return tr( "한 패널에 탭이 %1개가 되어 배치를 바꾸지 않았습니다. %2개까지 열 수 있으니 탭을 먼저 닫아 주세요." ).arg( Count ).arg( CmpPanel::MaxTabs );
}

QString CPanelSet::gather( const QList<std::pair<CmpPanel*, CmpPanel*>>& Moves, const Answers& Given )
{
    QList<QPointer<CViewT>> Beside;
    QStringList             Fronts;
    for( const auto& [Panel, To] : Moves )
    {
        Beside += followerViews( Panel, true );
        Fronts.append( Panel->TabIds().value( Panel->CurrentTabIndex() ) );
    }
    QString Why;
    Quietly( [&] { Why = CTabTransfer::MoveAll( Moves ); } );
    if( !Why.isEmpty() ) return Why;
    Quietly( [&] {
        for( const auto& Comic : Given.comics_ ) Comic.session_->Revert( Comic.books_ );
        closeViews( Beside );
        for( int Index = 0; Index < Moves.size(); ++Index )
        {
            auto* Panel = Moves[Index].first;
            if( Panel->Git() ) Panel->Git()->TabLeaving( Fronts[Index] );
            Panel->RequestCloseBottom();
        }
    } );
    if( const QPointer<CmpPanel> Cell = temporary_ )
    {
        if( Cell->RequestClose( false, &Given.approved_ ) && Cell && Cell == temporary_ ) drop( Cell, nullptr );
    }
    for( const auto& [Panel, To] : Moves )
    {
        // 활성 패널이 없어지면 그 탭을 받은 패널이 활성이다.
        if( active_ == Panel ) SetActive( To );
        // 빈자리를 채운 탭만 남았다. 닫은 탭으로 남기지 않는다.
        Panel->RequestClose( false, &Given.approved_ );
        auto Next = tree_->Layout();
        if( Next.Remove( Panel->Id() ) ) drop( Panel, &Next );
    }
    return {};
}

QStringList CPanelSet::Losing( const PanelLayout& Layout, const QList<std::pair<QString, QString>>& Closed )
{
    QStringList Result;
    for( const auto& [Id, Into] : Closed | std::views::reverse )
        if( !Layout.Contains( Id ) && ( Into.isEmpty() || Result.contains( Into ) ) ) Result.append( Id );
    return Result;
}

QString CPanelSet::Reshape( const PanelLayout& Layout, const QList<Seat>& Seats, const QList<std::pair<QString, QString>>& Closed, const hc::ui::UnsavedItems& Approved )
{
    const auto Find = [this]( const QString& Id ) { return qobject_cast<CmpPanel*>( tree_->Widget( Id ) ); };
    const auto Wanted = Layout.Ids();
    const auto Changed = tr( "그 사이에 패널이 바뀌어 배치를 바꾸지 않았습니다." );
    const auto Unsaved = tr( "저장하지 않은 내용이 있어 배치를 바꾸지 않았습니다." );
    // 탭을 옮기고 없앨 패널과 받을 패널, 탭까지 닫을 패널.
    // 탭까지 닫을 패널로 모이는 탭은 옮기지 않고 제자리에서 닫는다. 그래야 그 안의 저장하지 않은 문서도 묻는다.
    const auto Lost = Losing( Layout, Closed );
    QList<std::pair<QString, QString>> Moves;
    QStringList Shut;
    // 아무것도 바꾸기 전에 모두 살핀다.
    const auto Problem = [&]() -> QString {
        Moves.clear();
        Shut.clear();
        // 들어가지 못한 탭은 닫힌다. 옮긴 뒤의 수를 먼저 센다. 새 패널에는 홈 폴더 탭이 하나 있다.
        QHash<QString, int> Tabs;
        for( const auto& Id : Wanted ) Tabs[Id] = Find( Id ) ? Find( Id )->TabCount() : 1;
        for( const auto& [Id, Into] : Closed ) if( const auto* Panel = Wanted.contains( Id ) ? nullptr : Find( Id ) ) Tabs[Id] = Panel->TabCount();
        for( const auto* Panel : Panels() ) if( !Tabs.contains( Panel->Id() ) ) return Changed;
        for( const auto& [Id, Into] : Closed )
        {
            if( Wanted.contains( Id ) || !Tabs.contains( Id ) ) continue;
            const int Moved = Tabs.take( Id );
            if( Lost.contains( Id ) ) { Shut.append( Id ); continue; }
            if( !Tabs.contains( Into ) ) return Changed;
            if( ( Tabs[Into] += Moved ) > CmpPanel::MaxTabs ) return TooManyTabs( Tabs[Into] );
            Moves.append( { Id, Into } );
        }
        return {};
    };
    if( CmpPanel::Settling() ) return Unsaved;
    if( const auto Why = Problem(); !Why.isEmpty() ) return Why;
    // 먼저 모두 묻는다. 탭까지 닫는 것은 되돌릴 수 없으므로 옮길 탭을 다 옮긴 뒤에 한다.
    const auto Moved = [&] {
        QList<CmpPanel*> Result;
        for( const auto& [Id, Into] : std::as_const( Moves ) ) Result.append( Find( Id ) );
        return Result;
    };
    const auto Gone = [&] {
        QList<CmpPanel*> Result;
        for( const auto& Id : std::as_const( Shut ) ) Result.append( Find( Id ) );
        return Result;
    };
    Answers Given;
    Given.approved_ = Approved;
    auto Reopen = qScopeGuard( [&] { for( const auto& View : std::as_const( Given.asked_ ) ) if( View ) View->KeepOpen(); } );
    if( !confirm( Moved(), Gone(), Given ) ) return Unsaved;
    // 묻는 동안 패널이나 탭이 바뀌었을 수 있다.
    if( const auto Why = Problem(); !Why.isEmpty() ) return Why;
    const auto Remove = [this]( CmpPanel* Panel ) {
        auto Next = tree_->Layout();
        if( Panel && Next.Remove( Panel->Id() ) ) drop( Panel, &Next );
    };
    // 임시 패널 생성과 탭 이동 중 Qt가 먼저 포커스를 옮길 수 있다.
    // 남는 활성 패널은 되돌리기와 마지막 배치가 끝난 뒤에도 그대로 쓴다.
    const QPointer<CmpPanel> Kept = Active();
    const auto RestoreActive = qScopeGuard( [&] {
        if( !Kept || !has( Kept ) || Moves.isEmpty() ) return;
        SetActive( Kept );
        auto* Input = PanelOf( QApplication::focusWidget() );
        if( Input && Input != Kept && Kept->isVisible() && tree_->window()->isActiveWindow() )
            emit focusRequested( Kept );
    } );
    // 새 패널을 만들고 탭을 옮긴다. Try 면 되는지만 보고 모두 되돌린다.
    const auto Shift = [&]( bool Try ) -> QString {
        auto* const From = Active();
        const auto  Before = tree_->Layout();
        QStringList New;
        for( const auto& Id : Wanted ) if( !Find( Id ) ) New.append( Id );
        auto Whole = Layout;
        if( !Moves.isEmpty() || !Shut.isEmpty() )
        {
            // 탭을 옮기는 동안에는 없앨 패널도 배치에 있어야 한다. 새 패널을 활성 패널 옆에 잠깐 붙여 둔다.
            Whole = Before;
            for( const auto& Id : std::as_const( New ) ) if( !Whole.Split( From->Id(), Edge::Right, Id, PanelLayout::MaxPanels * 2 ) ) return Changed;
        }
        // 옮겨 갈 패널이 새로 생기는 것일 수 있으므로 만들기가 먼저다.
        QList<CmpPanel*> Made;
        for( const auto& Id : std::as_const( New ) )
        {
            auto* Panel = makeLike( Id, From );
            for( const auto& Which : Seats ) if( Which.id_ == Id ) Panel->SetName( Which.name_ );
            Made.append( Panel );
        }
        tree_->SetLayout( Whole );
        QHash<CmpPanel*, QStringList> Seeds;
        Quietly( [&] {
            for( auto* Panel : std::as_const( Made ) )
            {
                emit panelAdded( Panel );
                hc::workspace::TabState Home;
                Home.id_ = NewId();
                Home.location_ = { hc::storage::LocatorKind::Local, QDir::toNativeSeparators( QDir::homePath() ).toStdString() };
                Panel->RestoreWorkspace( { { Home }, 0 }, From->WorkspaceDefaults() );
                Seeds.insert( Panel, Panel->TabIds() );
            }
        } );
        QList<std::pair<CmpPanel*, CmpPanel*>> Pairs;
        for( const auto& [Id, Into] : std::as_const( Moves ) ) Pairs.emplaceBack( Find( Id ), Find( Into ) );
        QString Why;
        if( Try ) Quietly( [&] { Why = CTabTransfer::MoveAll( Pairs, true ); } );
        else Why = gather( Pairs, Given );
        if( Try || !Why.isEmpty() )
        {
            // 돌려주지 못한 탭이 든 패널은 없애지 않는다.
            bool Stays = false;
            for( auto* Panel : std::as_const( Made ) )
                if( Panel->TabIds() == Seeds.value( Panel ) ) Remove( Panel );
                else Stays = true;
            if( !Stays ) tree_->SetLayout( Before );
        }
        return Why;
    };
    if( const auto Why = settle( Moved(), Gone(), Given, [&] { return Moves.isEmpty() ? QString{} : Shift( true ); } ); !Why.isEmpty() ) return Why;
    // 답을 기다리는 동안 패널이나 탭이 바뀌었을 수 있다.
    if( const auto Why = Problem(); !Why.isEmpty() ) return Why;
    if( const auto Why = Shift( false ); !Why.isEmpty() ) return Why;
    Reopen.dismiss();
    auto Final = Layout;
    bool Stays = false;
    for( const auto& Id : std::as_const( Shut ) )
    {
        auto* Panel = Find( Id );
        if( !Panel ) continue;
        closeViews( followerViews( Panel, false ) );
        if( Panel->RequestCloseBottom() && Panel->RequestClose( true, &Given.approved_ ) ) { Remove( Panel ); continue; }
        // 닫지 못한 것이 든 패널은 없애지 않는다. 새 배치의 끝에 붙여 둔다.
        Stays = true;
        if( !Final.Split( Final.Ids().last(), Edge::Right, Id, PanelLayout::MaxPanels * 2 ) ) Final = tree_->Layout();
    }
    tree_->SetLayout( Final );
    notifyTarget();
    emit panelsChanged();
    return Stays ? tr( "닫지 못한 패널은 그대로 두었습니다. 저장하지 않은 내용이 있는지 확인하세요." ) : QString{};
}

void CPanelSet::Quietly( const std::function<void()>& Work )
{
    const QPointer<CmpPanel> Now = active_;
    const auto Recent = recent_;
    Work();
    if( Now ) SetActive( Now );
    recent_ = Recent;
    recent_.removeIf( [this]( const auto& Panel ) { return IndexOf( Panel ) < 0; } );
    notifyTarget();
}

void CPanelSet::Equalize()
{
    auto Layout = tree_->Layout();
    Layout.Equalize();
    tree_->SetLayout( Layout );
}
