#include "stdafx.h"
#include "workspacePage.hpp"
#include "workspaceManager.hpp"

/// 모듈

/// UIs
#include "cmpPanel.hpp"
#include "dlgMain.hpp"
#include "tabManager.hpp"
#include "nativePathCompletion.hpp"
#include "panelSet.hpp"
#include "panelTree.hpp"
#include "soloMode.hpp"
#include "workspaceDrafts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QMainWindow>
#include <QStackedWidget>
#include <QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE

using hc::workspace::Startup;
using hc::workspace::TabState;
using hc::workspace::Workspace;

CWorkspacePage::CWorkspacePage( QMainWindow* Window, QStackedWidget* Stack, const Workspace& Saved, QObject* Parent )
    : QObject( Parent ), window_( Window ), stack_( Stack ), saved_( Saved )
{
}

CWorkspacePage::~CWorkspacePage()
{
    // 단독 모드와 패널 목록은 배치를 가리킨다. 창이 없어질 때는 배치가 먼저 없어져 있다.
    delete solo_;
    delete set_;
    delete tree_.data();
}

QMainWindow* CWorkspacePage::Attached() const { return window_; }

CWorkspaceManager* CWorkspacePage::Manager() const
{
    return window_ ? window_->findChild<CWorkspaceManager*>( QString(), Qt::FindDirectChildrenOnly ) : nullptr;
}

void CWorkspacePage::Rehost( QMainWindow* Window, QStackedWidget* Stack )
{
    if( window_ == Window && stack_ == Stack ) return;
    if( tree_ )
    {
        if( auto* Old = qobject_cast<QMainUI*>( window_.data() ) ) Old->unbindPage( this );
        tree_->hide();
        if( stack_ ) stack_->removeWidget( tree_ );
    }
    if( solo_ )
    {
        solo_->SetWindow( Window );
        solo_->setParent( Window );
    }
    window_ = Window;
    stack_ = Stack;
    if( tree_ && Stack )
    {
        Stack->addWidget( tree_ );
        hc::ui::RehostPathCompletions( tree_ );
        if( auto* Next = qobject_cast<QMainUI*>( Window ); Next && Next->workspaceLoaded_ )
            Next->bindPage( this );
    }
}

void CWorkspacePage::SetLook( const QString& Name, const QString& Icon )
{
    if( !Name.trimmed().isEmpty() ) saved_.name_ = Name.trimmed();
    if( !Icon.isEmpty() ) saved_.icon_ = Icon;
}

void CWorkspacePage::SetFixed( bool On )
{
    if( IsFixed() == On ) return;
    const auto Now = Capture();
    saved_.startup_ = On ? Startup::Fixed : Startup::Last;
    saved_.fixed_ = On ? Now.panels_ : QVector<hc::workspace::Panel>{};
}

QStringList CWorkspacePage::TabIds() const
{
    QStringList Result;
    if( opened_ && set_ ) for( const auto* Each : set_->Shown() ) Result += Each->TabIds();
    else for( const auto& Each : saved_.panels_ ) for( const auto& Tab : Each.tabs_ ) Result.append( Tab.id_ );
    return Result;
}

void CWorkspacePage::Build()
{
    if( set_ || !stack_ ) return;
    tree_ = new CPanelTree( stack_ );
    tree_->setObjectName( "hc.panelTree" );
    stack_->addWidget( tree_ );
    set_ = new CPanelSet( tree_, this );
    QList<CPanelSet::Seat> Seats;
    for( const auto& Panel : saved_.panels_ ) Seats.append( { Panel.id_, Panel.name_, Panel.columnKey_ } );
    set_->Create( saved_.layout_, Seats );
    if( auto* Active = Panel( saved_.activePanel_ ) ) set_->SetActive( Active );
    if( auto* Target = Panel( saved_.target_ ) ) set_->Pin( Target );
    solo_ = new CSoloMode( window_, set_ );
    solo_->SetWindow( window_ );
}

void CWorkspacePage::Settle()
{
    if( solo_ && !std::exchange( settled_, true ) ) solo_->Restore( saved_.solo_ );
}

void CWorkspacePage::SetAway( bool On )
{
    if( solo_ ) solo_->SetAway( On );
    if( On || !std::exchange( resting_, false ) ) return;
    set_->Quietly( [this] {
        auto Panels = set_->Shown();
        std::stable_partition( Panels.begin(), Panels.end(), [this]( const auto* Each ) { return Each == set_->Active(); } );
        for( auto* Each : std::as_const( Panels ) ) Each->Wake();
    } );
}

void CWorkspacePage::Rest( const QString& Keep )
{
    if( !opened_ || resting_ ) return;
    resting_ = true;
    for( auto* Each : set_->Shown() ) if( Each->Id() != Keep ) Each->Rest();
}

void CWorkspacePage::Open( const QJsonObject& Defaults )
{
    if( opened_ || !set_ ) return;
    opened_ = true;
    // 키 입력을 받을 패널의 목록을 먼저 읽는다. 그때 패널은 이미 마지막 크기여야 한다.
    auto Order = saved_.panels_;
    std::stable_partition( Order.begin(), Order.end(), [this]( const auto& Each ) { return Each.id_ == saved_.activePanel_; } );
    set_->Quietly( [&] {
        for( const auto& Each : std::as_const( Order ) )
            if( auto* Into = Panel( Each.id_ ) ) Into->RestoreWorkspace( { Each.tabs_, Each.active_ }, Defaults );
    } );
}

Workspace CWorkspacePage::Capture() const
{
    if( !opened_ || !tree_ ) return saved_;
    auto Result = saved_;
    Result.layout_ = tree_->Layout();
    Result.panels_.clear();
    for( const auto* Each : set_->Panels() )
    {
        auto Pane = Each->CaptureWorkspace();
        if( Pane.tabs_.isEmpty() )
        {
            // 저장하지 않는 화면만 남은 패널이다. 패널은 되살려야 하므로 홈 폴더를 적는다.
            TabState Home;
            Home.id_ = Each->Id() + QStringLiteral( "-home" );
            Home.location_ = { hc::storage::LocatorKind::Local, QDir::toNativeSeparators( QDir::homePath() ).toStdString() };
            Pane.tabs_.append( Home );
            Pane.active_ = 0;
        }
        Result.panels_.append( { Each->Id(), Each->Name(), Each->ColumnKey(), Pane.tabs_, Pane.active_ } );
    }
    CWorkspaceDrafts::CaptureDetails( set_, Result );
    const auto* Active = set_->Active() == set_->Temporary() ? set_->At( 0 ) : set_->Active();
    Result.activePanel_ = Active ? Active->Id() : Result.panels_.value( 0 ).id_;
    Result.target_ = set_->Pinned() ? set_->Pinned()->Id() : QString{};
    Result.solo_ = solo_->Capture();
    return Result;
}

CmpPanel* CWorkspacePage::Panel( const QString& Id ) const
{
    return tree_ && !Id.isEmpty() ? qobject_cast<CmpPanel*>( tree_->Widget( Id ) ) : nullptr;
}

void CWorkspacePage::TakePicture()
{
    if( !tree_ || tree_->size().isEmpty() ) return;
    // 원본 크기로 그린 뒤 줄인다. 처음부터 작게 그리면 글자가 뭉개진다. 줄이는 일은 전환을 기다리게 하지 않는다.
    picture_ = tree_->grab();
    picture_.setDevicePixelRatio( 1 );
    if( picture_.width() <= PictureWidth ) return;
    const auto Key = picture_.cacheKey();
    QtConcurrent::run( []( const QImage& Full ) { return Full.scaledToWidth( PictureWidth, Qt::SmoothTransformation ); }, picture_.toImage() )
        .then( this, [this, Key]( const QImage& Small ) { if( picture_.cacheKey() == Key ) picture_ = QPixmap::fromImage( Small ); } );
}
