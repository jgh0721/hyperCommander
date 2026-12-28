#pragma once
#include "HyperCommander/UIs/Components/cmpView.hpp"
#include "tagForm.hpp"
#include "UniqueLibs/workspace/draftStore.hpp"
namespace hc::ui { class DraftNotice; }
#include <QButtonGroup>
#include <QApplication>
#include "UniqueLibs/meta/safeTagWriter.hpp"

namespace Qtitan { class Grid; class GridTableView; class GridTableColumn; }
namespace fm::ui { class SegmentedControl; class Menu; }
namespace hc::tag
{
    class TagView final : public CViewT
    {
        Q_OBJECT
    public:
        explicit TagView(const QStringList& Paths,const QStringList& Selected={},QWidget* Parent=nullptr,bool Quick=false,QList<TagRow> Rows={});
        ~TagView() override;
        static bool Enabled();
        TagGridModel* Model() const { return model_; }
        TagForm* Form() const { return form_; }
        QList<int> Selected() const { return selected_; }
        QList<int> Targets(Kind Type=Kind::All,const QString& Field={}) const { return model_->Targets(selected_,Type,Field); }
        bool Marked() const { return marked_>0; }
        bool VideoLookup() const;
        void Report(const QString& Text,bool Excluded=false) { excluded_=Excluded; message_=Text; emit summaryChanged(); }
        bool Busy() const { return saving_ || rename_ || batchJobs_ || (active_ && !active_->Valid()) || QApplication::activeModalWidget() || QApplication::activePopupWidget(); }
        void BatchStarted() { ++batchJobs_; }
        void BatchFinished() { --batchJobs_; }
        void SetFolder(const QString& Folder) { folder_=Folder; }
        void Publish(const QString& Folder,QList<TagRow> Rows,QWidget* Grid,const QString& Focus);
        void Select(const QStringList& Paths);
        QString CurrentColumn() const;
        bool HandleKey(QWidget* Target,QKeyEvent* Event,bool DetailPanel);
        void FocusEditor(const QString& Field={});
        void FinishRename(hc::ui::InlineRenameResult Result);
        void Renamed(const QHash<QString,QString>& Paths);
        void ApplyColorScheme(const TyColorScheme& Colors) override;
        void EnsureKeyboardFocusOnView() const override;
        bool RequestClose();
        bool Park() const { return !saving_ && !submitting_ && !batchJobs_; }
        QJsonObject CaptureView() const;
        void RestoreView(const QJsonObject& State);
        std::optional<workspace::Draft> CaptureDraft() const;
        bool RestoreDraft(const workspace::Draft& Item);
        void ShowExpired(const workspace::Draft& Item,int Days);
        void ShowUnreadable(int Count);
        bool Save();
        void Revert();
        void RefreshForm() { if (active_) active_->Bind(selected_,true); }
        void ShowArtwork() { updateArtwork(); }
        void ExtractArt(int Index=0);
        void ArtworkMenu();
        void BindForm(TagForm* Form);
        QJsonObject CaptureState() const;
        void RestoreState(const QJsonObject& State);
        QString Status(QStringList* Warnings=nullptr) const;
        bool Dirty() const;
        void SetDetail(bool On);
        bool Detail() const { return detail_; }
        void CloseView() override;
        bool IsEditing() const override { return Dirty(); }
    signals:
        void selectionChanged();
        void draftChanged();
        void removeUnreadableRequested();
        void summaryChanged();
        void lookupRequested(bool Video);
        void folderRequested(const QString& Path);
        void reloadRequested(bool ReadFolder=false);
        void lyricsSaved();
        void navigating(bool Active);
        void detailRequested(bool On);
        void tabRequested(int Tab,bool Focus);
        void fileRequested(const QString& Action,const QStringList& Paths,const QPoint& Point);
        void renameRequested(const QString& Path,const QString& Name);
        void finished();
        void closed();
        void transformRequested(int Action);
    protected:
        bool eventFilter(QObject* Watched,QEvent* Event) override;
        void resizeEvent(QResizeEvent* Event) override;
    private:
        void checkDraft();
        hc::ui::DraftNotice* recovery_;
        std::optional<workspace::Draft> pending_;
        bool wasDirty_=false;
        void selection();
        void focusList();
        void editCell();
        void moveFile(int Delta);
        void openFile();
        void rowMenu(QPoint Point,bool Empty);
        void headerMenu(QPoint Point,int Column);
        void artworkActions(fm::ui::Menu& Menu);
        void fileAction(const QString& Id,const QPoint& Point={});
        int cursor() const;
        int neighbor(int Delta) const;
        void addColumn(int I);
        void clearSorting();
        void restoreColumns();
        QRect currentCell() const;
        void focusColumn(const QString& Key,int Position);
        bool selectable(const QModelIndex& Index) const;
        void refresh();
        void updateButtons();
        void loadArtwork();
        void updateArtwork();
        void changeArt(int Index,bool Remove,const QString& Kind);
        void toolbar();
        void fitToolbar();
        void fitSearch();
        static constexpr int ToolGap=8;
        void fitColumns();
        void group(Qtitan::GridTableColumn* Column);
        void updateKinds();
        QButtonGroup* kinds_=nullptr;
        int batchJobs_=0;
        QString folder_,message_;
        QString lastField_,waitingField_;
        QPointer<QLineEdit> rename_;
        int renameRow_=-1,neighbor_=-1;
        bool excluded_=false;
        bool submitting_=false;
        QPoint menuPoint_;
        bool shellMenu_=false;
        QElapsedTimer keyboardMenu_;
        QLineEdit* search_=nullptr;
        QHash<QString,int> defaults_;
        QSet<QString> resized_;
        QTimer widths_;
        void filter(int Kind);
        bool saveChanges(int I,const meta::WriteOptions& Options);
        bool saveRow(int I,meta::WriteOptions Options);
        TagGridModel* model_;
        QSortFilterProxyModel* proxy_;
        Qtitan::Grid* grid_=nullptr;
        Qtitan::GridTableView* view_=nullptr;
        TagForm* form_;
        QPointer<TagForm> active_;
        QWidget* strip_=nullptr;
        fm::ui::SegmentedControl* layout_=nullptr;
        QList<QAbstractButton*> buttons_;
        QToolButton* overflow_=nullptr;
        QList<int> selected_;
        int marked_=0, hiddenFocus_=-1;
        bool hasCursor_=false, cursorSelected_=false;
        QTimer selectionTimer_;
        quint64 generation_=0;
        std::stop_source artStop_;
        bool quick_=false, detail_=false, saving_=false, closing_=false;
    };
}
