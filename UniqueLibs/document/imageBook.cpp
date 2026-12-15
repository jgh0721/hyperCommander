#include "stdafx.h"
#include "imageBook.hpp"
#include "imageCodecSupport.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "core/AppSettings.h"
#include <QSet>
#include "imagePartialDecoder.hpp"
#include "imageComposite.hpp"
#include "imageResolution.hpp"
#include "imagePerformance.hpp"
#include "imageZipRecovery.hpp"
#include "pluginHost/imageArchiveTransport.hpp"
#include <QJsonDocument>
#include "UniqueLibs/qtArchivePassword.hpp"
#include <QCollator>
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
#include <algorithm>
#include <condition_variable>
#include <deque>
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
struct Volume
{
    QString series_, unit_, edition_;
    // A whole issue sorts before its numbered parts.
    std::tuple<qlonglong, QString, qlonglong> position_{-1, {}, -1};
};
Volume ParseVolume(QString Name, bool RequireMarker = false)
{
    Name = Name.normalized(QString::NormalizationForm_KC).toCaseFolded().simplified();
    if (Name.startsWith('[') && Name.endsWith(']'))
        Name = Name.mid(1, Name.size() - 2).trimmed();
    if (Name.endsWith(QStringLiteral(" 완결")))
        Name.chop(3);
    else if (Name.endsWith(QStringLiteral("(완결)")))
        Name = Name.chopped(4).trimmed();
    static const QRegularExpression Paired(R"(^(?:(.+)\s+)?(전권|후권)$)");
    const auto Pair = Paired.match(Name);
    if (Pair.hasMatch())
        return {Pair.captured(1), QStringLiteral("전후권"), {}, {Pair.captured(2) == QStringLiteral("전권") ? 1 : 2, {}, -1}};
    static const QRegularExpression Explicit(
        R"((?:vol\.?|v)\s*(\d+(?:\.\d+|\s*-\s*\d+)?)|(\d+(?:\.\d+|\s*-\s*\d+)?)\s*(권|화|회))");
    static const QRegularExpression Bare(R"(^(?:(.*?\S)\s+)?(\d+(?:\.\d+|\s*-\s*\d+)?)$)");
    // The series title itself may contain an earlier volume marker.
    auto Matches = Explicit.globalMatch(Name);
    QRegularExpressionMatch Match;
    while (Matches.hasNext())
        Match = Matches.next();
    QString Series, Number, Unit, Edition;
    if (!Match.hasMatch())
    {
        if (RequireMarker) return {};
        Match = Bare.match(Name);
        if (!Match.hasMatch())
            return {};
        Series = Match.captured(1);
        Number = Match.captured(2);
        Unit = QStringLiteral("화");
    }
    else
    {
        Series = Name.left(Match.capturedStart()).trimmed();
        Edition = Name.mid(Match.capturedEnd());
        if (Edition.startsWith('.'))
        {
            // A dot before a bracketed edition label (v01.(eBook)) separates the fields.
            Edition = Edition.mid(1).trimmed();
            if (!Edition.startsWith('(') && !Edition.startsWith('['))
                return {};
        }
        else if (Edition.startsWith(','))
            return {};
        Edition = Edition.trimmed();
        Number = Match.captured(1).isEmpty() ? Match.captured(2) : Match.captured(1);
        Unit = Match.captured(3);
        if (Unit.isEmpty())
            Unit = QStringLiteral("권");
        if (Unit == QStringLiteral("회"))
            Unit = QStringLiteral("화");
    }
    bool Ok = false;
    const auto Major = Number.section('-', 0, 0).section('.', 0, 0).toLongLong(&Ok);
    if (!Ok)
        return {};
    const auto Part = Number.contains('-') ? Number.section('-', 1).toLongLong(&Ok) : -1;
    if (!Ok)
        return {};
    auto Fraction = Number.section('.', 1);
    while (Fraction.endsWith('0')) Fraction.chop(1);
    return {Series, Unit, Edition, {Major, Fraction, Part}};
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
} // namespace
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
storage::Result<std::shared_ptr<ImageBook>> OpenImageBook(const QString &Path, storage::OperationContext Context, bool ExpandTiff)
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
    const auto Suffixes = ImageExtensions();
    const auto IsPage = [&Suffixes](const QString& Name) {
        return Suffixes.contains(QFileInfo(Name).suffix().toLower()) && !Ignored(Name);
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
        auto Listing = Book->archive_->Enumerate(Book->path_.toUtf8().toStdString(), false, Context);
        if (!Listing.HasValue()) {
            if(auto Stop=Context.Check({"image-book"}))return *Stop;
            if(!QStringList{"zip","cbz","zipx"}.contains(Info.suffix().toLower()) || Listing.Failure().category_==storage::ErrorCategory::AccessDenied)return Listing.Failure();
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
            auto Batch = Listing.Value()->Next(128, Context);
            if (!Batch.HasValue()) {
                if(auto Stop=Context.Check({"image-book"}))return *Stop;
                if(Book->pages_.isEmpty())return Batch.Failure();
                Book->listingWarning_=QString::fromStdString(Batch.Failure().code_);break;
            }
            for (const auto &Entry : Batch.Value().entries_)
            {
                const auto Name = QString::fromUtf8(Entry.name_).replace('\\', '/');
                if (!Entry.directory_ && IsPage(Name))
                {
                    ImagePage Page;
                    Page.name_ = Name;
                    Page.entry_ = Entry;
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
    QCollator Sort;
    Sort.setNumericMode(true);
    Sort.setCaseSensitivity(Qt::CaseInsensitive);
    QHash<QString, Volume> Folders;
    for (const auto& Page : std::as_const(Book->pages_)) {
        const auto Parts = Page.name_.split('/');
        for (qsizetype I = 0; I + 1 < Parts.size(); ++I) {
            if (Folders.contains(Parts[I])) continue;
            auto Key = ParseVolume(Parts[I]);
            if (std::get<0>(Key.position_) < 0) {
                Key.series_ = Parts[I];
                if (Key.series_.startsWith('[') && Key.series_.endsWith(']'))
                    Key.series_ = Key.series_.mid(1, Key.series_.size() - 2);
            }
            Folders.insert(Parts[I], std::move(Key));
        }
    }
    std::sort(Book->pages_.begin(), Book->pages_.end(),
              [&](const auto &A, const auto &B)
              {
                  const auto Left = A.name_.split('/'), Right = B.name_.split('/');
                  for (int I = 0; I < qMin(Left.size(), Right.size()); ++I)
                  {
                      const bool LeftFolder = I + 1 < Left.size(), RightFolder = I + 1 < Right.size();
                      if (LeftFolder != RightFolder) return !LeftFolder;
                      if (Left[I] == Right[I]) continue;
                      if (LeftFolder) {
                          const auto& L = *Folders.constFind(Left[I]);
                          const auto& R = *Folders.constFind(Right[I]);
                          if (const auto C = Sort.compare(L.series_, R.series_)) return C < 0;
                          if (L.position_ != R.position_) return L.position_ < R.position_;
                      }
                      const auto C = Sort.compare(Left[I], Right[I]);
                      if (C)
                          return C < 0;
                      if (LeftFolder) return Left[I] < Right[I];
                  }
                  if (Left.size() != Right.size())
                      return Left.size() < Right.size();
                  if (A.name_ != B.name_)
                      return A.name_ < B.name_;
                  return A.ordinal_ < B.ordinal_;
              });
    // TIFF pages are document pages, not timed animation frames.
    QList<ImagePage> Expanded;
    for (const auto &Page : std::as_const(Book->pages_))
    {
        Expanded << Page;
        const auto Suffix = QFileInfo(Page.name_).suffix().toLower();
        if (Suffix != "tif" && Suffix != "tiff")
            continue;
        if (auto Stop = Context.Check({"image-book"}))
            return *Stop;
        if(!ExpandTiff){Book->subpagesPending_=true;continue;}
        int Count = 1;
        if (Book->archive_)
        {
            const int Index = int(&Page - Book->pages_.constData());
            auto Content = ReadImagePage(Book, Index, Context);
            if (Content.HasValue())
            {
                QBuffer Buffer(&Content.Value().bytes_);
                if (Buffer.open(QIODevice::ReadOnly))
                {
                    QImageReader Reader(&Buffer);
                    Count = Reader.imageCount();
                }
            }
        }
        else
        {
            QImageReader Reader(Page.file_);
            Count = Reader.imageCount();
        }
        for (int Subpage = 1; Subpage < Count; ++Subpage)
        {
            auto Sub = Page;
            Sub.subpage_ = Subpage;
            Sub.id_ += QString(":subpage=%1").arg(Subpage);
            Expanded << Sub;
        }
    }
    Book->pages_ = std::move(Expanded);
    if (!Folders.isEmpty()) IndexArchiveChapters(*Book);
    if (Book->pages_.isEmpty())
        return Error("image-book-no-images");
    return Book;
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
        if(Revision(Book->path_)!=Book->revision_)return Error("image-book-changed");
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
        if (Revision(Book->path_) != Book->revision_)
            return Error("image-book-changed");
        storage::Result<storage::Unit> Session=storage::Unit{};
        if(!Book->stream_ || Book->nextStreamPage_!=Index || Book->streamAge_.elapsed()>5000){
            Book->stream_.reset();Book->nextStreamPage_=-1;
            std::vector<std::uint32_t> Ordinals{Page.ordinal_};Book->lastStreamPage_=Index;
            // Natural reading order may differ from archive order. Stop at an
            // inversion (or TIFF subpage); never skip an unread selected member.
            for(int I=Index+1;I<Book->pages_.size() && !Page.entry_.encrypted_ && Ordinals.size()<128;++I){
                if(Book->pages_[I].entry_.encrypted_ || Book->pages_[I].ordinal_<=Ordinals.back())break;
                Ordinals.push_back(Book->pages_[I].ordinal_);Book->lastStreamPage_=I;
            }
            ImageTraceSpan SessionTrace("comic.streamOpen", Book->path_ + "#" + QString::number(Index));
            auto Opened=Book->archive_->OpenReadSession(Book->path_.toUtf8().toStdString(),std::move(Ordinals),Context);
            if(Opened.HasValue()){Book->stream_=std::move(Opened.Value());Book->streamAge_.start();}else Session=Opened.Failure();
        }
        if (Session.HasValue())
        {
            bool Received=false;
            for (;;)
            {
                auto Chunk = Book->stream_->Read(Page.ordinal_, 192 * 1024, Context);
                if (!Chunk.HasValue()){
                    Book->stream_.reset();Book->nextStreamPage_=-1;
                    if(auto Stop=Context.Check({"image-book"}))return *Stop;
                    if(!Received || Chunk.Failure().category_!=storage::ErrorCategory::Unavailable)return Chunk.Failure();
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
            Book->nextStreamPage_=Index+1;
            if(Index>=Book->lastStreamPage_){Book->stream_.reset();Book->nextStreamPage_=-1;}
            Streamed = true;
        }
        else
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
    if (Page.subpage_ && !Reader.jumpToImage(Page.subpage_))
        return Error("image-subpage");
    if (Metadata && !SizePublished && Reader.effectiveSize().isValid()) Metadata(Reader.effectiveSize());
    {
        ImageTraceSpan DecodeTrace("comic.decode", Book->path_ + "#" + QString::number(Index));
        DecodeTrace.AddBytes(Content.bytes_.size());
        if((Preview || DisplayBounds.isValid()) && Page.subpage_==0) {
            QSize Original;
            auto Scaled = ImagePartialDecoder::DecodeCompletePreview(Content.bytes_,
                DisplayBounds.isValid() ? DisplayBounds : QSize(1024, 1024), &Original);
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
    if (Book->archive_ ? Revision(Book->path_) != Book->revision_ : Page.sourceRevision_ != Revision(Page.file_))
        return Error("image-page-changed");
    return Content;
}
QStringList NextImageBooks(const QString &Path, int Direction, std::stop_token Stop)
{
    const QFileInfo Current(Path);
    const auto Parsed = ParseVolume(Current.isDir() ? Current.fileName() : Current.completeBaseName());
    if (std::get<0>(Parsed.position_) < 0 || (Direction != 1 && Direction != -1))
        return {};
    auto Best = Parsed.position_;
    QStringList Result;
    for (const auto &Entry : Current.dir().entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot))
    {
        if (Stop.stop_requested())
            return {};
        if (!Entry.isDir() && !IsImageBook(Entry.fileName()))
            continue;
        const auto Candidate = ParseVolume(Entry.isDir() ? Entry.fileName() : Entry.completeBaseName());
        if (Candidate.series_ != Parsed.series_ || Candidate.unit_ != Parsed.unit_ ||
            Candidate.edition_ != Parsed.edition_)
            continue;
        const auto Position = Candidate.position_;
        // Only cross into the adjoining issue. Within that range choose the nearest
        // numeric position, retaining all copies for the existing volume chooser.
        if (qAbs(std::get<0>(Position) - std::get<0>(Parsed.position_)) > 1 ||
            (Direction > 0 ? Position <= Parsed.position_ : Position >= Parsed.position_))
            continue;
        if (Result.isEmpty() || (Direction > 0 ? Position < Best : Position > Best))
        {
            Best = Position;
            Result.clear();
        }
        if (Position == Best)
            Result << Entry.absoluteFilePath();
    }
    Result.sort();
    return Result;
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
    if (Cached["version"].toInt() != ImageReadingAnalysis::Version || (Mode != 1 && Mode != 2)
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
    const auto OriginalDeadline=Context.deadline_;
    Context.deadline_=qMin(Context.deadline_,std::chrono::steady_clock::now()+std::chrono::milliseconds(1800));
    constexpr qint64 Budget=8*1024*1024; qint64 Bytes=0;
    struct Probe {QByteArray bytes_;bool complete_=false;};
    QMap<int,Probe> Headers;std::unique_ptr<plugins::IArchiveReadSession> MetadataStream;QSet<std::uint32_t> BatchOrdinals;
    const auto Read=[&](int Index,int Limit)->Probe {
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
    const auto AnalysisDeadline=Context.deadline_;Context.deadline_=qMin(AnalysisDeadline,std::chrono::steady_clock::now()+std::chrono::milliseconds(900));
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
        if(Context.Check({"image-classification"}))break;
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
            if(Context.Check({"image-classification"}))break;
            auto Probe=Read(Index,1024*1024);if(!Probe.complete_)continue;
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
    if (Context.stopToken_.stop_requested() || std::chrono::steady_clock::now() >= OriginalDeadline || Revision(Book->path_) != Book->revision_)
        return {};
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
        if (Cached.mode_ >= 0) {
            Book->readingAnalysis_ = Cached;
            return;
        }
    }
    Book->readingAnalysis_ = InspectImageBook(Book, std::move(Context));
}
}
