#pragma once

#include <QAbstractButton>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QImage>
#include <QLayout>
#include <QPainter>
#include <QPushButton>
#include <QScopeGuard>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <qt_windows.h>
#include <shellapi.h>

#include <memory>

#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/DialogFooter.h>
#include <fmwidgets/DialogHeader.h>

#include "qtDialogCaption.hpp"

namespace hc::ui {

struct DialogFrameOptions
{
    QString title_;                                     // header title; the window title when empty
    QString subtitle_;
    fm::ui::glyph::Glyph glyph_ = fm::ui::glyph::App;
    bool header_ = true;
    bool caption_ = true;                               // the header band is the title bar (board option B)
    bool outline_ = false;                              // distinct edges for overlapping file-job windows
};

/// 대화상자 골격 치수. 종이색은 Carbon 시안 결정 2(SPEC 규칙 7, hc-carbon-v11.css .dh · .db · .df):
/// 머리 위 · 왼쪽 16, 아래 16(15 + 띠 안쪽 마지막 줄에 그리는 1 px 구분선), 최소 높이 64(아이콘 32 + 16 + 16) ·
/// 본문 사방 16 · 줄 간격 16 · 바닥 줄 64(단추 32 + 위아래 15 + 버튼 영역 틀 1 px 씩 = 가장자리에서 16).
/// 다른 디자인은 예전 값(머리 20 · 14 · 12, 본문 20 · 12 · 간격 12, 바닥 20 · 12)을 그대로 쓴다.
struct DialogFrameMetrics
{
    QMargins header_;          // 오른쪽은 호출자가 캡션 단추 자리를 더한다
    int headerMinimum_ = 0;
    QMargins body_;
    int bodySpacing_ = 12;
    QMargins footer_;
};

inline DialogFrameMetrics FrameMetrics( const QWidget* Widget )
{
    if( fm::style::themeColorsFor( Widget ).isPaperFluent() )
        return { QMargins( 16, 16, 16, 16 ), 64, QMargins( 16, 16, 16, 16 ), 16, QMargins( 15, 15, 15, 15 ) };
    return { QMargins( 20, 14, 20, 12 ), 0, QMargins( 20, 12, 20, 12 ), 12, QMargins( 20, 12, 20, 12 ) };
}

/// Header band margins: the right edge keeps the title clear of the caption buttons when the band is the title bar.
inline QMargins HeaderBandMargins( const DialogFrameMetrics& Metrics, bool Caption, int CaptionWidth )
{
    auto Margins = Metrics.header_;
    if( Caption ) Margins.setRight( 8 + CaptionWidth );
    return Margins;
}

/// 골격 치수를 지금 적용하고, 디자인(종이색 여부)이 바뀔 때만 다시 적용한다. 밝기 전환 같은 테마 변경은
/// 치수를 바꾸지 않으므로, 대화상자가 줄인 여백(작업 확인 창의 좁은 배치 등)을 덮어쓰지 않는다.
template< typename ApplyFn >
inline void ApplyFrameMetrics( QWidget* Owner, ApplyFn Apply )
{
    const auto Paper = std::make_shared< bool >( fm::style::themeColorsFor( Owner ).isPaperFluent() );
    Apply();
    QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Owner, [Owner, Paper, Apply] {
        const bool Now = fm::style::themeColorsFor( Owner ).isPaperFluent();
        if( Now == *Paper ) return;
        *Paper = Now; Apply();
    } );
}

namespace detail {
// Initial activation is not a keyboard event, but a prompt must still reveal
// its current focus before the user presses Tab. Mouse input can hide it again.
class DialogKeyboardFocus final : public QObject
{
public:
    explicit DialogKeyboardFocus(QDialog* Dialog) : QObject(Dialog), dialog_(Dialog)
    { Dialog->installEventFilter(this); }
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override
    {
        if (Event->type() == QEvent::Show || Event->type() == QEvent::WindowActivate)
            QTimer::singleShot(0, this, [this] {
                if (!dialog_->isVisible()) return;
                dialog_->setAttribute(Qt::WA_KeyboardFocusChange);
                if (auto* Focus = dialog_->focusWidget()) Focus->update();
            });
        return QObject::eventFilter(Object, Event);
    }
private:
    QDialog* dialog_;
};

class DialogOutline final : public QWidget
{
public:
    explicit DialogOutline(QDialog* Dialog) : QWidget(Dialog), dialog_(Dialog)
    {
        setObjectName("hc.dialog.outline"); setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground); setFocusPolicy(Qt::NoFocus);
        Dialog->installEventFilter(this); setGeometry(Dialog->rect());
        QObject::connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
    }
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override
    {
        if (Event->type() == QEvent::Resize || Event->type() == QEvent::Show) { setGeometry(dialog_->rect()); raise(); }
        if (Event->type() == QEvent::WindowActivate || Event->type() == QEvent::WindowDeactivate || Event->type() == QEvent::PaletteChange) update();
        return QWidget::eventFilter(Object, Event);
    }
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        const auto Color = Colors[dialog_->isActiveWindow() ? fm::style::Token::Focus : fm::style::Token::Fg2];
        QPainter Painter(this); Painter.setPen(QPen(Color, 2)); Painter.setBrush(Qt::NoBrush);
        Painter.drawRect(QRectF(rect()).adjusted(1, 1, -1, -1));
    }
private:
    QDialog* dialog_;
};

/// Paper Fluent header band: a surface strip with a bottom line above the window-colored body.
class HeaderBand final : public QWidget
{
public:
    explicit HeaderBand( QWidget* Parent ) : QWidget( Parent )
    {
        QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>( &QWidget::update ) );
    }
protected:
    void paintEvent( QPaintEvent* ) override
    {
        const auto& Colors = fm::style::themeColorsFor( this );
        if( !Colors.isPaperFluent() ) return;
        QPainter Painter( this );
        Painter.fillRect( rect(), Colors[ fm::style::Token::Surface ] );
        Painter.fillRect( QRect( 0, height() - 1, width(), 1 ), Colors[ fm::style::Token::Line ] );
    }
};
}

/// Puts Header into a header band at the top of the dialog's layout. With Caption the band is the title bar:
/// it moves the window and carries minimize · close, so the dialog has no Windows title bar repeating the title.
/// Call before the dialog is first shown (MessageDialog · InputDialog set the frameless flag in setVisible).
inline QWidget* PlaceHeaderBand( QDialog* Dialog, QWidget* Header, bool Caption = true )
{
    auto* Band = new detail::HeaderBand( Dialog ); Band->setObjectName( QStringLiteral( "hc.dialog.headerBand" ) );
    auto* BandLayout = new QVBoxLayout( Band );
    // The right margin keeps the title clear of the caption buttons in the band's top-right corner.
    ApplyFrameMetrics( Band, [Band, BandLayout, Caption] {
        const auto Metrics = FrameMetrics( Band );
        BandLayout->setContentsMargins( HeaderBandMargins( Metrics, Caption, DialogCaption::kButtonsWidth ) );
        Band->setMinimumHeight( Metrics.headerMinimum_ );
    } );
    Header->setParent( Band ); BandLayout->addWidget( Header );
    if( auto* Layout = qobject_cast< QBoxLayout* >( Dialog->layout() ) ) Layout->insertWidget( 0, Band );
    if( Caption ) DialogCaption::Attach( Dialog, Band );
    return Band;
}

/// Gives a plain QDialog the Paper Fluent frame of DialogShell (board Prop-*): a header band, the existing
/// content in a padded body and a footer band. Widgets, object names and signal connections stay; only
/// their parent widget changes. Returns the footer row: a stretch first, so buttons added later sit right.
inline QHBoxLayout* ApplyDialogFrame( QDialog* Dialog, const DialogFrameOptions& Options = {} )
{
    // Changing flags recreates the window, which must not happen while a dialog is being shown.
    if( Dialog->windowFlags().testFlag( Qt::WindowContextHelpButtonHint ) && !Dialog->testAttribute( Qt::WA_WState_Created ) )
        Dialog->setWindowFlag( Qt::WindowContextHelpButtonHint, false );
    new detail::DialogKeyboardFocus(Dialog);
    auto* Body = new QWidget( Dialog ); Body->setObjectName( QStringLiteral( "hc.dialog.body" ) );
    // setLayout takes the layout out of the dialog and moves its widgets into the body.
    if( auto* Content = Dialog->layout() ) Body->setLayout( Content );
    auto* Layout = new QVBoxLayout( Dialog ); Layout->setContentsMargins( 0, 0, 0, 0 ); Layout->setSpacing( 0 );
    Layout->addWidget( Body, 1 );
    if( Options.header_ ) {
        auto* Header = new fm::ui::DialogHeader( Dialog ); Header->setObjectName( QStringLiteral( "hc.dialog.header" ) );
        Header->setTitle( Options.title_.isEmpty() ? Dialog->windowTitle() : Options.title_ );
        Header->setSubtitle( Options.subtitle_ ); Header->setSubtitleWrap( true ); Header->setGlyph( Options.glyph_ );
        PlaceHeaderBand( Dialog, Header, Options.caption_ );
    }
    auto* Footer = new fm::ui::DialogFooter( Dialog ); Footer->setObjectName( QStringLiteral( "hc.dialog.footer" ) );
    auto* Row = new QHBoxLayout( Footer ); Row->setSpacing( 8 ); Row->addStretch( 1 );
    ApplyFrameMetrics( Body, [Body, Row] {
        const auto Metrics = FrameMetrics( Body );
        if( auto* Content = Body->layout() ) Content->setContentsMargins( Metrics.body_ );
        Row->setContentsMargins( Metrics.footer_ );
    } );
    Layout->addWidget( Footer );
    if (Options.outline_) { Layout->setContentsMargins(2, 2, 2, 2); new detail::DialogOutline(Dialog); }
    return Row;
}

/// Moves a button box or a single button into the footer. A button box's first accept/yes button becomes
/// the Primary (accent) button; pass Primary for a lone button that is the dialog's main action.
inline void MoveToFooter( QHBoxLayout* Footer, QWidget* Buttons, bool Primary = false )
{
    if( !Footer || !Buttons ) return;
    Buttons->setParent( Footer->parentWidget() ); Footer->addWidget( Buttons );
    if( auto* Box = qobject_cast< QDialogButtonBox* >( Buttons ) ) {
        for( auto* Button : Box->buttons() ) {
            const auto Role = Box->buttonRole( Button );
            if( Role == QDialogButtonBox::AcceptRole || Role == QDialogButtonBox::YesRole ) { fm::style::setButtonRole( Button, fm::style::ButtonRole::Primary ); break; }
        }
    } else if( Primary ) fm::style::setButtonRole( Buttons, fm::style::ButtonRole::Primary );
}

/// Uses the Windows UAC shield as a button icon so the outline can show keyboard focus.
inline void SetElevationButtonIcon( QPushButton* Button )
{
    SHSTOCKICONINFO Stock{};
    Stock.cbSize = sizeof(Stock);
    const auto Release = qScopeGuard([&] { if (Stock.hIcon) DestroyIcon(Stock.hIcon); });
    QIcon Icon;
    if (SUCCEEDED(SHGetStockIconInfo(SIID_SHIELD, SHGSI_ICON, &Stock)) && Stock.hIcon)
        Icon = QIcon(QPixmap::fromImage(QImage::fromHICON(Stock.hIcon)));
    if (Icon.isNull()) Icon = Button->style()->standardIcon(QStyle::SP_VistaShield, nullptr, Button);
    Button->setIcon(Icon);
}

/// Wraps a dialog whose button box is already in its layout: header + body + footer with that box.
inline QHBoxLayout* ApplyDialogFrame( QDialog* Dialog, QDialogButtonBox* Buttons, const DialogFrameOptions& Options = {} )
{
    auto* Footer = ApplyDialogFrame( Dialog, Options ); MoveToFooter( Footer, Buttons ); return Footer;
}

}
