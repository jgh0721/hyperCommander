#include "stdafx.h"
#include "imageFullscreen.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "commonLibs/Qt/windowGeometry.hpp"
#include <QDir>
#include "imageReadingView.hpp"
#include "imageReadingNavigator.hpp"
#include "documentStatusBar.hpp"
#include "core/AppSettings.h"
#include "core/ToolbarIcons.h"
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <QApplication>
#include <QAction>
#include <QActionEvent>
#include <QEvent>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QPainter>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTabBar>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <qt_windows.h>

namespace hc::document
{
namespace
{
// Capsule metrics follow the bottom navigator: 36 px round buttons on the same dark glass.
// The widget keeps a transparent margin around the glass for its drop shadow.
constexpr int Shadow = 8, Margin = 10, GlassTop = 12, ButtonSize = 36, NameWidth = 220;
constexpr int TextPx = 15, NamePx = 14, SmallPx = 12;
// Side is the room at both round ends of a labelled button.
constexpr int IconPx = 20, IconGap = 8, HintGap = 8, Side = 13;
QIcon LightIcon(const QIcon &Source)
{
    if (Source.isNull())
        return {};
    // Shared actions carry theme icons; the capsule is always dark, so their ink is redrawn light.
    QIcon Icon;
    for (const qreal Scale : {1.0, 2.0, 3.0})
    {
        QPixmap Pixmap = Source.pixmap(QSize(IconPx, IconPx), Scale);
        if (Pixmap.isNull())
            continue;
        if (Pixmap.hasAlphaChannel())
        {
            QPainter Painter(&Pixmap);
            Painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
            Painter.fillRect(QRectF(QPointF(), Pixmap.deviceIndependentSize()), QColor(0xf1, 0xf4, 0xf8));
        }
        Icon.addPixmap(Pixmap);
    }
    return Icon;
}
class OverlayCapsule final : public QWidget
{
  public:
    explicit OverlayCapsule(QWidget *Parent) : QWidget(Parent)
    {
    }
    std::function<void()> relayout_;

  protected:
    bool event(QEvent *Event) override
    {
        const bool Result = QWidget::event(Event);
        // Button text follows the shared actions; keep the capsule centred when its width changes.
        if (Event->type() == QEvent::LayoutRequest && relayout_)
            relayout_();
        return Result;
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter Painter(this);
        const QRectF Glass = QRectF(rect()).adjusted(Margin, Margin, -Margin, -Margin);
        ImageReadingNavigator::PaintOverlay(Painter, Glass, Glass.height() / 2, Shadow);
    }
};
// A capsule button. A shared action keeps driving text, check and menu; the icon is redrawn light.
// A labelled button lays out icon, text and trailing hint (menu caret or key) itself: styles add room
// after the text, so the content would sit left of the centre.
class OverlayButton final : public QToolButton
{
  public:
    OverlayButton(QWidget *Parent, bool Labelled) : QToolButton(Parent), labelled_(Labelled)
    {
        setFocusPolicy(Qt::TabFocus);
        setIconSize(QSize(IconPx, IconPx));
        setToolButtonStyle(Labelled ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
        if (Labelled)
            setFixedHeight(ButtonSize);
        else
            setFixedSize(ButtonSize, ButtonSize);
    }
    // Glyph replaces the action's icon where the capsule has its own drawing of the command.
    void Bind(QAction *Action, const QIcon &Glyph = {})
    {
        glyph_ = Glyph;
        setDefaultAction(Action);
        restyle();
    }
    // For a button without an action; an action brings its own icon.
    void SetIcon(const QIcon &Icon)
    {
        setIcon(LightIcon(Icon));
    }
    void SetHint(const QString &Hint)
    {
        hint_ = Hint;
        updateGeometry();
        update();
    }
    QSize sizeHint() const override
    {
        if (!labelled_)
            return QToolButton::sizeHint();
        const auto Hint = hint();
        return {Side + (icon().isNull() ? 0 : IconPx + IconGap) + fontMetrics().horizontalAdvance(text()) +
                    (Hint.isEmpty() ? 0 : HintGap + QFontMetrics(hintFont()).horizontalAdvance(Hint)) + Side,
                ButtonSize};
    }
    QSize minimumSizeHint() const override
    {
        return sizeHint();
    }

  protected:
    void actionEvent(QActionEvent *Event) override
    {
        QToolButton::actionEvent(Event);
        // QToolButton re-applies the action (icon included) on every change.
        if (Event->type() == QEvent::ActionChanged && Event->action() == defaultAction())
            restyle();
    }
    void paintEvent(QPaintEvent *Event) override
    {
        if (!labelled_)
        {
            QToolButton::paintEvent(Event);
            return;
        }
        QStylePainter Painter(this);
        QStyleOptionToolButton Option;
        initStyleOption(&Option);
        Option.text.clear();
        Option.icon = {};
        Option.features = QStyleOptionToolButton::None;
        Painter.drawComplexControl(QStyle::CC_ToolButton, Option);
        auto Content = rect().adjusted(Side, 0, -Side, 0);
        if (!icon().isNull())
        {
            icon().paint(&Painter, QRect(Content.left(), (height() - IconPx) / 2, IconPx, IconPx), Qt::AlignCenter,
                         isEnabled() ? QIcon::Normal : QIcon::Disabled);
            Content.setLeft(Content.left() + IconPx + IconGap);
        }
        Painter.setPen(isEnabled() ? QColor(0xf1, 0xf4, 0xf8) : QColor(0x8a, 0x92, 0x9c));
        Painter.drawText(Content, Qt::AlignLeft | Qt::AlignVCenter, text());
        if (const auto Hint = hint(); !Hint.isEmpty())
        {
            Painter.setFont(hintFont());
            Painter.setPen(isEnabled() ? QColor(0xa4, 0xac, 0xb6) : QColor(0x6c, 0x73, 0x7c));
            Painter.drawText(Content, Qt::AlignRight | Qt::AlignVCenter, Hint);
        }
    }

  private:
    QFont hintFont() const
    {
        return fm::style::pixelFont(font(), SmallPx, QFont::DemiBold);
    }
    QString hint() const
    {
        if (!hint_.isEmpty())
            return hint_;
        return labelled_ && defaultAction() && defaultAction()->menu() ? QStringLiteral("▾") : QString();
    }
    void restyle()
    {
        if (auto *Action = defaultAction())
        {
            if (Action->menu())
                setPopupMode(QToolButton::InstantPopup);
            if (const auto Source = glyph_.isNull() ? Action->icon() : glyph_; Source.cacheKey() != iconKey_)
            {
                iconKey_ = Source.cacheKey();
                light_ = LightIcon(Source);
            }
            setIcon(light_);
        }
        updateGeometry();
    }
    bool labelled_;
    QString hint_;
    QIcon glyph_, light_;
    qint64 iconKey_ = 0;
};
QFrame *Separator(QWidget *Parent)
{
    auto *Line = new QFrame(Parent);
    Line->setObjectName("imageFullscreenSeparator");
    Line->setFixedSize(1, 22);
    return Line;
}
} // namespace
ImageFullscreen::ImageFullscreen(QWidget *Workspace, std::function<ImageReadingView *()> Reader, std::function<void(int)> Navigate)
    : QObject(Workspace), workspace_(Workspace), reader_(std::move(Reader)), navigate_(std::move(Navigate))
{
    // One capsule at the top centre: book · image name | reading tools | ⋯ 표시 설정 | 전체 화면 해제.
    // Paging belongs to the bottom navigator; previous/next only appear when there is none.
    auto *Capsule = new OverlayCapsule(Workspace);
    top_ = Capsule;
    top_->setObjectName("imageFullscreenControls");
    top_->setAccessibleName(tr("전체 화면 도구"));
    top_->setStyleSheet(ImageReadingNavigator::OverlayStyleSheet(top_->objectName()) +
                        QStringLiteral("#imageFullscreenControls QToolButton#fullscreenExit { background: #303741; }"
                                       "#imageFullscreenControls QLabel#imageFullscreenItem { color: #a4acb6; }"
                                       "#imageFullscreenControls QFrame#imageFullscreenSeparator { background: rgba(255, 255, 255, 40); border: none; }"));
    top_->hide();
    auto *Row = new QHBoxLayout(top_);
    Row->setContentsMargins(Margin + 6, Margin + 6, Margin + 6, Margin + 6);
    Row->setSpacing(6);
    Row->setSizeConstraint(QLayout::SetNoConstraint);
    name_ = new QWidget(top_);
    name_->setObjectName("imageFullscreenName");
    auto *Names = new QVBoxLayout(name_);
    // The name keeps clear of the round end; a bar that starts with a button does not need the room.
    Names->setContentsMargins(14, 0, 4, 0);
    Names->setSpacing(0);
    book_ = new QLabel(name_);
    book_->setObjectName("imageFullscreenBook");
    item_ = new QLabel(name_);
    item_->setObjectName("imageFullscreenItem");
    Names->addWidget(book_);
    Names->addWidget(item_);
    Row->addWidget(name_);
    leading_ = Separator(top_);
    Row->addWidget(leading_);
    const auto Step = [this](int Direction)
    {
        if (navigate_)
            navigate_(Direction);
        else if (auto *R = reader())
            R->Move(Direction);
    };
    auto *Previous = new OverlayButton(top_, false);
    Previous->setObjectName("fullscreenPrevious");
    Previous->setIcon(ImageReadingNavigator::OverlayIcon("previous"));
    Previous->setToolTip(tr("이전"));
    connect(Previous, &QToolButton::clicked, this, [Step] { Step(-1); });
    previous_ = Previous;
    auto *Next = new OverlayButton(top_, false);
    Next->setObjectName("fullscreenNext");
    Next->setIcon(ImageReadingNavigator::OverlayIcon("next"));
    Next->setToolTip(tr("다음"));
    connect(Next, &QToolButton::clicked, this, [Step] { Step(1); });
    next_ = Next;
    Row->addWidget(previous_);
    Row->addWidget(next_);
    stepLine_ = Separator(top_);
    Row->addWidget(stepLine_);
    tools_ = new QHBoxLayout;
    tools_->setSpacing(6);
    Row->addLayout(tools_);
    trailing_ = Separator(top_);
    Row->addWidget(trailing_);
    display_ = new QMenu(tr("표시 설정"), Workspace);
    display_->setObjectName("fullscreenDisplayMenu");
    display_->addSection(tr("표시 설정"));
    auto *More = new OverlayButton(top_, false);
    More->setObjectName("fullscreenMore");
    More->setIcon(ImageReadingNavigator::OverlayIcon("more"));
    More->setToolTip(tr("표시 설정"));
    More->setAccessibleName(More->toolTip());
    More->setMenu(display_);
    More->setPopupMode(QToolButton::InstantPopup);
    more_ = More;
    Row->addWidget(more_);
    const auto FullscreenKey = QKeySequence(hc::defaults::edit::Shortcut("image.fullscreen"), QKeySequence::PortableText).toString(QKeySequence::NativeText);
    auto *Exit = new OverlayButton(top_, true);
    Exit->setObjectName("fullscreenExit");
    Exit->SetIcon(ImageReadingNavigator::OverlayIcon("exitFullscreen"));
    Exit->setText(tr("전체 화면 해제"));
    Exit->setToolTip(tr("전체 화면 해제 (%1 · Esc)").arg(FullscreenKey));
    Exit->setAccessibleName(Exit->text());
    Exit->SetHint(FullscreenKey);
    connect(Exit, &QToolButton::clicked, this, &ImageFullscreen::Leave);
    exit_ = Exit;
    Row->addWidget(exit_);

    // 막대는 화면 전체에서 떨어져 보므로 앱의 작은 글꼴과 상관없이 같은 크기로 쓴다.
    const auto Fonts = [this]
    {
        const auto Base = QApplication::font();
        top_->setFont(fm::style::pixelFont(Base, TextPx, QFont::DemiBold));
        for (auto *Button : top_->findChildren<QToolButton *>())
            Button->setFont(top_->font());
        book_->setFont(fm::style::pixelFont(Base, NamePx, QFont::DemiBold));
        item_->setFont(fm::style::pixelFont(Base, SmallPx, QFont::DemiBold));
        exit_->update();
    };
    Fonts();
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, Fonts);

    // The display toggles keep their object names and settings keys.
    const auto DisplayToggle = [this](const QString &Text, const char *Name, bool Checked)
    {
        auto *Action = new QAction(Text, top_);
        Action->setObjectName(Name);
        Action->setCheckable(true);
        Action->setChecked(Checked);
        display_->addAction(Action);
        return Action;
    };
    pinTopAction_ = DisplayToggle(tr("도구 모음 고정"), "fullscreenPinTop", false);
    connect(pinTopAction_, &QAction::toggled, this,
            [this](bool On)
            {
                pinTop_ = On;
                reveal(true, false);
                save();
            });
    pinBottomAction_ = DisplayToggle(tr("탐색 막대 고정"), "fullscreenPinBottom", false);
    connect(pinBottomAction_, &QAction::toggled, this,
            [this](bool On)
            {
                pinBottom_ = On;
                // The navigator owns its pin (imageView/navigatorPinned); this entry drives it while it is shown.
                if (auto *Navigator = navigated() ? navigator() : nullptr)
                    Navigator->SetPinned(On);
                reveal(false, true);
                save();
            });
    cursorAction_ = DisplayToggle(tr("커서 자동 숨김"), "fullscreenCursor", true);
    connect(cursorAction_, &QAction::toggled, this,
            [this](bool On)
            {
                hideCursor_ = On;
                if (!On)
                    workspace_->unsetCursor();
                save();
            });
    rememberAction_ = DisplayToggle(tr("전체 화면 기억"), "fullscreenRemember", true);
    connect(rememberAction_, &QAction::toggled, this,
            [this](bool On)
            {
                remember_ = On;
                save();
            });
    // Without a reading navigator (single images) the status line still shows the document status.
    bottom_ = new QLabel(Workspace);
    bottom_->setObjectName("imageFullscreenStatus");
    bottom_->setTextFormat(Qt::PlainText);
    bottom_->setStyleSheet(QStringLiteral("#imageFullscreenStatus { background: #1d2127; color: #f1f4f8; border: none; border-top: 1px solid #59616d;"
                                          " padding: 0px 16px; font-size: 12px; }"));
    bottom_->hide();
    hint_ = new QLabel(Workspace);
    hint_->setObjectName("imageFullscreenHint");
    hint_->setTextFormat(Qt::PlainText);
    hint_->setAttribute(Qt::WA_TransparentForMouseEvents);
    hint_->setStyleSheet(QStringLiteral("#imageFullscreenHint { background: #1d2127; color: #f1f4f8; border: 1px solid #59616d; border-radius: 8px;"
                                        " padding: 7px 15px; font-size: 15px; }"));
    hint_->hide();
    hintTimer_.setSingleShot(true);
    hintTimer_.setInterval(2000);
    connect(&hintTimer_, &QTimer::timeout, hint_, &QWidget::hide);
    Capsule->relayout_ = [this] { place(); };
    auto *ToggleKey = new QShortcut(QKeySequence(hc::defaults::edit::Shortcut("image.fullscreen")), Workspace);
    ToggleKey->setObjectName("imageFullscreenFallback");
    ToggleKey->setAutoRepeat(false);
    connect(ToggleKey, &QShortcut::activated, this, &ImageFullscreen::Toggle);
    idle_.setSingleShot(true);
    idle_.setInterval(2000);
    connect(&idle_, &QTimer::timeout, this, &ImageFullscreen::timeout);
    edge_.setSingleShot(true);
    edge_.setInterval(150);
    // Either screen edge brings back both overlays: the capsule and the navigator (or status line).
    connect(&edge_, &QTimer::timeout, this, [this] { reveal(true, true); });
    // 다른 프로세스가 그리는 문서 위에서는 마우스 이벤트가 오지 않는다. 포인터의 자리를 살핀다.
    follow_.setInterval(80);
    connect(&follow_, &QTimer::timeout, this, [this] {
        const auto At = QCursor::pos();
        if (At == cursor_ || !foreground()) return;
        cursor_ = At;
        if (const auto P = workspace_->mapFromGlobal(At); workspace_->rect().contains(P)) moved(P);
    });
    qApp->installEventFilter(this);
}
void ImageFullscreen::SetSurface(std::function<std::optional<Surface>()> Surface)
{
    surface_ = std::move(Surface);
}
std::optional<ImageFullscreen::Surface> ImageFullscreen::surface() const
{
    return hosted_ && surface_ ? surface_() : std::nullopt;
}
bool ImageFullscreen::foreground() const
{
    if (!hosted_) return workspace_->isActiveWindow();
    // 미리 보기 창은 파일 관리자 창의 자식이라 Qt 의 활성 창과 상관없이 맨 위 창으로 견준다.
    const auto Front = GetForegroundWindow();
    return Front && GetAncestor(Front, GA_ROOT) == GetAncestor(reinterpret_cast<HWND>(workspace_->window()->winId()), GA_ROOT);
}
void ImageFullscreen::setFloating(bool On)
{
    if (floating_ == On) return;
    floating_ = On;
    top_->hide();
    top_->setAttribute(Qt::WA_TranslucentBackground, On);
    top_->setAttribute(Qt::WA_ShowWithoutActivating, On);
    top_->setWindowFlags(On ? Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus : Qt::Widget);
    if (On) { cursor_ = QCursor::pos(); follow_.start(); } else follow_.stop();
}
ImageFullscreen::~ImageFullscreen()
{
    save();
    workspace_->unsetCursor();
    qApp->removeEventFilter(this);
    // The overlays are workspace children that call back into this object.
    delete top_;
    delete bottom_;
    delete hint_;
    delete display_;
}
void ImageFullscreen::Toggle()
{
    if (active_)
        Leave();
    else
        Enter();
}
void ImageFullscreen::Restore()
{
    // An embedded workspace has a native parent but no QWidget parent.
    // Restoring standalone geometry or fullscreen would replace its child style.
    if (restored_ || workspace_->property("hc.quickPreview").toBool() || !workspace_->isVisible())
        return;
    restored_ = true;
    tracked_ = true;
    AppSettings S;
    remember_ = S.value("imageView/fullscreenRemember").toBool();
    pinTop_ = S.value("imageView/fullscreenPinTop").toBool();
    pinBottom_ = S.value("imageView/fullscreenPinBottom").toBool();
    hideCursor_ = S.value("imageView/fullscreenHideCursor").toBool();
    for (const auto &[Action, Value] : {std::pair{pinTopAction_, pinTop_}, std::pair{pinBottomAction_, pinBottom_},
                                        std::pair{cursorAction_, hideCursor_}, std::pair{rememberAction_, remember_}})
    {
        const QSignalBlocker Block(Action);
        Action->setChecked(Value);
    }
    const auto Geometry = S.value("imageView/normalGeometry").toList();
    const auto SavedScreen = S.value("imageView/fullscreenScreen").toString();
    bool ScreenPresent = SavedScreen.isEmpty();
    for (auto *Screen : QGuiApplication::screens())
        ScreenPresent |= Screen->name() == SavedScreen;
    if (Geometry.size() == 4 && !workspace_->parentWidget())
    {
        // Window size belongs to the viewer/editor window settings, regardless of document type.
        QRect Rect(QPoint(Geometry[0].toInt(), Geometry[1].toInt()), workspace_->size().expandedTo(QSize(320, 240)));
        if (!ScreenPresent) Rect.moveTopLeft(workspace_->screen()->availableGeometry().topLeft());
        hc::ui::SetWindowGeometryInWorkArea(*workspace_, Rect);
        if (S.value("imageView/normalMaximized").toBool())
            workspace_->showMaximized();
    }
    if (remember_ && ScreenPresent && S.value("imageView/fullscreen").toBool())
        QTimer::singleShot(0, this,
                           [this]
                           {
                               if (workspace_->isVisible())
                                   Enter();
                           });
}
void ImageFullscreen::Enter(bool ImageControls)
{
    if (active_)
        return;
    if (workspace_->property("hc.quickPreview").toBool())
    {
        emit HostRequested(true);
        return;
    }
    active_ = true;
    imageControls_ = ImageControls;
    tracked_ = tracked_ || ImageControls;
    parent_ = workspace_->parentWidget();
    flags_ = workspace_->windowFlags();
    normal_ = workspace_->isMaximized() ? workspace_->normalGeometry() : workspace_->geometry();
    maximized_ = workspace_->isMaximized();
    auto *Screen = workspace_->screen();
    if (parent_)
        workspace_->setParent(nullptr, Qt::Window);
    begin();
    workspace_->showFullScreen();
    workspace_->setScreen(Screen);
    if (imageControls_)
        reveal(true, true);
    save();
}
void ImageFullscreen::begin()
{
    const auto Shown = surface();
    for (auto *Child : workspace_->findChildren<QWidget *>())
    {
        if (Child == top_ || Child == bottom_ || top_->isAncestorOf(Child))
            continue;
        if (Shown && Shown->status_ && Child->objectName() == "documentStatusRow")
            continue;
        // The bar opens this panel in full screen, tabs included.
        if (qobject_cast<QTabBar *>(Child) && Child->parentWidget()->objectName() == "pdfSidebar")
            continue;
        if ((qobject_cast<QMenuBar *>(Child) || qobject_cast<QToolBar *>(Child) || qobject_cast<QTabBar *>(Child) ||
             Child->objectName() == "documentWindowChrome" || Child->objectName() == "documentStatusRow" ||
             Child->objectName() == "documentStatus") &&
            !Child->isHidden())
        {
            hidden_ << Child;
            Child->hide();
        }
    }
    emit ActiveChanged(true);
    if (imageControls_)
    {
        workspace_->setMouseTracking(true);
        for (auto *Child : workspace_->findChildren<QWidget *>())
            Child->setMouseTracking(true);
        // Shared actions may have been rebuilt since the last session.
        shared_.clear();
    }
}
void ImageFullscreen::end()
{
    active_ = false;
    idle_.stop();
    edge_.stop();
    edgeSide_ = 0;
    unbind();
    workspace_->unsetCursor();
    top_->hide();
    bottom_->hide();
    hintTimer_.stop();
    hint_->hide();
}
void ImageFullscreen::SetHosted(bool Active, const QString &Key)
{
    if (Active == hosted_)
        return;
    if (Active)
    {
        if (active_) return;
        active_ = hosted_ = imageControls_ = true;
        const auto Settings = AppSettings();
        hideCursor_ = Settings.value("imageView/fullscreenHideCursor").toBool();
        pinTop_ = Settings.value("imageView/fullscreenPinTop").toBool();
        pinBottom_ = Settings.value("imageView/fullscreenPinBottom").toBool();
        for (const auto &[Action, Value] : {std::pair{pinTopAction_, pinTop_}, std::pair{pinBottomAction_, pinBottom_}, std::pair{cursorAction_, hideCursor_}})
        {
            const QSignalBlocker Block(Action);
            Action->setChecked(Value);
        }
        // 전체 화면 기억은 뷰어 창의 설정이다.
        rememberAction_->setVisible(false);
        static_cast<OverlayButton *>(exit_)->SetHint(Key);
        exit_->setToolTip(Key.isEmpty() ? tr("전체 화면 해제 (Esc)") : tr("전체 화면 해제 (%1 · Esc)").arg(Key));
        const auto Shown = surface();
        pinBottomAction_->setVisible(!Shown);
        setFloating(Shown && Shown->floating_);
        begin();
        reveal(true, true);
        // A label cannot cover a document that another process paints; the tools name the key there.
        if (!floating_)
        {
            hint_->setText(Key.isEmpty() ? tr("전체 화면 · 나가기 Esc") : tr("전체 화면 · 나가기 Esc 또는 %1").arg(Key));
            place();
            hint_->show();
            hint_->raise();
            hintTimer_.start();
        }
        return;
    }
    end();
    setFloating(false);
    for (const auto &Child : std::exchange(hidden_, {}))
        if (Child)
            Child->show();
    hosted_ = false;
    syncSurfaceTools({});
    rememberAction_->setVisible(true);
    pinBottomAction_->setVisible(true);
    emit ActiveChanged(false);
}
bool ImageFullscreen::HideRevealed()
{
    if (!active_) return false;
    bool Hidden = false;
    for (const auto &Child : hidden_)
        if (qobject_cast<QToolBar *>(Child.data()) && Child->isVisible())
        {
            Child->hide();
            Hidden = true;
        }
    return Hidden;
}
void ImageFullscreen::Leave()
{
    if (!active_)
        return;
    if (hosted_)
    {
        emit HostRequested(false);
        return;
    }
    end();
    workspace_->showNormal();
    if (parent_)
    {
        workspace_->setParent(parent_, flags_);
        if (parent_->layout())
            parent_->layout()->addWidget(workspace_);
    }
    if (parent_) workspace_->setGeometry(normal_);
    else hc::ui::SetWindowGeometryInWorkArea(*workspace_, normal_);
    for (const auto &Child : hidden_)
        if (Child)
            Child->show();
    hidden_.clear();
    emit ActiveChanged(false);
    if (maximized_ && !parent_)
        workspace_->showMaximized();
    else
        workspace_->show();
    workspace_->setFocus();
    save();
}
void ImageFullscreen::save()
{
    if (!imageControls_) return;
    if (hosted_)
    {
        // 막대 고정과 커서 숨김만 함께 쓴다. 창의 자리와 전체 화면 기억은 뷰어 창의 것이다.
        AppSettings Settings;
        Settings.setValue("imageView/fullscreenPinTop", pinTop_);
        Settings.setValue("imageView/fullscreenPinBottom", pinBottom_);
        Settings.setValue("imageView/fullscreenHideCursor", hideCursor_);
        return;
    }
    if (!tracked_ || QCoreApplication::instance()->property("privateReading").toBool())
        return;
    if (!active_ && !workspace_->parentWidget()) {
        maximized_ = workspace_->isMaximized();
        normal_ = maximized_ ? workspace_->normalGeometry() : workspace_->geometry();
    }
    AppSettings S;
    S.setValue("imageView/fullscreen", active_);
    S.setValue("imageView/fullscreenRemember", remember_);
    S.setValue("imageView/fullscreenPinTop", pinTop_);
    S.setValue("imageView/fullscreenPinBottom", pinBottom_);
    S.setValue("imageView/fullscreenHideCursor", hideCursor_);
    if (!normal_.isEmpty())
        S.setValue("imageView/normalGeometry",
                   QVariantList{normal_.x(), normal_.y(), normal_.width(), normal_.height()});
    S.setValue("imageView/normalMaximized", maximized_);
    S.setValue("imageView/fullscreenScreen", workspace_->screen()->name());
}
ImageReadingView *ImageFullscreen::reader() const
{
    return reader_ ? reader_() : nullptr;
}
ImageReadingNavigator *ImageFullscreen::navigator() const
{
    auto *Reader = reader();
    return Reader ? Reader->findChild<ImageReadingNavigator *>() : nullptr;
}
bool ImageFullscreen::navigated() const
{
    // The navigator serves comic and webtoon books; single images and single-page layouts have none.
    auto *Reader = reader();
    if (!Reader || Reader->isHidden())
        return false;
    const auto S = Reader->State();
    return S["pageCount"].toInt() > 0 && S["mode"].toInt() != ImageReadingView::Single;
}
void ImageFullscreen::bind()
{
    auto *Reader = reader();
    if (Reader == bound_.data())
        return;
    unbind();
    bound_ = Reader;
    if (!Reader)
        return;
    bindings_ << connect(Reader, &ImageReadingView::Changed, this, &ImageFullscreen::schedule);
    if (auto *Navigator = Reader->findChild<ImageReadingNavigator *>())
        bindings_ << connect(Navigator, &ImageReadingNavigator::PinnedChanged, this,
                             [this](bool On)
                             {
                                 // The navigator's own pin button and 탐색 막대 고정 are one setting.
                                 const QSignalBlocker Block(pinBottomAction_);
                                 pinBottomAction_->setChecked(On);
                                 if (pinBottom_ == On)
                                     return;
                                 pinBottom_ = On;
                                 save();
                             });
}
void ImageFullscreen::unbind()
{
    for (const auto &Connection : std::exchange(bindings_, {}))
        disconnect(Connection);
    bound_ = nullptr;
    shared_.clear();
}
void ImageFullscreen::UpdateStatus()
{
    schedule();
}
void ImageFullscreen::schedule()
{
    // Reader changes arrive in bursts (scrolling, frames); one refresh per event loop turn is enough.
    if (!active_ || !imageControls_ || queued_)
        return;
    queued_ = true;
    QTimer::singleShot(0, this,
                       [this]
                       {
                           queued_ = false;
                           refresh();
                       });
}
void ImageFullscreen::refresh()
{
    if (!active_ || !imageControls_)
        return;
    if (const auto Shown = surface())
    {
        name_->setVisible(true);
        book_->setText(book_->fontMetrics().elidedText(Shown->title_, Qt::ElideMiddle, NameWidth));
        item_->setText(item_->fontMetrics().elidedText(Shown->detail_, Qt::ElideMiddle, NameWidth));
        item_->setVisible(!Shown->detail_.isEmpty());
        name_->setToolTip(Shown->title_);
        syncSurfaceTools(Shown->tools_);
        previous_->hide();
        next_->hide();
        stepLine_->hide();
        leading_->setVisible(!Shown->tools_.isEmpty());
        trailing_->setVisible(true);
        // The document has its own status row or none; an image shown before must not leave its line here.
        bottom_->clear();
        bottom_->hide();
        place();
        return;
    }
    item_->setVisible(true);
    bind();
    auto *Reader = bound_.data();
    const auto S = Reader ? Reader->State() : QJsonObject{};
    const bool Book = Reader && !Reader->isHidden() && S["pageCount"].toInt() > 0;
    const int Mode = Book ? S["mode"].toInt() : -1;
    const bool Navigated = Book && Mode != ImageReadingView::Single;
    name_->setVisible(Book);
    if (Book)
    {
        const bool Presented = Mode != ImageReadingView::Webtoon && S["presentedPage"].toInt(-1) >= 0;
        const auto Path = S["book"].toString();
        const auto Item = S[Presented ? "presentedName" : "pageName"].toString();
        const auto Title = QFileInfo(Path).fileName();
        book_->setText(book_->fontMetrics().elidedText(Title.isEmpty() ? Path : Title, Qt::ElideMiddle, NameWidth));
        item_->setText(item_->fontMetrics().elidedText(Item, Qt::ElideMiddle, NameWidth));
        // Names only in the capsule; the full path stays reachable as the tooltip.
        const auto Full = QDir::toNativeSeparators(Item.isEmpty() ? Path : Path + '/' + Item);
        for (auto *Widget : {name_, static_cast<QWidget *>(book_), static_cast<QWidget *>(item_)})
            Widget->setToolTip(Full);
    }
    syncTools(Mode);
    previous_->setVisible(!Navigated);
    next_->setVisible(!Navigated);
    // Separators only between groups that are present: name | previous/next | tools | ⋯ · exit.
    stepLine_->setVisible(!Navigated && !toolButtons_.isEmpty());
    const bool Tools = !toolButtons_.isEmpty() || !Navigated;
    leading_->setVisible(Book && Tools);
    trailing_->setVisible(Book || Tools);
    if (Navigated)
    {
        // Page and position are on the navigator; the status line would only repeat them.
        bottom_->hide();
        if (auto *Navigator = navigator(); Navigator && Navigator->Pinned() != pinBottomAction_->isChecked())
        {
            const QSignalBlocker Block(pinBottomAction_);
            pinBottomAction_->setChecked(Navigator->Pinned());
            pinBottom_ = Navigator->Pinned();
            save();
        }
    }
    else
    {
        // Status text from the document status bar items; the reader's position covers a single-page book.
        QStringList Parts;
        if (const auto Caption = caption_ ? caption_() : QString(); !Caption.isEmpty())
            Parts << Caption;
        // The window's own bar lives in its status row (hidden while full screen; its fields stay current).
        auto *Row = workspace_->findChild<QWidget *>("documentStatusRow");
        if (auto *Bar = Row && Parts.isEmpty() ? dynamic_cast<DocumentStatusBar *>(Row->findChild<QWidget *>("documentStatusBar")) : nullptr)
            for (const auto &Field : Bar->Fields())
                if (!Field.text_.isEmpty())
                    Parts << Field.text_;
        if (Parts.isEmpty() && Book)
            Parts << QString("%1 / %2").arg(S["page"].toInt() + 1).arg(S["pageCount"].toInt()) << S["pageName"].toString();
        if (Parts.isEmpty())
            if (auto *Status = workspace_->findChild<QLabel *>("documentStatus"))
                Parts << Status->text();
        bottom_->setText(Parts.join(QStringLiteral(" · ")));
        if (bottom_->text().isEmpty())
            bottom_->hide();
    }
    place();
}
void ImageFullscreen::syncTools(int Mode)
{
    // Reading tools are the document pane's shared actions, so text, checks, menus and visibility
    // follow the window toolbar. Without a pane (or an action) the tool is left out.
    static const QStringList ComicTools{"readingPageList", "readingSpreadButton", "readingDirectionButton",
                                        "imageUpscaleButton", "imageQualityButton", "readingWatermarkButton", "readingBookmarkButton"};
    static const QStringList WebtoonTools{"readingPageList", "readingGapButton", "imageUpscaleButton", "imageQualityButton",
                                          "readingWatermarkButton", "readingBookmarkButton"};
    static const QStringList ImageTools{"imageSlideshowButton", "imageUpscaleButton", "imageQualityButton"};
    QList<QAction *> Wanted;
    if (auto *Pane = bound_ ? bound_->parentWidget() : nullptr)
        for (const auto &Name : Mode < 0 ? ImageTools : Mode == ImageReadingView::Webtoon ? WebtoonTools : ComicTools)
        {
            auto &Found = shared_[Name];
            if (!Found)
                Found = Pane->findChild<QAction *>(Name);
            if (Found && Found->isVisible())
                Wanted << Found.data();
        }
    QList<QAction *> Current;
    for (const auto &Action : toolActions_)
        Current << Action.data();
    if (Wanted == Current)
        return;
    // Rebuilt from a deferred refresh, so a button is never deleted inside its own click.
    for (const auto &Old : std::exchange(toolButtons_, {}))
        if (Old)
        {
            Old->hide();
            Old->deleteLater();
        }
    toolActions_.clear();
    for (auto *Action : Wanted)
    {
        const auto Name = Action->objectName();
        auto *Tool = new OverlayButton(top_, Name != "readingPageList" && Name != "readingBookmarkButton");
        Tool->setFont(top_->font());
        // 책의 쪽 목록은 아래 탐색 막대와 같은 격자 그림이다.
        Tool->Bind(Action, Name == "readingPageList" ? ImageReadingNavigator::OverlayIcon("pages") : QIcon());
        tools_->addWidget(Tool);
        // Visibility is not part of the button state; a hidden action leaves the capsule on the next refresh.
        connect(Action, &QAction::changed, Tool, [this] { schedule(); });
        toolButtons_ << Tool;
        toolActions_ << Action;
    }
}
void ImageFullscreen::syncSurfaceTools(const QList<Tool> &Tools)
{
    QStringList Names;
    for (const auto &Item : Tools)
        Names << (Item.separator_ ? QStringLiteral("-") : Item.icon_ + '|' + Item.text_ + '|' + QString::number(quintptr(Item.menu_)));
    if (Names != surfaceTools_)
    {
        surfaceTools_ = Names;
        toolActions_.clear();
        for (const auto &Old : std::exchange(toolButtons_, {}))
            if (Old)
            {
                Old->hide();
                Old->deleteLater();
            }
        for (const auto &Old : std::exchange(dividers_, {}))
            if (Old)
            {
                Old->hide();
                Old->deleteLater();
            }
        for (const auto &Item : Tools)
        {
            if (Item.separator_)
            {
                auto *Line = Separator(top_);
                tools_->addWidget(Line);
                Line->show();
                dividers_ << Line;
                // The buttons keep the index of their tool.
                toolButtons_ << nullptr;
                continue;
            }
            // The navigator's own glyphs win, so both capsules draw the same page and zoom icons.
            const auto Glyph = Item.icon_.isEmpty() ? QIcon() : ImageReadingNavigator::OverlayIcon(Item.icon_);
            auto *Action = new QAction(Item.icon_.isEmpty() || !Glyph.isNull() ? Glyph : ToolbarIcons::iconByName(Item.icon_), Item.text_, nullptr);
            Action->setCheckable(Item.checked_.has_value());
            Action->setToolTip(Item.text_);
            if (Item.menu_) Action->setMenu(Item.menu_);
            else connect(Action, &QAction::triggered, this, [this, Run = Item.run_] { Run(); schedule(); });
            auto *Button = new OverlayButton(top_, Item.labelled_);
            Action->setParent(Button);
            Button->setFont(top_->font());
            Button->Bind(Action);
            tools_->addWidget(Button);
            toolButtons_ << Button;
        }
    }
    for (int Index = 0; Index < Tools.size(); ++Index)
        if (Tools[Index].checked_ && toolButtons_[Index])
            toolButtons_[Index]->defaultAction()->setChecked(*Tools[Index].checked_);
}
void ImageFullscreen::place()
{
    // 이름이 방금 바뀌었으면 안쪽 배치부터 다시 재야 글자가 잘리지 않는다.
    name_->layout()->activate();
    const auto Hint = top_->sizeHint();
    const int Width = qMin(Hint.width(), qMax(0, workspace_->width() - 16));
    // Centred; the glass sits GlassTop px below the screen edge inside the shadow margin.
    const QPoint At((workspace_->width() - Width) / 2, GlassTop - Margin);
    top_->setGeometry(QRect(floating_ ? workspace_->mapToGlobal(At) : At, QSize(Width, Hint.height())));
    const auto Notice = hint_->sizeHint();
    hint_->setGeometry((workspace_->width() - Notice.width()) / 2, GlassTop + Hint.height() - 2 * Margin + 18, Notice.width(), Notice.height());
    const int Status = qMax(32, bottom_->sizeHint().height() + 8);
    bottom_->setGeometry(0, workspace_->height() - Status, workspace_->width(), Status);
}
void ImageFullscreen::reveal(bool Top, bool Bottom)
{
    if (!active_)
        return;
    workspace_->unsetCursor();
    refresh();
    if (Top || pinTop_)
    {
        top_->show();
        top_->raise();
    }
    if (Bottom || pinBottom_)
    {
        if (navigated())
        {
            if (auto *Navigator = navigator())
                Navigator->Reveal();
        }
        else if (!bottom_->text().isEmpty())
        {
            bottom_->show();
            bottom_->raise();
        }
    }
    idle_.start();
}
void ImageFullscreen::timeout()
{
    if (!active_ || !foreground())
        return;
    auto *Focus = QApplication::focusWidget();
    auto *Hover = QApplication::widgetAt(QCursor::pos());
    auto *Navigator = navigator();
    if (Navigator && Navigator->isVisible() &&
        ((Focus && (Focus == Navigator || Navigator->isAncestorOf(Focus))) ||
         (Hover && (Hover == Navigator || Navigator->isAncestorOf(Hover)))))
    {
        workspace_->unsetCursor();
        idle_.start();
        return;
    }
    if ((reader() && reader()->ReviewingWatermark()) || QApplication::activePopupWidget() || QApplication::activeModalWidget() ||
        QApplication::mouseButtons() != Qt::NoButton || (Focus && (Focus == top_ || top_->isAncestorOf(Focus))) ||
        (Hover && (Hover == top_ || top_->isAncestorOf(Hover) || Hover == bottom_)))
    {
        idle_.start();
        return;
    }
    edgeSide_ = 0;
    if (!pinTop_)
        top_->hide();
    if (!pinBottom_)
        bottom_->hide();
    // The capsule and the navigator leave together; the navigator keeps itself while pinned or in use.
    if (Navigator && Navigator->isVisible())
        Navigator->HideIdle();
    if (hideCursor_)
        workspace_->setCursor(Qt::BlankCursor);
}
QToolButton *ImageFullscreen::firstButton() const
{
    QList<QToolButton *> Order{previous_, next_};
    for (const auto &Tool : toolButtons_)
        if (Tool)
            Order << Tool.data();
    Order << more_ << exit_;
    for (auto *Candidate : Order)
        if (!Candidate->isHidden())
            return Candidate;
    return exit_;
}
bool ImageFullscreen::eventFilter(QObject *Object, QEvent *Event)
{
    auto *Widget = qobject_cast<QWidget *>(Object);
    if (!active_ || !Widget || (Widget != workspace_ && !workspace_->isAncestorOf(Widget)))
        return false;
    if (Widget->window()->objectName()==QStringLiteral("watermarkReview")) return false;
    if (Event->type() == QEvent::ShortcutOverride)
    {
        auto *Key = static_cast<QKeyEvent *>(Event);
        // 글 편집기의 자동 완성·찾기 막대처럼 문서가 먼저 쓰는 Esc 는 문서에 맡긴다. 남은 것은 뷰어의 닫기 키가 받는다.
        if (Key->key() == Qt::Key_Escape && !(hosted_ && surface()) && !QApplication::activePopupWidget() && !QApplication::activeModalWidget())
        {
            Event->accept();
            return true;
        }
    }
    if (Event->type() == QEvent::KeyPress)
    {
        auto *Key = static_cast<QKeyEvent *>(Event);
        auto *Reader = reader();
        auto *Navigator = Reader ? Reader->findChild<ImageReadingNavigator *>() : nullptr;
        // Escape first returns keyboard focus from the navigator to the page.
        if (Key->key() == Qt::Key_Escape && Navigator && Navigator->isAncestorOf(Widget))
            return false;
        if (hosted_ && surface()) return false;
        if (Key->key() == Qt::Key_Escape && !Key->isAutoRepeat() && !QApplication::activePopupWidget() &&
            !QApplication::activeModalWidget())
        {
            Leave();
            return true;
        }
        if (imageControls_ && (Key->key() == hc::defaults::edit::AuxiliaryShortcut("image.focusNavigator").key() || Key->key() == Qt::Key_Tab))
        {
            if (Key->key() == hc::defaults::edit::AuxiliaryShortcut("image.focusNavigator").key())
                if (Reader && Reader->isVisible() && Navigator && Reader->State()["mode"].toInt() != ImageReadingView::Single)
                {
                    Navigator->FocusControls();
                    return true;
                }
            reveal(true, true);
            if (Key->key() == hc::defaults::edit::AuxiliaryShortcut("image.focusNavigator").key())
            {
                firstButton()->setFocus();
                return true;
            }
        }
    }
    if (!imageControls_) return false;
    if (Event->type() == QEvent::MouseMove)
    {
        moved(workspace_->mapFromGlobal(static_cast<QMouseEvent *>(Event)->globalPosition().toPoint()));
    }
    if (Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::Wheel)
    {
        workspace_->unsetCursor();
        idle_.start(2000);
    }
    if (Widget == workspace_)
    {
        // Child controls can hide during layout and while their own idle timer expires.
        if (Event->type() == QEvent::WindowDeactivate || Event->type() == QEvent::Hide)
        {
            workspace_->unsetCursor();
            idle_.stop();
            edge_.stop();
            edgeSide_ = 0;
        }
        if (Event->type() == QEvent::WindowActivate)
            reveal(true, true);
        if (Event->type() == QEvent::Resize)
            place();
    }
    return false;
}
void ImageFullscreen::moved(const QPoint &P)
{
    workspace_->unsetCursor();
    const int Side = P.y() < 12 ? 1 : P.y() > workspace_->height() - 12 ? 2 : 0;
    if (Side != edgeSide_)
    {
        edge_.stop();
        edgeSide_ = Side;
        if (Side)
            edge_.start();
        else
        {
            idle_.setInterval(500);
            idle_.start();
        }
    }
    else if (!Side)
    {
        idle_.setInterval(2000);
        idle_.start();
    }
}
QJsonObject ImageFullscreen::State() const
{
    QJsonArray Tools;
    for (const auto &Action : toolActions_)
        if (Action)
            Tools.append(Action->objectName());
    auto *Navigator = navigator();
    return {{"active", active_},
            {"hosted", hosted_},
            {"surfaceTools", QJsonArray::fromStringList(surfaceTools_)},
            {"toolbar", top_->isVisible()},
            {"status", bottom_->isVisible()},
            {"navigator", Navigator && Navigator->isVisible()},
            {"tools", Tools},
            {"cursorHidden", workspace_->cursor().shape() == Qt::BlankCursor}};
}
} // namespace hc::document
