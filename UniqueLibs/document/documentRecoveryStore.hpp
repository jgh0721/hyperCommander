#pragma once
#include "commonLibs/document/documentRecovery.hpp"
#include "recoveryTextFiles.hpp"
#include <QDateTime>
#include <QString>
#include <QJsonObject>
#include <QStringList>

namespace hc::document
{
    /// One document's preserved generations as files, without reading their content.
    struct StoredRecoveryDocument
    {
        DocumentId id_;
        QStringList files_;          // snapshot files with the texts they use and the P0 alias, names relative to the root
        qint64 bytes_ = 0;
        QDateTime newest_;           // the newest file's modification time
        std::uint64_t generation_ = 0, revision_ = 0;
    };

    class DocumentRecoveryStore final : public IRecoveryStore
    {
    public:
        explicit DocumentRecoveryStore(QString Root) : root_(std::move(Root)) {}
        storage::Result<RecoverySnapshot> Store(RecoverySnapshot Snapshot) override;
        storage::Result<std::vector<RecoverySnapshot>> List() override;
        storage::Result<std::vector<RecoverySnapshot>> List(const DocumentId& Only);
        /// Without the text of a large document: files_ describes it, Restore() reads it.
        storage::Result<RecoverySnapshot> Read(const std::string& Path) override;
        /// The complete record: bytes_, or native_ for a large text. A damaged generation of a large text gives way
        /// to the one before it (olderGeneration_).
        storage::Result<RecoverySnapshot> Restore(const std::string& Path, const storage::OperationContext& Context = {});
        /// The first Limit bytes of a record's text.
        QByteArray Preview(const RecoverySnapshot& Record, qsizetype Limit) const;
        /// Store() with a textState_ returns while the records still need the original file; this writes the base file
        /// that makes them independent of it. Slow for a large text.
        storage::Result<storage::Unit> CompleteText(const std::shared_ptr<RecoveryTextState>& State) const;
        storage::Result<storage::Unit> Remove(const DocumentId& Id, std::uint64_t ThroughRevision) override;
        storage::Result<storage::Unit> RemoveThrough(const DocumentId& Id, std::uint64_t Generation, std::uint64_t Revision);
        storage::Result<storage::Unit> StoreSession(const QString& Id, const QJsonObject& Session);
        storage::Result<QJsonObject> ReadSession(const QString& Id) const;
        QStringList Sessions() const;
        QString SessionLockPath(const QString& Id) const;
        bool RemoveSession(const QString& Id);
        bool IsRetired(const DocumentSnapshot& Document) const;
        /// Indexed documents and P0 aliases by file statistics only (retention and size accounting).
        storage::Result<std::vector<StoredRecoveryDocument>> Documents() const;
        /// Removes every generation, the alias and the deletion fence of documents nobody writes any more.
        storage::Result<storage::Unit> Drop(const QStringList& Ids);
        /// Copies another store's copies into this one: sessions of ProfileId (or without a profile) with their
        /// snapshots, and snapshots no other profile's session owns. Live sessions stay. The other store keeps
        /// its files and records the import in migrated.json (once per destination). Returns the document count.
        storage::Result<int> ImportFrom(const QString& Other, const QString& ProfileId);
        /// On an older store: removes the files every recorded import copied, once all imports are before Before.
        storage::Result<int> RetireImported(const QDateTime& Before);
        QString Root() const { return root_; }
    private:
        storage::Result<RecoverySnapshot> store(RecoverySnapshot Snapshot);
        storage::Result<storage::Unit> storeText(RecoverySnapshot& Snapshot, const QString& EditsName) const;
        bool removeGeneration(const QString& Name) const;
        void removeUnusedBases(const QString& Id) const;
        QString root_;
    };
}
