#pragma once
#include "commonLibs/plugins/archiveBackend.hpp"
#include "imageReadingClassifier.hpp"
#include "imageWatermarkMarks.hpp"
#include <QHash>
#include <QImage>
#include <QStringList>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <QElapsedTimer>

namespace hc::document
{
struct ImagePage
{
    QString name_, file_, id_, sourceRevision_;
    plugins::ArchiveHeader entry_;
    std::uint32_t ordinal_ = 0;
    int subpage_ = 0;
    quint64 recoveredOffset_=0,recoveredPacked_=0,recoveredSize_=0;
    quint32 recoveredCrc_=0;
    int recoveredMethod_=-1;
};
struct ImageBook
{
    QString path_, revision_, title_, listingWarning_;
    ImageReadingAnalysis readingAnalysis_;
    // Explicit file selection in the naturally sorted chapter.
    int selectedPage_ = -1;
    bool subpagesPending_ = false;
    QList<ImagePage> pages_;
    QList<int> chapterStarts_;
    std::shared_ptr<plugins::IArchiveBackend> archive_;
    // One consumer at a time retains decoder state across sequential pages.
    std::timed_mutex streamMutex_;
    QElapsedTimer streamAge_;
    std::unique_ptr<plugins::IArchiveReadSession> stream_;
    int nextStreamPage_ = -1, lastStreamPage_ = -1;
    // An archive on a file server. Its worker reads it through a copy on this computer.
    bool remote_ = false;
    // The reader leaves no traces, so that copy stays in memory.
    std::atomic_bool private_ = false;
    bool streamPrivate_ = false;
    // Nonzero while only the front of the archive is looked at.
    std::uint64_t frontBytes_ = 0;
    std::optional<storage::ContentCachePolicy> CachePolicy() const;
    // Whether the archive is still the one that was listed.
    bool Unchanged();
    std::mutex revisionMutex_;
    std::chrono::steady_clock::time_point revisionChecked_{};
    // Pages the reader is waiting for. Background reads of the same archive pause for them.
    std::atomic_int pageRequests_ = 0;
    // Complete pages read by the reading analysis, within its own byte budget.
    // The first request for such a page uses them instead of the archive.
    std::mutex sampledMutex_;
    QHash<int, QByteArray> sampledPages_;
};
struct ImagePageContent
{
    QImage image_;
    QByteArray bytes_;
    QString format_, warning_;
    QSize originalSize_;
    bool fileBacked_ = false, animated_ = false;
    QSize SourceSize() const {return originalSize_.isValid()?originalSize_:image_.size();}
};
// The size at which a page is decoded for a display area; never larger than the page.
// A side of zero does not limit the page: a strip shown at window width needs its full height.
QSize PageDecodeSize(QSize Page, QSize Display);
QStringList ImageExtensions();
bool IsImageFile(const QString &Path);
bool IsImageBook(const QString &Path);
// The first image of a ZIP archive of which only the front exists yet. Null when that is not complete.
QImage ReadFrontImage(const QString& Path, QSize Bounds);
// Front receives the first page of an archive whose list takes long to collect, before the list is complete.
storage::Result<std::shared_ptr<ImageBook>> OpenImageBook(const QString &Path, storage::OperationContext Context = {}, bool ExpandTiff = true,
                                                          std::function<void(QImage)> Front = {}, QSize FrontBounds = {});
// The same book with every TIFF subpage, read behind the reader's own page requests.
storage::Result<std::shared_ptr<ImageBook>> ExpandImageBook(const std::shared_ptr<ImageBook>& Book, storage::OperationContext Context);
std::shared_ptr<ImageBook> DetectImageChapter(const QString& Path, storage::OperationContext Context);
storage::Result<ImagePageContent> ReadImagePage(const std::shared_ptr<ImageBook> &Book, int Index,
                                                storage::OperationContext Context = {}, std::function<void(QImage)> Preview = {},
                                                std::function<void(QSize)> Metadata = {}, QSize DisplayBounds = {});
ImageReadingAnalysis CachedImageBookAnalysis(const ImageBook& Book, const QJsonObject& Cached);
bool CanSampleMarks(const ImageBook& Book);
QList<watermark::MarkSample> ReadMarkSamples(const std::shared_ptr<ImageBook>& Book, std::stop_token Stop);
ImageReadingAnalysis InspectImageBook(const std::shared_ptr<ImageBook>& Book, storage::OperationContext Context = {});
void AnalyzeImageBook(const std::shared_ptr<ImageBook>& Book, storage::OperationContext Context = {});
QStringList NextImageBooks(const QString &Path, int Direction = 1, std::stop_token Stop = {});
} // namespace hc::document
