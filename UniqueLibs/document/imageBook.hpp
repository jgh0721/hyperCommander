#pragma once
#include "commonLibs/plugins/archiveBackend.hpp"
#include "imageReadingClassifier.hpp"
#include <QHash>
#include <QImage>
#include <QStringList>
#include <atomic>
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
    bool fileBacked_ = false;
    QSize SourceSize() const {return originalSize_.isValid()?originalSize_:image_.size();}
};
// The size at which a page is decoded for a display area; never larger than the page.
// A side of zero does not limit the page: a strip shown at window width needs its full height.
QSize PageDecodeSize(QSize Page, QSize Display);
QStringList ImageExtensions();
bool IsImageFile(const QString &Path);
bool IsImageBook(const QString &Path);
storage::Result<std::shared_ptr<ImageBook>> OpenImageBook(const QString &Path, storage::OperationContext Context = {}, bool ExpandTiff = true);
// The same book with every TIFF subpage, read behind the reader's own page requests.
storage::Result<std::shared_ptr<ImageBook>> ExpandImageBook(const std::shared_ptr<ImageBook>& Book, storage::OperationContext Context);
std::shared_ptr<ImageBook> DetectImageChapter(const QString& Path, storage::OperationContext Context);
storage::Result<ImagePageContent> ReadImagePage(const std::shared_ptr<ImageBook> &Book, int Index,
                                                storage::OperationContext Context = {}, std::function<void(QImage)> Preview = {},
                                                std::function<void(QSize)> Metadata = {}, QSize DisplayBounds = {});
ImageReadingAnalysis CachedImageBookAnalysis(const ImageBook& Book, const QJsonObject& Cached);
ImageReadingAnalysis InspectImageBook(const std::shared_ptr<ImageBook>& Book, storage::OperationContext Context = {});
void AnalyzeImageBook(const std::shared_ptr<ImageBook>& Book, storage::OperationContext Context = {});
QStringList NextImageBooks(const QString &Path, int Direction = 1, std::stop_token Stop = {});
} // namespace hc::document
