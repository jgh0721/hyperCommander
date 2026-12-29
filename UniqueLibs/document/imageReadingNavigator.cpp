#include "stdafx.h"
#include "imageReadingNavigator.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "imageAsync.hpp"
#include "imageReadingView.hpp"
#include "core/AppSettings.h"
#include "pluginHost/imageArchiveTransport.hpp"
#include <QApplication>
#include <QComboBox>
#include <QFutureWatcher>
#include <QHash>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleOptionSlider>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <QtConcurrentRun>
#include <functional>
#include <optional>

#include <fmstyle/StylePaint.h>

namespace hc::document
{
namespace
{
constexpr int PreviewPadding = 10;
constexpr int PreviewGap = 8;
constexpr int PreviewMargin = 8;
constexpr int PreviewTail = 6;
const QColor PreviewAccent("#86b7e7");
}

class ReadingProgressSlider final : public QSlider
{
public:
    ReadingProgressSlider(QWidget *Parent, std::function<void()> PreviewChanged)
        : QSlider(Qt::Horizontal, Parent), previewChanged_(std::move(PreviewChanged))
    {
        setMouseTracking(true);
    }

    bool HasPointer() const { return pointerX_.has_value(); }
    int PreviewValue() const { return isSliderDown() ? sliderPosition() : valueAt(*pointerX_); }
    // The handle snaps to a page. The strip follows every pixel of the pointer.
    int PreviewAnchor() const { return qBound(0, *pointerX_, qMax(0, width() - 1)); }

    void ResetPointer()
    {
        const QSignalBlocker Block(this);
        setSliderDown(false);
        pointerX_.reset();
        update();
    }

protected:
    void enterEvent(QEnterEvent *Event) override
    {
        QSlider::enterEvent(Event);
        updatePointer(Event->position().toPoint());
    }

    void leaveEvent(QEvent *Event) override
    {
        QSlider::leaveEvent(Event);
        if (!isSliderDown()) updatePointer(QPoint(-1, -1));
    }

    void mousePressEvent(QMouseEvent *Event) override
    {
        if (Event->button() != Qt::LeftButton || Event->buttons() != Qt::LeftButton || minimum() == maximum()) {
            QSlider::mousePressEvent(Event);
            return;
        }

        const auto Point = Event->position().toPoint();
        const auto Handle = handleRect();
        const bool OnHandle = Handle.contains(Point);
        dragOffset_ = OnHandle ? Point.x() - Handle.center().x() : 0;
        pressX_ = Point.x();
        setSliderDown(true);
        // Starting on the groove also supports scrub dragging. A click commits on release.
        if (!OnHandle) setSliderPosition(valueAt(Point.x()));
        Event->accept();
        updatePointer(Point);
    }

    void mouseMoveEvent(QMouseEvent *Event) override
    {
        const auto Point = Event->position().toPoint();
        if (isSliderDown() && Event->buttons().testFlag(Qt::LeftButton)) {
            setSliderPosition(valueAt(Point.x() - dragOffset_));
            Event->accept();
        } else {
            QSlider::mouseMoveEvent(Event);
        }
        updatePointer(Point);
    }

    void mouseReleaseEvent(QMouseEvent *Event) override
    {
        const auto Point = Event->position().toPoint();
        if (isSliderDown() && Event->button() == Qt::LeftButton) {
            if (Point.x() != pressX_) setSliderPosition(valueAt(Point.x() - dragOffset_));
            setSliderDown(false);
            Event->accept();
        } else {
            QSlider::mouseReleaseEvent(Event);
        }
        updatePointer(Point);
    }

    void paintEvent(QPaintEvent *Event) override
    {
        QSlider::paintEvent(Event);
        if (!pointerX_ || isSliderDown() || !isEnabled() || minimum() == maximum()) return;
        QPainter Painter(this);
        Painter.setPen(QPen(PreviewAccent, 2, Qt::SolidLine, Qt::RoundCap));
        const int Y = rect().center().y();
        Painter.drawLine(*pointerX_, Y - 9, *pointerX_, Y - 4);
    }

private:
    QRect handleRect() const
    {
        QStyleOptionSlider Option;
        initStyleOption(&Option);
        return style()->subControlRect(QStyle::CC_Slider, &Option, QStyle::SC_SliderHandle, this);
    }

    int valueAt(int X) const
    {
        QStyleOptionSlider Option;
        initStyleOption(&Option);
        const auto Handle = style()->subControlRect(QStyle::CC_Slider, &Option, QStyle::SC_SliderHandle, this);
        const auto Groove = style()->subControlRect(QStyle::CC_Slider, &Option, QStyle::SC_SliderGroove, this);
        const int Offset = X - Groove.left() - (Handle.center().x() - Handle.left());
        const int Span = qMax(1, Groove.width() - Handle.width());
        return QStyle::sliderValueFromPosition(minimum(), maximum(), Offset, Span, Option.upsideDown);
    }

    void updatePointer(const QPoint &Point)
    {
        if (isSliderDown() || rect().contains(Point))
            pointerX_ = Point.x();
        else
            pointerX_.reset();
        update();
        previewChanged_();
    }

    std::function<void()> previewChanged_;
    std::optional<int> pointerX_;
    int dragOffset_ = 0, pressX_ = 0;
};

class ReadingPreviewStrip final : public QWidget
{
public:
    struct Frame
    {
        QImage image_;
        QString label_;
        qint64 sourceKey_ = 0;
    };

    explicit ReadingPreviewStrip(QWidget *Parent) : QWidget(Parent)
    {
        setObjectName("imageNavigatorPreview");
        setAccessibleName(ImageReadingNavigator::tr("읽기 위치 미리보기"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        hide();
    }

    QImage ComicCard(qint64 SourceKey, const QSize &Size) const
    {
        for (const auto &Item : frames_)
            if (Item.sourceKey_ == SourceKey && Item.image_.size() == Size) return Item.image_;
        return {};
    }

    void ShowFrames(QList<Frame> Frames, int Current, QSize Card, int Anchor, int NavigatorTop)
    {
        frames_ = std::move(Frames);
        current_ = Current;
        card_ = Card;
        setAccessibleDescription(frames_[current_].label_);
        Follow(Anchor, NavigatorTop);
        show();
        raise();
        update();
    }

    void Follow(int Anchor, int NavigatorTop)
    {
        // Clip neighbours at the viewport edges instead of pushing the selected
        // thumbnail away from the pointer or jumping when the slot count changes.
        const int Stride = card_.width() + PreviewGap;
        const int RightLimit = parentWidget()->width() - PreviewMargin;
        const int SelectedLeft = qBound(PreviewMargin + PreviewPadding, Anchor - card_.width() / 2,
                                        RightLimit - PreviewPadding - card_.width());
        const int First = SelectedLeft - current_ * Stride;
        const int Left = qMax(PreviewMargin, First - PreviewPadding);
        const int Right = qMin(RightLimit, First + int(frames_.size()) * Stride - PreviewGap + PreviewPadding);
        const int Height = 2 * PreviewPadding + card_.height() + fontMetrics().height() + PreviewTail;
        const int Tail = qBound(PreviewPadding, Anchor - Left, Right - Left - PreviewPadding);
        const int Offset = First - Left;
        const bool Repaint = Offset != cardOffset_ || Tail != tailX_;
        cardOffset_ = Offset;
        tailX_ = Tail;
        setGeometry(Left, NavigatorTop - PreviewTail - Height, Right - Left, Height);
        if (Repaint) update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter Painter(this);
        const QRect Body = rect().adjusted(0, 0, 0, -PreviewTail);
        ImageReadingNavigator::PaintOverlay(Painter, Body, 14);
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setPen(Qt::NoPen);
        Painter.setBrush(QColor(29, 33, 39, 238));
        const QPolygon Tail{QPoint(tailX_ - PreviewTail, Body.bottom() - 1),
                            QPoint(tailX_ + PreviewTail, Body.bottom() - 1), QPoint(tailX_, rect().bottom())};
        Painter.drawPolygon(Tail);
        Painter.setRenderHint(QPainter::SmoothPixmapTransform);
        Painter.setClipRect(Body.adjusted(PreviewPadding - 1, 0, 1 - PreviewPadding, 0));
        for (int I = 0; I < frames_.size(); ++I) {
            const auto &Frame = frames_[I];
            const QRect Card(QPoint(cardOffset_ + I * (card_.width() + PreviewGap), PreviewPadding), card_);
            Painter.fillRect(Card, QColor("#272e37"));
            if (!Frame.image_.isNull()) Painter.drawImage(Card, Frame.image_);
            else {
                Painter.setPen(PreviewAccent);
                Painter.drawText(Card, Qt::AlignCenter, Frame.label_);
            }
            const bool Selected = I == current_;
            Painter.setBrush(Qt::NoBrush);
            Painter.setPen(QPen(Selected ? PreviewAccent : QColor("#545960"), Selected ? 2 : 1));
            Painter.drawRoundedRect(QRectF(Card).adjusted(.5, .5, -.5, -.5), 3, 3);
            Painter.setPen(Selected ? PreviewAccent : QColor("#f1f4f8"));
            Painter.drawText(QRect(Card.left(), Card.bottom() + 4, Card.width(), fontMetrics().height()),
                             Qt::AlignCenter, Frame.label_);
        }
    }

private:
    QList<Frame> frames_;
    QSize card_;
    int current_ = 0, tailX_ = 0, cardOffset_ = 0;
};

namespace
{
enum class Glyph { Previous, Next, Up, Down, PreviousVolume, NextVolume, Pages, Minus, Plus, Pin, More, ExitFullscreen };
QIcon NavigatorIcon(Glyph Value)
{
    QIcon Icon;
    // Render both raster densities explicitly; the overlay stays legible in light themes too.
    for (int Scale : {1, 2, 3})
    {
        QPixmap Pixmap(24 * Scale, 24 * Scale);
        Pixmap.setDevicePixelRatio(Scale);
        Pixmap.fill(Qt::transparent);
        QPainter P(&Pixmap);
        P.setRenderHint(QPainter::Antialiasing);
        P.setPen(QPen(QColor("#f1f4f8"), 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        auto Chevron = [&](qreal X, bool Right) {
            QPainterPath Path;
            Path.moveTo(X + (Right ? -2.5 : 2.5), 6);
            Path.lineTo(X + (Right ? 2.5 : -2.5), 12);
            Path.lineTo(X + (Right ? -2.5 : 2.5), 18);
            P.drawPath(Path);
        };
        if (Value == Glyph::Previous || Value == Glyph::Next) Chevron(12, Value == Glyph::Next);
        else if (Value == Glyph::PreviousVolume || Value == Glyph::NextVolume) {
            Chevron(8.5, Value == Glyph::NextVolume); Chevron(15.5, Value == Glyph::NextVolume);
        }
        else if (Value == Glyph::Up || Value == Glyph::Down) {
            P.translate(12, 12); P.rotate(Value == Glyph::Up ? 90 : -90); P.translate(-12, -12); Chevron(12, false);
        }
        else if (Value == Glyph::Minus || Value == Glyph::Plus) {
            P.drawLine(QPointF(5, 12), QPointF(19, 12));
            if (Value == Glyph::Plus) P.drawLine(QPointF(12, 5), QPointF(12, 19));
        }
        else if (Value == Glyph::Pages) {
            for (int Y : {4, 14}) for (int X : {4, 14}) P.drawRoundedRect(QRectF(X, Y, 6, 6), 1, 1);
        }
        else if (Value == Glyph::More) {
            P.setPen(Qt::NoPen); P.setBrush(QColor("#f1f4f8"));
            for (int X : {6, 12, 18}) P.drawEllipse(QPointF(X, 12), 1.2, 1.2);
        }
        else if (Value == Glyph::ExitFullscreen) {
            // Four corners turned inward.
            for (const auto &Corner : {QPointF(9, 9), QPointF(15, 9), QPointF(9, 15), QPointF(15, 15)}) {
                const qreal X = Corner.x() < 12 ? -5 : 5, Y = Corner.y() < 12 ? -5 : 5;
                const QPointF Arms[] = {QPointF(Corner.x(), Corner.y() + Y), Corner, QPointF(Corner.x() + X, Corner.y())};
                P.drawPolyline(Arms, 3);
            }
        }
        else {
            QPainterPath Path;
            Path.moveTo(8, 3); Path.lineTo(16, 3); Path.moveTo(9.5, 3); Path.lineTo(9.5, 9.5); Path.lineTo(7, 14);
            Path.lineTo(17, 14); Path.lineTo(14.5, 9.5); Path.lineTo(14.5, 3);
            P.drawPath(Path); P.drawLine(QPointF(12, 14), QPointF(12, 21));
        }
        P.end();
        Icon.addPixmap(Pixmap);
    }
    return Icon;
}
// 둥근 단추들과 한 줄에 서는 고르기 칸. 스타일의 콤보 상자는 화살표 칸을 따로 그려 알약 모양이 되지 않는다.
class NavigatorCombo final : public QComboBox
{
public:
    explicit NavigatorCombo(QWidget *Parent) : QComboBox(Parent)
    {
        setAttribute(Qt::WA_Hover);
        setSizeAdjustPolicy(QComboBox::AdjustToContents);
        setFont(fm::style::pixelFont(font(), 15));
    }
    QSize sizeHint() const override
    {
        int Text = 0;
        for (int I = 0; I < count(); ++I) Text = qMax(Text, fontMetrics().horizontalAdvance(itemText(I)));
        return {Side + Text + Gap + QFontMetrics(caretFont()).horizontalAdvance(Caret) + Side, Height};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing);
        const bool Lit = isEnabled() && (underMouse() || hasFocus());
        Painter.setPen(QPen(QColor(Lit ? "#86b7e7" : "#59616d"), 1));
        Painter.setBrush(QColor(Lit ? "#404b59" : "#252a32"));
        Painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), height() / 2., height() / 2.);
        Painter.setPen(QColor(isEnabled() ? "#f1f4f8" : "#8a929c"));
        Painter.drawText(rect().adjusted(Side, 0, -Side, 0), Qt::AlignLeft | Qt::AlignVCenter, currentText());
        Painter.setFont(caretFont());
        Painter.setPen(QColor("#a4acb6"));
        Painter.drawText(rect().adjusted(0, 0, -Side, 0), Qt::AlignRight | Qt::AlignVCenter, Caret);
    }

private:
    static constexpr int Side = 13, Gap = 8, Height = 36;
    static inline const QString Caret = QStringLiteral("▾");
    QFont caretFont() const { return fm::style::pixelFont(font(), 12, QFont::DemiBold); }
};
}
ImageReadingNavigator::ImageReadingNavigator(ImageReadingView *Reader) : QWidget(Reader->viewport()), reader_(Reader)
{
    setObjectName("imageReadingNavigator");
    setAccessibleName(tr("읽기 네비게이터"));
    setAutoFillBackground(false);
    setStyleSheet(OverlayStyleSheet(objectName()));
    auto *Layout = new QVBoxLayout(this);
    Layout->setContentsMargins(20, 9, 20, 10); Layout->setSpacing(4);
    Layout->setSizeConstraint(QLayout::SetNoConstraint);
    auto *Top = new QHBoxLayout;
    preview_ = new ReadingPreviewStrip(Reader->viewport());
    progress_ = new ReadingProgressSlider(this, [this] { updatePreview(true); });
    progress_->setObjectName("imageNavigatorProgress");
    progress_->setAccessibleName(tr("읽기 위치")); progress_->setMinimumWidth(20);
    position_ = new QLabel(this); position_->setMinimumWidth(88); position_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    position_->setObjectName("imageNavigatorPosition");
    position_->setFont(fm::style::pixelFont(font(), 15));
    Top->addWidget(progress_, 1); Top->addSpacing(12); Top->addWidget(position_); Layout->addLayout(Top);
    auto *Buttons = new QHBoxLayout;
    Buttons->setSpacing(6);
    auto Button = [&](const char *Name, const QString &Tip, Glyph Icon) {
        auto *B = new QToolButton(this); B->setObjectName(Name); B->setToolTip(Tip); B->setAccessibleName(Tip);
        B->setIcon(NavigatorIcon(Icon)); B->setIconSize(QSize(20, 20)); B->setFixedSize(36, 36);
        B->setToolButtonStyle(Qt::ToolButtonIconOnly); B->setFocusPolicy(Qt::TabFocus); Buttons->addWidget(B); return B;
    };
    pages_ = Button("imageNavigatorPages", tr("페이지 목록"), Glyph::Pages);
    mode_ = new NavigatorCombo(this); mode_->setObjectName("imageNavigatorMode"); mode_->setAccessibleName(tr("읽기 모드"));
    // Item order is the mode value minus one (ModeRequested); only the labels follow the menu terms.
    mode_->addItems({tr("만화"), tr("웹툰")}); Buttons->addWidget(mode_);
    Buttons->addStretch();
    previousVolume_ = Button("imageNavigatorPreviousVolume", tr("이전 권"), Glyph::PreviousVolume);
    previous_ = Button("imageNavigatorPrevious", tr("이전 쪽"), Glyph::Previous);
    fit_ = new NavigatorCombo(this); fit_->setObjectName("imageNavigatorFit"); fit_->setAccessibleName(tr("이미지 맞춤"));
    Buttons->addWidget(fit_);
    minus_ = Button("imageNavigatorZoomOut", tr("축소"), Glyph::Minus);
    plus_ = Button("imageNavigatorZoomIn", tr("확대"), Glyph::Plus);
    next_ = Button("imageNavigatorNext", tr("다음 쪽"), Glyph::Next);
    nextVolume_ = Button("imageNavigatorNextVolume", tr("다음 권"), Glyph::NextVolume);
    Buttons->addStretch();
    pin_ = Button("imageNavigatorPin", tr("탐색 막대 고정"), Glyph::Pin); pin_->setCheckable(true);
    pin_->setChecked(AppSettings().value("imageView/navigatorPinned").toBool());
    more_ = Button("imageNavigatorMore", tr("읽기 설정"), Glyph::More); more_->setPopupMode(QToolButton::InstantPopup);
    Layout->addLayout(Buttons);
    for (auto *B : {previousVolume_, previous_, next_, nextVolume_, pages_})
        connect(B, &QToolButton::pressed, this, [this] { lastError_.clear(); message_.stop(); });
    connect(previousVolume_, &QToolButton::clicked, Reader, [Reader] { Reader->OpenVolume(-1); });
    connect(nextVolume_, &QToolButton::clicked, Reader, [Reader] { Reader->OpenVolume(1); });
    connect(previous_, &QToolButton::clicked, Reader, [Reader] { Reader->Move(-1); });
    connect(next_, &QToolButton::clicked, Reader, [Reader] { Reader->Move(1); });
    connect(minus_, &QToolButton::clicked, Reader, [Reader] { Reader->Zoom(.8); });
    connect(plus_, &QToolButton::clicked, Reader, [Reader] { Reader->Zoom(1.25); });
    connect(mode_, &QComboBox::activated, this, [this](int Index) {
        lastError_.clear(); message_.stop(); emit ModeRequested(Index + 1);
    });
    connect(this, &ImageReadingNavigator::ModeRequested, Reader, [Reader](int Mode) { Reader->SetMode(ImageReadingView::Mode(Mode)); });
    connect(fit_, &QComboBox::activated, Reader, [this, Reader](int Row) { Reader->SetFit(fit_->itemData(Row).toInt()); });
    connect(pages_, &QToolButton::clicked, this, &ImageReadingNavigator::ShowPages);
    connect(pin_, &QToolButton::toggled, this, [this](bool On) {
        if (!reader_->State()["private"].toBool() && !qApp->property("privateReading").toBool())
            AppSettings().setValue("imageView/navigatorPinned", On);
        Reveal();
        emit PinnedChanged(On);
    });
    // Seeking on release avoids decoding every page passed while dragging.
    connect(progress_, &QSlider::sliderReleased, this, [this] {
        reader_->SeekProgress(progress_->value()); Sync();
    });
    connect(progress_, &QSlider::valueChanged, this, [this](int Value) {
        if (!progress_->isSliderDown()) reader_->SeekProgress(Value);
    });
    connect(Reader, &ImageReadingView::Changed, this, &ImageReadingNavigator::Sync);
    connect(Reader, &ImageReadingView::FramePresented, this, [this] { Sync(); });
    idle_.setSingleShot(true); idle_.setInterval(2200);
    message_.setSingleShot(true); message_.setInterval(5000);
    previewLoad_.setSingleShot(true);
    connect(&previewLoad_, &QTimer::timeout, this, &ImageReadingNavigator::loadPreviewPage);
    connect(&message_, &QTimer::timeout, this, &ImageReadingNavigator::Sync);
    connect(&idle_, &QTimer::timeout, this, &ImageReadingNavigator::HideIdle);
    qApp->installEventFilter(this);
    hide();
}
ImageReadingNavigator::~ImageReadingNavigator()
{
    qApp->removeEventFilter(this);
    closePreview();
    delete preview_;
}
void ImageReadingNavigator::FocusControls()
{
    Reveal();
    QWidget *Target = progress_->isEnabled() ? static_cast<QWidget *>(progress_) : more_;
    Target->setFocus(Qt::ShortcutFocusReason);
}
void ImageReadingNavigator::SetOptionsMenu(QMenu *Menu)
{
    auto *Modes = Menu->addMenu(tr("읽기 모드"));
    auto *Fits = Menu->addMenu(tr("이미지 맞춤"));
    const auto Mirror = [this](QMenu *Submenu, QComboBox *Combo) {
        connect(Submenu, &QMenu::aboutToShow, this, [Submenu, Combo] {
            Submenu->clear();
            for (int Row = 0; Row < Combo->count(); ++Row) {
                auto *Action = Submenu->addAction(Combo->itemText(Row));
                Action->setCheckable(true);
                Action->setChecked(Row == Combo->currentIndex());
                QObject::connect(Action, &QAction::triggered, Combo, [Combo, Row] {
                    Combo->setCurrentIndex(Row);
                    emit Combo->activated(Row);
                });
            }
        });
    };
    Mirror(Modes, mode_);
    Mirror(Fits, fit_);
    Menu->addAction(tr("페이지 목록…"), this, [this] { QTimer::singleShot(0, this, &ImageReadingNavigator::ShowPages); });
    Menu->addSeparator();
    more_->setMenu(Menu);
}
bool ImageReadingNavigator::Pinned() const { return pin_->isChecked(); }
void ImageReadingNavigator::SetPinned(bool On) { pin_->setChecked(On); }
QString ImageReadingNavigator::OverlayStyleSheet(const QString &Root)
{
    return QStringLiteral(
        "#%1 { color: #f1f4f8; }"
        "#%1 QToolButton { color: #f1f4f8; background: #252a32; border: 1px solid #59616d; border-radius: 18px; padding: 0px; }"
        "#%1 QToolButton:hover, #%1 QToolButton:focus { background: #404b59; border-color: #86b7e7; }"
        "#%1 QToolButton:checked { background: #35516d; border-color: #86b7e7; }"
        "#%1 QToolButton:disabled { color: #8a929c; background: transparent; }"
        "#%1 QToolButton::menu-indicator { image: none; width: 0px; }"
        "#%1 QComboBox QAbstractItemView { color: #f1f4f8; background: #282d35; selection-background-color: #35516d; }"
        "#%1 QLabel { color: #f1f4f8; background: transparent; }"
        "#%1 QSlider { background: transparent; min-height: 24px; }"
        "#%1 QSlider::groove:horizontal { height: 6px; background: #444b55; border-radius: 3px; }"
        "#%1 QSlider::sub-page:horizontal { background: #5aa2e8; border-radius: 3px; }"
        "#%1 QSlider::handle:horizontal { width: 16px; margin: -5px 0; background: #f1f4f8; border-radius: 8px; }").arg(Root);
}
QIcon ImageReadingNavigator::OverlayIcon(const QString &Name)
{
    static const QHash<QString, Glyph> Glyphs{
        {"previous", Glyph::Previous}, {"next", Glyph::Next}, {"up", Glyph::Up}, {"down", Glyph::Down},
        {"previousVolume", Glyph::PreviousVolume}, {"nextVolume", Glyph::NextVolume}, {"pages", Glyph::Pages},
        {"minus", Glyph::Minus}, {"plus", Glyph::Plus}, {"pin", Glyph::Pin}, {"more", Glyph::More},
        {"exitFullscreen", Glyph::ExitFullscreen}};
    const auto Found = Glyphs.constFind(Name);
    return Found == Glyphs.constEnd() ? QIcon() : NavigatorIcon(*Found);
}
void ImageReadingNavigator::PaintOverlay(QPainter &Painter, const QRectF &Rect, qreal Radius, int Shadow)
{
    Painter.save();
    Painter.setRenderHint(QPainter::Antialiasing);
    // Stacked translucent outlines give a soft drop shadow that separates the glass from bright pages.
    Painter.setPen(Qt::NoPen);
    for (int I = Shadow; I > 0; --I) {
        Painter.setBrush(QColor(0, 0, 0, 9));
        Painter.drawRoundedRect(Rect.adjusted(-I, -I + 2, I, I + 2), Radius + I, Radius + I);
    }
    Painter.setPen(QPen(QColor(140, 152, 168, 150), 1)); Painter.setBrush(QColor(29, 33, 39, 238));
    Painter.drawRoundedRect(Rect.adjusted(.5, .5, -.5, -.5), Radius, Radius);
    Painter.restore();
}
void ImageReadingNavigator::Sync()
{
    const auto S = reader_->State();
    const int Mode = S["mode"].toInt(), Count = S["pageCount"].toInt();
    if (previewGeneration_ != reader_->bookGeneration_) {
        resetPreview();
        previewImages_.clear();
        previewBook_.reset();
        previewGeneration_ = reader_->bookGeneration_;
    }
    if (lastMode_ != Mode) {
        resetPreview();
        previewImages_.clear();
    }
    const bool WasEligible = eligible_;
    eligible_ = !reader_->library_ && reader_->isVisible() && Count > 0 && Mode != ImageReadingView::Single;
    if (!eligible_) { idle_.stop(); hide(); return; }
    const bool Webtoon = Mode == ImageReadingView::Webtoon;
    { const QSignalBlocker Block(mode_); mode_->setCurrentIndex(Mode - 1); }
    {
        const QSignalBlocker Block(fit_);
        if (lastMode_ != Mode) {
            const QStringList Names{tr("원본 크기"), tr("창에 맞춤"), tr("너비 맞춤"), tr("높이 맞춤")};
            fit_->clear();
            for (const int Fit : Webtoon ? QList<int>{1, 2, 0} : QList<int>{0, 1, 2, 3})
                fit_->addItem(Names[Fit], Fit);
        }
        fit_->setCurrentIndex(fit_->findData(S["fit"].toInt()));
    }
    if (!progress_->isSliderDown()) {
        const QSignalBlocker Block(progress_);
        progress_->setRange(0, Webtoon ? 1000000 : qMax(0, Count - 1));
        progress_->setValue(Webtoon ? reader_->verticalScrollBar()->value() : S["page"].toInt());
        progress_->setPageStep(Webtoon ? reader_->verticalScrollBar()->pageStep() : 1);
    }
    const int Page = S["page"].toInt() + 1, Last = S["lastPage"].toInt() + 1;
    position_->setText(Webtoon ? QString("%1% · %2 / %3").arg(qRound(reader_->verticalScrollBar()->value() / 10000.)).arg(Page).arg(Count)
                        : Last > Page ? QString("%1–%2 / %3").arg(Page).arg(Last).arg(Count)
                                      : QString("%1 / %2").arg(Page).arg(Count));
    progress_->setToolTip(Webtoon ? tr("전체 세로 진행 위치 · 이미지 %1 / %2").arg(Page).arg(Count) : tr("쪽 이동"));
    const auto Error = S["error"].toString();
    const bool NewError = !Error.isEmpty() && Error != lastError_;
    if (NewError) { lastError_ = Error; message_.start(); }
    const auto DisplayError = message_.isActive() ? lastError_ : Error;
    position_->setToolTip(DisplayError);
    if (!DisplayError.isEmpty()) position_->setText(tr("이동 불가"));
    const bool Busy = S["openingVolume"].toBool();
    previousVolume_->setEnabled(!Busy); nextVolume_->setEnabled(!Busy);
    previous_->setEnabled(!Busy && (S["page"].toInt() > 0 || reader_->verticalScrollBar()->value() > 0 || S["part"].toInt() > 0));
    next_->setEnabled(!Busy); progress_->setEnabled(!Busy && (Webtoon ? reader_->verticalScrollBar()->maximum() > 0 : Count > 1));
    if (lastMode_ != Mode) {
        previous_->setIcon(NavigatorIcon(Webtoon ? Glyph::Up : Glyph::Previous));
        next_->setIcon(NavigatorIcon(Webtoon ? Glyph::Down : Glyph::Next));
        previous_->setToolTip(Webtoon ? tr("이전 화면") : tr("이전 쪽")); next_->setToolTip(Webtoon ? tr("다음 화면") : tr("다음 쪽"));
        // A webtoon volume is an episode (회차), as in the 웹툰 menu.
        previousVolume_->setToolTip(Webtoon ? tr("이전 회차") : tr("이전 권")); nextVolume_->setToolTip(Webtoon ? tr("다음 회차") : tr("다음 권"));
        for (auto *Button : {previous_, next_, previousVolume_, nextVolume_}) Button->setAccessibleName(Button->toolTip());
    }
    position();
    if (!WasEligible || lastMode_ != Mode || NewError) Reveal();
    lastMode_ = Mode;
    if (progress_->isEnabled()) updatePreview();
    else resetPreview();
}
void ImageReadingNavigator::updatePreview(bool PointerOnly)
{
    auto *Viewport = reader_->viewport();
    const bool Webtoon = reader_->mode_ == ImageReadingView::Webtoon;
    const int AvailableWidth = Viewport->width() - 2 * (PreviewMargin + PreviewPadding);
    const int AvailableHeight = y() - 2 * (PreviewPadding + PreviewTail) - preview_->fontMetrics().height();
    if (!isVisible() || !progress_->HasPointer() || !progress_->isEnabled() || !reader_->book_ ||
        reader_->suspended_ || reader_->volumePending_ || progress_->minimum() == progress_->maximum() ||
        AvailableWidth < 24 || AvailableHeight < 24) {
        closePreview();
        return;
    }

    QSize Card = Webtoon ? QSize(100, 74) : QSize(62, 86);
    Card.scale(Card.boundedTo(QSize(AvailableWidth, AvailableHeight)), Qt::KeepAspectRatio);
    const int Columns = (AvailableWidth + PreviewGap) / (Card.width() + PreviewGap);
    const int Radius = qBound(0, (Columns - 1) / 2, 2);
    const int Value = progress_->PreviewValue();
    const int Anchor = progress_->mapTo(Viewport, QPoint(progress_->PreviewAnchor(), 0)).x();
    if (PointerOnly && previewValue_ == Value && preview_->isVisible()) {
        preview_->Follow(Anchor, y());
        return;
    }
    if (previewValue_ >= 0 && Value != previewValue_) previewDirection_ = Value > previewValue_ ? 1 : -1;
    previewValue_ = Value;
    const qreal Target = Webtoon ? reader_->scrollPositionForProgress(Value) : Value;
    const qreal Last = Webtoon ? reader_->scrollPositionForProgress(progress_->maximum()) : progress_->maximum();
    const qreal Step = Webtoon ? Viewport->height() * .9 : 1.;
    QList<qreal> Samples;
    int Current = 0;
    for (int Offset = -Radius; Offset <= Radius; ++Offset) {
        const qreal Sample = Target + Offset * Step;
        if (Sample < 0 || Sample > Last) continue;
        if (Offset == 0) Current = int(Samples.size());
        Samples.append(Sample);
    }

    const auto ImageForPage = [this](int Page) -> QImage {
        if (const auto *Source = reader_->pageSource(Page); Source && !Source->image_.isNull())
            return Source->image_;
        if (const auto *Cached = previewImages_.object(Page)) return *Cached;
        if (const auto Partial = reader_->previews_.value(Page); !Partial.isNull()) return Partial;
        if (!reader_->sourceStops_.contains(Page) && !reader_->pageErrors_.contains(Page) && !previewWanted_.contains(Page))
            previewWanted_.append(Page);
        return {};
    };
    previewWanted_.clear();
    const QSize FrameSize = Card * qMin(2., devicePixelRatioF());
    QList<ReadingPreviewStrip::Frame> Frames(Samples.size());
    const auto Render = [&](int Slot) {
        const auto Sample = Samples[Slot];
        auto &Frame = Frames[Slot];
        QImage Comic;
        if (!Webtoon) {
            Frame.label_ = QString::number(int(Sample) + 1);
            Comic = ImageForPage(int(Sample));
            if (Comic.isNull()) return;
            Frame.sourceKey_ = Comic.cacheKey();
            Frame.image_ = preview_->ComicCard(Frame.sourceKey_, FrameSize);
            if (!Frame.image_.isNull()) return;
        }
        QImage Thumbnail(FrameSize, QImage::Format_RGB32);
        Thumbnail.fill(QColor("#272e37"));
        QPainter Painter(&Thumbnail);
        Painter.setRenderHint(QPainter::SmoothPixmapTransform);
        if (!Webtoon) {
            const auto Size = Comic.size().scaled(FrameSize, Qt::KeepAspectRatio);
            Painter.drawImage(QRect(QPoint((FrameSize.width() - Size.width()) / 2,
                                           (FrameSize.height() - Size.height()) / 2), Size), Comic);
        } else {
            if (Slot == Current) Frame.label_ = QString::number(qRound(100. * Value / progress_->maximum())) + '%';
            const auto Places = reader_->webtoonPlacements(Sample, Sample, Sample + Viewport->height(), Viewport->width());
            const QRectF VisibleViewport(QPointF(), QSizeF(Viewport->size()));
            QRectF Content;
            for (const auto &Place : Places) Content = Content.united(Place.rect_.intersected(VisibleViewport));
            if (!Content.isEmpty()) {
                // Fit the vertical viewport and omit the side gutters around narrow webtoons.
                const QRectF Region(Content.left(), 0, Content.width(), VisibleViewport.height());
                const qreal Scale = qMin(FrameSize.width() / Region.width(), FrameSize.height() / Region.height());
                Painter.translate(QPointF(FrameSize.width() / 2., FrameSize.height() / 2.) - Region.center() * Scale);
                Painter.scale(Scale, Scale);
                for (const auto &Place : Places) {
                    const auto Visible = Place.rect_.intersected(Region);
                    if (Visible.isEmpty()) continue;
                    const auto Image = ImageForPage(Place.page_);
                    if (Image.isNull()) continue;
                    const qreal XScale = Image.width() / Place.rect_.width();
                    const qreal YScale = Image.height() / Place.rect_.height();
                    const QRectF Source((Visible.left() - Place.rect_.left()) * XScale,
                                        (Visible.top() - Place.rect_.top()) * YScale,
                                        Visible.width() * XScale, Visible.height() * YScale);
                    Painter.drawImage(Visible, Image, Source);
                }
            }
        }
        Painter.end();
        Frame.image_ = std::move(Thumbnail);
    };
    // Decode the highlighted frame first even when its surrounding frames are uncached.
    Render(Current);
    const bool MissingCenter = !previewWanted_.isEmpty();
    for (int Distance = 1; Distance <= Radius; ++Distance) {
        const int Ahead = previewDirection_ < 0 ? -Distance : Distance;
        for (int Slot : {Current + Ahead, Current - Ahead})
            if (Slot >= 0 && Slot < Frames.size()) Render(Slot);
    }
    preview_->ShowFrames(std::move(Frames), Current, Card, Anchor, y());

    // A timer for a neighbour must never delay a newly highlighted page.
    // Coalesce pointer moves within one event turn and keep only one archive read in flight.
    if (previewStop_ && (!previewWanted_.contains(previewPage_)
        || (MissingCenter && previewBackground_ && previewPage_ != previewWanted_.front())))
        previewStop_->request_stop();
    if (!previewStop_) previewBackground_ = !MissingCenter;
    if (previewStop_ || previewWanted_.isEmpty()) previewLoad_.stop();
    else {
        // Give the next page in the pointer's direction a short head start.
        const bool Ahead = !Webtoon && previewDirection_ && previewWanted_.front() == Value + previewDirection_;
        const int Delay = MissingCenter ? 0 : Ahead ? 12 : 35;
        if (!previewLoad_.isActive() || previewLoad_.remainingTime() > Delay) previewLoad_.start(Delay);
    }
}
void ImageReadingNavigator::closePreview()
{
    preview_->hide();
    previewValue_ = -1;
    previewDirection_ = 0;
    previewLoad_.stop();
    previewWanted_.clear();
    if (previewStop_) previewStop_->request_stop();
}
void ImageReadingNavigator::resetPreview()
{
    progress_->ResetPointer();
    closePreview();
}
void ImageReadingNavigator::loadPreviewPage()
{
    if (previewStop_ || previewWanted_.isEmpty() || !preview_->isVisible()) return;
    if (!previewBook_) {
        // Leave the reader's sequential archive stream in place when scrubbing elsewhere in the book.
        previewBook_ = std::make_shared<ImageBook>();
        previewBook_->path_ = reader_->book_->path_;
        previewBook_->revision_ = reader_->book_->revision_;
        previewBook_->pages_ = reader_->book_->pages_;
        previewBook_->archive_ = reader_->book_->archive_;
    }
    const int Page = previewPage_ = previewWanted_.front();
    const auto Generation = previewGeneration_;
    const auto Stop = previewStop_ = std::make_shared<std::stop_source>();
    auto *Watcher = new QFutureWatcher<QImage>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation, Stop, Page] {
        auto Image = Watcher->result();
        DeleteCompletedImageWork(Watcher);
        previewStop_.reset();
        previewPage_ = -1;
        if (Generation == reader_->bookGeneration_ && !Stop->stop_requested()) {
            const auto Cost = qMax(qsizetype(1), (Image.sizeInBytes() + 1023) / 1024);
            previewImages_.insert(Page, new QImage(std::move(Image)), Cost);
        }
        if (preview_->isVisible()) updatePreview();
    });
    // Webtoons need vertical detail for viewport slices. A comic card never exceeds 2x DPR.
    const QSize Bounds = reader_->mode_ == ImageReadingView::Webtoon ? QSize(192, 4096) : QSize(124, 172);
    Watcher->setFuture(QtConcurrent::run(reader_->imagePool_.get(), [Book = previewBook_, Page, Stop, Bounds] {
        storage::OperationContext Context;
        Context.stopToken_ = Stop->get_token();
        plugins::ConfigureImagePreviewRead(Context);
        auto Result = ReadImagePage(Book, Page, Context, {}, {}, Bounds);
        if (!Result.HasValue() || Stop->stop_requested()) return QImage{};
        auto Image = std::move(Result.Value().image_);
        if (Image.width() > Bounds.width() || Image.height() > Bounds.height())
            Image = Image.scaled(Image.size().scaled(Bounds, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)),
                                 Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        return Image;
    }));
}
void ImageReadingNavigator::position()
{
    const int Available = reader_->viewport()->width();
    for (auto *Widget : QList<QWidget *>{pages_, mode_, fit_, minus_, plus_}) {
        // Keep essential navigation reachable even in a narrow docked viewer.
        const bool Zoom = Widget == minus_ || Widget == plus_;
        Widget->setVisible(Available >= (Zoom ? 600 : 500));
    }
    layout()->activate();
    const int Width = qMin(qMax(0, Available - 16), qMax(680, sizeHint().width()));
    const int Height = sizeHint().height();
    setGeometry((Available - Width) / 2, qMax(0, reader_->viewport()->height() - Height - 36), Width, Height);
}
void ImageReadingNavigator::Reveal()
{
    if (!eligible_) return;
    position(); show(); raise(); reader_->window()->unsetCursor(); idle_.start();
}
void ImageReadingNavigator::HideIdle()
{
    auto *Focus = QApplication::focusWidget();
    if (pin_->isChecked() || underMouse() || (Focus && (Focus == this || isAncestorOf(Focus))) ||
        QApplication::activePopupWidget() || QApplication::activeModalWidget() || QApplication::mouseButtons() != Qt::NoButton) {
        idle_.start(); return;
    }
    hide();
}
bool ImageReadingNavigator::eventFilter(QObject *Object, QEvent *Event)
{
    if (Event->type() == QEvent::WindowDeactivate && Object == reader_->window()) {
        resetPreview();
        Sync();
    }
    auto *Widget = qobject_cast<QWidget *>(Object);
    if (!Widget || (Widget != reader_ && !reader_->isAncestorOf(Widget))) return false;
    if (Object == reader_ && (Event->type() == QEvent::Show || Event->type() == QEvent::Resize))
        QTimer::singleShot(0, this, [this] { Sync(); });
    if (Object == reader_ && Event->type() == QEvent::Hide) { eligible_ = false; idle_.stop(); hide(); }
    if (!eligible_) return false;
    if (Object == progress_) {
        if (Event->type() == QEvent::ToolTip && preview_->isVisible()) return true;
        if (Event->type() == QEvent::UngrabMouse && progress_->isSliderDown()) {
            resetPreview();
            Sync();
        }
    }
    if (Event->type() == QEvent::ShortcutOverride) {
        auto *Key = static_cast<QKeyEvent *>(Event);
        if (Key->key() == hc::defaults::edit::AuxiliaryShortcut("image.focusNavigator").key() || (Key->key() == Qt::Key_Escape && isAncestorOf(Widget))) {
            Event->accept(); return true;
        }
    }
    if (Event->type() == QEvent::MouseMove) {
        const auto Point = reader_->viewport()->mapFromGlobal(static_cast<QMouseEvent *>(Event)->globalPosition().toPoint());
        if (Point.y() >= reader_->viewport()->height() - height() - 60) Reveal();
    }
    if (Event->type() == QEvent::FocusIn && (Widget == this || isAncestorOf(Widget))) Reveal();
    if (Event->type() == QEvent::KeyPress) {
        auto *Key = static_cast<QKeyEvent *>(Event);
        if (Key->key() == hc::defaults::edit::AuxiliaryShortcut("image.focusNavigator").key()) { FocusControls(); return true; }
        if (Key->key() == Qt::Key_Escape && isAncestorOf(Widget) && !QApplication::activePopupWidget()) {
            resetPreview();
            Sync();
            reader_->setFocus(); idle_.start(); return true;
        }
    }
    return false;
}
void ImageReadingNavigator::hideEvent(QHideEvent *Event)
{
    resetPreview();
    QWidget::hideEvent(Event);
}
void ImageReadingNavigator::paintEvent(QPaintEvent *)
{
    QPainter P(this);
    PaintOverlay(P, QRectF(rect()), 30);
}
void ImageReadingNavigator::ShowPages()
{
    Reveal(); showPages();
}
void ImageReadingNavigator::showPages()
{
    QMenu Menu(this);
    auto *List = new QListWidget(&Menu); List->setAccessibleName(tr("페이지 목록"));
    const auto Names = reader_->PageNames();
    for (int I = 0; I < Names.size(); ++I) List->addItem(QString("%1  %2").arg(I + 1).arg(Names[I]));
    List->setCurrentRow(reader_->State()["page"].toInt()); List->scrollToItem(List->currentItem());
    List->setFixedSize(qMin(360, reader_->viewport()->width()), qMin(360, reader_->viewport()->height()));
    auto *Action = new QWidgetAction(&Menu); Action->setDefaultWidget(List); Menu.addAction(Action);
    connect(List, &QListWidget::itemActivated, &Menu, [this, List, &Menu] { reader_->GoTo(List->currentRow()); Menu.close(); });
    connect(List, &QListWidget::itemClicked, &Menu, [this, List, &Menu] { reader_->GoTo(List->currentRow()); Menu.close(); });
    QTimer::singleShot(0, List, [List] { List->setFocus(); });
    // Without the navigator (single page layout, hidden bar) the list opens over the page instead.
    const auto Viewport = reader_->viewport();
    Menu.exec(pages_->isVisible() ? pages_->mapToGlobal(QPoint(0, -List->height()))
                                  : Viewport->mapToGlobal(QPoint((Viewport->width() - List->width()) / 2, (Viewport->height() - List->height()) / 2)));
    reader_->setFocus(); Reveal();
}
} // namespace hc::document
