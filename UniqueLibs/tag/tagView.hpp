#pragma once
#include "HyperCommander/UIs/Components/cmpView.hpp"
#include "tagForm.hpp"
#include "UniqueLibs/meta/safeTagWriter.hpp"

namespace Qtitan { class Grid; class GridTableView; }
namespace fm::ui { class SegmentedControl; }
namespace hc::tag
{
    class TagView final : public CViewT
    {
        Q_OBJECT
    public:
        explicit TagView(const QStringList& Paths,const QStringList& Selected={},QWidget* Parent=nullptr,bool Quick=false);
        ~TagView() override;
        static bool Enabled();
        TagGridModel* Model() const { return model_; }
        TagForm* Form() const { return form_; }
        QList<int> Selected() const { return selected_; }
        void Select(const QStringList& Paths);
        void ApplyColorScheme(const TyColorScheme& Colors) override;
        void EnsureKeyboardFocusOnView() const override;
        bool RequestClose();
        bool Save();
        void Revert();
        void RefreshForm() { if (active_) active_->Bind(selected_,true); }
        void ExtractArt(int Index=0);
        void ArtworkMenu();
        void BindForm(TagForm* Form);
        QJsonObject CaptureState() const;
        void RestoreState(const QJsonObject& State);
        QString Status() const;
        bool Dirty() const;
        void SetDetail(bool On);
        bool Detail() const { return detail_; }
        void CloseView() override;
        bool IsEditing() const override { return Dirty(); }
    signals:
        void selectionChanged();
        void summaryChanged();
        void lookupRequested();
        void detailRequested(bool On);
        void finished();
        void closed();
        void transformRequested(int Action);
    protected:
        bool eventFilter(QObject* Watched,QEvent* Event) override;
        void resizeEvent(QResizeEvent* Event) override;
    private:
        void selection();
        void refresh();
        void updateButtons();
        void loadArtwork();
        void updateArtwork();
        void changeArt(int Index,bool Remove,const QString& Kind);
        void toolbar();
        void fitToolbar();
        void fitColumns();
        QLineEdit* search_=nullptr;
        QHash<QString,int> defaults_;
        QSet<QString> resized_;
        QTimer widths_;
        void filter(int Kind);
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
        QTimer selectionTimer_;
        quint64 generation_=0;
        std::stop_source artStop_;
        bool quick_=false, detail_=false, saving_=false, closing_=false;
    };
}
