#pragma once
#include "commonLibs/plugins/archiveBackend.hpp"
#include <QJsonObject>
#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <optional>
namespace hc::plugins
{
enum class ImageArchiveKind { None, SevenZip, Iso, AlzEgg };
ImageArchiveKind ImageArchiveKindForPath(const QString &Path);
std::shared_ptr<IArchiveBackend> MakeBuiltinImageArchiveBackend(ImageArchiveKind Kind, storage::PasswordPrompt Prompt);
void ConfigureImagePreviewRead(storage::OperationContext &Context);

struct ImageArchiveReply
{
    QJsonObject json_;
    QByteArray bytes_;
};
// Connections to a broker stay open between calls. Any thread may call; cancelling
// a call closes only its own connection, which also cancels the work in the broker.
storage::Result<ImageArchiveReply> CallImageArchive(const QJsonObject &Endpoint, QJsonObject Request,
                                                    storage::OperationContext Context = {});
std::shared_ptr<IArchiveBackend> MakeImageArchiveClient(QJsonObject Endpoint);
// Lists an archive through a backend of this process, reusing the catalog below.
storage::Result<std::unique_ptr<IArchiveListing>> EnumerateImageArchive(const std::shared_ptr<IArchiveBackend> &Backend,
                                                                       const QString &Path, storage::OperationContext Context);

// The binary part of one reply: a piece of a page or a batch of listing entries.
inline constexpr std::size_t ImageArchivePayload = 1024 * 1024;

// One end of a broker connection. Requests and replies alternate, so one pending
// operation is enough. Waits end at once on cancellation instead of polling for it.
class ImageArchivePipe final
{
  public:
    // Takes an overlapped pipe handle.
    explicit ImageArchivePipe(void *Handle);
    ~ImageArchivePipe();
    ImageArchivePipe(const ImageArchivePipe &) = delete;
    ImageArchivePipe &operator=(const ImageArchivePipe &) = delete;
    storage::Result<storage::Unit> Read(char *Data, std::size_t Size, const storage::OperationContext &Context);
    storage::Result<storage::Unit> Write(const char *Data, std::size_t Size, const storage::OperationContext &Context);
    bool Connected() const;
    void *Handle() const { return pipe_; }

  private:
    storage::Result<storage::Unit> transfer(char *Data, std::size_t Size, bool Write, const storage::OperationContext &Context);
    void *pipe_ = nullptr, *completed_ = nullptr, *cancelled_ = nullptr;
};

struct ImageArchiveEntries
{
    QByteArray bytes_;
    std::size_t count_ = 0;
    bool end_ = false;
};

// Listing entries as archive records. A complete listing of an unencrypted
// archive is kept for this process, bounded in number and bytes, and is used again
// only while the path still names the same unchanged file.
class ImageArchiveCatalog final
{
  public:
    using Enumerate = std::function<storage::Result<std::unique_ptr<IArchiveListing>>(storage::OperationContext)>;
    static storage::Result<std::unique_ptr<ImageArchiveCatalog>> Open(const QString &Path, const Enumerate &Live,
                                                                     storage::OperationContext Context);
    ~ImageArchiveCatalog();
    storage::Result<ImageArchiveEntries> Next(std::size_t Count, storage::OperationContext Context);

  private:
    ImageArchiveCatalog() = default;
    storage::OperationContext watched(storage::OperationContext Context) const;
    void receive(std::size_t Count, storage::OperationContext Context);
    std::unique_ptr<IArchiveListing> live_;
    std::optional<storage::Error> failure_;
    QString path_;
    void forget();
    QByteArray identity_, entries_;
    // The identity of a file on a server, collected while the listing is read.
    std::shared_future<QByteArray> remoteIdentity_;
    qsizetype offset_ = 0;
    std::size_t total_ = 0, delivered_ = 0;
    bool complete_ = false;
    std::shared_ptr<std::atomic_bool> protected_;
};
} // namespace hc::plugins
