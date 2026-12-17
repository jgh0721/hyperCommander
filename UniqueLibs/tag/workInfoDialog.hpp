#pragma once
#include "tagLookupDialog.hpp"
#include "online/workExport.hpp"
#include <QComboBox>
#include <QListWidget>
#include <fmwidgets/SegmentedControl.h>
#include <QGridLayout>

namespace hc::tag
{
    class WorkInfoDialog final : public QWidget
    {
        Q_OBJECT
    public:
        explicit WorkInfoDialog(TagView* View,QWidget* Parent);
        void Bind();
        QString StatusHint() const { return credit_; }
    signals:
        void statusChanged();
    private:
        void reset();
        void sources();
        void search(online::Service Id);
        void request(online::Query Q,std::function<void(QByteArray)> Done);
        void choose(int Row);
        void detail(online::Work Item);
        void render(online::Work Item);
        void fallback();
        void apply();
        QPointer<TagView> view_;
        online::LookupClient* client_;
        void updateEstimate();
        void editEstimate();
        void clearDetail();
        void updateFields();
        void thumbnail(int Row);
        QList<online::Service> services_;
        fm::ui::SegmentedControl* source_;
        QComboBox* lang_;
        QAbstractButton *title_,*year_,*season_,*ignored_;
        QLabel *status_,*picture_,*heading_,*original_;
        QString credit_;
        QGridLayout* details_;
        QCheckBox* tags_;
        QWidget *body_,*options_;
        QListWidget* candidates_;
        QWidget* notice_;
        QAbstractButton *go_,*apply_;
        QHash<QString,QCheckBox*> fields_;
        online::Estimate what_;
        online::Work item_;
        QList<online::Work> results_;
        LookupTargets* targets_;
        QComboBox* videos_;
        QString path_;
        QByteArray bearer_;
        int generation_=0,row_=-1;
    };
}
