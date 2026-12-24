#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/document/documentWebProcess.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractNativeEventFilter>
#include <QWidget>
#include <qt_windows.h>

// 호스트는 이 창을 자기 스레드에서 직접 크기 조절하지 않고 메시지를 보낸다. 두 GUI 스레드가 입력 큐를
// 함께 쓰므로, 동기 크기 조절은 여기서 페이지를 그리는 동안 편집기 입력을 멈춘다.
class SurfaceResize final : public QAbstractNativeEventFilter
{
public:
    explicit SurfaceResize( QWidget& Window )
        : window_( Window ), message_( RegisterWindowMessageW( hc::document::WebSurfaceResizeMessage ) )
    {
    }
    bool nativeEventFilter( const QByteArray& Type, void* Message, qintptr* ) override
    {
        const auto* Msg = static_cast< const MSG* >( Message );
        if( Type != "windows_generic_MSG" || !message_ || Msg->message != message_ ) return false;
        const auto Window = reinterpret_cast< HWND >( window_.winId() );
        if( Msg->hwnd != Window ) return false;
        RECT Parent{}, Own{};
        const auto Host = GetParent( Window );
        if( Host && GetClientRect( Host, &Parent ) && GetClientRect( Window, &Own )
            && ( Own.right != Parent.right || Own.bottom != Parent.bottom ) )
            SetWindowPos( Window, nullptr, 0, 0, Parent.right, Parent.bottom, SWP_NOACTIVATE | SWP_NOZORDER );
        return true;
    }

private:
    QWidget& window_;
    UINT     message_ = 0;
};
