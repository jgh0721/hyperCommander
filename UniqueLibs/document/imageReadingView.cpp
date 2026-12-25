#include "stdafx.h"
#include "imageReadingView.hpp"
#include "imageWatermarkController.hpp"
#include "imageResolution.hpp"
#include "documentShortcutRegistry.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "imageReadingNavigator.hpp"
#include <QAction>
#include "UniqueLibs/qtMessageDialog.hpp"
#include "imageAsync.hpp"
#include "imageColor.hpp"
#include "imageResampler.hpp"
#include "imageDisplayColor.hpp"
#include "imageFramePlayer.hpp"
#include "imagePartialDecoder.hpp"
#include "imagePerformance.hpp"
#include "core/AppSettings.h"
#include <QActionGroup>
#include <QApplication>
#include <QBuffer>
#include <QContextMenuEvent>
#include "../../commonLibs/Qt/sha256.hpp"
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QPainter>
#include <QSaveFile>
#include <QLockFile>
#include <QDateTime>
#include <QFontMetrics>
#include <QKeySequence>
#include <QMenu>
#include <QMouseEvent>
#include <QScrollBar>
#include <QSlider>
#include <QWheelEvent>
#include <QScopeGuard>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <Windows.h>

namespace hc::document
{
namespace
{
constexpr int ScrollRange = 1000000;
constexpr int TileHeight = 1024;
struct ImageProgress { std::mutex mutex_; QImage image_; QSize size_; };
void Adjust(QImage &Image, double Brightness, double Contrast, double Gamma, bool Gray, bool Invert, double Sharp)
{
    if (!Brightness && Contrast == 1 && Gamma == 1 && !Gray && !Invert && !Sharp)
        return;
    Image = Image.convertToFormat(QImage::Format_RGBA8888);
    const auto Original = Sharp > 0 ? Image : QImage{};
    const auto Tone = [=](double V) {
        V = std::clamp((V - .5) * Contrast + .5 + Brightness, 0., 1.);
        if (Gamma != 1) V = std::pow(V, 1. / Gamma);
        return Invert ? 1 - V : V;
    };
    static const auto Unit = [] {
        std::array<double, 256> Values;
        for (size_t I = 0; I < Values.size(); ++I) Values[I] = I / 255.;
        return Values;
    }();
    std::array<double, 256> ToneTable;
    for (size_t I = 0; I < ToneTable.size(); ++I) ToneTable[I] = Tone(Unit[I]);

    // For integral strength, the sharpened channel lies on the 1/(9*255) grid.
    // Preserve the old sum order wherever floating point can change byte rounding.
    constexpr int Denominator = 9 * 255;
    std::array<short, Denominator + 1> Sharpened;
    const bool UseTable = (Sharp == 1 || Sharp == 2) && !Gray && Brightness == 0
        && Contrast == 1 && Image.width() >= 3 && Image.height() >= 3 && Image.sizeInBytes() >= 16 * 1024;
    const int Strength = Sharp == 2 ? 2 : 1;
    if (UseTable) {
        constexpr double Error = 64 * std::numeric_limits<double>::epsilon();
        for (int I = 0; I <= Denominator; ++I) {
            const auto V = double(I) / Denominator;
            const int Low = qRound(Tone(V - Error) * 255);
            const int High = qRound(Tone(V + Error) * 255);
            Sharpened[I] = Low == High ? short(Low) : short(-1);
        }
    }
    for (int Y = 0; Y < Image.height(); ++Y) {
        auto *Row = Image.scanLine(Y);
        const bool InteriorRow = Sharp > 0 && Y > 0 && Y + 1 < Image.height();
        const auto *Above = InteriorRow ? Original.constScanLine(Y - 1) : nullptr;
        const auto *Center = InteriorRow ? Original.constScanLine(Y) : nullptr;
        const auto *Below = InteriorRow ? Original.constScanLine(Y + 1) : nullptr;
        for (int X = 0; X < Image.width(); ++X) {
            const bool Interior = InteriorRow && X > 0 && X + 1 < Image.width();
            double Values[3];
            for (int C = 0; C < 3; ++C) {
                const auto P = qsizetype(X) * 4 + C;
                const int Channel = Row[P];
                if (!Interior) {
                    Values[C] = ToneTable[Channel];
                } else {
                    if (UseTable) {
                        const int Sum = Above[P-4] + Above[P] + Above[P+4] + Center[P-4] + Channel
                            + Center[P+4] + Below[P-4] + Below[P] + Below[P+4];
                        const int Index = 9 * Channel + Strength * (9 * Channel - Sum);
                        const auto Byte = Sharpened[std::clamp(Index, 0, Denominator)];
                        if (Byte >= 0) {
                            Row[P] = uchar(Byte);
                            continue;
                        }
                    }
                    const double Blur = Unit[Above[P-4]] + Unit[Above[P]] + Unit[Above[P+4]]
                        + Unit[Center[P-4]] + Unit[Channel] + Unit[Center[P+4]]
                        + Unit[Below[P-4]] + Unit[Below[P]] + Unit[Below[P+4]];
                    Values[C] = Tone(Unit[Channel] + Sharp * (Unit[Channel] - Blur / 9));
                }
                if (!Gray) Row[P] = uchar(qRound(Values[C] * 255));
            }
            if (Gray) {
                const auto Luma = uchar(qRound((.2126 * Values[0] + .7152 * Values[1] + .0722 * Values[2]) * 255));
                std::fill_n(Row + qsizetype(X) * 4, 3, Luma);
            }
        }
    }
}
} // namespace
const std::array<ImageReadingView::NumericAdjustment, 4> ImageReadingView::numericAdjustments_{{
    {"brightness", &ImageReadingView::brightness_, -100, 100},
    {"contrast", &ImageReadingView::contrast_, 10, 300},
    {"gamma", &ImageReadingView::gamma_, 10, 500},
    {"sharpness", &ImageReadingView::sharpness_, 0, 200},
}};
ComicDirection::ComicDirection()
    : defaultRtl_(AppSettings().value("imageView/comic/rtl").toBool()), rtl_(defaultRtl_)
{
}
ComicDirection &ComicDirection::Instance()
{
    static ComicDirection Direction;
    return Direction;
}
void ComicDirection::ApplyDefault(bool Enabled)
{
    if (defaultRtl_ == Enabled) return;
    defaultRtl_ = Enabled;
    Select(Enabled);
}
void ComicDirection::Select(bool Enabled)
{
    if (rtl_ == Enabled) return;
    rtl_ = Enabled;
    emit Changed(Enabled);
}

ImageReadingView::ImageReadingView(QWidget *Parent) : QAbstractScrollArea(Parent)
{
    connect(&ComicDirection::Instance(), &ComicDirection::Changed, this, [this](bool Enabled) {
        rtl_ = Enabled;
        previousGroups_.clear();
        if (book_ && !suspended_ && mode_ != Webtoon) rebuild();
    });
    animation_ = new ImageFramePlayer(this);
    connect(animation_, &ImageFramePlayer::Frame, this,
            [this](const QImage &Image)
            {
                if (animationPage_ != index_ || animationGeneration_ != bookGeneration_ || workers_ > 0)
                    return;
                currentSource_ = {Image};
                sources_.insert(index_, new ImagePageContent{Image}, qMax(1, int(Image.sizeInBytes() / 1024)));
                ++contentVersions_[index_];
                invalidateRenders();
                changed();
            });
    connect(animation_, &ImageFramePlayer::Changed, this, &ImageReadingView::Changed);
    watermarks_=new ImageWatermarkController(this);
    watermarkToolVisible_=AppSettings().value("imageView/watermark/showTool").toBool();
    setObjectName("imageReadingView");
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, viewport(), qOverload<>(&QWidget::update));
    verticalScrollBar()->setSingleStep(20000);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this, LastValue = verticalScrollBar()->value()](int Value) mutable
            {
                const int PreviousValue = std::exchange(LastValue, Value);
                if (!book_ || rebuilding_)
                    return;
                const int Previous = index_;
                if (mode_ == Webtoon)
                {
                    if (Value != PreviousValue) {
                        direction_ = Value > PreviousValue ? 1 : -1;
                        const auto Height = qMax(1, viewport()->height());
                        const auto Distance = std::abs(Value - PreviousValue) * qMax(qreal(0), extent_ - Height) / ScrollRange;
                        // Bound speculative work to half a screen at rest and two at rapid scrolling.
                        const auto Elapsed = scrollClock_.isValid() ? qMax(qint64(1), scrollClock_.elapsed()) : 100;
                        webtoonLookahead_ = std::clamp(Distance * 100 / (Height * qreal(Elapsed)), .5, 2.);
                        scrollClock_.start();
                    }
                    const qreal Pos = scrollPosition();
                    const auto Next = std::upper_bound(webtoonTops_.cbegin(), webtoonTops_.cend(), Pos);
                    int Page = qMax(0, int(Next - webtoonTops_.cbegin()) - 1);
                    if (Page < webtoonTops_.size() && Pos >= webtoonTops_[Page] + webtoonPageSize(sizes_[Page]).height())
                        ++Page;
                    if (Page < webtoonTops_.size()) {
                        index_ = Page;
                        const auto Height = webtoonPageSize(sizes_[Page]).height();
                        relative_ = Height > 0 ? (Pos - webtoonTops_[Page]) / Height : 0;
                    }
                }
                if (Previous != index_)
                {
                    forgetPassingErrors();
                    trimSourceWork();
                    resetAnimation();
                    currentSource_ = {};
                }
                saveTimer_.start();
                viewport()->update();
                emit Changed();
            });
    // The retry command keeps its name; the context menu relabels it per mode (쪽 · 이미지).
    retry_ = new QAction(tr("이 쪽 다시 읽기"), this);
    retry_->setObjectName("image.retryPage");
    connect(retry_, &QAction::triggered, this, &ImageReadingView::RetryPage);
    // contextMenuEvent builds the reading menu; the window's action list must never appear here.
    setContextMenuPolicy(Qt::DefaultContextMenu);
    saveTimer_.setSingleShot(true);
    saveTimer_.setInterval(600);
    connect(&saveTimer_, &QTimer::timeout, this, &ImageReadingView::persist);
    navigator_ = new ImageReadingNavigator(this);
}
ImageReadingView::~ImageReadingView()
{
    delete std::exchange(navigator_, nullptr);
    SavePosition();
    Cancel();
}
void ImageReadingView::OpenPath(const QString &Path, const QString &Entry, int RequestedMode)
{
    Cancel();
    pendingMoves_.clear();
    volumePending_ = true;
    const auto Generation = bookGeneration_;
    const auto Stop = bookStop_;
    ++workers_;
    using OpenResult = storage::Result<std::pair<std::shared_ptr<ImageBook>, int>>;
    auto *Watcher = new QFutureWatcher<OpenResult>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this,
            [this, Watcher, Generation, RequestedMode]
            {
                auto Result = Watcher->result();
                DeleteCompletedImageWork(Watcher);
                --workers_;
                if (Generation != bookGeneration_) {
                    viewport()->update();
                    return;
                }
                volumePending_ = false;
                if (!Result.HasValue())
                {
                    pendingMoves_.clear();
                    error_ = QString::fromStdString(Result.Failure().code_);
                    changed();
                    return;
                }
                const auto Moves = std::exchange(pendingMoves_, {});
                Load(Result.Value().first, {}, Result.Value().second);
                if (RequestedMode >= 0)
                    SetMode(Mode(RequestedMode));
                for (const auto& MoveKey : Moves) Move(MoveKey.first, MoveKey.second);
            });
    Watcher->setFuture(QtConcurrent::run(imagePool_.get(),
        [Path, Entry, Stop, Private = readsPrivately()]() -> OpenResult
        {
            storage::OperationContext Context;
            Context.stopToken_ = Stop->get_token();
            Context.contentCache_.emplace().privateReading_ = Private;
            auto Book = OpenImageBook(Path, Context, false);
            if (!Book.HasValue())
                return Book.Failure();
            int Index = 0;
            for (int I = 0; I < Book.Value()->pages_.size(); ++I)
                if (Book.Value()->pages_[I].file_.compare(Path, Qt::CaseInsensitive) == 0 ||
                    Book.Value()->pages_[I].name_.compare(Entry, Qt::CaseInsensitive) == 0)
                {
                    Index = I;
                    break;
                }
            return std::pair{Book.Value(), Index};
        }));
}
QString ImageReadingView::historyFile() const
{
    AppSettings Settings;
    return hc::defaults::edit::ImageReadingFile(QFileInfo(Settings.fileName()).absolutePath());
}
void ImageReadingView::Load(std::shared_ptr<ImageBook> Book, const QImage &First, int Start)
{
    SavePosition();
    Cancel();
    book_ = std::move(Book);
    if (book_) book_->private_ = readsPrivately();
    scrollClock_.invalidate(); webtoonLookahead_ = 1; direction_ = 1;
    tiles_.clear();
    sources_.clear();
    knownSizes_.clear(); contentVersions_.clear(); previousGroups_.clear();
    presentedTiles_.clear(); presentedPage_ = presentedLastPage_ = -1;
    renderRequests_ = sourceReads_ = presentedFrames_ = 0;
    pending_.clear();
    pageErrors_.clear();passingErrors_.clear();pageWarnings_.clear();
    error_.clear();
    const bool Selected = book_ && book_->selectedPage_ >= 0;
    if (Selected) Start = book_->selectedPage_;
    index_ = Start;
    bookmark_ = {};
    splitPart_ = 0;
    zoom_ = 1;
    currentSource_ = {};
    sizes_.fill(QSize(1000, 1400), book_ ? book_->pages_.size() : 0);
    if (!book_ || book_->pages_.isEmpty())
        return;
    if (!First.isNull() && Start >= 0 && Start < sizes_.size())
    {
        sizes_[Start] = First.size();
        knownSizes_.insert(Start);
        currentSource_ = {First};
        sources_.insert(Start, new ImagePageContent{First}, qMax(1, int(First.sizeInBytes() / 1024)));
    }
    QFile File(historyFile());
    QJsonObject Root;
    if (File.exists() && File.open(QIODevice::ReadOnly))
    {
        const auto Doc = QJsonDocument::fromJson(File.readAll());
        if (Doc.isObject())
            Root = Doc.object();
    }
    const auto Entry = Root.value(book_->path_).toObject();
    const bool Restored = Entry["revision"].toString() == book_->revision_;
    const auto Defaults = hc::defaults::edit::ImageReading();
    webtoonFit_ = Defaults["webtoonFit"].toInt();
    setProperty("readingHistoryRestored", Restored);
    if (Restored)
    {
        if (!Selected)
        {
            for (int I = 0; I < book_->pages_.size(); ++I)
                if (book_->pages_[I].id_ == Entry["pageId"].toString())
                {
                    index_ = I;
                    break;
                }
            splitPart_ = Entry["part"].toInt(Defaults["part"].toInt());
        }
        split_ = Entry["split"].toBool(hc::defaults::edit::ImageReading()["split"].toBool());
        bookmark_ = Entry["bookmark"].toObject();
        gap_ = qBound(0, Entry["gap"].toInt(hc::defaults::edit::ImageReading()["gap"].toInt()), 200);
        fit_ = qBound(0, Entry["fit"].toInt(hc::defaults::edit::ImageReading()["fit"].toInt()), 3);
        // Older webtoon records stored the selected fit in the shared field.
        const bool LegacyWebtoonFit = Entry["mode"].toInt() == Webtoon && Entry["fit"].isDouble();
        webtoonFit_ = qBound(0, Entry["webtoonFit"].toInt(LegacyWebtoonFit && fit_ != 0 ? 2 : webtoonFit_), 2);
        for (const auto &Field : numericAdjustments_)
            this->*Field.value_ = qBound(Field.minimum_ / 100., Entry[Field.name_].toDouble(Defaults[Field.name_].toDouble()), Field.maximum_ / 100.);
        grayscale_ = Entry["grayscale"].toBool(hc::defaults::edit::ImageReading()["grayscale"].toBool());
        invert_ = Entry["invert"].toBool(hc::defaults::edit::ImageReading()["invert"].toBool());
        automaticNext_ = Entry["automaticNext"].toBool(hc::defaults::edit::ImageReading()["automaticNext"].toBool());
        zoom_ = qBound(.1, Entry["zoom"].toDouble(hc::defaults::edit::ImageReading()["zoom"].toDouble()), 16.);
        const auto SavedFilter = Entry["filter"].toString(hc::defaults::edit::ImageReading()["filter"].toString());
        filter_ = SavedFilter == "auto" || ImageFilterRegistry::Resolve(SavedFilter, {}).kernel_ ? SavedFilter
                                                                                                 : hc::defaults::edit::ImageReading()["filter"].toString();
        mode_ = Mode(qBound(0, Entry["mode"].toInt(hc::defaults::edit::ImageReading()["mode"].toInt()), 2));
    }
    analysisStarted_ = expansionStarted_ = false;
    if (book_->readingAnalysis_.mode_ < 0)
        book_->readingAnalysis_ = CachedImageBookAnalysis(*book_, Entry["readingAnalysis"].toObject());
    modeOrigin_=Entry["modeOrigin"].toString()=="user"?"user":"legacy";
    if(modeOrigin_=="user")mode_=Mode(qBound(0,Entry["mode"].toInt(hc::defaults::edit::ImageReading()["mode"].toInt()),2));
    else if(book_->readingAnalysis_.mode_>=0){mode_=Mode(book_->readingAnalysis_.mode_);modeOrigin_="auto";}
    // Formats such as solid 7z skip speculative analysis, but still open as comics by default.
    else if((book_->archive_ || Selected) && mode_==Single){mode_=Comic;modeOrigin_="auto";}
    cover_ = AppSettings().value("imageView/comic/coverAlone").toBool();
    if (index_ != Start)
        currentSource_ = {};
    rebuild(false);
    GoTo(qBound(0, index_, int(book_->pages_.size()) - 1), Restored && !Selected ? Entry["relative"].toDouble() : 0);
    changed();
}
void ImageReadingView::expandSubpages()
{
    // Counting reads whole files, so it starts after the first page is on screen.
    if(expansionStarted_ || !book_->subpagesPending_ || (presentedPage_!=index_ && !pageErrors_.contains(index_)))return;
    expansionStarted_=true;
    const auto Generation=bookGeneration_;const auto Stop=bookStop_;
    auto* Watcher=new QFutureWatcher<storage::Result<std::shared_ptr<ImageBook>>>(this);
    connect(Watcher,&QFutureWatcherBase::finished,this,[this,Watcher,Generation]{
        auto Result=Watcher->result();DeleteCompletedImageWork(Watcher);
        if(Generation!=bookGeneration_)return;
        if(!Result.HasValue()){book_->subpagesPending_=false;book_->listingWarning_=QString::fromStdString(Result.Failure().code_);changed();return;}
        const auto Name=CurrentName();const auto* Source=pageSource(index_);
        const auto Page=Source?*Source:ImagePageContent{};const auto Relative=State()["relative"].toDouble();
        int Index=0;for(int I=0;I<Result.Value()->pages_.size();++I)if(Result.Value()->pages_[I].name_==Name){Index=I;break;}
        // Replace the immutable catalog; outstanding readers retain the old one.
        Result.Value()->readingAnalysis_=book_->readingAnalysis_;
        const int TabPolicy = watermarks_->TabPolicy();
        Cancel();book_=std::move(Result.Value());index_=Index;currentSource_=Page;
        watermarks_->RestoreTabPolicy(TabPolicy);
        sources_.clear();tiles_.clear();pageErrors_.clear();passingErrors_.clear();pageWarnings_.clear();
        knownSizes_.clear(); contentVersions_.clear(); previousGroups_.clear();
        presentedTiles_.clear(); presentedPage_ = presentedLastPage_ = -1;
        sizes_.fill(QSize(1000,1400),book_->pages_.size());
        if(!Page.image_.isNull()){
            knownSizes_.insert(Index);sizes_[Index]=Page.SourceSize();
            sources_.insert(Index,new ImagePageContent(Page),qMax(qsizetype(1),(Page.image_.sizeInBytes()+Page.bytes_.size())/1024));
        }
        rebuild(false);GoTo(Index,Relative);changed();
    });
    // The count pauses for page reads. It must not hold one of their threads meanwhile.
    Watcher->setFuture(QtConcurrent::run([Book=book_,Stop]{
        storage::OperationContext C;C.stopToken_=Stop->get_token();return ExpandImageBook(Book,C);
    }));
}
void ImageReadingView::beginTransition()
{
    if (!transitionPending_) transitionClock_.start();
    transitionPending_ = true;
    viewport()->update();
}
bool ImageReadingView::renderCurrent(const QString &Key, const RenderWork &Work) const
{
    // The key holds everything that decides the pixels. A page that only moved keeps its key.
    QList<Placement> Places;
    if (mode_ != Webtoon) Places = placements(Work.page_) + placements(qMax(0, Work.page_ - 1));
    else if (Work.page_ < webtoonTops_.size())
        Places = webtoonPlacements(0, webtoonTops_[Work.page_], webtoonTops_[Work.page_], viewport()->width());
    return std::any_of(Places.cbegin(), Places.cend(), [&](const Placement &P) {
        return P.page_ == Work.page_ && renderKey(P, Work.tile_) == Key;
    });
}
void ImageReadingView::invalidateRenders()
{
    for (auto At = pending_.begin(); At != pending_.end();) {
        if (renderCurrent(At.key(), *At)) { ++At; continue; }
        At->stop_->request_stop();
        At = pending_.erase(At);
    }
    ++generation_;
    // Keep the last complete group and reusable renders while the next group
    // is prepared. The generation identifies work, not cached pixel identity.
    // Source previews stay too: they do not depend on the layout, and a hidden
    // reader reports its first page as presentable as soon as it has one.
    beginTransition();
}
void ImageReadingView::trimSourceWork()
{
    for (auto At = sourceStops_.begin(); At != sourceStops_.end(); ++At)
        if (At.key() < index_ - (book_ && book_->remote_ ? PagesAhead : 2) || At.key() > index_ + (book_ && book_->remote_ ? PagesAhead + 1 : 3))
            At.value()->request_stop();
}

// Once for every page turned, so that a server that is gone is not asked at every paint.
void ImageReadingView::forgetPassingErrors()
{
    for (const int Page : std::exchange(passingErrors_, {})) pageErrors_.remove(Page);
}

void ImageReadingView::RetryPage()
{
    if(!book_ || index_<0 || index_>=book_->pages_.size())return;
    // Re-enumerate on an explicit retry so repaired files get a fresh revision;
    // a transient failure never silently discards the rest of the book.
    OpenPath(book_->path_,book_->pages_[index_].name_);
}

void ImageReadingView::Cancel()
{
    watermarks_->Reset();
    if (navigator_) navigator_->resetPreview();
    pendingMoves_.clear();
    adjustmentPreview_.reset();
    for (const auto& Stop : sourceStops_) Stop->request_stop();
    sourceStops_.clear();
    for (const auto& Work : std::as_const(pending_)) Work.stop_->request_stop();
    pending_.clear();
    previews_.clear();
    invalidateRenders();
    bookStop_->request_stop();
    bookStop_ = std::make_shared<std::stop_source>();
    ++bookGeneration_;
    resetAnimation();
    volumePending_ = false;
    animationPending_ = false;
    suspended_ = true;
}
void ImageReadingView::SetMode(Mode Value, bool UserSelected)
{
    if(UserSelected)modeOrigin_="user";
    if (mode_ == Value) {if(UserSelected)changed();return;}
    mode_ = Value;
    previousGroups_.clear(); presentedTiles_.clear(); presentedPage_ = -1;
    splitPart_ = 0;
    rebuild();
    changed();
}
void ImageReadingView::SetFilter(const QString &Id)
{
    filter_ = Id == "auto" || ImageFilterRegistry::Resolve(Id, {}).kernel_ ? Id : hc::defaults::edit::ImageReading()["filter"].toString();
    invalidateRenders();
    changed();
}
void ImageReadingView::SetRightToLeft(bool Enabled)
{
    ComicDirection::Instance().Select(Enabled);
}
void ImageReadingView::SetCover(bool Enabled)
{
    cover_ = Enabled;
    AppSettings Settings; Settings.setValue("imageView/comic/coverAlone", Enabled);
    previousGroups_.clear();
    rebuild();
    changed();
}
void ImageReadingView::SetSplit(bool Enabled)
{
    split_ = Enabled;
    previousGroups_.clear();
    splitPart_ = 0;
    rebuild();
    changed();
}
void ImageReadingView::SetFit(int Mode)
{
    if (mode_ == Webtoon)
        webtoonFit_ = qBound(0, Mode, 2);
    else
        fit_ = qBound(0, Mode, 3);
    zoom_ = 1;
    rebuild();
    changed();
}
void ImageReadingView::Zoom(double Factor)
{
    zoom_ = qBound(.1, zoom_ * Factor, 16.);
    rebuild();
    changed();
}
void ImageReadingView::SetAdjustment(const QString &Name, double Value)
{
    const auto Field = std::find_if(numericAdjustments_.begin(), numericAdjustments_.end(),
        [&Name](const NumericAdjustment &Field) { return Name == QLatin1String(Field.name_); });
    if (Field != numericAdjustments_.end())
    {
        auto &Current = this->*Field->value_;
        Value = qBound(Field->minimum_ / 100., Value, Field->maximum_ / 100.);
        if (Current == Value) return;
        Current = Value;
    }
    else
    {
        auto *Current = Name == "grayscale" ? &grayscale_ : Name == "invert" ? &invert_ : nullptr;
        if (!Current || *Current == (Value != 0)) return;
        *Current = Value != 0;
    }
    invalidateRenders();
    changed();
}
QAction *ImageReadingView::addAdjustmentToggle(QMenu *Menu, const QString &Name, const QString &Label, bool ImageReadingView::*Value)
{
    auto *Action = Menu->addAction(Label);
    Action->setObjectName(QStringLiteral("readingAdjustment.") + Name);
    Action->setCheckable(true);
    const auto Sync = [this, Action, Value] { Action->setChecked(this->*Value); };
    connect(this, &ImageReadingView::Changed, Action, Sync);
    Sync();
    connect(Action, &QAction::triggered, this, [this, Name](bool On) { SetAdjustment(Name, On ? 1 : 0); });
    return Action;
}
void ImageReadingView::AddAdjustmentActions(QMenu *Menu)
{
    addAdjustmentToggle(Menu, QStringLiteral("grayscale"), tr("회색조"), &ImageReadingView::grayscale_);
    addAdjustmentToggle(Menu, QStringLiteral("invert"), tr("색 반전"), &ImageReadingView::invert_);
    Menu->addSeparator();
    const auto Labels = std::array{tr("밝기"), tr("대비"), tr("감마"), tr("선명화")};
    for (size_t I = 0; I < numericAdjustments_.size(); ++I)
    {
        const auto &Field = numericAdjustments_[I];
        const auto &Label = Labels[I];
        auto *Action = Menu->addAction(Label + QChar(0x2026));
        Action->setObjectName(QStringLiteral("readingAdjustment.") + QLatin1String(Field.name_));
        connect(Action, &QAction::triggered, this, [this, Field, Label] { showAdjustmentDialog(Field, Label); });
    }
    Menu->addSeparator();
    auto *Reset = Menu->addAction(tr("보정 초기화"));
    Reset->setObjectName(QStringLiteral("readingAdjustment.reset"));
    connect(Reset, &QAction::triggered, this, [this] {
        const auto Defaults = hc::defaults::edit::ImageReading();
        for (const auto &Field : numericAdjustments_)
            this->*Field.value_ = Defaults[Field.name_].toDouble();
        grayscale_ = Defaults["grayscale"].toBool();
        invert_ = Defaults["invert"].toBool();
        invalidateRenders();
        changed();
    });
}
void ImageReadingView::showAdjustmentDialog(const NumericAdjustment &Adjustment, const QString &Label)
{
    auto *Dialog = new QDialog(this);
    Dialog->setObjectName(QStringLiteral("imageAdjustmentDialog"));
    Dialog->setAttribute(Qt::WA_DeleteOnClose);
    Dialog->setWindowTitle(Label);

    auto *Slider = new QSlider(Qt::Horizontal, Dialog);
    Slider->setAccessibleName(Label);
    Slider->setRange(Adjustment.minimum_, Adjustment.maximum_);
    Slider->setMinimumWidth(220);
    Slider->setPageStep(10);
    auto *Spin = new QDoubleSpinBox(Dialog);
    Spin->setAccessibleName(Label);
    Spin->setDecimals(2);
    Spin->setRange(Slider->minimum() / 100., Slider->maximum() / 100.);
    Spin->setSingleStep(.01);
    const auto Initial = this->*Adjustment.value_;
    Spin->setValue(Initial);
    Slider->setValue(qRound(Spin->value() * 100));
    const auto InitialDisplay = Spin->value();

    auto *Row = new QHBoxLayout;
    Row->addWidget(Slider, 1);
    Row->addWidget(Spin);
    auto *Buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Dialog);
    auto *Layout = new QVBoxLayout(Dialog);
    Layout->addLayout(Row);
    Layout->addWidget(Buttons);
    hc::ui::ApplyDialogFrame(Dialog, Buttons);
    connect(Buttons, &QDialogButtonBox::accepted, Dialog, &QDialog::accept);
    connect(Buttons, &QDialogButtonBox::rejected, Dialog, &QDialog::reject);
    connect(Slider, &QSlider::valueChanged, Spin, [Spin](int Value) { Spin->setValue(Value / 100.); });
    const auto Generation = bookGeneration_;
    connect(Spin, &QDoubleSpinBox::valueChanged, Dialog, [this, Slider, Field = Adjustment.value_, Generation, InitialDisplay](double Value) {
        const QSignalBlocker Block(Slider);
        Slider->setValue(qRound(Value * 100));
        if (Generation != bookGeneration_) return;
        if (Value == InitialDisplay) adjustmentPreview_.reset();
        else adjustmentPreview_ = std::pair{Field, Value};
        viewport()->update();
    });
    connect(Dialog, &QDialog::finished, this, [this, Spin, Name = QString::fromLatin1(Adjustment.name_), Generation, InitialDisplay](int Result) {
        if (Generation != bookGeneration_) return;
        adjustmentPreview_.reset();
        if (Result == QDialog::Accepted && Spin->value() != InitialDisplay) SetAdjustment(Name, Spin->value());
        viewport()->update();
    });
    Spin->setFocus();
    Spin->selectAll();
    Dialog->open();
}
qreal ImageReadingView::scrollPosition() const
{
    return scrollPositionForProgress(verticalScrollBar()->value());
}
qreal ImageReadingView::scrollPositionForProgress(int Value) const
{
    return qMax(qreal(0), extent_ - viewport()->height()) * Value / ScrollRange;
}
void ImageReadingView::setScrollPosition(qreal Value)
{
    const auto Max = qMax(qreal(0), extent_ - viewport()->height());
    verticalScrollBar()->setValue(Max > 0 ? qBound(0, int(Value / Max * ScrollRange), ScrollRange) : 0);
}
int ImageReadingView::groupCount(int Index) const
{
    if (mode_ != Comic || split_ || (cover_ && Index == 0) || viewport()->width() < viewport()->height()
        || Index < 0 || Index + 1 >= sizes_.size() || !knownSizes_.contains(Index) || !knownSizes_.contains(Index+1)) return 1;
    if (std::binary_search(book_->chapterStarts_.cbegin(), book_->chapterStarts_.cend(), Index + 1)) return 1;
    const auto Portrait = [this](int Page) { const auto S = sizes_[Page]; return S.width() < S.height(); };
    return Portrait(Index) && Portrait(Index+1) && !pageErrors_.contains(Index) && !pageErrors_.contains(Index+1) ? 2 : 1;
}
bool ImageReadingView::layoutReady(int Index) const
{
    if (!book_ || Index < 0 || Index >= sizes_.size()) return false;
    if (pageErrors_.contains(Index)) return true;
    if (!knownSizes_.contains(Index)) return false;
    const auto S = sizes_[Index];
    return mode_ != Comic || split_ || (cover_ && Index == 0) || viewport()->width() < viewport()->height()
        || S.width() >= S.height() || Index+1 >= sizes_.size() || knownSizes_.contains(Index+1) || pageErrors_.contains(Index+1);
}
void ImageReadingView::rememberSize(int Page, QSize Size)
{
    if (!Size.isValid() || Page < 0 || Page >= sizes_.size()) return;
    const bool ChangedSize = !knownSizes_.contains(Page) || sizes_[Page] != Size;
    knownSizes_.insert(Page); sizes_[Page] = Size;
    if (ChangedSize && (mode_ == Webtoon || Page == index_ || Page == index_+1)) rebuild();
}
QSizeF ImageReadingView::webtoonPageSize(const QSize &SourceSize) const
{
    const qreal WidthScale = qreal(viewport()->width()) / qMax(1, SourceSize.width());
    qreal Scale = 1.;
    if (webtoonFit_ == 1)
        Scale = qMin(WidthScale, qreal(viewport()->height()) / qMax(1, SourceSize.height()));
    else if (webtoonFit_ == 2)
        Scale = WidthScale;
    // Whole device pixels keep the tiles of a page valid when a page before it changes size.
    const qreal Dpr = devicePixelRatioF();
    const auto Size = QSizeF(SourceSize) * (Scale * zoom_);
    return {Size.width(), qMax(1., std::round(Size.height() * Dpr)) / Dpr};
}
std::optional<int> ImageReadingView::InitialComicHeightDelta() const
{
    // A manual zoom overrides the selected fit, even when its menu is still checked.
    if (mode_ != Comic || (fit_ != 1 && fit_ != 2) || !qFuzzyCompare(zoom_, 1.) || pageErrors_.contains(index_)) return 0;
    const auto View = maximumViewportSize();
    if (View.isEmpty() || !layoutReady(index_)) return std::nullopt;

    const auto Pages = placements(index_, true);
    int Height = static_cast<int>(std::ceil(Pages.front().rect_.height()));
    // Keep the initial spread in the landscape viewport that selected it.
    if (Pages.size() == 2) Height = qMin(Height, viewport()->width());
    // Fit to window already fills the height when the page is height-limited.
    if (fit_ == 1) Height = qMin(Height, View.height());
    return Height - View.height();
}
QList<ImageReadingView::Placement> ImageReadingView::webtoonPlacements(qreal Position, qreal Begin, qreal End, qreal Width) const
{
    QList<Placement> Out;
    const auto First = std::lower_bound(webtoonTops_.cbegin(), webtoonTops_.cend(), Begin);
    const qreal Dpr = devicePixelRatioF();
    const auto Scroll = qRound64(Position * Dpr);
    const qreal XScroll = horizontalScrollBar()->value();
    for (int I = qMax(0, int(First - webtoonTops_.cbegin()) - 1);
         I < webtoonTops_.size() && webtoonTops_[I] <= End; ++I)
    {
        const qreal Y = webtoonTops_[I];
        const auto Size = webtoonPageSize(sizes_[I]);
        if (Y + Size.height() < Begin) continue;

        // Round shared document edges before scrolling so the tiles stay aligned at fractional DPI.
        const auto Top = qRound64(Y * Dpr), Bottom = qRound64((Y + Size.height()) * Dpr);
        const auto Overflow = qMax(qreal(0), Size.width() - Width);
        const auto Left = qRound64((qMax(qreal(0), (Width - Size.width()) / 2) - qMin(XScroll, Overflow)) * Dpr);
        Out << Placement{I, QRectF(Left / Dpr, (Top - Scroll) / Dpr, qRound64(Size.width() * Dpr) / Dpr,
                                  (Bottom - Top) / Dpr), QRect(QPoint(), sizes_[I])};
    }
    return Out;
}
QList<ImageReadingView::Placement> ImageReadingView::placements(int Index, bool FullWidth) const
{
    if (Index < 0) Index = index_;
    QList<Placement> Out;
    if (!book_ || sizes_.isEmpty())
        return Out;
    const qreal W = FullWidth ? maximumViewportSize().width() : viewport()->width();
    const qreal H = viewport()->height(), YScroll = scrollPosition(), XScroll = horizontalScrollBar()->value();
    if (mode_ == Webtoon)
    {
        const qreal Begin = YScroll - H * (direction_ < 0 ? webtoonLookahead_ : 1.);
        const qreal End = YScroll + H * (direction_ > 0 ? 1. + webtoonLookahead_ : 2.);
        return webtoonPlacements(YScroll, Begin, End, W);
    }
    const auto S = sizes_[Index];
    const bool Wide = S.width() >= S.height();
    const int Count = groupCount(Index);
    qreal TotalWidth = 0, MaxHeight = 0;
    for (int N = 0; N < Count; ++N) MaxHeight = qMax(MaxHeight, qreal(sizes_[Index + N].height()));
    for (int N = 0; N < Count; ++N) {
        const auto Sz = sizes_[Index + N];
        TotalWidth += (split_ && Wide ? qMax(1, Sz.width()/2) : Sz.width())
            * (Count == 2 ? MaxHeight / Sz.height() : 1.);
    }
    qreal Scale = FullWidth || fit_ == 2 ? W / TotalWidth
                  : fit_ == 0 ? 1.
                  : fit_ == 3 ? H / MaxHeight
                              : qMin(W / TotalWidth, H / MaxHeight);
    Scale *= zoom_;
    qreal X = qMax(qreal(0), (W - TotalWidth * Scale) / 2) - XScroll;
    for (int N = 0; N < Count; ++N)
    {
        const int I = Index + (rtl_ ? Count - 1 - N : N);
        const auto Size = sizes_[I];
        QRect Crop(QPoint(), Size);
        if (split_ && Wide)
        {
            const int Half = Size.width() / 2;
            const bool Right = ((Index == index_ ? splitPart_ : 0) == 0) == rtl_;
            Crop = QRect(Right ? Half : 0, 0, Right ? Size.width() - Half : Half, Size.height());
        }
        const qreal PageScale = Scale * (Count == 2 ? MaxHeight / Size.height() : 1.);
        const qreal Width = Crop.width() * PageScale, Height = Crop.height() * PageScale;
        Out << Placement{I, QRectF(X, qMax(qreal(0), (H - Height) / 2) - YScroll, Width, Height), Crop};
        X += Width;
    }
    return Out;
}
void ImageReadingView::rebuild(bool KeepAnchor)
{
    const auto Old = State();
    displayColor_ = ImageDisplayColorSpace(screen());
    displayColorKey_ = QString::fromLatin1(hc::crypto::Sha256::Hash(displayColor_.iccProfile()).toHex());
    rebuilding_ = true;
    extent_ = 0;
    width_ = 0;
    webtoonTops_.clear();
    if (book_ && !sizes_.isEmpty())
    {
        if (mode_ == Webtoon)
        {
            webtoonTops_.reserve(sizes_.size());
            for (const auto &S : sizes_) {
                webtoonTops_.append(extent_);
                const auto Size = webtoonPageSize(S);
                extent_ += Size.height() + std::round(gap_ * devicePixelRatioF()) / devicePixelRatioF();
                width_ = qMax(width_, Size.width());
            }
        }
        else
        {
            const auto Places = placements();
            for (const auto &P : Places)
            {
                extent_ = qMax(extent_, P.rect_.height());
                width_ += P.rect_.width();
            }
        }
    }
    horizontalScrollBar()->setRange(0, qMax(0, qRound(width_ - viewport()->width())));
    horizontalScrollBar()->setPageStep(viewport()->width());
    const auto Height = viewport()->height();
    // A round-off error at fit height must not add a scrollbar that shrinks the viewport and changes the fit.
    const auto OverflowPixels = qRound64((extent_ - Height) * devicePixelRatioF());
    verticalScrollBar()->setRange(0, OverflowPixels > 0 ? ScrollRange : 0);
    verticalScrollBar()->setPageStep(extent_ > 0 ? qMax(1, int(Height / extent_ * ScrollRange))
                                                 : ScrollRange);
    rebuilding_ = false;
    invalidateRenders();
    if (KeepAnchor)
        GoTo(index_, Old["relative"].toDouble());
    viewport()->update();
}
QString ImageReadingView::renderKey(const Placement &P, const QRect &Tile) const
{
    const auto Output = (P.rect_.size() * devicePixelRatioF()).toSize();
    QString Key = QString::number(bookGeneration_) + ':' + QString::number(P.page_) + ':' + QString::number(contentVersions_.value(P.page_));
    for (const int Value : {P.crop_.x(), P.crop_.y(), P.crop_.width(), P.crop_.height(), Output.width(), Output.height(),
                           Tile.x(), Tile.y(), Tile.width(), Tile.height()}) Key += ':' + QString::number(Value);
    for (const double Value : {devicePixelRatioF(), brightness_, contrast_, gamma_, sharpness_}) Key += ':' + QString::number(Value, 'g', 17);
    Key += ":wm" + QString::number(watermarks_->Version(P.page_));
    return Key + ':' + filter_ + ':' + displayColorKey_ + (grayscale_ ? ":gray" : ":rgb") + (invert_ ? ":invert" : ":normal");
}
const ImagePageContent* ImageReadingView::pageSource(int Page) const
{
    if(Page==index_ && !currentSource_.image_.isNull())return &currentSource_;
    return sources_.object(Page);
}
void ImageReadingView::requestSource(int Page, bool Full, QSize Decoded)
{
    if (suspended_ || !book_ || Page < 0 || Page >= sizes_.size() || pageErrors_.contains(Page)) return;
    QByteArray Captured;QSize Original;
    if(const auto* Source=pageSource(Page)) {
        rememberSize(Page,Source->SourceSize());
        if(!Full || Source->originalSize_.isEmpty())return;
        Captured=Source->bytes_;Original=Source->originalSize_;
    }
    QSize Bounds = Decoded;
    if (!Full && zoom_ <= 1) {
        Bounds = (viewport()->size() * devicePixelRatioF()).expandedTo(QSize(512, 512))
            .boundedTo(QSize(4096, 4096));
        // Only a page fitted into the window is limited by both sides. A strip at
        // window width needs its full height, however tall it is.
        const int Fit = mode_ == Webtoon ? webtoonFit_ : fit_;
        if (Fit == 3) Bounds.setWidth(0);
        else if (Fit != 1) Bounds.setHeight(0);
    }
    if (sourceStops_.contains(Page) || sourceStops_.size() >= 2) return;
    auto Stop = std::make_shared<std::stop_source>(); sourceStops_.insert(Page, Stop);
    const auto Book = book_; const auto Generation = bookGeneration_;
    auto Progress = std::make_shared<ImageProgress>();
    auto* Watcher = new QFutureWatcher<storage::Result<ImagePageContent>>(this);
    auto* Timer = new QTimer(Watcher); Timer->setInterval(15);
    connect(Timer, &QTimer::timeout, this, [this, Progress, Generation, Page] {
        if (Generation != bookGeneration_) return;
        QSize Size; QImage Preview;
        { std::lock_guard Lock(Progress->mutex_); Size = std::exchange(Progress->size_, QSize{}); Preview = std::exchange(Progress->image_, {}); }
        if (!Size.isValid() && Preview.isNull()) return;
        rememberSize(Page, Size);
        if (!Preview.isNull()) previews_[Page] = std::move(Preview);
        viewport()->update();
    });
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Timer, Generation, Page, Stop] {
        Timer->stop(); auto Result = Watcher->result(); DeleteCompletedImageWork(Watcher);
        if (Generation != bookGeneration_) return;
        sourceStops_.remove(Page); previews_.remove(Page);
        if (Result.HasValue()) {
            auto PageData=std::move(Result.Value());
            if(PageData.originalSize_.isEmpty())PageData.bytes_.clear();
            const auto LogicalSize=PageData.SourceSize();
            if(pageSource(Page))++contentVersions_[Page];
            if (!PageData.warning_.isEmpty()) pageWarnings_[Page] = PageData.warning_;
            if(Page==index_)currentSource_=PageData;
            const auto PixelCost = PageData.fileBacked_ ? qMin(qsizetype(32 * 1024 * 1024), PageData.image_.sizeInBytes())
                : PageData.image_.sizeInBytes();
            const auto Cost=(PixelCost+PageData.bytes_.size()+1023)/1024;
            sources_.insert(Page,new ImagePageContent(std::move(PageData)),qMax(qsizetype(1),Cost));
            rememberSize(Page,LogicalSize);
        } else if (!Stop->stop_requested()) {
            // The reader did not cancel this page. Another request ended the shared archive worker.
            if (Result.Failure().code_ == "cancelled") requestSource(Page);
            else {
                pageErrors_[Page] = QString::fromStdString(Result.Failure().code_);
                if (Result.Failure().retryable_) passingErrors_.insert(Page);
            }
        }
        viewport()->update(); emit Changed();
    });
    ++sourceReads_; Timer->start();
    Watcher->setFuture(QtConcurrent::run(imagePool_.get(), [Book, Page, Stop, Progress,Bounds,Captured,Original]() -> storage::Result<ImagePageContent> {
        if(!Captured.isEmpty()) {
            if(Bounds.isValid()) {
                ImagePageContent Scaled;
                Scaled.image_=ImagePartialDecoder::DecodeCompletePreview(Captured,Bounds,&Scaled.originalSize_);
                // A codec that scales in coarse steps leaves the work to the original.
                if(Scaled.originalSize_==Original && Scaled.image_.width()*1.05>=Bounds.width()){Scaled.bytes_=Captured;return Scaled;}
            }
            ImagePageContent FullPage;FullPage.image_=DecodeCapturedOriginal(Captured,Original,&FullPage.fileBacked_);
            if(FullPage.image_.isNull())return storage::Error{storage::ErrorCategory::InvalidRequest,"image-original-decode-failed"};
            return FullPage;
        }
        storage::OperationContext C; C.stopToken_ = Stop->get_token();
        return ReadImagePage(Book, Page, C,
            [Progress](QImage Image) { std::lock_guard Lock(Progress->mutex_); Progress->image_ = std::move(Image); },
            [Progress](QSize Size) { std::lock_guard Lock(Progress->mutex_); Progress->size_ = Size; },Bounds);
    }));
}
void ImageReadingView::request(const Placement &P, const QRect &Tile)
{
    const auto CacheKey = renderKey(P, Tile);
    if (suspended_ || pending_.contains(CacheKey) || pageErrors_.contains(P.page_) || tiles_.contains(CacheKey)) return;
    const auto* Page=pageSource(P.page_);
    if(!Page){requestSource(P.page_);return;}
    const QImage Source=watermarks_->Source(P.page_,Page->image_);
    auto Crop=P.crop_;
    if(Page->originalSize_.isValid()) {
        const auto Output=(P.rect_.size()*devicePixelRatioF()).toSize();
        const auto ScaleX = qreal(Source.width()) / Page->originalSize_.width();
        const auto ScaleY = qreal(Source.height()) / Page->originalSize_.height();
        const auto PreviewCrop =
            QRectF(Crop.x() * ScaleX, Crop.y() * ScaleY, Crop.width() * ScaleX, Crop.height() * ScaleY)
                .toAlignedRect().intersected(Source.rect());
        const int Fit = mode_ == Webtoon ? webtoonFit_ : fit_;
        // A hidden reader can start a spread using the initial, much smaller
        // viewport. Refine small comic pages from the captured bytes so both
        // sides have enough detail for fine lettering after the window opens.
        const bool SmallComic = mode_ == Comic && !Page->bytes_.isEmpty() &&
            qint64(Page->originalSize_.width()) * Page->originalSize_.height() <= 2 * 1024 * 1024;
        if (zoom_ > 1 || Fit == 0 || SmallComic) {
            if (Output.width() > PreviewCrop.width() + 1 || Output.height() > PreviewCrop.height() + 1) {
                requestSource(P.page_, true);
                return;
            }
        } else {
            // The first copy fits the window of that moment. Follow a wider window,
            // but not every few pixels of a drag or of an appearing scroll bar.
            const auto Decoded = PageDecodeSize(Page->originalSize_,
                QSize(int(std::ceil(qreal(Output.width()) * Page->originalSize_.width() / qMax(1, P.crop_.width()))), 0));
            if (Decoded.width() > Source.width() * 1.05) {
                requestSource(P.page_, true, Decoded);
                return;
            }
        }
        Crop = PreviewCrop;
    }
    if (workers_ >= 2) return;
    const auto Stop = std::make_shared<std::stop_source>();
    pending_.insert(CacheKey, {P.page_, Tile, Stop}); ++workers_; ++renderRequests_;
    const auto Book = book_; const auto SourceGeneration = bookGeneration_;
    const auto DisplayColor = displayColor_; const auto Filter = filter_;
    const auto Output = (P.rect_.size() * devicePixelRatioF()).toSize();
    const auto Bright = brightness_, Contrast = contrast_, Gamma = gamma_, Sharp = sharpness_;
    const auto Gray = grayscale_, Invert = invert_;
    auto* Watcher = new QFutureWatcher<ImageRenderResult>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, CacheKey, Stop, SourceGeneration, Page=P.page_] {
        auto Result = Watcher->result(); DeleteCompletedImageWork(Watcher); --workers_;
        // The new book could not start its own work while this one held the place.
        if (SourceGeneration != bookGeneration_) { viewport()->update(); return; }
        if (const auto Work = pending_.constFind(CacheKey); Work != pending_.cend() && Work->stop_ == Stop) pending_.erase(Work);
        if (Result.error_.isEmpty()) tiles_.insert(CacheKey, new QImage(Result.image_), qMax(1, int(Result.image_.sizeInBytes()/1024)));
        else if (!Stop->stop_requested() && Result.error_ != "image-render-cancelled") pageErrors_[Page] = Result.error_;
        viewport()->update(); emit Changed();
    });
    Watcher->setFuture(QtConcurrent::run(imagePool_.get(), [=] {
        ImageRenderRequest R; R.source_ = Source; R.sourceRect_ = Crop; R.traceSource_ = Book->path_ + "#" + QString::number(P.page_);
        R.targetColor_ = DisplayColor; R.outputSize_ = Output; R.filter_ = Filter; R.stop_ = Stop->get_token();
        R.tile_ = Sharp > 0 ? Tile.adjusted(-1,-1,1,1).intersected(QRect(QPoint(), Output)) : Tile;
        R.sourceToOutput_.scale(double(Output.width())/Crop.width(), double(Output.height())/Crop.height());
        auto Result = ResampleImage(R);
        if (Result.error_.isEmpty()) {
            Adjust(Result.image_, Bright, Contrast, Gamma, Gray, Invert, Sharp);
            if (R.tile_ != Tile) Result.image_ = Result.image_.copy(QRect(Tile.topLeft()-R.tile_.topLeft(), Tile.size()));
        }
        return Result;
    }));
}
QList<QRect> ImageReadingView::visibleTiles(const Placement &P, const QRectF &Region) const
{
    QList<QRect> Tiles;
    const auto Visible = P.rect_.intersected(Region);
    if (Visible.isEmpty()) return Tiles;
    const auto Dpr = devicePixelRatioF();
    const auto Output = (P.rect_.size()*Dpr).toSize();
    const int FirstX=qMax(0,int((Visible.left()-P.rect_.left())*Dpr)/TileHeight);
    const int FirstY=qMax(0,int((Visible.top()-P.rect_.top())*Dpr)/TileHeight);
    const int LastX=qMax(FirstX,int((Visible.right()-P.rect_.left())*Dpr)/TileHeight);
    const int LastY=qMax(FirstY,int((Visible.bottom()-P.rect_.top())*Dpr)/TileHeight);
    for(int Y=FirstY;Y<=LastY;++Y) for(int X=FirstX;X<=LastX;++X) {
        const QRect Tile(X*TileHeight,Y*TileHeight,qMin(TileHeight,Output.width()-X*TileHeight),qMin(TileHeight,Output.height()-Y*TileHeight));
        if(!Tile.isEmpty()) Tiles.append(Tile);
    }
    return Tiles;
}
bool ImageReadingView::paintGroup(QPainter &Painter)
{
    if (!knownSizes_.contains(index_)) requestSource(index_);
    if (!layoutReady(index_) && knownSizes_.contains(index_)) requestSource(index_+1);
    const auto Places = placements();
    bool Ready = layoutReady(index_); QString Error;
    QList<PresentedTile> Next;
    const auto Dpr = devicePixelRatioF();
    for (const auto& P : Places) {
        if (pageErrors_.contains(P.page_)) { Error = pageErrors_.value(P.page_); Ready = false; continue; }
        if (!layoutReady(index_)) continue;
        for (const auto& Tile : visibleTiles(P, viewport()->rect())) {
            if (auto* Image = tiles_.object(renderKey(P,Tile)))
                Next.append({QRectF(P.rect_.left()+Tile.x()/Dpr,P.rect_.top()+Tile.y()/Dpr,Tile.width()/Dpr,Tile.height()/Dpr),*Image});
            else { Ready=false; request(P,Tile); }
        }
    }
    if (Ready && !Next.isEmpty()) {
        const bool NewFrame = presentedGeneration_ != generation_ || presentedPage_ != index_ || transitionPending_;
        presentedTiles_ = std::move(Next); presentedPage_ = index_; presentedLastPage_ = index_;
        for (const auto& P : Places) presentedLastPage_ = qMax(presentedLastPage_,P.page_);
        presentedGeneration_ = generation_; transitionPending_ = false;
        int Pinned=0; for (const auto& Tile : presentedTiles_) Pinned+=qMax(1,int(Tile.image_.sizeInBytes()/1024));
        tiles_.setMaxCost(qMax(32*1024,160*1024-Pinned));
        if (NewFrame) {
            ++presentedFrames_; lastTransitionMs_=transitionClock_.isValid()?transitionClock_.nsecsElapsed()/1e6:0;
            const auto Generation=generation_;
            QTimer::singleShot(0,this,[this,Generation] { if(Generation==generation_){emit FramePresented(presentedPage_);emit Changed();} });
        }
    }
    bool PreviewShown = false;
    const bool PreviewColorsMatch = brightness_ == 0 && contrast_ == 1 && gamma_ == 1 && sharpness_ == 0 && !grayscale_ && !invert_;
    if (!Ready && PreviewColorsMatch && layoutReady(index_) && (presentedTiles_.isEmpty() || presentedPage_ != index_)) {
        // Switch the whole spread together as soon as all its source previews are available.
        QList<QImage> Frames;
        for (const auto& P : Places) {
            auto Frame = previews_.value(P.page_);
            if (Frame.isNull()) if (const auto* Page = pageSource(P.page_)) Frame = watermarks_->Source(P.page_,Page->image_);
            if (Frame.isNull()) break;
            Frames.append(Frame);
        }
        if (!Frames.isEmpty() && Frames.size() == Places.size()) {
            for (int I = 0; I < Frames.size(); ++I) {
                const auto& P = Places[I];
                const auto& Frame = Frames[I];
                const auto Size = sizes_[P.page_];
                const qreal X = qreal(Frame.width()) / qMax(1, Size.width());
                const qreal Y = qreal(Frame.height()) / qMax(1, Size.height());
                Painter.drawImage(P.rect_, Frame, QRectF(P.crop_.x()*X, P.crop_.y()*Y, P.crop_.width()*X, P.crop_.height()*Y));
            }
            PreviewShown = true;
        }
    }
    if (!PreviewShown)
        for (const auto& Tile : presentedTiles_) Painter.drawImage(Tile.rect_,Tile.image_);
    if (!Error.isEmpty()) {
        transitionPending_=false;
        const QRect Banner(0,0,viewport()->width(),64);Painter.fillRect(Banner,palette().brush(QPalette::Base));
        Painter.setPen(palette().color(QPalette::Text));
        Painter.drawText(Banner.adjusted(8,2,-8,-2),Qt::AlignLeft|Qt::AlignVCenter|Qt::TextWordWrap,
            tr("%1 페이지를 읽지 못했습니다. 다시 읽거나 다른 페이지로 이동할 수 있습니다. %2").arg(index_+1).arg(Error));
    } else if (transitionPending_ && !PreviewShown && presentedPage_ != index_) {
        // A small centred capsule: the top edge belongs to the full screen controls.
        const auto Text = tr("%1 페이지 불러오는 중…").arg(index_+1);
        const QFontMetrics Metrics(Painter.font());
        const QSizeF Size(Metrics.horizontalAdvance(Text) + 36, Metrics.height() + 16);
        const QRectF Notice(QPointF((viewport()->width() - Size.width()) / 2, (viewport()->height() - Size.height()) / 2), Size);
        ImageReadingNavigator::PaintOverlay(Painter, Notice, Notice.height() / 2);
        Painter.setPen(QColor(0xf1, 0xf4, 0xf8));
        Painter.drawText(Notice, Qt::AlignCenter, Text);
    }
    return Ready;
}
void ImageReadingView::startReadingAnalysis()
{
    if (analysisStarted_ || book_->readingAnalysis_.mode_ >= 0 || book_->readingAnalysis_.cached_ || modeOrigin_ == "user"
        || book_->subpagesPending_ || book_->pages_.size() < 8 || presentedPage_ != index_ || presentedTiles_.isEmpty())
        return;

    analysisStarted_ = true;
    ImageTraceSpan Presented("comic.first-paint", book_->path_);
    const auto Generation = bookGeneration_;
    const auto Stop = bookStop_;
    auto* Watcher = new QFutureWatcher<ImageReadingAnalysis>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation] {
        auto Analysis = Watcher->result();
        DeleteCompletedImageWork(Watcher);
        if (Generation != bookGeneration_ || Analysis.revision_.isEmpty()) return;

        // Undecided is kept as well, so that the next opening does not look again.
        book_->readingAnalysis_ = std::move(Analysis);
        if (modeOrigin_ != "user" && book_->readingAnalysis_.mode_ >= 0) {
            const auto Relative = State()["relative"].toDouble();
            modeOrigin_ = "auto";
            if (mode_ != Mode(book_->readingAnalysis_.mode_)) {
                SetMode(Mode(book_->readingAnalysis_.mode_), false);
                GoTo(index_, Relative);
            }
        }
        changed();
    });
    // Independent entry reads only start after a paint and do not consume a
    // viewport decode slot or the book's sequential-read session.
    Watcher->setFuture(QtConcurrent::run([Book = book_, Stop] {
        storage::OperationContext Context;
        Context.stopToken_ = Stop->get_token();
        return InspectImageBook(Book, std::move(Context));
    }));
}
void ImageReadingView::prefetch()
{
    if (suspended_ || !book_ || animation_->Playing()) return;
    watermarks_->Process();
    expandSubpages();
    // On a file server the pages ahead come first. The analysis reads all over the book.
    const auto Rest = qScopeGuard([this] {
        if (book_ && book_->remote_ && sourceStops_.isEmpty() && (mode_ == Webtoon || !missingAhead())) startReadingAnalysis();
    });
    if (!book_->remote_) startReadingAnalysis();
    // Network reads must not wait for CPU tile refinement. Start nearby pages
    // before they enter the viewport; requestSource still limits I/O to two jobs.
    if (mode_ == Webtoon) {
        const QRectF Screen = viewport()->rect();
        auto Places = placements();
        for (const auto &P : Places)
            if (P.rect_.intersects(Screen) && !pageSource(P.page_) && !pageErrors_.contains(P.page_)) {
                requestSource(P.page_);
                return;
            }
        if (direction_ < 0) std::reverse(Places.begin(), Places.end());
        const qreal Distance = Screen.height() * webtoonLookahead_;
        const QRectF Ahead(Screen.left(), direction_ > 0 ? Screen.bottom() : Screen.top() - Distance,
                           Screen.width(), Distance);
        for (const auto &P : Places) {
            if (!P.rect_.intersects(Ahead) || pageErrors_.contains(P.page_)) continue;
            if (!pageSource(P.page_)) {
                if (sourceStops_.isEmpty()) requestSource(P.page_);
                return;
            }
            if (workers_ != 0) continue;
            auto Tiles = visibleTiles(P, Ahead);
            if (direction_ < 0) std::reverse(Tiles.begin(), Tiles.end());
            for (const auto &Tile : Tiles)
                if (!tiles_.contains(renderKey(P, Tile))) { request(P, Tile); return; }
        }
        return;
    }
    if (!layoutReady(index_) || pageErrors_.contains(index_)) return;
    for (const auto &P : placements())
        if (!pageSource(P.page_)) return;
    if (!sourceStops_.isEmpty()) return;
    const int Next=index_+groupCount(index_), Previous=previousGroups_.value(index_,index_>=2 && groupCount(index_-2)==2 ? index_-2 : index_-1);
    const QList<int> Groups = direction_ > 0 ? QList<int>{Next,Previous} : QList<int>{Previous,Next};
    for (const int Page : Groups) {
        if (Page == Groups.last())
            if (const auto Ahead = missingAhead()) { requestSource(*Ahead); return; }
        if (Page < 0 || Page >= sizes_.size() || Page == index_ || pageErrors_.contains(Page)) continue;
        if (!pageSource(Page) && !pageErrors_.contains(Page)) { requestSource(Page); return; }
        if (!layoutReady(Page)) { requestSource(Page+1); return; }
        if (transitionPending_ || presentedPage_ != index_ || workers_) return;
        for (const auto& P : placements(Page)) {
            if (!pageSource(P.page_) && !pageErrors_.contains(P.page_)) { requestSource(P.page_); return; }
            for (const auto& Tile : visibleTiles(P, viewport()->rect()))
                if (!tiles_.contains(renderKey(P,Tile))) { request(P,Tile); if(workers_>=2)return; }
        }
    }
}

// The next page to read in advance from an archive on a file server. One at a
// time and in order, so that a single pass over the archive serves them.
std::optional<int> ImageReadingView::missingAhead() const
{
    if (!book_->remote_) return {};
    // At most half of the page cache, so that the pages already read stay for turning back.
    const auto* Current = pageSource(index_);
    const auto Bytes = Current ? qint64(Current->image_.sizeInBytes()) + Current->bytes_.size() : 0;
    const int Pages = int(std::clamp(192ll * 1024 * 1024 / std::max(1ll, Bytes), 1ll, static_cast<long long>(PagesAhead)));
    const int First = direction_ > 0 ? index_ + groupCount(index_) : index_ - 1;
    for (int Count = 0; Count < Pages; ++Count) {
        const int Page = First + Count * direction_;
        if (Page < 0 || Page >= sizes_.size()) break;
        if (!pageSource(Page) && !pageErrors_.contains(Page)) return Page;
    }
    return {};
}

bool ImageReadingView::paintAdjustmentPreview(QPainter &Painter)
{
    if (!adjustmentPreview_) return false;
    const auto [Field, Value] = *adjustmentPreview_;
    const auto PreviewValue = [this, Field, Value](double ImageReadingView::*Current) {
        return Field == Current ? Value : this->*Current;
    };
    const auto Bright = PreviewValue(&ImageReadingView::brightness_);
    const auto Contrast = PreviewValue(&ImageReadingView::contrast_);
    const auto Gamma = PreviewValue(&ImageReadingView::gamma_);
    const auto Sharp = PreviewValue(&ImageReadingView::sharpness_);
    const QRectF Bounds = viewport()->rect();
    if (Bounds.isEmpty()) return false;
    // Limit the preview to visible pixels and cap its size independently of the
    // source dimensions and screen DPI. Confirmed values use the normal tile renderer.
    const auto Scale = qMin(1., 768. / qMax(Bounds.width(), Bounds.height()));
    QList<PresentedTile> PreviewTiles;
    for (const auto &Place : placements())
    {
        const auto Visible = Place.rect_.intersected(Bounds);
        if (Visible.isEmpty()) continue;
        const auto* Data=pageSource(Place.page_);
        const auto Display=Data ? watermarks_->Source(Place.page_,Data->image_) : QImage{};
        const auto* Source=&Display;
        if (!Source || Source->isNull() || pageErrors_.contains(Place.page_)) return false;

        const auto X = Place.crop_.width() / Place.rect_.width();
        const auto Y = Place.crop_.height() / Place.rect_.height();
        const QRectF Crop(Place.crop_.x() + (Visible.x() - Place.rect_.x()) * X,
                          Place.crop_.y() + (Visible.y() - Place.rect_.y()) * Y,
                          Visible.width() * X, Visible.height() * Y);
        const auto Size = (Visible.size() * Scale).toSize().expandedTo(QSize(1, 1));
        QImage Preview(Size, QImage::Format_ARGB32_Premultiplied);
        if (Preview.isNull()) return false;
        Preview.fill(Qt::transparent);
        {
            QPainter Draw(&Preview);
            Draw.setCompositionMode(QPainter::CompositionMode_Source);
            Draw.setRenderHint(QPainter::SmoothPixmapTransform);
            const auto SX=qreal(Source->width())/Data->SourceSize().width(),SY=qreal(Source->height())/Data->SourceSize().height();
            Draw.drawImage(QRectF(QPointF(), Size), *Source, QRectF(Crop.x()*SX,Crop.y()*SY,Crop.width()*SX,Crop.height()*SY));
        }
        const auto Profile = Source->colorSpace();
        Preview.setColorSpace(Profile.colorModel() == QColorSpace::ColorModel::Rgb ? Profile : QColorSpace(QColorSpace::SRgb));
        const auto Target = ImageEncodedColorSpace(*Source, Preview.colorSpace(), displayColor_);
        Preview.convertToColorSpace(Target);
        Adjust(Preview, Bright, Contrast, Gamma, grayscale_, invert_, Sharp);
        PreviewTiles.append({Visible, std::move(Preview)});
    }
    for (const auto &Tile : PreviewTiles) Painter.drawImage(Tile.rect_, Tile.image_);
    return !PreviewTiles.isEmpty();
}
void ImageReadingView::paintEvent(QPaintEvent *)
{
    QTimer::singleShot(0,this,&ImageReadingView::prefetch);
    setToolTip(book_ && !book_->listingWarning_.isEmpty()?tr("일부 목록만 확인했습니다: %1").arg(book_->listingWarning_):QString{});
    QPainter Painter(viewport());
    Painter.fillRect(viewport()->rect(), palette().brush(QPalette::Base));
    if (!book_)
    {
        Painter.setPen(palette().color(QPalette::Text));
        Painter.drawText(viewport()->rect(), Qt::AlignCenter, error_.isEmpty() ? tr("불러오는 중…") : error_);
        return;
    }
    if (paintAdjustmentPreview(Painter)) return;
    if (mode_ != Webtoon) {
        paintGroup(Painter);
        if (!pageWarnings_.value(index_).isEmpty()) {
            Painter.setPen(palette().color(QPalette::Text));
            Painter.drawText(QRect(8,viewport()->height()-32,viewport()->width()-16,28),tr("손상된 파일에서 복구한 이미지입니다."));
        }
        return;
    }
    const qreal Dpr = devicePixelRatioF();
    QList<PresentedTile> Next;
    bool Ready = true;
    QList<Placement> Errors;
    for (const auto &P : placements())
    {
        const auto Visible = P.rect_.intersected(QRectF(viewport()->rect()));
        if (Visible.isEmpty()) continue;
        if (pageErrors_.contains(P.page_)) { Errors.append(P); continue; }
        auto Preview = previews_.value(P.page_);
        if (Preview.isNull()) if (auto* Source = sources_.object(P.page_)) Preview = watermarks_->Source(P.page_,Source->image_);
        if (!Preview.isNull()) Next.append({P.rect_, Preview});
        for (const auto &Tile : visibleTiles(P, viewport()->rect()))
        {
            if (auto *Image = tiles_.object(renderKey(P, Tile)))
                Next.append({QRectF(P.rect_.left() + Tile.x() / Dpr, P.rect_.top() + Tile.y() / Dpr,
                                   Tile.width() / Dpr, Tile.height() / Dpr), *Image});
            else
            {
                if (Preview.isNull()) Ready = false;
                request(P, Tile);
            }
        }
    }
    // A wheel step may expose a page whose network read has not completed.
    // Keep the last complete viewport until all visible pages have pixels,
    // rather than flashing the background between consecutive scroll frames.
    if (Ready || presentedTiles_.isEmpty()) {
        presentedTiles_ = std::move(Next);
        if (Ready) { presentedPage_ = index_; transitionPending_ = false; }
    }
    for (const auto &Tile : presentedTiles_) Painter.drawImage(Tile.rect_, Tile.image_);
    if (Ready) for (const auto &P : Errors) {
        Painter.setPen(palette().color(QPalette::Text));
        Painter.drawText(P.rect_.intersected(QRectF(viewport()->rect())), Qt::AlignCenter,
            tr("이 페이지를 읽지 못했습니다.\n다른 페이지로 이동하거나 마우스 오른쪽 메뉴에서 다시 읽을 수 있습니다.\n%1").arg(pageErrors_.value(P.page_)));
    }
    if (presentedTiles_.isEmpty() && Errors.isEmpty()) {
        Painter.setPen(palette().color(QPalette::Text));
        Painter.drawText(viewport()->rect(), Qt::AlignCenter, tr("불러오는 중…"));
    }
    // Per-page previews are normal while scrolling; a transient top banner
    // would itself flash each time a nearby source starts or completes.
    if(!book_->listingWarning_.isEmpty() || !pageWarnings_.value(index_).isEmpty()){
        const QRect Banner(0,0,viewport()->width(),44);Painter.fillRect(Banner,palette().brush(QPalette::Base));
        Painter.setPen(palette().color(QPalette::Text));Painter.drawText(Banner.adjusted(8,2,-8,-2),Qt::AlignLeft|Qt::AlignVCenter|Qt::TextWordWrap,
            tr("손상되거나 불완전한 파일에서 읽을 수 있는 내용만 표시하고 있습니다."));
    }
}
bool ImageReadingView::event(QEvent *E)
{
    const auto Result = QAbstractScrollArea::event(E);
    if ((E->type() == QEvent::ScreenChangeInternal || E->type() == QEvent::DevicePixelRatioChange) && animation_)
        rebuild();
    return Result;
}
void ImageReadingView::resizeEvent(QResizeEvent *Event)
{
    rebuilding_ = true;
    QAbstractScrollArea::resizeEvent(Event);
    rebuild();
}
void ImageReadingView::GoTo(int Index, double Relative)
{
    if (!book_ || Index < 0 || Index >= book_->pages_.size())
        return;
    if (index_ != Index)
    {
        resetAnimation();
        currentSource_ = {};
    }

    const bool NewPage = index_ != Index;
    if (NewPage) { direction_ = Index > index_ ? 1 : -1; transitionClock_.start(); transitionPending_ = false; }
    if (NewPage) forgetPassingErrors();
    index_ = Index; trimSourceWork();
    if (auto* Source = sources_.object(Index)) { currentSource_ = *Source; knownSizes_.insert(Index); sizes_[Index] = Source->SourceSize(); }
    if (NewPage && mode_ != Webtoon)
    {
        splitPart_ = 0;
        rebuild(false);
    }
    relative_ = qBound(0., Relative, 1.);
    error_.clear();
    QSignalBlocker Block(verticalScrollBar());
    if (mode_ == Webtoon)
    {
        const qreal Y = webtoonTops_[Index] + relative_ * webtoonPageSize(sizes_[Index]).height();
        setScrollPosition(Y);
    }
    else
        setScrollPosition(qBound(0., Relative, 1.) * extent_);
    changed();
    // Embedded previews wait for a page image before showing the native window.
    // A hidden viewport never receives the paint event that normally starts this read.
    requestSource(index_);
}
void ImageReadingView::SeekProgress(int Value)
{
    if (!book_ || book_->pages_.isEmpty() || volumePending_) return;
    if (mode_ == Webtoon)
        verticalScrollBar()->setValue(qBound(0, Value, verticalScrollBar()->maximum()));
    else
        GoTo(qBound(0, Value, int(book_->pages_.size()) - 1));
}
QStringList ImageReadingView::PageNames() const
{
    QStringList Names;
    if (book_) for (const auto &Page : book_->pages_) Names << Page.name_;
    return Names;
}
void ImageReadingView::Move(int Direction, bool OnePage)
{
    if (volumePending_) {
        pendingMoves_.append({Direction, OnePage});
        return;
    }
    if (!book_) return;
    if (mode_ == Webtoon && !OnePage)
    {
        const auto Before = verticalScrollBar()->value();
        setScrollPosition(scrollPosition() + Direction * viewport()->height() * .9);
        if (Before == verticalScrollBar()->value() && Direction > 0 && automaticNext_)
            openSiblingBook(1);
        return;
    }
    if (split_ && knownSizes_.contains(index_) && sizes_[index_].width() >= sizes_[index_].height())
    {
        if (Direction > 0 && splitPart_ == 0)
        {
            splitPart_ = 1;
            rebuild();
            changed();
            return;
        }
        if (Direction < 0 && splitPart_ == 1)
        {
            splitPart_ = 0;
            rebuild();
            changed();
            return;
        }
    }
    if (!OnePage && verticalScrollBar()->maximum() > 0)
    {
        const auto Before = verticalScrollBar()->value();
        setScrollPosition(scrollPosition() + Direction * viewport()->height() * .9);
        if (Before != verticalScrollBar()->value())
            return;
    }
    int Step = 1;
    if (mode_ == Comic && !OnePage && Direction > 0)
        Step = placements().size();
    if (mode_ == Comic && !OnePage && !split_ && Direction < 0) {
        const int Previous = previousGroups_.value(index_, index_ >= 2 && groupCount(index_-2) == 2 ? index_-2 : index_-1);
        Step = index_ - Previous;
    }
    const int Next = index_ + Direction * Step;
    if (Next >= book_->pages_.size())
    {
        if (automaticNext_)
            openSiblingBook(1);
        return;
    }
    if (Next < 0)
        return;
    if (Direction > 0) previousGroups_[Next] = index_;
    GoTo(Next);
    if (Direction < 0 && split_) { splitPart_ = 1; rebuild(false); }

}
void ImageReadingView::OpenVolume(int Direction)
{
    if (!book_ || volumePending_ || (Direction != 1 && Direction != -1)) return;
    const auto& Starts = book_->chapterStarts_;
    const auto Next = std::upper_bound(Starts.cbegin(), Starts.cend(), index_);
    if (Direction > 0 && Next != Starts.cend()) {
        GoTo(*Next);
        return;
    }
    if (Direction < 0 && Next - Starts.cbegin() >= 2) {
        GoTo(*(Next - 2));
        return;
    }
    openSiblingBook(Direction);
}
void ImageReadingView::openSiblingBook(int Direction)
{
    if (!book_ || volumePending_)
        return;
    if (volumeNavigator_ && volumeNavigator_(Direction)) return;
    volumePending_ = true;
    emit Changed();
    const auto Path = book_->path_;
    const auto Generation = bookGeneration_;
    const auto Stop = bookStop_;
    auto *Watcher = new QFutureWatcher<QStringList>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this,
            [this, Watcher, Generation, Direction]
            {
                auto Candidates = Watcher->result();
                DeleteCompletedImageWork(Watcher);
                if (Generation != bookGeneration_)
                    return;
                volumePending_ = false;
                if (Candidates.isEmpty())
                {
                    pendingMoves_.clear();
                    error_ = tr("이어서 읽을 권이 없습니다.");
                    changed();
                    return;
                }
                QString Path = Candidates.first();
                if (Candidates.size() > 1)
                {
                    bool Ok = false;
                    Path = hc::ui::InputDialog::getItem(this, Direction > 0 ? tr("다음 권 선택") : tr("이전 권 선택"), tr("같은 권의 후보가 여러 개입니다."),
                                                 Candidates, 0, false, &Ok);
                    if (!Ok) { pendingMoves_.clear(); emit Changed(); return; }
                }
                openVolumePath(Path);
            });
    Watcher->setFuture(
        QtConcurrent::run(imagePool_.get(),[Path, Direction, Stop] { return NextImageBooks(Path, Direction, Stop->get_token()); }));
}
void ImageReadingView::LoadVolume(std::shared_ptr<ImageBook> Book)
{
    const int TabPolicy = watermarks_->TabPolicy();
    Load(std::move(Book));
    watermarks_->RestoreTabPolicy(TabPolicy);
    GoTo(0);
}
void ImageReadingView::openVolumePath(const QString &Path)
{
    volumePending_ = true;
    const auto Generation = bookGeneration_;
    const auto Stop = bookStop_;
    auto *Watcher = new QFutureWatcher<storage::Result<std::shared_ptr<ImageBook>>>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this,
            [this, Watcher, Generation, Path]
            {
                auto Result = Watcher->result();
                DeleteCompletedImageWork(Watcher);
                if (Generation != bookGeneration_)
                    return;
                volumePending_ = false;
                if (!Result.HasValue())
                {
                    pendingMoves_.clear();
                    error_ = QString::fromStdString(Result.Failure().code_);
                    changed();
                    return;
                }
                const auto Moves = std::exchange(pendingMoves_, {});
                LoadVolume(Result.Value());
                emit VolumeChanged(Path);
                for (const auto& MoveKey : Moves) Move(MoveKey.first, MoveKey.second);
            });
    Watcher->setFuture(QtConcurrent::run(imagePool_.get(),
        [Path, Stop, Private = readsPrivately()]
        {
            storage::OperationContext Context;
            Context.stopToken_ = Stop->get_token();
            Context.contentCache_.emplace().privateReading_ = Private;
            return OpenImageBook(Path, Context, false);
        }));
}
void ImageReadingView::wheelEvent(QWheelEvent *Event)
{
    const auto Delta = Event->pixelDelta().isNull() ? Event->angleDelta() : Event->pixelDelta();
    if (Event->modifiers() & Qt::ControlModifier)
    {
        if (Delta.y())
            Zoom(Delta.y() > 0 ? 1.1 : 1 / 1.1);
    }
    else if (!Event->pixelDelta().isNull() && (mode_ == Webtoon || verticalScrollBar()->maximum()))
    {
        const auto Before = scrollPosition();
        setScrollPosition(Before - Delta.y());
        if (Before == scrollPosition() && Delta.y() < 0 && automaticNext_)
            openSiblingBook(1);
        if (Delta.x())
            horizontalScrollBar()->setValue(horizontalScrollBar()->value() - Delta.x());
    }
    else if (Delta.y())
        Move(Delta.y() < 0 ? 1 : -1);
    Event->accept();
}
bool ImageReadingView::RunCommand(const QString& Id)
{
    if (Id.startsWith("image.watermark")) { watermarks_->Run(Id); return true; }
    if (Id == "image.webtoon") SetMode(Webtoon);
    else if (Id == "image.singlePage") SetMode(Single);
    else if (Id == "image.pageList") navigator_->ShowPages();
    else if (Id == "image.retryPage") RetryPage();
    else if (Id == "image.comicRTL" || Id == "image.comicLTR") {
        SetRightToLeft(Id == "image.comicRTL");
        SetMode(Comic);
    }
    else if (Id == "image.fitWidth") SetFit(2);
    else if (Id == "image.scrollDown") setScrollPosition(scrollPosition() + 40);
    else if (Id == "image.scrollUp") setScrollPosition(scrollPosition() - 40);
    else if (Id == "image.next" || Id == "image.pageNext") Move(1);
    else if (Id == "image.previous" || Id == "image.previousSpace" || Id == "image.pagePrevious") Move(-1);
    else if (Id == "image.pageNextSingle") Move(1, true);
    else if (Id == "image.pagePreviousSingle") Move(-1, true);
    else if (Id == "image.first") GoTo(0);
    else if (Id == "image.last" && book_) GoTo(book_->pages_.size() - 1);
    else if (Id == "image.volumeNext") OpenVolume(1);
    else if (Id == "image.volumePrevious") OpenVolume(-1);
    else if (Id == "image.right") Move(mode_ == Webtoon || !rtl_ ? 1 : -1, mode_ == Webtoon);
    else if (Id == "image.left") Move(mode_ == Webtoon || !rtl_ ? -1 : 1, mode_ == Webtoon);
    else return false;
    return true;
}
void ImageReadingView::keyPressEvent(QKeyEvent *E)
{
    if (E->key() == Qt::Key_Down)
        setScrollPosition(scrollPosition() + 40);
    else if (E->key() == Qt::Key_Up)
        setScrollPosition(scrollPosition() - 40);
    else if (E->key() == Qt::Key_Space)
        Move(E->modifiers() & Qt::ShiftModifier ? -1 : 1);
    else if (E->key() == Qt::Key_Backspace && E->modifiers() == Qt::NoModifier)
        Move(-1);
    else if (E->key() == Qt::Key_PageDown)
        Move(1, E->modifiers() & Qt::ShiftModifier);
    else if (E->key() == Qt::Key_PageUp)
        Move(-1, E->modifiers() & Qt::ShiftModifier);
    else if (E->key() == Qt::Key_Home)
        GoTo(0);
    else if (E->key() == Qt::Key_End && book_)
        GoTo(book_->pages_.size() - 1);
    else if (E->key() == Qt::Key_BracketRight)
        OpenVolume(1);
    else if (E->key() == Qt::Key_BracketLeft)
        OpenVolume(-1);
    else if (E->key() == Qt::Key_Right)
        Move(mode_ == Webtoon || !rtl_ ? 1 : -1, mode_ == Webtoon);
    else if (E->key() == Qt::Key_Left)
        Move(mode_ == Webtoon || !rtl_ ? -1 : 1, mode_ == Webtoon);
    else
    {
        QAbstractScrollArea::keyPressEvent(E);
        return;
    }
    E->accept();
}
QString ImageReadingView::CurrentName() const
{
    return book_ && !book_->pages_.isEmpty() ? book_->pages_[index_].name_ : QString{};
}
QImage ImageReadingView::CurrentImage() const
{
    const auto* Source=pageSource(index_);
    if(!Source)return {};
    return Source->originalSize_.isValid()?DecodeCapturedOriginal(Source->bytes_,Source->originalSize_):Source->image_;
}
void ImageReadingView::StepAnimation(int Direction)
{
    if (animationPage_ == index_)
        animation_->Step(Direction);
}
void ImageReadingView::ToggleAnimation()
{
    if (!book_ || animationPending_)
        return;
    if (animationPage_ == index_)
    {
        animation_->Play(!animation_->Playing());
        return;
    }
    animationPending_ = true;
    const auto Book = book_;
    const auto Index = index_;
    const auto Generation = bookGeneration_;
    const auto Stop = bookStop_;
    auto *Watcher = new QFutureWatcher<storage::Result<ImagePageContent>>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this,
            [this, Watcher, Index, Generation]
            {
                auto Result = Watcher->result();
                DeleteCompletedImageWork(Watcher);
                if (Generation != bookGeneration_)
                    return;
                animationPending_ = false;
                if (Index != index_)
                    return;
                if (!Result.HasValue())
                {
                    error_ = QString::fromStdString(Result.Failure().code_);
                    changed();
                    return;
                }
                animationPage_ = Index;
                animationGeneration_ = bookGeneration_;
                animation_->Load(Result.Value().bytes_);
                animation_->Play(true);
            });
    Watcher->setFuture(QtConcurrent::run(imagePool_.get(),
        [Book, Index, Stop]
        {
            storage::OperationContext C;
            C.stopToken_ = Stop->get_token();
            return ReadImagePage(Book, Index, C);
        }));
}
QJsonObject ImageReadingView::State() const
{
    double Relative = relative_;
    if (mode_ != Webtoon)
        Relative = book_ && !sizes_.isEmpty() && extent_ > 0 ? qBound(0., scrollPosition() / extent_, 1.) : 0;
    int LastPage=index_;
    if(mode_!=Webtoon){const auto Places=placements();for(const auto& Place:Places)LastPage=qMax(LastPage,Place.page_);}
    return {{"presentedPage",presentedPage_},{"presentedLastPage",presentedLastPage_},
            {"presentedName",book_ && presentedPage_>=0 && presentedPage_<book_->pages_.size()?book_->pages_[presentedPage_].name_:QString{}},
            {"sourceJobs",sourceStops_.size()},{"renderJobs",workers_},
            {"transitioning",transitionPending_},{"transitionMs",lastTransitionMs_},
            {"renderRequests",double(renderRequests_)},{"sourceReads",double(sourceReads_)},{"presentedFrames",double(presentedFrames_)},
            {"lastPage",LastPage},{"page", index_},
            {"pageCount", book_ ? book_->pages_.size() : 0},
            {"listingWarning",book_?book_->listingWarning_:QString{}},{"discoveringPages",book_&&book_->subpagesPending_},
            {"pageName", CurrentName()},
            {"pageWarning",pageWarnings_.value(index_)},{"pageError",pageErrors_.value(index_)},{"failedPages",pageErrors_.size()},
            {"book", book_ ? book_->path_ : QString{}},
            {"mode", int(mode_)},
            {"modeOrigin",modeOrigin_},{"readingAnalysis",book_?book_->readingAnalysis_.Json():QJsonObject{}},
            {"relative", Relative},
            {"rtl", rtl_},
            {"cover", cover_},
            {"split", split_},
            {"part", splitPart_},
            {"filter", filter_},
            {"zoom", zoom_},
            {"automaticNext", automaticNext_},
            {"openingVolume", volumePending_},
            {"fit", mode_ == Webtoon ? webtoonFit_ : fit_},
            {"gap", gap_},
            {"brightness", brightness_},
            {"contrast", contrast_},
            {"gamma", gamma_},
            {"sharpness", sharpness_},
            {"grayscale", grayscale_},
            {"invert", invert_},
            {"bookmark", bookmark_},
            {"private", private_},
            {"rendering", IsBusy()},
            {"error", error_}};
}
bool ImageReadingView::readsPrivately() const
{
    return private_ || QCoreApplication::instance()->property("privateReading").toBool();
}
void ImageReadingView::persist()
{
    if (!book_ || book_->pages_.isEmpty() || readsPrivately())
        return;
    // No blocking GUI wait: retry a contended interprocess merge on the next timer tick.
    QLockFile Lock(historyFile() + ".lock");
    if (!Lock.tryLock(0))
    {
        saveTimer_.start();
        return;
    }
    QFile File(historyFile());
    QJsonObject Root;
    if (File.exists())
    {
        if (!File.open(QIODevice::ReadOnly))
        {
            error_ = tr("읽기 기록을 열 수 없습니다.");
            emit Changed();
            return;
        }
        const auto Doc = QJsonDocument::fromJson(File.readAll());
        File.close();
        if (!Doc.isObject())
        {
            error_ = tr("읽기 기록이 손상되어 저장을 보류했습니다.");
            emit Changed();
            return;
        }
        Root = Doc.object();
    }
    auto Entry = State();
    Entry.remove("rtl");
    Entry["fit"] = fit_;
    Entry["webtoonFit"] = webtoonFit_;
    Entry["revision"] = book_->revision_;
    Entry["pageId"] = book_->pages_[index_].id_;
    Entry["saved"] = double(QDateTime::currentMSecsSinceEpoch());
    Root[book_->path_] = Entry;
    while (Root.size() > 500)
    {
        QString Oldest;
        double Time = (std::numeric_limits<double>::max)();
        for (auto I = Root.constBegin(); I != Root.constEnd(); ++I)
        {
            const auto T = I.value().toObject()["saved"].toDouble();
            if (T < Time)
            {
                Time = T;
                Oldest = I.key();
            }
        }
        Root.remove(Oldest);
    }
    QSaveFile Out(historyFile());
    const auto Bytes = QJsonDocument(Root).toJson(QJsonDocument::Compact);
    if (!Out.open(QIODevice::WriteOnly) || Out.write(Bytes) != Bytes.size() || !Out.commit())
    {
        error_ = tr("읽기 기록을 저장할 수 없습니다.");
        emit Changed();
    }
}
bool ImageReadingView::IsBusy() const
{
    // The isolated host waits for idle before presenting its initially hidden window.
    // A hidden viewport cannot paint; its pending frame must not block that handshake.
    // Qt does not see that the native window above this one is hidden.
    const auto CanPaint = [this] {
        if (!isVisible()) return false;
        const auto* Window = window()->windowHandle();
        return !Window || !Window->handle() || QGuiApplication::platformName() != "windows" || IsWindowVisible(reinterpret_cast<HWND>(Window->winId()));
    };
    return (mode_ == Webtoon && workers_ > 0) || sourceStops_.contains(index_) || (groupCount(index_)==2 && sourceStops_.contains(index_+1))
        || (!suspended_ && book_ && mode_!=Webtoon && transitionPending_ && CanPaint())
        || volumePending_ || animationPending_ || animation_->IsBusy();
}
void ImageReadingView::resetAnimation()
{
    animationPage_ = -1;
    animationGeneration_ = 0;
    animation_->Clear();
}
void ImageReadingView::SetGap(int Value)
{
    gap_ = qBound(0, Value, 200);
    rebuild();
    changed();
}
void ImageReadingView::SetPrivate(bool Enabled)
{
    if (private_!=Enabled) { watermarks_->Reset(); invalidateRenders(); }
    private_ = Enabled;
    if (book_) book_->private_ = readsPrivately();
    if (Enabled)
        saveTimer_.stop();
    else
        changed();
}
void ImageReadingView::Bookmark()
{
    if (book_)
    {
        bookmark_ = State();
        bookmark_.remove("bookmark");
        changed();
    }
}
void ImageReadingView::OpenBookmark()
{
    if (!bookmark_.isEmpty())
        GoTo(bookmark_["page"].toInt(), bookmark_["relative"].toDouble());
}
void ImageReadingView::contextMenuEvent(QContextMenuEvent *E)
{
    // Accepted even without a book, so the window's own action list never opens over the reader.
    E->accept();
    if (!book_)
        return;
    auto *Menu = CreateContextMenu(this, E->reason()==QContextMenuEvent::Keyboard ? std::nullopt : std::optional<QPoint>(E->pos()));
    connect(Menu, &QMenu::aboutToHide, Menu, &QObject::deleteLater);
    Menu->popup(E->globalPos());
}
void ImageReadingView::SetWatermarkToolVisible(bool Visible)
{
    if (watermarkToolVisible_==Visible) return;
    watermarkToolVisible_=Visible;
    emit Changed();
}
bool ImageReadingView::ReviewingWatermark() const { return watermarks_->Reviewing(); }
QMenu *ImageReadingView::WatermarkMenu(QWidget *Parent) { return watermarks_->Menu(Parent); }
QString ImageReadingView::WatermarkStatus() const { return watermarks_->Status(true); }
QString ImageReadingView::WatermarkLabel() const { return watermarks_->Label(); }
QMenu *ImageReadingView::CreateContextMenu(QWidget *Parent, std::optional<QPoint> Point)
{
    // Prototype reading menus (comic and webtoon). Keys are display text only:
    // the window-level commands own the bindings.
    auto *Menu = new QMenu(Parent);
    Menu->setObjectName("imageReadingContextMenu");
    const bool Strip = mode_ == Webtoon;
    const auto Stored = AppSettings().value(QStringLiteral("shortcuts/bindings")).toJsonObject();
    const auto Bindings = DocumentShortcutRegistry::Bindings(DocumentShortcutRegistry::Validate(Stored).isEmpty() ? Stored : QJsonObject{});
    const auto Key = [&Bindings](const char *Id) {
        return QKeySequence::fromString(Bindings.value(Id).toString(), QKeySequence::PortableText).toString(QKeySequence::NativeText);
    };
    const auto Add = [this](QMenu *Into, const QString &Name, const QString &Text, const QString &Shortcut, std::function<void()> Run)
    {
        auto *Action = Into->addAction(Shortcut.isEmpty() ? Text : Text + QLatin1Char('\t') + Shortcut);
        Action->setObjectName(QStringLiteral("readingContext.") + Name);
        if (Run)
            connect(Action, &QAction::triggered, this, [Run = std::move(Run)] { Run(); });
        return Action;
    };
    const auto Check = [&Add](QMenu *Into, const QString &Name, const QString &Text, bool Checked, std::function<void(bool)> Run)
    {
        auto *Action = Add(Into, Name, Text, {}, {});
        Action->setCheckable(true);
        Action->setChecked(Checked);
        QObject::connect(Action, &QAction::triggered, Into, [Run = std::move(Run)](bool On) { Run(On); });
        return Action;
    };
    const auto Sub = [Menu](const QString &Name, const QString &Text)
    {
        auto *Child = Menu->addMenu(Text);
        Child->menuAction()->setObjectName(QStringLiteral("readingContext.") + Name);
        return Child;
    };
    // Commands that open another popup, a dialog or change the window run after this menu has closed.
    const auto Later = [this](std::function<void()> Run) -> std::function<void()>
    { return [this, Run = std::move(Run)] { QTimer::singleShot(0, this, Run); }; };

    if (!Strip) {
        Add(Menu, "open", tr("열기…"), Key("file.openWorkspace"), Later([this] { emit WorkspaceCommandRequested("file.openWorkspace"); }));
        Menu->addSeparator();
    }
    Add(Menu, "next", Strip ? tr("다음 화면") : tr("다음 쪽"), Key("image.next"), [this] { Move(1); });
    Add(Menu, "previous", Strip ? tr("이전 화면") : tr("이전 쪽"), Key(Strip ? "image.previousSpace" : "image.previous"),
        [this] { Move(-1); });
    Menu->addSeparator();
    Add(Menu, "goTo", Strip ? tr("이미지로 이동…") : tr("쪽으로 이동…"), Key("image.goToPage"), Later([this] { emit GoToRequested(); }));
    if (!Strip)
        Add(Menu, "pages", tr("페이지 목록…"), Key("image.pageList"), Later([this] { navigator_->ShowPages(); }));
    Menu->addSeparator();
    if (!Strip)
    {
        // 두 쪽 보기 switches between the comic spread and single pages, as the toolbar toggle does.
        Check(Menu, "spread", tr("두 쪽 보기"), mode_ == Comic, [this](bool On) { SetMode(On ? Comic : Single); });
        Add(Menu, "rightToLeft", rtl_ ? tr("왼쪽←오른쪽") : tr("왼쪽→오른쪽"), {}, [this] { SetRightToLeft(!rtl_); });
    }
    auto *Fit = Sub("fit", tr("맞춤"));
    auto *Fits = new QActionGroup(Fit);
    const QStringList FitNames{tr("원본 크기"), tr("창에 맞춤"), tr("너비 맞춤"), tr("높이 맞춤")};
    const char *FitIds[] = {"fitOriginal", "fitWindow", "fitWidth", "fitHeight"};
    const int CurrentFit = Strip ? webtoonFit_ : fit_;
    for (const int Value : Strip ? QList<int>{1, 2, 0} : QList<int>{1, 2, 3, 0})
        Fits->addAction(Check(Fit, FitIds[Value], FitNames[Value], CurrentFit == Value, [this, Value](bool) { SetFit(Value); }));
    if (Strip)
    {
        auto *Gap = Sub("gap", tr("이미지 간격"));
        auto *Gaps = new QActionGroup(Gap);
        for (const int Value : {0, 8, 16})
            Gaps->addAction(Check(Gap, QStringLiteral("gap%1").arg(Value), tr("%1 px").arg(Value), gap_ == Value,
                                  [this, Value](bool) { SetGap(Value); }));
    }
    Menu->addSeparator();
    Add(Menu, "bookmark", tr("책갈피 저장"), Key("image.bookmarkSave"), [this] { Bookmark(); });
    Add(Menu, "openBookmark", tr("책갈피로 이동…"), Key("image.bookmarkOpen"), [this] { OpenBookmark(); })->setEnabled(!bookmark_.isEmpty());
    Menu->addSeparator();
    retry_->setText(Strip ? tr("이 이미지 다시 읽기") : tr("이 쪽 다시 읽기"));
    const auto RetryKey = Key("image.retryPage");
    if (!RetryKey.isEmpty()) retry_->setText(retry_->text() + QLatin1Char('\t') + RetryKey);
    retry_->setEnabled(book_ != nullptr);
    Menu->addAction(retry_);
    auto *Correct = Sub("correct", tr("화질 보정"));
    addAdjustmentToggle(Correct, QStringLiteral("grayscale"), tr("회색조"), &ImageReadingView::grayscale_)->setObjectName("readingContext.grayscale");
    addAdjustmentToggle(Correct, QStringLiteral("invert"), tr("색 반전"), &ImageReadingView::invert_)->setObjectName("readingContext.invert");
    if (!Strip)
        Add(Correct, "brightness", tr("밝기…"), {}, Later([this] { showAdjustmentDialog(numericAdjustments_.front(), tr("밝기")); }));
    watermarks_->Menu(Menu,Point,true);
    // In full screen the same entry leaves it (F11 toggles).
    Add(Menu, "fullscreen", window()->isFullScreen() ? tr("전체 화면 해제") : tr("전체 화면"),
        QKeySequence::listToString(DocumentShortcutRegistry::ImageFullscreenKeys(Bindings), QKeySequence::NativeText),
        Later([this] { emit FullscreenRequested(); }));
    return Menu;
}
void ImageReadingView::mousePressEvent(QMouseEvent *E)
{
    if (E->button() == Qt::LeftButton)
    {
        dragging_ = true;
        dragPoint_ = E->pos();
        viewport()->setCursor(Qt::ClosedHandCursor);
        E->accept();
    }
    else
        QAbstractScrollArea::mousePressEvent(E);
}
void ImageReadingView::mouseMoveEvent(QMouseEvent *E)
{
    if (dragging_)
    {
        const auto Delta = E->pos() - dragPoint_;
        dragPoint_ = E->pos();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - Delta.x());
        setScrollPosition(scrollPosition() - Delta.y());
        E->accept();
    }
    else
        QAbstractScrollArea::mouseMoveEvent(E);
}
void ImageReadingView::mouseReleaseEvent(QMouseEvent *E)
{
    if (dragging_)
    {
        dragging_ = false;
        viewport()->unsetCursor();
        E->accept();
    }
    else
        QAbstractScrollArea::mouseReleaseEvent(E);
}
void ImageReadingView::SavePosition()
{
    saveTimer_.stop();
    persist();
}
void ImageReadingView::changed()
{
    suspended_ = false;
    viewport()->update();
    saveTimer_.start();
    emit Changed();
}
} // namespace hc::document
