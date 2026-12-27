#include "stdafx.h"
#include "processInspectionTabs.hpp"
#include "UniqueLibs/areaFontBinding.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/system/systemSupport.hpp"
#include "UniqueLibs/systemSessionService.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <QFormLayout>
#include <QHeaderView>
#include <QGroupBox>
#include <QScrollArea>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui {
namespace {
QString Duration( std::optional<uint64_t> Time )
{
    if( !Time ) return QStringLiteral( "—" );
    const uint64_t Ms = *Time / 10000;
    return QStringLiteral( "%1:%2:%3.%4" ).arg( Ms / 3600000 ).arg( Ms / 60000 % 60, 2, 10, QChar('0') )
                                          .arg( Ms / 1000 % 60, 2, 10, QChar('0') ).arg( Ms % 1000, 3, 10, QChar('0') );
}

template<typename T>
QString Number( std::optional<T> Value )
{
    return Value ? QLocale().toString( qulonglong( *Value ) ) : QStringLiteral( "—" );
}

QString Bytes( std::optional<uint64_t> Value )
{
    return Value ? hc::sys::FormatBytes( *Value ) : QStringLiteral( "—" );
}

template<typename T>
std::optional<T> Delta( std::optional<T> Now, std::optional<T> Before )
{
    if( Now && Before && *Now >= *Before ) return *Now - *Before;
    return {};
}
} // namespace

void AddProcessSecurityRows( QFormLayout* Form, hc::system::ProcessKey Key )
{
    QVector<QLabel*> Values;
    for( const auto& Name : { QObject::tr( "데이터 실행 방지(DEP)" ), QObject::tr( "주소 공간 무작위화(ASLR)" ),
                              QObject::tr( "제어 흐름 보호(CFG)" ), QObject::tr( "엔터프라이즈 컨텍스트" ), QObject::tr( "스택 보호" ) } )
    {
        auto* Label = new QLabel( QObject::tr( "조회 중…" ) );
        Label->setTextFormat( Qt::PlainText );
        Label->setWordWrap( true );
        Label->setTextInteractionFlags( Qt::TextSelectableByMouse );
        Form->addRow( Name, Label );
        Values.append( Label );
    }
    hc::sys::RunAsync( Values.front(), [Key] { return hc::system::QueryProcessSecurity( Key ); },
        [Values]( const hc::system::ProcessSecurity& Info ) {
            const auto State = []( std::optional<bool> Enabled ) {
                return !Enabled ? QObject::tr( "조회 불가" ) : *Enabled ? QObject::tr( "사용" ) : QObject::tr( "사용 안 함" );
            };
            Values[0]->setText( Info.dep.value_or( false ) && Info.permanentDep ? QObject::tr( "사용 (영구)" ) : State( Info.dep ) );
            QStringList Flags;
            if( Info.aslrFlags )
            {
                if( *Info.aslrFlags & 1 ) Flags << "Bottom-Up";
                if( *Info.aslrFlags & 2 ) Flags << "Force-Relocate";
                if( *Info.aslrFlags & 4 ) Flags << "High-Entropy";
                if( *Info.aslrFlags & 8 ) Flags << "Disallow-Stripped";
            }
            Values[1]->setText( Flags.isEmpty() ? State( Info.aslrFlags ? std::optional<bool>( false ) : std::nullopt ) : Flags.join( ", " ) );
            Values[2]->setText( State( Info.cfg ) );
            Values[3]->setText( !Info.enterprise ? QObject::tr( "조회 불가" ) : Info.enterprise->empty() ? QObject::tr( "해당 없음" ) : QString::fromStdWString( *Info.enterprise ) );
            Values[4]->setText( Info.shadowStack.value_or( false ) ? ( Info.strictShadowStack ? QObject::tr( "모든 모듈" ) : QObject::tr( "호환 모듈만" ) ) : State( Info.shadowStack ) );
        } );
}

static void ApplyObjectFont(QTreeWidgetItem* Item, bool Handles)
{
    const auto Mono = hc::theme::CodeFont();
    Item->setFont(Handles ? 0 : 1, Mono);
    Item->setFont(2, Mono);
}

ProcessInspectionTabs::ProcessInspectionTabs( QTabWidget* Tabs ) : QObject( Tabs ), tabs_( Tabs )
{
    performancePage_ = new QWidget( Tabs );
    auto* Layout = new QVBoxLayout( performancePage_ );
    status_ = new QLabel( performancePage_ );
    Layout->addWidget( status_ );
    status_->hide();
    performancePage_->setObjectName( "hc.process.performance" );
    auto* Scroll = new QScrollArea( performancePage_ );
    Scroll->setWidgetResizable( true );
    Scroll->setFrameShape( QFrame::NoFrame );
    auto* Body = new QWidget( Scroll );
    columns_ = new QBoxLayout( QBoxLayout::LeftToRight, Body );
    cpuColumn_ = new QVBoxLayout;
    ioColumn_ = new QVBoxLayout;
    for( auto* Column : { cpuColumn_, ioColumn_ } )
    {
        Column->addStretch();
        columns_->addLayout( Column, 1 );
    }
    Scroll->setWidget( Body );
    Scroll->viewport()->installEventFilter( this );
    Layout->addWidget( Scroll );
    Tabs->addTab( performancePage_, tr( "성능" ) );
    const auto ObjectsPage = [&]( const QString& Name, const QString& Title, const QStringList& Headers, QTreeWidget*& Tree ) {
        auto* Page = new QWidget( Tabs );
        auto* Column = new QVBoxLayout( Page );
        auto* Refresh = new QPushButton( tr( "새로 고침" ), Page );
        Column->addWidget( Refresh, 0, Qt::AlignRight );
        Tree = new QTreeWidget( Page );
        Tree->setObjectName( "hc.process." + Name );
        Tree->setRootIsDecorated( false );
        Tree->setUniformRowHeights( true );
        Tree->setHeaderLabels( Headers );
        Tree->header()->setSectionResizeMode( QHeaderView::Interactive );
        Tree->header()->setStretchLastSection( true );
        Column->addWidget( Tree );
        Tabs->addTab( Page, Title );
        connect( Refresh, &QPushButton::clicked, this, &ProcessInspectionTabs::refresh );
        return Page;
    };
    handlesPage_ = ObjectsPage( "Handles", tr( "핸들" ), { tr( "핸들" ), tr( "개체 유형" ), tr( "접근 권한" ), tr( "개체 이름" ) }, handles_ );
    modulesPage_ = ObjectsPage( "DLL", tr( "DLL" ), { tr( "모듈" ), tr( "기준 주소" ), tr( "크기" ), tr( "경로" ) }, modules_ );
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, [this] {
        for (auto* Tree : {handles_, modules_})
            for (int Row = 0; Row < Tree->topLevelItemCount(); ++Row) {
                auto* Item = Tree->topLevelItem(Row);
                if (!Item->isFirstColumnSpanned()) ApplyObjectFont(Item, Tree == handles_);
            }
    });
    connect( Tabs, &QTabWidget::currentChanged, this, &ProcessInspectionTabs::activate );
    connect( &timer_, &QTimer::timeout, this, &ProcessInspectionTabs::refresh );
    timer_.setInterval( std::max( 250, hc::sys::Settings::Load().refreshMs ) );
}

bool ProcessInspectionTabs::eventFilter( QObject* Watched, QEvent* Event )
{
    if( Event->type() == QEvent::Resize )
    {
        auto* Viewport = static_cast<QWidget*>( Watched );
        columns_->setDirection( Viewport->width() >= Viewport->fontMetrics().horizontalAdvance( QChar('0') ) * 64
                                ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom );
    }
    return QObject::eventFilter( Watched, Event );
}

void ProcessInspectionTabs::SetVisible( bool Visible )
{
    for( auto* Page : { performancePage_, handlesPage_, modulesPage_ } )
        tabs_->setTabVisible( tabs_->indexOf( Page ), Visible );
}

void ProcessInspectionTabs::SetProcess( std::optional<hc::system::ProcessKey> Key, int BasePriority, const hc::system::ProcessSample* Sample )
{
    basePriority_ = BasePriority;
    sampled_ = {};
    if( Sample && Key == Sample->key )
    {
        sampled_.kernelTime = Sample->kernelTime;
        sampled_.userTime = Sample->userTime;
        sampled_.cycles = Sample->cycleTime;
        sampled_.workingSet = Sample->workingSet;
        sampled_.privateBytes = Sample->privateBytes;
        sampled_.handles = Sample->handleCount;
    }
    if( key_ == Key ) return;
    key_ = Key;
    activate();
}

void ProcessInspectionTabs::activate()
{
    ++generation_;
    timer_.stop();
    previous_ = {};
    for( auto* Field : fields_ ) Field->setText( QStringLiteral( "—" ) );
    handles_->clear();
    modules_->clear();
    status_->hide();
    if( !key_ ) return;
    if( tabs_->currentWidget() == performancePage_ ) timer_.start();
    refresh();
}

void ProcessInspectionTabs::refresh()
{
    if( !key_ || busy_ ) return;
    if( timer_.isActive() && !performancePage_->isVisible() )
    {
        previous_ = {};
        return;
    }
    auto* Page = tabs_->currentWidget();
    const auto Key = *key_;
    const auto Generation = generation_;
    const auto Done = [this, Generation] {
        busy_ = false;
        if( Generation == generation_ ) return true;
        refresh();
        return false;
    };
    if( Page == performancePage_ )
    {
        busy_ = true;
        hc::sys::RunAsync( this, [Key] {
                auto Value = hc::system::QueryProcessPerformance( Key );
                if( ( Value.error == ERROR_ACCESS_DENIED || ( !Value.error && !Value.privateWorkingSet ) )
                    && hc::sys::AdminSessionConnected() )
                    hc::sys::AdminSession().ReadPerformanceIfConnected( Key, Value );
                return Value;
            },
            [this, Done]( const hc::system::ProcessPerformance& Value ) { if( Done() ) showPerformance( Value ); } );
    }
    else if( Page == handlesPage_ || Page == modulesPage_ )
    {
        busy_ = true;
        const bool Handles = Page == handlesPage_;
        auto* Tree = Handles ? handles_ : modules_;
        if( !Tree->topLevelItemCount() ) new QTreeWidgetItem( Tree, { tr( "조회 중…" ) } );
        hc::sys::RunAsync( this, [Key, Handles] { return Handles ? hc::system::QueryProcessHandles( Key ) : hc::system::QueryProcessModules( Key ); },
            [this, Done, Tree]( const hc::system::ProcessObjects& Result ) { if( Done() ) showObjects( Tree, Result ); } );
    }
}

void ProcessInspectionTabs::showObjects( QTreeWidget* Tree, const hc::system::ProcessObjects& Value )
{
    Tree->setUpdatesEnabled( false );
    Tree->clear();
    for( const auto& Row : Value.rows )
    {
        const auto Name = QString::fromStdWString( Row.typeOrModule );
        const auto Path = QString::fromStdWString( Row.nameOrPath );
        const auto Address = QStringLiteral( "0x%1" ).arg( Row.value, 0, 16 );
        const QStringList Columns = Tree == handles_ ? QStringList{ Address, Name, QStringLiteral( "0x%1" ).arg( Row.sizeOrAccess, 0, 16 ), Path }
                                                     : QStringList{ Name, Address, hc::sys::FormatBytes( Row.sizeOrAccess ), Path };
        auto* Item = new QTreeWidgetItem( Tree, Columns );
        ApplyObjectFont(Item, Tree == handles_);
        Item->setToolTip( 3, Path );
    }
    if( Value.error || Value.rows.empty() )
    {
        auto* Item = new QTreeWidgetItem( Tree, { Value.error ? hc::sys::Win32ErrorText( Value.error ) : tr( "항목 없음" ) } );
        Item->setFirstColumnSpanned( true );
    }
    Tree->setUpdatesEnabled( true );
}

void ProcessInspectionTabs::showPerformance( const hc::system::ProcessPerformance& Result )
{
    // 보호 프로세스는 도우미도 열지 못할 수 있다. 같은 프로세스의 목록 표본은 계속 표시한다.
    const bool Limited = Result.error == ERROR_ACCESS_DENIED && sampled_.kernelTime.has_value();
    const auto& Value = Limited ? sampled_ : Result;
    status_->setVisible( Result.error != 0 );
    if( Limited ) status_->setText( tr( "상세 조회 권한이 없어 프로세스 목록에서 수집한 값만 표시합니다." ) );
    if( Value.error )
    {
        for( auto* Field : fields_ ) Field->setText( QStringLiteral( "—" ) );
        status_->setText( hc::sys::Win32ErrorText( Value.error ) );
        previous_ = {};
        return;
    }
    qsizetype GroupIndex = 0, FieldIndex = 0;
    QFormLayout* Form = nullptr;
    const auto Section = [&]( const QString& Title, QVBoxLayout* Column ) {
        if( GroupIndex == groups_.size() )
        {
            auto* Box = new QGroupBox( Title );
            Form = new QFormLayout( Box );
            Form->setLabelAlignment( Qt::AlignLeft );
            Form->setFieldGrowthPolicy( QFormLayout::AllNonFixedFieldsGrow );
            Column->insertWidget( Column->count() - 1, Box );
            groups_.append( Form );
        }
        Form = groups_.at( GroupIndex++ );
    };
    const auto Row = [&]( const QString& Name, const QString& Text ) {
        if( FieldIndex == fields_.size() )
        {
            auto* Field = new QLabel;
            Field->setAlignment( Qt::AlignRight | Qt::AlignVCenter );
            Field->setTextInteractionFlags( Qt::TextSelectableByMouse );
            Form->addRow( Name, Field );
            fields_.append( Field );
        }
        fields_.at( FieldIndex++ )->setText( Text );
    };
    Section( tr( "CPU" ), cpuColumn_ );
    Row( tr( "기본 우선순위" ), QString::number( basePriority_ ) );
    Row( tr( "커널 시간" ), Duration( Value.kernelTime ) );
    Row( tr( "사용자 시간" ), Duration( Value.userTime ) );
    Row( tr( "총 시간" ), Duration( Value.kernelTime && Value.userTime ? std::optional( *Value.kernelTime + *Value.userTime ) : std::nullopt ) );
    Row( tr( "사이클" ), Number( Value.cycles ) );
    Section( tr( "가상 메모리" ), cpuColumn_ );
    Row( tr( "개인 바이트" ), Bytes( Value.privateBytes ) );
    Row( tr( "최대 개인 바이트" ), Bytes( Value.peakPrivate ) );
    Row( tr( "가상 크기" ), Bytes( Value.virtualBytes ) );
    Row( tr( "페이지 폴트" ), Number( Value.faults ) );
    Row( tr( "페이지 폴트 증가량" ), Number( Delta( Value.faults, previous_.faults ) ) );
    Section( tr( "물리 메모리" ), cpuColumn_ );
    Row( tr( "메모리 우선순위" ), Number( Value.memoryPriority ) );
    Row( tr( "작업 집합" ), Bytes( Value.workingSet ) );
    Row( tr( "전용 작업 집합" ), Bytes( Value.privateWorkingSet ) );
    Row( tr( "공유 가능 작업 집합" ), Bytes( Value.shareableWorkingSet ) );
    Row( tr( "공유 중인 작업 집합" ), Bytes( Value.sharedWorkingSet ) );
    Row( tr( "최대 작업 집합" ), Bytes( Value.peakWorkingSet ) );
    Section( tr( "I/O" ), ioColumn_ );
    const QStringList Priorities{ tr( "매우 낮음" ), tr( "낮음" ), tr( "보통" ), tr( "높음" ), tr( "긴급" ) };
    Row( tr( "I/O 우선순위" ), Value.ioPriority && *Value.ioPriority < Priorities.size() ? Priorities.at( *Value.ioPriority ) : Number( Value.ioPriority ) );
    using Io = hc::system::ProcessPerformance::Io;
    const auto IoRows = [&]( const QString& Title, const std::optional<Io>& Now, const std::optional<Io>& Before ) {
        Row( tr( "%1 횟수" ).arg( Title ), Number( Now ? std::optional( Now->operations ) : std::nullopt ) );
        Row( tr( "%1 횟수 증가량" ).arg( Title ), Number( Delta<uint64_t>( Now ? std::optional( Now->operations ) : std::nullopt,
                                                                        Before ? std::optional( Before->operations ) : std::nullopt ) ) );
        Row( tr( "%1 바이트 증가량" ).arg( Title ), Bytes( Delta<uint64_t>( Now ? std::optional( Now->bytes ) : std::nullopt,
                                                                       Before ? std::optional( Before->bytes ) : std::nullopt ) ) );
    };
    IoRows( tr( "읽기" ), Value.read, previous_.read );
    IoRows( tr( "쓰기" ), Value.write, previous_.write );
    IoRows( tr( "기타" ), Value.other, previous_.other );
    Section( tr( "핸들" ), ioColumn_ );
    Row( tr( "핸들 수" ), Number( Value.handles ) );
    Row( tr( "최대 핸들 수" ), Number( Value.peakHandles ) );
    Row( tr( "GDI 핸들" ), Number( Value.gdi ) );
    Row( tr( "USER 핸들" ), Number( Value.user ) );
    previous_ = Value;
}
} // namespace hc::ui
