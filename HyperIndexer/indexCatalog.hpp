#pragma once
#include "segment/nameIndex.hpp"
#include "content/contentIndex.hpp"
#include "journal/changeJournal.hpp"
#include <QThreadPool>
#include <QJsonArray>
#include <mutex>
#include <condition_variable>
#include <memory>
#include <queue>
#include "query/nameOrder.hpp"

namespace hc::index
{
    struct VolumeView {
        std::shared_ptr<const NameIndex> base_;
        QHash<FileKey, std::optional<SearchRow>> changes_;
        QSet<quint32> hidden_;
        QList<SearchRow> sorted_;
        struct FolderDelta { quint64 added_ = 0, removed_ = 0; };
        QHash<QString, FolderDelta> folderDeltas_;
        QHash<QString, quint32> changedDirectories_;
        QSet<QString> removedDirectories_;
        void Apply(const QList<DeltaRecord>& Records);
        std::optional<quint64> Folder(const QString& Path) const;
    };
    class NameCursor
    {
        struct Source {
            std::shared_ptr<const VolumeView> view_;
            NameIndex::Selection selection_;
            qsizetype baseAt_ = 0, deltaAt_ = 0;
        };
        struct Head { size_t source_; bool delta_; SearchRow row_; };
        struct Later {
            SortColumn sort_;
            bool descending_;
            bool operator()(const Head& A, const Head& B) const
            {
                return descending_ ? order::Less(A.row_, B.row_, sort_) : order::Less(B.row_, A.row_, sort_);
            }
        };
        SearchRequest request_;
        std::vector<Source> sources_;
        std::priority_queue<Head, std::vector<Head>, Later> heads_;
        quint64 total_ = 0, position_ = 0;
        void advance(size_t SourceIndex, bool Delta, const std::atomic_bool& Stop);
    public:
        explicit NameCursor(const SearchRequest& Request) : request_(Request), heads_(Later{Request.sort_, Request.descending_}) {}
        bool Build(const std::vector<std::shared_ptr<const VolumeView>>& Views, const std::atomic_bool& Stop,
            const std::function<bool(const SearchRow&)>& Visible);
        std::optional<SearchPage> Read(quint32 Offset, quint32 Limit, const std::atomic_bool& Stop,
            const std::function<bool(const SearchRow&)>& Visible = {});
    };
    SearchPage SearchVolumes(const std::vector<std::shared_ptr<const VolumeView>>& Views, const SearchRequest& Request,
        const std::atomic_bool& Stop, const std::function<bool(const SearchRow&)>& Visible = {});
    class IndexCatalog : public QObject
    {
        Q_OBJECT
    public:
        explicit IndexCatalog(bool Service = false) : service_(Service) {}
        ~IndexCatalog();
        void Start(const QStringList& Roots, const QString& Data, const QJsonObject& Config);
        void Reconfigure(const QJsonObject& Config);
        QJsonObject Stats() const;
        bool RequestRebuild(const QString& Root);
        bool RefreshContent(bool Rebuild = false);
        // 본문 색인 파일을 Location으로 옮기거나(Move) 지운다. 본문 색인은 멈춘 채로 남으므로 호출자가 설정을 바꿔 다시 구성한다.
        bool RelocateContent(const QString& Location, bool Move);
        std::vector<std::shared_ptr<const VolumeView>> snapshot() const;
        std::optional<ContentSnapshot> SnapshotContent(const SearchRequest& Request, const std::atomic_bool& Stop,
            std::shared_ptr<std::atomic_bool> CursorCancel) const;
        std::optional<quint64> Folder(const QString& Path) const;
    signals:
        void Updated(const QString& Root, const QStringList& Paths, bool Rescan);
        // 본문 색인 첫 실행 전환(hcko1 → v2)이 끝났다. 서버가 설정의 content.tokenizer를 hcko2로 적는다.
        void ContentMigrated();
    private:
        void stop();
        const bool service_;
        QStringList explicitRoots_;
        QString data_;
        QJsonObject config_;
        std::shared_ptr<ContentIndex> content_;
        void trackMounted(qsizetype Slot, const QString& Root, const QString& Data, const QString& Guid, bool Reconnected);
        void track(qsizetype Slot, const QString& Root, const QString& Data);
        std::vector<std::shared_ptr<const VolumeView>> volumes_;
        mutable std::mutex mutex_;
        std::condition_variable wake_;
        QJsonArray states_;
        QSet<QString> rebuilds_;
        std::vector<HANDLE> journalWakes_;
        QThreadPool builder_;
        unsigned activeBuilds_ = 0;
        std::atomic_bool stopping_ = false;
    };
}
