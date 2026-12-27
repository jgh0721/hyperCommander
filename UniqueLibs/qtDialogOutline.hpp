#pragma once

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일들( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QEvent>
#include <QPainter>
#include <QGuiApplication>
#include <qt_windows.h>
#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")

namespace hc::ui {

inline QColor DialogOutlineColor(const QDialog* Dialog)
{
    return fm::style::themeColorsFor(Dialog)[Dialog->isActiveWindow() ? fm::style::Token::Focus : fm::style::Token::Fg2];
}

inline bool ApplyRoundedWindowBorder(HWND Handle, const QColor& Color)
{
    const COLORREF Line = RGB(Color.red(), Color.green(), Color.blue());
    const DWM_WINDOW_CORNER_PREFERENCE Corner = DWMWCP_ROUND;
    return SUCCEEDED(DwmSetWindowAttribute(Handle, DWMWA_WINDOW_CORNER_PREFERENCE, &Corner, sizeof(Corner)))
        && SUCCEEDED(DwmSetWindowAttribute(Handle, DWMWA_BORDER_COLOR, &Line, sizeof(Line)));
}

namespace detail {
/// Windows 제목 표시줄이 있으면 기존 DWM 테두리의 색만 바꾼다.
/// 지원하지 않는 Windows에서는 시스템 기본 테두리를 유지한다.
class NativeDialogBorder final : public QObject
{
public:
    explicit NativeDialogBorder(QDialog* Dialog) : QObject(Dialog), dialog_(Dialog)
    {
        Dialog->installEventFilter(this);
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { refresh(); });
        refresh();
    }
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override
    {
        if (Event->type() == QEvent::Show || Event->type() == QEvent::ActivationChange || Event->type() == QEvent::WinIdChange)
            refresh();
        return QObject::eventFilter(Object, Event);
    }
private:
    void refresh()
    {
        const auto Handle = reinterpret_cast<HWND>(dialog_->internalWinId());
        if (!Handle || dialog_->windowFlags().testFlag(Qt::FramelessWindowHint)) return;
        const auto Color = DialogOutlineColor(dialog_);
        const COLORREF Border = RGB(Color.red(), Color.green(), Color.blue());
        DwmSetWindowAttribute(Handle, DWMWA_BORDER_COLOR, &Border, sizeof(Border));
    }
    QDialog* dialog_;
};

class DialogOutline final : public QWidget
{
public:
    explicit DialogOutline(QDialog* Dialog, bool Rounded) : QWidget(Dialog), dialog_(Dialog), rounded_(Rounded)
    {
        setObjectName("hc.dialog.outline"); setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground); setFocusPolicy(Qt::NoFocus);
        Dialog->installEventFilter(this); setGeometry(Dialog->rect());
        refreshBorder();
        if (Dialog->isVisible()) show();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] {
            if (rounded_) refreshBorder();
            update();
        });
    }
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override
    {
        // 공통 제목 표시줄도 활성 창이 바뀔 때 DWM 테두리색을 설정한다.
        if (Event->type() == QEvent::WinIdChange || Event->type() == QEvent::Show
            || (rounded_ && Event->type() == QEvent::ActivationChange)) refreshBorder();
        if (Event->type() == QEvent::Resize || Event->type() == QEvent::Show) {
            setGeometry(dialog_->rect());
            raise();
        }
        if (Event->type() == QEvent::WindowActivate || Event->type() == QEvent::WindowDeactivate || Event->type() == QEvent::PaletteChange) update();
        return QWidget::eventFilter(Object, Event);
    }
    void paintEvent(QPaintEvent*) override
    {
        if (rounded_) {
            // 가상 컴퓨터처럼 모서리를 둥글리지 않는 환경은 테두리색을 받아들이고도 그리지 않는다. 둥글릴 때는 같은 자리에 겹친다.
            QPainter Painter(this);
            Painter.setPen(QPen(fm::style::themeColorsFor(dialog_)[fm::style::Token::Line], 1));
            Painter.drawRect(rect().adjusted(0, 0, -1, -1));
            return;
        }
        const auto Color = DialogOutlineColor(dialog_);
        QPainter Painter(this); Painter.setPen(QPen(Color, 2)); Painter.setBrush(Qt::NoBrush);
        Painter.drawRect(QRectF(rect()).adjusted(1, 1, -1, -1));
    }
private:
    void refreshBorder()
    {
        const auto Handle = reinterpret_cast<HWND>(dialog_->internalWinId());
        if (!Handle) return;
        if (rounded_) {
            if (QGuiApplication::platformName() != "windows") return;
            const auto Color = fm::style::themeColorsFor(dialog_)[fm::style::Token::Line];
            if (ApplyRoundedWindowBorder(Handle, Color)) return;
        }
        const COLORREF Border = DWMWA_COLOR_NONE;
        DwmSetWindowAttribute(Handle, DWMWA_BORDER_COLOR, &Border, sizeof(Border));
    }
    QDialog* dialog_;
    bool rounded_;
};

}

inline void InstallDialogOutline(QDialog* Dialog, bool Rounded = false)
{
    if (!Dialog->isWindow() || Dialog->windowType() != Qt::Dialog) return;
    if (!Dialog->windowFlags().testFlag(Qt::FramelessWindowHint)) {
        new detail::NativeDialogBorder(Dialog);
        return;
    }
    const int Width = Rounded ? 1 : 2;
    Dialog->setContentsMargins(Width, Width, Width, Width);
    new detail::DialogOutline(Dialog, Rounded);
}

}
