#include "stdafx.h"
#include "videoSurface.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    VideoSurface::VideoSurface(IVideoSession *Session, QWidget *Parent) : QWidget(Parent), session_(Session)
    {
        setObjectName("video.surface");
        setAccessibleName(tr("영상"));
        setMouseTracking(true);
        setAttribute(Qt::WA_OpaquePaintEvent);
        if (QGuiApplication::platformName() == "windows")
        {
            QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
            setAttribute(Qt::WA_NativeWindow);
        }
        connect(Session, &IVideoSession::SurfaceChanged, this, &VideoSurface::Refresh);
        connect(Session, &QObject::destroyed, this, &VideoSurface::Refresh);
    }
    VideoSurface::~VideoSurface()
    {
        target_.Detach();
    }
    void VideoSurface::SetActive(bool Active)
    {
        active_ = Active;
        Refresh();
    }
    void VideoSurface::Refresh()
    {
        bool Visible = session_ && active_ && isVisible() && !window()->isMinimized();
        auto Handle = Visible ? session_->CurrentSurface() : Surface();
        auto Id = internalWinId();
        if (Handle != attached_ || window_ != Id)
        {
            target_.Detach();
            attached_.reset();
            window_ = Id;
            if (Handle && Id && QGuiApplication::platformName() == "windows")
            {
                if (target_.Attach(reinterpret_cast<void *>(Id), Handle))
                    attached_ = Handle;
                else
                    emit AttachFailed();
            }
            update();
        }
        // A detached panel must never suspend a new owner (PIP or fullscreen).
        if (!session_ || !active_)
        {
            size_ = {0, 0};
            return;
        }
        auto Dpr = devicePixelRatioF();
        auto Pixels = Visible ? size() * Dpr : QSize(0, 0);
        if (Pixels != size_ || Dpr != dpr_)
        {
            size_ = Pixels;
            dpr_ = Dpr;
            session_->SetViewport(Pixels, Dpr);
        }
    }
    bool VideoSurface::event(QEvent *E)
    {
        if (E->type() == QEvent::PlatformSurface && static_cast<QPlatformSurfaceEvent *>(E)->surfaceEventType() ==
                                                        QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
        {
            target_.Detach();
            attached_.reset();
            window_ = 0;
        }
        bool Result = QWidget::event(E);
        switch (E->type())
        {
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::Resize:
        case QEvent::DevicePixelRatioChange:
        case QEvent::WinIdChange:
            Refresh();
            break;
        default:
            break;
        }
        return Result;
    }
    void VideoSurface::paintEvent(QPaintEvent *)
    {
        QPainter P(this);
        P.fillRect(rect(), QColor("#0F0F0D"));
    }
} // namespace hc::video
