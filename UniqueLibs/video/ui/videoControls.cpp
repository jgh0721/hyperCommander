#include "stdafx.h"
#include "videoControls.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/MenuIcons.h>
#include <fmstyle/ThemeManager.h>
#include <fmstyle/StylePaint.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <cmath>
#include <QtSvg/QSvgRenderer>
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    using fm::style::Token;
    // Match fm::ui::Label's lifetime and refresh order for custom video controls.
    // Always start from the current application font, not the widget's previous override.
    void BindVideoStyle(QObject *Owner, const std::function<void()> &Apply)
    {
        auto &Theme = fm::style::ThemeManager::instance();
        QObject::connect(&Theme, &fm::style::ThemeManager::changed, Owner, Apply);
        QObject::connect(&Theme, &fm::style::ThemeManager::fontsChanged, Owner, Apply);
        Apply();
    }
    void BindVideoFont(QWidget *Widget, int Px, QFont::Weight Weight)
    {
        BindVideoStyle(
            Widget, [Widget, Px, Weight] { Widget->setFont(fm::style::pixelFont(QApplication::font(), Px, Weight)); });
    }
    // Description in fm::ui::Label uses 13px. Video forms use the regular 15px body size.
    QLabel *VideoSecondaryLabel(const QString &Text)
    {
        auto Label = new QLabel(Text);
        BindVideoStyle(Label, [Label] {
            auto Pal = Label->palette();
            Pal.setColor(QPalette::WindowText, fm::style::themeColorsFor(Label)[Token::Fg2]);
            Label->setPalette(Pal);
            Label->setFont(fm::style::pixelFont(QApplication::font(), 15));
        });
        return Label;
    }
    QIcon VideoGlyphIcon(const QString &Key, QColor Ink, QColor Active)
    {
        QIcon Result;
        for (auto Mode : {QIcon::Normal, QIcon::Active})
        {
            if (Mode == QIcon::Active && !Active.isValid())
                continue;
            for (qreal Dpr : {1., 1.25, 1.5, 2.})
            {
                QPixmap Pix(qRound(16 * Dpr), qRound(16 * Dpr));
                Pix.setDevicePixelRatio(Dpr);
                Pix.fill(Qt::transparent);
                QPainter P(&Pix);
                VideoGlyph(P, Key, QRectF(0, 0, 16, 16), Mode == QIcon::Normal ? Ink : Active);
                P.end();
                Result.addPixmap(Pix, Mode);
            }
        }
        return Result;
    }
    void VideoShadow(QPainter &P, QRectF Panel, int Radius, bool Dark)
    {
        // CSS shadow2: offset 0 4, blur 12 (sigma 6). Match cumulative opacity
        // at each distance from the edge, accounting for source-over blending.
        QColor Ink = Dark ? QColor(Qt::black) : QColor(23, 23, 15);
        const double Strength = Dark ? .55 : .16;
        Panel.translate(0, 4);
        P.setPen(Qt::NoPen);
        int Previous = 0;
        for (int D = 12; D >= -4; --D)
        {
            const int Target = qRound(255 * Strength * .5 * std::erfc((D - .5) / (6 * std::sqrt(2.))));
            if (Target == Previous)
                continue;
            Ink.setAlpha(qRound((Target - Previous) * 255. / (255 - Previous)));
            P.setBrush(Ink);
            P.drawRoundedRect(Panel.adjusted(-D, -D, D, D), Radius + D, Radius + D);
            Previous = Target;
        }
    }
    QColor VideoHover(const QWidget *Widget)
    {
        return fm::style::themeColorsFor(Widget).isDark() ? QColor("#2A2A26") : QColor("#F0F0EB");
    }
    void VideoGlyph(QPainter &P, const QString &Key, QRectF R, QColor Ink)
    {
        // kit.mjs uses the same 16-unit viewBox for menu and transport icons.
        static const QHash<QString, QByteArray> Paths{
            {"play", "<path d='M4.5 2.5v11l9-5.5z' fill='%1'></path>"},
            {"pause", "<path d='M4 3h3v10H4zM9 3h3v10H9z' fill='%1'></path>"},
            {"previous", "<path d='M12.5 3v10L5 8z' fill='%1'></path><path d='M3.5 3v10' stroke='%1'></path>"},
            {"next", "<path d='M3.5 3v10L11 8z' fill='%1'></path><path d='M12.5 3v10' stroke='%1'></path>"},
            {"back10", "<path d='M3.2 5.2A5.8 5.8 0 1 1 2.2 8.5M3 2v3.4h3.4' fill='none' stroke='%1'></path>"},
            {"forward10", "<path d='M12.8 5.2A5.8 5.8 0 1 0 13.8 8.5M13 2v3.4H9.6' fill='none' stroke='%1'></path>"},
            {"subtitle", "<rect x='1.5' y='3.5' width='13' height='9' rx='1.5' fill='none' stroke='%1'></rect><path "
                         "d='M4 8h3M8.5 8H12M4 10.2h5M10.5 10.2H12' stroke='%1'></path>"},
            {"audio", "<path d='M2.5 6.5v3M5 4.5v7M7.5 2.5v11M10 5v6M12.5 6.5v3' fill='none' stroke='%1'/>"},
            {"sound", "<path d='M2.5 6h2.5l3.5-3v10L5 10H2.5zM11 5.5a3.5 3.5 0 0 1 0 5M12.5 3.5a6 6 0 0 1 0 9' "
                      "fill='none' stroke='%1'/>"},
            {"mute", "<path d='M2.5 6h2.5l3.5-3v10L5 10H2.5zM11 6l3.5 4M14.5 6L11 10' fill='none' stroke='%1'/>"},
            {"pip", "<rect x='1.5' y='3.5' width='13' height='9.5' rx='1' fill='none' stroke='%1'></rect><rect x='8' "
                    "y='8' width='5' height='3.5' fill='%1'></rect>"},
            {"return", "<path d='M8 13H2.5a1 1 0 0 1-1-1V4.500a1 1 0 0 1 1-1h11a1 1 0 0 1 1 1V8M11.500 7L6 10.500M6 "
                       "7.500v3h3' fill='none' stroke='%1'></path>"},
            {"fullscreen",
             "<path d='M2.5 6V2.5H6M10 2.5h3.5V6M13.500 10v3.500H10M6 13.500H2.500V10' fill='none' stroke='%1'/>"},
            {"exitFull", "<path d='M6 2.500V6H2.500M13.500 6H10V2.500M10 13.500V10h3.500M2.500 10H6v3.500' fill='none' "
                         "stroke='%1'/>"},
            {"more", "<path d='M2.500 7h2v2h-2zM7 7h2v2H7zM11.500 7h2v2h-2z' fill='%1'></path>"},
            {"minus", "<path d='M4 8h8' fill='none' stroke='%1'/>"},
            {"plus", "<path d='M8 4v8M4 8h8' fill='none' stroke='%1'/>"},
            {"close", "<path d='M4.500 4.500l7 7M11.500 4.500l-7 7' fill='none' stroke='%1'/>"},
            {"check", "<path d='M3.500 8.500l3 3 6-7' fill='none' stroke='%1' stroke-width='1.500'></path>"},
            {"right", "<path d='M6 4l4 4-4 4' fill='none' stroke='%1'/>"},
            {"camera", "<path d='M1.500 5.500h3l1-2h5l1 2h3v7h-13z' fill='none' stroke='%1'></path><circle cx='8' "
                       "cy='8.800' r='2.200' fill='none' stroke='%1'></circle>"},
            {"copy", "<path d='M5.500 5.500h7v8h-7zM3.500 10.500v-8h7' fill='none' stroke='%1'/>"},
            {"repeat", "<path d='M2.500 6V4.500a1 1 0 0 1 1-1h9M10.500 1.500l2 2-2 2M13.500 10v1.500a1 1 0 0 1-1 "
                       "1h-9M5.500 14.500l-2-2 2-2' fill='none' stroke='%1'></path>"},
            {"ratio", "<rect x='1.500' y='3.500' width='13' height='9' rx='1' fill='none' stroke='%1'></rect><path "
                      "d='M4 8V6h2M12 8v2h-2' fill='none' stroke='%1'></path>"},
            {"rotate",
             "<path d='M10.500 4.500h3v-3M13.200 4.500A5.500 5.500 0 1 0 13.500 9' fill='none' stroke='%1'/>"},
            {"end", "<path d='M3 3.500v9M6 8h7.500M10.500 5l3 3-3 3' fill='none' stroke='%1'/>"},
            {"info", "<circle cx='8' cy='8' r='5.500' fill='none' stroke='%1'></circle><path d='M8 7.300v3.700M8 "
                     "4.800v1.200' stroke='%1'></path>"},
            {"convert",
             "<path d='M2.500 6h9M9 3.500L11.500 6M13.500 10h-9M7 12.500L4.500 10' fill='none' stroke='%1'/>"},
            {"view", "<path d='M1.500 8s2.500-4 6.500-4 6.500 4 6.500 4-2.500 4-6.500 4-6.500-4-6.500-4z' fill='none' "
                     "stroke='%1'></path><circle cx='8' cy='8' r='1.800' fill='none' stroke='%1'></circle>"},
            {"folder", "<path d='M1.500 4.500v8h11l2-5h-11l-2 5M1.500 4.500v-1h4l1 1h5v3' fill='none' stroke='%1'/>"},
            {"gear", "<circle cx='8' cy='8' r='2' fill='none' stroke='%1'></circle><path d='M8 1.500v2.300M8 "
                     "12.200v2.300M1.500 8h2.300M12.200 8h2.300M3.400 3.400L5 5M11 11l1.600 1.600M12.600 3.400L11 5M5 "
                     "11l-1.600 1.600' stroke='%1'></path>"}};
        auto Body = Paths.value(Key);
        if (Body.isEmpty())
            return;
        const auto Color = Ink.name().toLatin1();
        const auto CacheKey = QStringLiteral("video.icon.") + Key + Ink.name() + QString::number(R.width()) + "/" +
                              QString::number(P.device()->devicePixelRatioF());
        QPixmap Picture;
        if (!QPixmapCache::find(CacheKey, &Picture))
        {
            const qreal Dpr = P.device()->devicePixelRatioF();
            Picture = QPixmap(qRound(R.width() * Dpr), qRound(R.height() * Dpr));
            Picture.setDevicePixelRatio(Dpr);
            Picture.fill(Qt::transparent);
            QPainter Icon(&Picture);
            Icon.setRenderHint(QPainter::Antialiasing);
            Icon.scale(R.width() / 16., R.height() / 16.);
            QSvgRenderer Renderer(
                QByteArray("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16' fill='none'>") +
                Body.replace("%1", Color) + "</svg>");
            Renderer.render(&Icon, QRectF(0, 0, 16, 16));
            if (Key == "back10" || Key == "forward10")
            {
                QFont F("Segoe UI");
                F.setPixelSize(56);
                F.setBold(true);
                Icon.setFont(F);
                Icon.setPen(Ink);
                Icon.scale(.1, .1);
                Icon.drawText(QPointF((Key == "back10" ? 83 : 77) - QFontMetricsF(F).horizontalAdvance("10") / 2., 110),
                              "10");
            }
            Icon.end();
            QPixmapCache::insert(CacheKey, Picture);
        }
        P.drawPixmap(R.topLeft(), Picture);
    }
    VideoButton::VideoButton(QString Icon, QString Label, int Size, bool Overlay, QWidget *Parent)
        : QAbstractButton(Parent), iconKey_(Icon), overlay_(Overlay)
    {
        SetLabel(Label);
        setFixedSize(Size, Size);
        setFocusPolicy(Qt::NoFocus);
        setMouseTracking(true);
        BindVideoFont(this, 15);
        setAttribute(Qt::WA_Hover);
    }
    void VideoButton::SetLabel(const QString &Name)
    {
        setAccessibleName(Name);
        setToolTip(Name);
    }
    // Keep the product button states and the design's 16-pixel content insets.
    void VideoChoice::paintEvent(QPaintEvent *)
    {
        QPainter P(this);
        QStyleOptionComboBox Combo;
        initStyleOption(&Combo);
        QStyleOptionButton Button;
        Button.initFrom(this);
        style()->drawControl(QStyle::CE_PushButtonBevel, &Button, &P, this);
        const auto &T = fm::style::themeColorsFor(this);
        if (hasFocus() || Combo.state.testFlag(QStyle::State_On))
            P.fillRect(4, height() - 3, width() - 8, 2, T[Token::Accent]);
        if (!isEnabled())
            P.setOpacity(.45);
        P.setPen(T[Token::Fg]);
        const auto Field = rect().adjusted(17, 0, -41, 0);
        P.drawText(Field, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                   fontMetrics().elidedText(currentText(), Qt::ElideRight, Field.width()));
        P.translate(width() - 25, height() / 2);
        P.rotate(90);
        VideoGlyph(P, "right", QRectF(-8, -8, 16, 16), T[Token::Fg2]);
    }
    void VideoButton::paintEvent(QPaintEvent *)
    {
        QPainter P(this);
        P.setRenderHint(QPainter::Antialiasing);
        const auto &T = fm::style::themeColorsFor(this);
        auto Ink = overlay_ ? QColor(Qt::white) : T[Token::Fg];
        P.setPen(Qt::NoPen);
        bool Disc = overlay_ && height() == 48;
        if (!overlay_ && height() == 48)
        {
            P.setBrush(T[Token::AccentSoft]);
            P.drawRoundedRect(rect(), 8, 8);
            Ink = T[Token::Accent];
        }
        else if (isEnabled() && (underMouse() || isDown() || isChecked() || Disc))
        {
            const bool Open = isChecked() || isDown();
            P.setBrush(Disc       ? QColor(15, 15, 13, 153)
                       : overlay_ ? QColor(255, 255, 255, Open ? 61 : 41)
                       : Open     ? T[Token::AccentSoft]
                                  : VideoHover(this));
            if (Open && !overlay_)
                Ink = T[Token::AccentFg];
            P.drawRoundedRect(rect(), Disc ? 24 : 4, Disc ? 24 : 4);
        }
        if (!isEnabled())
            P.setOpacity(.45);
        auto N = iconKey_.isEmpty() ? 0 : qMax(16, height() / 2);
        int Space = N && !text().isEmpty() ? 6 : 0;
        const auto Text =
            N ? fontMetrics().elidedText(text(), Qt::ElideRight, qMax(0, width() - N - Space - 16)) : text();
        int X = (width() - N - Space - fontMetrics().horizontalAdvance(Text)) / 2;
        if (N)
            VideoGlyph(P, iconKey_, QRectF(X, (height() - N) / 2, N, N), Ink);
        P.setPen(Ink);
        P.drawText(rect().adjusted(X + N + Space, 0, 0, 0), Qt::AlignVCenter | Qt::TextSingleLine, Text);
        if (hasFocus())
        {
            P.setPen(QPen(T[Token::Focus], 2));
            P.setBrush(Qt::NoBrush);
            P.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 4, 4);
        }
    }
    VideoOverlay::VideoOverlay(QWidget *Parent, bool Full, bool Pip)
        : QWidget(Parent,
                  Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus),
          full_(Full), pip_(Pip)
    {
        setObjectName("video.overlay");
        if (Pip)
            BindVideoFont(this, 12);
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setMouseTracking(true);
        if (!Full && !Pip)
            setWindowFlag(Qt::WindowTransparentForInput);
        if (Full || Pip)
            fm::style::ThemeScope::set(
                this, fm::style::ThemeColors(fm::style::Variant::Dark, fm::style::Design::PaperFluent));
    }
    void VideoOverlay::paintEvent(QPaintEvent *)
    {
        QPainter P(this);
        P.setCompositionMode(QPainter::CompositionMode_Source);
        // Windows passes clicks through zero-alpha pixels. Fill before antialiasing to keep fractional-DPI edges.
        P.fillRect(rect(), controls_ && pip_ ? QColor(0, 0, 0, 1) : QColor(Qt::transparent));
        P.setCompositionMode(QPainter::CompositionMode_SourceOver);
        P.setRenderHint(QPainter::Antialiasing);
        if (pip_)
        {
            // The translucent tool is separate from the native video window.
            // Keep the hit-test fill above, then clip only the visible painting.
            QPainterPath Clip;
            Clip.addRoundedRect(QRectF(rect()), PipCornerRadius, PipCornerRadius);
            P.setClipPath(Clip);
        }
        if (dim_)
            P.fillRect(rect(), QColor(15, 15, 13, 115));
        P.setPen(Qt::white);
        if (controls_ && pip_)
        {
            // The display draws the shade beneath subtitle pixels.
            P.setFont(font());
            P.drawText(44, 8, width() - 88, 32, Qt::AlignVCenter,
                       P.fontMetrics().elidedText(title_, Qt::ElideMiddle, width() - 88));
            if (width() > 300)
            {
                P.drawLine(width() - 10, height() - 2, width() - 2, height() - 10);
                P.drawLine(width() - 6, height() - 2, width() - 2, height() - 6);
            }
        }
        if (controls_ && full_)
        {
            QLinearGradient Head(0, 0, 0, 112);
            Head.setColorAt(0, QColor(0, 0, 0, 168));
            Head.setColorAt(1, Qt::transparent);
            P.fillRect(0, 0, width(), 112, Head);
            QLinearGradient Foot(0, height() - 136, 0, height());
            Foot.setColorAt(0, Qt::transparent);
            Foot.setColorAt(.56, QColor(0, 0, 0, 204));
            P.fillRect(0, height() - 136, width(), 136, Foot);
            P.setFont(fm::style::pixelFont(font(), 20));
            P.drawText(24, 16, width() - 48, 28, Qt::AlignVCenter,
                       P.fontMetrics().elidedText(title_, Qt::ElideMiddle, width() - 48));
            P.setFont(fm::style::pixelFont(font(), 12));
            P.drawText(24, 48, width() - 48, 18, Qt::AlignVCenter,
                       P.fontMetrics().elidedText(chapter_, Qt::ElideRight, width() - 48));
        }
        if (big_)
        {
            P.setPen(Qt::NoPen);
            P.setBrush(QColor(15, 15, 13, 184));
            P.drawEllipse(rect().center(), 32, 32);
            VideoGlyph(P, "play", QRectF(rect().center() - QPoint(16, 16), QSize(32, 32)), Qt::white);
        }
        if (!osd_.isEmpty())
        {
            P.setFont(fm::style::pixelFont(font(), 14));
            auto Text = P.fontMetrics().elidedText(osd_, Qt::ElideRight, width() - 56);
            const int Top = full_ && controls_ ? 76 : pip_ && osdBelowTitle_ ? 44 : 16;
            QRect R(16, Top, P.fontMetrics().horizontalAdvance(Text) + 24, 32);
            P.setPen(Qt::NoPen);
            P.setBrush(QColor(15, 15, 13, 199));
            P.drawRoundedRect(R, 4, 4);
            P.setPen(Qt::white);
            P.drawText(R, Qt::AlignCenter, Text);
        }
        if (pip_)
        {
            // Keep contrast over light and dark frames even without a DWM border.
            P.setBrush(Qt::NoBrush);
            P.setPen(QPen(QColor(0, 0, 0, 128), 1));
            P.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), PipCornerRadius - .5, PipCornerRadius - .5);
            P.setPen(QPen(QColor(255, 255, 255, 56), 1));
            P.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), PipCornerRadius - 1.5, PipCornerRadius - 1.5);
        }
    }
} // namespace hc::video
