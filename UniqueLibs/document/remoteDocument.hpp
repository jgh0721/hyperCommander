#pragma once

/// 모듈
#include "documentStorageAdapter.hpp"
#include "remotePath.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/storage/write.hpp"
#include "commonLibs/remote/view/ranges.hpp"

class QWidget;
namespace hc::document
{
    // A hosted source is restricted to a single immutable document. A direct
    // client belongs to the application and survives the launching process.
    struct PeerCopy;
    struct RemoteDocument
    {
        QString path_, name_, display_, user_;
        remote::Endpoint server_;
        QJsonObject prefix_, pipe_;
        std::optional<remote::Ticket> open_;
        std::shared_ptr<remote::ViewRanges> ranges_;
        std::shared_ptr<QTemporaryFile> local_;
        QJsonObject videoSettings_;
        mutable std::shared_ptr<PeerCopy> peerCopy_, pendingCopy_;
        storage::EntrySnapshot entry_;
        qint64 observed_ = 0;
        bool paged_ = false, canCount_ = true, largeOnly_ = true;
        // A page carries the absolute byte position and zero-based line number computed on the peer.
        struct Page
        {
            qint64 start_ = 0, target_ = 0;
            int match_ = 0;
            TextInput input_;
            qint64 line_ = -1;
        };
        // The display tiles are straight-alpha sRGB. A zero size requests only geometry.
        storage::Result<QCborMap> Picture(bool Pdf, int Page, QSize Output, QRect Tile, storage::OperationContext C) const;
        storage::Result<PeerSheet> Sheet(bool Pdf, int Page, storage::OperationContext C) const;
        storage::Result<Page> PeerPage(qint64 At, const QString& Encoding, storage::OperationContext Context,
            const QString& Pattern = {}, bool IgnoreCase = false, std::atomic<qint64>* Progress = nullptr) const;
        static std::shared_ptr<RemoteDocument> Start(QWidget *Owner, const QString &Path,
            const QJsonObject &Prefix, std::stop_token Stop, bool Deferred = false);
        storage::Result<TextInput> Read(storage::OperationContext Context, bool Viewer, bool Confirmed,
                                        LargeTextOptions Large, const QString &Encoding);
        // Commit a captured snapshot only against the revision and hash observed at open.
        storage::Result<LocalSaveResult> Save(const QString &Destination, const storage::EntrySnapshot &Original,
            const QByteArray &Hash, const std::optional<TextSnapshot> &Snapshot, const QByteArray &Bytes,
            storage::OperationContext Context, bool Replace = false) const;
        storage::Result<qint64> Lines(qint64 Offset, storage::OperationContext Context) const;
    };
}
