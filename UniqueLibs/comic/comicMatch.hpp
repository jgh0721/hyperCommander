#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicFinder.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QListView>
#include <QTableWidget>

class QComboBox;
class QHBoxLayout;
class QVBoxLayout;
class QLineEdit;
class QStandardItemModel;
namespace fm::ui { class Button; class Label; }

namespace hc::comic
{
    class ComicNotice;

    // The words to look for, where to look, and the button.
    class FinderBar final : public QWidget
    {
        Q_OBJECT
    public:
        explicit FinderBar(ComicFinder* Finder, QWidget* Parent = nullptr);
        QLineEdit* Words() const { return words_; }
        QComboBox* Where() const { return where_; }
        void Start();
    protected:
        void keyPressEvent(QKeyEvent* Event) override;
        void resizeEvent(QResizeEvent* Event) override;
    private:
        void refresh();
        // In a narrow panel the words have a line of their own.
        void arrange(bool Narrow);
        std::optional<bool> narrow_;
        ComicFinder* finder_;
        QLineEdit* words_;
        QComboBox* where_;
        fm::ui::Button* find_;
        QString shown_;
    };

    // The works which were found, with the picture, the score and the reason of it.
    class CandidateList final : public QListView
    {
        Q_OBJECT
    public:
        // Rows: the popup. Cards: two beside each other below the list. Table: with a header.
        enum class Look { Rows, Cards, Table };
        CandidateList(ComicFinder* Finder, Look Kind, QWidget* Parent = nullptr);
        void Refresh();
        Look Kind() const { return look_; }
        // A mark in front of every work, and more room for the reason.
        void SetMarks(bool On) { marks_ = On; viewport()->update(); }
        bool Marks() const { return marks_; }
        const FoundWork& At(int Row) const { return works_[Row]; }
        QPixmap Cover(int Row) const { return finder_->Cover(works_[Row]); }
        QSize sizeHint() const override;
        QSize minimumSizeHint() const override { return {200, sizeHint().height()}; }
    signals:
        void chosen(int Index);
    protected:
        void keyPressEvent(QKeyEvent* Event) override;
        void resizeEvent(QResizeEvent* Event) override;
        void paintEvent(QPaintEvent* Event) override;
    private:
        void grid();
        ComicFinder* finder_;
        Look look_;
        QStandardItemModel* model_;
        QList<FoundWork> works_;
        bool marks_ = false;
    };

    // What the lookup says: the candidates, or a message with the next steps.
    class FinderResults final : public QWidget
    {
        Q_OBJECT
    public:
        FinderResults(ComicFinder* Finder, CandidateList::Look Kind, QWidget* Parent = nullptr);
        CandidateList* List() const { return list_; }
        ComicNotice* Notice() const { return notice_; }
        // Fill: a choice goes into the inputs at once.
        void SetFill(bool On) { fill_ = On; }
        void SetMarks(bool On);
    signals:
        // The user wants to type the values.
        void manual();
        void settingsRequested();
        void sized();
    private:
        void refresh();
        ComicFinder* finder_;
        ComicNotice* notice_;
        QWidget* header_;
        fm::ui::Label *count_, *credit_, *warning_;
        CandidateList* list_;
        QString shown_;
        bool fill_ = true, later_ = false;
    };

    // The parts of the name with what each of them means.
    class NameParts final : public QWidget
    {
    public:
        explicit NameParts(QWidget* Parent = nullptr);
        struct Part { QString text_, role_; bool operator==(const Part&) const = default; };
        void SetParts(QList<Part> Parts);
        const QList<Part>& Parts() const { return parts_; }
        QSize sizeHint() const override;
        QSize minimumSizeHint() const override { return {120, sizeHint().height()}; }
        bool hasHeightForWidth() const override { return true; }
        int heightForWidth(int Width) const override;
    protected:
        void paintEvent(QPaintEvent* Event) override;
    private:
        int place(int Width, QPainter* Paint) const;
        QFont big() const;
        QList<Part> parts_;
    };
    QList<NameParts::Part> PartsOf(const QList<const BookItem*>& Books);

    // The "매칭" tab: find the work, look at its values beside the present ones, take them over.
    class MatchTab final : public QWidget
    {
        Q_OBJECT
    public:
        explicit MatchTab(ComicSession* Session, ComicFinder* Finder, QWidget* Parent = nullptr);
        FinderBar* Bar() const { return bar_; }
        FinderResults* Results() const { return results_; }
        // For the window with several works: a choice counts at once, every volume of the
        // work has a row, and the title and author can be corrected.
        void SetWhole(bool On);
        QTableWidget* Values() const { return values_; }
        QTableWidget* Links() const { return links_; }
        // "넣을 항목 11개 중 10개 선택", "작품은 한 번만 고릅니다".
        QString Summary() const;
        bool CanApply() const;
        void Apply();
    signals:
        void rulesRequested();
        void settingsRequested();
        void renamed(const QString& Title, const QString& Author);
        void changed();
    protected:
        void resizeEvent(QResizeEvent* Event) override;
    private:
        void refresh();
        void showValues(const BookItem& Book);
        void showLinks(const QList<const BookItem*>& Books);
        ComicSession* session_;
        ComicFinder* finder_;
        NameParts* parts_;
        fm::ui::Button *rules_, *shift_, *fix_;
        QWidget* heading_;
        QVBoxLayout* top_;
        QHBoxLayout* line_;
        QWidget* fixer_;
        QLineEdit *title_, *author_;
        bool whole_ = false;
        void columns();
        FinderBar* bar_;
        FinderResults* results_;
        QWidget* linkHead_;
        fm::ui::Label* linkState_;
        QTableWidget *values_, *links_;
        // Keys the user took out or put in, against the settings.
        QHash<Key, bool> picks_;
        QList<Key> rows_;
        QString of_;
        bool filling_ = false;
    };
}
