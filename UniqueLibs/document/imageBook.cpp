#include "stdafx.h"
#include "imageBook.hpp"
#include "commonLibs/document/imageVolume.hpp"
#include "imageCodecSupport.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "core/AppSettings.h"
#include <QSet>
#include "imagePartialDecoder.hpp"
#include "imageComposite.hpp"
#include "imageResolution.hpp"
#include "imagePerformance.hpp"
#include "imageZipRecovery.hpp"
#include "comicCache.hpp"
#include "pluginHost/imageArchiveTransport.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#include <QJsonDocument>
#include "UniqueLibs/qtArchivePassword.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QBuffer>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QDateTime>
#include <QScopeGuard>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <numeric>
#include <thread>
#include <tuple>
#include <QCoreApplication>
#include <Windows.h>

namespace
{
void InitializeImageCodecs()
{
    if (const auto Error = hc::document::PreloadBundledImageCodecs())
        QCoreApplication::instance()->setProperty("imageCodecLoadError", QString::number(Error));
}
} // namespace
Q_COREAPP_STARTUP_FUNCTION(InitializeImageCodecs)

namespace hc::document
{
namespace
{
// A single sequential archive session feeds a bounded queue. Only the
// consumer touches the growing QByteArray and incremental decoder.
class PageStreamBuffer
{
public:
    using Sink = std::function<void(const QByteArray&,bool)>;
    PageStreamBuffer(QByteArray& Bytes,Sink Publish) : bytes_(Bytes),publish_(std::move(Publish)) {}
    ~PageStreamBuffer(){finish();}
    bool Append(QByteArray Chunk,bool More,bool EnablePreview) {
        if(!EnablePreview || (!More && !worker_.joinable())) {
            bytes_+=Chunk;publish_(bytes_,More);return true;
        }
        if(!worker_.joinable())worker_=std::jthread([this]{consume();});
        std::unique_lock Lock(mutex_);
        changed_.wait(Lock,[this]{return queue_.size()<4 || failed_;});
        if(failed_)return false;
        queue_.emplace_back(std::move(Chunk),More);
        changed_.notify_all();return true;
    }
    bool Finish(){finish();return !failed_;}
private:
    void finish() {
        if(!worker_.joinable())return;
        {std::lock_guard Lock(mutex_);closed_=true;}
        changed_.notify_all();worker_.join();
    }
    void consume() noexcept {
        try {
            for(;;) {
                std::pair<QByteArray,bool> Chunk;
                {
                    std::unique_lock Lock(mutex_);
                    changed_.wait(Lock,[this]{return closed_ || !queue_.empty();});
                    if(queue_.empty())return;
                    Chunk=std::move(queue_.front());queue_.pop_front();changed_.notify_all();
                }
                bytes_+=Chunk.first;
                publish_(bytes_,Chunk.second);
            }
        } catch(...) {
            std::lock_guard Lock(mutex_);failed_=true;changed_.notify_all();
        }
    }
    QByteArray& bytes_;
    Sink publish_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::pair<QByteArray,bool>> queue_;
    bool closed_=false,failed_=false;
    std::jthread worker_;
};
storage::Error Error(const char *Code)
{
    return {storage::ErrorCategory::InvalidRequest, Code, {"image-book"}};
}
bool Ignored(const QString &Path)
{
    for (const auto &Part : Path.split('/'))
        if (Part.startsWith('.') || Part.compare("__MACOSX", Qt::CaseInsensitive) == 0 ||
            Part.compare("Thumbs.db", Qt::CaseInsensitive) == 0)
            return true;
    return false;
}
QString Revision(const QFileInfo &Info)
{
    return QString::number(Info.size()) + ":" + QString::number(Info.lastModified().toMSecsSinceEpoch());
}
QString Revision(const QString &Path)
{
    return Revision(QFileInfo(Path));
}
// Index the first level with sibling folders. Common enclosing folders and
// page subfolders inside each chapter do not create extra chapter stops.
void IndexArchiveChapters(ImageBook& Book)
{
    QHash<QString, QStringList> Folders;
    QStringList Longest;
    for (const auto& Page : std::as_const(Book.pages_)) {
        const auto End = Page.name_.lastIndexOf('/');
        if (End < 0) continue;
        const auto Parent = Page.name_.left(End);
        if (Folders.contains(Parent)) continue;
        auto Parts = Parent.split('/');
        if (Parts.size() > Longest.size()) Longest = Parts;
        Folders.insert(Parent, std::move(Parts));
    }
    auto Depth = Longest.size();
    for (const auto& Parts : std::as_const(Folders)) {
        for (qsizetype I = 0; I < qMin(Depth, Parts.size()); ++I) {
            if (Parts[I] != Longest[I]) { Depth = I; break; }
        }
    }
    if (Depth == Longest.size()) return;
    QString Previous;
    for (int I = 0; I < Book.pages_.size(); ++I) {
        const auto& Name = Book.pages_[I].name_;
        const auto Parent = Folders.constFind(Name.left(Name.lastIndexOf('/')));
        if (Parent == Folders.cend() || Parent->size() <= Depth) continue;
        const auto& Chapter = Parent->at(Depth);
        if (Chapter != Previous) Book.chapterStarts_.append(I);
        Previous = Chapter;
    }
}
// Gives PageOrder::Compare its order for thousands of pages. Names in the same folders
// differ in the last part only, so each folder is compared once and files by their keys.
void SortPages(QList<ImagePage>& Pages, const PageOrder& Order)
{
    struct Item { int folder_; QCollatorSortKey name_; qsizetype index_; };
    QHash<QString, int> Ranks;
    std::vector<Item> Items;
    Items.reserve(std::size_t(Pages.size()));
    QStringList Folders;
    for (qsizetype I = 0; I < Pages.size(); ++I) {
        const auto& Name = Pages.at(I).name_;
        const auto File = Name.lastIndexOf('/') + 1;
        auto Folder = Ranks.constFind(Name.left(File));
        if (Folder == Ranks.cend()) {
            Folder = Ranks.insert(Name.left(File), int(Folders.size()));
            Folders << Folder.key();
        }
        Items.push_back({Folder.value(), Order.FileKey(Name.mid(File)), I});
    }
    QList<int> Rank(Folders.size()), Sorted(Folders.size());
    std::iota(Sorted.begin(), Sorted.end(), 0);
    std::sort(Sorted.begin(), Sorted.end(), [&](int A, int B) { return Order.Compare(Folders.at(A), Folders.at(B)) < 0; });
    for (int I = 0; I < Sorted.size(); ++I) Rank[Sorted.at(I)] = I;
    for (auto& Item : Items) Item.folder_ = Rank.at(Item.folder_);
    std::sort(Items.begin(), Items.end(), [&](const Item& A, const Item& B) {
        if (A.folder_ != B.folder_) return A.folder_ < B.folder_;
        if (const auto C = A.name_.compare(B.name_)) return C < 0;
        const auto &Left = Pages.at(A.index_), &Right = Pages.at(B.index_);
        return Left.name_ != Right.name_ ? Left.name_ < Right.name_ : Left.ordinal_ < Right.ordinal_;
    });
    QList<ImagePage> Out;
    Out.reserve(Pages.size());
    for (const auto& Item : Items) Out << std::move(Pages[Item.index_]);
    Pages = std::move(Out);
}
bool IsTiff(const QString& Name)
{
    const auto Suffix = QFileInfo(Name).suffix().toLower();
    return Suffix == "tif" || Suffix == "tiff";
}
// Waits while the reader is waiting for a page of this book.
std::optional<storage::Error> YieldToReader(const ImageBook& Book, const storage::OperationContext& Context)
{
    for (;;) {
        if (auto Stop = Context.Check({"image-book"})) return Stop;
        if (Book.pageRequests_ <= 0) return {};
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}
// Counts the pages as far as the received prefix describes the whole directory
// chain. Zero means that more bytes, or the regular decoder, have to decide.
int TiffPages(const QByteArray& Bytes)
{
    const bool Little = Bytes.startsWith(QByteArrayView("II\x2a\0", 4));
    if (!Little && !Bytes.startsWith(QByteArrayView("MM\0\x2a", 4))) return 0;
    const auto Number = [&](qint64 At, int Size) -> qint64 {
        if (At < 0 || At + Size > Bytes.size()) return -1;
        const auto* Data = Bytes.constData() + At;
        if (Size == 2) return Little ? qFromLittleEndian<quint16>(Data) : qFromBigEndian<quint16>(Data);
        return Little ? qFromLittleEndian<quint32>(Data) : qFromBigEndian<quint32>(Data);
    };
    int Pages = 0;
    for (auto At = Number(4, 4); At > 0;) {
        const auto Fields = Number(At, 2);
        if (Fields <= 0) return 0;
        const auto Next = Number(At + 2 + Fields * 12, 4);
        ++Pages;
        if (Next == 0) return Pages;
        // Writers append directories. Anything else may be a loop.
        if (Next <= At) return 0;
        At = Next;
    }
    return 0;
}
// Subpages of the TIFF pages in order. Whole pages are neither decoded nor kept,
// and one session serves neighbours, so the reader's own session is untouched.
storage::Result<QList<int>> CountSubpages(const std::shared_ptr<ImageBook>& Book, const storage::OperationContext& Context)
{
    QList<int> Counts(Book->pages_.size(), 1);
    std::unique_ptr<plugins::IArchiveReadSession> Session;
    int LastPage = -1;
    for (int Index = 0; Index < Book->pages_.size(); ++Index) {
        const auto& Page = Book->pages_.at(Index);
        if (!IsTiff(Page.name_)) continue;
        if (auto Stop = YieldToReader(*Book, Context)) return *Stop;
        if (!Book->archive_) {
            QImageReader Reader(Page.file_);
            Counts[Index] = qMax(1, Reader.imageCount());
            continue;
        }
        if (Page.recoveredMethod_ < 0 && (!Session || Index > LastPage)) {
            std::vector<std::uint32_t> Ordinals{Page.ordinal_};
            LastPage = Index;
            for (int I = Index + 1; I < Book->pages_.size() && !Page.entry_.encrypted_ && Ordinals.size() < 128; ++I) {
                const auto& Next = Book->pages_.at(I);
                if (Next.entry_.encrypted_ || Next.ordinal_ <= Ordinals.back()) break;
                LastPage = I;
                if (IsTiff(Next.name_)) Ordinals.push_back(Next.ordinal_);
            }
            auto Inner = Context;
            Inner.contentCache_ = Book->CachePolicy();
            auto Opened = Book->archive_->OpenReadSession(Book->path_.toUtf8().toStdString(), std::move(Ordinals), std::move(Inner));
            if (Opened.HasValue()) Session = std::move(Opened.Value());
            else Session.reset();
        }
        QByteArray Bytes;
        int Pages = 0;
        bool Complete = false;
        while (Session && !Pages && !Complete) {
            auto Chunk = Session->Read(Page.ordinal_, 256 * 1024, Context);
            if (!Chunk.HasValue() || (Chunk.Value().bytes_.empty() && !Chunk.Value().eof_)) { Session.reset(); break; }
            const auto& Data = Chunk.Value().bytes_;
            Bytes.append(reinterpret_cast<const char*>(Data.data()), qsizetype(Data.size()));
            Complete = Chunk.Value().eof_;
            Pages = TiffPages(Bytes);
            if (auto Stop = YieldToReader(*Book, Context)) return *Stop;
        }
        if (!Pages && !Complete) {
            // Backends without entry streams and recovered members take the regular route.
            auto Content = ReadImagePage(Book, Index, Context);
            if (auto Stop = Context.Check({"image-book"})) return *Stop;
            if (!Content.HasValue()) continue;
            Bytes = std::move(Content.Value().bytes_);
        }
        if (!Pages) {
            QBuffer Buffer(&Bytes);
            Buffer.open(QIODevice::ReadOnly);
            QImageReader Reader(&Buffer);
            Pages = Reader.imageCount();
        }
        Counts[Index] = qMax(1, Pages);
    }
    return Counts;
}
// The headers of a RAR archive are spread over the whole file, so its list takes
// one round trip per page. The front of the file already holds the first page.
void ShowFront(const ImageBook& Book, storage::OperationContext Context, const std::function<bool(const QString&)>& IsPage,
               const std::function<void(QImage)>& Show, QSize Bounds)
{
    constexpr std::uint64_t Look = 4 * 1024 * 1024, Largest = 64 * 1024 * 1024;
    ImageTraceSpan Trace("comic.front", Book.path_);
    const auto Front = std::make_shared<ImageBook>();
    Front->path_ = Book.path_;
    Front->revision_ = Book.revision_;
    Front->archive_ = Book.archive_;
    Front->remote_ = true;
    Front->private_ = Book.private_.load();
    Front->revisionChecked_ = Book.revisionChecked_;
    Front->frontBytes_ = Look;
    plugins::ConfigureImagePreviewRead(Context);
    Context.interactionPrompt_ = {}; Context.interactionStart_ = {}; Context.reportProgress_ = {};
    Context.contentCache_ = Front->CachePolicy();
    std::uint64_t End = 0;
    {
        auto Listing = Front->archive_->Enumerate(Front->path_.toUtf8().toStdString(), false, Context);
        if (!Listing.HasValue()) return;
        std::uint64_t Packed = 0;
        for (std::uint32_t Ordinal = 0;;) {
            auto Batch = Listing.Value()->Next(256, Context);
            if (!Batch.HasValue()) return;
            for (auto& Entry : Batch.Value().entries_) {
                Packed += Entry.packedSize_;
                const auto Name = QString::fromUtf8(Entry.name_).replace('\\', '/');
                if (!Entry.directory_ && IsPage(Name)) {
                    if (Front->pages_.isEmpty()) End = Packed;
                    ImagePage Page;
                    Page.name_ = Name; Page.ordinal_ = Ordinal; Page.entry_ = std::move(Entry);
                    Front->pages_ << Page;
                }
                ++Ordinal;
            }
            if (Batch.Value().end_) break;
        }
    }
    if (Front->pages_.isEmpty() || Front->pages_.first().entry_.encrypted_ || End > Largest) return;
    // Archives in reading order only. Otherwise the first page may lie anywhere.
    const auto First = Front->pages_.first();
    PageOrder Order;
    for (const auto& Page : std::as_const(Front->pages_)) Order.Add(Page.name_);
    SortPages(Front->pages_, Order);
    if (Front->pages_.first().ordinal_ != First.ordinal_) return;
    Front->pages_ = {First};
    Front->frontBytes_ = std::max(Look, End + 1024 * 1024);
    auto Content = ReadImagePage(Front, 0, Context, {}, {}, Bounds);
    if (Content.HasValue() && !Context.stopToken_.stop_requested() && !Content.Value().image_.isNull()) Show(std::move(Content.Value().image_));
}
// A reader that continues elsewhere in the book must not see its first page.
bool ContinuesElsewhere(const ImageBook& Book)
{
    AppSettings Settings;
    QFile History(hc::defaults::edit::ImageReadingFile(QFileInfo(Settings.fileName()).absolutePath()));
    if (!History.open(QIODevice::ReadOnly)) return false;
    const auto Entry = QJsonDocument::fromJson(History.readAll()).object()[Book.path_].toObject();
    return Entry["revision"].toString() == Book.revision_ && Entry["page"].toInt() > 0;
}
} // namespace
QImage ReadFrontImage(const QString& Path, QSize Bounds)
{
    const auto Entries = zipRecovery::Scan(Path, {});
    if (!Entries.HasValue()) return {};
    for (const auto& Entry : Entries.Value()) {
        if (Ignored(Entry.name_) || !IsImageFile(Entry.name_)) continue;
        const auto Page = zipRecovery::Read(Path, Entry, {});
        if (!Page.HasValue() || !Page.Value().warning_.isEmpty()) return {};
        auto Image = ImagePartialDecoder::DecodeCompletePreview(Page.Value().bytes_, Bounds);
        if (!Image.isNull()) return Image;
        QBuffer Buffer;
        Buffer.setData(Page.Value().bytes_);
        Buffer.open(QIODevice::ReadOnly);
        QImageReader Reader(&Buffer);
        Reader.setAutoTransform(true);
        return Reader.read();
    }
    return {};
}
std::optional<storage::ContentCachePolicy> ImageBook::CachePolicy() const
{
    if (!remote_) return {};
    storage::ContentCachePolicy Policy;
    Policy.privateReading_ = private_;
    Policy.frontBytes_ = frontBytes_;
    return Policy;
}
bool ImageBook::Unchanged()
{
    // The worker holds a remote archive open without write sharing. Asking the
    // server around every page would cost more than reading the page itself.
    std::lock_guard Lock(revisionMutex_);
    const auto Now = std::chrono::steady_clock::now();
    if (remote_ && Now - revisionChecked_ < std::chrono::seconds(2)) return true;
    if (Revision(path_) != revision_) return false;
    revisionChecked_ = Now;
    return true;
}
QSize PageDecodeSize(QSize Page, QSize Display)
{
    if (Page.isEmpty()) return {};
    double Scale = 1;
    if (Display.width() > 0) Scale = qMin(Scale, double(Display.width()) / Page.width());
    if (Display.height() > 0) Scale = qMin(Scale, double(Display.height()) / Page.height());
    // The pixels of one extremely long strip stay within half of the reader's page cache.
    constexpr double Pixels = 48. * 1024 * 1024;
    Scale = qMin(Scale, std::sqrt(Pixels / (double(Page.width()) * Page.height())));
    if (Scale >= 1) return Page;
    return QSize(int(std::ceil(Page.width() * Scale)), int(std::ceil(Page.height() * Scale))).boundedTo(Page);
}
QStringList ImageExtensions()
{
    return SupportedImageExtensions();
}
bool IsImageFile(const QString &Path)
{
    return ImageExtensions().contains(QFileInfo(Path).suffix().toLower());
}
bool IsImageBook(const QString &Path)
{
    return plugins::ImageArchiveKindForPath(Path) != plugins::ImageArchiveKind::None;
}
storage::Result<std::shared_ptr<ImageBook>> OpenImageBook(const QString &Path, storage::OperationContext Context, bool ExpandTiff,
                                                          std::function<void(QImage)> Front, QSize FrontBounds)
{
    if (!Context.passwordPrompt_)
        Context.passwordPrompt_ = plugins::PromptArchivePassword;
    if (auto Stop = Context.Check({"image-book"}))
        return *Stop;
    const QFileInfo Info(Path);
    if (!Info.exists())
        return Error("image-book-not-found");
    auto Book = std::make_shared<ImageBook>();
    const auto ArchiveKind = Info.isDir() ? plugins::ImageArchiveKind::None : plugins::ImageArchiveKindForPath(Path);
    Book->path_ = Info.isDir() || ArchiveKind != plugins::ImageArchiveKind::None ? Info.absoluteFilePath() : Info.absolutePath();
    Book->title_ = QFileInfo(Book->path_).completeBaseName();
    Book->revision_ = Revision(Book->path_);
    Book->revisionChecked_ = std::chrono::steady_clock::now();
    Book->remote_ = ArchiveKind != plugins::ImageArchiveKind::None
        && storage::native::ServerLocation({storage::LocatorKind::Local, Book->path_.toStdString()});
    Book->private_ = Context.contentCache_ && Context.contentCache_->privateReading_;
    Context.contentCache_ = Book->CachePolicy();
    const auto Suffixes = ImageExtensions();
    // Most names of a book share one suffix.
    auto IsPage = [&Suffixes, Last = QString(), Known = false](const QString& Name) mutable {
        const auto Dot = Name.lastIndexOf('.');
        const auto Suffix = Dot < 0 ? QStringView() : QStringView(Name).mid(Dot + 1);
        if (Suffix != Last) {
            Last = Suffix.toString();
            Known = Suffixes.contains(Last.toLower());
        }
        return Known && !Ignored(Name);
    };
    if (ArchiveKind == plugins::ImageArchiveKind::None)
    {
        const QDir Dir(Book->path_);
        for (const auto &Entry : Dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot))
        {
            if (auto Stop = Context.Check({"image-book"}))
                return *Stop;
            if (IsPage(Entry.fileName()))
            {
                ImagePage Page;
                Page.file_ = Entry.absoluteFilePath();
                Page.name_ = Entry.fileName();
                Page.sourceRevision_ = Revision(Entry);
                Page.id_ = Page.name_ + ":" + Page.sourceRevision_;
                Book->pages_ << Page;
            }
        }
    }
    else
    {
        const auto EndpointBytes=QByteArray::fromBase64(qgetenv("HC_IMAGE_ARCHIVE_BROKER"));const auto Endpoint=QJsonDocument::fromJson(EndpointBytes);
        if(!EndpointBytes.isEmpty()){
            if(!Endpoint.isObject()||Endpoint.object()["address"].toString().isEmpty()||Endpoint.object()["token"].toString().size()!=32)return Error("image-archive-endpoint");
            Book->archive_=plugins::MakeImageArchiveClient(Endpoint.object());
        } else Book->archive_ = plugins::MakeBuiltinImageArchiveBackend(ArchiveKind, Context.passwordPrompt_);
        if (!Book->archive_) return Error("image-book-backend-unavailable");
        // The broker keeps the catalog on its own side, where it outlives this process.
        const auto Enumerate = [&] {
            return EndpointBytes.isEmpty() ? plugins::EnumerateImageArchive(Book->archive_, Book->path_, Context)
                : Book->archive_->Enumerate(Book->path_.toUtf8().toStdString(), false, Context);
        };
        if (Front && Book->remote_ && QStringList{"rar", "cbr"}.contains(Info.suffix().toLower()) && !ContinuesElsewhere(*Book))
            ShowFront(*Book, Context, IsPage, Front, FrontBounds);
        // Another request may end the shared worker, and a connection may drop. Neither says
        // anything about the archive, so it must not be shown as a damaged one.
        const auto Passing = [](const storage::Error& E) {
            return E.category_ != storage::ErrorCategory::AccessDenied && (E.retryable_ || E.code_ == "cancelled");
        };
        int Restarts = 2;
        auto Listing = Enumerate();
        while (!Listing.HasValue() && Passing(Listing.Failure()) && Restarts-- > 0) {
            if (auto Stop = Context.Check({"image-book"})) return *Stop;
            Listing = Enumerate();
        }
        if (!Listing.HasValue()) {
            if(auto Stop=Context.Check({"image-book"}))return *Stop;
            if(!QStringList{"zip","cbz","zipx"}.contains(Info.suffix().toLower()) || Listing.Failure().category_==storage::ErrorCategory::AccessDenied
                || Passing(Listing.Failure()))return Listing.Failure();
            auto Recovered=zipRecovery::Scan(Book->path_,Context);if(!Recovered.HasValue())return Listing.Failure();
            for(const auto& E:Recovered.Value())if(IsPage(E.name_)){
                ImagePage Page;Page.name_=E.name_;Page.ordinal_=Book->pages_.size();Page.id_=Book->revision_+":recovered:"+QString::number(E.offset_);
                Page.recoveredOffset_=E.offset_;Page.recoveredPacked_=E.compressed_;Page.recoveredSize_=E.size_;Page.recoveredCrc_=E.crc_;Page.recoveredMethod_=E.method_;
                Book->pages_.append(Page);
            }
            if(Book->pages_.isEmpty())return Listing.Failure();
            Book->listingWarning_="image-recovery-partial-directory";
        }else {
        std::uint32_t Ordinal = 0;
        for (;;)
        {
            if(Context.reportProgress_)Context.reportProgress_({0,std::uint64_t(Ordinal),0,{},Book->path_.toStdString()});
            auto Batch = Listing.Value()->Next(4096, Context);
            if (!Batch.HasValue()) {
                if(auto Stop=Context.Check({"image-book"}))return *Stop;
                // The part read so far is not a damaged archive.
                if (Passing(Batch.Failure()) && Restarts-- > 0) {
                    Listing = Enumerate();
                    if (!Listing.HasValue()) return Listing.Failure();
                    Book->pages_.clear(); Ordinal = 0;
                    continue;
                }
                if(Book->pages_.isEmpty() || Passing(Batch.Failure()))return Batch.Failure();
                Book->listingWarning_=QString::fromStdString(Batch.Failure().code_);break;
            }
            for (auto &Entry : Batch.Value().entries_)
            {
                const auto Name = QString::fromUtf8(Entry.name_).replace('\\', '/');
                if (Entry.damaged_)
                    Book->listingWarning_ = "image-recovery-partial-directory";
                else if (!Entry.directory_ && IsPage(Name))
                {
                    ImagePage Page;
                    Page.name_ = Name;
                    Page.entry_ = std::move(Entry);
                    Page.ordinal_ = Ordinal;
                    Page.id_ = Book->revision_ + ":" + QString::number(Ordinal) + ":" + Name;
                    Book->pages_ << Page;
                }
                if (Ordinal == (std::numeric_limits<std::uint32_t>::max)())
                    return Error("image-book-ordinal-overflow");
                ++Ordinal;
            }
            if (Batch.Value().end_)
                break;
        }
        }
    }
    PageOrder Order;
    for (const auto& Page : std::as_const(Book->pages_)) Order.Add(Page.name_);
    SortPages(Book->pages_, Order);
    if (Order.HasFolders()) IndexArchiveChapters(*Book);
    if (Book->pages_.isEmpty())
        return Error("image-book-no-images");
    Book->subpagesPending_ = std::any_of(Book->pages_.cbegin(), Book->pages_.cend(), [](const auto& Page) { return IsTiff(Page.name_); });
    if (Book->subpagesPending_ && ExpandTiff) return ExpandImageBook(Book, Context);
    return Book;
}
// TIFF pages are document pages, not timed animation frames.
storage::Result<std::shared_ptr<ImageBook>> ExpandImageBook(const std::shared_ptr<ImageBook>& Book, storage::OperationContext Context)
{
    if (!Context.passwordPrompt_)
        Context.passwordPrompt_ = plugins::PromptArchivePassword;
    const auto Counts = CountSubpages(Book, Context);
    if (!Counts.HasValue()) return Counts.Failure();
    if (Book->archive_ && !Book->Unchanged()) return Error("image-book-changed");
    auto Out = std::make_shared<ImageBook>();
    Out->path_ = Book->path_;
    Out->revision_ = Book->revision_;
    Out->title_ = Book->title_;
    Out->listingWarning_ = Book->listingWarning_;
    Out->readingAnalysis_ = Book->readingAnalysis_;
    Out->archive_ = Book->archive_;
    Out->remote_ = Book->remote_;
    Out->private_ = Book->private_.load();
    for (int Index = 0; Index < Book->pages_.size(); ++Index) {
        const auto& Page = Book->pages_.at(Index);
        if (Index == Book->selectedPage_) Out->selectedPage_ = int(Out->pages_.size());
        Out->pages_ << Page;
        for (int Subpage = 1; Subpage < Counts.Value().at(Index); ++Subpage) {
            auto Sub = Page;
            Sub.subpage_ = Subpage;
            Sub.id_ += QString(":subpage=%1").arg(Subpage);
            Out->pages_ << Sub;
        }
    }
    if (!Book->chapterStarts_.isEmpty()) IndexArchiveChapters(*Out);
    return Out;
}
std::shared_ptr<ImageBook> DetectImageChapter(const QString& Path, storage::OperationContext Context)
{
    // A numbered photo or a date folder alone is insufficient. Avoid listing
    // any directory unless both the page and the volume look like a chapter.
    const QFileInfo File(Path);
    static const QRegularExpression PageNumber(R"(^[0-9]{1,9}$)");
    if (!PageNumber.match(File.completeBaseName()).hasMatch() || !IsImageFile(Path))
        return {};
    const auto Chapter = ParseVolume(File.dir().dirName(), true);
    if (std::get<0>(Chapter.position_) < 0)
        return {};

    auto Result = OpenImageBook(File.absolutePath(), Context, false);
    if (!Result.HasValue()) return {};
    auto Book = Result.Value();
    QSet<int> Numbers;
    for (int I = 0; I < Book->pages_.size(); ++I)
    {
        const auto& Page = Book->pages_.at(I);
        const auto Stem = QFileInfo(Page.name_).completeBaseName();
        if (!PageNumber.match(Stem).hasMatch()) continue;
        Numbers.insert(Stem.toInt());
        if (Page.file_.compare(Path, Qt::CaseInsensitive) == 0)
            Book->selectedPage_ = I;
    }
    // The selected file must itself belong to a run of at least three pages.
    if (Book->selectedPage_ < 0) return {};
    const int N = File.completeBaseName().toInt();
    for (int First = N - 2; First <= N; ++First)
        if (Numbers.contains(First) && Numbers.contains(First + 1) && Numbers.contains(First + 2))
            return Book;
    return {};
}

storage::Result<ImagePageContent> ReadImagePage(const std::shared_ptr<ImageBook> &Book, int Index,
                                                storage::OperationContext Context, std::function<void(QImage)> Preview,
                                                std::function<void(QSize)> Metadata,QSize DisplayBounds)
{
    ImageTraceSpan PageTrace("comic.readDecode", Book ? Book->path_ + "#" + QString::number(Index) : QString{});
    if (!Context.passwordPrompt_)
        Context.passwordPrompt_ = plugins::PromptArchivePassword;
    if (!Book || Index < 0 || Index >= Book->pages_.size())
        return Error("image-page-index");
    if (auto Stop = Context.Check({"image-book"}))
        return *Stop;
    Context.contentCache_ = Book->CachePolicy();
    ++Book->pageRequests_;
    const auto Finished = qScopeGuard([&] { --Book->pageRequests_; });
    const auto &Page = Book->pages_[Index];
    if (!Book->archive_ && Page.sourceRevision_ != Revision(Page.file_))
        return Error("image-page-changed");
    QString Path = Page.file_;
    std::unique_ptr<QTemporaryDir> Temp;
    QByteArray StreamBytes;
    ImagePartialDecoder Progressive;
    bool SizePublished = false;
    const auto Publish=[&](const QByteArray& Bytes, bool MoreInput){
        // Share the entry stream with decoding; metadata probing must not open
        // a second archive session or decode every page before showing a book.
        if (Metadata && !SizePublished && Page.subpage_ == 0 && !Context.stopToken_.stop_requested()) {
            QBuffer Header; Header.setData(Bytes); Header.open(QIODevice::ReadOnly);
            QImageReader Reader(&Header); Reader.setAutoTransform(true);
            if (const auto Size = Reader.effectiveSize(); Size.isValid()) {
                SizePublished = true; Metadata(Size);
            }
        }
        if(MoreInput && !Context.stopToken_.stop_requested())Progressive.Update(Bytes,Preview);
    };
    bool Streamed = false;
    QString Warning;
    if(Page.recoveredMethod_>=0){
        if(!Book->Unchanged())return Error("image-book-changed");
        auto Recovered=zipRecovery::Read(Book->path_,{Page.name_,Page.recoveredOffset_,Page.recoveredPacked_,Page.recoveredSize_,Page.recoveredCrc_,quint16(Page.recoveredMethod_)},Context);
        if(!Recovered.HasValue())return Recovered.Failure();
        StreamBytes=std::move(Recovered.Value().bytes_);Warning=Recovered.Value().warning_;Streamed=true;
    }
    PageStreamBuffer StreamBuffer(StreamBytes,Publish);
    if (Book->archive_ && !Streamed)
    {
        std::unique_lock<std::timed_mutex> Lock(Book->streamMutex_,std::defer_lock);
        {
            ImageTraceSpan WaitTrace("comic.streamWait", Book->path_ + "#" + QString::number(Index));
            while(!Lock.try_lock_for(std::chrono::milliseconds(10)))if(auto Stop=Context.Check({"image-book"}))return *Stop;
        }
        if (!Book->Unchanged())
            return Error("image-book-changed");
        const auto Advance=[&]{
            Book->nextStreamPage_=Index+1;
            // A session on a server is as good after a minute as at once. The broker drops it after two.
            if(Book->remote_)Book->streamAge_.start();
            if(Index>=Book->lastStreamPage_){Book->stream_.reset();Book->nextStreamPage_=-1;}
        };
        if(Page.subpage_==0){
            std::lock_guard SampleLock(Book->sampledMutex_);
            StreamBytes=Book->sampledPages_.take(Index);
        }
        const auto OpenSession=[&]()->storage::Result<storage::Unit>{
            Book->stream_.reset();Book->nextStreamPage_=-1;Book->streamPrivate_=Book->private_;
            std::vector<std::uint32_t> Ordinals{Page.ordinal_};Book->lastStreamPage_=Index;
            // Natural reading order may differ from archive order. Stop at an
            // inversion (or TIFF subpage); never skip an unread selected member.
            for(int I=Index+1;I<Book->pages_.size() && !Page.entry_.encrypted_ && Ordinals.size()<128;++I){
                if(Book->pages_[I].entry_.encrypted_ || Book->pages_[I].ordinal_<=Ordinals.back())break;
                Ordinals.push_back(Book->pages_[I].ordinal_);Book->lastStreamPage_=I;
            }
            ImageTraceSpan SessionTrace("comic.streamOpen", Book->path_ + "#" + QString::number(Index));
            auto Opened=Book->archive_->OpenReadSession(Book->path_.toUtf8().toStdString(),std::move(Ordinals),Context);
            if(!Opened.HasValue())return Opened.Failure();
            Book->stream_=std::move(Opened.Value());Book->streamAge_.start();
            return storage::Unit{};
        };
        storage::Result<storage::Unit> Session=storage::Unit{};
        bool Continued=false;
        if(!StreamBytes.isEmpty()){
            // Reads follow increasing ordinals, so an open session may skip this page.
            if(Book->stream_ && Book->nextStreamPage_==Index)Advance();
            Publish(StreamBytes,false);Streamed=true;
        }
        else if(!Book->stream_ || Book->nextStreamPage_!=Index || Book->streamAge_.elapsed()>(Book->remote_?90000:5000)
            || Book->streamPrivate_!=Book->private_)Session=OpenSession();
        else Continued=true;
        if (!Streamed && Session.HasValue())
        {
            bool Received=false;
            // Small first pieces let a slow source show something early.
            std::size_t Piece = 192 * 1024;
            for (;;)
            {
                auto Chunk = Book->stream_->Read(Page.ordinal_, std::exchange(Piece, std::size_t(plugins::ImageArchivePayload)), Context);
                if (!Chunk.HasValue()){
                    Book->stream_.reset();Book->nextStreamPage_=-1;
                    if(auto Stop=Context.Check({"image-book"}))return *Stop;
                    // The session was opened for an earlier page and may have ended since, for example with
                    // its worker. This page has failed only when a session of its own fails as well.
                    if(!Received && std::exchange(Continued,false)){
                        Session=OpenSession();
                        if(!Session.HasValue())return Session.Failure();
                        Piece=192*1024;continue;
                    }
                    // A read that ran out of time is not a damaged page of which this much can be shown.
                    if(!Received || Chunk.Failure().category_!=storage::ErrorCategory::Unavailable || Chunk.Failure().retryable_)return Chunk.Failure();
                    Warning=QString::fromStdString(Chunk.Failure().code_);break;
                }
                const auto &Data = Chunk.Value().bytes_;
                Received |= !Data.empty();
                if(!StreamBuffer.Append(QByteArray(reinterpret_cast<const char*>(Data.data()),qsizetype(Data.size())),
                    !Chunk.Value().eof_,bool(Preview)||bool(Metadata))) {
                    Book->stream_.reset();Book->nextStreamPage_=-1;return Error("image-page-buffer");
                }
                if (Chunk.Value().eof_)
                    break;
                if (Data.empty())
                    return Error("image-page-incomplete");
            }
            Advance();
            Streamed = true;
        }
        else if (!Streamed)
        {
            if (Session.Failure().category_ != storage::ErrorCategory::Unsupported)
                return Session.Failure();
            Temp=std::make_unique<QTemporaryDir>();
            if (!Temp->isValid())
                return Error("image-page-temp");
            Path = Temp->filePath("page.bin");
            auto Extracted = Book->archive_->Extract(Book->path_.toUtf8().toStdString(), Page.entry_,
                                                     Path.toUtf8().toStdString(), Context);
            if (!Extracted.HasValue())
                return Extracted.Failure();
        }
    }
    if(!StreamBuffer.Finish())return Error("image-page-buffer");
    QFile File(Path);
    if (!Streamed && !File.open(QIODevice::ReadOnly))
        return Error("image-page-open");
    ImagePageContent Content;
    Content.bytes_ = std::move(StreamBytes);Content.warning_=Warning;
    while (!Streamed && !File.atEnd())
    {
        if (auto Stop = Context.Check({"image-book"}))
            return *Stop;
        const auto Chunk = File.read(256 * 1024);
        if (Chunk.isEmpty() && !File.atEnd())
            return Error("image-page-read");
        Content.bytes_ += Chunk;Publish(Content.bytes_, !File.atEnd());
    }
    if (File.error() != QFileDevice::NoError)
        return Error("image-page-read");
    QBuffer Buffer(&Content.bytes_);
    Buffer.open(QIODevice::ReadOnly);
    QImageReader Reader(&Buffer);
    Reader.setAutoTransform(true);
    Content.animated_ = Reader.supportsAnimation() && Reader.imageCount() != 1;
    if (Page.subpage_ && !Reader.jumpToImage(Page.subpage_))
        return Error("image-subpage");
    if (Metadata && !SizePublished && Reader.effectiveSize().isValid()) Metadata(Reader.effectiveSize());
    {
        ImageTraceSpan DecodeTrace("comic.decode", Book->path_ + "#" + QString::number(Index));
        DecodeTrace.AddBytes(Content.bytes_.size());
        if((Preview || DisplayBounds.isValid()) && Page.subpage_==0) {
            QSize Original;
            const auto Whole = Reader.effectiveSize();
            const auto Detailed = PageDecodeSize(Whole, DisplayBounds * DisplayDecodeReserve);
            if (Preview && DisplayBounds.isValid())
                if (auto Quick = ImagePartialDecoder::DecodeQuickPreview(Content.bytes_, PageDecodeSize(Whole, DisplayBounds), Detailed); !Quick.isNull())
                    Preview(std::move(Quick));
            auto Scaled = ImagePartialDecoder::DecodeCompletePreview(Content.bytes_, DisplayBounds.isValid() ? Detailed : QSize(1024, 1024), &Original);
            if (!Scaled.isNull()) {
                if (Preview) Preview(Scaled);
                if (DisplayBounds.isValid() && Original.isValid() && Original != Scaled.size()) {
                    Content.originalSize_ = Original;
                    Content.image_ = std::move(Scaled);
                }
            }
        }
        if(auto Stop=Context.Check({"image-book"}))return *Stop;
        if (Content.image_.isNull()) {
            const auto Size = Reader.effectiveSize();
            if (Page.subpage_ == 0 && Reader.format() == "png" &&
                qint64(Size.width()) * Size.height() >= 16 * 1024 * 1024)
                Content.image_ = DecodeCapturedOriginal(Content.bytes_, Size, &Content.fileBacked_);
            else Content.image_ = Reader.read();
        }
    }
    Content.format_ = QString::fromLatin1(Reader.format());
    qsizetype BrokenScan = -1;
    if(Content.bytes_.startsWith(QByteArray("\xff\xd8",2)) && !HasCompleteJpeg(Content.bytes_, &BrokenScan)) {
        Content.warning_="image-jpeg-incomplete";
        if (Content.image_.isNull())
            Content.image_ = ImagePartialDecoder::RecoverJpeg(Content.bytes_, BrokenScan);
    }
    if(Content.image_.isNull()){
        if (const auto* Code = PhotoshopCompositeError(Content.bytes_)) return Error(Code);
        Content.image_=ImagePartialDecoder::Decode(Content.bytes_);
        if(Content.image_.isNull())return Error("image-page-decode");
        Content.warning_="image-page-partial-preview";
    }
    if (auto Stop = Context.Check({"image-book"}))
        return *Stop;
    if (Book->archive_ ? !Book->Unchanged() : Page.sourceRevision_ != Revision(Page.file_))
        return Error("image-page-changed");
    return Content;
}
QStringList NextImageBooks(const QString &Path, int Direction, std::stop_token Stop)
{
    const QFileInfo Current(Path);
    AdjacentVolumes Volumes(Current.isDir() ? Current.fileName() : Current.completeBaseName(), Direction);
    if (!Volumes.Valid()) return {};
    for (const auto &Entry : Current.dir().entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot))
    {
        if (Stop.stop_requested())
            return {};
        if (!Entry.isDir() && !IsImageBook(Entry.fileName()))
            continue;
        Volumes.Consider(Entry.isDir() ? Entry.fileName() : Entry.completeBaseName(), Entry.absoluteFilePath());
    }
    return Volumes.Paths();
}
} // namespace hc::document

namespace hc::document {
static QString analysisRevision(const ImageBook& Book)
{
    hc::crypto::Sha256 Hash;
    Hash.AddData(Book.revision_.toUtf8());
    if (!Book.archive_)
        for (const auto& Page : Book.pages_)
            Hash.AddData(Page.id_.toUtf8());
    return QString::fromLatin1(Hash.Result().toHex());
}
ImageReadingAnalysis CachedImageBookAnalysis(const ImageBook& Book, const QJsonObject& Cached)
{
    const int Mode = Cached["mode"].toInt(-1);
    // A complete look that could not decide is an answer too; it keeps its reason.
    const bool Undecided = Mode == -1 && Cached["reason"].toString() == "ambiguous-content";
    if (Cached["version"].toInt() != ImageReadingAnalysis::Version || (Mode != 1 && Mode != 2 && !Undecided)
        || Cached["revision"].toString() != analysisRevision(Book))
        return {};
    ImageReadingAnalysis Analysis;
    Analysis.mode_ = Mode;
    Analysis.samples_ = Cached["samples"].toInt();
    Analysis.longPages_ = Cached["longPages"].toInt();
    Analysis.joinedEdges_ = Cached["joinedEdges"].toInt();
    Analysis.confidence_ = Cached["confidence"].toDouble();
    Analysis.longFlowShare_ = Cached["longFlowShare"].toDouble();
    Analysis.reason_ = Cached["reason"].toString();
    Analysis.revision_ = Cached["revision"].toString();
    Analysis.cached_ = true;
    return Analysis;
}
bool CanSampleMarks(const ImageBook& Book)
{
    return !Book.remote_ && !Book.frontBytes_ &&
        (!Book.archive_ || QStringList{"zip", "cbz"}.contains(QFileInfo(Book.path_).suffix().toLower())) &&
        !storage::native::NetworkLocation({storage::LocatorKind::Local, Book.path_.toStdString()});
}

bool CanSurveyMarks(const ImageBook& Book)
{
    if (CanSampleMarks(Book)) return true;
    return Book.remote_ && !Book.private_ && !Book.frontBytes_ && Book.archive_ &&
        QStringList{"zip", "cbz"}.contains(QFileInfo(Book.path_).suffix().toLower()) &&
        ComicCacheLimit() > std::uint64_t(qMax<qint64>(0, QFileInfo(Book.path_).size()));
}

namespace
{
// 독자의 순차 읽기 위치와 암호 대화상자를 건드리지 않고 정한 장을 차례로 읽는다.
class PageSampler
{
public:
    PageSampler(std::shared_ptr<ImageBook> Book, QList<int> Pages, qint64 Budget, storage::OperationContext Context)
        : book_(std::move(Book)), pages_(std::move(Pages)), budget_(Budget), context_(std::move(Context))
    {
        context_.contentCache_ = book_->CachePolicy();
    }
    bool Finished() const { return next_ >= pages_.size() || budget_ <= 0 || book_->private_ || context_.stopToken_.stop_requested(); }
    void Extend(std::chrono::seconds Time) { context_.deadline_ = std::chrono::steady_clock::now() + Time; }
    std::optional<watermark::MarkSample> Read()
    {
        const int At = next_++, Index = pages_.at(At);
        const auto& Page = book_->pages_.at(Index);
        if (YieldToReader(*book_, context_) || Page.entry_.encrypted_ || Page.recoveredMethod_ >= 0 || Page.subpage_) return {};
        auto Bytes = book_->archive_ ? member(At, Page) : file(Page);
        if (Bytes.isEmpty() || YieldToReader(*book_, context_)) return {};
        if (Bytes.startsWith(QByteArrayView("\xff\xd8", 2)) && !HasCompleteJpeg(Bytes)) return {};
        QBuffer Buffer(&Bytes);
        Buffer.open(QIODevice::ReadOnly);
        QImageReader Reader(&Buffer);
        Reader.setAutoTransform(true);
        const auto Size = Reader.effectiveSize();
        if (!Size.isValid() || qint64(Size.width()) * Size.height() > 24000000 ||
            (Reader.supportsAnimation() && Reader.imageCount() != 1)) return {};
        // 큰 장 하나로 나머지 표본의 자리가 모자라지 않게 한다.
        if (qint64(Size.width()) * Size.height() > 4000000)
            Reader.setScaledSize(Size.scaled(1500, 2000, Qt::KeepAspectRatio));
        auto Image = Reader.read();
        if (Image.isNull() || context_.Check({"image-book"})) return {};
        return watermark::MarkSample{Index, std::move(Image), Size};
    }

private:
    QByteArray member(int At, const ImagePage& Page)
    {
        if (!book_->Unchanged() || Page.entry_.size_ > quint64(budget_)) { session_.reset(); return {}; }
        if (!session_ || At > last_) {
            // 장마다 압축을 다시 열지 않도록 이어지는 장을 묶는다.
            std::vector<std::uint32_t> Ordinals{Page.ordinal_};
            last_ = At;
            for (int I = At + 1; I < pages_.size() && Ordinals.size() < 128; ++I) {
                const auto& Next = book_->pages_.at(pages_.at(I));
                if (Next.entry_.encrypted_ || Next.ordinal_ <= Ordinals.back()) break;
                Ordinals.push_back(Next.ordinal_);
                last_ = I;
            }
            auto Opened = book_->archive_->OpenReadSession(book_->path_.toUtf8().toStdString(), std::move(Ordinals), context_);
            session_.reset();
            if (!Opened.HasValue()) return {};
            session_ = std::move(Opened.Value());
        }
        QByteArray Bytes;
        while (budget_ > 0 && !YieldToReader(*book_, context_)) {
            const auto Limit = int(qMin<qint64>(65536, budget_));
            auto Chunk = session_->Read(Page.ordinal_, Limit, context_);
            if (!Chunk.HasValue()) break;
            const auto& Data = Chunk.Value().bytes_;
            if (Data.size() > size_t(Limit)) { budget_ = 0; break; }
            budget_ -= Data.size();
            Bytes.append(reinterpret_cast<const char*>(Data.data()), qsizetype(Data.size()));
            if (Chunk.Value().eof_) return Bytes;
            if (Data.empty()) break;
        }
        session_.reset();
        return {};
    }
    QByteArray file(const ImagePage& Page)
    {
        QFile File(Page.file_);
        if (!File.open(QIODevice::ReadOnly) || File.size() > budget_ || Revision(Page.file_) != Page.sourceRevision_) return {};
        QByteArray Bytes;
        while (budget_ > 0 && !File.atEnd() && !YieldToReader(*book_, context_)) {
            const auto Part = File.read(qMin<qint64>(65536, budget_));
            if (Part.isEmpty()) break;
            budget_ -= Part.size();
            Bytes += Part;
        }
        return File.atEnd() && File.error() == QFileDevice::NoError ? Bytes : QByteArray();
    }

    std::shared_ptr<ImageBook> book_;
    QList<int> pages_;
    int next_ = 0, last_ = -1;
    qint64 budget_;
    storage::OperationContext context_;
    std::unique_ptr<plugins::IArchiveReadSession> session_;
};

QList<watermark::MarkSample> SpreadSamples(const std::shared_ptr<ImageBook>& Book, const QList<int>& From, int Most,
                                           std::stop_token Stop)
{
    QList<watermark::MarkSample> Samples;
    const int Count = qMin(Most, int(From.size()));
    if (Count < 2) return Samples;
    QList<int> Pages;
    for (int I = 0; I < Count; ++I) Pages.append(From.at(int(I * (From.size() - 1) / (Count - 1))));
    storage::OperationContext Context;
    Context.stopToken_ = Stop;
    Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    qint64 Memory = 256 * 1024 * 1024;
    for (PageSampler Reader(Book, std::move(Pages), 96 * 1024 * 1024, Context); !Reader.Finished();) {
        auto Sample = Reader.Read();
        if (!Sample || Sample->image_.sizeInBytes() > Memory) continue;
        Memory -= Sample->image_.sizeInBytes();
        Samples.append(std::move(*Sample));
    }
    return Samples;
}
}

QList<watermark::MarkSample> ReadMarkSamples(const std::shared_ptr<ImageBook>& Book, std::stop_token Stop)
{
    if (!Book || Book->pages_.size() < 4 || !CanSurveyMarks(*Book)) return {};
    QList<int> Pages(Book->pages_.size());
    std::iota(Pages.begin(), Pages.end(), 0);
    return SpreadSamples(Book, Pages, 16, Stop);
}

MarkSurvey SurveyMarks(const std::shared_ptr<ImageBook>& Book, const QList<watermark::Mark>& Known, std::stop_token Stop)
{
    MarkSurvey Result;
    if (!Book || !CanSurveyMarks(*Book)) return Result;
    // 아주 긴 합본은 앞쪽 600장만 본다. 드문 표식도 그 안에서 여러 번 되풀이된다.
    QList<int> Pages(qMin<qsizetype>(600, Book->pages_.size()));
    std::iota(Pages.begin(), Pages.end(), 0);
    storage::OperationContext Context;
    Context.stopToken_ = Stop;
    QList<watermark::MarkTrace> Traces;
    size_t Memory = 0;
    PageSampler Reader(Book, std::move(Pages), qint64(1024) * 1024 * 1024, Context);
    while (!Reader.Finished() && Memory < 128 * 1024 * 1024) {
        Reader.Extend(std::chrono::seconds(20));
        const auto Page = Reader.Read();
        if (!Page) continue;
        Traces.append(watermark::TracePage(*Page, Stop));
        Memory += Traces.back().codes_.size();
    }
    Result.marks_ = watermark::LearnRare(Traces, Known, [&](const QList<int>& From, int Most) { return SpreadSamples(Book, From, Most, Stop); }, Stop);
    Result.complete_ = !Book->private_ && !Stop.stop_requested();
    return Result;
}

QList<int> MarkChapters(const ImageBook& Book)
{
    // 되풀이되는지 알 수 있을 만큼은 모은다. 짧은 화는 뒤의 화와 함께 배운다.
    constexpr int Least = 12;
    if (!CanSurveyMarks(Book)) return {};
    QList<int> Starts;
    for (const int Start : Book.chapterStarts_)
        if (Starts.isEmpty()) Starts.append(0);
        else if (Start - Starts.last() >= Least && Book.pages_.size() - Start >= Least) Starts.append(Start);
    return Starts.size() > 1 ? Starts : QList<int>{};
}

MarkSurvey SurveyChapter(const std::shared_ptr<ImageBook>& Book, int First, const QList<watermark::Mark>& Known, std::stop_token Stop)
{
    MarkSurvey Result;
    if (!Book) return Result;
    const auto Starts = MarkChapters(*Book);
    const auto At = Starts.indexOf(First);
    if (At < 0) return Result;
    const int End = At + 1 < Starts.size() ? Starts.at(At + 1) : int(Book->pages_.size());
    QList<int> Pages(qMin(600, End - First));
    std::iota(Pages.begin(), Pages.end(), First);
    auto Found = watermark::LearnChapter(Pages, Known, [&](const QList<int>& From, int Most) { return SpreadSamples(Book, From, Most, Stop); }, Stop);
    Result.marks_ = std::move(Found.marks_);
    Result.origins_ = std::move(Found.origins_);
    Result.complete_ = !Book->private_ && !Stop.stop_requested();
    return Result;
}

ImageReadingAnalysis InspectImageBook(const std::shared_ptr<ImageBook>& Book, storage::OperationContext Context)
{
    if (!Book || Book->pages_.size() < 8 || Context.stopToken_.stop_requested()) return {};
    ImageTraceSpan Trace("comic.classify", Book->path_);
    QElapsedTimer Clock;
    Clock.start();
    const auto Identity = analysisRevision(*Book);
    // Do not repeatedly seek/decompress solid archives or recover damaged members
    // just to guess a display mode. Normal page acquisition still supports them.
    if (Book->archive_ && !QStringList{"zip", "cbz"}.contains(QFileInfo(Book->path_).suffix().toLower())) return {};
    Context.passwordPrompt_={};Context.interactionPrompt_={};Context.interactionStart_={};
    Context.contentCache_=Book->CachePolicy();
    const auto OriginalDeadline=Context.deadline_;
    // Every sample of a remote archive is a round trip until its copy is complete.
    // The reader has its pages by then, and its requests still come first.
    Context.deadline_=qMin(Context.deadline_,std::chrono::steady_clock::now()+std::chrono::milliseconds(Book->remote_?12000:1800));
    constexpr qint64 Budget=8*1024*1024; qint64 Bytes=0;
    struct Probe {QByteArray bytes_;bool complete_=false;};
    QMap<int,Probe> Headers;std::unique_ptr<plugins::IArchiveReadSession> MetadataStream;QSet<std::uint32_t> BatchOrdinals;
    // The reader's own page comes first. That wait is not part of the analysis time.
    auto AnalysisDeadline=Context.deadline_;
    const auto GiveWay=[&]{
        if(Book->pageRequests_<=0)return;
        const auto Started=std::chrono::steady_clock::now();
        auto Wait=Context;Wait.deadline_=OriginalDeadline;
        YieldToReader(*Book,Wait);
        const auto Waited=std::chrono::steady_clock::now()-Started;
        for(auto* Deadline:{&Context.deadline_,&AnalysisDeadline})
            if(*Deadline<OriginalDeadline)*Deadline=qMin(*Deadline+Waited,OriginalDeadline);
    };
    const auto Read=[&](int Index,int Limit)->Probe {
        GiveWay();
        if(Context.Check({"image-classification"}))return {};
        if(Limit>64*1024 && Headers.contains(Index) && Headers[Index].complete_)return Headers[Index];
        if(Bytes+Limit>Budget)return {};
        const auto& Page=Book->pages_[Index];Probe Result;
        if(Page.subpage_ || Page.recoveredMethod_>=0 || Page.entry_.encrypted_)return {};
        if(Book->archive_){
            std::unique_ptr<plugins::IArchiveReadSession> OwnStream;auto* Stream=MetadataStream.get();
            if(Limit!=64*1024 || !BatchOrdinals.contains(Page.ordinal_)){
                auto Opened=Book->archive_->OpenReadSession(Book->path_.toUtf8().toStdString(),{Page.ordinal_},Context);
                if(!Opened.HasValue())return {};OwnStream=std::move(Opened.Value());Stream=OwnStream.get();
            }
            while(Result.bytes_.size()<Limit){
                GiveWay();
                auto Chunk=Stream->Read(Page.ordinal_,qMin(64*1024,Limit-int(Result.bytes_.size())),Context);
                if(!Chunk.HasValue() || Chunk.Value().bytes_.empty())break;
                const auto& Data=Chunk.Value().bytes_;Bytes+=Data.size();
                if(Data.size()>std::size_t(Limit-Result.bytes_.size()))return {};
                Result.bytes_.append(reinterpret_cast<const char*>(Data.data()),Data.size());
                if(Chunk.Value().eof_){Result.complete_=true;break;}
                if(Context.Check({"image-classification"}))break;
            }
        }else{
            QFile File(Page.file_);if(!File.open(QIODevice::ReadOnly) || Revision(Page.file_)!=Page.sourceRevision_)return {};
            Result.bytes_=File.read(Limit);Bytes+=Result.bytes_.size();Result.complete_=File.atEnd() && File.error()==QFileDevice::NoError;
        }
        return Result;
    };
    QSet<int> Indices;const int Count=Book->pages_.size();
    for(int I=0;I<qMin(12,Count);++I)Indices.insert(I);
    for(int I=0;I<24;++I)Indices.insert(int(qint64(Count-1)*I/23));
    auto Sorted=Indices.values();std::sort(Sorted.begin(),Sorted.end());QList<ImageReadingSample> Samples;
    Context.deadline_=qMin(AnalysisDeadline,std::chrono::steady_clock::now()+std::chrono::milliseconds(Book->remote_?6000:900));
    bool Complete=true;int Looked=0;
    auto ReadOrder=Sorted;
    if(Book->archive_){
        std::vector<std::uint32_t> Ordinals;qint64 Expanded=0;
        for(const int Index:Sorted){const auto& Page=Book->pages_[Index];
            if(!Page.entry_.encrypted_ && Page.recoveredMethod_<0 && Page.entry_.size_<=512*1024 && Expanded+qint64(Page.entry_.size_)<=4*1024*1024){
                Ordinals.push_back(Page.ordinal_);Expanded+=Page.entry_.size_;
            }
        }
        std::sort(Ordinals.begin(),Ordinals.end());Ordinals.erase(std::unique(Ordinals.begin(),Ordinals.end()),Ordinals.end());
        if(!Ordinals.empty()){
            auto Opened=Book->archive_->OpenReadSession(Book->path_.toUtf8().toStdString(),Ordinals,Context);
            if(Opened.HasValue()){MetadataStream=std::move(Opened.Value());for(const auto Ordinal:Ordinals)BatchOrdinals.insert(Ordinal);}
        }
        std::sort(ReadOrder.begin(),ReadOrder.end(),[&](int A,int B){return Book->pages_[A].ordinal_<Book->pages_[B].ordinal_;});
    }
    int Inspected=0;
    for(const int Index:ReadOrder){
        if(Context.reportProgress_)Context.reportProgress_({0,std::uint64_t(Inspected++),std::uint64_t(ReadOrder.size()),{},Book->path_.toStdString()});
        if(Context.Check({"image-classification"})){Complete=false;break;}
        if(Book->remote_ && Looked++==12){
            // A webtoon shows itself in its first pages. Do not collect the others for it.
            const auto Early=ImageReadingClassifier::Classify(Samples);
            if(Early.mode_==2 && Early.longPages_>=Early.samples_*.6)break;
        }
        auto Probe=Read(Index,64*1024);Headers[Index]=Probe;QBuffer Buffer(&Probe.bytes_);Buffer.open(QIODevice::ReadOnly);
        QImageReader Reader(&Buffer);Reader.setAutoTransform(true);const auto Size=Reader.effectiveSize();
        if(Size.isValid())Samples.append({Index,Size,{}});
    }
    MetadataStream.reset();
    std::sort(Samples.begin(),Samples.end(),[](const auto& A,const auto& B){return A.page_<B.page_;});
    Context.deadline_=AnalysisDeadline;
    auto Analysis=ImageReadingClassifier::Classify(Samples);
    if(Analysis.mode_!=2 && Analysis.reason_!="landscape-pages" && Samples.size()>=8){
        // Separate runs provide independent informative joins. Decode only
        // bounded complete members; partial/corrupt content never supplies edges.
        QSet<int> Runs;for(const int Start:{2,Count/6,Count/3,Count/2,2*Count/3,5*Count/6})for(int I=Start;I<qMin(Start+4,Count);++I)Runs.insert(I);
        Inspected=0;
        for(const int Index:Runs){
            if(Context.reportProgress_)Context.reportProgress_({0,std::uint64_t(Inspected++),std::uint64_t(Runs.size()),{},Book->path_.toStdString()});
            if(Context.Check({"image-classification"})){Complete=false;break;}
            auto Probe=Read(Index,1024*1024);if(!Probe.complete_)continue;
            if(Book->archive_){
                std::lock_guard SampleLock(Book->sampledMutex_);
                Book->sampledPages_.insert(Index,Probe.bytes_);
            }
            QBuffer Buffer(&Probe.bytes_);Buffer.open(QIODevice::ReadOnly);QImageReader Reader(&Buffer);Reader.setAutoTransform(true);
            const auto Size=Reader.effectiveSize();if(!Size.isValid() || qint64(Size.width())*Size.height()>32*1024*1024)continue;
            const int Height=qRound(128.*Size.height()/Size.width());if(Height<8 || Height>4096)continue;
            const QSize Bounds(128, Height);
            auto Image = ImagePartialDecoder::DecodeCompletePreview(Probe.bytes_, Bounds);
            if (Image.isNull() && qint64(Size.width()) * Size.height() <= 1024 * 1024) {
                Reader.setScaledSize(Bounds);
                Image = Reader.read();
            }
            if (Image.isNull()) continue;
            Image=Image.scaled(128,Height,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
            bool Found=false;for(auto& Sample:Samples)if(Sample.page_==Index){Sample.preview_=Image;Found=true;break;}
            if(!Found)Samples.append({Index,Size,Image,true});
        }
        std::sort(Samples.begin(),Samples.end(),[](const auto& A,const auto& B){return A.page_<B.page_;});
        Analysis=ImageReadingClassifier::Classify(Samples);
    }
    // Cancellation and source replacement never publish a confident result.
    if (Context.stopToken_.stop_requested() || std::chrono::steady_clock::now() >= OriginalDeadline
        || (Book->archive_ ? !Book->Unchanged() : Revision(Book->path_) != Book->revision_))
        return {};
    // Cut short, "undecided" only means that the time was over.
    if (Analysis.mode_ < 0 && !Complete) Analysis.reason_ = "insufficient-samples";
    Analysis.revision_ = Identity;
    Analysis.bytes_ = Bytes;
    Analysis.elapsedMs_ = Clock.elapsed();
    Trace.AddBytes(Bytes);
    return Analysis;
}
void AnalyzeImageBook(const std::shared_ptr<ImageBook>& Book, storage::OperationContext Context)
{
    if (!Book || Book->pages_.size() < 8 || Context.stopToken_.stop_requested()) return;
    AppSettings Settings;
    QFile History(hc::defaults::edit::ImageReadingFile(QFileInfo(Settings.fileName()).absolutePath()));
    if (History.open(QIODevice::ReadOnly) && History.size() <= 16 * 1024 * 1024) {
        const auto Entry = QJsonDocument::fromJson(History.readAll()).object()[Book->path_].toObject();
        const auto Cached = CachedImageBookAnalysis(*Book, Entry["readingAnalysis"].toObject());
        if (Cached.cached_) {
            Book->readingAnalysis_ = Cached;
            return;
        }
    }
    Book->readingAnalysis_ = InspectImageBook(Book, std::move(Context));
}
}
