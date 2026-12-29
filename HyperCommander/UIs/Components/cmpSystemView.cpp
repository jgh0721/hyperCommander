#include "stdafx.h"
#include "cmpSystemView.hpp"
#include "choiceButton.hpp"
#include "detailParts.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#ifdef HC_INSPECTOR_ENABLED
#include "HyperInspector/gridAdapter.hpp"
#endif
#include "UniqueLibs/systemSessionService.hpp"
#include "treeBranchStyle.hpp"
#include "UniqueLibs/productDefaults.hpp"

/// UIs
#include "UIs/cmpPanel.hpp"
#include "UIs/processInspectionTabs.hpp"

/// 내부 라이브러리
#include "UniqueLibs/colorSchemeMgr.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/inputGate.hpp"
#include "UniqueLibs/permissionService.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/system/systemCommands.hpp"

/// 공통 라이브러리
#include "commonLibs/system/imageInfo.hpp"
#include "commonLibs/system/processActions.hpp"
#include "commonLibs/system/serviceControl.hpp"

/// 외부 라이브러리
#include <QtitanGrid.h>
#include "UniqueLibs/qtitanColumnAlignment.hpp"
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/FlowLayout.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/Tag.h>

/// 프레임워크
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOptionViewItem>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabWidget>
#include <QTreeWidget>

#include <limits>

using hc::sys::ProcessTreeModel;
using hc::sys::ServiceListModel;

namespace {
CommandUiBridge* Bridge() { return TyStCommandMgr::GetInstance()->Bridge(); }

// 프로세스 보기의 숫자 열. 오른쪽 정렬하고 너비를 고정하며, 이 열로 정렬하면 목록으로 바꾼다.
bool IsNumericColumn( int Column )
{
    switch( Column )
    {
        case ProcessTreeModel::Pid: case ProcessTreeModel::Cpu: case ProcessTreeModel::PrivateBytes: case ProcessTreeModel::WorkingSet:
        case ProcessTreeModel::Threads: case ProcessTreeModel::Handles: case ProcessTreeModel::Session: case ProcessTreeModel::Io:
            return true;
        default:
            return false;
    }
}

// Qtitan 머리글(paint_column_header_contents)에서 글자 칸이 잃는 너비: 좌우 여백, 정렬 아이콘과 그 간격,
// 글자 칸(CE_ToolBoxTabLabel)의 안쪽 여백 4 + 8. 모자라면 정렬한 'CPU'가 'C...'로 잘린다.
// 필터 단추 자리(GridColumn::extraWidth)는 Qtitan이 최소 너비에 따로 더하므로 넣지 않는다.
int HeaderChrome( const QWidget* Grid )
{
    const auto* Style = Grid->style();
    return 3 * Style->pixelMetric( QStyle::PM_HeaderMargin, nullptr, Grid ) + Style->pixelMetric( QStyle::PM_SmallIconSize, nullptr, Grid ) + 12;
}

class Sparkline final : public QWidget
{
public:
    Sparkline( const QString& Title, QWidget* Parent ) : QWidget( Parent ), title_( Title ) { setFixedHeight( 72 ); }
    void SetValues( const QVector<float>& Values, const QString& Current, const QColor& Color )
    {
        values_ = Values;
        current_ = Current;
        color_ = Color;
        update();
    }

protected:
    void paintEvent( QPaintEvent* ) override
    {
        QPainter Painter( this );
        const auto& Colors = fm::style::ThemeManager::instance().colors();
        const QRect Header( 0, 0, width(), fontMetrics().height() + 2 );
        Painter.setPen( Colors[fm::style::Token::Fg] );
        Painter.drawText( Header, Qt::AlignLeft | Qt::AlignVCenter, title_ );
        Painter.save();
        auto Strong = font();
        Strong.setBold( true );
        Painter.setFont( Strong );
        Painter.drawText( Header, Qt::AlignRight | Qt::AlignVCenter, current_ );
        Painter.restore();
        // 틀 없이 위아래 줄만 긋는다.
        const QRect Plot = rect().adjusted( 0, Header.height() + 8, -1, -1 );
        Painter.setPen( Colors[fm::style::Token::Line] );
        Painter.drawLine( Plot.topLeft(), Plot.topRight() );
        Painter.drawLine( Plot.bottomLeft(), Plot.bottomRight() );
        if( values_.size() < 2 )
            return;
        float Maximum = 0;
        for( const auto Value : values_ )
            Maximum = std::max( Maximum, Value );
        if( Maximum <= 0 )
            Maximum = 1;
        QPainterPath Line;
        for( int Index = 0; Index < values_.size(); ++Index )
        {
            const double X = Plot.left() + 1 + ( Plot.width() - 2 ) * double( Index ) / double( std::max<qsizetype>( 59, values_.size() - 1 ) );
            const double Y = Plot.bottom() - 1 - ( Plot.height() - 4 ) * double( values_[Index] / Maximum );
            Index == 0 ? Line.moveTo( X, Y ) : Line.lineTo( X, Y );
        }
        Painter.setRenderHint( QPainter::Antialiasing );
        Painter.setPen( QPen( color_, 1.5 ) );
        Painter.drawPath( Line );
    }

private:
    QString        title_, current_;
    QVector<float> values_;
    QColor         color_;
};
} // namespace

//////////////////////////////////////////////////////////////////////////////
/// CSystemView

CSystemView::CSystemView( Kind Value, QWidget* Parent, bool Restoring )
    : CViewT( Parent ), kind_( Value ), settings_( hc::sys::Settings::Load() ), alive_( std::make_shared<std::atomic_bool>( true ) )
{
    viewMode_ = VM_SYSTEM;
    setObjectName( kind_ == Kind::Processes ? "hc.system.processView" : "hc.system.serviceView" );
    auto* Layout = new QVBoxLayout( this );
    Layout->setContentsMargins( 0, 2, 0, 0 );
    Layout->setSpacing( 4 );
    auto* Bar = new QWidget( this );
    Bar->setObjectName( "hc.system.bar" );
    if( kind_ == Kind::Processes ) buildProcessBar( Bar );
    else buildServiceBar( Bar );
    Layout->addWidget( Bar );

    noticeRow_ = new QWidget( this );
    noticeRow_->setObjectName( "hc.system.notice" );
    auto* NoticeLayout = new QHBoxLayout( noticeRow_ );
    NoticeLayout->setContentsMargins( 8, 2, 8, 0 );
    NoticeLayout->setSpacing( 8 );
    notice_ = new fm::ui::Label( {}, fm::ui::Label::Meta, noticeRow_ );
    notice_->setWordWrap( true );
    notice_->setTextFormat( Qt::PlainText );
    auto* Helper = new fm::ui::Button( noticeRow_ );
    Helper->setCompact( true );
    Helper->setObjectName( "hc.system.startHelper" );
    hc::sys::BindAdminButton( Helper );
    connect( &hc::sys::AdminEvents(), &hc::sys::AdminSessionEvents::sigStateChanged, this, &CSystemView::updateNotice );
    NoticeLayout->addWidget( notice_, 1 );
    NoticeLayout->addWidget( Helper );
    Layout->addWidget( noticeRow_ );
    hc::ui::UseToolFont( noticeRow_ );

    if( kind_ == Kind::Processes )
    {
        searchRow_ = new QWidget( this );
        searchRow_->setObjectName( "hc.system.searchRow" );
        auto* Search = new QHBoxLayout( searchRow_ );
        Search->setContentsMargins( 8, 0, 8, 0 );
        searchStatus_ = new QLabel( searchRow_ );
        searchScope_ = new QComboBox( searchRow_ );
        searchScope_->setObjectName( "hc.system.searchScope" );
        searchScope_->addItem( tr( "이름·설명·명령줄" ), int( hc::sys::ProcessFilterProxy::ScopeName | hc::sys::ProcessFilterProxy::ScopeDescription | hc::sys::ProcessFilterProxy::ScopeCommandLine ) );
        searchScope_->addItem( tr( "이름" ), int( hc::sys::ProcessFilterProxy::ScopeName ) );
        searchScope_->addItem( tr( "명령줄" ), int( hc::sys::ProcessFilterProxy::ScopeCommandLine ) );
        searchScope_->addItem( tr( "사용자" ), int( hc::sys::ProcessFilterProxy::ScopeUser ) );
        searchScope_->addItem( tr( "PID" ), int( hc::sys::ProcessFilterProxy::ScopePid ) );
        searchScope_->addItem( tr( "전체" ), int( hc::sys::ProcessFilterProxy::ScopeAll ) );
        keepAncestors_ = new QCheckBox( tr( "상위 유지" ), searchRow_ );
        keepAncestors_->setObjectName( "hc.system.keepAncestors" );
        keepAncestors_->setChecked( true );
        Search->addWidget( searchStatus_, 1 );
        Search->addWidget( searchScope_ );
        Search->addWidget( keepAncestors_ );
        searchRow_->hide();
        Layout->addWidget( searchRow_ );
    }

    grid_ = new Qtitan::TreeGrid( this );
    grid_->setObjectName( "hc.system.grid" );
    grid_->setViewType( Qtitan::TreeGrid::TreeView );
    hc::theme::BindSystemGridFont(grid_);
    grid_->setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Expanding );
    grid_->viewport()->setFocusPolicy( Qt::StrongFocus );
    view_ = grid_->view<Qtitan::GridTreeView>();
#ifdef HC_INSPECTOR_ENABLED
    hc::inspector::GridAdapter::Bind(grid_, view_, "GridTreeView");
#endif
    // 모델을 붙이기 전에 끈다. 켜진 채 붙이면 모델 열마다 열이 자동으로 생기고, configureGrid가 같은 데이터 바인딩을
    // 쓰는 열을 한 벌 더 만들어 해제할 때 바인딩을 두 번 지운다.
    view_->options().setAutoCreateColumns( false );
    if( kind_ == Kind::Processes )
    {
        processes_ = new hc::sys::ProcessTreeModel( this );
        processProxy_ = new hc::sys::ProcessFilterProxy( this );
        processProxy_->setSourceModel( processes_ );
        processProxy_->SetOwnOnly( !settings_.allUsers );
        view_->setModel( processProxy_ );
        // Qtitan은 트리 변경 뒤에도 같은 모델 항목에 포커스를 유지한다. 위쪽 가지가
        // 늘거나 줄면 화면에서의 행 위치도 유지하되, 사용자가 화면 밖으로 스크롤한 커서는 따라가지 않는다.
        auto* Controller = view_->modelController();
        connect( Controller, &Qtitan::GridModelController::aboutToBeChanged, this, [this] {
            processRowOffset_ = -1;
            if( Flat() || !expandedOnce_ ) return;
            const auto* Scroll = view_->verticalScrollBar();
            const int Step = Scroll->singleStep();
            if( Step <= 0 || Scroll->isSliderDown() ) return;
            processRowCount_ = view_->getRowCount();
            const int Offset = view_->focusedRowIndex() - Scroll->value() / Step;
            const int Visible = processRowCount_ - Scroll->maximum() / Step;
            if( Offset >= 0 && Offset < Visible ) processRowOffset_ = Offset;
        } );
        connect( Controller, &Qtitan::GridModelController::changed, this, [this] {
            const int Offset = std::exchange( processRowOffset_, -1 );
            if( Offset < 0 || processRowCount_ == view_->getRowCount() || view_->focusedRowIndex() < 0 ) return;
            auto* Scroll = view_->verticalScrollBar();
            Scroll->setValue( ( view_->focusedRowIndex() - Offset ) * Scroll->singleStep() );
        } );
        connect( searchScope_, &QComboBox::currentIndexChanged, this, [this] {
            processProxy_->SetScopes( searchScope_->currentData().toInt() );
            expandProcessSearchResults();
            updateBar();
        } );
        connect( keepAncestors_, &QCheckBox::toggled, this, [this]( bool Keep ) {
            processProxy_->SetKeepAncestors( Keep );
            expandProcessSearchResults();
            updateBar();
        } );
        connect( processes_, &ProcessTreeModel::sigNodesInserted, this, [this]( const QVector<hc::system::ProcessKey>& Keys ) {
            if( !processProxy_->Text().isEmpty() )
            {
                for( const auto& Key : Keys )
                    if( processProxy_->mapFromSource( processes_->IndexOf( Key ) ).isValid() )
                    {
                        expandProcessSearchResults();
                        break;
                    }
                return;
            }
            if( !expandedOnce_ )
                return;
            // 새 프로세스가 보이도록 부모를 펼친다.
            for( const auto& Key : Keys )
                if( const auto* Node = processes_->Find( Key ); Node && Node->parent )
                {
                    const auto Index = processProxy_->mapFromSource( processes_->IndexOf( Node->parent->key ) );
                    if( Index.isValid() )
                        view_->expand( Index );
                }
        } );
        connect( processes_, &ProcessTreeModel::sigDetailsLoaded, this, [this]( const QVector<hc::system::ProcessKey>& Keys ) {
            // 사용자·설명·명령줄이 들어오면 찾기·사용자 거르기만 다시 한다.
            if( processProxy_->RefreshDetails( Keys ) )
            {
                expandProcessSearchResults();
                updateBar();
            }
            const auto Current = CurrentProcess();
            if( Current && Keys.contains( Current->key ) ) emit sigCursorChanged();
        } );
        // 한 표본의 행 추가·삭제·값 변경을 Qtitan이 한 번에 처리하게 한다.
        connect( processes_, &ProcessTreeModel::sigBatchStarted, this, [this] { view_->beginUpdate(); } );
        connect( processes_, &ProcessTreeModel::sigBatchFinished, this, [this] { view_->endUpdate(); } );
        sortModeTimer_.setSingleShot( true );
        sortModeTimer_.setInterval( 0 );
        connect( &sortModeTimer_, &QTimer::timeout, this, &CSystemView::applySortMode );
        connect( view_, &Qtitan::GridViewBase::sortingChanged, this, [this] { sortModeTimer_.start(); } );
        branchStyle_ = new TreeBranchStyle( this );
        branchStyle_->lines_ = settings_.treeLines;
        grid_->setStyle( branchStyle_ );
        // 앱 스타일이 바뀌면(테마 전환) 그리드를 새 스타일로 다시 다듬는다.
        connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] {
            if( grid_ && branchStyle_ ) grid_->setStyle( branchStyle_ );
        } );
    }
    else
    {
        services_ = new hc::sys::ServiceListModel( this );
        serviceProxy_ = new hc::sys::ServiceFilterProxy( this );
        serviceProxy_->setSourceModel( services_ );
        view_->setModel( serviceProxy_ );
        connect( services_, &ServiceListModel::sigCountsChanged, this, [this] { updateBar(); emit sigSummaryChanged(); } );
        connect( services_, &ServiceListModel::sigConfigLoaded, this, [this] { emit sigCursorChanged(); } );
        connect( services_, &ServiceListModel::sigBatchStarted, this, [this] { view_->beginUpdate(); } );
        connect( services_, &ServiceListModel::sigBatchFinished, this, [this] { view_->endUpdate(); } );
    }
    configureGrid();
    // 크기·열 구성이 바뀌면 다음 차례에 한 번 너비를 맞춘다(뷰포트 Resize는 eventFilter에서).
    fitTimer_.setSingleShot( true );
    fitTimer_.setInterval( 0 );
    connect( &fitTimer_, &QTimer::timeout, this, &CSystemView::fitColumns );
    connect( view_, &Qtitan::GridViewBase::columnsUpdated, this, [this] { if( !fitting_ ) fitTimer_.start(); } );
    Layout->addWidget( grid_, 1 );
    grid_->installEventFilter( this );
    grid_->viewport()->installEventFilter( this );
    connect( view_, &Qtitan::GridViewBase::focusRowChanged, this, [this] { emit sigCursorChanged(); } );
    connect( view_, &Qtitan::GridViewBase::selectionChanged, this, [this] { emit sigSummaryChanged(); } );
    connect( view_, &Qtitan::GridViewBase::contextMenu, this, [this]( Qtitan::ContextMenuEventArgs* Args ) {
        const auto Type = Args->hitInfo().info();
        if( Type != Qtitan::GridHitInfo::Cell && Type != Qtitan::GridHitInfo::Rows )
            return;
        Args->setHandled( true );
        QTimer::singleShot( 0, this, [this] { ShowContextMenu( QCursor::pos() ); } );
    } );
    connect( view_, &Qtitan::GridViewBase::rowDblClicked, this, [this] {
        if( auto* B = Bridge() ) B->ExecuteFrom( this, kind_ == Kind::Processes ? "hc.process.properties" : "hc.service.properties" );
    } );

    refreshApplyTimer_.setInterval( 16 );
    connect( &refreshApplyTimer_, &QTimer::timeout, this, &CSystemView::applyRefresh );
    if( kind_ == Kind::Processes )
    {
        collector_ = std::make_shared<hc::system::ProcessCollector>();
        timer_.setInterval( settings_.refreshMs );
        connect( &timer_, &QTimer::timeout, this, &CSystemView::sample );
        timer_.start();
        QTimer::singleShot( 0, this, &CSystemView::sample );
        servicesTimer_.setInterval( 5000 );
        const auto LoadServices = [this] {
            if( serviceMapping_ || paused_ || ( !shown_ && settings_.pauseWhenHidden ) ) return;
            serviceMapping_ = true;
            hc::sys::RunAsync( this,
                               [] {
                                   std::vector<hc::system::ServiceStatusInfo> List;
                                   hc::system::EnumerateServices( false, List );
                                   QHash<quint32, QStringList> Result;
                                   for( const auto& Item : List )
                                       if( Item.pid ) Result[Item.pid].append( QString::fromStdWString( Item.name ) );
                                   return Result;
                               },
                               [this, Generation = refreshGeneration_]( const QHash<quint32, QStringList>& Map ) {
                                   serviceMapping_ = false;
                                   if( Generation == refreshGeneration_ ) processes_->SetServices( Map );
                               } );
        };
        connect( &servicesTimer_, &QTimer::timeout, this, LoadServices );
        servicesTimer_.start();
        LoadServices();
    }
    else
    {
        monitor_ = std::make_unique<hc::system::ServiceMonitor>();
        startMonitor();

    }
    // 관리자 도우미가 연결되면 표준 권한으로 읽지 못한 정보를 다시 읽는다(자동·수동 시작 모두).
    connect( &hc::sys::AdminEvents(), &hc::sys::AdminSessionEvents::sigConnected, this, [this] {
        if( processes_ ) processes_->RequeryRestricted();
        if( services_ ) { services_->ReloadMissingConfig(); emit sigServiceInvalidated( {} ); }
        updateNotice();
    } );
    if( !Restoring && settings_.autoStartHelper )
        QTimer::singleShot( 0, this, [this] { if( shown_ && isVisible() ) hc::sys::EnsureAdminHelper(); } );
    updateNotice();
    updateBar();
}

CSystemView::~CSystemView()
{
    *alive_ = false;
    if( monitor_ ) monitor_->Stop();
}

void CSystemView::CloseView()
{
    timer_.stop();
    servicesTimer_.stop();
    clearPendingRefresh();
    if( monitor_ ) monitor_->Stop();
}

void CSystemView::buildProcessBar( QWidget* Bar )
{
    auto* Layout = new QHBoxLayout( Bar );
    Layout->setContentsMargins( 8, 2, 8, 2 );
    Layout->setSpacing( 8 );
    summary_ = new fm::ui::Label( {}, fm::ui::Label::Meta, Bar );
    summary_->setObjectName( "hc.system.summary" );
    summary_->setTextFormat( Qt::PlainText );
    mode_ = new fm::ui::SegmentedControl( { tr( "트리" ), tr( "목록" ) }, Bar );
    mode_->setObjectName( "hc.system.mode" );
    mode_->setSegmentSize( fm::ui::SegmentedControl::Compact );
    mode_->setCurrentIndex( 0 );
    mode_->setItemToolTips( { tr( "부모-자식 트리" ), tr( "평면 목록" ) } );
    connect( mode_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this]( int Index ) { SetFlat( Index == 1 ); } );
    autoFlatTag_ = new fm::ui::Tag( {}, fm::ui::Tag::Info, Bar );
    autoFlatTag_->setObjectName( "hc.system.autoFlat" );
    autoFlatTag_->setCompact( true );
    autoFlatTag_->setToolTip( tr( "숫자 열로 정렬하는 동안 목록으로 보입니다. 다른 열로 정렬하거나 [트리]를 누르면 트리로 돌아갑니다." ) );
    autoFlatTag_->hide();
    interval_ = new hc::ui::CChoiceButton( Bar );
    interval_->setObjectName( "hc.system.interval" );
    for( const int Ms : { 500, 1000, 2000, 5000 } )
        interval_->addItem( Ms < 1000 ? tr( "%1초" ).arg( Ms / 1000.0 ) : tr( "%1초" ).arg( Ms / 1000 ), Ms );
    interval_->setCurrentIndex( std::max( 0, interval_->findData( settings_.refreshMs ) ) );
    interval_->setToolTip( tr( "갱신 주기 · 설정 → 프로세스 · 서비스에서 기본값을 바꿉니다." ) );
    interval_->setAccessibleName( tr( "갱신 주기" ) );
    interval_->changed_ = [this]( int ) { timer_.setInterval( interval_->currentData().toInt() ); };
    pause_ = new fm::ui::Button( Bar );
    pause_->setCompact( true );
    pause_->setObjectName( "hc.system.pause" );
    pause_->setText( tr( "일시 정지" ) );
    pause_->setCheckable( true );
    pause_->setToolTip( tr( "갱신 일시 정지·재개 (Pause)" ) );
    connect( pause_, &QAbstractButton::toggled, this, [this]( bool Checked ) { if( Checked != paused_ ) TogglePause(); } );
    Layout->addWidget( summary_, 1 );
    Layout->addWidget( autoFlatTag_ );
    Layout->addWidget( mode_ );
    Layout->addWidget( interval_ );
    Layout->addWidget( pause_ );
    hc::ui::UseToolFont( Bar );
}

void CSystemView::buildServiceBar( QWidget* Bar )
{
    auto* Layout = new QHBoxLayout( Bar );
    Layout->setContentsMargins( 8, 2, 8, 2 );
    Layout->setSpacing( 8 );
    stateFilter_ = new fm::ui::SegmentedControl( { tr( "전체" ), tr( "실행 중" ), tr( "중지됨" ), tr( "오류 중지" ), tr( "사용 안 함" ) }, Bar );
    stateFilter_->setObjectName( "hc.system.stateFilter" );
    stateFilter_->setSegmentSize( fm::ui::SegmentedControl::Compact );
    stateFilter_->setCurrentIndex( 0 );
    stateFilter_->setItemToolTips( { tr( "모든 서비스" ), tr( "실행 중인 서비스" ), tr( "중지된 서비스" ),
                                      tr( "시작 유형이 자동인데 오류 코드와 함께 중지된 서비스(트리거·지연 시작 제외 설정 반영)" ), tr( "사용 안 함으로 설정된 서비스" ) } );
    connect( stateFilter_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this]( int Index ) {
        serviceProxy_->SetFilter( ServiceListModel::Filter( std::clamp( Index, 0, 4 ) ) );
        updateBar();
    } );
    drivers_ = new fm::ui::Button( tr( "드라이버" ), Bar );
    drivers_->setCompact( true );
    drivers_->setCheckable( true );
    drivers_->setObjectName( "hc.system.drivers" );
    drivers_->setToolTip( tr( "커널·파일 시스템 드라이버를 함께 표시합니다." ) );
    connect( drivers_, &QAbstractButton::toggled, this, [this]( bool Checked ) { SetIncludeDrivers( Checked ); } );
    summary_ = new fm::ui::Label( {}, fm::ui::Label::Meta, Bar );
    summary_->setObjectName( "hc.system.summary" );
    // 거르기는 왼쪽에, 누르면 일이 벌어지는 단추는 오른쪽에 모은다.
    Layout->addWidget( stateFilter_ );
    Layout->addWidget( summary_, 1 );
    Layout->addWidget( drivers_ );
    for( const auto& [Id, Label] : { std::pair{ "hc.service.start", tr( "시작" ) }, std::pair{ "hc.service.stop", tr( "중지" ) }, std::pair{ "hc.service.restart", tr( "다시 시작" ) } } )
    {
        auto* Button = new fm::ui::Button( Label, Bar );
        Button->setCompact( true );
        Button->setObjectName( QString( "hc.system.button." ) + Id );
        connect( Button, &QAbstractButton::clicked, this, [this, Id = QString( Id )] { if( auto* B = Bridge() ) B->ExecuteFrom( this, Id ); } );
        Layout->addWidget( Button );
    }
    hc::ui::UseToolFont( Bar );
}

void CSystemView::configureGrid()
{
    view_->modelController()->setPartialDataUpdatesEnabled(true);
    view_->beginUpdate();
    auto& Options = view_->options();
    Options.setGroupsHeader( false );
    Options.setScrollBarsTransparent( true );
    Options.setAutoCreateColumns( false );
    Options.setColumnMovingEnabled( true );
    Options.setAlternatingRowColors( false );
    Options.setGridLines( Qtitan::LinesNone );
    Options.setModelDecoration( true );
    Options.setRowAutoHeight( false );
    fitListRows( view_ );
    Options.setFocusFrameEnabled( false );
    Options.setShowFocusDecoration( true );
    Options.setKeepFocusedRow( true );
    Options.setFocusFollowsMouse( false );
    Options.setDragEnabled( false );
    Options.setDropEnabled( false );
    Options.setRubberBandSelection( false );
    Options.setShowWaitCursor( false );
    const auto& Colors = fm::style::ThemeManager::instance().colors();
    Options.setBackgroundColor( Colors[fm::style::Token::Surface] );
    // 파일 패널처럼 왼쪽 세로 머리글(빠른 열 구성·행 선택 칸)을 두지 않는다.
    view_->tableOptions().setColumnsQuickCustomization( false );
    view_->tableOptions().setColumnsQuickMenuVisible( false );
    view_->tableOptions().setFrozenPlaceQuickSelection( false );
    view_->tableOptions().setRowFrozenButtonVisible( false );
    view_->tableOptions().setRowsQuickSelection( false );
    // 파일 목록과 같은 커서·표시 방식. 커서가 움직여도(거르기·정렬) 찾기 상자의 키보드 포커스를 빼앗지 않는다
    // (Qtitan HC-QTN-011은 파일 관리자 방식에서만 외부 포커스를 지킨다). 표시는 Space·Insert·Ctrl+클릭.
    view_->setFileManagerMode( true );
    useFileRowFocus( view_ );
    for( const auto& Action : view_->actions() )
    {
        ( void )Action->disconnect();
        Action->setShortcut( {} );
    }
    // narrow 는 양쪽 보기처럼 좁은 자리에서 숫자 열이 쓰는 너비다(0 = width 와 같다).
    // wide 열은 다른 열을 줄이지 않고도 들어갈 때만 앞에서부터 차례로 보인다(fitColumns).
    enum Show { Always, Wide, Never };
    struct Spec { int column; int width; Show show; int narrow = 0; };
    QVector<Spec> Specs;
    const int Role = kind_ == Kind::Processes ? int( ProcessTreeModel::SortRole ) : int( ServiceListModel::SortRole );
    const auto* Model = kind_ == Kind::Processes ? static_cast<QAbstractItemModel*>( processes_ ) : static_cast<QAbstractItemModel*>( services_ );
    if( kind_ == Kind::Processes )
        Specs = { { ProcessTreeModel::Name, 264, Always },              { ProcessTreeModel::Pid, 72, Always, 64 },
                  { ProcessTreeModel::Cpu, 72, Always, 60 },            { ProcessTreeModel::PrivateBytes, 112, Always, 92 },
                  { ProcessTreeModel::WorkingSet, 112, Always, 92 },    { ProcessTreeModel::User, 136, Always },
                  { ProcessTreeModel::Description, 248, Always },       { ProcessTreeModel::Company, 184, Wide },
                  { ProcessTreeModel::Threads, 72, Wide, 64 },          { ProcessTreeModel::Handles, 80, Wide, 72 },
                  { ProcessTreeModel::Session, 56, Never },             { ProcessTreeModel::Priority, 84, Never },
                  { ProcessTreeModel::Integrity, 80, Wide },            { ProcessTreeModel::CommandLine, 320, Wide },
                  { ProcessTreeModel::ImagePath, 300, Never },          { ProcessTreeModel::Io, 90, Never } };
    else
        Specs = { { ServiceListModel::Name, 192, Always },      { ServiceListModel::DisplayName, 296, Always }, { ServiceListModel::State, 88, Always },
                  { ServiceListModel::StartType, 144, Always }, { ServiceListModel::Account, 128, Always },     { ServiceListModel::Pid, 64, Always },
                  { ServiceListModel::Description, 320, Always }, { ServiceListModel::Type, 200, Never },       { ServiceListModel::ImagePath, 360, Wide } };
    const QFontMetrics Metrics( grid_->font() );
    const int Chrome = HeaderChrome( grid_ );
    for( const auto& Item : Specs )
    {
        const auto Caption = Model->headerData( Item.column, Qt::Horizontal, Qt::DisplayRole ).toString();
        auto* Column = static_cast<Qtitan::GridTableColumn*>( view_->addColumn( Item.column, Caption ) );
        const bool Numeric = kind_ == Kind::Processes ? IsNumericColumn( Item.column ) : Item.column == ServiceListModel::Pid;
        // 머리글 글자와 정렬 표시가 잘리지 않는 너비
        const int HeaderWidth = Metrics.horizontalAdvance( Caption ) + Chrome;
        Column->setMinWidth( Numeric ? HeaderWidth : std::max( HeaderWidth, 72 ) );
        const int Narrow = std::max( Item.narrow ? Item.narrow : Item.width, HeaderWidth );
        Column->setWidth( Narrow );
        // 열이 패널 너비를 채운다. 숫자 열은 정한 너비를 지키고, 글자 열이 남는 너비를 이 비율로 나눈다(fitColumns).
        if( Numeric )
            numericWidths_.insert( Item.column, { Narrow, std::max( Item.width, HeaderWidth ) } );
        else
            preferredWidths_.insert( Item.column, Item.width );
        if( Item.show == Wide ) wideColumns_.append( Item.column );
        Column->setVisible( Item.show == Always );
        hc::ui::SetColumnAlignment( Column, ( Numeric ? Qt::AlignRight : Qt::AlignLeft ) | Qt::AlignVCenter );
        Column->dataBinding()->setSortRole( Qt::ItemDataRole( Role ) );
    }
    if( kind_ == Kind::Services )
        if( auto* Name = view_->getColumnByModelColumn( ServiceListModel::Name ) )
            static_cast<Qtitan::GridTableColumn*>( Name )->setSortOrder( Qtitan::SortAscending );
    view_->endUpdate();
}

void CSystemView::ApplyColorScheme( const TyColorScheme& )
{
    // 설정 저장(행 밀도 · 목록 글꼴)은 색 구성 변경으로 알려진다.
    fitListRows( view_ );
    const auto& Colors = fm::style::ThemeManager::instance().colors();
    view_->options().setBackgroundColor( Colors[fm::style::Token::Surface] );
    if( processes_ ) processes_->RefreshColors();
    grid_->viewport()->update();
}

void CSystemView::EnsureKeyboardFocusOnView() const
{
    grid_->viewport()->setFocus( Qt::OtherFocusReason );
    if( missingSelection_.isEmpty() && pendingRows_.isEmpty() && view_->focusedRowIndex() < 0 && view_->getRowCount() > 0 )
        view_->setFocusedRowIndex( 0 );
}

void CSystemView::SetPanelActive( bool Active )
{
    panelActive_ = Active;
    // 파일 목록처럼 활성 패널에서만 커서를 칠한다.
    if( view_->options().showFocusDecoration() != Active )
        view_->options().setShowFocusDecoration( Active );
    grid_->viewport()->update();
}

void CSystemView::updateBackgroundWork()
{
    const bool Pause = paused_ || ( !shown_ && settings_.pauseWhenHidden );
    if( services_ ) services_->SetConfigPaused( Pause );
    if( !processes_ ) return;
    processes_->SetDetailsPaused( Pause );
    if( Pause )
    {
        timer_.stop();
        servicesTimer_.stop();
    }
    else
    {
        if( !timer_.isActive() ) timer_.start();
        if( !servicesTimer_.isActive() ) servicesTimer_.start();
    }
}

void CSystemView::SetShown( bool Shown )
{
    if( shown_ == Shown )
        return;
    shown_ = Shown;
    updateBackgroundWork();
    if( !Shown && settings_.pauseWhenHidden ) clearPendingRefresh();
    if( kind_ == Kind::Services && monitor_ )
    {
        if( !Shown && settings_.pauseWhenHidden ) monitor_->Stop();
        else if( Shown && !paused_ ) startMonitor();
    }
    if( Shown && kind_ == Kind::Processes )
    {
        // 숨겨져 있던 동안의 평균이 아니라 새 기준점에서 다시 잰다.
        resetPending_ = true;
        QTimer::singleShot( 0, this, &CSystemView::sample );
    }
}

void CSystemView::ApplySettings()
{
    settings_ = hc::sys::Settings::Load();
    updateBackgroundWork();
    if( processes_ )
    {
        processes_->SetSettings( settings_ );
        processProxy_->SetOwnOnly( !settings_.allUsers );
        expandProcessSearchResults();
        if( branchStyle_ && branchStyle_->lines_ != settings_.treeLines )
        {
            branchStyle_->lines_ = settings_.treeLines;
            grid_->viewport()->update();
        }
    }
    if( services_ ) services_->SetSettings( settings_ );
    if( interval_ ) interval_->setCurrentIndex( std::max( 0, interval_->findData( settings_.refreshMs ) ) );
    updateBar();
}

void CSystemView::queueRefresh( std::function<void()> Apply )
{
    // The service monitor and process collector return full snapshots. During
    // keyboard input only the newest one needs to reach the grid.
    pendingRefresh_ = std::move( Apply );
    if( refreshApplyTimer_.isActive() ) return;
    refreshWait_.start();
    refreshApplyTimer_.start();
}

void CSystemView::applyRefresh()
{
    const bool RecentInput = lastInput_.isValid() && lastInput_.elapsed() < hc::ui::InputGate::DefaultQuietMs;
    if( refreshWait_.elapsed() < 250 && ( RecentInput || hc::ui::InputGate::Busy() ) ) return;
    refreshApplyTimer_.stop();
    if( auto Apply = std::exchange( pendingRefresh_, {} ) ) Apply();
}

void CSystemView::clearPendingRefresh()
{
    ++refreshGeneration_;
    refreshApplyTimer_.stop();
    pendingRefresh_ = {};
}

void CSystemView::sample()
{
    if( kind_ != Kind::Processes || sampling_ || paused_ || ( !shown_ && settings_.pauseWhenHidden ) || !collector_ )
        return;
    sampling_ = true;
    if( std::exchange( resetPending_, false ) ) collector_->Reset();
    collector_->SetMethod( settings_.cycleCpu ? hc::system::CpuMethod::Auto : hc::system::CpuMethod::Time );
    // 작업자는 수집기를 공유해 붙잡는다. 보기가 먼저 사라져도 작업자가 끝날 때까지 수집기는 살아 있다.
    hc::sys::RunAsync( this,
                       [Collector = collector_] {
                           hc::system::Snapshot Value;
                           Collector->Sample( Value );
                           return Value;
                       },
                       [this, Generation = refreshGeneration_]( hc::system::Snapshot Value ) {
                           sampling_ = false;
                           if( Generation != refreshGeneration_ || Value.processes.empty() ) return;
                           queueRefresh( [this, Value = std::move( Value )] {
                               processes_->Apply( Value );
                               if( !expandedOnce_ && processes_->ProcessCount() > 0 )
                               {
                                   if( pendingRows_.isEmpty() ) view_->expandAll();
                                   expandedOnce_ = true;
                                   if( view_->focusedRowIndex() < 0 && view_->getRowCount() > 0 )
                                       view_->setFocusedRowIndex( 0 );
                               }
                               restoreRows();
                               updateBar();
                               emit sigSummaryChanged();
                           } );
                       } );
}

void CSystemView::updateNotice()
{
    if( !missingSelection_.isEmpty() )
    {
        noticeRow_->show();
        notice_->setText( missingSelection_ );
        return;
    }
    noticeRow_->setVisible( !hc::permissions::Elevated() );
    auto Text = hc::sys::AdminStatus();
    if( !hc::sys::AdminSessionConnected() )
        Text += kind_ == Kind::Processes ? tr( " 일부 프로세스의 상세 정보와 제어가 제한될 수 있습니다." )
                                         : tr( " 서비스 제어와 설정 변경에 필요한 경우 승인을 요청합니다." );
    notice_->setText( Text );
}

void CSystemView::updateBar()
{
    if( kind_ == Kind::Processes )
    {
        const auto& Totals = processes_->Totals();
        auto Text = tr( "프로세스 %1 · 스레드 %2 · 핸들 %3" ).arg( processes_->ProcessCount() ).arg( QLocale().toString( Totals.threadCount ) ).arg( QLocale().toString( Totals.handleCount ) );
        if( Totals.cpu >= 0 ) Text += tr( " · CPU %1 %" ).arg( Totals.cpu, 0, 'f', 0 );
        if( Totals.physicalTotal ) Text += tr( " · 메모리 %1 / %2" ).arg( hc::sys::FormatBytes( Totals.physicalUsed ), hc::sys::FormatBytes( Totals.physicalTotal ) );
        summary_->setText( Text );
        if( searchRow_ )
        {
            searchRow_->setVisible( !processProxy_->Text().isEmpty() );
            searchStatus_->setText( tr( "일치 %1 / %2" ).arg( processProxy_->MatchCount() ).arg( processes_->ProcessCount() ) );
        }
        if( pause_ ) { QSignalBlocker Block( pause_ ); pause_->setChecked( paused_ ); }
        return;
    }
    using F = ServiceListModel::Filter;
    const QStringList Labels{ tr( "전체 %1" ).arg( services_->Count( F::All ) ), tr( "실행 중 %1" ).arg( services_->Count( F::Running ) ),
                              tr( "중지됨 %1" ).arg( services_->Count( F::Stopped ) ), tr( "오류 중지 %1" ).arg( services_->Count( F::Problem ) ),
                              tr( "사용 안 함 %1" ).arg( services_->Count( F::Disabled ) ) };
    if( Labels != stateLabels_ )
    {
        stateLabels_ = Labels;
        stateFilter_->setItems( Labels );
    }
    summary_->setText( serviceProxy_->Text().isEmpty() ? QString{} : tr( "일치 %1" ).arg( serviceProxy_->rowCount() ) );
}

void CSystemView::SetSearch( const QString& Text )
{
    if( Search() == Text.trimmed() ) return;
    lastInput_.start();
    if( processProxy_ )
    {
        if( processProxy_->SetText( Text ) ) expandProcessSearchResults();
    }
    if( serviceProxy_ ) serviceProxy_->SetText( Text );
    updateBar();
    emit sigSummaryChanged();
}

void CSystemView::expandProcessSearchResults()
{
    // Qtitan의 expandAll()은 그룹만 펼친다. 검색에 남은 트리 가지를 모든 깊이에서 펼친다.
    if( !processProxy_->Text().isEmpty() && !processes_->Flat() )
        view_->expandToLevel( std::numeric_limits<int>::max() );
}

QString CSystemView::Search() const
{
    return processProxy_ ? processProxy_->Text() : serviceProxy_ ? serviceProxy_->Text() : QString{};
}

void CSystemView::SetFlat( bool Flat )
{
    if( !processes_ )
        return;
    autoFlat_ = false;
    // 트리에는 숫자 열 정렬을 두지 않는다. 형제끼리만 비교하므로 바쁜 프로세스가 조상의 순위에 묶여 묻힌다.
    if( !Flat && IsNumericColumn( primarySort().column ) )
        restoreTreeSort();
    applyFlat( Flat );
    updateAutoFlatTag();
}

bool CSystemView::Flat() const { return processes_ && processes_->Flat(); }

void CSystemView::applyFlat( bool Flat )
{
    if( processes_->Flat() == Flat )
        return;
    const auto Current = CurrentProcess();
    processes_->SetFlat( Flat );
    if( mode_ ) { QSignalBlocker Block( mode_ ); mode_->setCurrentIndex( Flat ? 1 : 0 ); }
    view_->expandAll();
    expandProcessSearchResults();
    if( Current ) SelectProcessKey( Current->key );
    emit sigSummaryChanged();
}

CSystemView::SortKey CSystemView::primarySort() const
{
    // 머리글 클릭은 정렬을 지우고 새로 더하며, Shift+클릭은 뒤에 붙인다. 첫 규칙이 주 정렬이다.
    const auto* Rules = view_->modelController()->sortRules();
    const auto* Rule = Rules && Rules->sortRulesCount() > 0 ? Rules->sortRule( 0 ) : nullptr;
    if( !Rule || !Rule->dataBinding )
        return {};
    return { Rule->dataBinding->column(), int( Rule->order ) };
}

void CSystemView::applySortMode()
{
    if( !processes_ )
        return;
    const auto Sort = primarySort();
    if( IsNumericColumn( Sort.column ) )
    {
        if( !processes_->Flat() )
        {
            autoFlat_ = true;
            applyFlat( true );
        }
    }
    else
    {
        if( !processes_->Flat() )
            treeSort_ = Sort;
        // 자동 전환의 이유(숫자 열 정렬)가 사라졌다. 지금 정렬을 트리에 그대로 쓴다.
        if( std::exchange( autoFlat_, false ) )
        {
            treeSort_ = Sort;
            applyFlat( false );
        }
    }
    updateAutoFlatTag();
}

void CSystemView::restoreTreeSort()
{
    view_->beginUpdate();
    for( int Index = 0; Index < view_->getColumnCount(); ++Index )
        if( auto* Column = static_cast<Qtitan::GridTableColumn*>( view_->getColumn( Index ) ); Column->sortOrder() != Qtitan::SortNone )
            Column->setSortOrder( Qtitan::SortNone );
    if( treeSort_.column >= 0 && treeSort_.order != Qtitan::SortNone )
        if( auto* Column = static_cast<Qtitan::GridTableColumn*>( view_->getColumnByModelColumn( treeSort_.column ) ) )
            Column->setSortOrder( Qtitan::SortOrder( treeSort_.order ) );
    view_->endUpdate();
}

void CSystemView::fitColumns()
{
    // Qtitan의 열 자동 너비는 줄인 너비를 열에 그대로 써 두어, 한 번 좁아지면(창을 띄우기 전의 작은 영역 포함)
    // 글자 열의 비율을 잃었다(사용자 열이 설명 열만큼 넓어졌다). 너비를 직접 나눈다.
    // 자리가 넉넉하면 열마다 정한 너비를 주고 남는 너비를 글이 긴 열에 몰아 준다. 모자라면 글자 열을 비율로 줄인다.
    const int Area = grid_->viewport()->width();
    if( Area <= 0 || fitting_ )
        return;
    const auto At = [this]( int Model ) { return static_cast<Qtitan::GridTableColumn*>( view_->getColumnByModelColumn( Model ) ); };
    // 사용자가 끌어 바꾼 열을 먼저 가려낸다. 마지막으로 맞춘 너비와 다르면 사용자가 바꾼 것이다.
    int Shown = 0, Wanted = 0;
    QVector<int> Dragged;
    for( auto It = fittedWidths_.cbegin(); It != fittedWidths_.cend(); ++It )
    {
        const int Width = At( It.key() )->width();
        if( It.value() != Width ) Dragged.append( It.key() );
        if( preferredWidths_.contains( It.key() ) ) { Shown += Width; Wanted += preferredWidths_.value( It.key() ); }
    }
    bool Text = false;
    for( const int Model : Dragged )
        if( numericWidths_.contains( Model ) ) userWidths_.insert( Model, At( Model )->width() );
        else if( squeezed_ ) Text = true;
        // 남는 너비를 받던 열은 늘어난 너비가 아니라 바뀐 비율만큼만 기준을 옮긴다.
        else if( stretched_.contains( Model ) )
            preferredWidths_[Model] = std::max( 1, int( qint64( preferredWidths_[Model] ) * At( Model )->width() / std::max( 1, fittedWidths_.value( Model ) ) ) );
        else preferredWidths_[Model] = At( Model )->width();
    // 줄어든 상태에서 끌었으면 지금의 비율을 새 기준으로 삼되, 넓을 때의 합은 그대로 둔다.
    if( Text && Shown > 0 )
        for( auto It = fittedWidths_.cbegin(); It != fittedWidths_.cend(); ++It )
            if( preferredWidths_.contains( It.key() ) ) preferredWidths_[It.key()] = std::max( 1, int( qint64( At( It.key() )->width() ) * Wanted / Shown ) );

    const auto Preferred = [&]( int Model ) {
        return numericWidths_.contains( Model ) ? userWidths_.value( Model, numericWidths_.value( Model ).second )
                                                : std::max( preferredWidths_.value( Model ), At( Model )->minWidth() );
    };
    fitting_ = true;
    view_->beginUpdate();
    int  Need = 0;
    for( int Index = 0; Index < view_->getColumnCount(); ++Index )
        if( const int Model = static_cast<Qtitan::GridTableColumn*>( view_->getColumn( Index ) )->dataBinding()->column(); !wideColumns_.contains( Model ) && At( Model )->isVisible() )
            Need += Preferred( Model );
    bool Fits = true;
    for( const int Model : wideColumns_ )
    {
        Fits = Fits && Need + Preferred( Model ) <= Area;
        // 정렬 기준으로 쓰는 열은 좁아져도 남긴다. 무엇으로 정렬했는지 알 수 없게 되기 때문이다.
        const bool Visible = Fits || At( Model )->sortOrder() != Qtitan::SortNone;
        if( At( Model )->isVisible() != Visible ) At( Model )->setVisible( Visible );
        if( Visible ) Need += Preferred( Model );
    }
    squeezed_ = Need > Area;
    stretched_.clear();
    const auto Shows = [&]( int Model ) { return At( Model )->isVisible(); };
    if( kind_ == Kind::Processes ) stretched_ = { Shows( ProcessTreeModel::CommandLine ) ? int( ProcessTreeModel::CommandLine ) : int( ProcessTreeModel::Description ) };
    else stretched_ = { ServiceListModel::Description, ServiceListModel::ImagePath };
    stretched_.removeIf( [&]( int Model ) { return !Shows( Model ); } );

    QVector<Qtitan::GridTableColumn*> Free;
    int Rest = Area;
    for( int Index = 0; Index < view_->getColumnCount(); ++Index )
    {
        auto* Column = static_cast<Qtitan::GridTableColumn*>( view_->getColumn( Index ) );
        const int Model = Column->dataBinding()->column();
        if( !Column->isVisible() ) continue;
        if( numericWidths_.contains( Model ) )
            Column->setWidth( userWidths_.value( Model, squeezed_ ? numericWidths_.value( Model ).first : numericWidths_.value( Model ).second ) );
        else if( squeezed_ || stretched_.contains( Model ) ) { Free.append( Column ); continue; }
        else Column->setWidth( Preferred( Model ) );
        Rest -= Column->width();
    }
    // 최소 너비에 걸리는 열을 하나씩 빼고, 남는 너비를 나머지 열에 비율로 나눈다(나머지 픽셀은 마지막 열에).
    for( bool Clamped = true; Clamped && !Free.isEmpty(); )
    {
        Clamped = false;
        qint64 Weight = 0;
        for( auto* Column : Free )
            Weight += std::max( 1, preferredWidths_.value( Column->dataBinding()->column() ) );
        int Left = Rest;
        for( int Index = 0; Index < Free.size(); ++Index )
        {
            auto* Column = Free[Index];
            const qint64 Share = std::max( 1, preferredWidths_.value( Column->dataBinding()->column() ) );
            const int Want = Index + 1 == Free.size() ? Left : int( qint64( Left ) * Share / Weight );
            Left -= Want;
            Weight -= Share;
            Column->setWidth( std::max( 1, Want ) );
            if( Column->width() > Want )
            {
                Rest -= Column->width();
                Free.removeAt( Index );
                Clamped = true;
                break;
            }
        }
    }
    view_->endUpdate();
    fittedWidths_.clear();
    for( int Index = 0; Index < view_->getColumnCount(); ++Index )
        if( auto* Column = static_cast<Qtitan::GridTableColumn*>( view_->getColumn( Index ) ); Column->isVisible() )
            fittedWidths_.insert( Column->dataBinding()->column(), Column->width() );
    fitting_ = false;
}

void CSystemView::updateAutoFlatTag()
{
    if( !autoFlatTag_ )
        return;
    if( autoFlat_ )
        autoFlatTag_->setText( tr( "%1 정렬로 자동 전환" ).arg( processes_->headerData( primarySort().column, Qt::Horizontal, Qt::DisplayRole ).toString() ) );
    autoFlatTag_->setVisible( autoFlat_ );
}

void CSystemView::SetIncludeDrivers( bool Include )
{
    includeDrivers_ = Include;
    if( drivers_ ) { QSignalBlocker Block( drivers_ ); drivers_->setChecked( Include ); }
    if( monitor_ )
    {
        refreshApplyTimer_.stop();
        pendingRefresh_ = {};
        monitor_->SetIncludeDrivers( Include );
    }
    emit sigSummaryChanged();
}

void CSystemView::startMonitor()
{
    // 감시 스레드의 알림은 GUI 스레드로 옮겨 적용한다. 보기가 사라졌으면 버린다.
    clearPendingRefresh();
    const QPointer<CSystemView> Self( this );
    monitor_->Start( includeDrivers_, [Self, Generation = refreshGeneration_]( std::vector<hc::system::ServiceStatusInfo> List ) {
        QMetaObject::invokeMethod( qApp, [Self, Generation, List = std::move( List )]() mutable {
            if( !Self || Generation != Self->refreshGeneration_ ) return;
            Self->queueRefresh( [Self, List = std::move( List )]() mutable {
                if( !Self->includeDrivers_ ) std::erase_if( List, []( const auto& Item ) { return Item.driver; } );
                Self->services_->Apply( std::move( List ) );
                Self->restoreRows();
            } );
        }, Qt::QueuedConnection );
    } );
}

void CSystemView::TogglePause()
{
    paused_ = !paused_;
    updateBackgroundWork();
    if( paused_ ) clearPendingRefresh();
    if( !paused_ && collector_ )
    {
        resetPending_ = true;
        QTimer::singleShot( 0, this, &CSystemView::sample );
    }
    if( monitor_ )
    {
        if( paused_ ) monitor_->Stop();
        else startMonitor();
    }
    updateBar();
    emit sigSummaryChanged();
}

void CSystemView::Refresh()
{
    if( kind_ == Kind::Processes )
    {
        if( paused_ ) TogglePause();
        else sample();
    }
    else
    {
        if( monitor_ ) monitor_->RequestRefresh();
        services_->ReloadConfig();
        emit sigServiceInvalidated( {} );
    }
}

void CSystemView::RefreshServices( const QStringList& Names, bool Configuration )
{
    if( !services_ || Names.isEmpty() ) return;
    if( monitor_ ) monitor_->RequestRefresh();
    if( Configuration ) services_->ReloadConfig( Names );
    emit sigServiceInvalidated( Names );
}

QModelIndex CSystemView::sourceIndex( const QModelIndex& ViewIndex ) const
{
    if( !ViewIndex.isValid() )
        return {};
    if( processProxy_ ) return processProxy_->mapToSource( ViewIndex );
    if( serviceProxy_ ) return serviceProxy_->mapToSource( ViewIndex );
    return ViewIndex;
}

QModelIndex CSystemView::focusedSource() const
{
    const auto Row = view_->focusedRow();
    return Row.isValid() ? sourceIndex( Row.modelIndex( 0 ) ) : QModelIndex{};
}

ProcessRef CSystemView::refOf( const hc::sys::ProcessNode& Node ) const
{
    ProcessRef Ref;
    Ref.key = Node.key;
    Ref.name = QString::fromStdWString( hc::system::ProcessDisplayName( Node.sample ) );
    Ref.image = Node.image;
    Ref.commandLine = Node.commandLine;
    Ref.parentPid = Node.sample.parentPid;
    Ref.basePriority = Node.sample.basePriority;
    Ref.suspended = Node.sample.suspended;
    Ref.critical = Node.critical;
    Ref.opened = Node.opened;
    Ref.priorityClass = Node.priorityClass;
    return Ref;
}

std::optional<ProcessRef> CSystemView::CurrentProcess() const
{
    if( !processes_ || !missingSelection_.isEmpty() || !pendingRows_.isEmpty() || restoringRows_ )
        return {};
    const auto* Node = processes_->Node( focusedSource() );
    if( !Node || Node->pseudo )
        return {};
    return refOf( *Node );
}

QVector<ProcessRef> CSystemView::SelectedProcesses() const
{
    QVector<ProcessRef> Result;
    if( !processes_ || !missingSelection_.isEmpty() || !pendingRows_.isEmpty() || restoringRows_ )
        return Result;
    auto* Selection = view_->selection();
    for( const auto& Index : Selection ? Selection->selectedRowIndexes() : QModelIndexList{} )
        if( const auto* Node = processes_->Node( sourceIndex( Index ) ); Node && !Node->pseudo )
            Result.append( refOf( *Node ) );
    if( Result.isEmpty() )
        if( const auto Current = CurrentProcess() ) Result.append( *Current );
    return Result;
}

QVector<ProcessRef> CSystemView::TreeOf( const hc::system::ProcessKey& Root ) const
{
    QVector<ProcessRef> Result;
    if( processes_ )
        for( const auto* Node : processes_->Descendants( Root ) )
            Result.append( refOf( *Node ) );
    return Result;
}

QString CSystemView::CurrentService() const
{
    if( !services_ || !missingSelection_.isEmpty() || !pendingRows_.isEmpty() || restoringRows_ )
        return {};
    return focusedSource().data( ServiceListModel::NameRole ).toString();
}

QStringList CSystemView::SelectedServices() const
{
    QStringList Result;
    if( !services_ || !missingSelection_.isEmpty() || !pendingRows_.isEmpty() || restoringRows_ )
        return Result;
    auto* Selection = view_->selection();
    for( const auto& Index : Selection ? Selection->selectedRowIndexes() : QModelIndexList{} )
        Result.append( sourceIndex( Index ).data( ServiceListModel::NameRole ).toString() );
    if( Result.isEmpty() && !CurrentService().isEmpty() )
        Result.append( CurrentService() );
    return Result;
}

const hc::sys::ServiceRow* CSystemView::ServiceRow( const QString& Name ) const
{
    return services_ ? services_->Row( services_->IndexOfName( Name ) ) : nullptr;
}

void CSystemView::SelectProcess( quint32 Pid )
{
    if( !processes_ )
        return;
    const auto* Node = processes_->FindPid( Pid );
    if( Node ) SelectProcessKey( Node->key );
}

void CSystemView::SelectProcessKey( const hc::system::ProcessKey& Key )
{
    const auto Proxy = processProxy_->mapFromSource( processes_->IndexOf( Key ) );
    if( !Proxy.isValid() )
        return;
    for( auto Parent = Proxy.parent(); Parent.isValid(); Parent = Parent.parent() )
        view_->expand( Parent );
    const auto Row = view_->getRow( Proxy );
    if( Row.isValid() )
    {
        resumeSelection();
        view_->setFocusedRowIndex( Row.rowIndex() );
        view_->scrollToIndex( Proxy, false );
    }
}

void CSystemView::SelectService( const QString& Name )
{
    if( !services_ )
        return;
    const auto Proxy = serviceProxy_->mapFromSource( services_->index( services_->IndexOfName( Name ), 0 ) );
    const auto Row = view_->getRow( Proxy );
    if( Row.isValid() )
    {
        resumeSelection();
        view_->setFocusedRowIndex( Row.rowIndex() );
        view_->scrollToIndex( Proxy, false );
    }
}

void CSystemView::SelectServiceByPid( quint32 Pid )
{
    if( !services_ )
        return;
    for( int Row = 0; Row < services_->rowCount(); ++Row )
        if( services_->Row( Row )->status.pid == Pid )
        {
            SelectService( QString::fromStdWString( services_->Row( Row )->status.name ) );
            return;
        }
}

QPoint CSystemView::CursorPoint() const
{
    return grid_->viewport()->mapToGlobal( QPoint( 48, std::min( grid_->viewport()->height() / 2, 80 ) ) );
}

bool CSystemView::HasDenied() const { return false; }

int CSystemView::VisibleRowCount() const { return view_->getRowCount(); }

bool CSystemView::CursorExpanded() const
{
    const auto Row = view_->focusedRow();
    return Row.isValid() && view_->modelController()->isRowExpanded( Row );
}

void CSystemView::ShowContextMenu( QPoint Global )
{
    auto* B = Bridge();
    if( !B )
        return;
    auto* Owner = B->For(this);
    if (!Owner) return;
    CommandScope Origin(*B, {Owner});
    QMenu Menu( this );
    Menu.setObjectName( "hc.system.contextMenu" );
    const auto Add = [&]( QMenu* Target, const char* Id ) { if( auto* Action = B->Action( Id ) ) Target->addAction( Action ); };
    if( kind_ == Kind::Processes )
    {
        const auto Current = CurrentProcess();
        auto* Environment = Menu.addAction(tr("환경 변수 비교")); Environment->setEnabled(Current.has_value());
        Environment->setObjectName("hc.process.environment");
        connect(Environment, &QAction::triggered, this, [B, Current] {
            if (Current) B->ExecuteSystemCommand("hc.navigate.systemEnvironment", QVariantMap{{"pid", Current->key.pid}, {"created", QString::number(Current->key.createTime)}});
        });
        Add( &Menu, "hc.process.properties" );
        Add( &Menu, "hc.process.openLocation" );
        Add( &Menu, "hc.process.openLocationNewTab" );
        Add( &Menu, "hc.system.followLocation" );
        Add( &Menu, "hc.process.switchToWindow" );
        Menu.addSeparator();
        Add( &Menu, "hc.process.suspendToggle" );
        auto* Priority = Menu.addMenu( tr( "우선순위(&P)" ) );
        Priority->setObjectName( "hc.system.priorityMenu" );
        for( const auto Class : { REALTIME_PRIORITY_CLASS, HIGH_PRIORITY_CLASS, ABOVE_NORMAL_PRIORITY_CLASS, NORMAL_PRIORITY_CLASS, BELOW_NORMAL_PRIORITY_CLASS, IDLE_PRIORITY_CLASS } )
        {
            auto* Item = Priority->addAction( hc::sys::PriorityText( Class ) );
            Item->setCheckable( true );
            Item->setChecked( Current && Current->priorityClass == Class );
            connect( Item, &QAction::triggered, this, [B, Class] { B->ExecuteSystemCommand( "hc.process.priority", int( Class ) ); } );
        }
        Add( &Menu, "hc.process.efficiencyMode" );
        Menu.addSeparator();
        Add( &Menu, "hc.process.terminate" );
        Add( &Menu, "hc.process.terminateTree" );
        Add( &Menu, "hc.process.restart" );
        Menu.addSeparator();
        auto* Copy = Menu.addMenu( tr( "복사(&C)" ) );
        for( const auto& [Field, Label] : { std::pair{ "name", tr( "이름" ) }, std::pair{ "pid", tr( "PID" ) }, std::pair{ "commandLine", tr( "명령줄" ) },
                                            std::pair{ "image", tr( "이미지 경로" ) }, std::pair{ "row", tr( "행 전체" ) } } )
            connect( Copy->addAction( Label ), &QAction::triggered, this, [B, Field = QString( Field )] { B->ExecuteSystemCommand( "hc.process.copy", Field ); } );
        Add( &Menu, "hc.process.showServices" );
        Add( &Menu, "hc.process.searchOnline" );
    }
    else
    {
        Add( &Menu, "hc.service.properties" );
        Add( &Menu, "hc.service.openLocation" );
        Add( &Menu, "hc.service.openLocationNewTab" );
        Add( &Menu, "hc.system.followLocation" );
        Menu.addSeparator();
        Add( &Menu, "hc.service.start" );
        Add( &Menu, "hc.service.stop" );
        Add( &Menu, "hc.service.restart" );
        Add( &Menu, "hc.service.pauseToggle" );
        auto* Start = Menu.addMenu( tr( "시작 유형(&T)" ) );
        for( const auto& [Type, Label] : { std::pair{ "auto", tr( "자동" ) }, std::pair{ "autoDelayed", tr( "자동(지연된 시작)" ) }, std::pair{ "manual", tr( "수동" ) },
                                           std::pair{ "disabled", tr( "사용 안 함" ) } } )
            connect( Start->addAction( Label ), &QAction::triggered, this, [B, Type = QString( Type )] { B->ExecuteSystemCommand( "hc.service.startType", Type ); } );
        Menu.addSeparator();
        Add( &Menu, "hc.service.showProcess" );
        auto* Copy = Menu.addMenu( tr( "복사(&C)" ) );
        for( const auto& [Field, Label] : { std::pair{ "name", tr( "서비스 이름" ) }, std::pair{ "displayName", tr( "표시 이름" ) }, std::pair{ "image", tr( "실행 파일" ) },
                                            std::pair{ "row", tr( "행 전체" ) } } )
            connect( Copy->addAction( Label ), &QAction::triggered, this, [B, Field = QString( Field )] { B->ExecuteSystemCommand( "hc.service.copy", Field ); } );
        Add( &Menu, "hc.service.toggleDrivers" );
    }
    Menu.exec( Global.isNull() ? CursorPoint() : Global );
}

QJsonObject CSystemView::CaptureState() const
{
    QJsonObject State{ { "kind", KindKey( kind_ ) } };
    if( processes_ )
    {
        State["flat"] = processes_->Flat();
        State["autoFlat"] = autoFlat_;
        State["treeSort"] = QJsonObject{ { "column", treeSort_.column }, { "order", treeSort_.order } };
        State["searchScopes"] = processProxy_->Scopes();
        State["keepAncestors"] = processProxy_->KeepAncestors();
    }
    else
    {
        State["drivers"] = includeDrivers_;
        State["stateFilter"] = stateFilter_ ? stateFilter_->currentIndex() : 0;
    }
    State["search"] = Search();
    if( !pendingRows_.isEmpty() ) State["rows"] = pendingRows_;
    if( !view_ || !view_->getColumnCount() || !view_->modelController() ) return State;
    QJsonArray Columns;
    for( int Index = 0; Index < view_->getColumnCount(); ++Index )
    {
        auto* Column = static_cast<Qtitan::GridTableColumn*>( view_->getColumn( Index ) );
        if( !Column || !Column->dataBinding() ) continue;
        // 글자 열은 패널 너비에 맞춘 값이 아니라 비율의 기준(선호 너비)을 남긴다. 좁을 때 저장해도 비율을 잃지 않는다.
        const int Model = Column->dataBinding()->column();
        // 숫자 열은 사용자가 바꾼 너비만 남긴다. 나머지는 자리에 맞춰 다시 정한다.
        Columns.append( QJsonObject{ { "column", Model }, { "width", preferredWidths_.value( Model, userWidths_.value( Model ) ) }, { "visible", Column->isVisible() },
                                     { "order", Column->visualIndex() }, { "sort", int( Column->sortOrder() ) } } );
    }
    State["columns"] = Columns;
    if( pendingRows_.isEmpty() && missingSelection_.isEmpty() && view_->getRowCount() )
    {
        QJsonArray Expanded, Selected;
        if( processes_ && !Flat() )
            for( int I = 0; I < view_->getRowCount(); ++I )
            {
                const auto Row = view_->getRow( I );
                if( Row.isValid() && view_->modelController()->isRowExpanded( Row ) )
                    Expanded.append( rowIdentity( Row.modelIndex( 0 ) ) );
            }
        if( auto* Selection = view_->selection() )
            for( const auto& Index : Selection->selectedRowIndexes() ) Selected.append( rowIdentity( Index ) );
        const auto Row = view_->focusedRow();
        State["rows"] = QJsonObject{{"cursor", Row.isValid() ? rowIdentity( Row.modelIndex( 0 ) ) : QJsonObject{}},
                                    {"selected", Selected}, {"open", Expanded}, {"scroll", view_->verticalScrollBar()->value()}};
    }
    return State;
}

void CSystemView::RestoreState( const QJsonObject& State )
{
    if( processes_ )
    {
        if( State.contains( "flat" ) ) SetFlat( State["flat"].toBool() );
        if( State.contains( "searchScopes" ) ) searchScope_->setCurrentIndex( std::max( 0, searchScope_->findData( State["searchScopes"].toInt() ) ) );
        if( State.contains( "keepAncestors" ) ) keepAncestors_->setChecked( State["keepAncestors"].toBool(hc::defaults::DefaultValue("workspace/keepAncestors").toBool()) );
    }
    else
    {
        if( State.contains( "drivers" ) ) SetIncludeDrivers( State["drivers"].toBool() );
        if( State.contains( "stateFilter" ) && stateFilter_ ) stateFilter_->setCurrentIndex( std::clamp( State["stateFilter"].toInt(), 0, 4 ) );
    }
    view_->beginUpdate();
    for( const auto& Value : State["columns"].toArray() )
    {
        const auto Item = Value.toObject();
        auto* Column = static_cast<Qtitan::GridTableColumn*>( view_->getColumnByModelColumn( Item["column"].toInt( -1 ) ) );
        if( !Column ) continue;
        // 자리에 따라 나타나는 열은 저장된 표시 여부를 따르지 않는다.
        if( !wideColumns_.contains( Item["column"].toInt() ) ) Column->setVisible( Item["visible"].toBool(hc::defaults::DefaultValue("workspace/columnVisible").toBool()) );
        const int Sort = Item["sort"].toInt();
        if( Sort >= 0 && Sort <= 2 ) Column->setSortOrder( Qtitan::SortOrder( Sort ) );
    }
    view_->endUpdate();
    // 저장된 너비를 기준으로 삼아 지금 패널 너비에 다시 맞춘다.
    fittedWidths_.clear();
    userWidths_.clear();
    for( const auto& Value : State["columns"].toArray() )
    {
        const auto Item = Value.toObject();
        const int  Model = Item["column"].toInt( -1 ), Width = std::min( Item["width"].toInt(), 2000 );
        if( Width < 24 ) continue;
        if( preferredWidths_.contains( Model ) ) preferredWidths_[Model] = Width;
        // 예전 작업공간은 손대지 않은 숫자 열도 그때의 기본 너비로 적어 두었다.
        else if( const auto Known = numericWidths_.constFind( Model ); Known != numericWidths_.cend() && Width != Known->first && Width != Known->second )
            userWidths_.insert( Model, Width );
    }
    fitTimer_.start();
    // 저장 당시 숫자 열 정렬로 목록이 되어 있었으면 그 상태를 잇는다. 정렬과 맞지 않으면 applySortMode가 바로잡는다.
    if( processes_ )
    {
        const auto Tree = State["treeSort"].toObject();
        const int Order = Tree["order"].toInt();
        if( Tree.contains( "column" ) && !IsNumericColumn( Tree["column"].toInt( -1 ) ) && Order >= 0 && Order <= 2 )
            treeSort_ = { Tree["column"].toInt( -1 ), Order };
        autoFlat_ = State["autoFlat"].toBool() && processes_->Flat();
        updateAutoFlatTag();
    }
    SetSearch( State["search"].toString() );
    resumeSelection();
    pendingRows_ = State["rows"].toObject();
    restoreRows();
}

QJsonObject CSystemView::rowIdentity( const QModelIndex& Index ) const
{
    const auto Source = sourceIndex( Index );
    if( services_ ) return {{"service", Source.data( ServiceListModel::NameRole ).toString()}};
    const auto* Node = processes_->Node( Source );
    if( !Node || Node->pseudo ) return {};
    return {{"pid", qint64( Node->key.pid )}, {"created", QString::number( Node->key.createTime )}, {"name", Node->name}};
}

QModelIndex CSystemView::rowFor( const QJsonObject& Identity ) const
{
    if( services_ )
    {
        const int I = services_->IndexOfName( Identity["service"].toString() );
        return I < 0 ? QModelIndex{} : serviceProxy_->mapFromSource( services_->index( I, 0 ) );
    }
    const auto Pid = Identity["pid"].toInteger( -1 );
    const auto Created = Identity["created"].toString().toULongLong();
    if( Pid < 0 || Pid > UINT32_MAX || !Created ) return {};
    const hc::system::ProcessKey Key{quint32( Pid ), Created};
    const auto* Node = processes_->Find( Key );
    if( !Node || Node->exiting || Node->key != Key ) return {};
    return processProxy_->mapFromSource( processes_->IndexOf( Key ) );
}

void CSystemView::restoreRows()
{
    if( pendingRows_.isEmpty() || restoringRows_ || ( processes_ ? !processes_->ProcessCount() : !services_->rowCount() ) ) return;
    restoringRows_ = true;
    const auto Rows = std::exchange( pendingRows_, QJsonObject{} );
    if( processes_ && !Flat() )
    {
        // Qtitan의 collapseAll은 그룹에만 작용하므로 실제 트리 행을 아래에서부터 접는다.
        for( int I = view_->getRowCount() - 1; I >= 0; --I )
        {
            const auto Row = view_->getRow( I );
            if( Row.isValid() && view_->modelController()->isRowExpanded( Row ) ) view_->collapseRow( Row );
        }
        for( const auto& Entry : Rows["open"].toArray() )
            if( const auto Index = rowFor( Entry.toObject() ); Index.isValid() ) view_->expand( Index );
    }
    const auto Cursor = Rows["cursor"].toObject();
    const auto Index = rowFor( Cursor );
    view_->deselectAll();
    if( !Cursor.isEmpty() && !Index.isValid() )
    {
        // 그리드가 새 표본의 첫 행으로 커서를 옮겨도 명령의 대상으로 돌려주지 않는다.
        view_->options().setKeepFocusedRow( false );
        view_->setFocusedRowIndex( -1 );
        missingSelection_ = processes_ ? tr( "보던 %1 (PID %2)는 끝났습니다" ).arg( Cursor["name"].toString() ).arg( Cursor["pid"].toInteger() )
                                       + "\n" + tr( "엉뚱한 프로세스를 끝내지 않도록, 이름이 같아도 다른 것을 대신 고르지 않습니다." )
                                      : tr( "보던 서비스(%1)를 찾을 수 없습니다." ).arg( Cursor["service"].toString() );
        if( processes_ )
        {
            const hc::system::ProcessKey Key{quint32( Cursor["pid"].toInteger() ), Cursor["created"].toString().toULongLong()};
            if( const auto* Node = processes_->Find( Key ); Node && !Node->exiting && Node->key == Key && Key.createTime )
                missingSelection_ = tr( "보던 %1 (PID %2)는 현재 거르기 조건에 맞지 않습니다." ).arg( Node->name ).arg( Key.pid );
        }
        else if( services_->IndexOfName( Cursor["service"].toString() ) >= 0 )
            missingSelection_ = tr( "보던 서비스(%1)는 현재 거르기 조건에 맞지 않습니다." ).arg( Cursor["service"].toString() );
        updateNotice();
    }
    else
    {
        if( Index.isValid() )
        {
            QModelIndexList Ancestors;
            for( auto Parent = Index.parent(); Parent.isValid(); Parent = Parent.parent() ) Ancestors.prepend( Parent );
            for( const auto& Parent : Ancestors ) view_->expand( Parent );
            const auto Row = view_->getRow( Index );
            if( Row.isValid() ) view_->setFocusedRowIndex( Row.rowIndex() );
        }
        view_->deselectAll();
        for( const auto& Entry : Rows["selected"].toArray() )
        {
            const auto Selected = rowFor( Entry.toObject() );
            if( !Selected.isValid() ) continue;
            const auto Row = view_->getRow( Selected );
            if( Row.isValid() ) view_->selectRow( Row.rowIndex() );
        }
    }
    view_->verticalScrollBar()->setValue( Rows["scroll"].toInt() );
    restoringRows_ = false;
    emit sigCursorChanged();
}

void CSystemView::resumeSelection()
{
    pendingRows_ = {};
    if( missingSelection_.isEmpty() ) return;
    view_->options().setKeepFocusedRow( true );
    missingSelection_.clear();
    updateNotice();
}

QString CSystemView::PathText() const
{
    if( kind_ == Kind::Processes )
    {
        auto Text = tr( "프로세스 — %1 · %2" ).arg( settings_.allUsers ? tr( "모든 사용자" ) : tr( "현재 사용자" ), Flat() ? tr( "목록" ) : tr( "트리" ) );
        if( !Search().isEmpty() ) Text += tr( " · 찾기 “%1”" ).arg( Search() );
        return Text;
    }
    auto Text = includeDrivers_ ? tr( "서비스 — Win32 서비스·드라이버" ) : tr( "서비스 — Win32 서비스" );
    if( !Search().isEmpty() ) Text += tr( " · 찾기 “%1”" ).arg( Search() );
    return Text;
}

QString CSystemView::SummaryText() const
{
    if( kind_ == Kind::Processes )
    {
        const auto& Totals = processes_->Totals();
        return Totals.cpu >= 0 ? tr( "프로세스 %1 · CPU %2 %" ).arg( processes_->ProcessCount() ).arg( Totals.cpu, 0, 'f', 0 ) : tr( "프로세스 %1" ).arg( processes_->ProcessCount() );
    }
    return tr( "서비스 %1 · 실행 중 %2" ).arg( services_->Count( ServiceListModel::Filter::All ) ).arg( services_->Count( ServiceListModel::Filter::Running ) );
}

QString CSystemView::StatusLeft() const
{
    if( kind_ == Kind::Processes )
    {
        const auto Current = CurrentProcess();
        const auto Selected = view_->selection() ? view_->selection()->selectedRowIndexes().size() : 0;
        return tr( "선택 %1 / %2" ).arg( Selected ).arg( processes_->ProcessCount() )
               + ( Current ? tr( " · %1 (%2)" ).arg( Current->name ).arg( Current->key.pid ) : QString{} );
    }
    const auto Selected = view_->selection() ? view_->selection()->selectedRowIndexes().size() : 0;
    const auto Current = CurrentService();
    return tr( "선택 %1 / %2" ).arg( Selected ).arg( services_->rowCount() ) + ( Current.isEmpty() ? QString{} : " · " + Current );
}

QString CSystemView::StatusRight() const
{
    if( kind_ == Kind::Processes )
    {
        if( paused_ ) return tr( "갱신 일시 정지" );
        auto Text = tr( "갱신 %1" ).arg( interval_ ? interval_->currentText() : QString{} );
        if( !processes_->Totals().cycleBased && processes_->Totals().cpu >= 0 ) Text += tr( " · 시간 기반 CPU" );
        return Text;
    }
    return monitor_ && monitor_->NotificationsActive() ? tr( "상태 알림 구독 중" ) : tr( "주기 확인" );
}

bool CSystemView::handleKey( QKeyEvent* Event )
{
    const auto Modifiers = Event->modifiers() & ~Qt::KeypadModifier;
    const int Key = Event->key();
    if( ( Key == Qt::Key_Space || Key == Qt::Key_Insert ) && Modifiers == Qt::NoModifier )
    {
        const int Row = view_->focusedRowIndex();
        if( Row >= 0 )
        {
            view_->toggleRowSelection( Row );
            if( Key == Qt::Key_Insert && Row + 1 < view_->getRowCount() ) view_->setFocusedRowIndex( Row + 1 );
        }
        emit sigSummaryChanged();
        return true;
    }
    if( processes_ && Key == Qt::Key_Asterisk )
    {
        view_->expandAll();
        return true;
    }
    // 트리 펼치기·접기(+ - → ←). 표의 열 이동 대신 트리를 다룬다. 목록 보기에서는 자식이 없어 커서만 움직인다.
    const bool Plain = Modifiers == Qt::NoModifier || ( Key == Qt::Key_Plus && Modifiers == Qt::ShiftModifier );
    if( processes_ && Plain && ( Key == Qt::Key_Plus || Key == Qt::Key_Minus || Key == Qt::Key_Left || Key == Qt::Key_Right ) )
    {
        const auto Row = view_->focusedRow();
        if( !Row.isValid() )
            return true;
        auto* Controller = view_->modelController();
        const bool Children = Controller->hasChildren( Row );
        const bool Open = Children && Controller->isRowExpanded( Row );
        const auto Index = Row.modelIndex( 0 );
        const auto Focus = [this]( const QModelIndex& Target ) {
            const auto Next = view_->getRow( Target );
            if( !Next.isValid() )
                return;
            view_->setFocusedRowIndex( Next.rowIndex() );
            view_->scrollToIndex( Target, false );
        };
        if( Key == Qt::Key_Plus || ( Key == Qt::Key_Right && !Open ) )
        {
            if( Children && !Open ) view_->expandRow( Row );
        }
        else if( Key == Qt::Key_Minus || ( Key == Qt::Key_Left && Open ) )
        {
            if( Open ) view_->collapseRow( Row );
        }
        else if( Key == Qt::Key_Right )
            Focus( Index.model()->index( 0, 0, Index ) );
        else if( Index.parent().isValid() )
            Focus( Index.parent() );
        emit sigCursorChanged();
        return true;
    }
    // Esc는 미리 듣기·상세 보기를 하나씩 닫는다.
    if( Key == Qt::Key_Escape && Modifiers == Qt::NoModifier )
        if( auto* B = Bridge(); B && ( B->CancelAudioPreview() || ( B->System() && B->System()->CloseDetail() ) ) )
            return true;
    if( TyStCommandMgr::GetInstance()->ProcessScopedKeyPress( this, Event, Scope() ) )
        return true;
    if( ( Key == Qt::Key_Return || Key == Qt::Key_Enter ) && Modifiers == Qt::NoModifier )
    {
        if( auto* B = Bridge() ) B->ExecuteFrom( this, kind_ == Kind::Processes ? "hc.process.properties" : "hc.service.properties" );
        return true;
    }
    // 목록 이동 키는 표가 처리한다.
    switch( Key )
    {
        case Qt::Key_Up: case Qt::Key_Down: case Qt::Key_Left: case Qt::Key_Right:
        case Qt::Key_PageUp: case Qt::Key_PageDown: case Qt::Key_Home: case Qt::Key_End:
            if( !( Modifiers & ( Qt::AltModifier | Qt::MetaModifier ) ) ) return false;
            break;
        default: break;
    }
    const auto Id = hc::ui::ShortcutCommand( *Event, TyStCommandMgr::GetInstance()->Retrieve() );
    if( Id.isEmpty() )
        return false;
    if( hc::ui::IsSystemViewGlobalCommand( Id ) )
        TyStCommandMgr::GetInstance()->ProcessKeyPressEvent( this, Event, {} );
    // 파일 작업 키는 숨은 파일 목록에 닿지 않도록 여기서 끝낸다.
    return true;
}

bool CSystemView::eventFilter( QObject* Watched, QEvent* Event )
{
    if( Event->type() == QEvent::KeyPress || Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::Wheel )
        lastInput_.start();
    if( Watched == grid_->viewport() && Event->type() == QEvent::MouseButtonPress
        && grid_->hitInfo( static_cast<QMouseEvent*>( Event )->position().toPoint() ).info() == Qtitan::GridHitInfo::Cell )
        resumeSelection();
    if( Event->type() == QEvent::KeyPress )
    {
        const int Key = static_cast<QKeyEvent*>( Event )->key();
        if( Key == Qt::Key_Up || Key == Qt::Key_Down || Key == Qt::Key_Home || Key == Qt::Key_End || Key == Qt::Key_PageUp || Key == Qt::Key_PageDown )
            resumeSelection();
    }
    if( Watched == grid_->viewport() && Event->type() == QEvent::Resize )
        fitTimer_.start();
    // Ctrl+클릭은 커서를 옮기며 그 행의 표시를 바꾼다(파일 목록과 같다).
    if( Watched == grid_->viewport() && Event->type() == QEvent::MouseButtonPress )
    {
        const auto* Mouse = static_cast<QMouseEvent*>( Event );
        if( Mouse->button() == Qt::LeftButton && ( Mouse->modifiers() & ~Qt::KeypadModifier ) == Qt::ControlModifier )
        {
            const auto Hit = grid_->hitInfo( Mouse->position().toPoint() );
            if( Hit.info() == Qtitan::GridHitInfo::Cell )
                if( const auto Row = view_->getRow( Hit.modelIndex() ); Row.isValid() )
                {
                    view_->toggleRowSelection( Row.rowIndex() );
                    view_->setFocusedRowIndex( Row.rowIndex(), Qt::ControlModifier );
                    emit sigSummaryChanged();
                    Event->accept();
                    return true;
                }
        }
    }
    if( Event->type() == QEvent::ShortcutOverride )
    {
        auto* Key = static_cast<QKeyEvent*>( Event );
        const auto Scoped = hc::ui::ScopeShortcut( *Key, hc::settings::AppSettings().Read( hc::settings::Section::Shortcuts ).toObject(), Scope() );
        if( !Scoped.isEmpty() || Key->key() == Qt::Key_Space || Key->key() == Qt::Key_Insert )
        {
            Event->accept();
            return true;
        }
    }
    if( Event->type() == QEvent::KeyPress && handleKey( static_cast<QKeyEvent*>( Event ) ) )
    {
        Event->accept();
        return true;
    }
    return CViewT::eventFilter( Watched, Event );
}

//////////////////////////////////////////////////////////////////////////////
/// CSystemDetailView

CSystemDetailView::CSystemDetailView( QWidget* Parent ) : CViewT( Parent )
{
    viewMode_ = VM_DETAIL;
    setObjectName( "hc.system.detail" );
    title_ = hc::ui::NewDetailTitle( this );
    title_->setObjectName( "hc.system.detail.title" );
    useListBackground();
    auto* Layout = hc::ui::DetailBody( new QVBoxLayout( this ), title_, this );
    badges_ = new QWidget( this );
    badges_->setObjectName( "hc.system.detail.badges" );
    new fm::ui::FlowLayout( 8, 4, badges_ );
    badges_->layout()->setContentsMargins( 0, 0, 0, 4 );
    Layout->addWidget( badges_ );
    tabs_ = hc::ui::NewDetailTabs( this );
    tabs_->setObjectName( "hc.system.detail.tabs" );
    auto* Scroll = new QScrollArea( tabs_ );
    Scroll->setWidgetResizable( true );
    Scroll->setFrameShape( QFrame::NoFrame );
    Scroll->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
    // 개요 한 쪽에서 무엇이고(표) 지금 어떤지(그래프) 함께 본다. 드물게 찾는 보안 정보는 그 아래에 둔다.
    auto* Page = new QWidget( Scroll );
    auto* Column = hc::ui::NewDetailPage( Page );
    form_ = hc::ui::NewDetailForm();
    Column->addLayout( form_ );
    graphs_ = new QWidget( Page );
    auto* GraphLayout = new QVBoxLayout( graphs_ );
    GraphLayout->setContentsMargins( 0, 0, 0, 0 );
    GraphLayout->setSpacing( 16 );
    for( const auto& Title : { tr( "CPU" ), tr( "개인 바이트" ), tr( "읽기 · 쓰기" ) } )
    {
        auto* Spark = new Sparkline( Title, graphs_ );
        Spark->setObjectName( QString( "hc.system.detail.spark%1" ).arg( GraphLayout->count() ) );
        GraphLayout->addWidget( Spark );
    }
    Column->addWidget( graphs_ );
    extra_ = hc::ui::NewDetailForm();
    Column->addLayout( extra_ );
    Column->addStretch( 1 );
    Scroll->setWidget( Page );
    tabs_->addTab( Scroll, tr( "개요" ) );
    inspection_ = new hc::ui::ProcessInspectionTabs( tabs_ );
    dependencies_ = new QTreeWidget( tabs_ );
    dependencies_->setObjectName( "hc.system.detail.dependencies" );
    dependencies_->setHeaderLabels( { tr( "구성 요소" ), tr( "상태" ) } );
    dependencies_->setColumnWidth( 0, 300 );
    connect( dependencies_, &QTreeWidget::itemActivated, this, [this]( QTreeWidgetItem* Item ) {
        if( const auto Pid = Item->data( 0, Qt::UserRole ).toUInt(); Pid && source_ ) source_->SelectProcess( Pid );
    } );
    tabs_->insertTab( 2, dependencies_, tr( "종속성" ) );
    Layout->addWidget( tabs_, 1 );
    actions_ = new QWidget( this );
    hc::ui::NewDetailActions( actions_ );
    Layout->addWidget( actions_ );
    clear( tr( "왼쪽 패널의 프로세스·서비스 보기에서 항목을 고르세요." ) );
}

void CSystemDetailView::CloseView() { SetSource( nullptr ); }

void CSystemDetailView::SetSource( CSystemView* Source )
{
    if( source_ == Source )
        return;
    if( source_ ) disconnect( source_, nullptr, this, nullptr );
    source_ = Source;
    ++queryGeneration_;
    shownKey_.clear();
    if( Source )
    {
        connect( Source, &CSystemView::sigServiceInvalidated, this, [this]( const QStringList& Names ) {
            if( Names.isEmpty() || Names.contains( source_->CurrentService(), Qt::CaseInsensitive ) )
            {
                shownKey_.clear();
                Update();
            }
        } );
        connect( Source, &CSystemView::sigCursorChanged, this, &CSystemDetailView::Update );
        connect( Source, &CSystemView::sigSummaryChanged, this, &CSystemDetailView::Update );
    }
    // 각 보기 종류에 맞는 탭만 보인다.
    const bool Processes = Source && Source->ViewKind() == CSystemView::Kind::Processes;
    inspection_->SetProcess( std::nullopt );
    inspection_->SetVisible( Processes );
    graphs_->setVisible( Processes );
    dependencies_->setHeaderLabels( Processes ? QStringList{ tr( "프로세스 · 서비스" ), tr( "PID" ) } : QStringList{ tr( "구성 요소" ), tr( "상태" ) } );
    tabs_->setTabVisible( tabs_->indexOf( dependencies_ ), Source != nullptr );
    Update();
}

void CSystemDetailView::clear( const QString& Message )
{
    inspection_->SetProcess( std::nullopt );
    for( auto* Child : graphs_->findChildren<QWidget*>( Qt::FindDirectChildrenOnly ) )
        static_cast<Sparkline*>( Child )->SetValues( {}, {}, {} );
    title_->setText( Message );
    setBadges( {} );
    hc::ui::ClearDetailRows( form_ );
    hc::ui::ClearDetailRows( extra_ );
    dependencies_->clear();
    dependencyKey_.clear();
    clearActions();
    shownKey_.clear();
}

void CSystemDetailView::clearActions()
{
    auto* Layout = actions_->layout();
    while( auto* Item = Layout->takeAt( 0 ) ) { delete Item->widget(); delete Item; }
}

// 이름표마다 {명령, 글자, 키}. 마지막 단추는 오른쪽 끝에 따로 선다(끝내기·중지처럼 되돌릴 수 없는 일).
void CSystemDetailView::setActions( const QVector<std::array<QString, 3>>& Buttons )
{
    clearActions();
    auto* Row = static_cast<fm::ui::FlexLayout*>( actions_->layout() );
    for( int Index = 0; Index < Buttons.size(); ++Index )
    {
        const auto& [Id, Text, Key] = Buttons[Index];
        if( Index && Index + 1 == Buttons.size() ) hc::ui::AddDetailGap( Row );
        connect( hc::ui::AddDetailButton( Row, "hc.system.detail." + Id, Text, Key ), &QAbstractButton::clicked, this, [this, Id] {
            if( auto* B = Bridge(); B && source_ ) B->ExecuteSystemCommand( Id, {}, source_ );
        } );
    }
}

// CPU 표는 갱신할 때마다 바뀐다. 수가 같으면 글자만 바꿔 깜박이지 않게 한다.
void CSystemDetailView::setBadges( const QStringList& Texts )
{
    auto* Layout = badges_->layout();
    if( Layout->count() != Texts.size() )
    {
        while( auto* Item = Layout->takeAt( 0 ) ) { delete Item->widget(); delete Item; }
        for( const auto& Text : Texts )
        {
            auto* Chip = new fm::ui::Tag( Text, fm::ui::Tag::Info, badges_ );
            Chip->setCompact( true );
            Layout->addWidget( Chip );
        }
        badges_->setVisible( !Texts.isEmpty() );
        return;
    }
    for( int Index = 0; Index < Texts.size(); ++Index )
        if( auto* Chip = static_cast<fm::ui::Tag*>( Layout->itemAt( Index )->widget() ); Chip->text() != Texts[Index] ) Chip->setText( Texts[Index] );
}

// 무엇이 시작했고 무엇을 시작했는지, 어떤 서비스를 돌리는지. 두 번 누르면 그 프로세스로 간다.
void CSystemDetailView::setDependencies( const hc::sys::ProcessNode& Node )
{
    const auto  Hosted = source_->Processes()->Services( Node.key.pid );
    QStringList Parts{ QString::number( Node.key.pid ), QString::number( Node.parent ? Node.parent->key.pid : 0 ), Hosted.join( ',' ) };
    for( const auto* Child : Node.children ) Parts << QString::number( Child->key.pid );
    const auto Key = Parts.join( '/' );
    if( dependencyKey_ == Key ) return;
    dependencyKey_ = Key;
    dependencies_->clear();
    const auto Group = [this]( const QString& Title ) { return new QTreeWidgetItem( dependencies_, { Title } ); };
    const auto Add = []( QTreeWidgetItem* Parent, const hc::sys::ProcessNode& Item ) {
        auto* Row = new QTreeWidgetItem( Parent, { Item.name, QString::number( Item.key.pid ) } );
        Row->setIcon( 0, Item.listIcon );
        Row->setData( 0, Qt::UserRole, uint( Item.key.pid ) );
    };
    const auto None = []( QTreeWidgetItem* Parent ) { if( !Parent->childCount() ) ( new QTreeWidgetItem( Parent, { tr( "없음" ) } ) )->setDisabled( true ); };
    auto* Starter = Group( tr( "이 프로세스를 시작한 프로세스" ) );
    if( Node.parent ) Add( Starter, *Node.parent );
    None( Starter );
    auto* Started = Group( tr( "이 프로세스가 시작한 프로세스" ) );
    for( const auto* Child : Node.children ) Add( Started, *Child );
    None( Started );
    auto* Services = Group( tr( "이 프로세스에서 실행 중인 서비스" ) );
    for( const auto& Name : Hosted ) new QTreeWidgetItem( Services, { Name } );
    None( Services );
    dependencies_->expandAll();
}

void CSystemDetailView::Update()
{
    if( !source_ ) { clear( tr( "시스템 보기가 닫혔습니다." ) ); return; }
    if( source_->ViewKind() == CSystemView::Kind::Processes )
    {
        const auto Current = source_->CurrentProcess();
        const auto* Node = Current ? source_->Processes()->Find( Current->key ) : nullptr;
        if( !Node ) { clear( tr( "프로세스를 고르세요." ) ); return; }
        showProcess( *Node );
    }
    else
    {
        const auto Name = source_->CurrentService();
        if( Name.isEmpty() ) { clear( tr( "서비스를 고르세요." ) ); return; }
        showService( Name );
    }
}

void CSystemDetailView::showProcess( const hc::sys::ProcessNode& Node )
{
    inspection_->SetProcess( Node.exiting || Node.pseudo ? std::nullopt : std::optional( Node.key ), Node.sample.basePriority, &Node.sample );
    const auto Key = QString( "p:%1:%2:%3" ).arg( Node.key.pid ).arg( Node.key.createTime ).arg( Node.detailsRevision );
    const auto& Colors = fm::style::ThemeManager::instance().colors();
    setDependencies( Node );
    if( shownKey_ != Key )
    {
        shownKey_ = Key;
        // 서명 확인은 처음 볼 때 백그라운드에서 한 번 한다.
        if( !Node.image.isEmpty() && signatureFor_ != Node.image )
        {
            signatureFor_ = Node.image;
            signature_ = tr( "확인 중…" );
            const QString Path = Node.image;
            hc::sys::RunAsync( this, [Path] { return hc::system::VerifySignature( Path.toStdWString() ); },
                               [this, Path]( const hc::system::SignatureInfo& Info ) {
                                   if( signatureFor_ != Path ) return;
                                   using hc::system::SignatureState;
                                   signature_ = Info.state == SignatureState::Signed ? tr( "서명됨%1" ).arg( Info.signer.empty() ? QString{} : " · " + QString::fromStdWString( Info.signer ) )
                                              : Info.state == SignatureState::Unsigned ? tr( "서명 없음" )
                                              : Info.state == SignatureState::Invalid  ? tr( "⚠ 서명이 올바르지 않음" ) : QString{};
                                   if( signatureRow_ ) signatureRow_->SetValue( signature_.isEmpty() ? QStringLiteral( "—" ) : signature_ );
                               } );
        }
        hc::ui::ClearDetailRows( form_ );
        hc::ui::ClearDetailRows( extra_ );
        const auto Add = []( QFormLayout* Form, const QString& Label, const QString& Value ) { return hc::ui::AddDetailRow( Form, Label, Value ); };
        Add( form_, tr( "PID / 부모" ), Node.parent ? tr( "%1 / %2 (%3)" ).arg( Node.key.pid ).arg( Node.sample.parentPid ).arg( Node.parent->name )
                                                   : tr( "%1 / %2" ).arg( Node.key.pid ).arg( Node.sample.parentPid ) );
        Add( form_, tr( "사용자" ), Node.user.isEmpty() ? QString{} : tr( "%1 · 세션 %2 · %3" ).arg( Node.user ).arg( Node.sample.sessionId ).arg( hc::sys::IntegrityText( Node.integrity ) ) );
        Add( form_, tr( "시작 시각" ), hc::sys::FileTimeText( Node.key.createTime ) );
        Add( form_, tr( "이미지 경로" ), Node.image );
        Add( form_, tr( "명령줄" ), Node.commandLine );
        signatureRow_ = Add( form_, tr( "서명" ), Node.image.isEmpty() ? QString{} : signature_ );
        const auto Hosted = source_->Processes()->Services( Node.key.pid );
        if( !Hosted.isEmpty() ) Add( form_, tr( "서비스" ), Hosted.join( ", " ) );
        if( Node.detailsLoaded && !Node.opened )
            Add( form_, tr( "알림" ), tr( "표준 권한으로 이 프로세스의 상세 정보를 읽을 수 없습니다." ) );
        Add( extra_, tr( "설명" ), source_->Processes()->DescriptionText( Node ) );
        Add( extra_, tr( "회사·버전" ), Node.company + ( Node.version.isEmpty() ? QString{} : " · " + Node.version ) );
        Add( extra_, tr( "보호" ), Node.protectedProcess ? tr( "보호된 프로세스" ) : Node.critical ? tr( "중요 프로세스" ) : tr( "없음" ) );
        const int First = extra_->rowCount();
        hc::ui::AddProcessSecurityRows( extra_, Node.key );
        for( int Index = First; Index < extra_->rowCount(); ++Index )
            if( auto* Label = qobject_cast<QLabel*>( extra_->itemAt( Index, QFormLayout::LabelRole )->widget() ) ) hc::ui::StyleDetailName( Label );
        setActions( { { "hc.process.openLocation", tr( "파일 위치 열기" ), "F4" }, { "hc.process.suspendToggle", tr( "일시 중단" ), {} }, { "hc.process.terminate", tr( "끝내기" ), "F8" } } );
    }
    title_->setText( QString::fromStdWString( hc::system::ProcessDisplayName( Node.sample ) ) );
    if( auto* Toggle = actions_->findChild<fm::ui::Button*>( "hc.system.detail.hc.process.suspendToggle" ) )
        if( const auto Text = Node.sample.suspended ? tr( "다시 실행" ) : tr( "일시 중단" ); Toggle->text() != Text ) Toggle->setText( Text );
    QStringList Badges;
    Badges << ( Node.wow64 ? tr( "32비트" ) : tr( "64비트" ) );
    if( Node.priorityClass ) Badges << tr( "우선순위 %1" ).arg( hc::sys::PriorityText( Node.priorityClass ) );
    if( Node.elevated ) Badges << tr( "관리자 권한" );
    if( Node.sample.suspended ) Badges << tr( "일시 중단됨" );
    uint32_t Windows = 0;
    if( hc::system::HasTopLevelWindows( Node.key.pid, &Windows ) ) Badges << tr( "창 %1개" ).arg( Windows );
    // 목록은 0 을 빈칸으로 두지만 상세에서는 값이 빠진 것처럼 보인다.
    const auto CpuText = hc::sys::FormatCpu( Node.cpu );
    const auto Cpu = Node.cpu < 0 ? QStringLiteral( "—" ) : ( CpuText.isEmpty() ? QStringLiteral( "0" ) : CpuText ) + " %";
    Badges << tr( "CPU %1" ).arg( Cpu );
    setBadges( Badges );
    QVector<Sparkline*> Sparks;
    for( int Index = 0; Index < 3; ++Index )
        if( auto* Spark = graphs_->findChild<QWidget*>( QString( "hc.system.detail.spark%1" ).arg( Index ) ) ) Sparks.append( static_cast<Sparkline*>( Spark ) );
    if( Sparks.size() == 3 )
    {
        Sparks[0]->SetValues( Node.cpuHistory, Cpu, Colors[fm::style::Token::Accent] );
        Sparks[1]->SetValues( Node.privateHistory, hc::sys::FormatBytes( Node.sample.privateBytes ), Colors[fm::style::Token::KCode] );
        Sparks[2]->SetValues( Node.ioHistory, Node.io < 0 ? tr( "표본 대기 중" ) : hc::sys::FormatRate( Node.io ), Colors[fm::style::Token::Warn] );
    }
}

void CSystemDetailView::showService( const QString& Name )
{
    const auto* Row = source_->ServiceRow( Name );
    if( !Row ) { clear( tr( "서비스를 찾을 수 없습니다." ) ); return; }
    const auto Key = "s:" + Name.toLower();
    const bool Changed = shownKey_ != Key;
    if( Changed )
    {
        shownKey_ = Key;
        configFor_.clear();
        renderedStatus_.clear();
        hc::ui::ClearDetailRows( form_ );
        hc::ui::ClearDetailRows( extra_ );
        dependencies_->clear();
        form_->addRow( new QLabel( tr( "서비스 정보를 읽는 중…" ) ) );
        const auto Generation = ++queryGeneration_;
        hc::sys::RunAsync( this,
            [Name] { return hc::admin::ReadServiceDetails( Name, &hc::sys::AdminSession() ); },
            [this, Name, Key, Generation]( const hc::admin::ServiceDetails& Result ) {
                if( Generation != queryGeneration_ || shownKey_ != Key ) return;
                config_ = Result.config;
                dependents_ = Result.dependents;
                configError_ = Result.configError;
                dependentError_ = Result.dependentError;
                configFor_ = Name;
                Update();
                emit sigServiceLoaded( Name );
            } );
        setActions( { { "hc.service.properties", tr( "속성" ), "F3" }, { "hc.service.openLocation", tr( "파일 위치" ), "F4" },
                      { "hc.service.restart", tr( "다시 시작" ), "F6" }, { "hc.service.stop", tr( "중지" ), "F8" } } );
    }
    title_->setText( QString::fromStdWString( Row->status.displayName ) );
    QStringList Badges{ hc::sys::ServiceStateText( Row->status.state ) };
    if( Row->configLoaded ) Badges << hc::sys::StartTypeText( Row->start, Row->trigger ) << hc::sys::AccountText( Row->account );
    setBadges( Badges );
    if( configFor_ != Name ) return;
    const auto StatusKey = QStringLiteral( "%1/%2/%3" ).arg( Row->status.pid ).arg( Row->status.win32ExitCode ).arg( Row->status.serviceExitCode );
    if( renderedStatus_ == StatusKey ) return;
    renderedStatus_ = StatusKey;
    hc::ui::ClearDetailRows( form_ );
    const auto Add = [this]( const QString& Label, const QString& Value ) { hc::ui::AddDetailRow( form_, Label, Value ); };
    Add( tr( "이름" ), Name + " · " + hc::sys::ServiceTypeText( Row->status.type ) );
    Add( tr( "프로세스" ), Row->status.pid ? tr( "PID %1 · 바로 가기 메뉴의 ‘프로세스 보기로 이동’" ).arg( Row->status.pid ) : QString{} );
    if( configError_ )
    {
        Add( tr( "서비스 구성" ), hc::sys::Win32ErrorText( configError_ ) );
        return;
    }
    Add( tr( "실행 파일" ), QString::fromStdWString( config_.resolvedImage ) );
    Add( tr( "명령줄" ), QString::fromStdWString( config_.binaryPath ) );
    Add( tr( "설명" ), QString::fromStdWString( config_.description ) );
    Add( tr( "오류 제어" ), config_.errorControl == 0 ? tr( "무시" ) : config_.errorControl == 1 ? tr( "보통" ) : config_.errorControl == 2 ? tr( "심각" ) : tr( "매우 심각" ) );
    Add( tr( "마지막 종료 코드" ), QString::number( Row->status.win32ExitCode ) + ( Row->status.serviceExitCode ? tr( " · 서비스 코드 %1" ).arg( Row->status.serviceExitCode ) : QString{} ) );
    dependencies_->clear();
    auto* Needs = new QTreeWidgetItem( dependencies_, { tr( "이 서비스가 필요로 하는 구성 요소" ) } );
    for( const auto& Dependency : config_.dependencies )
    {
        const auto Text = QString::fromStdWString( Dependency );
        const auto* Other = source_->ServiceRow( Text.startsWith( '+' ) ? Text.mid( 1 ) : Text );
        new QTreeWidgetItem( Needs, { Text.startsWith( '+' ) ? tr( "%1 (그룹)" ).arg( Text.mid( 1 ) ) : Text, Other ? hc::sys::ServiceStateText( Other->status.state ) : QString{} } );
    }
    auto* Users = new QTreeWidgetItem( dependencies_, { tr( "이 서비스를 필요로 하는 구성 요소" ) } );
    if( dependentError_ ) new QTreeWidgetItem( Users, { hc::sys::Win32ErrorText( dependentError_ ) } );
    for( const auto& Dependent : dependents_ )
        new QTreeWidgetItem( Users, { QString::fromStdWString( Dependent.name ) + " — " + QString::fromStdWString( Dependent.displayName ), hc::sys::ServiceStateText( Dependent.state ) } );
    dependencies_->expandAll();
}

QJsonObject CSystemDetailView::CaptureView() const
{
    return {{"kind", source_ ? CSystemView::KindKey( source_->ViewKind() ) : QString{}}, {"tab", tabs_->currentIndex()}};
}

void CSystemDetailView::RestoreView( const QJsonObject& State )
{
    const int Tab = State["tab"].toInt();
    if( source_ && State["kind"].toString() == CSystemView::KindKey( source_->ViewKind() )
        && Tab >= 0 && Tab < tabs_->count() && tabs_->isTabVisible( Tab ) ) tabs_->setCurrentIndex( Tab );
}
