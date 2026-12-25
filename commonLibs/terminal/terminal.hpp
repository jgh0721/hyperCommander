#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QByteArray>
#include <QPoint>
#include <QSize>
#include <QString>
#include <QVector>
#include <functional>
#include <memory>

namespace hc::terminal
{
struct Color
{
    int index = -1; // -1 default, -2 RGB
    quint32 rgb = 0;
    bool operator==(const Color&) const = default;
};

struct Cell
{
    QString text;
    Color foreground, background;
    int width = 1;
    bool bold = false, italic = false, faint = false, underline = false;
    bool inverse = false, invisible = false, strike = false, link = false, selected = false;
    bool operator==(const Cell&) const = default;
};

struct Cursor
{
    enum Shape { Bar, Block, Underline, Hollow };
    QPoint position;
    Shape shape = Block;
    bool visible = false, blinking = false;
    bool operator==(const Cursor&) const = default;
};

enum class MouseAction { Press, Release, Motion };
enum class Button { None, Left, Right, Middle, WheelUp, WheelDown };

// One owner thread. No callbacks may re-enter the terminal during Feed.
class Terminal final
{
public:
    explicit Terminal(QSize Grid = {80, 28}, int HistoryLimit = 10000, unsigned CodePage = 65001);
    ~Terminal();

    bool Resize(QSize Grid, QSize CellPixels = {8, 16});
    void Feed(QByteArrayView Bytes);
    QByteArray TakeReplies();
    QVector<int> Refresh();
    QSize Grid() const;
    const QVector<Cell>& Row(int Y) const;
    Cursor Caret() const;
    bool Alternate() const;
    int History() const;
    void Scroll(int Lines);
    void Bottom();
    void Clear();
    bool Select(QPoint First, QPoint Last);
    int ViewportTop() const;
    bool SelectRows(QPoint First, QPoint Last);
    void ClearSelection();
    QString Copy() const;
    bool Find(const QString& Needle, bool Previous = false);
    bool MouseTracking() const;
    QByteArray Mouse(MouseAction Action, Button Which, QPoint Pixel, Qt::KeyboardModifiers Mods = {});
    QByteArray Key(int QtKey, Qt::KeyboardModifiers Mods = {}, QString Text = {}, bool Release = false, bool Repeat = false);
    QByteArray Encode(const QString& Text) const;
    static bool NeedsConfirmation(const QString& Text);
    QByteArray Paste(const QString& Text) const;

    std::function<bool(const QString&)> clipboardWrite;
    std::function<void(const QString&)> titleChanged;
    std::function<void()> bell;

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
