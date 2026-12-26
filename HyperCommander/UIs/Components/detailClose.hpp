#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBoxLayout>
#include <QCoreApplication>
#include <QLabel>

namespace hc::ui {

inline constexpr auto DetailCloseName = "hc.detail.close";

// 제목 바로 옆에 '상세'를 붙인다. 줄을 바꾸는 이름표의 sizeHint 는 한 줄 너비가 아니므로 글 너비로 잰다.
class CDetailTitleLayout final : public QHBoxLayout
{
  public:
    void setGeometry( const QRect& Rect ) override
    {
        QHBoxLayout::setGeometry( Rect );
        auto* Title = count() == 2 ? qobject_cast<QLabel*>( itemAt( 0 )->widget() ) : nullptr;
        auto* Extra = Title ? itemAt( 1 )->widget() : nullptr;
        if( !Extra || Extra->isHidden() ) return;
        const auto Margins = Title->contentsMargins();
        const int  Wanted = Title->fontMetrics().horizontalAdvance( Title->text() ) + Margins.left() + Margins.right() + 2 * Title->margin() + 2;
        if( Wanted >= Title->width() ) return;
        const int  Moved = Title->width() - Wanted;
        const bool Mirrored = Title->layoutDirection() == Qt::RightToLeft;
        Title->setGeometry( Title->geometry().adjusted( Mirrored ? Moved : 0, 0, Mirrored ? 0 : -Moved, 0 ) );
        Extra->setGeometry( Extra->geometry().adjusted( Mirrored ? 0 : -Moved, 0, Mirrored ? Moved : 0, 0 ) );
    }
};

// 상세 화면의 제목 줄. 단독 모드에서는 탭 줄이 없으므로 '상세'라는 표시와 닫기를 제목 옆에 둔다.
// 양쪽 보기에서는 탭이 그 일을 하므로 감춘다( CmpPanel::syncPanelChrome ).
inline QHBoxLayout* DetailTitleRow( QWidget* Title, QWidget* Parent )
{
    auto* Row = new CDetailTitleLayout;
    Row->setSpacing( 8 );
    Row->addWidget( Title, 1 );
    auto* Extra = new QWidget( Parent );
    Extra->setObjectName( DetailCloseName );
    auto* Inner = new QHBoxLayout( Extra );
    Inner->setContentsMargins( 0, 0, 0, 0 );
    Inner->setSpacing( 8 );
    Inner->addWidget( new fm::ui::Label( QCoreApplication::translate( "DetailTitleRow", "상세" ), fm::ui::Label::Meta, Extra ) );
    Inner->addStretch( 1 );
    // 태그 상세의 닫기와 같은 모양이다.
    auto* Close = new fm::ui::Button( Extra );
    Close->setGlyph( fm::ui::glyph::Close );
    Close->setCompact( true );
    Close->setFixedSize( 24, 24 );
    Close->setToolTip( QCoreApplication::translate( "DetailTitleRow", "상세 닫기" ) );
    Close->setAccessibleName( Close->toolTip() );
    QObject::connect( Close, &QAbstractButton::clicked, Close, [] {
        // 닫으면 이 단추도 사라진다. 누르기가 끝난 뒤에 닫는다.
        QMetaObject::invokeMethod( qApp, [] {
            if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge() ) Bridge->ExecuteCommand( "hc.viewer.close" );
        }, Qt::QueuedConnection );
    } );
    Inner->addWidget( Close );
    Row->addWidget( Extra, 0, Qt::AlignTop );
    Extra->hide();
    return Row;
}

}
