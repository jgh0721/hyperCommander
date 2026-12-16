#pragma once
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagEdits.hpp"
#include "UniqueLibs/meta/metaService.hpp"
#include <QAbstractTableModel>
#include <QTimer>
#include <QFont>

namespace hc::tag
{
    enum class Kind { All, Audio, Photo, Video, Other };
    Kind MediaKind(const QString& Path);
    QString Caption(const QString& Key);
    QStringList FormKeys(Kind Type, bool Extended);
    QString FieldText(const QString& Key, const Values& Items);
    std::optional<Values> ParseField(const QString& Key, const QString& Input);
    bool Supports(const QString& Path, const QString& Key);

    struct TagRow {
        QString path_, name_, extension_;
        Kind kind_=Kind::Other;
        meta::ReadResult original_;
        FieldMap pending_;
        QHash<QByteArray,QByteArray> images_;
        bool detailed_=false, artworkLoaded_=false, cached_=false;
        QString TagFormat() const;
        QString Technical() const;
        Values Value(const QString& Id) const { return pending_.value(Id,original_.fields_.value(Id)); }
        meta::ChangeSet Changes() const;
    };

    class TagGridModel final : public QAbstractTableModel
    {
        Q_OBJECT
    public:
        explicit TagGridModel(QObject* Parent=nullptr);
        ~TagGridModel() override;
        int rowCount(const QModelIndex& Parent={}) const override;
        int columnCount(const QModelIndex& Parent={}) const override;
        QVariant data(const QModelIndex& Index,int Role) const override;
        QVariant headerData(int Section,Qt::Orientation Orientation,int Role=Qt::DisplayRole) const override;
        void Load(const QStringList& Paths, std::shared_ptr<meta::Service> Service);
        void Details(const QList<int>& Rows);
        void Reload(int Index);
        void Notify(int Index);
        void Order(int Column,bool Descending);
        void SetListFont(const QFont& Font, int OtherPx, const QString& OtherFamily);
        static constexpr int SortRole=Qt::UserRole+2;
        void Revert();
        bool Dirty() const;
        bool Apply(const QList<int>& Rows,const FieldMap& Values);
        const TagRow& Row(int Index) const { return rows_[Index]; }
        TagRow& Row(int Index) { return rows_[Index]; }
        const QStringList& Keys() const { return keys_; }
        QString Status(int Selected) const;
        int Count(Kind K) const;
    signals:
        void loaded(int Index);
        void changed();
    private:
        void request(const QList<int>& Indexes,bool Detailed);
        void collect();
        struct Pending { int index_; bool detailed_; meta::Service::Ticket ticket_; };
        QList<Pending> requests_;
        std::shared_ptr<meta::Service> service_;
        QTimer poll_,orderTimer_;
        QVector<int> ranks_;
        QFont nameFont_,valueFont_;
        int orderColumn_=-1;
        bool descending_=false;
        std::stop_source stop_;
        quint64 generation_=0;
        int next_=0;
        QList<TagRow> rows_;
        QStringList keys_;
    };
}
