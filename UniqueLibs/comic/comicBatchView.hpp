#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicBatch.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QListView>
#include <QPointer>

class QCheckBox;
class QComboBox;
class QScrollArea;
class QTableWidget;
namespace fm::ui { class Button; class Label; class ProgressBar; class SegmentedControl; }

namespace hc::comic
{
    class MatchTab;

    // The works at the left of the window, with what the lookup says about each of them.
    class WorkList final : public QListView
    {
        Q_OBJECT
    public:
        enum class Filter { All, Certain, Check };
        explicit WorkList(ComicBatch* Batch, QWidget* Parent = nullptr);
        void Show(Filter Which);
        void Refresh();
        void Refresh(int Work);
        // -1: nothing is selected.
        int Current() const;
        void Select(int Work);
        int CountOf(Filter Which) const;
        ComicBatch* Batch() const { return batch_; }
    signals:
        void currentWork(int Work);
    private:
        class Model;
        bool fits(int Work, Filter Which) const;
        ComicBatch* batch_;
        Model* model_;
        Filter filter_ = Filter::All;
    };

    // "만화 정보 찾기": the works of a folder.
    class ComicBatchWindow final : public QDialog
    {
        Q_OBJECT
    public:
        ComicBatchWindow(ComicHost* Host, ComicSettings Settings, const QStringList& Paths, QWidget* Parent = nullptr);
        ComicBatch* Batch() const { return batch_; }
        WorkList* Works() const { return works_; }
        MatchTab* Pane() const;
        fm::ui::Button* ConfirmButton() const { return confirm_; }
        fm::ui::Button* SaveButton() const { return save_; }
        // Asks when accepted works are not saved.
        bool RequestClose();
        void reject() override;
    signals:
        void settingsRequested();
        void rulesRequested();
        // The work wants the site: all works without a certain result can go along.
        void browserRequested(int Work, const QString& Query, const QUrl& Page, bool Direct);
        // The files which are to be saved were confirmed.
        void saveRequested(const QList<hc::comic::SaveRow>& Rows);
    private:
        void showWork(int Work);
        void refresh();
        void confirm();
        void plan();
        ComicHost* host_;
        ComicBatch* batch_;
        WorkList* works_;
        fm::ui::SegmentedControl* filter_;
        fm::ui::Label *path_, *found_, *summary_;
        fm::ui::Button *regroup_, *close_, *confirm_, *save_;
        QScrollArea* scroll_;
        QPointer<MatchTab> pane_;
        ComicSession* shown_ = nullptr;
    };

    // "저장 내용 확인": what happens to every file, and how.
    class ComicPlanDialog final : public QDialog
    {
        Q_OBJECT
    public:
        explicit ComicPlanDialog(ComicBatch* Batch, QWidget* Parent = nullptr);
        const QList<SaveRow>& Rows() const { return rows_; }
        QTableWidget* Table() const { return table_; }
        fm::ui::Button* SaveButton() const { return save_; }
    protected:
        void resizeEvent(QResizeEvent* Event) override;
    private:
        void refresh();
        void fill();
        void values();
        void totals();
        ComicBatch* batch_;
        QList<SaveRow> rows_;
        // Files the user took out.
        QSet<QString> off_;
        QList<int> shown_;
        fm::ui::SegmentedControl* filter_;
        fm::ui::Button *detail_, *save_;
        QTableWidget *table_, *values_;
        QComboBox *existing_, *rar_, *cover_;
        QCheckBox* time_;
        fm::ui::Label* total_;
        QTimer wait_;
        bool filling_ = false;
    };

    // "만화 정보 저장": the progress, and the result of every file.
    class ComicRunDialog final : public QDialog
    {
        Q_OBJECT
    public:
        explicit ComicRunDialog(ComicSaveRun* Run, QWidget* Parent = nullptr);
        ComicSaveRun* Run() const { return run_; }
        QTableWidget* Table() const { return table_; }
        // "12개 저장, 1개 저장하지 못함".
        QString Headline() const;
        void reject() override;
    private:
        void refresh();
        void fill();
        ComicSaveRun* run_;
        fm::ui::Label *head_, *position_, *text_, *hint_;
        fm::ui::ProgressBar* bar_;
        QTableWidget* table_;
        fm::ui::Button *undo_, *away_, *stop_, *again_, *close_;
        QList<int> order_;
    };
}
