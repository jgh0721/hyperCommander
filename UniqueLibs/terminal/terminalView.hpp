#pragma once

/// 공통 라이브러리
#include <commonLibs/terminal/terminal.hpp>

/// 외부 라이브러리
#include <fmwidgets/InputIndicator.h>

/// 플랫폼/프레임워크 헤더파일
#include <QElapsedTimer>
#include <QQueue>
#include <QTextCharFormat>
#include <QTimer>
#include <QWidget>
#include <functional>

namespace fm::ui { class FindBox; }

namespace hc::terminal
{
class CTerminalView final : public QWidget, public fm::ui::InputIndicatorSurface
{
    Q_OBJECT

public:
    explicit CTerminalView(QWidget* Parent = nullptr, int HistoryLimit = 10000, unsigned CodePage = 65001);
    QSize Grid() const { return terminal_.Grid(); }
    QRectF CellRect(QPoint Cell) const;
    QPoint CellAt(QPointF Pixel) const;
    QString SelectedText() const { return terminal_.Copy(); }
    void SetTerminalFont(QFont Font);
    void SetConfirmMultiline(bool Confirm) { confirm_ = Confirm; }
    void SetClipboardPolicy(std::function<bool(const QString&)> Write);
    // 서버로 보내지 않고 창의 단축키로 넘길 키. true 를 돌려준 키는 창이 처리한다.
    void SetHostKeys(std::function<bool(const QKeySequence&)> Reserved) { hostKeys_ = std::move(Reserved); }
    QVariant inputMethodQuery(Qt::InputMethodQuery Query) const override;
    void setInputCaretColor(const QColor& Color) override;

public slots:
    // Queue output on the UI thread. BytesApplied reports consumed input, including control sequences.
    void Feed(QByteArray Bytes);
    void Copy();
    void Paste();
    void Find();
    void Clear();

signals:
    void BytesReady(QByteArray Bytes);
    void BytesApplied(qint64 Count);
    void GridChanged(QSize Size);
    void HistoryChanged(int Lines);
    void TitleChanged(QString Title);
    void Bell();
    void PanelRequested();
    void NextTabRequested();

protected:
    bool event(QEvent* Event) override;
    bool eventFilter(QObject* Watched, QEvent* Event) override;
    void inputMethodEvent(QInputMethodEvent* Event) override;
    void focusOutEvent(QFocusEvent* Event) override;
    void focusInEvent(QFocusEvent* Event) override;
    void resizeEvent(QResizeEvent* Event) override;
    void paintEvent(QPaintEvent* Event) override;
    void mousePressEvent(QMouseEvent* Event) override;
    void mouseDoubleClickEvent(QMouseEvent* Event) override;
    void mouseMoveEvent(QMouseEvent* Event) override;
    void mouseReleaseEvent(QMouseEvent* Event) override;
    void contextMenuEvent(QContextMenuEvent* Event) override;
    void wheelEvent(QWheelEvent* Event) override;

private:
    void extendSelection();
    void drain();
    void refresh();
    void resizeGrid();
    void send(const QByteArray& Bytes);
    void finishComposition();
    void handleKey(QKeyEvent* Event);
    void mouse(QMouseEvent* Event, MouseAction Action);
    QPoint mousePixel(QPointF Pixel) const;
    QRect lineRect(int Row) const;

    Terminal terminal_;
    QFont font_;
    QSizeF cell_;
    QTimer blink_, pump_, scroll_;
    QElapsedTimer doubleClick_;
    QPointF drag_, clicked_;
    QElapsedTimer frame_;
    QQueue<QByteArray> queue_;
    qsizetype offset_ = 0;
    int history_ = 0, wheel_ = 0;
    bool lit_ = true, dragging_ = false, confirm_ = true;
    QPoint anchor_;
    QString preedit_;
    QTextCharFormat composition_;
    QColor caret_;
    fm::ui::FindBox* find_ = nullptr;
    std::function<bool(const QKeySequence&)> hostKeys_;
};
}
