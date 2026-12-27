#include "stdafx.h"
#include "tabSettingsPage.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/tabs/tabSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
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

Q_LOGGING_CATEGORY( lcTabSettings, "hc.settings.tabs" )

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
void Choose( QComboBox* Combo, const QVariant& Value ) { Combo->setCurrentIndex( qMax( 0, Combo->findData( Value ) ) ); }
}

TabSettingsPage::TabSettingsPage( QWidget* Parent ) : QWidget( Parent )
{
    setObjectName( "hc.settings.tabsPage" );
    auto* Root = new QVBoxLayout( this );
    auto* Columns = new fm::ui::CardColumns( 2 );
    Root->addWidget( Columns );
    Root->addStretch( 1 );

    const auto Toggle = [this]( const char* Name ) {
        auto* Switch = new fm::ui::Switch;
        Switch->setObjectName( Name );
        connect( Switch, &QCheckBox::toggled, this, &TabSettingsPage::edited );
        return Switch;
    };
    const auto Combo = [this]( const QString& Name, std::initializer_list<std::pair<QString, QVariant>> Items ) {
        auto* Result = new QComboBox;
        Result->setObjectName( Name );
        Result->setFixedWidth( ChoiceWidth );
        for( const auto& [Text, Value] : Items ) Result->addItem( Text, Value );
        connect( Result, &QComboBox::currentIndexChanged, this, &TabSettingsPage::edited );
        return Result;
    };
    const auto Choice = [&]( const char* Key, std::initializer_list<std::pair<QString, QVariant>> Items ) {
        return choices_[Key] = Combo( QStringLiteral( "hc.settings.tabs." ) + Key, Items );
    };
    // 도움말과 이름의 키는 사용자가 지정한 것을 보인다.
    const auto Key = []( const char* Id, const char* Fallback ) {
        const auto Keys = CommandKeys( TyStCommandMgr::GetInstance()->Retrieve(), Id );
        return Keys.isEmpty() ? QString::fromLatin1( Fallback ) : Keys.first().toString( QKeySequence::NativeText );
    };

    auto* Opening = AddCard( Columns, 0, tr( "열기와 닫기" ) );
    position_ = Combo( "hc.settings.newTabPosition", { { tr( "마지막" ), "last" }, { tr( "현재 탭 오른쪽" ), "right" }, { tr( "현재 탭 왼쪽" ), "left" }, { tr( "처음" ), "first" } } );
    AddRow( Opening, tr( "새 탭 위치" ), position_ );
    AddRow( Opening, tr( "닫은 뒤 고를 탭" ), Choice( "afterClose", { { tr( "직전에 있던 탭" ), "previous" }, { tr( "오른쪽 탭" ), "right" }, { tr( "왼쪽 탭" ), "left" } } ) );
    openExisting_ = Toggle( "hc.settings.tabs.openExisting" );
    AddRow( Opening, tr( "이미 열린 폴더면 그 탭으로 이동" ), openExisting_ );
    AddHint( Opening, tr( "즐겨찾기나 새 탭에서 열기로 같은 폴더를 다시 열 때 적용합니다." ) );
    closedCount_ = Combo( "hc.settings.tabs.closedCount", { { tr( "기억하지 않음" ), 0 }, { tr( "%1개" ).arg( 10 ), 10 }, { tr( "%1개" ).arg( 20 ), 20 }, { tr( "%1개" ).arg( 50 ), 50 } } );
    AddRow( Opening, tr( "닫은 탭 기억" ), closedCount_ );
    AddHint( Opening, tr( "HC를 끝내면 지웁니다." ) );

    auto* Switching = AddCard( Columns, 0, tr( "탭 바꾸기" ) );
    AddRow( Switching, tr( "%1 순서" ).arg( Key( "hc.tab.next", "Ctrl+Tab" ) ), Choice( "order", { { tr( "자리 순서" ), "position" }, { tr( "최근에 쓴 순서" ), "recent" } } ) );
    switcher_ = Toggle( "hc.settings.tabs.switcher" );
    AddRow( Switching, tr( "Ctrl을 누르고 있으면 전환 창 표시" ), switcher_ );

    auto* Locked = AddCard( Columns, 1, tr( "잠긴 탭" ) );
    AddRow( Locked, tr( "폴더 고정 탭에서 이동할 때" ), Choice( "lockedNavigate", { { tr( "새 탭에서 열기" ), "newTab" }, { tr( "잠기지 않은 탭에서 열기" ), "reuse" } } ) );
    AddRow( Locked, tr( "%1로 닫을 때" ).arg( Key( "hc.tab.close", "Ctrl+W" ) ), Choice( "lockedClose", { { tr( "닫지 않고 알리기" ), "notify" }, { tr( "바로 닫기" ), "close" } } ) );

    auto* Mouse = AddCard( Columns, 1, tr( "마우스" ) );
    AddRow( Mouse, tr( "탭 두 번 누르기" ), Choice( "doubleClick", { { tr( "단독 모드 전환" ), "solo" }, { tr( "탭 닫기" ), "close" }, { tr( "이름 바꾸기" ), "rename" },
        { tr( "잠금 전환" ), "lock" }, { tr( "하지 않음" ), "none" } } ) );
    AddRow( Mouse, tr( "탭 가운데 단추" ), Choice( "middleClick", { { tr( "탭 닫기" ), "close" }, { tr( "탭 복제" ), "duplicate" }, { tr( "하지 않음" ), "none" } } ) );
    AddRow( Mouse, tr( "빈 곳 두 번 누르기" ), Choice( "emptyDoubleClick", { { tr( "새 탭 열기" ), "newTab" }, { tr( "하지 않음" ), "none" } } ) );

    // 설정 찾기에서 다른 말로도 나오게 한다.
    choices_["doubleClick"]->setProperty( "hc.settings.aliases", QStringList{ "solo", tr( "더블클릭" ), tr( "단독 모드" ) } );
    choices_["middleClick"]->setProperty( "hc.settings.aliases", QStringList{ tr( "휠 클릭" ), "middle click" } );
    choices_["lockedNavigate"]->setProperty( "hc.settings.aliases", QStringList{ "lock", tr( "고정" ) } );
    position_->setProperty( "hc.settings.aliases", QStringList{ "tab", tr( "탭 순서" ) } );
    Load( {} );
}

void TabSettingsPage::Load( const QJsonObject& General )
{
    const QSignalBlocker Blocker( this );
    writable_ = General.value( "tabs" ).toObject().value( "version" ).toInt( 1 ) == 1;
    const auto Values = hc::tabs::ReadSettings( General );
    Choose( position_, General.value( "newTabPosition" ).toString( hc::defaults::DefaultValue( "general/newTabPosition" ).toString() ) );
    Choose( choices_["afterClose"], Values.afterClose_ );
    Choose( choices_["order"], Values.order_ );
    Choose( choices_["lockedNavigate"], Values.lockedNavigate_ );
    Choose( choices_["lockedClose"], Values.lockedClose_ );
    Choose( choices_["doubleClick"], Values.doubleClick_ );
    Choose( choices_["middleClick"], Values.middleClick_ );
    Choose( choices_["emptyDoubleClick"], Values.emptyDoubleClick_ );
    openExisting_->setChecked( Values.openExisting_ );
    switcher_->setChecked( Values.switcher_ );
    // 설정 파일에서 직접 적은 다른 개수도 그대로 보인다.
    if( closedCount_->findData( Values.closedCount_ ) < 0 ) closedCount_->addItem( tr( "%1개" ).arg( Values.closedCount_ ), Values.closedCount_ );
    Choose( closedCount_, Values.closedCount_ );
    setEnabled( writable_ );
    setToolTip( writable_ ? QString{} : tr( "다른 버전의 탭 설정을 보존합니다." ) );
}

void TabSettingsPage::Store( QJsonObject& General ) const
{
    if( !writable_ ) return;
    General["newTabPosition"] = position_->currentData().toString();
    auto Values = General.value( "tabs" ).toObject();
    Values["version"] = 1;
    for( auto It = choices_.cbegin(); It != choices_.cend(); ++It ) Values[It.key()] = It.value()->currentData().toString();
    Values["openExisting"] = openExisting_->isChecked();
    Values["switcher"] = switcher_->isChecked();
    Values["closedCount"] = closedCount_->currentData().toInt();
    General["tabs"] = Values;
}
}
