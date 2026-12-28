#include "stdafx.h"
#include "workspacePicture.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QIconEngine>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <cmath>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
using fm::style::Token;

namespace {
constexpr qreal Round = 4, Gap = 4;
// 창 비율이 카드와 이만큼까지 다르면 여백을 남기지 않고 늘린다. 눈에 띄지 않는 차이다.
constexpr qreal Stretch = .04;
}

QList<PictureBox> BoxesOf(const Entry& Value)
{
    QList<PictureBox> Result;
    for (const auto& Panel : Value.panels_) {
        PictureBox Box{Panel.id_, Panel.area_, {}, PictureBox::Look::Plain};
        if (!Panel.name_.isEmpty()) Box.lines_.append(Panel.name_);
        if (const auto Title = Panel.tabs_.value(Panel.active_).title_; !Title.isEmpty() && Title != Panel.name_) Box.lines_.append(Title);
        Result.append(Box);
    }
    return Result;
}

QRectF BoxRect(const QRectF& Outer, const QRectF& Area)
{
    const auto Whole = Outer.adjusted(-Gap / 2, -Gap / 2, Gap / 2, Gap / 2);
    return QRectF(Whole.x() + Area.x() * Whole.width(), Whole.y() + Area.y() * Whole.height(), Area.width() * Whole.width(), Area.height() * Whole.height())
        .adjusted(Gap / 2, Gap / 2, -Gap / 2, -Gap / 2);
}

void PaintBoxes(QPainter* Painter, const QRectF& Outer, const QList<PictureBox>& Boxes, const QWidget* On)
{
    const auto& Colors = fm::style::themeColorsFor(On);
    Painter->save();
    Painter->setRenderHint(QPainter::Antialiasing);
    for (const auto& Box : Boxes) {
        const auto Area = BoxRect(Outer, Box.area_);
        const bool Chosen = Box.look_ == PictureBox::Look::Chosen, Empty = Box.look_ == PictureBox::Look::Empty;
        QPen Pen(Colors[Chosen ? Token::Accent : Token::BtnLine], 1);
        if (Empty) Pen.setDashPattern({3, 3});
        Painter->setPen(Pen);
        Painter->setBrush(Empty ? QBrush(Qt::NoBrush) : QBrush(Colors[Chosen ? Token::AccentSoft : Token::Surface]));
        Painter->drawRoundedRect(Area.adjusted(.5, .5, -.5, -.5), Round - .5, Round - .5);
        const auto Font = fm::style::pixelFont(On->font(), 12, Chosen ? QFont::DemiBold : QFont::Normal);
        const QFontMetricsF Metrics(Font);
        const qreal Line = qMax<qreal>(16, Metrics.height()), Room = Area.width() - 10;
        // 낮은 상자에서는 앞줄(이름)만 남긴다.
        const int Count = qMin<int>(Box.lines_.size(), qMax(1, int((Area.height() - 4) / Line)));
        if (Room < Metrics.averageCharWidth() * 2 || Area.height() < Line) continue;
        Painter->setFont(Font);
        Painter->setPen(Colors[Empty ? Token::Fg3 : Chosen ? Token::Fg : Token::Fg2]);
        qreal Top = Area.center().y() - Count * Line / 2;
        for (int At = 0; At < Count; ++At, Top += Line)
            Painter->drawText(QRectF(Area.x() + 5, Top, Room, Line), Qt::AlignCenter | Qt::TextSingleLine, Metrics.elidedText(Box.lines_[At], Qt::ElideRight, Room));
    }
    Painter->restore();
}

Fitted FitPicture(const QPixmap& Source, const QSizeF& Size, qreal Scale)
{
    if (Source.isNull() || Size.isEmpty()) return {};
    auto Room = Size;
    const qreal Ratio = qreal(Source.width()) / Source.height(), Wanted = Size.width() / Size.height();
    if (qAbs(Ratio / Wanted - 1) > Stretch) Room = QSizeF(Ratio, 1).scaled(Size, Qt::KeepAspectRatio);
    const QSize Pixels(qMax(1, qRound(Room.width() * Scale)), qMax(1, qRound(Room.height() * Scale)));
    auto Result = QPixmap::fromImage(Source.toImage().scaled(Pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    Result.setDevicePixelRatio(Scale);
    return {Result, QRectF(QPointF((Size.width() - Room.width()) / 2, (Size.height() - Room.height()) / 2), Room)};
}

// ---------------------------------------------------------------- 배치 표시

namespace {
class LayoutEngine final : public QIconEngine {
public:
    LayoutEngine(const hc::workspace::PanelLayout& Layout, const QString& On, const QWidget* Widget) : layout_(Layout), on_(On), widget_(Widget) {}
    void paint(QPainter* Painter, const QRect& Area, QIcon::Mode Mode, QIcon::State) override
    {
        const QSizeF Size = QSizeF(24, 16).scaled(Area.size(), Qt::KeepAspectRatio);
        if (Mode == QIcon::Disabled) Painter->setOpacity(.5);
        PaintLayoutMark(Painter, QRectF(Area.x() + (Area.width() - Size.width()) / 2, Area.y() + (Area.height() - Size.height()) / 2, Size.width(), Size.height()), layout_, on_, widget_);
    }
    QPixmap pixmap(const QSize& Size, QIcon::Mode Mode, QIcon::State State) override { return scaledPixmap(Size, Mode, State, 1); }
    QPixmap scaledPixmap(const QSize& Size, QIcon::Mode Mode, QIcon::State State, qreal Scale) override
    {
        // Qt 6.8 부터 Size 는 배율을 곱하지 않은 크기다.
        QPixmap Result((QSizeF(Size) * Scale).toSize());
        Result.fill(Qt::transparent);
        Result.setDevicePixelRatio(Scale);
        QPainter Painter(&Result);
        paint(&Painter, QRect(QPoint(), Size), Mode, State);
        return Result;
    }
    QIconEngine* clone() const override { return new LayoutEngine(*this); }
    bool isNull() override { return false; }

private:
    hc::workspace::PanelLayout layout_;
    QString                    on_;
    QPointer<const QWidget>    widget_;
};
}

QHash<QString, QRectF> PanelAreas(const hc::workspace::PanelLayout& Layout)
{
    constexpr int Whole = 12000;
    const auto Placed = Layout.Arrange(QRect(0, 0, Whole, Whole), 0, [](const QString&) { return QSize(); });
    QHash<QString, QRectF> Result;
    for (auto It = Placed.panels_.cbegin(); It != Placed.panels_.cend(); ++It)
        Result.insert(It.key(), QRectF(qreal(It->x()) / Whole, qreal(It->y()) / Whole, qreal(It->width()) / Whole, qreal(It->height()) / Whole));
    return Result;
}

void PaintLayoutMark(QPainter* Painter, const QRectF& Area, const hc::workspace::PanelLayout& Layout, const QString& On, const QWidget* Widget)
{
    const auto& Colors = fm::style::themeColorsFor(Widget);
    const qreal Unit = Area.width() / 24;
    Painter->save();
    Painter->setRenderHint(QPainter::Antialiasing);
    const auto Areas = PanelAreas(Layout);
    // 상자 사이 2 px, 바깥 여백 1 px. 1 px 선이 흐려지지 않게 상자를 정수 자리에 맞춘다.
    const auto Snap = [&](qreal Value) { return std::round(Value) * Unit; };
    for (auto It = Areas.cbegin(); It != Areas.cend(); ++It) {
        const QRectF Box(QPointF(Snap(It->left() * 24), Snap(It->top() * 16)), QPointF(Snap(It->right() * 24), Snap(It->bottom() * 16)));
        const bool Chosen = It.key() == On;
        Painter->setPen(QPen(Colors[Chosen ? Token::Accent : Token::Fg3], Unit));
        Painter->setBrush(Chosen ? QBrush(Colors[Token::Accent]) : QBrush(Qt::NoBrush));
        Painter->drawRoundedRect(Box.translated(Area.topLeft()).adjusted(1.5 * Unit, 1.5 * Unit, -1.5 * Unit, -1.5 * Unit), 1.5 * Unit, 1.5 * Unit);
    }
    Painter->restore();
}

QIcon LayoutIcon(const hc::workspace::PanelLayout& Layout, const QString& On, const QWidget* Widget) { return QIcon(new LayoutEngine(Layout, On, Widget)); }

QString PresetTitle(hc::workspace::PanelLayout::Preset Kind)
{
    using Preset = hc::workspace::PanelLayout::Preset;
    switch (Kind) {
    case Preset::One: return WorkspacePicture::tr("하나");
    case Preset::SideBySide: return WorkspacePicture::tr("좌우 둘");
    case Preset::NarrowWide: return WorkspacePicture::tr("좁게와 넓게");
    case Preset::Stacked: return WorkspacePicture::tr("위아래 둘");
    case Preset::OneAndTwo: return WorkspacePicture::tr("하나와 둘");
    case Preset::Four: return WorkspacePicture::tr("넷");
    }
    return {};
}

// ---------------------------------------------------------------- 그림 위젯

WorkspacePicture::WorkspacePicture(QWidget* Parent) : QWidget(Parent)
{
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
}

void WorkspacePicture::SetEntry(const Entry& Value)
{
    if (picture_.cacheKey() != Value.picture_.cacheKey()) fittedScale_ = 0;
    picture_ = Value.picture_;
    inside_ = Value.pictureArea_;
    boxes_ = BoxesOf(Value);
    highlight_.clear();
    update();
}

void WorkspacePicture::SetBoxes(const QList<PictureBox>& Boxes)
{
    picture_ = {};
    boxes_ = Boxes;
    highlight_.clear();
    update();
}

void WorkspacePicture::Highlight(const QString& PanelId)
{
    highlight_ = PanelId;
    update();
}

void WorkspacePicture::SetPickable(bool On)
{
    pickable_ = On;
    setCursor(On ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

const Fitted& WorkspacePicture::fitted() const
{
    const qreal Scale = devicePixelRatioF();
    if (fittedScale_ != Scale || fittedFor_ != QSizeF(size())) {
        fitted_ = FitPicture(picture_, size(), Scale);
        fittedFor_ = size();
        fittedScale_ = Scale;
    }
    return fitted_;
}

QRectF WorkspacePicture::PanelRect(const QString& PanelId) const
{
    for (const auto& Box : boxes_) {
        if (Box.id_ != PanelId) continue;
        if (picture_.isNull()) return BoxRect(rect(), Box.area_);
        const auto Place = fitted().place_;
        const QRectF Inside(Place.x() + inside_.x() * Place.width(), Place.y() + inside_.y() * Place.height(), inside_.width() * Place.width(), inside_.height() * Place.height());
        return {Inside.x() + Box.area_.x() * Inside.width(), Inside.y() + Box.area_.y() * Inside.height(), Box.area_.width() * Inside.width(), Box.area_.height() * Inside.height()};
    }
    return {};
}

void WorkspacePicture::paintEvent(QPaintEvent*)
{
    const auto& Colors = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    Painter.setRenderHint(QPainter::Antialiasing);
    if (picture_.isNull()) PaintBoxes(&Painter, rect(), boxes_, this);
    else {
        const auto& Now = fitted();
        QPainterPath Shape;
        Shape.addRoundedRect(Now.place_, Round, Round);
        Painter.save();
        Painter.setClipPath(Shape);
        Painter.drawPixmap(Now.place_, Now.picture_, QRectF(Now.picture_.rect()));
        Painter.restore();
        Painter.setBrush(Qt::NoBrush);
        Painter.setPen(QPen(Colors[Token::Line], 1));
        Painter.drawRoundedRect(Now.place_.adjusted(.5, .5, -.5, -.5), Round - .5, Round - .5);
    }
    if (const auto Panel = PanelRect(highlight_); !highlight_.isEmpty() && !Panel.isEmpty()) {
        auto Fill = Colors[Token::Accent];
        Painter.setPen(QPen(Fill, 2));
        Fill.setAlphaF(.18f);
        Painter.setBrush(Fill);
        Painter.drawRoundedRect(Panel.adjusted(1, 1, -1, -1), Round - 1, Round - 1);
    }
}

void WorkspacePicture::mousePressEvent(QMouseEvent* Event)
{
    if (pickable_ && Event->button() == Qt::LeftButton)
        for (const auto& Box : boxes_)
            if (PanelRect(Box.id_).contains(Event->position())) { emit panelClicked(Box.id_); return; }
    QWidget::mousePressEvent(Event);
}
}
