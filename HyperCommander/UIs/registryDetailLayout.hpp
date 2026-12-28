#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/FlexLayout.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <algorithm>

namespace hc::ui {
// 값 편집 화면에만 적용한다. 단독 모드의 상세 닫기 단추는 기존 제목 줄에 둔다.
inline QLabel* ValueDetailTitle( QWidget* Parent )
{
    auto* Title = new QLabel( Parent );
    Title->setTextFormat( Qt::PlainText );
    Title->setWordWrap( true );
    Title->setTextInteractionFlags( Qt::TextSelectableByMouse );
    const auto Apply = [Title] {
        Title->setFont( fm::style::pixelFont( QApplication::font(), 20, QFont::Normal ) );
        Title->setMinimumHeight( 27 );
    };
    Apply();
    QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Title, Apply );
    return Title;
}

inline QVBoxLayout* ValueDetailBody( QWidget* Parent, QHBoxLayout* TitleRow, QWidget* Recovery )
{
    auto* Layout = new QVBoxLayout( Parent );
    Layout->setContentsMargins( 0, 0, 0, 0 );
    Layout->setSpacing( 0 );
    TitleRow->setContentsMargins( 16, 16, 16, 9 );
    Layout->addLayout( TitleRow );
    // 숨긴 안내에는 별도의 빈 줄이 생기지 않도록 여백도 안내에 딸려 둔다.
    Recovery->setContentsMargins( 16, 0, 16, 8 );
    Layout->addWidget( Recovery );
    return Layout;
}

inline QTabWidget* ValueDetailTabs( QWidget* Parent )
{
    class TabBar final : public QTabBar
    {
      public:
        using QTabBar::QTabBar;
        QSize tabSizeHint( int Index ) const override
        {
            // 글자 양쪽 16과 탭 사이의 2를 포함한다. 이 줄에는 아이콘과 닫기 단추가 없다.
            return {fontMetrics().horizontalAdvance( tabText( Index ) ) + 34, QTabBar::tabSizeHint( Index ).height()};
        }
    };
    class DetailTabs final : public QTabWidget
    {
      public:
        explicit DetailTabs( QWidget* Parent ) : QTabWidget( Parent ) { setTabBar( new TabBar( this ) ); }
    };
    auto* Tabs = new DetailTabs( Parent );
    Tabs->setDocumentMode( true );
    Tabs->tabBar()->setExpanding( false );
    Tabs->tabBar()->setDrawBase( true );
    Tabs->setUsesScrollButtons( true );
    auto* Gap = new QWidget( Tabs );
    // QTabWidget는 모서리 위젯의 sizeHint로 첫 탭의 시작점을 계산한다.
    auto* Margin = new QHBoxLayout( Gap );
    Margin->setContentsMargins( 8, 0, 0, 0 );
    Tabs->setCornerWidget( Gap, Qt::TopLeftCorner );
    return Tabs;
}

class ValueDetailActions final : public QWidget
{
  public:
    explicit ValueDetailActions( QWidget* Parent ) : QWidget( Parent )
    {
        row_ = new fm::ui::FlexLayout( this );
        row_->setContentsMargins( 16, 9, 16, 8 );
        row_->setWrap( fm::ui::FlexLayout::Wrap::Wrap );
        row_->setGap( 8 );
    }
    fm::ui::Button* Add( const QString& Name, const QString& Text, const QString& Key = {} )
    {
        auto* Button = new fm::ui::Button( Text, this );
        Button->setObjectName( Name );
        Button->setCompact( true );
        if( !Key.isEmpty() ) Button->setKeyHint( Key );
        const auto Apply = [Button] {
            Button->setFont( fm::style::pixelFont( QApplication::font(), 12 ) );
        };
        Apply();
        connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Button, Apply );
        // 단축키 테두리까지 포함한 제품 단추의 sizeHint를 쓰고 좁으면 다음 줄로 보낸다.
        row_->addWidget( Button, 0, 0 );
        return Button;
    }
  protected:
    void paintEvent( QPaintEvent* ) override
    {
        QPainter Paint( this );
        Paint.fillRect( 0, 0, width(), 1, fm::style::themeColorsFor( this )[fm::style::Token::Line] );
    }
  private:
    fm::ui::FlexLayout* row_;
};

inline void ValueEditorActions( QVBoxLayout* Body, fm::ui::Button* Save, fm::ui::Button* Cancel )
{
    Body->setContentsMargins( 16, 16, 16, 16 );
    Body->setSpacing( 16 );
    auto* Row = new QHBoxLayout;
    Row->setSpacing( 8 );
    for( auto* Button : {Save, Cancel} )
    {
        const auto Apply = [Button] {
            Button->setFont( fm::style::pixelFont( QApplication::font(), 15 ) );
            Button->setFixedWidth( std::max( 64, Button->fontMetrics().horizontalAdvance( Button->text() ) + 32 ) );
        };
        Apply();
        QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Button, Apply );
        Row->addWidget( Button );
    }
    Row->addStretch();
    Body->addLayout( Row );
    Body->addStretch( 1 );
}

inline void FitValueEditor( QStackedWidget* Pages, bool Tall )
{
    // 여러 줄과 이진 편집기는 남는 높이를 쓰고, 단일 값은 단추 아래에 공간을 남긴다.
    auto* Body = static_cast<QVBoxLayout*>( Pages->parentWidget()->layout() );
    Body->setStretchFactor( Pages, Tall ? 1 : 0 );
    Body->setStretch( Body->count() - 1, Tall ? 0 : 1 );
}

inline void EnableValueSave( fm::ui::Button* Button, bool Enabled )
{
    Button->setRole( Enabled ? fm::ui::Button::Primary : fm::ui::Button::Normal );
    Button->setEnabled( Enabled );
}
}
