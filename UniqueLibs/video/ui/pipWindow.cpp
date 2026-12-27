#include "stdafx.h"
#include "pipWindow.hpp"

/// 모듈
#include "videoControls.hpp"
#include "videoSurface.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/menuIcons.hpp"
#include "UniqueLibs/qtDialogOutline.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Menu.h>
#include <fmstyle/StylePaint.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>
#include <windows.h>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    class CornerGuide final : public QWidget
    {
      public:
        // Keep guides unowned (owned windows would stack above the video).
        // ToolTip is a passive surface even on platforms that activate Tool
        // windows despite WA_ShowWithoutActivating.
        explicit CornerGuide(int Corner)
            : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                                  Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus |
                                  Qt::NoDropShadowWindowHint),
              corner_(Corner)
        {
            setObjectName("video.pip.guide");
            BindVideoFont(this, 14);
            setAttribute(Qt::WA_ShowWithoutActivating);
            setAttribute(Qt::WA_TranslucentBackground);
        }
        bool selected_ = false;
        void paintEvent(QPaintEvent *) override
        {
            QPainter P(this);
            P.setRenderHint(QPainter::Antialiasing);
            P.setPen(QPen(selected_ ? QColor("#6F9BE6") : QColor(255, 255, 255, 128), 2, Qt::DashLine));
            P.setBrush(selected_ ? QColor(47, 99, 189, 71) : QColor(15, 15, 13, 46));
            P.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 8, 8);
            if (selected_)
                return;
            auto Text = QStringList{tr("왼쪽 위"), tr("오른쪽 위"), tr("왼쪽 아래"), tr("오른쪽 아래")}[corner_];
            int W = fontMetrics().horizontalAdvance(Text) + 16;
            QRect R(corner_ % 2 ? width() - W - 18 : 18, corner_ > 1 ? height() - 44 : 18, W, 26);
            P.setPen(Qt::NoPen);
            P.setBrush(QColor(15, 15, 13, 184));
            P.drawRoundedRect(R, 4, 4);
            P.setPen(Qt::white);
            P.drawText(R, Qt::AlignCenter, Text);
        }

      private:
        int corner_;
    };
    QRect PipWindow::CornerRect(QRect Area, QSize Size, int Corner)
    {
        Area.adjust(16, 16, -16, -16);
        return QRect(QPoint(Corner % 2 ? Area.right() - Size.width() + 1 : Area.left(),
                            Corner >= 2 ? Area.bottom() - Size.height() + 1 : Area.top()),
                     Size);
    }
    double PipWindow::aspect() const
    {
        if (!session_)
            return 16. / 9;
        auto &M = session_->Info();
        auto &S = session_->Snapshot();
        double Ratio = M.aspect_ > 0          ? M.aspect_
                       : M.size_.height() > 0 ? double(M.size_.width()) / M.size_.height()
                                              : 16. / 9;
        if (S.aspect_ == Aspect::Ratio16x9)
            Ratio = 16. / 9;
        if (S.aspect_ == Aspect::Ratio4x3)
            Ratio = 4. / 3;
        if (S.aspect_ == Aspect::Ratio21x9)
            Ratio = 21. / 9;
        if ((M.rotation_ + S.rotation_) % 180)
            Ratio = 1. / Ratio;
        return qBound(.25, Ratio, 4.);
    }
    QSize PipWindow::scaled(int Width, QRect Area) const
    {
        double Ratio = aspect();
        int Min = qMax(240, qCeil(135 * Ratio)), Max = qMin(Area.width(), qFloor(Area.height() * Ratio));
        Width = qBound(Min, Width, qMax(Min, Max));
        return {Width, qRound(Width / Ratio)};
    }
    PipWindow::PipWindow(IVideoSession *Session, bool OwnerAlive, QString Title, QJsonObject Settings)
        : VideoPlayerWidget(Session, Mode::Pip)
    {
        setObjectName("video.pipWindow");
        settled_.setSingleShot(true);
        connect(&settled_, &QTimer::timeout, this, [this] {
            if (pressed_ || !isVisible() || isMinimized())
                return;
            if (auto S = QGuiApplication::screenAt(geometry().center()))
                emit GeometrySettled(geometry(), S->name());
        });
        setAttribute(Qt::WA_ShowWithoutActivating);
        SetSettings(Settings);
        SetTitle(Title);
        SetOwnerAlive(OwnerAlive);
        setMinimumSize(240, 135);
        auto Size = Settings["pipSize"].toString();
        auto Area = screen()->availableGeometry();
        int Corner =
            QStringList{"topLeft", "topRight", "bottomLeft", "bottomRight"}.indexOf(Settings["pipCorner"].toString());
        setGeometry(CornerRect(Area,
                               scaled(Size == "small"   ? 320
                                      : Size == "large" ? 640
                                                        : 480,
                                      Area),
                               Corner < 0 ? 3 : Corner));
        for (auto S : QGuiApplication::screens())
            watchScreen(S);
        connect(qApp, &QGuiApplication::screenAdded, this, &PipWindow::watchScreen);
        connect(qApp, &QGuiApplication::screenRemoved, this,
                [this] { QTimer::singleShot(0, this, &PipWindow::keepVisible); });
        connect(Session, &IVideoSession::InfoChanged, this, &PipWindow::keepVisible);
        connect(Session, &IVideoSession::SnapshotChanged, this, [this] {
            if (!dragging_ && qAbs(height() - width() / aspect()) > 1)
                keepVisible();
        });
    }
    void PipWindow::SetTitle(QString Title)
    {
        setWindowTitle(Title.isEmpty() ? tr("PIP 창") : Title);
        SetMedia(Title, true);
    }
    void PipWindow::RestoreGeometry(QRect Geometry, QString ScreenName)
    {
        for (auto S : QGuiApplication::screens())
        {
            if (S->name() != ScreenName)
                continue;
            auto Area = S->availableGeometry();
            if (!Geometry.isValid() || !Area.contains(Geometry))
                return;
            auto Size = scaled(Geometry.width(), Area);
            Geometry.setSize(Size);
            if (Geometry.bottom() > Area.bottom())
                Geometry.moveBottom(Area.bottom());
            if (Geometry.right() > Area.right())
                Geometry.moveRight(Area.right());
            setGeometry(Geometry);
            return;
        }
        // A disconnected screen leaves the initial corner and size intact.
    }
    void PipWindow::SetSettings(const QJsonObject &Settings)
    {
        VideoPlayerWidget::SetSettings(Settings);
        snap_ = Settings["pipSnap"].toBool(true);
        bool Visible = isVisible();
        setWindowFlag(Qt::WindowStaysOnTopHint, Settings["pipTopmost"].toBool(true));
        if (Visible && !isVisible())
            show();
        syncOverlayStack();
        VideoKeys Keys;
        const auto Table = Settings["keys"].toObject();
        for (auto It = Table.begin(); It != Table.end(); ++It)
            if (It.value().isString())
                Keys.insert(It.key(), QKeySequence::fromString(It.value().toString(), QKeySequence::PortableText));
        SetKeys(Keys);
    }
    void PipWindow::SetOwnerAlive(bool Alive)
    {
        ownerAlive_ = Alive;
        auto B = buttons_["pip"];
        B->iconKey_ = Alive ? "return" : "view";
        B->SetLabel(Alive ? tr("원래 자리로") : tr("뷰어로 열기"));
        B->update();
    }
    void PipWindow::watchScreen(QScreen *S)
    {
        connect(S, &QScreen::availableGeometryChanged, this, &PipWindow::keepVisible);
        connect(S, &QScreen::geometryChanged, this, &PipWindow::keepVisible);
        connect(S, &QScreen::logicalDotsPerInchChanged, this, &PipWindow::keepVisible);
    }
    void PipWindow::keepVisible()
    {
        auto S = QGuiApplication::screenAt(geometry().center());
        if (!S)
            S = QGuiApplication::primaryScreen();
        if (!S)
            return;
        auto Area = S->availableGeometry();
        auto Size = scaled(width(), Area);
        auto X = qBound(Area.left(), x(), qMax(Area.left(), Area.right() - Size.width() + 1));
        auto Y = qBound(Area.top(), y(), qMax(Area.top(), Area.bottom() - Size.height() + 1));
        setGeometry(QRect(QPoint(X, Y), Size));
        placeOverlay();
    }
    QMenu *PipWindow::CreatePipMenu()
    {
        auto M = CreateVideoMenu(this, 288);
        M->setAccessibleName(tr("PIP 창"));
        M->setItemHeight(32);
        for (int W : {320, 480, 640})
        {
            auto Size = scaled(W, screen()->availableGeometry());
            auto Label = W == 320 ? tr("작게") : W == 480 ? tr("보통") : tr("크게");
            auto A = M->addAction(Label + QString("\t%1 × %2").arg(Size.width()).arg(Size.height()));
            A->setCheckable(true);
            A->setChecked(width() == Size.width());
            connect(A, &QAction::triggered, this, [this, Size] {
                resize(Size);
                keepVisible();
            });
        }
        M->addSeparator();
        auto Top = M->addAction(tr("항상 위"));
        Top->setCheckable(true);
        Top->setChecked(windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        connect(Top, &QAction::triggered, this, [this](bool On) {
            setWindowFlag(Qt::WindowStaysOnTopHint, On);
            show();
            syncOverlayStack();
        });
        auto Snap = M->addAction(tr("모서리에 붙이기"));
        Snap->setCheckable(true);
        Snap->setChecked(snap_);
        connect(Snap, &QAction::triggered, this, [this](bool On) { snap_ = On; });
        M->addSeparator();
        auto Sub = M->addMenu(CreateMenu(Menu::Subtitle, M));
        Sub->setText(tr("자막") + "\t" + VideoTrackLabels(session_->Info(), session_->Snapshot()).second);
        SetVideoIcon(Sub, "subtitle");
        auto Return = M->addAction(buttons_["pip"]->accessibleName() + "\t" + keys_["hc.video.pip"].toString());
        SetVideoIcon(Return, ownerAlive_ ? "return" : "view");
        connect(Return, &QAction::triggered, this, [this] { Execute("hc.video.pip"); });
        auto Close = M->addAction(tr("PIP 닫기") + "\t" + keys_["hc.video.escape"].toString());
        SetVideoIcon(Close, "close");
        connect(Close, &QAction::triggered, this, &QWidget::close);
        return M;
    }
    Qt::Edges PipWindow::edges(QPoint Point) const
    {
        Qt::Edges Result;
        if (Point.x() < 7)
            Result |= Qt::LeftEdge;
        else if (Point.x() >= width() - 7)
            Result |= Qt::RightEdge;
        if (Point.y() < 7)
            Result |= Qt::TopEdge;
        else if (Point.y() >= height() - 7)
            Result |= Qt::BottomEdge;
        return Result;
    }
    PipWindow::~PipWindow()
    {
        qDeleteAll(guides_);
    }
    void PipWindow::showGuides(QScreen *S)
    {
        if (!S || !snap_)
            return;
        snapTarget_ = {};
        int Best = 65;
        if (guides_.isEmpty())
            for (int I = 0; I < 4; ++I)
                guides_ << new CornerGuide(I);
        for (int I = 0; I < 4; ++I)
        {
            auto G = guides_[I];
            auto R = CornerRect(S->availableGeometry(), size(), I);
            auto Delta = R.topLeft() - pos();
            int Distance = qMax(qAbs(Delta.x()), qAbs(Delta.y()));
            if (Distance < Best)
            {
                Best = Distance;
                snapTarget_ = R;
            }
            G->setGeometry(R);
        }
        for (auto G : guides_)
        {
            static_cast<CornerGuide *>(G)->selected_ = G->geometry() == snapTarget_;
            G->show();
            G->update();
        }
        if (QGuiApplication::platformName() == "windows" && !raisedForDrag_)
        {
            // Keep the overlay-free player ahead of all four guides without activating a tool.
            raisedForDrag_ = SetWindowPos(reinterpret_cast<HWND>(winId()), HWND_TOPMOST, 0, 0, 0, 0,
                                          SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
    }
    void PipWindow::hideGuides()
    {
        for (auto G : guides_)
            G->hide();
        snapTarget_ = {};
    }
    void PipWindow::endMove()
    {
        // releaseMouse() can synchronously send UngrabMouse.
        pressed_ = dragging_ = false;
        hideGuides();
        if (raisedForDrag_ && !windowFlags().testFlag(Qt::WindowStaysOnTopHint) && internalWinId())
            SetWindowPos(reinterpret_cast<HWND>(internalWinId()), HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        raisedForDrag_ = false;
        if (movingPip_)
        {
            if (mouseGrabber() == surface_)
                surface_->releaseMouse();
            surface_->unsetCursor();
            movingPip_ = false;
            if (isVisible())
                placeOverlay();
        }
        syncOverlayStack();
    }
    void PipWindow::hideEvent(QHideEvent *E)
    {
        settled_.stop();
        endMove();
        VideoPlayerWidget::hideEvent(E);
    }
    void PipWindow::moveEvent(QMoveEvent *E)
    {
        VideoPlayerWidget::moveEvent(E);
        if (!pressed_)
            settled_.start(150);
    }
    void PipWindow::resizeEvent(QResizeEvent *E)
    {
        VideoPlayerWidget::resizeEvent(E);
        if (!pressed_)
            settled_.start(150);
        if (regionFallback_)
            updateRegion();
    }
    bool PipWindow::event(QEvent *E)
    {
        const bool Result = VideoPlayerWidget::event(E);
        if (E->type() == QEvent::Show || E->type() == QEvent::WinIdChange ||
            E->type() == QEvent::DevicePixelRatioChange || E->type() == QEvent::WindowStateChange)
        {
            updateOutline();
            syncOverlayStack();
        }
        return Result;
    }
    void PipWindow::syncOverlayStack()
    {
        if (QGuiApplication::platformName() != "windows" || !internalWinId() || !overlay()->internalWinId())
            return;
        const auto Player = reinterpret_cast<HWND>(internalWinId());
        const auto Layer = reinterpret_cast<HWND>(overlay()->internalWinId());
        // Windows can retain WS_EX_TOPMOST on the owned tool even after demoting its owner.
        constexpr UINT Flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        const auto Topmost = [](HWND Handle) { return (GetWindowLongPtrW(Handle, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; };
        const bool Top = Topmost(Player);
        if (Topmost(Layer) != Top)
            SetWindowPos(Layer, Top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, Flags);

        // Insert only the tool, leaving any window covering the player in front of both.
        auto Above = GetWindow(Player, GW_HWNDPREV);
        if (Above != Layer && IsWindowVisible(Player) && IsWindowVisible(Layer) && !IsIconic(Player))
        {
            if (!Top && Above && Topmost(Above))
                Above = HWND_TOP;
            SetWindowPos(Layer, Above, 0, 0, 0, 0, Flags);
        }
    }
    void PipWindow::updateOutline()
    {
        if (!internalWinId() || QGuiApplication::platformName() != "windows")
            return;
        const auto Handle = reinterpret_cast<HWND>(internalWinId());
        // A window region disables DWM rounding and its shadow. Do not infer
        // support from the rendered shape: Windows intentionally skips it in a VM.
        if (hc::ui::ApplyRoundedWindowBorder(Handle, QColor(96, 96, 92)))
        {
            if (std::exchange(regionFallback_, false))
                SetWindowRgn(Handle, nullptr, TRUE);
            const MARGINS Frame{1, 1, 1, 1};
            DwmExtendFrameIntoClientArea(Handle, &Frame);
            return;
        }
        regionFallback_ = true;
        updateRegion();
    }
    void PipWindow::updateRegion()
    {
        const auto Handle = reinterpret_cast<HWND>(internalWinId());
        RECT Area{};
        if (!Handle || !GetWindowRect(Handle, &Area) || IsIconic(Handle))
            return;
        // Win32 regions use physical pixels. The right and bottom bounds are exclusive.
        const int Diameter = qRound(2 * PipCornerRadius * devicePixelRatioF());
        auto Region = CreateRoundRectRgn(0, 0, Area.right - Area.left + 1, Area.bottom - Area.top + 1, Diameter, Diameter);
        if (Region && !SetWindowRgn(Handle, Region, TRUE))
            DeleteObject(Region); // On success the system owns the region.
    }
    bool PipWindow::eventFilter(QObject *O, QEvent *E)
    {
        const bool Bar = O->parent() == overlay() && O->objectName() == "video.bar";
        if ((O == overlay() && (E->type() == QEvent::Show || E->type() == QEvent::WinIdChange)) ||
            (Bar && E->type() == QEvent::Show))
            // Event filters run before Qt finishes showing or recreating the native tool.
            QMetaObject::invokeMethod(this, &PipWindow::syncOverlayStack, Qt::QueuedConnection);
        bool Canvas = O == surface_ || O == overlay() || O == this || Bar;
        if (pressed_ && !transferringGrab_)
        {
            const bool Lost = E->type() == QEvent::UngrabMouse &&
                              (Canvas || O == windowHandle() || O == surface_->windowHandle() ||
                               O == overlay()->windowHandle());
            const bool Inactive = E->type() == QEvent::ApplicationStateChange &&
                                  QGuiApplication::applicationState() != Qt::ApplicationActive;
            const auto Move = E->type() == QEvent::MouseMove ? static_cast<QMouseEvent *>(E) : nullptr;
            if (Lost || Inactive || (Move && !Move->buttons().testFlag(Qt::LeftButton)))
            {
                // A cancelled drag or resize stays exactly where it was, even inside a snap target.
                endMove();
                if (!Inactive && geometry().contains(Move ? Move->globalPosition().toPoint() : QCursor::pos()))
                    reveal();
                settled_.start(0);
            }
        }
        if (Canvas && isVisible())
        {
            auto Type = E->type();
            if (Type == QEvent::Leave)
            {
                QTimer::singleShot(0, this, [this] {
                    if (!geometry().contains(QCursor::pos()) && !pressed_ && !QApplication::activePopupWidget())
                    {
                        static_cast<VideoOverlay *>(overlay())->controls_ = false;
                        placeOverlay();
                    }
                });
            }
            if (Type == QEvent::MouseButtonPress || Type == QEvent::MouseMove || Type == QEvent::MouseButtonRelease)
            {
                auto M = static_cast<QMouseEvent *>(E);
                auto Point = M->globalPosition().toPoint();
                auto Edge = edges(mapFromGlobal(Point));
                if (Type == QEvent::MouseButtonPress)
                {
                    if (M->button() == Qt::RightButton)
                    {
                        auto Menu = CreatePipMenu();
                        Menu->setAttribute(Qt::WA_DeleteOnClose);
                        Menu->popup(Point);
                        return true;
                    }
                    if (M->button() == Qt::LeftButton)
                    {
                        pressed_ = true;
                        settled_.stop();
                        dragging_ = false;
                        origin_ = Point;
                        start_ = geometry();
                        edges_ = Edge;
                        activateWindow();
                        setFocus(Qt::MouseFocusReason);
                        return true;
                    }
                }
                else if (Type == QEvent::MouseMove)
                {
                    if (!pressed_)
                    {
                        auto Cursor = Edge == Qt::LeftEdge || Edge == Qt::RightEdge   ? Qt::SizeHorCursor
                                      : Edge == Qt::TopEdge || Edge == Qt::BottomEdge ? Qt::SizeVerCursor
                                      : !Edge                                         ? Qt::ArrowCursor
                                      : Edge == (Qt::LeftEdge | Qt::TopEdge) || Edge == (Qt::RightEdge | Qt::BottomEdge)
                                          ? Qt::SizeFDiagCursor
                                          : Qt::SizeBDiagCursor;
                        static_cast<QWidget *>(O)->setCursor(Cursor);
                    }
                    else
                    {
                        auto Delta = Point - origin_;
                        if (!dragging_ && Delta.manhattanLength() < QApplication::startDragDistance())
                            return true;
                        dragging_ = true;
                        auto S = QGuiApplication::screenAt(Point);
                        if (!S)
                            S = screen();
                        if (edges_)
                        {
                            int Dx = edges_.testFlag(Qt::LeftEdge) ? -Delta.x() : Delta.x(),
                                Dy = edges_.testFlag(Qt::TopEdge) ? -Delta.y() : Delta.y();
                            bool H = edges_ & (Qt::LeftEdge | Qt::RightEdge),
                                 V = edges_ & (Qt::TopEdge | Qt::BottomEdge);
                            int Target = H && (!V || qAbs(Dx) >= qAbs(Dy)) ? start_.width() + Dx
                                                                           : qRound((start_.height() + Dy) * aspect());
                            QRect R(start_.topLeft(), scaled(Target, S->availableGeometry()));
                            if (edges_.testFlag(Qt::LeftEdge))
                                R.moveRight(start_.right());
                            if (edges_.testFlag(Qt::TopEdge))
                                R.moveBottom(start_.bottom());
                            setGeometry(R);
                        }
                        else
                        {
                            if (!movingPip_)
                            {
                                movingPip_ = true;
                                surface_->setCursor(Qt::SizeAllCursor);
                                // The initial press can belong to the overlay that we are about to hide.
                                if (QGuiApplication::platformName() == "windows")
                                {
                                    QScopedValueRollback<bool> Transfer(transferringGrab_, true);
                                    surface_->grabMouse(Qt::SizeAllCursor);
                                }
                                static_cast<VideoOverlay *>(overlay())->controls_ = false;
                                placeOverlay();
                            }
                            move(start_.topLeft() + Delta);
                            showGuides(S);
                        }
                        return true;
                    }
                }
                else if (M->button() == Qt::LeftButton && pressed_)
                {
                    const auto Target = snapTarget_;
                    const bool Moved = movingPip_;
                    endMove();
                    if (!Target.isEmpty())
                        setGeometry(Target);
                    keepVisible();
                    if (Moved && geometry().contains(Point))
                        reveal();
                    settled_.start(0);
                    return true;
                }
            }
        }
        return VideoPlayerWidget::eventFilter(O, E);
    }
} // namespace hc::video
