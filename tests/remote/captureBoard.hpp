#pragma once
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <QtWidgets>

namespace hc::tests
{
    struct CaptureFonts
    {
        fm::style::ThemeManager &theme_ = fm::style::ThemeManager::instance();
        fm::style::Design design_ = theme_.design();
        QFont original_ = QApplication::font();
        int px_ = theme_.uiFontPx(), monoPx_ = theme_.monoFontPx();
        QString mono_ = theme_.monoFontFamily();
        bool enabled_;
        explicit CaptureFonts(bool Enable) : enabled_(Enable)
        {
            if (!Enable)
                return;
            theme_.setDesign(fm::style::Design::PaperFluent);
            auto Font = QFont("Malgun Gothic");
            Font.setPixelSize(15);
            QApplication::setFont(Font);
            theme_.setUiFontPx(15);
            theme_.setMonoFont("D2Coding", 15);
        }
        ~CaptureFonts()
        {
            if (!enabled_)
                return;
            theme_.setDesign(design_);
            QApplication::setFont(original_);
            theme_.setUiFontPx(px_);
            theme_.setMonoFont(mono_, monoPx_);
        }
    };

    inline QPixmap Board(QWidget &Source, QString Title, QString Hint, int Height)
    {
        using fm::style::Token;
        const auto Colors = fm::style::themeColorsFor(&Source);
        const auto Dpr = Source.devicePixelRatioF();
        QPixmap Map(QSize(1440, Height) * Dpr);
        Map.setDevicePixelRatio(Dpr);
        Map.fill(Colors[Token::Win]);
        QPainter P(&Map);
        P.setPen(Colors[Token::Fg]);
        P.setFont(fm::style::pixelFont(QApplication::font(), 28));
        P.drawText(64, 76, Title);
        P.setPen(Colors[Token::Fg2]);
        P.setFont(QApplication::font());
        P.drawText(64, 104, Hint);
        return Map;
    }
} // namespace hc::tests
