#include "stdafx.h"
#include "soloSettingsPage.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/soloSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/CardForm.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/Switch.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLoggingCategory>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY( lcSoloSettings, "hc.settings.solo" )

namespace hc::ui
{
using fm::ui::Label;

namespace
{
constexpr int ChoiceWidth = 208, RowHeight = 32, RowGap = 8, Edge = 16;

QVBoxLayout* AddCard( fm::ui::CardColumns* Columns, int Column, const QString& Title )
{
    auto* Card = new fm::ui::Card( Title );
    Columns->addCard( Column, Card );
    auto* Rows = new QVBoxLayout( Card );
    Rows->setContentsMargins( Edge, Edge, Edge, Edge );
    Rows->setSpacing( RowGap );
    return Rows;
}
void AddRow( QVBoxLayout* Rows, const QString& Text, QWidget* Control )
{
    auto* Line = new QHBoxLayout;
    Line->setSpacing( Edge );
    auto* Caption = new QLabel( Text );
    Caption->setBuddy( Control );
    Caption->setWordWrap( true );
    Caption->setMinimumHeight( RowHeight );
    Control->setAccessibleName( Text );
    Line->addWidget( Caption, 1 );
    Line->addWidget( Control, 0, Qt::AlignVCenter );
    Rows->addLayout( Line );
}
void AddHint( QVBoxLayout* Rows, const QString& Text )
{
    auto* Hint = new Label( Text, Label::Help );
    Hint->setWordWrap( true );
    Rows->addWidget( Hint );
}
}

SoloSettingsPage::SoloSettingsPage( QWidget* Parent ) : QWidget( Parent )
{
    setObjectName( "hc.settings.solo" );
    auto* Root = new QVBoxLayout( this );
    auto* Columns = new fm::ui::CardColumns( 2 );
    Root->addWidget( Columns );
    Root->addStretch( 1 );

    const auto Toggle = [this]( const char* Name ) {
        auto* Switch = new fm::ui::Switch;
        Switch->setObjectName( Name );
        connect( Switch, &QCheckBox::toggled, this, &SoloSettingsPage::edited );
        return Switch;
    };
    const auto Choice = [this]( const char* Name, std::initializer_list<std::pair<QString, const char*>> Items ) {
        auto* Combo = new QComboBox;
        Combo->setObjectName( Name );
        Combo->setFixedWidth( ChoiceWidth );
        for( const auto& [Text, Value] : Items ) Combo->addItem( Text, QString::fromLatin1( Value ) );
        connect( Combo, &QComboBox::currentIndexChanged, this, &SoloSettingsPage::edited );
        return Combo;
    };

    auto* Switching = AddCard( Columns, 0, tr( "전환" ) );
    doubleClick_ = Toggle( "hc.settings.solo.tabDoubleClick" );
    AddRow( Switching, tr( "탭을 두 번 누르면 단독 모드 전환" ), doubleClick_ );
    remember_ = Toggle( "hc.settings.solo.rememberState" );
    AddRow( Switching, tr( "다시 시작할 때 마지막 상태로 열기" ), remember_ );
    AddHint( Switching, tr( "단독 모드였는지, 어느 패널이었는지, 나눔 비율을 함께 기억합니다." ) );
    auto* KeyLine = new QHBoxLayout;
    KeyLine->setSpacing( Edge );
    keys_ = new QLabel;
    keys_->setObjectName( "hc.settings.solo.keys" );
    auto* Change = new fm::ui::Button( tr( "키 바꾸기…" ) );
    Change->setObjectName( "hc.settings.solo.changeKeys" );
    Change->setAutoDefault( false );
    connect( Change, &QPushButton::clicked, this, &SoloSettingsPage::keyboardRequested );
    KeyLine->addWidget( keys_, 1 );
    KeyLine->addWidget( Change );
    Switching->addLayout( KeyLine );

    auto* List = AddCard( Columns, 0, tr( "파일 목록" ) );
    columns_ = Choice( "hc.settings.solo.columns", { { tr( "넓은 목록" ), "wide" }, { tr( "양쪽 보기와 같게" ), "same" } } );
    AddRow( List, tr( "단독 모드의 열 세트" ), columns_ );
    AddHint( List, tr( "폭이 넓어진 만큼 확장자, 만든 날짜, 속성 열을 더합니다. ‘양쪽 보기와 같게’를 고르면 이름 열만 넓어집니다." ) );

    const auto QuickKeys = CommandKeys( TyStCommandMgr::GetInstance()->Retrieve(), "hc.viewer.quick" );
    auto* Quick = AddCard( Columns, 1, QuickKeys.isEmpty() ? tr( "빠른 보기" )
        : tr( "빠른 보기(%1)" ).arg( QuickKeys.first().toString( QKeySequence::NativeText ) ) );
    placement_ = Choice( "hc.settings.solo.quickPlacement", { { tr( "창 전체" ), "full" }, { tr( "목록 옆" ), "beside" } } );
    AddRow( Quick, tr( "단독 모드에서 여는 방식" ), placement_ );
    AddHint( Quick, tr( "‘목록 옆’을 고르면 목록을 남기고 반대쪽에 엽니다." ) );

    auto* Auto = AddCard( Columns, 1, tr( "열 때 바로 단독 모드로" ) );
    AddHint( Auto, tr( "고른 것을 열면 창 전체를 쓰고, 닫으면 원래 보기로 돌아갑니다." ) );
    const QHash<QString, QString> Names{ { "systemTools", tr( "시스템 도구 (프로세스, 서비스, 레지스트리, 환경 변수)" ) },
        { "quickView", tr( "빠른 보기" ) }, { "tags", tr( "태그 보기" ) }, { "terminal", tr( "터미널" ) } };
    for( const auto& Target : hc::defaults::SoloAutoTargets() )
    {
        auto* Check = new QCheckBox( Names.value( Target ) );
        Check->setObjectName( "hc.settings.solo.auto." + Target );
        connect( Check, &QCheckBox::toggled, this, &SoloSettingsPage::edited );
        Auto->addWidget( Check );
        targets_.emplace_back( Target, Check );
    }
    // 설정 찾기에서 다른 말로도 나오게 한다.
    doubleClick_->setProperty( "hc.settings.aliases", QStringList{ "solo", tr( "한쪽만" ), tr( "패널 하나" ), "F11" } );
    placement_->setProperty( "hc.settings.aliases", QStringList{ "solo", "quick view", tr( "전체 화면" ) } );
    Load( {} );
}

void SoloSettingsPage::Load( const QJsonObject& General )
{
    const QSignalBlocker Blocker( this );
    const auto Saved = General.value( "solo" ).toObject();
    writable_ = Saved.value( "version" ).toInt( 1 ) == 1;
    const auto Values = hc::solo::ReadSettings( General );
    doubleClick_->setChecked( Values.tabDoubleClick_ );
    remember_->setChecked( Values.rememberState_ );
    columns_->setCurrentIndex( columns_->findData( Values.wideColumns_ ? "wide" : "same" ) );
    placement_->setCurrentIndex( placement_->findData( Values.previewBeside_ ? "beside" : "full" ) );
    for( const auto& [Target, Check] : targets_ ) Check->setChecked( Values.Opens( Target ) );
    setEnabled( writable_ );
    setToolTip( writable_ ? QString{} : tr( "다른 버전의 단독 모드 설정을 보존합니다." ) );
    showKeys();
}

void SoloSettingsPage::Store( QJsonObject& General ) const
{
    if( !writable_ ) return;
    auto Values = General.value( "solo" ).toObject();
    Values["version"] = 1;
    Values["tabDoubleClick"] = doubleClick_->isChecked();
    Values["rememberState"] = remember_->isChecked();
    Values["columns"] = columns_->currentData().toString();
    Values["quickPlacement"] = placement_->currentData().toString();
    QJsonArray Open;
    for( const auto& [Target, Check] : targets_ ) if( Check->isChecked() ) Open.append( Target );
    Values["autoOpen"] = Open;
    General["solo"] = Values;
}

void SoloSettingsPage::showEvent( QShowEvent* Event )
{
    showKeys();
    QWidget::showEvent( Event );
}

void SoloSettingsPage::showKeys()
{
    QStringList Keys;
    for( const auto& Key : CommandKeys( TyStCommandMgr::GetInstance()->Retrieve(), "hc.panel.toggleSolo" ) )
        Keys.append( Key.toString( QKeySequence::NativeText ) );
    keys_->setText( Keys.isEmpty() ? tr( "단축키 없음" ) : tr( "단축키 %1" ).arg( Keys.join( ", " ) ) );
}
}
