#include "stdafx.h"
#include "selection.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/FlexLayout.h>
#include <fmwidgets/Label.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAccessible>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    StaleStrip::StaleStrip( QWidget* Parent ) : QWidget( Parent )
    {
        auto* Outer = new QVBoxLayout( this ); Outer->setContentsMargins( 0, 0, 0, 0 );
        auto* Band = new Strip( Token::Alt, Qt::TopEdge | Qt::BottomEdge, this ); Outer->addWidget( Band );
        auto* Row = WrapRow( Band ); Row->setContentsMargins( 8, 4, 8, 4 );
        text_ = new fm::ui::Label( QString(), fm::ui::Label::Meta, Band ); text_->setElideMode( Qt::ElideRight ); text_->setTextFormat( Qt::PlainText );
        retry_ = new fm::ui::Button( tr( "다시 읽기(&R)" ), Band ); MakeSmall( retry_ );
        connect( retry_, &QPushButton::clicked, this, &StaleStrip::sigRetry );
        Row->addWidget( text_, 1, 1, 120 ); Row->addWidget( retry_, 0, 0 );
        hide();
    }

    void StaleStrip::Show( const QString& Text, const bool Retry )
    {
        const bool New = isHidden() || text_->text() != Text;
        retry_->setVisible( Retry ); text_->setText( Text ); setAccessibleName( Text ); setVisible( !Text.isEmpty() );
        if( Text.isEmpty() || !New ) return;
        QAccessibleEvent Alert( this, QAccessible::Alert ); QAccessible::updateAccessibility( &Alert );
    }

    QString StaleStrip::Text() const { return isHidden() ? QString() : text_->text(); }
}
