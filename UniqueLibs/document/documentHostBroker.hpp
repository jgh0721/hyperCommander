#pragma once
#include "commonLibs/storage/materializedContent.hpp"
#include "commonLibs/document/documentSaveCoordinator.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QFile>
#include <QJsonObject>
#include <functional>
#include <map>
#include <set>

namespace hc::document
{
    class ArchiveDraftDirectory;
    // One save as it arrives from the helper. The file is deleted when this object or the process ends.
    class DocumentSaveFile final
    {
    public:
        // The first folder that accepts a file holds it.
        explicit DocumentSaveFile(const QStringList& Folders);
        bool IsOpen() const { return file_.isOpen(); }
        QString Path() const { return path_; }
        bool Append(QByteArrayView Bytes);
        qint64 Size() const { return size_; }
        QByteArray Sha256() const { return hash_.Result(); }
        // Reads from the start. False when the reader stops or the file no longer holds the received bytes.
        bool Read(const std::function<bool(QByteArrayView)>& Reader);
    private:
        QString path_;
        QFile file_;
        hc::crypto::Sha256 hash_;
        qint64 size_ = 0;
    };
    // HC worker-side authority. Helper tokens never authorize an arbitrary path.
    // The binding owns its source/lease until save and session retirement finish.
    class DocumentHostBroker final
    {
    public:
        // Free bytes on the volume of a folder; negative when unknown. Tests replace it.
        using FreeSpace = std::function<qint64(const QString& Folder)>;
        explicit DocumentHostBroker(FreeSpace Free = {}) : freeSpace_(std::move(Free)) {}
        QString Bind(storage::EntrySnapshot Source, std::shared_ptr<storage::IWritableStorage> Writer,
            std::shared_ptr<storage::IMaterializedFileLease> Lease = {}, QByteArray ContentHash = {}, storage::ProviderContentSource::ArchiveWriteback ArchiveWriteback = {});
        QJsonObject Commit(const QJsonObject& Prepared, storage::OperationContext Context = {});
        QJsonObject CommitBytes(const QJsonObject& Prepared, const QByteArray& Bytes, storage::OperationContext Context = {});
        QJsonObject CommitFile(const QJsonObject& Prepared, DocumentSaveFile& File, storage::OperationContext Context = {});
        // A document up to this size is received in memory, which needs no second write.
        static constexpr qint64 InMemorySaveLimit = 8 * 1024 * 1024;
        using SaveReader = std::function<storage::Result<QJsonObject>(qint64 Offset, int Count)>;
        // Receives the prepared bytes with saveRead replies and commits them.
        QJsonObject CommitStream(const QJsonObject& Prepared, const SaveReader& Read, storage::OperationContext Context = {},
            qint64 InMemoryLimit = InMemorySaveLimit);
        void CaptureLoadedHash(const QString& Token, const QByteArray& Hash);
        QJsonObject CommitArchive(const QString& Token, bool Discard, storage::OperationContext Context = {});
        void Retain(const std::set<QString>& Tokens);
        void Close();
        struct EditorInput {
            QString path_;
            bool original_ = false;
            std::shared_ptr<storage::IMaterializedFileLease> lease_;
            QString name_; // 사본의 원래 이름. 임시 폴더의 파일은 이름이 다르다.
        };
        std::optional<EditorInput> ResolveEditorInput(const QString& SourceToken) const;
    private:
        struct Binding
        {
            storage::EntrySnapshot source_;
            std::shared_ptr<storage::IWritableStorage> writer_;
            std::shared_ptr<storage::IMaterializedFileLease> lease_;
            QByteArray hash_;
            storage::ProviderContentSource::ArchiveWriteback archiveWriteback_;
            std::shared_ptr<ArchiveDraftDirectory> draft_;
            QString draftPath_;
            QByteArray archiveHash_;
            bool archivePending_ = false;
        };
        struct Content
        {
            qint64 size_ = 0;
            QByteArray sha256_;
            DocumentWriteSource write_;
        };
        QJsonObject commit(const QJsonObject& Prepared, const Content& Data, storage::OperationContext Context);
        std::unique_ptr<DocumentSaveFile> openSaveFile(const Binding& Target, qint64 Length) const;
        FreeSpace freeSpace_;
        std::map<QString, Binding> sources_;
        std::set<QString> retiredSaves_;
    };
}
