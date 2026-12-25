#pragma once

/// 외부 라이브러리
#include <fmstyle/Glyphs.h>
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBoxLayout>
#include <QCoreApplication>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>

namespace hc::search
{
    using T = fm::style::Token;
    using G = fm::style::Glyph;
    using Colors = fm::style::ThemeColors;
    using fm::style::themeColorsFor;
    using fm::style::paintGlyph;

    inline QFont face(const QWidget* Widget, int Size, bool Strong = false)
    {
        auto Font = Widget->font();
        const auto Base = fm::style::ThemeManager::instance().uiFontPx();
        Font.setPixelSize(qRound(Size*Base/15.));
        Font.setWeight(Strong ? QFont::DemiBold : QFont::Normal);
        return Font;
    }

    inline QFont searchMono()
    {
        return QCoreApplication::instance()->property("searchMono").value<QFont>();
    }

    inline void setFace(QWidget* Target,int Size)
    {
        Target->setProperty("searchFontSize",Size);
        Target->setFont(face(Target,Size));
    }

    inline void refreshFaces(QWidget* Root)
    {
        for (auto* W : Root->findChildren<QWidget*>()) {
            const int Size = W->property("searchFontSize").toInt();
            if (Size>0) W->setFont(face(Root,Size,W->font().weight()>=QFont::DemiBold));
        }
    }

    inline QColor mix(QColor Base, QColor Top, int Percent)
    {
        auto Blend = [Percent](int A, int B) { return (A * (100 - Percent) + B * Percent + 50) / 100; };
        return QColor(Blend(Base.red(), Top.red()), Blend(Base.green(), Top.green()), Blend(Base.blue(), Top.blue()));
    }

    inline void frame(QPainter& P, QRect Area, QBrush Fill, QColor Line, int Radius = 6)
    {
        P.save();
        P.setRenderHint(QPainter::Antialiasing);
        P.setPen(Line);
        P.setBrush(Fill);
        P.drawRoundedRect(QRectF(Area).adjusted(.5, .5, -.5, -.5), Radius, Radius);
        P.restore();
    }

    class Strip final : public QWidget
    {
    public:
        using Draw = std::function<void(QPainter&, const Colors&, QRect)>;
        Strip(QWidget* Parent, QString Name, int Height, Draw Paint = {}) : QWidget(Parent), draw_(std::move(Paint))
        {
            setObjectName(Name);
            if (Height) setFixedHeight(Height);
        }

        QHBoxLayout* Row(int Left = 8, int Right = 8)
        {
            auto* Layout = new QHBoxLayout(this);
            Layout->setContentsMargins(Left, 0, Right, 0);
            Layout->setSpacing(8);
            return Layout;
        }

    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter P(this);
            const auto& C = themeColorsFor(this);
            P.fillRect(rect(), C[T::Win]);
            if (draw_) draw_(P, C, rect());
        }

    private:
        Draw draw_;
    };

    class BarButton final : public QToolButton
    {
    public:
        enum Kind { Normal, Flat, Field, Segment, Chip, Primary };
        Kind kind_ = Normal;
        G glyph_ = G::None;
        QString hint_, badge_;
        T dot_ = T::Count, textColor_ = T::Fg;
        bool plainOff_ = false; // 쓸 수 없을 때 강조색을 빼고 글자만 옅게 그린다.

        BarButton(QWidget* Parent, QString Name, QString Text, int Width, int Height, Kind Look = Normal)
            : QToolButton(Parent), kind_(Look)
        {
            setText(Text);
            setObjectName(Name);
            setFocusPolicy(Qt::StrongFocus);
            setFixedSize(Width, Height);
            setFace(this,Height == 24 ? 12 : 15);
        }

    private:
        void paintOff(QPainter& P)
        {
            const auto& C = themeColorsFor(this);
            const QColor Soft(C.isDark() ? 0x5f5f57 : 0xb9b8a6);
            const auto Fill = mix(C[T::Win],C[T::Fg],4);
            frame(P,rect(),Fill,C[T::BtnLine]);
            P.setFont(font());
            P.setPen(Soft);
            if (hint_.isEmpty()) { P.drawText(rect(),Qt::AlignCenter,text()); return; }
            P.drawText(rect().adjusted(17,0,0,0),Qt::AlignVCenter,text());
            P.setPen(mix(Fill,Soft,80));
            P.drawText(rect().adjusted(0,0,-17,0),Qt::AlignVCenter | Qt::AlignRight,hint_);
        }

    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter P(this);
            const auto& C = themeColorsFor(this);
            const bool On = isChecked() || isDown() || property("active").toBool();
            const bool Hot = isEnabled() && underMouse();
            if (!isEnabled() && plainOff_) { paintOff(P); return; }
            const auto Ink = kind_ == Primary ? T::OnAccent : On ? T::AccentFg : kind_ == Segment ? T::Fg2 : textColor_;
            auto Fill = kind_ == Primary ? C[T::Accent] : kind_ == Chip || On ? C[T::AccentSoft] :
                mix(C[T::Win], C[T::Fg], 4);
            if (!isEnabled() && kind_ == Primary) P.setOpacity(.45);
            if (Hot) Fill = mix(Fill, C[T::Accent], 9);
            if (kind_ == Segment) {
                if (On || Hot) {
                    P.save();
                    QPainterPath Clip;
                    Clip.addRoundedRect(QRectF(parentWidget()->rect().translated(-pos())).adjusted(1,1,-1,-1),5,5);
                    P.setClipPath(Clip);
                    P.fillRect(rect(), Fill);
                    P.restore();
                }
                if (property("divide").toBool()) P.fillRect(width()-1, 0, 1, height(), C[T::BtnLine]);
            } else if (kind_ == Primary) {
                QLinearGradient Wash(0,0,0,height());
                Wash.setColorAt(0,mix(Fill,Qt::white,16));
                Wash.setColorAt(1,Fill);
                frame(P,rect(),Wash,C[T::AccentFg]);
            } else if (kind_ != Flat || On || Hot)
                frame(P, rect(), Fill, kind_ == Flat ? Fill : On || kind_ == Chip || kind_ == Primary ?
                    C[T::Accent] : C[T::BtnLine], kind_ == Chip ? 12 : kind_ == Flat ? 4 : 6);
            if (hasFocus() && focusPolicy() != Qt::NoFocus) frame(P, rect().adjusted(2,2,-2,-2), Qt::NoBrush, C[T::Focus], 4);
            if (!isEnabled()) P.setOpacity(.45);
            auto TextFont = font();
            if ((On && kind_ == Segment) || kind_ == Primary) TextFont.setWeight(QFont::DemiBold);
            P.setFont(TextFont);
            int X = height() == 24 ? 9 : 17, Y = height()/2;
            if (dot_ != T::Count) {
                P.setRenderHint(QPainter::Antialiasing);
                P.setPen(Qt::NoPen);
                P.setBrush(C[dot_]);
                P.drawEllipse(X, Y-4, 8, 8);
                X += 16;
            }
            if (kind_ == Chip) {
                P.setPen(C[T::Fg3]);
                P.drawText(rect().adjusted(13,0,0,0), Qt::AlignVCenter, hint_);
                X = 17 + P.fontMetrics().horizontalAdvance(hint_);
                paintGlyph(&P, G::Close, QRect(width()-17,8,8,8), C[T::Fg2]);
            } else if (!hint_.isEmpty()) {
                P.setPen(kind_ == Primary ? mix(C[T::Accent],C[T::OnAccent],80) : C[T::Fg3]);
                P.drawText(rect().adjusted(0,0,kind_ == Primary ? -17 : -9,0), Qt::AlignVCenter | Qt::AlignRight, hint_);
            }
            if (!badge_.isEmpty()) {
                frame(P, QRect(width()-25,4,16,16), C[T::Accent], C[T::Accent], 8);
                P.setPen(C[T::OnAccent]);
                P.drawText(QRect(width()-25,4,16,16), Qt::AlignCenter, badge_);
            }
            if (glyph_ != G::None) {
                const int Size = glyph_ == G::Close ? 9 : height() == 24 && !text().isEmpty() ? 12 : 16;
                if (text().isEmpty()) X = (width() - Size)/2;
                if (glyph_ == G::ChevronDown) X = text().isEmpty() ? X : width()-33;
                paintGlyph(&P, glyph_, QRect(X,Y-Size/2,Size,Size), C[T::Fg2]);
                X = glyph_ == G::ChevronDown ? 17 : X + Size + 8;
            }
            P.setPen(C[Ink]);
            if (kind_ == Field) {
                P.drawText(rect().adjusted(0,0,-17,0), Qt::AlignRight | Qt::AlignVCenter, "▾");
                P.drawText(rect().adjusted(X,0,-38,0), Qt::AlignVCenter, P.fontMetrics().elidedText(text(), Qt::ElideMiddle, width()-X-38));
            } else if (dot_ != T::Count || glyph_ != G::None || !hint_.isEmpty())
                P.drawText(rect().adjusted(X,0,0,0), Qt::AlignVCenter, text());
            else P.drawText(rect(), Qt::AlignCenter, text());
        }
    };
}
