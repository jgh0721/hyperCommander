#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicSession.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

class QGridLayout;
class QLabel;
namespace fm::ui { class Label; class Button; class ProgressBar; }

namespace hc::comic
{
    // One value: the editor, its name and its source.
    class ComicInput final : public QObject
    {
        Q_OBJECT
    public:
        ComicInput(ComicSession* Session, Key Id, QWidget* Parent);
        Key Id() const { return id_; }
        QWidget* Editor() const { return editor_; }
        // The widget which takes the keyboard focus inside of the editor.
        QWidget* FocusTarget() const;
        fm::ui::Label* Name() const { return name_; }
        fm::ui::Label* Source() const { return source_; }
        // Force also replaces a text the user is typing.
        void Refresh(bool Force = false);
        // Moves a text which waits for the end of the input into the session.
        void Commit();
    signals:
        // The text cannot be used, or can be used again.
        void validity(const QString& Message);
    private:
        void apply(const QString& Text);
        void addMenu(QWidget* Target);
        ComicSession* session_;
        Key id_;
        QWidget* editor_ = nullptr;
        fm::ui::Label *name_, *source_;
        QString placeholder_;
        bool filling_ = false;
    };

    // Rows: name, input, source (the popup). Cells: a grid with the name above the input (the panels).
    class ComicForm final : public QWidget
    {
        Q_OBJECT
    public:
        struct Cell { Key id_; int row_ = 0, column_ = 0, span_ = 1; };
        ComicForm(ComicSession* Session, QWidget* Parent = nullptr);
        void SetRows(const QList<Key>& Keys);
        // Cells of a four-column grid. Below Narrow pixels it becomes two columns.
        void SetCells(const QList<Cell>& Cells, int Narrow = 480);
        void Refresh(bool Force = false);
        void Commit();
        bool FocusKey(Key Id);
        void FocusFirst();
        ComicInput* InputFor(Key Id) const;
        const QList<ComicInput*>& Inputs() const { return inputs_; }
    signals:
        void validity(const QString& Message);
    protected:
        void resizeEvent(QResizeEvent* Event) override;
    private:
        ComicInput* add(Key Id);
        void clear();
        void placeCells(int Columns);
        ComicSession* session_;
        QGridLayout* grid_;
        QList<ComicInput*> inputs_;
        QList<Cell> cells_;
        QList<QWidget*> holders_;
        QLabel* before_ = nullptr;
        QStringList shown_;
        int columns_ = 0, narrow_ = 0;
    };

    // A framed message with buttons, in the place of the candidates.
    class ComicNotice final : public QWidget
    {
        Q_OBJECT
    public:
        explicit ComicNotice(QWidget* Parent = nullptr);
        enum class Kind { Info, Search, Warning, Link, Browser };
        void Present(Kind Look, const QString& Title, const QString& Text);
        fm::ui::Button* AddButton(const QString& Text, bool Primary, std::function<void()> Invoke);
        // Below zero hides the bar, above 1000 keeps it moving.
        void SetProgress(int Value);
        void Clear();
        QString Title() const;
    protected:
        void paintEvent(QPaintEvent* Event) override;
    private:
        QLabel* icon_;
        fm::ui::Label *title_, *text_;
        fm::ui::ProgressBar* progress_;
        QWidget* buttons_;
        Kind look_ = Kind::Info;
        void refreshIcon();
    };

    // "제목 별빛 서점의 고양이": a part of the name, not editable.
    QWidget* MakeChip(const QString& Text, QWidget* Parent);
}
