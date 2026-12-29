#include "stdafx.h"
#include "workspaceWidgets.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/qtDialogFrame.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Menu.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QIconEngine>
#include <QPainter>
#include <QPointer>
#include <QStyleOptionButton>
#include <QtMath>
#include <cmath>
#include <numbers>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
using fm::style::Token;

namespace {
// 흐린 사각형 하나. 가로와 세로의 흐림은 서로 독립이라 줄 하나씩만 계산하면 된다.
void PaintBlur(QPainter* Painter, const QRectF& Area, qreal Blur, const QColor& Color)
{
    const qreal Scale = Painter->device()->devicePixelRatioF(), Sigma = Blur / 2, Reach = Blur;
    const auto Whole = Area.adjusted(-Reach, -Reach, Reach, Reach);
    const QSize Size(qCeil(Whole.width() * Scale), qCeil(Whole.height() * Scale));
    const auto Profile = [&](int Count, qreal Length) {
        std::vector<float> Result(Count);
        const auto Step = [&](qreal At) { return .5 * (1 + std::erf(At / (Sigma * std::numbers::sqrt2))); };
        for (int At = 0; At < Count; ++At) {
            const qreal Place = (At + .5) / Scale - Reach;
            Result[At] = float(Step(Place) - Step(Place - Length));
        }
        return Result;
    };
    const auto Across = Profile(Size.width(), Area.width()), Down = Profile(Size.height(), Area.height());
    QImage Shade(Size, QImage::Format_ARGB32_Premultiplied);
    const float Red = float(Color.redF()), Green = float(Color.greenF()), Blue = float(Color.blueF()), Base = float(Color.alphaF()) * 255;
    std::vector<QRgb> Levels(256);
    for (int Level = 0; Level < 256; ++Level) Levels[Level] = qRgba(int(Red * Level), int(Green * Level), int(Blue * Level), Level);
    for (int Y = 0; Y < Size.height(); ++Y) {
        auto* Line = reinterpret_cast<QRgb*>(Shade.scanLine(Y));
        const float Factor = Down[Y] * Base;
        for (int X = 0; X < Size.width(); ++X) Line[X] = Levels[qBound(0, int(Across[X] * Factor + .5f), 255)];
    }
    Shade.setDevicePixelRatio(Scale);
    Painter->drawImage(Whole.topLeft(), Shade);
}

class NowEngine final : public QIconEngine {
public:
    NowEngine(const QWidget* On, bool Other) : on_(On), other_(Other) {}
    void paint(QPainter* Painter, const QRect& Area, QIcon::Mode, QIcon::State) override
    {
        if (!on_) return;
        if (other_) {
            const auto Size = OtherSize(on_->font());
            PaintOther(Painter, QRectF(Area.x() + 4, Area.center().y() + .5 - Size.height() / 2, Size.width(), Size.height()), false, on_);
            return;
        }
        const auto Text = QCoreApplication::translate("hc::ui::workspace", "지금");
        const auto Size = NowSize(Text, on_->font());
        PaintNow(Painter, QRectF(Area.x() + 4, Area.center().y() + .5 - Size.height() / 2, Size.width(), Size.height()), Text, false, on_);
    }
    QIconEngine* clone() const override { return new NowEngine(*this); }
    bool isNull() override { return false; }

private:
    QPointer<const QWidget> on_;
    bool other_;
};
}

void PaintSoftShadow(QPainter* Painter, const QRectF& Panel, const QColor& Color)
{
    PaintBlur(Painter, Panel.translated(0, 8), 32, Color);
    PaintBlur(Painter, Panel.translated(0, 2), 8, Color);
}

// ---------------------------------------------------------------- 글 · 작은 단추 · 대화 상자 틀

TextLabel::TextLabel(const QString& Text, int Pixels, Ink Color, QWidget* Parent, int Weight)
    : QLabel(Text, Parent), pixels_(Pixels), weight_(Weight), ink_(Color)
{
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &TextLabel::apply);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, &TextLabel::apply);
    apply();
}

void TextLabel::SetElide(Qt::TextElideMode Mode)
{
    elide_ = Mode;
    setTextFormat(Qt::PlainText);
    updateGeometry();
}

void TextLabel::SetInk(Ink Color)
{
    ink_ = Color;
    apply();
}

void TextLabel::apply()
{
    if (applying_) return;
    applying_ = true;
    setFont(fm::style::pixelFont(font(), pixels_, QFont::Weight(weight_)));
    auto Colors = palette();
    for (const auto Group : {QPalette::Active, QPalette::Inactive}) Colors.setColor(Group, QPalette::WindowText, InkColor(ink_, this));
    Colors.setColor(QPalette::Disabled, QPalette::WindowText, InkColor(Ink::Faint, this));
    setPalette(Colors);
    applying_ = false;
}

void TextLabel::changeEvent(QEvent* Event)
{
    QLabel::changeEvent(Event);
    // 부모가 바뀌면 글꼴과 색을 물려받아 되돌아간다.
    if (Event->type() == QEvent::FontChange || Event->type() == QEvent::PaletteChange || Event->type() == QEvent::StyleChange || Event->type() == QEvent::ParentChange) apply();
}

QSize TextLabel::minimumSizeHint() const
{
    auto Size = QLabel::minimumSizeHint();
    if (elide_ != Qt::ElideNone) Size.setWidth(qMin(Size.width(), 24));
    return Size;
}

void TextLabel::paintEvent(QPaintEvent* Event)
{
    if (elide_ == Qt::ElideNone) { QLabel::paintEvent(Event); return; }
    const auto Shown = fontMetrics().elidedText(text(), elide_, contentsRect().width());
    if (const auto Tip = Shown == text() ? QString() : text(); toolTip() != Tip) setToolTip(Tip);
    QPainter Painter(this);
    Painter.setPen(palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::WindowText));
    Painter.drawText(contentsRect(), int(alignment()) | Qt::TextSingleLine, Shown);
}

SmallButton::SmallButton(const QString& Text, QWidget* Parent) : Button(Text, Parent)
{
    setCompact(true);
    setAutoDefault(false);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, &SmallButton::apply);
    apply();
}

void SmallButton::apply()
{
    if (applying_) return;
    applying_ = true;
    setFont(fm::style::pixelFont(font(), 12));
    applying_ = false;
}

void SmallButton::changeEvent(QEvent* Event)
{
    Button::changeEvent(Event);
    if (Event->type() == QEvent::FontChange || Event->type() == QEvent::StyleChange) apply();
}

QSize SmallButton::sizeHint() const
{
    const auto Metrics = fontMetrics();
    return {Metrics.size(Qt::TextShowMnemonic, text()).width() + 18, qMax(24, Metrics.height() + 6)};
}

MarkHeader::MarkHeader(Mark Which, QWidget* Parent) : DialogHeader(Parent), mark_(Which)
{
    // 배지 자리만 잡아 두고 그 위에 이 라이브러리의 그림을 그린다.
    setGlyph(fm::ui::glyph::App);
}

void MarkHeader::paintEvent(QPaintEvent* Event)
{
    DialogHeader::paintEvent(Event);
    const auto& Colors = fm::style::themeColorsFor(this);
    const qreal Side = Colors.isPaperFluent() ? 32 : 40;
    QPainter Painter(this);
    fm::style::paintBadge(&Painter, QRectF(0, 0, Side, Side), fm::style::Tone::Info, Colors);
    PaintMark(&Painter, mark_, QRectF((Side - 16) / 2, (Side - 16) / 2, 16, 16), fm::style::badgeColors(fm::style::Tone::Info, Colors).icon, this);
}

QHBoxLayout* FrameDialog(QDialog* Dialog, Mark Which, const QString& Title, const QString& Subtitle)
{
    Dialog->setWindowTitle(Title);
    DialogFrameOptions Options;
    Options.header_ = false;
    auto* Footer = ApplyDialogFrame(Dialog, Options);
    auto* Header = new MarkHeader(Which, Dialog);
    Header->setObjectName("hc.dialog.header");
    Header->setTitle(Title);
    Header->setSubtitle(Subtitle);
    PlaceHeaderBand(Dialog, Header, true, false);
    return Footer;
}

ListBox::ListBox(QWidget* Parent) : QWidget(Parent)
{
    auto* Rows = new QVBoxLayout(this);
    Rows->setContentsMargins(1, 1, 1, 1);
    Rows->setSpacing(0);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
}

void ListBox::paintEvent(QPaintEvent*)
{
    const auto& Colors = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    Painter.setRenderHint(QPainter::Antialiasing);
    Painter.setPen(QPen(Colors[Token::Line], 1));
    Painter.setBrush(Colors[Token::Surface]);
    Painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 5.5, 5.5);
}

// ---------------------------------------------------------------- 그림 · 키 칩

MarkLabel::MarkLabel(Mark Which, Ink Color, QWidget* Parent, int Pixels) : QWidget(Parent), mark_(Which), ink_(Color)
{
    setFixedSize(Pixels, Pixels);
    setAttribute(Qt::WA_TransparentForMouseEvents);
}

void MarkLabel::SetMark(Mark Which, Ink Color)
{
    mark_ = Which;
    ink_ = Color;
    update();
}

void MarkLabel::paintEvent(QPaintEvent*)
{
    QPainter Painter(this);
    PaintMark(&Painter, mark_, rect(), InkColor(ink_, this), this);
}

KeyLabel::KeyLabel(const QString& Keys, QWidget* Parent) : QWidget(Parent), keys_(Keys)
{
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAccessibleName(Keys);
}

void KeyLabel::SetKeys(const QString& Keys)
{
    keys_ = Keys;
    setAccessibleName(Keys);
    updateGeometry();
    update();
}

QSize KeyLabel::sizeHint() const { return keys_.isEmpty() ? QSize() : QSizeF(KeySize(keys_, font())).toSize(); }

void KeyLabel::paintEvent(QPaintEvent*)
{
    if (keys_.isEmpty()) return;
    QPainter Painter(this);
    PaintKey(&Painter, rect(), keys_, this);
}

HintLine::HintLine(QWidget* Parent) : QWidget(Parent) { setFixedHeight(40); }

void HintLine::SetHints(const QList<KeyHint>& Left, const KeyHint& Right)
{
    left_ = Left;
    right_ = Right;
    QStringList Spoken;
    for (const auto& Hint : Left) Spoken.append(Hint.keys_ + ' ' + Hint.text_);
    if (!Right.text_.isEmpty()) Spoken.append(Right.keys_ + ' ' + Right.text_);
    setAccessibleName(Spoken.join(QStringLiteral(", ")));
    update();
}

void HintLine::paintEvent(QPaintEvent*)
{
    constexpr qreal Edge = 16, Gap = 16, Near = 4;
    QPainter Painter(this);
    const auto Font = fm::style::pixelFont(font(), 12);
    const QFontMetricsF Metrics(Font);
    const auto Width = [&](const KeyHint& Item) {
        return (Item.keys_.isEmpty() ? 0 : KeySize(Item.keys_, font()).width() + Near) + Metrics.horizontalAdvance(Item.text_);
    };
    const auto Draw = [&](const KeyHint& Item, qreal At) {
        if (!Item.keys_.isEmpty()) {
            const auto Size = KeySize(Item.keys_, font());
            PaintKey(&Painter, QRectF(QPointF(At, (height() - Size.height()) / 2), Size), Item.keys_, this);
            At += Size.width() + Near;
        }
        Painter.setFont(Font);
        Painter.setPen(InkColor(Ink::Muted, this));
        Painter.drawText(QRectF(At, 0, Metrics.horizontalAdvance(Item.text_) + 1, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, Item.text_);
    };
    qreal At = Edge;
    if (!left_.isEmpty() && left_.last().keys_ == "Esc") {
        qreal Need = Edge * 2 - Gap;
        for (const auto& Item : left_) Need += Width(Item) + Gap;
        if (Need > width()) {
            // 설명을 줄이기 전에 실행 키와 취소 안내의 자리를 먼저 잡는다.
            const auto& Escape = left_.last();
            const auto End = width() - Edge - Width(Escape);
            Draw(Escape, End);
            qreal Room = End - Edge;
            for (int I = 0; I + 1 < left_.size(); ++I) Room -= KeySize(left_[I].keys_, font()).width() + Near + Gap;
            for (int I = 0; I + 1 < left_.size(); ++I) {
                auto Item = left_[I];
                Item.text_ = Metrics.elidedText(Item.text_, Qt::ElideRight, qMax<qreal>(0, Room / (left_.size() - I - 1)));
                if (At + Width(Item) + Gap > End) break;
                Draw(Item, At);
                Room -= Metrics.horizontalAdvance(Item.text_);
                At += Width(Item) + Gap;
            }
            return;
        }
    }
    int Shown = 0;
    for (const auto& Item : left_) {
        const qreal Need = Width(Item);
        if (At + Need > width() - Edge) break;
        Draw(Item, At);
        At += Need + Gap;
        ++Shown;
    }
    if (const qreal Need = Width(right_); Shown == left_.size() && Need > 0 && At + Need <= width() - Edge) Draw(right_, width() - Edge - Need);
}

// ---------------------------------------------------------------- 단추

void PaintButtonFrame(QPainter* Painter, const QPushButton* Button, bool On)
{
    QStyleOptionButton Option;
    Option.initFrom(Button);
    Option.features = QStyleOptionButton::None;
    if (Button->isDown()) Option.state |= QStyle::State_Sunken;
    else Option.state |= QStyle::State_Raised;
    Button->style()->drawControl(QStyle::CE_PushButtonBevel, &Option, Painter, Button);
    const auto& Colors = fm::style::themeColorsFor(Button);
    const bool Focused = Button->hasFocus() && Option.state.testFlag(QStyle::State_KeyboardFocusChange);
    if (!On && !Focused) return;
    Painter->save();
    Painter->setRenderHint(QPainter::Antialiasing);
    const auto Frame = QRectF(Button->rect());
    if (On) {
        Painter->setPen(QPen(Colors[Token::BtnLine], 1));
        Painter->setBrush(Colors[Token::AccentSoft]);
        Painter->drawRoundedRect(Frame.adjusted(.5, .5, -.5, -.5), 5.5, 5.5);
    }
    if (Focused) {
        Painter->setPen(QPen(Colors[Token::Focus], 2));
        Painter->setBrush(Qt::NoBrush);
        Painter->drawRoundedRect(Frame.adjusted(1, 1, -1, -1), 5, 5);
    }
    Painter->restore();
}

CIconButton::CIconButton(QWidget* Parent) : QPushButton(Parent)
{
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAutoDefault(false);
    setToolTip(tr("아이콘 고르기"));
    SetIcon(name_);
    connect(this, &QPushButton::clicked, this, &CIconButton::choose);
}

void CIconButton::SetIcon(const QString& Name)
{
    name_ = IconNames().contains(Name) ? Name : IconNames().first();
    setAccessibleName(tr("아이콘 고르기: %1").arg(IconTitle(name_)));
    update();
}

void CIconButton::choose()
{
    auto* Menu = new fm::ui::Menu(this);
    Menu->setObjectName("hc.workspace.icons");
    Menu->setAttribute(Qt::WA_DeleteOnClose);
    for (const auto& Name : IconNames()) {
        auto* Item = Menu->addAction(WorkspaceIcon(Name, Menu), IconTitle(Name));
        connect(Item, &QAction::triggered, this, [this, Name] {
            if (Name == name_) return;
            SetIcon(Name);
            emit iconPicked(Name);
        });
        if (Name == name_) Menu->setActiveAction(Item);
    }
    connect(Menu, &QMenu::aboutToHide, this, [this] { open_ = false; update(); });
    open_ = true;
    update();
    auto* Current = Menu->activeAction();
    Menu->popup(mapToGlobal(QPoint(0, height() + 4)));
    if (Current) Menu->setActiveAction(Current);
}

void CIconButton::paintEvent(QPaintEvent*)
{
    QPainter Painter(this);
    PaintButtonFrame(&Painter, this, open_);
    const qreal Top = (height() - 16) / 2.0, Left = (width() - 40) / 2.0;
    WorkspaceIcon(name_, this).paint(&Painter, QRect(qRound(Left), qRound(Top), 16, 16), Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled);
    PaintMark(&Painter, Mark::Down, QRectF(Left + 24, Top, 16, 16), InkColor(isEnabled() ? Ink::Text : Ink::Faint, this), this);
}

void MarkNow(QAction* Item, const QWidget* Menu, bool Other) { Item->setProperty("fm.afterLabelIcon", QVariant::fromValue(QIcon(new NowEngine(Menu, Other)))); }
}
