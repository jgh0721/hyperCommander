#pragma once
#include "tagView.hpp"
#include "online/musicBrainz.hpp"
#include <QTableWidget>
#include <QLabel>
#include <QCheckBox>
#include <QLineEdit>

namespace hc::tag
{
    class LookupTargets final : public QWidget
    {
        Q_OBJECT
    public:
        explicit LookupTargets(QWidget* Parent);
        void Bind(TagView* View,Kind Type,const QList<int>& Rows,bool Lyrics=false);
        QWidget* content_;
    private:
        void updateText();
        QString title_, count_, warning_, emptyTitle_, reason_;
        QLabel* summary_;
        QAbstractButton* chip_;
        QLabel* empty_;
    };

    class TagLookupDialog final : public QWidget
    {
        Q_OBJECT
    public:
        explicit TagLookupDialog(TagView* View,QWidget* Parent);
        ~TagLookupDialog() override;
        void Bind();
        QString StatusHint() const { return limits_; }
    signals:
        void statusChanged();
    private:
        void limits(online::Service Id);
        void search();
        void append(const QList<online::Release>& Albums);
        void choose(int Index);
        void render(const online::Release& Album);
        void artwork(const QStringList& Urls,online::Service Source,int Generation);
        void adopt();
        void fingerprint(int Generation);
        void detail(const online::Release& Album,int Generation);
        void request(online::Query Input,std::function<void(QByteArray)> Done);
        QPointer<TagView> view_;
        online::LookupClient* client_;
        QLineEdit* query_=nullptr;
        QTableWidget *albums_=nullptr,*tracks_=nullptr;
        QLabel *status_,*unmatched_,*caption_;
        QString limits_;
        QPointer<QLabel> progress_;
        QHash<QString,QCheckBox*> fields_;
        QHash<online::Service,QAbstractButton*> sources_;
        QList<QAbstractButton*> covers_;
        LookupTargets* targets_;
        QStringList paths_;
        QList<int> rows_;
        QList<online::LocalSong> local_;
        QList<online::Release> results_;
        online::Release album_;
        QList<online::Match> matches_;
        int generation_=0,selected_=0;
        std::stop_source stop_;
    };
    QWidget* OfflineNotice(QWidget* Owner,online::LookupClient* Client,online::Service Id);
    bool PreviewLookup(TagView* Owner,const QMap<int,FieldMap>& Updates,const QByteArray& Art={});
    QJsonObject LookupOptions();
}
