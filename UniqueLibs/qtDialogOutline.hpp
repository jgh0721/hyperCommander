#pragma once

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일들( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QEvent>
#include <QPainter>
#include <qt_windows.h>
#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")

namespace hc::ui {

inline QColor DialogOutlineColor(const QDialog* Dialog)
{
    return fm::style::themeColorsFor(Dialog)[Dialog->isActiveWindow() ? fm::style::Token::Focus : fm::style::Token::Fg2];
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
    explicit DialogOutline(QDialog* Dialog) : QWidget(Dialog), dialog_(Dialog)
    {
        setObjectName("hc.dialog.outline"); setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground); setFocusPolicy(Qt::NoFocus);
        Dialog->installEventFilter(this); setGeometry(Dialog->rect());
        suppressSystemBorder();
        if (Dialog->isVisible()) show();
        QObject::connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
    }
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override
    {
        if (Event->type() == QEvent::WinIdChange || Event->type() == QEvent::Show) suppressSystemBorder();
        if (Event->type() == QEvent::Resize || Event->type() == QEvent::Show) { setGeometry(dialog_->rect()); raise(); }
        if (Event->type() == QEvent::WindowActivate || Event->type() == QEvent::WindowDeactivate || Event->type() == QEvent::PaletteChange) update();
        return QWidget::eventFilter(Object, Event);
    }
    void paintEvent(QPaintEvent*) override
    {
        const auto Color = DialogOutlineColor(dialog_);
        QPainter Painter(this); Painter.setPen(QPen(Color, 2)); Painter.setBrush(Qt::NoBrush);
        Painter.drawRect(QRectF(rect()).adjusted(1, 1, -1, -1));
    }
private:
    void suppressSystemBorder()
    {
        // WindowChrome은 Snap과 그림자를 위해 네이티브 프레임을 다시 붙인다.
        if (const auto Handle = reinterpret_cast<HWND>(dialog_->internalWinId())) {
            const COLORREF Border = DWMWA_COLOR_NONE;
            DwmSetWindowAttribute(Handle, DWMWA_BORDER_COLOR, &Border, sizeof(Border));
        }
    }
    QDialog* dialog_;
};

}

inline void InstallDialogOutline(QDialog* Dialog)
{
    if (!Dialog->isWindow() || Dialog->windowType() != Qt::Dialog) return;
    if (!Dialog->windowFlags().testFlag(Qt::FramelessWindowHint)) {
        new detail::NativeDialogBorder(Dialog);
        return;
    }
    Dialog->setContentsMargins(2, 2, 2, 2);
    new detail::DialogOutline(Dialog);
}

}
