#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/workspace/draftStore.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Banner.h>
#include <fmwidgets/FlexLayout.h>
#include <fmwidgets/Button.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QPainter>
#include <QTableWidget>
#include <QHeaderView>
#include <QVBoxLayout>
#include <functional>
#include <algorithm>

namespace hc::ui {
// 복원 안내는 원본 선택이 바뀌어도 사라지지 않는다. 값과 이름은 서식으로 해석하지 않는다.
class DraftMessage final : public fm::ui::Banner
{
  public:
    explicit DraftMessage( QWidget* Parent ) : Banner( Parent )
    {
        layout()->setContentsMargins( 49, 8, 16, 8 );
        setMinimumHeight( 58 );
        for( auto* Field : findChildren<QLabel*>() )
        {
            Field->setTextFormat( Qt::PlainText );
            Field->setTextInteractionFlags( Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard );
        }
        const auto Fonts = [this] {
            for( auto* Field : findChildren<QLabel*>( Qt::FindDirectChildrenOnly ) )
                Field->setFont( fm::style::pixelFont( QApplication::font(), 15,
                    Field->objectName() == "bannerDetail" ? QFont::Normal : QFont::DemiBold ) );
        };
        Fonts();
        connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, Fonts );
    }

  protected:
    void paintEvent( QPaintEvent* ) override
    {
        using namespace fm::style;
        const auto& Colors = themeColorsFor( this );
        QPainter Paint( this );
        Paint.setRenderHint( QPainter::Antialiasing );
        Paint.setBrush( Colors[Token::Surface] );
        Paint.setPen( Colors[tone() == Warn ? Token::WarnLine : Token::Line] );
        Paint.drawRoundedRect( QRectF( rect() ).adjusted( .5, .5, -.5, -.5 ), 8, 8 );
        paintGlyph( &Paint, tone() == Warn ? Glyph::Warning : Glyph::Info, QRectF( 17, 11, 16, 16 ),
                    Colors[tone() == Warn ? Token::Warn : Token::Fg] );
    }
};

class DraftNotice final : public QWidget
{
  public:
    explicit DraftNotice( QWidget* Parent ) : QWidget( Parent )
    {
        setObjectName( "hc.workspace.draftNotice" );
        auto* Layout = new QVBoxLayout( this );
        Layout->setContentsMargins( 0, 0, 0, 0 );
        Layout->setSpacing( 16 );
        message_ = new DraftMessage( this );
        Layout->addWidget( message_ );
        hide();
    }

    static QString Time( const workspace::Draft& Item ) { return Item.touched_.toLocalTime().toString( "MM-dd HH:mm" ); }

    void Clear()
    {
        if( actions_ ) { actions_->hide(); actions_->deleteLater(); actions_ = nullptr; }
        if( values_ ) { values_->hide(); values_->deleteLater(); values_ = nullptr; }
        hide();
        message_->setText( {} );
        message_->setDetail( {} );
    }
    void Show( const QString& Title, const QString& Detail, fm::ui::Banner::Tone Level = fm::ui::Banner::Info )
    {
        Clear();
        message_->setTone( Level );
        message_->setText( Title );
        message_->setDetail( Detail );
        show();
    }
    void Conflict( const QString& Name, const QString& Before, const QString& Where, const QString& Current, const QString& Edited,
                   std::function<void()> Keep, std::function<void()> Reset )
    {
        Show( tr( "HC를 끈 뒤 값이 바뀌었습니다" ),
              tr( "고치던 값은 그대로 두었습니다. 어느 쪽을 쓸지 고를 때까지 저장할 수 없습니다." ), fm::ui::Banner::Warn );
        values_ = new QTableWidget( 3, 2, this );
        values_->setObjectName( "hc.workspace.draftComparison" );
        values_->setEditTriggers( QAbstractItemView::NoEditTriggers );
        values_->verticalHeader()->hide();
        values_->setFont( fm::style::pixelFont( QApplication::font(), 15 ) );
        values_->setHorizontalHeaderLabels( {Name, tr( "값" )} );
        values_->horizontalHeader()->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
        values_->horizontalHeader()->setFixedHeight( 36 );
        values_->horizontalHeader()->setStretchLastSection( true );
        values_->setColumnWidth( 0, std::clamp( width() * 2 / 5, 144, 250 ) );
        const QStringList Labels{tr( "고치기 시작할 때" ), Where, tr( "고치던 값" )};
        const QStringList Texts{Before, Current, Edited};
        for( int I = 0; I < 3; ++I )
        {
            values_->setItem( I, 0, new QTableWidgetItem( Labels[I] ) );
            values_->setItem( I, 1, new QTableWidgetItem( Texts[I] ) );
            values_->item( I, 0 )->setFont( fm::style::pixelFont( QApplication::font(), 15, QFont::DemiBold ) );
            values_->item( I, 1 )->setFont( fm::style::monoFont( 15 ) );
            values_->setRowHeight( I, 38 );
        }
        values_->setFixedHeight( 152 );
        layout()->addWidget( values_ );
        action( "keep", tr( "고치던 값으로 계속(&K)" ), std::move( Keep ) );
        action( "reset", tr( "지금 값으로 바꾸기(&R)" ), std::move( Reset ) );
    }
    void Missing( const QString& Title, const QString& Detail, const QString& Value, std::function<void()> Discard )
    {
        Show( Title, Detail, fm::ui::Banner::Warn );
        action( "copy", tr( "값 복사(&C)" ), [Value] { QApplication::clipboard()->setText( Value ); } );
        action( "discard", tr( "버리기(&D)" ), std::move( Discard ) );
    }
    void Expired( const workspace::Draft& Item, int Days )
    {
        Show( tr( "보관 기간 %1일이 지나 고치던 값을 지웠습니다" ).arg( Days ),
              Item.touched_.isValid()
                  ? tr( "%1 · 마지막으로 고치거나 연 때 %2. 탭과 고른 위치는 그대로입니다." ).arg( Item.title_, Time( Item ) )
                  : Item.title_.isEmpty() ? tr( "탭과 고른 위치는 그대로입니다." )
                                          : tr( "%1 · 탭과 고른 위치는 그대로입니다." ).arg( Item.title_ ) );
    }
    void Unreadable( int Count, std::function<void()> Remove )
    {
        Show( Count < 0 ? tr( "이 PC에서 보관한 값을 열 수 없습니다" ) : tr( "이 PC에서 열 수 없는 값이 %1개 있습니다" ).arg( Count ),
              tr( "다른 PC나 다른 Windows 계정에서 암호화한 값입니다." ), fm::ui::Banner::Warn );
        action( "delete", tr( "지우기(&D)" ), std::move( Remove ) );
    }

  private:
    DraftMessage* message_;
    QTableWidget* values_ = nullptr;
    QWidget* actions_ = nullptr;

    void action( const QString& Name, const QString& Text, std::function<void()> Run )
    {
        if( !actions_ )
        {
            actions_ = new QWidget( this );
            auto* Row = new fm::ui::FlexLayout( actions_ );
            Row->setContentsMargins( 0, 0, 0, 0 );
            Row->setWrap( fm::ui::FlexLayout::Wrap::Wrap );
            Row->setGap( 8 );
            layout()->addWidget( actions_ );
        }
        auto* Button = new fm::ui::Button( Text, actions_ );
        Button->setFont( fm::style::pixelFont( QApplication::font(), 15 ) );
        static_cast<fm::ui::FlexLayout*>( actions_->layout() )->addWidget( Button, 0, 0 );
        Button->setObjectName( "hc.workspace." + Name );
        connect( Button, &QPushButton::clicked, this, std::move( Run ) );
    }
};
}
