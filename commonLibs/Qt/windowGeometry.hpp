#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QGuiApplication>
#include <QScreen>
#include <QWidget>

namespace hc::ui
{
    inline void SetWindowGeometryInWorkArea(QWidget& Window, QRect Client)
    {
        if (!Window.isWindow() || !Client.isValid()
            || Window.isMaximized() || Window.isFullScreen() || Window.isMinimized()) return;

        const auto* Screen = QGuiApplication::screenAt(Client.center());
        if (!Screen) Screen = Window.screen();
        if (!Screen) return;

        // On Windows Qt gets the per-monitor work area from rcWork, in the same logical coordinates as QWidget.
        const auto Available = Screen->availableGeometry();
        const auto Current = Window.geometry();
        const auto Frame = Window.frameGeometry();
        const QMargins Margins(Current.left() - Frame.left(), Current.top() - Frame.top(),
            Frame.right() - Current.right(), Frame.bottom() - Current.bottom());
        const auto Bounds = Available.marginsRemoved(Margins);
        if (!Bounds.isValid()) return;

        Client.setSize(Client.size().boundedTo(Bounds.size()).expandedTo(Window.minimumSize()).boundedTo(Window.maximumSize()));
        Client.moveLeft(qBound(Bounds.left(), Client.left(), qMax(Bounds.left(), Bounds.right() - Client.width() + 1)));
        Client.moveTop(qBound(Bounds.top(), Client.top(), qMax(Bounds.top(), Bounds.bottom() - Client.height() + 1)));
        if (Client != Current) Window.setGeometry(Client);
    }

    inline bool RestoreWindowGeometry(QWidget& Window, const QByteArray& Saved)
    {
        if (!Window.restoreGeometry(Saved)) return false;
        if (!Window.isMaximized() && !Window.isFullScreen() && !Window.isMinimized()) {
            // Hidden windows need their native frame before the frame margins can be measured.
            (void)Window.winId();
            SetWindowGeometryInWorkArea(Window, Window.geometry());
        }
        return true;
    }
}
