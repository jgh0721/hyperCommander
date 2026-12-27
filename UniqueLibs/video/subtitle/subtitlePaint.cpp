#include "stdafx.h"
#include "subtitlePaint.hpp"
/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video::subtitle
{
    SubtitleLayer Paint(const QList<const Cue *> &Cues, QSize Size, const SubtitleStyle &Style, bool Secondary,
                        bool Pip, double Dpr)
    {
        if (Cues.isEmpty() || Size.width() < 8 || Size.height() < 8)
            return {};
        const auto &First = *Cues.first();
        const qreal Scale = Size.height() / 1080.;
        const int Outline = qBound(0, qRound(Style.outline_ * Scale), Size.height() / 16);
        const double Bottom = Style.bottom_ / 1080. * (Pip ? 5. / 6. : 1.);
        const int Margin = qMin(Size.height() / 2, qRound(Size.height() * Bottom));
        const int Pad = Outline + 2;
        const int Available = Size.height() - Margin - 2 * Pad;
        const int Width = qMin(Size.width() - 2 * Pad, qRound(Size.width() * .94 * First.width_ / 100));
        if (Width < 4 || Available < 6)
            return {};
        QString Text;
        QList<QTextLayout::FormatRange> Formats;
        for (const auto *C : Cues)
        {
            if (C->text_.isEmpty())
                continue;
            if (!Text.isEmpty())
                Text += QChar::LineSeparator;
            for (auto F : C->formats_)
            {
                F.start += int(Text.size());
                if (Secondary)
                    F.format.clearForeground();
                Formats.append(F);
            }
            Text += C->text_;
            if (Text.size() >= MaxLine)
                break;
        }
        if (Text.isEmpty())
            return {};
        Text.replace('\n', QChar::LineSeparator);
        QFont Font;
        Font.setFamilies({Style.font_.isEmpty() ? QStringLiteral("Malgun Gothic") : Style.font_, "Segoe UI Emoji",
                          "Microsoft YaHei", "Segoe UI"});
        Font.setBold(Style.bold_);
        // Apply the user's percentage after the logical minimum, before rasterization.
        const auto Base = qMax(13. * Dpr, .054 * Size.height()) * Style.size_ / 56.;
        int Pixels = qBound(4, qRound(Base * (Secondary ? .78 : 1.)), Available);
        QTextOption Option;
        Option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        QTextLayout Layout;
        Layout.setText(Text);
        Layout.setFormats(Formats);
        Layout.setTextOption(Option);
        Layout.setCacheEnabled(true);
        qreal Height = 0, Longest = 0;
        for (;;)
        {
            Font.setPixelSize(Pixels);
            Layout.setFont(Font);
            Layout.beginLayout();
            Height = Longest = 0;
            for (;;)
            {
                auto Line = Layout.createLine();
                if (!Line.isValid())
                    break;
                Line.setLineWidth(Width);
                Longest = qMax(Longest, Line.naturalTextWidth());
                // Center the baseline in the design's 1.35em line box. Keep larger inline runs intact.
                const auto Advance = qMax(Line.height(), qreal(qRound(1.35 * Pixels)));
                Line.setPosition({0, Height + (Advance - Line.height()) * .5});
                Height += Advance;
                if (Height > Available && Pixels > 4)
                    break;
                if (Height > 4 * Available)
                    break;
            }
            Layout.endLayout();
            if (Height <= Available || Pixels <= 4)
                break;
            Pixels = qMax(4, Pixels * 4 / 5);
        }
        auto Offset = [&](int Extra) {
            return First.alignment_ == Qt::AlignLeft ? 0 : First.alignment_ == Qt::AlignRight ? Extra : Extra / 2;
        };
        for (int I = 0; I < Layout.lineCount(); ++I)
        {
            auto Line = Layout.lineAt(I);
            Line.setPosition({qreal(Offset(qRound(Longest - Line.naturalTextWidth()))), Line.y()});
        }
        const int W = qMin(Width, qCeil(Longest)) + 2 * Pad, H = qCeil(Height) + 2 * Pad;
        QImage Glyphs(W, H, QImage::Format_ARGB32_Premultiplied);
        Glyphs.fill(Qt::transparent);
        QPainter Painter(&Glyphs);
        Painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        auto Ink = Secondary ? QColor("#F6E7A6") : QColor::fromString(Style.color_);
        Painter.setPen(Ink.isValid() ? Ink : Qt::white);
        Layout.draw(&Painter, {qreal(Pad), qreal(Pad)});
        Painter.end();
        QImage Image(W, H, Glyphs.format());
        const auto Bg = QColor::fromString(Style.background_);
        Image.fill(Bg.isValid() ? Bg : QColor(Qt::transparent));
        Painter.begin(&Image);
        if (Outline)
        {
            // Stroke the cached alpha mask, avoiding per-glyph vector stroking for complex CJK fonts.
            QImage Mask = Glyphs;
            QPainter Black(&Mask);
            Black.setCompositionMode(QPainter::CompositionMode_SourceIn);
            Black.fillRect(Mask.rect(), Qt::black);
            Black.end();
            for (int Y = -Outline; Y <= Outline; ++Y)
            {
                const int X = qRound(std::sqrt(double(Outline * Outline - Y * Y)));
                Painter.drawImage(-X, Y, Mask);
                if (X)
                    Painter.drawImage(X, Y, Mask);
                if (X > qAbs(Y))
                {
                    Painter.drawImage(Y, -X, Mask);
                    Painter.drawImage(Y, X, Mask);
                }
            }
        }
        Painter.drawImage(0, 0, Glyphs);
        Painter.end();
        if (H > Available + 2 * Pad)
            Image = Image.scaledToHeight(Available + 2 * Pad, Qt::SmoothTransformation);
        const auto X = qBound(0, Size.width() * First.x_ / 100 - Offset(Image.width()), Size.width() - Image.width());
        // Bottom percentages anchor the line box, but even at 0% the outline must fit on screen.
        const int Padding = qRound(double(Pad) * Image.height() / H);
        const int Gap = qMax(0, Margin - Padding);
        const auto Y = First.y_ < 0 ? Size.height() - Gap - Image.height()
                                    : qMin(Size.height() * First.y_ / 100, Size.height() - Image.height());
        return {{X, Y}, Image, Padding};
    }
} // namespace hc::video::subtitle
