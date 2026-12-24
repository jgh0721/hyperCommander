#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicPanes.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractTableModel>
#include <QTableWidget>

class QCheckBox;
class QPlainTextEdit;
class QTableView;

namespace hc::comic
{
    // "권별 값": one row for each book, with the values which differ between them.
    class VolumeTable final : public QTableWidget
    {
        Q_OBJECT
    public:
        enum Column { File, Volume, Date, Gtin, Effect, ColumnCount };
        explicit VolumeTable(ComicSession* Session, QWidget* Parent = nullptr);
        void Refresh();
        QSize sizeHint() const override;
        QSize minimumSizeHint() const override { return {200, sizeHint().height()}; }
    signals:
        void refused(const QString& Text);
    private:
        void changed(QTableWidgetItem* Item);
        ComicSession* session_;
        QStringList paths_;
        bool filling_ = false;
    };

    class PageModel final : public QAbstractTableModel
    {
        Q_OBJECT
    public:
        enum Column { Number, File, Type, Size, Mark, ColumnCount };
        explicit PageModel(ComicSession* Session, QObject* Parent = nullptr);
        void Refresh();
        int rowCount(const QModelIndex& Parent = {}) const override;
        int columnCount(const QModelIndex& Parent = {}) const override { return Parent.isValid() ? 0 : ColumnCount; }
        QVariant data(const QModelIndex& Index, int Role = Qt::DisplayRole) const override;
        bool setData(const QModelIndex& Index, const QVariant& Value, int Role = Qt::EditRole) override;
        Qt::ItemFlags flags(const QModelIndex& Index) const override;
        QVariant headerData(int Section, Qt::Orientation Way, int Role = Qt::DisplayRole) const override;
        const Page* At(int Row) const;
        void Change(const QList<int>& Rows, const std::function<void(Page&)>& Edit);
    private:
        ComicSession* session_;
        QString path_;
        QStringList files_;
        QList<Page> pages_;
        bool on_ = false;
    };
    QString PageTypeText(const QString& Type);

    // The "쪽" tab: which picture is what.
    class PageTab final : public QWidget
    {
        Q_OBJECT
    public:
        explicit PageTab(ComicSession* Session, QWidget* Parent = nullptr);
        void Refresh();
        // Reads the picture sizes of the book on the first look.
        void Shown();
        void SelectPage(int Row);
        // "쪽 188개 · 두 쪽 그림 6개"
        QString Summary() const;
        PageModel* Model() const { return model_; }
    private:
        void menu(QPoint At);
        ComicSession* session_;
        QCheckBox* use_;
        fm::ui::Button* fill_;
        fm::ui::ProgressBar* progress_;
        QTableView* table_;
        PageModel* model_;
    };

    // The "XML" tab: the document a save writes, or its differences to the file.
    class XmlTab final : public QWidget
    {
        Q_OBJECT
    public:
        explicit XmlTab(ComicSession* Session, QWidget* Parent = nullptr);
        void Refresh();
        void Shown();
        // Empty when the document matches the schema.
        QString Issue() const { return issue_; }
        QPlainTextEdit* Text() const { return text_; }
    signals:
        void editRequested(const QString& Path);
        void changed();
    private:
        ComicSession* session_;
        fm::ui::SegmentedControl* mode_;
        fm::ui::Button *copy_, *edit_;
        QPlainTextEdit* text_;
        QString issue_;
        QByteArray shownBytes_, shownBefore_;
        int shownMode_ = -1;
    };

    struct DiffLine { enum class Kind { Same, Added, Removed } kind_ = Kind::Same; QString text_; };
    QList<DiffLine> CompareLines(const QStringList& Before, const QStringList& After);
}
