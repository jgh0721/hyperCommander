#include "stdafx.h"
#include "workspaceMarks.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/PaperFluentChrome.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QIconEngine>
#include <QPainter>
#include <QPixmapCache>
#include <QPointer>
#include <QSvgRenderer>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
using fm::style::Token;

namespace {
// 색은 그릴 때 정한다. %1 선, %2 폴더 안, %3 폴더 테두리.
const char* Body(Mark Which)
{
    switch (Which) {
    case Mark::Window: return R"(<rect x="1.5" y="2.5" width="13" height="11" rx="1"/><path d="M1.5 5.5h13"/>)";
    case Mark::Detach: return R"(<path d="M6.5 3.5h-4v9h9v-4M9 2.5h4.5V7M13.5 2.5L7.5 8.5"/>)";
    case Mark::Merge: return R"(<path d="M6.5 3.5h-4v9h9v-4M7.5 4v4.5H12M7.5 8.5l6-6"/>)";
    case Mark::Gather: return R"(<rect x="1.5" y="6.5" width="8" height="7"/><path d="M5 4.5v-2h9.5v8H12"/>)";
    case Mark::Right: return R"(<path d="M6 4l4 4-4 4"/>)";
    case Mark::Workspace: return R"(<rect x="1.5" y="2.5" width="13" height="11"/><path d="M1.5 5.5h13M8 5.5v8"/>)";
    case Mark::SplitRight: return R"(<rect x="1.5" y="2.5" width="13" height="11"/><rect x="8.5" y="2.5" width="6" height="11" fill="%1"/>)";
    case Mark::SplitDown: return R"(<rect x="1.5" y="2.5" width="13" height="11"/><rect x="1.5" y="8.5" width="13" height="5" fill="%1"/>)";
    case Mark::Folder: return R"(<path d="M1.5 4.5v8h13v-7h-7l-1.5-1.5h-4.5z" fill="%2" stroke="%3"/>)";
    case Mark::Branch: return R"(<circle cx="4.5" cy="3.5" r="1.5"/><circle cx="4.5" cy="12.5" r="1.5"/><circle cx="11.5" cy="5" r="1.5"/><path d="M4.5 5v6M11.5 6.5c0 3-7 1.5-7 4.5"/>)";
    case Mark::Terminal: return R"(<rect x="1.5" y="2.5" width="13" height="11" rx="1"/><path d="M4 6l2.5 2L4 10M8 10.5h4"/>)";
    case Mark::Document: return R"(<path d="M4 1.5h5.5l3 3v10H4zM9.5 1.5v3h3M6 8h5M6 10.5h5"/>)";
    case Mark::Book: return R"(<path d="M3.5 12V4a1.5 1.5 0 0 1 1.5-1.5h7.5v11H5a1.5 1.5 0 0 1-1.5-1.5 1.5 1.5 0 0 1 1.5-1.5h7.5"/>)";
    case Mark::Image: return R"(<rect x="2" y="3" width="12" height="10" rx="1"/><path d="M2.5 11l3.5-3.5 2.5 2.5 2-2 3 3"/><circle cx="10.5" cy="6" r="1" fill="%1" stroke="none"/>)";
    case Mark::Music: return R"(<path d="M6 12V4l6-1.5v8"/><circle cx="4.5" cy="12" r="1.5"/><circle cx="10.5" cy="10.5" r="1.5"/>)";
    case Mark::Video: return R"(<rect x="2" y="3" width="12" height="10" rx="1"/><path d="M5 3v10M11 3v10M2 6.5h3M2 9.5h3M11 6.5h3M11 9.5h3"/>)";
    case Mark::Server: return R"(<rect x="2.5" y="2.5" width="11" height="4.5"/><rect x="2.5" y="9" width="11" height="4.5"/><path d="M5 4.75h.01M5 11.25h.01" stroke-width="2" stroke-linecap="round"/>)";
    case Mark::Link: return R"(<path d="M6.5 9.5l3-3M7 4.5l1.5-1.5a2.8 2.8 0 0 1 4 4L11 8.5M9 11.5L7.5 13a2.8 2.8 0 0 1-4-4L5 7.5"/>)";
    case Mark::List: return R"(<path d="M2.5 4h11M2.5 8h11M2.5 12h11"/>)";
    case Mark::Bolt: return R"(<path d="M9 1.5l-5.5 8h4l-1 5 6-8.5h-4z" stroke-linejoin="round"/>)";
    case Mark::Warn: return R"(<path d="M8 2.5l6 11H2z" stroke-linejoin="round"/><path d="M8 6.5v3.5M8 11.5v1"/>)";
    case Mark::Error: return R"(<circle cx="8" cy="8" r="6"/><path d="M5.8 5.8l4.4 4.4M10.2 5.8l-4.4 4.4"/>)";
    case Mark::Info: return R"(<circle cx="8" cy="8" r="6"/><path d="M8 7.5v3.5M8 5v1"/>)";
    case Mark::Pen: return R"(<path d="M2.5 13.5l1-3.5 7.5-7.5 2.5 2.5-7.5 7.5zM9.5 4l2.5 2.5"/>)";
    case Mark::Copies: return R"(<rect x="2.5" y="2.5" width="8" height="8" rx="1"/><path d="M5.5 13.5h7a1 1 0 0 0 1-1v-7"/>)";
    case Mark::Plus: return R"(<path d="M8 3v10M3 8h10"/>)";
    case Mark::Back: return R"(<path d="M6 3L2.5 6.5 6 10M3 6.5h6.5a3.5 3.5 0 0 1 0 7H6"/>)";
    case Mark::Gear: return R"(<circle cx="8" cy="8" r="2"/><path d="M8 1.5v2.5M8 12v2.5M1.5 8H4M12 8h2.5M3.4 3.4l1.8 1.8M10.8 10.8l1.8 1.8M12.6 3.4l-1.8 1.8M5.2 10.8l-1.8 1.8"/>)";
    case Mark::History: return R"(<circle cx="8" cy="8" r="5.5"/><path d="M8 4.5V8l2.5 1.5"/>)";
    case Mark::Search: return R"(<circle cx="7" cy="7" r="4.5"/><path d="M10.5 10.5l3.5 3.5"/>)";
    case Mark::Down: return R"(<path d="M4 6l4 4 4-4"/>)";
    case Mark::Grid: return R"(<rect x="2.5" y="2.5" width="4.5" height="4.5"/><rect x="9" y="2.5" width="4.5" height="4.5"/><rect x="2.5" y="9" width="4.5" height="4.5"/><rect x="9" y="9" width="4.5" height="4.5"/>)";
    case Mark::Grip: return R"(<path d="M6 4h.01M6 8h.01M6 12h.01M10 4h.01M10 8h.01M10 12h.01" stroke-width="2" stroke-linecap="round"/>)";
    case Mark::Close: return R"(<path d="M4.5 4.5l7 7M11.5 4.5l-7 7"/>)";
    case Mark::Target: return R"(<circle cx="8" cy="8" r="5.5"/><circle cx="8" cy="8" r="2" fill="%1" stroke="none"/>)";
    }
    return "";
}

QPixmap Render(Mark Which, const QSize& Pixels, const QColor& Color, const QWidget* On)
{
    const auto& Colors = fm::style::themeColorsFor(On);
    const auto Folder = Colors[Token::Folder], Edge = Colors[Token::Shield2];
    const auto Key = QStringLiteral("hcws/%1/%2/%3/%4x%5").arg(int(Which)).arg(Color.rgba(), 0, 16)
                         .arg(Which == Mark::Folder ? Folder.rgba() : 0, 0, 16).arg(Pixels.width()).arg(Pixels.height());
    QPixmap Result;
    if (QPixmapCache::find(Key, &Result)) return Result;
    auto Text = QString::fromLatin1(Body(Which));
    Text.replace("%1", Color.name()).replace("%2", Folder.name()).replace("%3", Edge.name());
    QSvgRenderer Renderer(QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\" fill=\"none\" stroke=\"%1\">%2</svg>")
                              .arg(Color.name(), Text).toUtf8());
    Result = QPixmap(Pixels);
    Result.fill(Qt::transparent);
    QPainter Painter(&Result);
    Painter.setRenderHint(QPainter::Antialiasing);
    Painter.setOpacity(Color.alphaF());
    Renderer.render(&Painter, QRectF(QPointF(), QSizeF(Pixels)));
    Painter.end();
    QPixmapCache::insert(Key, Result);
    return Result;
}

class MarkEngine final : public QIconEngine {
public:
    MarkEngine(Mark Which, const QWidget* On, Ink Color) : mark_(Which), on_(On), ink_(Color) {}
    void paint(QPainter* Painter, const QRect& Area, QIcon::Mode Mode, QIcon::State) override
    {
        PaintMark(Painter, mark_, Area, InkColor(Mode == QIcon::Disabled ? Ink::Faint : ink_, on_), on_);
    }
    QPixmap pixmap(const QSize& Size, QIcon::Mode Mode, QIcon::State State) override { return scaledPixmap(Size, Mode, State, 1); }
    QPixmap scaledPixmap(const QSize& Size, QIcon::Mode Mode, QIcon::State, qreal Scale) override
    {
        // Qt 6.8 부터 Size 는 배율을 곱하지 않은 크기다.
        auto Result = Render(mark_, (QSizeF(Size) * Scale).toSize(), InkColor(Mode == QIcon::Disabled ? Ink::Faint : ink_, on_), on_);
        Result.setDevicePixelRatio(Scale);
        return Result;
    }
    QIconEngine* clone() const override { return new MarkEngine(*this); }
    bool isNull() override { return false; }

private:
    Mark                    mark_;
    QPointer<const QWidget> on_;
    Ink                     ink_;
};
}

QColor InkColor(Ink Which, const QWidget* On)
{
    const auto& Colors = fm::style::themeColorsFor(On);
    switch (Which) {
    case Ink::Muted: return Colors[Token::Fg2];
    case Ink::Faint: return Colors[Token::Fg3];
    case Ink::Accent: return Colors[Token::Accent];
    case Ink::Link: return Colors[Token::AccentFg];
    case Ink::Warn: return Colors[Token::Warn];
    case Ink::Danger: return Colors[Token::Danger];
    case Ink::Text: break;
    }
    return Colors[Token::Fg];
}

void PaintMark(QPainter* Painter, Mark Which, const QRectF& Area, const QColor& Color, const QWidget* On)
{
    // 화면 픽셀에 맞춰 그려야 1 px 선이 번지지 않는다.
    const qreal Scale = Painter->device()->devicePixelRatioF();
    const QSize Pixels(qMax(1, qRound(Area.width() * Scale)), qMax(1, qRound(Area.height() * Scale)));
    const QPointF At(qRound(Area.x() * Scale) / Scale, qRound(Area.y() * Scale) / Scale);
    Painter->drawPixmap(QRectF(At, QSizeF(Pixels) / Scale), Render(Which, Pixels, Color, On), QRectF(QPointF(), QSizeF(Pixels)));
}

QIcon MarkIcon(Mark Which, const QWidget* On, Ink Color) { return QIcon(new MarkEngine(Which, On, Color)); }

QSizeF KeySize(const QString& Keys, const QFont& Base)
{
    const QFontMetricsF Metrics(fm::style::pixelFont(Base, 12));
    const qreal Height = qMax<qreal>(20, Metrics.height() + 4);
    return {qMax(Height, Metrics.horizontalAdvance(Keys) + 10), Height};
}

void PaintKey(QPainter* Painter, const QRectF& Area, const QString& Keys, const QWidget* On)
{
    const auto& Colors = fm::style::themeColorsFor(On);
    Painter->save();
    Painter->setRenderHint(QPainter::Antialiasing);
    Painter->setPen(QPen(Colors[Token::BtnLine], 1));
    Painter->setBrush(fm::style::paperFluentChrome(Colors).buttonLo);
    Painter->drawRoundedRect(Area.adjusted(.5, .5, -.5, -.5), 3.5, 3.5);
    Painter->setFont(fm::style::pixelFont(On->font(), 12));
    Painter->setPen(Colors[Token::Fg2]);
    Painter->drawText(Area, Qt::AlignCenter | Qt::TextSingleLine, Keys);
    Painter->restore();
}

QSizeF NowSize(const QString& Text, const QFont& Base)
{
    const QFontMetricsF Metrics(fm::style::pixelFont(Base, 12));
    return {Metrics.horizontalAdvance(Text) + 16, qMax<qreal>(16, Metrics.height())};
}

void PaintNow(QPainter* Painter, const QRectF& Area, const QString& Text, bool OnSelection, const QWidget* On)
{
    const auto& Colors = fm::style::themeColorsFor(On);
    Painter->save();
    Painter->setRenderHint(QPainter::Antialiasing);
    Painter->setPen(Qt::NoPen);
    Painter->setBrush(Colors[OnSelection ? Token::Surface : Token::AccentSoft]);
    Painter->drawRoundedRect(Area, Area.height() / 2, Area.height() / 2);
    Painter->setFont(fm::style::pixelFont(On->font(), 12));
    Painter->setPen(Colors[Token::Fg]);
    Painter->drawText(Area, Qt::AlignCenter | Qt::TextSingleLine, Text);
    Painter->restore();
}

QString OtherText() { return QCoreApplication::translate("hc::ui::workspace", "다른 창"); }

QSizeF OtherSize(const QFont& Base, bool Icon)
{
    return NowSize(OtherText(), Base) + QSizeF(Icon ? 16 : 0, 0);
}

void PaintOther(QPainter* Painter, const QRectF& Area, bool OnSelection, const QWidget* On, bool Icon)
{
    const auto& Colors = fm::style::themeColorsFor(On);
    Painter->save();
    Painter->setRenderHint(QPainter::Antialiasing);
    Painter->setPen(Qt::NoPen);
    Painter->setBrush(Colors[OnSelection ? Token::Surface : Token::Alt]);
    Painter->drawRoundedRect(Area, Area.height() / 2, Area.height() / 2);
    if (Icon) PaintMark(Painter, Mark::Window, QRectF(Area.left() + 8, Area.center().y() - 6, 12, 12), Colors[Token::Fg2], On);
    Painter->setFont(fm::style::pixelFont(On->font(), 12));
    Painter->setPen(Colors[Token::Fg2]);
    Painter->drawText(Area.adjusted(Icon ? 16 : 0, 0, 0, 0), Qt::AlignCenter | Qt::TextSingleLine, OtherText());
    Painter->restore();
}

BadgeLook LookOf(Badge Which)
{
    switch (Which) {
    case Badge::Answer: return {Mark::Warn, Ink::Warn};
    case Badge::Disconnected: return {Mark::Error, Ink::Danger};
    case Badge::Unsaved: return {Mark::Pen, Ink::Warn};
    case Badge::Copy: return {Mark::Copies, Ink::Link};
    case Badge::Playing: return {Mark::Music, Ink::Link};
    case Badge::Terminal: return {Mark::Terminal, Ink::Link};
    case Badge::None: break;
    }
    return {};
}

QString BadgeText(const Entry& Value)
{
    const auto Say = [](const char* Text) { return QCoreApplication::translate("hc::ui::workspace", Text); };
    if (Value.badge_ == Badge::None || !Value.badgeText_.isEmpty()) return Value.badge_ == Badge::None ? QString() : Value.badgeText_;
    switch (Value.badge_) {
    case Badge::Answer: return Say(QT_TRANSLATE_NOOP("hc::ui::workspace", "응답 필요"));
    case Badge::Disconnected: return Say(QT_TRANSLATE_NOOP("hc::ui::workspace", "연결 끊김"));
    case Badge::Unsaved: return Say(QT_TRANSLATE_NOOP("hc::ui::workspace", "저장 안 함"));
    case Badge::Copy: return Say(QT_TRANSLATE_NOOP("hc::ui::workspace", "복사 중"));
    case Badge::Playing: return Say(QT_TRANSLATE_NOOP("hc::ui::workspace", "재생 중"));
    case Badge::Terminal: return Say(QT_TRANSLATE_NOOP("hc::ui::workspace", "터미널"));
    case Badge::None: break;
    }
    return {};
}

qreal BadgeWidth(const QString& Text, const QFont& Base)
{
    return Text.isEmpty() ? 0 : 16 + QFontMetricsF(fm::style::pixelFont(Base, 12)).horizontalAdvance(Text);
}

void PaintBadge(QPainter* Painter, const QPointF& At, qreal Height, Badge Which, const QString& Text, qreal Room, const QWidget* On)
{
    if (Which == Badge::None || Room < 12) return;
    const auto Look = LookOf(Which);
    PaintMark(Painter, Look.mark_, QRectF(At.x(), At.y() + (Height - 12) / 2, 12, 12), InkColor(Look.ink_, On), On);
    const auto Font = fm::style::pixelFont(On->font(), 12);
    Painter->setFont(Font);
    Painter->setPen(InkColor(Ink::Text, On));
    Painter->drawText(QRectF(At.x() + 16, At.y(), Room - 16, Height), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
        QFontMetricsF(Font).elidedText(Text, Qt::ElideRight, Room - 16));
}
}
