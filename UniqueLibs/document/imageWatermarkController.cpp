#include "stdafx.h"
#include "imageWatermarkController.hpp"

/// 모듈
#include "imageReadingView.hpp"
#include "imageUpscaleRuntime.hpp"

/// UIs
#include "UniqueLibs/qtMessageDialog.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "core/AppSettings.h"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QToolTip>
#include <QUuid>
#include <QtConcurrent>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::document
{
namespace
{
QString Digest(const QString &Value)
{
    return QString::fromLatin1(QCryptographicHash::hash(Value.toUtf8(), QCryptographicHash::Sha256).toHex());
}
struct Result : watermark::RepairOutcome
{
    QList<QRect> filled_;
    bool postponed_ = false;
};
using MarkSamples = QList<watermark::MarkSample>;
constexpr qsizetype SampleBudget = 256 * 1024 * 1024;
constexpr qsizetype LargeSample = 12 * 1024 * 1024;

qsizetype SampleBytes(const MarkSamples &Pages)
{
    qsizetype Bytes = 0;
    for (const auto &Page : Pages) Bytes += Page.image_.sizeInBytes();
    return Bytes;
}
void ScaleSamples(MarkSamples &Pages, std::stop_token Stop)
{
    for (auto &Page : Pages)
    {
        if (Stop.stop_requested()) break;
        if (Page.image_.sizeInBytes() > LargeSample)
            Page.image_ = Page.image_.scaled(1200, 1666, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
}
QString MarkPosition(const QList<watermark::Mark> &Marks, const QString &Id, bool Detail)
{
    const QStringList Positions{QObject::tr("왼쪽 위"), QObject::tr("위"), QObject::tr("오른쪽 위"), QObject::tr("가운데"),
                                QObject::tr("왼쪽 아래"), QObject::tr("아래"), QObject::tr("오른쪽 아래")};
    const auto Found = std::find_if(Marks.cbegin(), Marks.cend(), [&](const auto &Item) { return Item.id_ == Id; });
    if (Id.startsWith("logo:")) return QObject::tr("%1 로고").arg(Id.mid(5).section('#', 0, 0));
    if (Found == Marks.cend()) return QObject::tr("표식");
    auto Name = Positions.value(Found->anchor_);
    if (Detail) Name = QObject::tr("%1 표식").arg(Name);
    const auto Index = std::count_if(Marks.cbegin(), Found, [&](const auto &Item) { return Item.anchor_ == Found->anchor_; });
    return Index ? QObject::tr("%1 %2").arg(Name).arg(Index + 1) : Name;
}
constexpr qsizetype MarkLimit = 40; // 저장하는 표식의 수
QStringList Policies()
{
    return {QObject::tr("수동"), QObject::tr("자동 찾기"), QObject::tr("자동 보정 · 허용 프로필만"),
            QObject::tr("자동 보정 · 반복 로고 포함")};
}
}

ImageWatermarkController::ImageWatermarkController(ImageReadingView *View) : QObject(View), view_(View)
{
    connect(&ImageUpscaleSettings::Instance(), &ImageUpscaleSettings::FillChanged, this, &ImageWatermarkController::fillChanged);
    for (auto *Part : {&ImageUpscaleRuntime::FillModel(), &ImageUpscaleRuntime::Instance()})
        connect(Part, &ImageUpscaleRuntime::Changed, this, [this] {
            if (!ImageUpscaleSettings::Instance().AiFill()) return;
            if (fillReady()) fillChanged();
            else if (initialized_) emit view_->Changed();
        });
}

bool ImageWatermarkController::isPrivate() const
{
    return view_->private_ || qApp->property("privateReading").toBool();
}

void ImageWatermarkController::Reset()
{
    ++serial_;
    stop_.request_stop();
    stop_ = std::stop_source();
    if (dialog_)
    {
        QObject::disconnect(dialog_, nullptr, this, nullptr);
        dialog_->reject();
        dialog_ = nullptr;
    }
    pageStop_.request_stop();
    stopLearning();
    surveyed_ = false;
    surveys_ = {};
    lessons_.clear();
    learned_.clear();
    stale_.clear();
    learnedCount_ = 0;
    attempts_ = unmatched_ = 0;
    interval_ = 12;
    observed_.clear();
    recent_.clear();
    marks_.clear();
    choices_.clear();
    markStore_ = {};
    encoded_.clear();
    samples_.clear();
    seen_.clear();
    candidates_.clear();
    corrected_.clear();
    postponed_.clear();
    waiting_.clear();
    draftPage_ = preferred_ = -1;
    draft_ = {};
    state_ = {};
    private_ = isPrivate();
    initialized_ = compare_ = false;
    storeOk_ = true;
    policy_ = 0;
    tabPolicy_ = -1;
    store_ = {};
    profiles_.clear();
    proposals_.clear();
    reasons_.clear();
    checked_.clear();
    sampleCount_.clear();
    patches_.clear();
    stamps_.clear();
    undo_.reset();
    message_.clear();
}

void ImageWatermarkController::RestoreTabPolicy(int Policy)
{
    if (Policy < 0 || Policy >= Policies().size() || isPrivate() || !storeOk_)
        return;
    tabPolicy_ = Policy;
    if (initialized_ && policy_ != Policy)
    {
        policy_ = Policy;
        refresh();
    }
}

int ImageWatermarkController::chapter(int Page) const
{
    return ImageWatermarkCleaner::Chapter(view_->book_->chapterStarts_, Page);
}
QString ImageWatermarkController::identity(int Page) const
{
    const auto &Entry = view_->book_->pages_.at(Page);
    return Digest(Entry.id_ + "\n" + Entry.sourceRevision_ + "\n" + QString::number(Entry.subpage_) + "\n" +
                  QString::number(Page));
}
QString ImageWatermarkController::chapterKey(int Page) const
{
    return "c" + identity(chapter(Page));
}
bool ImageWatermarkController::excluded(int Page) const
{
    return !state_.excluded_.isEmpty() &&
           (state_.excluded_.contains(identity(Page)) || state_.excluded_.contains(chapterKey(Page)));
}
void ImageWatermarkController::initialize()
{
    if (initialized_ && private_ != isPrivate())
        Reset();
    if (initialized_ || !view_->book_)
        return;
    initialized_ = true;
    private_ = isPrivate();
    if (private_)
        return;
    AppSettings Settings;
    policy_ = tabPolicy_ >= 0 ? tabPolicy_ : Settings.value("imageView/watermark/policy").toInt();
    if (policy_ < 0 || policy_ >= Policies().size())
        policy_ = 0;
    defaultStrength_ = qBound(0, Settings.value("imageView/watermark/defaultStrength").toInt(), 100);
    marksPath_ = QFileInfo(Settings.fileName()).absoluteDir().filePath("comic-watermark-marks-v1.json");
    independent_ = CanSampleMarks(*view_->book_);
    whole_ = CanSurveyMarks(*view_->book_);
    readMarks();
    path_ = QFileInfo(Settings.fileName()).absoluteDir().filePath("comic-watermarks-v1.json");
    bookId_ = Digest(view_->book_->path_ + "\n" + view_->book_->revision_);
    lessons_ = MarkChapters(*view_->book_);
    if (!lessons_.isEmpty())
    {
        // 책 전체에서 고른 표본에는 화마다 다른 판이 한두 장씩만 든다. 화마다 배우는 것으로 갈음한다.
        learnedCount_ = 20;
        surveyed_ = true;
        for (const auto &Value : std::as_const(surveys_))
        {
            const auto Entry = Value.toObject();
            if (Entry["book"].toString() != bookId_ || Entry["version"].toInt() != SurveyVersion) continue;
            const auto Done = Entry["chapters"].toObject();
            for (auto It = Done.begin(); It != Done.end(); ++It)
                learned_.insert(It.key().toInt(), It.value().toVariant().toStringList());
        }
    }
    storeOk_ = watermark::Read(path_, store_);
    if (!storeOk_)
    {
        policy_ = 0;
        message_ = tr("프로필을 읽을 수 없어 수동 보정만 사용합니다.");
        return;
    }
    for (auto Value : store_.value("profiles").toArray())
        profiles_ << Pattern::Decode(Value.toObject());
    const auto Book = store_.value("books").toObject()[bookId_].toObject();
    state_.blocked_ = Book["blocked"].toBool();
    state_.assigned_ = Book["assigned"].toObject();
    for (auto Value : Book["excluded"].toArray())
        state_.excluded_.insert(Value.toString());
}

bool ImageWatermarkController::save()
{
    if (isPrivate() || private_)
        return true;
    auto Books = store_.value("books").toObject();
    QJsonArray Excluded, Profiles;
    for (const auto &Key : std::as_const(state_.excluded_))
        Excluded.append(Key);
    for (const auto &Profile : std::as_const(profiles_))
        Profiles.append(Profile.Encode());
    if (state_.blocked_ || !Excluded.isEmpty() || !state_.assigned_.isEmpty())
        Books[bookId_] = QJsonObject{{"blocked", state_.blocked_}, {"excluded", Excluded}, {"assigned", state_.assigned_}};
    else
        Books.remove(bookId_);
    QJsonObject Next{{"version", 1}, {"profiles", Profiles}, {"books", Books}};
    if (!storeOk_ || !watermark::Write(path_, store_, Next))
    {
        message_ = tr("저장 실패 · 파일 잠금, 변경 또는 용량을 확인하고 책을 다시 여세요. 현재 탭에만 적용됩니다.");
        notify(message_);
        return false;
    }
    store_ = Next;
    message_.clear();
    return true;
}

ImageWatermarkController::Target ImageWatermarkController::target(std::optional<QPoint> Point) const
{
    Target Hit;
    if (!view_->book_ || view_->suspended_ || view_->presentedPage_ != view_->index_)
        return Hit;
    const QRectF Screen(view_->viewport()->rect());
    double Best = -1;
    for (const auto &P : view_->placements())
    {
        const auto Visible = P.rect_.intersected(Screen);
        if (Visible.isEmpty() || (Point && !Visible.contains(*Point)) || !view_->pageSource(P.page_))
            continue;
        const bool Strip = view_->mode_ == ImageReadingView::Webtoon;
        double Rank = Strip ? Visible.width() * Visible.height() : 0;
        if (Strip ? Visible.contains(Screen.center()) : P.page_ == preferred_)
            Rank = 1e15;
        if (Rank <= Best)
            continue;
        Best = Rank;
        Hit = {P.page_, view_->bookGeneration_, identity(P.page_), P.crop_,
               watermark::SourcePoint(P.rect_, P.crop_, Point ? QPointF(*Point) : Visible.center())};
    }
    return Hit;
}

bool ImageWatermarkController::valid(const Target &Item) const
{
    if (!view_->book_ || view_->suspended_ || Item.generation_ != view_->bookGeneration_ || Item.page_ < 0 ||
        Item.page_ >= view_->book_->pages_.size() || Item.key_ != identity(Item.page_) || private_ != isPrivate() ||
        !view_->pageSource(Item.page_) || view_->presentedPage_ != view_->index_)
        return false;
    for (const auto &P : view_->placements())
        if (P.page_ == Item.page_ && P.crop_ == Item.crop_ && P.rect_.intersects(QRectF(view_->viewport()->rect())))
            return true;
    return false;
}

QImage ImageWatermarkController::Source(int Page, const QImage &Original) const
{
    if (compare_ || private_ != isPrivate())
        return Original;
    const auto *Patch = patches_.object(Page);
    return Patch && Patch->source_ == Original.cacheKey() ? Patch->image_ : Original;
}
qint64 ImageWatermarkController::Version(int Page) const
{
    if (!patches_.contains(Page) || compare_ || private_ != isPrivate())
        return 0;
    const auto *Patch = patches_.object(Page);
    const auto *Data = Patch ? view_->pageSource(Page) : nullptr;
    return Data && Patch->source_ == Data->image_.cacheKey() ? Patch->image_.cacheKey() : 0;
}

void ImageWatermarkController::readMarks()
{
    marksOk_ = watermark::Read(marksPath_, markStore_, true);
    QSet<QString> Ids;
    for (const auto &Value : markStore_.value("marks").toArray())
    {
        const auto Item = Mark::Decode(Value.toObject());
        if (!Item || Ids.contains(Item->id_))
        {
            marksOk_ = false;
            marks_.clear();
            break;
        }
        Ids.insert(Item->id_);
        encoded_.insert(Item->id_, Value.toObject());
        marks_.append(*Item);
    }
    if (!marksOk_)
    {
        encoded_.clear();
        message_ = tr("저장한 표식을 읽을 수 없어 이번 책에서만 배웁니다.");
        return;
    }
    surveys_ = markStore_.value("surveys").toArray();
    const auto Choices = markStore_.value("choices").toObject();
    for (auto It = Choices.begin(); It != Choices.end(); ++It)
        if (Ids.contains(It.key()) && It.value().isBool()) choices_.insert(It.key(), It.value().toBool());
}

void ImageWatermarkController::saveMarks()
{
    if (private_ || isPrivate() || !marksOk_) return;
    QJsonArray Marks;
    QJsonObject Choices;
    // 최근에 본 순서다. 압축해도 너무 큰 표식은 이번 책에서만 쓴다.
    for (const auto &Item : std::as_const(marks_))
    {
        if (Marks.size() >= MarkLimit) break;
        // 순서나 사용 여부만 바뀐 표식을 화면 스레드에서 다시 압축하지 않는다.
        if (!encoded_.contains(Item.id_)) encoded_.insert(Item.id_, Item.Encode());
        const auto Value = encoded_.value(Item.id_);
        if (Value.isEmpty()) continue;
        Marks.append(Value);
        if (choices_.contains(Item.id_)) Choices[Item.id_] = choices_.value(Item.id_);
    }
    QJsonObject Next;
    for (;;)
    {
        Next = {{"version", 1}, {"marks", Marks}, {"choices", Choices}, {"surveys", surveys_}};
        if (QJsonDocument(Next).toJson(QJsonDocument::Compact).size() <= 8 * 1024 * 1024) break;
        Choices.remove(Marks.takeAt(Marks.size() - 1).toObject()["id"].toString());
    }
    if (Next == markStore_) return;
    if (watermark::Write(marksPath_, markStore_, Next, true)) markStore_ = Next;
    else
    {
        marksOk_ = false;
        message_ = tr("표식을 저장하지 못했습니다. 이번 책에서만 적용합니다.");
    }
}

std::shared_ptr<ImageWatermarkCleaner> ImageWatermarkController::Cleaner(QString *Reason)
{
    if (!view_->book_) return {};
    initialize();
    const auto None = [Reason](const QString &Text) {
        if (Reason) *Reason = Text;
        return std::shared_ptr<ImageWatermarkCleaner>();
    };
    if (state_.blocked_) return None(tr("이 책은 워터마크 보정을 해제했습니다. 워터마크 메뉴에서 다시 허용할 수 있습니다."));
    const bool Manual = private_ || isPrivate() || !storeOk_;
    ImageWatermarkCleaner::Rules Rules;
    // 저장 창에서 보정을 고른 것은 고쳐 달라는 뜻이다. 화면에서 찾기만 하거나 수동으로 두었어도 반복 로고까지 고친다.
    // 허용한 프로필만 쓰기로 한 선택은 지킨다.
    Rules.policy_ = Manual ? 0 : policy_ == 2 ? 2 : 3;
    Rules.strength_ = defaultStrength_;
    Rules.profiles_ = profiles_;
    Rules.chapters_ = state_.chapterRules_;
    for (auto It = state_.applied_.cbegin(); It != state_.applied_.cend(); ++It)
        if (!state_.automatic_.contains(It.key())) Rules.pages_.insert(It.key(), It.value());
    if (Manual && Rules.pages_.isEmpty() && Rules.chapters_.isEmpty())
        return None(storeOk_ ? tr("시크릿 읽기에서는 직접 지정한 워터마크만 보정합니다.") : message_);
    for (int Page = 0; Page < view_->book_->pages_.size(); ++Page)
        if (excluded(Page)) Rules.excluded_.insert(Page);
    if (!Manual)
    {
        Rules.marks_ = marks_;
        Rules.choices_ = choices_;
        Rules.learn_ = learnedCount_ < 20;
        Rules.whole_ = whole_;
        Rules.survey_ = whole_ && (!surveyed_ || surveying_) && !surveyedBefore();
        for (auto It = learned_.cbegin(); It != learned_.cend(); ++It)
            if (studied(It.key())) Rules.lessons_.insert(It.key(), It.value());
    }
    return std::make_shared<ImageWatermarkCleaner>(view_->book_, std::move(Rules));
}

void ImageWatermarkController::rememberUnrecognized(int Page)
{
    if (private_ || !policy_ || attempts_ >= 5 || observed_.contains(Page) || (!independent_ && learnedCount_ < 20)) return;
    const auto *Data = view_->pageSource(Page);
    if (!Data) return;
    // 여러 출처를 묶은 책에서는 책 전체 표본에 드문 표식도 지금 읽는 구간에 몰려 있다.
    // 같은 장을 다시 열거나 필터를 바꾼 것은 새 표본으로 세지 않는다.
    if (recent_.size() == 12) recent_.removeFirst();
    if (SampleBytes(samples_) + SampleBytes(recent_) + Data->image_.sizeInBytes() > SampleBudget) return;
    observed_.insert(Page);
    ++unmatched_;
    recent_.append({Page, Data->image_, Data->SourceSize()});
}

void ImageWatermarkController::learn()
{
    const auto Book = view_->book_;
    if (private_ || !policy_ || draftPage_ >= 0 || Book->pages_.size() < 4) return;
    const bool Again = learnedCount_ >= 20;
    if (Again && attempts_ >= 5) return;
    // 서버의 책은 처음 여섯 장으로 먼저 배우고, 그 뒤에는 책 전체에서 고른 장으로 한 번에 배운다.
    const bool Read = !Again && (independent_ || (whole_ && learnedCount_ >= 6));
    if (!Again && !Read)
    {
        // 장을 넘기며 캐시에서 빠져도 다시 읽지 않도록 같은 화소를 공유한다.
        for (const int Page : view_->sources_.keys())
        {
            if (samples_.size() >= 20) break;
            if (excluded(Page) || view_->pageWarnings_.contains(Page) || view_->animationPage_ == Page ||
                std::any_of(samples_.cbegin(), samples_.cend(), [Page](const auto &S) { return S.page_ == Page; })) continue;
            const auto *Data = view_->pageSource(Page);
            if (!Data || Data->animated_ || Data->image_.isNull() || Data->image_.sizeInBytes() > 96 * 1024 * 1024 ||
                qint64(Data->image_.width()) * Data->image_.height() > 24000000) continue;
            if (SampleBytes(samples_) + Data->image_.sizeInBytes() > SampleBudget) continue;
            samples_.append({Page, Data->image_, Data->SourceSize()});
        }
    }
    const int Count = Read ? 20 : learnedCount_ < 6 ? 6 : learnedCount_ < 12 ? 12 : 20;
    if (learning_) return;
    // 학습이 전역 풀의 읽기 작업을 밀어내지 않도록 한 책씩 처리한다.
    static QThreadPool Pool;
    Pool.setMaxThreadCount(1);
    Pool.setThreadPriority(QThread::LowPriority);
    const auto Token = learningStop_.get_token();
    if (Again ? unmatched_ < interval_ || recent_.size() < 12 : !Read && samples_.size() < Count)
    {
        // 큰 장만 이어져도 다음 장(최대 96 MB)을 담을 자리를 먼저 만든다.
        const auto &Held = Again ? recent_ : samples_;
        if (SampleBytes(Held) <= SampleBudget - 96 * 1024 * 1024 ||
            std::none_of(Held.cbegin(), Held.cend(), [](const auto &S) { return S.image_.sizeInBytes() > LargeSample; })) return;
        learning_ = true;
        auto *Resize = new QFutureWatcher<MarkSamples>(this);
        connect(Resize, &QFutureWatcherBase::finished, this, [this, Resize, Token, Again] {
            Resize->deleteLater();
            if (Token.stop_requested()) return;
            learning_ = false;
            auto &Cached = Again ? recent_ : samples_;
            for (const auto &Small : Resize->result())
                for (auto &Page : Cached)
                    if (Page.page_ == Small.page_) Page.image_ = Small.image_;
            view_->viewport()->update();
        });
        Resize->setFuture(QtConcurrent::run(&Pool, [Copy = Held, Token]() mutable {
            ScaleSamples(Copy, Token);
            return Copy;
        }));
        return;
    }
    if (Again)
    {
        samples_ = std::exchange(recent_, {});
        ++attempts_;
        unmatched_ = 0;
    }
    learning_ = true;
    auto *Watcher = new QFutureWatcher<std::optional<QList<Mark>>>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Token, Count, Again] {
        Watcher->deleteLater();
        if (Token.stop_requested()) return;
        learning_ = false;
        if (!Watcher->result())
        {
            // 서버가 느려 표본을 모으지 못했다. 읽은 장으로 이어서 배운다.
            whole_ = false;
            view_->viewport()->update();
            return;
        }
        if (!Again) learnedCount_ = Count;
        if (learnedCount_ >= 20) samples_.clear();
        if (isPrivate() || !policy_ || state_.blocked_) return;
        const auto Found = *Watcher->result();
        const bool NewMark = adopt(Found, Again);
        if (Again) interval_ = NewMark ? 12 : qMin(48, interval_ * 2);
        if (!Found.isEmpty() && (!Again || NewMark))
        {
            saveMarks();
            if (draftPage_ < 0) refresh();
        }
        view_->viewport()->update();
        emit view_->Changed();
    });
    Watcher->setFuture(QtConcurrent::run(&Pool, [Book, Token, Known = marks_, Input = samples_.mid(0, Count), Read, Fallback = Read && !independent_]() mutable -> std::optional<QList<Mark>> {
        if (Token.stop_requested()) return QList<Mark>{};
        if (Read) Input = ReadMarkSamples(Book, Token);
        else ScaleSamples(Input, Token);
        if (Fallback && Input.size() < qMin<qsizetype>(12, Book->pages_.size())) return {};
        return watermark::LearnMarks(Input, Known, Token);
    }));
    emit view_->Changed();
}

bool ImageWatermarkController::adopt(const QList<Mark> &Found, bool Keep)
{
    bool NewMark = false;
    for (auto Item : Found)
    {
        const auto Same = [&](const Mark &M) { return M.id_ == Item.id_; };
        const auto It = std::find_if(marks_.cbegin(), marks_.cend(), Same);
        if (It != marks_.cend())
        {
            if (Keep) continue;
            Item.printed_ |= It->printed_;
        }
        else NewMark = true;
        marks_.removeIf(Same);
        seen_.insert(Item.id_);
        encoded_.remove(Item.id_);
        marks_.prepend(Item);
    }
    return NewMark;
}

// 전에 이 책을 끝까지 훑었고 그때 배운 표식이 저장본에 남아 있으면 다시 읽을 까닭이 없다.
bool ImageWatermarkController::surveyedBefore() const
{
    return std::any_of(surveys_.begin(), surveys_.end(), [this](const auto &Value) {
        const auto Entry = Value.toObject();
        if (Entry["book"].toString() != bookId_ || Entry["version"].toInt() != SurveyVersion) return false;
        const auto Ids = Entry["marks"].toArray();
        return std::all_of(Ids.begin(), Ids.end(), [this](const auto &Id) {
            return std::any_of(marks_.cbegin(), marks_.cend(), [&](const Mark &M) { return M.id_ == Id.toString(); });
        });
    });
}

// 몇 장에 한 번만 찍힌 표식은 고른 표본에서 다수가 되지 못한다. 첫 학습이 끝나면 책을 한 번 훑어 따로 찾는다.
void ImageWatermarkController::survey()
{
    if (surveyed_ || !whole_ || learning_ || learnedCount_ < 20 || private_ || policy_ < 2 || draftPage_ >= 0) return;
    surveyed_ = true;
    if (surveyedBefore()) return;
    static QThreadPool Pool;
    Pool.setMaxThreadCount(1);
    Pool.setThreadPriority(QThread::LowPriority);
    surveying_ = true;
    const auto Token = learningStop_.get_token();
    auto *Watcher = new QFutureWatcher<MarkSurvey>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Token] {
        Watcher->deleteLater();
        if (Token.stop_requested()) return;
        surveying_ = false;
        if (isPrivate() || !policy_ || state_.blocked_) return;
        const auto Done = Watcher->result();
        const bool NewMark = !Done.marks_.isEmpty();
        adopt(Done.marks_, false);
        if (Done.complete_)
        {
            QJsonArray Ids, Next;
            for (const auto &Item : Done.marks_) Ids.append(Item.id_);
            Next.append(QJsonObject{{"book", bookId_}, {"version", SurveyVersion}, {"marks", Ids}});
            for (const auto &Value : std::as_const(surveys_))
                if (Next.size() < 200 && Value.toObject()["book"].toString() != bookId_) Next.append(Value);
            surveys_ = Next;
        }
        if (NewMark || Done.complete_) saveMarks();
        // 새로 배운 것이 없어도, 배우기 전에 가까운 몇 장으로 어림해 고친 쪽은 다시 본다.
        if ((NewMark || stamps_.size()) && draftPage_ < 0) refresh();
        view_->viewport()->update();
        emit view_->Changed();
    });
    Watcher->setFuture(QtConcurrent::run(&Pool, [Book = view_->book_, Known = marks_, Token] {
        return SurveyMarks(Book, Known, Token);
    }));
}

void ImageWatermarkController::stopLearning()
{
    learningStop_.request_stop();
    learningStop_ = std::stop_source();
    learning_ = surveying_ = false;
    lesson_ = -1;
}

// 오래된 표식은 목록에서 밀려난다. 그 화로 돌아오면 다시 배운다.
bool ImageWatermarkController::studied(int First) const
{
    const auto Ids = learned_.constFind(First);
    return Ids != learned_.cend() && std::all_of(Ids->cbegin(), Ids->cend(), [this](const QString &Id) {
        return std::any_of(marks_.cbegin(), marks_.cend(), [&](const Mark &M) { return M.id_ == Id; });
    });
}

// 여러 화를 묶은 책에서 읽고 있는 화를 먼저 배우고, 이어서 다음 화를 미리 배운다.
void ImageWatermarkController::study()
{
    if (lessons_.isEmpty() || private_ || !policy_ || draftPage_ >= 0) return;
    const int Here = ImageWatermarkCleaner::Chapter(lessons_, view_->index_);
    const int Next = lessons_.value(lessons_.indexOf(Here) + 1, -1);
    const int First = !studied(Here) ? Here : Next >= 0 && !studied(Next) ? Next : -1;
    if (learning_)
    {
        // 멀리 건너뛰었으면 떠난 화를 끝까지 배우지 않는다.
        if (lesson_ < 0 || lesson_ == Here || First != Here) return;
        stopLearning();
    }
    if (First < 0) return;
    static QThreadPool Pool;
    Pool.setMaxThreadCount(1);
    Pool.setThreadPriority(QThread::LowPriority);
    learning_ = true;
    lesson_ = First;
    const auto Token = learningStop_.get_token();
    auto *Watcher = new QFutureWatcher<MarkSurvey>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Token, First] {
        Watcher->deleteLater();
        if (Token.stop_requested()) return;
        learning_ = false;
        lesson_ = -1;
        if (isPrivate() || !policy_ || state_.blocked_) return;
        const auto Done = Watcher->result();
        QStringList Ids;
        for (const auto &Item : Done.marks_)
        {
            Ids.append(Item.id_);
            // 화마다 숫자만 바뀌는 로고는 새 표식이 된다. 앞 화에서 끄거나 켠 것을 이어 간다.
            const auto Origin = Done.origins_.value(Item.id_);
            if (choices_.contains(Origin) && !choices_.contains(Item.id_)) choices_.insert(Item.id_, choices_.value(Origin));
        }
        adopt(Done.marks_, false);
        // 화마다 판이 다른 긴 책에서 견줄 표식이 끝없이 늘지 않게 한다. 저장본에도 이만큼만 남는다.
        if (marks_.size() > MarkLimit) marks_.resize(qMax<qsizetype>(MarkLimit, Done.marks_.size()));
        learned_.insert(First, Ids);
        if (Done.complete_)
        {
            QJsonObject Chapters;
            for (auto It = learned_.cbegin(); It != learned_.cend(); ++It)
                if (studied(It.key())) Chapters[QString::number(It.key())] = QJsonArray::fromStringList(It.value());
            QJsonArray Entries{QJsonObject{{"book", bookId_}, {"version", SurveyVersion}, {"chapters", Chapters}}};
            for (const auto &Value : std::as_const(surveys_))
                if (Entries.size() < 200 && Value.toObject()["book"].toString() != bookId_) Entries.append(Value);
            surveys_ = Entries;
            saveMarks();
        }
        if (!Ids.isEmpty() || stamps_.size()) renew(First);
        view_->viewport()->update();
        emit view_->Changed();
    });
    Watcher->setFuture(QtConcurrent::run(&Pool, [Book = view_->book_, First, Known = marks_, Token] {
        return SurveyChapter(Book, First, Known, Token);
    }));
    emit view_->Changed();
}

// 배운 화의 쪽만 다시 고친다. 보고 있는 쪽이 원본으로 돌아갔다 오지 않게, 전에 고친 그림은 새 그림이 나올 때까지 둔다.
void ImageWatermarkController::renew(int First)
{
    const int End = lessons_.value(lessons_.indexOf(First) + 1, int(view_->book_->pages_.size()));
    const auto Mine = [&](int Page) { return Page >= First && Page < End; };
    if (busy_ && Mine(workingPage_)) pageStop_.request_stop();
    for (const int Page : patches_.keys()) if (Mine(Page)) stale_.insert(Page);
    checked_.removeIf([&](const auto &It) { return Mine(It.key()); });
    reasons_.removeIf([&](const auto &It) { return Mine(It.key()); });
    postponed_.removeIf(Mine);
    candidates_.removeIf(Mine);
}

bool ImageWatermarkController::fillReady() const
{
    if (ready_) return ready_();
    return ImageFillEngineStatus().isEmpty();
}

void ImageWatermarkController::fillChanged()
{
    if (!initialized_ || private_ || !view_->book_ || marks_.isEmpty() || draftPage_ >= 0) return;
    refresh();
    view_->viewport()->update();
}

QList<int> ImageWatermarkController::workPages(QSet<int> &Visible) const
{
    QList<int> Pages;
    const auto Places = view_->placements();
    const QRectF Screen(view_->viewport()->rect());
    for (const auto &P : Places)
        if (P.rect_.intersects(Screen)) { Visible.insert(P.page_); Pages.append(P.page_); }
    if (view_->mode_ == ImageReadingView::Webtoon)
    {
        const auto Ahead = Screen.translated(0, Screen.height() * view_->direction_);
        auto More = Places;
        if (view_->direction_ < 0) std::reverse(More.begin(), More.end());
        for (const auto &P : std::as_const(More))
            if (P.rect_.intersects(Ahead) && !Visible.contains(P.page_)) Pages.append(P.page_);
    }
    else
    {
        const int Index = view_->index_;
        const int Next = view_->direction_ > 0 ? Index + view_->groupCount(Index) :
            view_->previousGroups_.value(Index, Index >= 2 && view_->groupCount(Index - 2) == 2 ? Index - 2 : Index - 1);
        if (Next >= 0 && Next < view_->sizes_.size())
            for (int I = 0; I < view_->groupCount(Next); ++I) Pages.append(Next + I);
    }
    return Pages;
}

void ImageWatermarkController::Trim()
{
    if (!view_->book_) return;
    QSet<int> Visible;
    const auto Pages = workPages(Visible);
    if (busy_ && !Pages.contains(workingPage_)) pageStop_.request_stop();
    waiting_.removeIf([&](const auto &It) { return !Pages.contains(It.key()); });
}

bool ImageWatermarkController::WaitForPage(int Page)
{
    initialize();
    if ((!policy_ && state_.applied_.isEmpty() && state_.chapterRules_.isEmpty()) ||
        state_.blocked_ || state_.paused_ || excluded(Page) || view_->animationPage_ == Page) return false;
    const auto *Data = view_->pageSource(Page);
    if (!Data || Data->animated_ || view_->pageWarnings_.contains(Page)) return false;
    if (!waiting_.contains(Page))
    {
        waiting_[Page].start();
        QTimer::singleShot(1501, Qt::PreciseTimer, view_->viewport(), qOverload<>(&QWidget::update));
    }
    if (waiting_[Page].elapsed() >= 1500) return false;
    return checked_.value(Page) != Data->image_.cacheKey() || workingPage_ == Page ||
           (learning_ && marks_.isEmpty() && !Version(Page));
}

bool ImageWatermarkController::fits(int Page, qsizetype Bytes) const
{
    // 보이는 장을 최근 항목으로 옮겨 QCache가 다른 쪽부터 비우게 한다.
    // 다음 두 장이 함께 들어가지 않을 때도 먼저 읽은 장을 번갈아 밀어내지 않는다.
    qsizetype Cost = Bytes / 1024 + 1;
    QSet<int> Visible;
    const auto Pages = workPages(Visible);
    for (const auto Other : Pages)
    {
        if (!Visible.contains(Other) && (Visible.contains(Page) || Other == Page)) break;
        if (Other != Page && Version(Other))
            Cost += patches_.object(Other)->image_.sizeInBytes() / 1024 + 1;
    }
    return Cost <= patches_.maxCost();
}

void ImageWatermarkController::refresh()
{
    pageStop_.request_stop();
    if (!policy_ || state_.blocked_ || state_.paused_)
    {
        surveyed_ &= !surveying_;
        stopLearning();
        samples_.clear();
    }
    corrected_.clear();
    postponed_.clear();
    candidates_.clear();
    stale_.clear();
    ++serial_;
    stop_.request_stop();
    stop_ = std::stop_source();
    patches_.clear();
    stamps_.clear();
    checked_.clear();
    sampleCount_.clear();
    reasons_.clear();
    view_->invalidateRenders();
    emit view_->Changed();
}

void ImageWatermarkController::Process()
{
    if (!view_->isVisible() || !view_->book_ || view_->suspended_ || view_->presentedPage_ != view_->index_)
        return;
    initialize();
    if (compare_ ||
        (draftPage_ < 0 &&
         (state_.blocked_ || state_.paused_ || (!policy_ && state_.applied_.isEmpty() && state_.chapterRules_.isEmpty()))))
        return;

    study();
    learn();
    survey();
    QSet<int> Visible;
    const auto Pages = workPages(Visible);
    if (busy_)
    {
        if (!Pages.contains(workingPage_) ||
            (!Visible.contains(workingPage_) && std::any_of(Visible.cbegin(), Visible.cend(), [this](int Page) {
                const auto *Data = view_->pageSource(Page);
                return Data && !Data->animated_ && !excluded(Page) && !view_->pageWarnings_.contains(Page) &&
                       checked_.value(Page) != Data->image_.cacheKey() && !reasons_.contains(Page);
            }))) pageStop_.request_stop();
        return;
    }
    for (const int Page : Pages)
    {
        if (excluded(Page) || view_->animationPage_ == Page)
            continue;
        const auto *Data = view_->pageSource(Page);
        if (!Data || Data->animated_ || Data->image_.isNull())
            continue;
        const auto Image = Data->image_;
        const auto Key = Image.cacheKey();
        // 장치가 느려 되살리기만 한 장은 화면에서 벗어났거나 장치가 다시 빨라지면 마저 채운다.
        const bool Resume = (stale_.contains(Page) && checked_.value(Page) != Key) ||
            (postponed_.contains(Page) && (!Visible.contains(Page) || !filler_ || !filler_->Slow()));
        if (Version(Page) && !Resume)
            continue;
        if (corrected_.remove(Page) || Resume) checked_.remove(Page);
        if (!fits(Page, qMax(Image.sizeInBytes(), qsizetype(Image.width()) * Image.height() * 4)))
        {
            reasons_[Page] = tr("표시 메모리 한도");
            continue;
        }
        const bool Preview = Page == draftPage_;
        if (Preview && (!draft_.area_.isValid() || draft_.strength_ == 0))
            continue;
        if (!Preview && (state_.paused_ || state_.blocked_ || draftPage_ >= 0))
            continue;
        const bool Fixed = Preview || (state_.applied_.contains(Page) && !state_.automatic_.contains(Page));
        const int First = chapter(Page);
        const Pattern Scoped = Page == First ? Pattern{} : state_.chapterRules_.value(First);
        const bool Scan = policy_ != 0;
        if (!Fixed && !Scan && Scoped.reference_.isNull())
            continue;
        const int SampleLimit = (policy_ == 1 || policy_ == 3) ? 8 : 4;
        if (checked_.value(Page) == Key && !state_.applied_.contains(Page) && !Fixed &&
            sampleCount_.value(Page) >= SampleLimit)
            continue;
        if (!watermark::Repairable(Image) || view_->pageWarnings_.contains(Page))
        {
            reasons_[Page] = tr("손상 또는 크기 제한");
            continue;
        }
        const auto Original = Data->SourceSize();
        watermark::SourceSizes Sizes{{Key, Original}};
        QList<int> SamplePages{Page};
        QList<QImage> Samples{Image};
        if (!Fixed)
        {
            for (int Delta = 1; Scan && Delta <= 8 && Samples.size() < SampleLimit; ++Delta)
                for (int Other : {Page + Delta, Page - Delta})
                {
                    if (Other < First || Other >= view_->book_->pages_.size() || chapter(Other) != First ||
                        excluded(Other) || view_->pageWarnings_.contains(Other))
                        continue;
                    const auto *Neighbor = view_->pageSource(Other);
                    if (Neighbor && !Neighbor->animated_ && !Neighbor->image_.isNull())
                    {
                        SamplePages << Other;
                        Samples << Neighbor->image_;
                        Sizes.insert(Neighbor->image_.cacheKey(), Neighbor->SourceSize());
                    }
                    if (Samples.size() >= SampleLimit)
                        break;
                }
            if (checked_.value(Page) == Key && !state_.automatic_.contains(Page) &&
                sampleCount_.value(Page) >= Samples.size())
                continue;
        }
        // Mixing original and downsampled lettering leaves outline fragments.
        // Refine at most four small candidates using bytes already held by the
        // reader. Never fetch another page to satisfy watermark detection.
        if (policy_ == 3 && Samples.size() >= 3 && watermark::HasBadgeBands(Image))
        {
            QList<int> Candidates{Page};
            for (int I = 1; I < Samples.size() && Candidates.size() < 4; ++I)
                if (watermark::HasBadgeBands(Samples[I]))
                    Candidates << SamplePages[I];
            if (Candidates.size() >= 3)
            {
                bool Refining = false;
                for (const int Index : std::as_const(Candidates))
                {
                    const auto *Source = view_->pageSource(Index);
                    if (!Source || !Source->originalSize_.isValid() || Source->bytes_.isEmpty() ||
                        view_->pageErrors_.contains(Index) ||
                        qint64(Source->originalSize_.width()) * Source->originalSize_.height() > 2 * 1024 * 1024)
                        continue;
                    view_->requestSource(Index, true);
                    Refining |= view_->sourceStops_.contains(Index);
                }
                if (Refining)
                    return;
            }
        }
        const auto Serial = serial_;
        workingPage_ = Page;
        pageStop_ = std::stop_source();
        const auto Token = pageStop_.get_token();
        const auto Current = [this, Token, Serial, Page, Key] {
            return !Token.stop_requested() && Serial == serial_ && private_ == isPrivate() && view_->book_ &&
                   !view_->suspended_ && view_->animationPage_ != Page && view_->pageSource(Page) &&
                   view_->pageSource(Page)->image_.cacheKey() == Key;
        };
        const auto Finish = [this, Current, Page, Key, First, Fixed, Count = Samples.size()](Result Output) {
            busy_ = false;
            workingPage_ = -1;
            view_->viewport()->update();
            if (!Current()) return;
            checked_[Page] = Key;
            sampleCount_[Page] = int(Count);
            candidates_.remove(Page);
            postponed_.remove(Page);
            if (Output.postponed_) postponed_.insert(Page);
            if (!Output.review_.isEmpty()) candidates_.insert(Page);
            if (!Fixed && !Output.automatic_ && !Output.verified_ && Output.recognized_.isEmpty())
                rememberUnrecognized(Page);
            bool Touched = false;
            for (const auto &Id : std::as_const(Output.recognized_))
            {
                if (seen_.contains(Id)) continue;
                seen_.insert(Id);
                const auto It = std::find_if(marks_.cbegin(), marks_.cend(), [&](const Mark &M) { return M.id_ == Id; });
                if (It != marks_.cend() && It != marks_.cbegin())
                {
                    marks_.move(It - marks_.cbegin(), 0);
                    Touched = true;
                }
            }
            if (Touched) saveMarks();
            for (const auto &Id : std::as_const(Output.review_))
                Output.reason_ += tr(" · %1 확인").arg(MarkPosition(marks_, Id, true));
            for (const auto &Id : std::as_const(Output.overlap_))
                Output.reason_ += tr(" · %1 기존 방식 적용").arg(MarkPosition(marks_, Id, true));
            using State = watermark::MarkRepair::State;
            for (const auto &Item : std::as_const(Output.items_))
            {
                const auto How = Item.state_ == State::Text && Output.filled_.contains(Item.area_)
                    ? tr("일부 AI로 채움 · 밑에 글자가 있어 AI로 채우지 않음") :
                    Output.filled_.contains(Item.area_) ? tr("AI로 채움") :
                    Item.state_ == State::Absent ? tr("없음") :
                    Item.state_ == State::Text ? tr("밑에 글자가 있어 AI로 채우지 않음") :
                    Item.state_ == State::Covered ? tr("AI로 채워야 하는 자리") :
                    Item.state_ == State::Partial ? tr("일부 되살림") : tr("되살림");
                Output.reason_ += tr(" · %1 %2").arg(MarkPosition(marks_, Item.mark_, true), How);
            }
            reasons_[Page] = Output.reason_;
            if (!Fixed)
            {
                if (state_.automatic_.remove(Page))
                    state_.applied_.remove(Page);
                proposals_.remove(Page);
                if (Output.verified_ && Output.rule_.id_.isEmpty())
                    stamps_.insert(First, new Pattern(Output.rule_));
                if (Output.rule_.area_.isValid() && !Output.replaced_)
                {
                    if (proposals_.size() >= 24)
                        proposals_.erase(proposals_.begin());
                    proposals_.insert(Page, Output.rule_);
                }
                if (Output.automatic_)
                {
                    state_.applied_[Page] = Output.rule_;
                    state_.automatic_.insert(Page);
                }
            }
            const bool Renewed = stale_.remove(Page);
            if (Renewed && Output.display_.isNull() && patches_.remove(Page)) view_->invalidateRenders();
            if (!Output.display_.isNull() && fits(Page, Output.display_.sizeInBytes()))
            {
                patches_.insert(Page, new Patch{Key, Output.display_, Output.filled_}, int(Output.display_.sizeInBytes() / 1024) + 1);
                corrected_.insert(Page);
                view_->invalidateRenders();
            }
            emit view_->Changed();
        };
        auto *Watcher = new QFutureWatcher<Result>(this);
        busy_ = true;
        connect(Watcher, &QFutureWatcher<Result>::finished, this, [this, Watcher, Current, Finish, Image, Page, Token] {
            Watcher->deleteLater();
            auto Output = Watcher->result();
            const auto &Settings = ImageUpscaleSettings::Instance();
            if (!Current() || Output.holes_.isEmpty() || !Settings.AiFill() || !fillReady())
                return Finish(std::move(Output));
            if (!filler_) filler_ = ImageFiller::Shared();
            if (!view_->upscaler_) view_->upscaler_ = ImageUpscaler::Shared();
            QSet<int> Visible;
            workPages(Visible);
            if (Visible.contains(Page) && filler_->Slow())
            {
                Output.postponed_ = true;
                Output.reason_ += tr(" · 느린 장치에서는 미리 읽을 때만 채움");
                return Finish(std::move(Output));
            }
            const auto Base = Output.display_.isNull() ? Image : Output.display_;
            auto *Fill = new QFutureWatcher<ImageFillResult>(this);
            connect(Fill, &QFutureWatcherBase::finished, this, [Fill, Finish, Output]() mutable {
                Fill->deleteLater();
                const auto Done = Fill->result();
                if (Done.tiles_ && !Done.image_.isNull())
                {
                    Output.display_ = Done.image_;
                    for (const auto &Hole : std::as_const(Output.holes_)) Output.filled_.append(Hole.area_);
                }
                else if (!Done.error_.isEmpty())
                {
                    if (Done.error_.endsWith("-missing") && ImageUpscaleSettings::Instance().AiFill())
                        ImageUpscaleRuntime::EnsureAll(true);
                    const auto Reason = Done.error_.endsWith("-model-missing") ? tr("모델 없음") :
                        Done.error_.endsWith("-engine-missing") ? tr("엔진 없음") :
                        Done.error_.endsWith("-memory") ? tr("메모리 부족") :
                        Done.error_.endsWith("-no-device") ? tr("계산 장치 없음") :
                        Done.error_.endsWith("-too-large") ? tr("크기 제한") : tr("계산 실패");
                    Output.reason_ += tr(" · AI를 쓸 수 없음 · %1").arg(Reason);
                }
                Finish(std::move(Output));
            });
            Fill->setFuture(QtConcurrent::run(view_->upscaler_->Pool(),
                [Engine = filler_.get(), Base, Holes = Output.holes_, Device = Settings.Options().device_, Token] {
                    return Engine->Fill(Base, Holes, {Device, true}, Token);
                }));
        });
        watermark::RepairTask Task;
        Task.image_ = Image;
        Task.original_ = Original;
        Task.fixed_ = Fixed;
        Task.first_ = Page == First;
        Task.scan_ = Scan;
        Task.filling_ = ImageUpscaleSettings::Instance().AiFill() && fillReady();
        Task.studied_ = lessons_.isEmpty() ? whole_ && surveyed_ && !surveying_ && view_->book_->pages_.size() >= ImageWatermarkCleaner::StudyPages
                                           : studied(ImageWatermarkCleaner::Chapter(lessons_, Page));
        Task.policy_ = policy_;
        Task.strength_ = defaultStrength_;
        Task.rule_ = Preview ? draft_ : state_.applied_.value(Page);
        Task.scoped_ = Scoped;
        if (const auto *Stamp = stamps_.object(First)) Task.previous_ = *Stamp;
        Task.profiles_ = profiles_;
        Task.samples_ = Samples;
        Task.sizes_ = Sizes;
        if (Scan && !Preview) Task.Use(marks_, choices_);
        Watcher->setFuture(QtConcurrent::run([Task = std::move(Task), Token] {
            Result Out;
            static_cast<watermark::RepairOutcome &>(Out) = watermark::RepairPage(Task, Token);
            return Out;
        }));
        return;
    }
}

bool ImageWatermarkController::hasApplied() const
{
    return !state_.applied_.isEmpty() || !corrected_.isEmpty();
}

QString ImageWatermarkController::fillStatus() const
{
    if (!policy_ || state_.blocked_ || private_ || !ImageUpscaleSettings::Instance().AiFill() || fillReady()) return {};
    return ImageFillEngineStatus();
}

void ImageWatermarkController::PaintFills(QPainter &Painter) const
{
    if (!showFills_ || compare_) return;
    const auto Palette = view_->palette();
    const auto Label = tr("AI");
    const auto Size = Painter.fontMetrics().size(Qt::TextSingleLine, Label) + QSize(6, 2);
    for (const auto &P : view_->placements())
    {
        if (!Version(P.page_) || !P.rect_.intersects(QRectF(view_->viewport()->rect()))) continue;
        const auto *Patch = patches_.object(P.page_);
        if (Patch->filled_.isEmpty()) continue;
        const auto Original = view_->pageSource(P.page_)->SourceSize();
        QTransform Map;
        Map.translate(P.rect_.x(), P.rect_.y());
        Map.scale(P.rect_.width() / P.crop_.width(), P.rect_.height() / P.crop_.height());
        Map.translate(-P.crop_.x(), -P.crop_.y());
        Map.scale(qreal(Original.width()) / Patch->image_.width(), qreal(Original.height()) / Patch->image_.height());
        Painter.save();
        Painter.setClipRect(P.rect_, Qt::IntersectClip);
        Painter.setBrush(Qt::NoBrush);
        for (const auto &Hole : Patch->filled_)
        {
            const auto Box = Map.mapRect(QRectF(Hole)).intersected(P.rect_);
            if (Box.isEmpty()) continue;
            Painter.setPen(QPen(Palette.highlight(), 1));
            Painter.drawRect(Box);
            const QRectF Tag(Box.topLeft(), Size);
            Painter.fillRect(Tag, Palette.highlight());
            Painter.setPen(Palette.color(QPalette::HighlightedText));
            Painter.drawText(Tag, Qt::AlignCenter, Label);
        }
        Painter.restore();
    }
}

QString ImageWatermarkController::Label() const
{
    if (state_.paused_)
        return tr("워터마크 · 중지");
    if (draftPage_ >= 0)
        return tr("워터마크 · 비교");
    if (view_->book_)
        for (const auto &P : view_->placements())
            if (P.rect_.intersects(QRectF(view_->viewport()->rect())) && Version(P.page_) && !patches_.object(P.page_)->filled_.isEmpty())
                return tr("워터마크 · AI로 채움");
    if (view_->book_ && view_->groupCount(view_->index_) == 2)
    {
        const int First = view_->index_;
        const int Count = int(Version(First) != 0) + int(Version(First + 1) != 0);
        if (Count)
            return tr("워터마크 · 적용 %1/2").arg(Count);
        if (proposals_.contains(First + 1) || candidates_.contains(First + 1))
            return tr("워터마크 · 확인");
    }
    if (Version(view_->index_))
        return tr("워터마크 · 적용");
    if (proposals_.contains(view_->index_) || candidates_.contains(view_->index_))
        return tr("워터마크 · 확인");
    if (learning_) return tr("표식 배우는 중");
    if (!marks_.isEmpty() && !fillStatus().isEmpty()) return fillStatus();
    return tr("워터마크");
}
QString ImageWatermarkController::Status(bool Detail) const
{
    if (Detail && view_->book_ && view_->groupCount(view_->index_) == 2)
    {
        const int Left = view_->index_ + int(view_->rtl_), Right = view_->index_ + int(!view_->rtl_);
        const auto Describe = [this](int Page) {
            if (excluded(Page))
                return tr("제외");
            const auto Result = Version(Page) ? tr("적용") : tr("원본");
            return reasons_.contains(Page) ? Result + " · " + reasons_.value(Page) : Result;
        };
        const auto StatusText = fillStatus();
        return Label() + tr(" · 왼쪽 %1 | 오른쪽 %2").arg(Describe(Left), Describe(Right)) +
            (StatusText.isEmpty() || marks_.isEmpty() || Label() == StatusText ? QString() : " · " + StatusText);
    }
    if (Detail && reasons_.contains(view_->index_))
    {
        const auto StatusText = fillStatus();
        return Label() + " · " + reasons_.value(view_->index_) +
            (StatusText.isEmpty() || marks_.isEmpty() || Label() == StatusText ? QString() : " · " + StatusText);
    }
    if (Detail && learning_) return tr("표식 배우는 중");
    if (Detail && surveying_) return tr("책 전체에서 표식 찾는 중");
    if (dialog_)
        return tr("보정 패널로 이동");
    if (state_.paused_)
        return tr("보정 다시 켜기");
    if (hasApplied())
        return tr("보정 잠시 끄기");
    return tr("반복 워터마크 찾기…");
}
void ImageWatermarkController::notify(const QString &Text)
{
    if (view_->isVisible())
        QToolTip::showText(view_->mapToGlobal(QPoint(20, 36)), Text, view_, {}, 4500);
}
void ImageWatermarkController::toggle(const Target &Item)
{
    if (dialog_)
    {
        dialog_->raise();
        dialog_->activateWindow();
        return;
    }
    if (!hasApplied() && !state_.paused_)
    {
        review(Item, false);
        return;
    }
    state_.paused_ = !state_.paused_;
    refresh();
}
void ImageWatermarkController::exclude(int Page, bool Chapter)
{
    const auto Key = Chapter ? chapterKey(Page) : identity(Page);
    undo_ = state_;
    if (!state_.excluded_.remove(Key))
        state_.excluded_.insert(Key);
    save();
    refresh();
}
void ImageWatermarkController::undo()
{
    if (!undo_)
        return;
    state_ = *undo_;
    undo_.reset();
    save();
    refresh();
}
void ImageWatermarkController::Run(const QString &Id)
{
    if (!view_->book_ || view_->suspended_)
        return;
    initialize();
    const auto Item = target();
    if (dialog_)
    {
        dialog_->raise();
        dialog_->activateWindow();
        return;
    }
    if (Id == "image.watermarkUndo")
        undo();
    else if (Id == "image.watermarkToggle")
        toggle(Item);
    else if (valid(Item) && Id == "image.watermarkReview")
        review(Item, false);
    else if (valid(Item) && Id == "image.watermarkExclude")
        exclude(Item.page_, false);
}

QMenu *ImageWatermarkController::Menu(QWidget *Parent, std::optional<QPoint> Point, bool Context)
{
    auto *Menu = new QMenu(tr("워터마크 보정"), Parent);
    Menu->setObjectName("readingWatermarkMenu");
    if (!Context)
    {
        connect(Menu, &QMenu::aboutToShow, this, [this, Menu] {
            initialize();
            populate(Menu, target());
        });
        return Menu;
    }
    initialize();
    const auto Item = target(Point);
    if (Item.page_ >= 0)
        preferred_ = Item.page_;
    auto *ParentMenu = qobject_cast<QMenu *>(Parent);
    ParentMenu->addMenu(Menu);
    Menu->menuAction()->setObjectName("readingContext.watermark");
    populate(Menu, Item);
    if (Item.page_ >= 0 && (state_.applied_.contains(Item.page_) || Version(Item.page_) || state_.excluded_.contains(Item.key_)))
    {
        auto *Action = ParentMenu->addAction(
            state_.excluded_.contains(Item.key_)
                ? tr("다시 포함")
                : (view_->mode_ == ImageReadingView::Webtoon ? tr("이 이미지만 제외") : tr("이 쪽만 제외")));
        Action->setObjectName("readingContext.watermarkExclude");
        connect(Action, &QAction::triggered, this, [this, Item] {
            if (!dialog_ && valid(Item))
                exclude(Item.page_, false);
        });
    }
    return Menu;
}
void ImageWatermarkController::populate(QMenu *Menu, const Target &Item)
{
    Menu->clear();
    const auto Generation = view_->bookGeneration_;
    const bool Has = valid(Item), Enabled = Has && !excluded(Item.page_);
    const auto Add = [&](QString Name, QString Text, bool On, std::function<void()> Run, bool NeedsPage = true) {
        auto *Action = Menu->addAction(Text);
        Action->setObjectName("watermark." + Name);
        Action->setEnabled(On && !dialog_);
        connect(Action, &QAction::triggered, this, [this, Run, Item, NeedsPage, Generation] {
            QTimer::singleShot(0, this, [this, Run, Item, NeedsPage, Generation] {
                if (view_->book_ && !dialog_ && !view_->suspended_ && view_->bookGeneration_ == Generation &&
                    isPrivate() == private_ && (!NeedsPage || valid(Item)))
                    Run();
            });
        });
        return Action;
    };
    Add(
        "toggle", Status(), Enabled || hasApplied() || state_.paused_, [this, Item] { toggle(Item); },
        !hasApplied() && !state_.paused_);
    Add("review", tr("보정 조정…"), Enabled, [this, Item] { review(Item, false); });
    Add("region", tr("영역 직접 지정…"), Enabled, [this, Item] { review(Item, true); });
    Add(
        "report", tr("자동 모드 판단 내역…"), !reasons_.isEmpty() || !state_.excluded_.isEmpty(), [this] { report(); },
        false);
    Menu->addSeparator();
    Add("exclude",
        state_.excluded_.contains(Item.key_)
            ? tr("다시 포함")
            : (view_->mode_ == ImageReadingView::Webtoon ? tr("이 이미지만 제외") : tr("이 쪽만 제외")),
        Has, [this, Item] { exclude(Item.page_, false); });
    Add("chapter", Has && state_.excluded_.contains(chapterKey(Item.page_)) ? tr("이번 화 다시 포함") : tr("이번 화 제외"),
        Has, [this, Item] { exclude(Item.page_, true); });
    Add("undo", tr("최근 변경 실행 취소"), undo_.has_value(), [this] { undo(); }, false);
    Add(
        "clear", state_.blocked_ ? tr("이 책 자동 모드 다시 허용") : tr("이 책 보정 해제"), true,
        [this] {
            undo_ = state_;
            state_ = {};
            state_.blocked_ = !undo_->blocked_;
            proposals_.clear();
            save();
            refresh();
        },
        false);
    Menu->addSeparator();
    auto *Options = Menu->addMenu(tr("이 탭 자동 모드 · %1").arg(Policies().value(policy_)));
    Options->setEnabled(!private_ && storeOk_ && !dialog_);
    for (int I = 0; I < Policies().size(); ++I)
    {
        auto *Action = Options->addAction(Policies()[I]);
        Action->setCheckable(true);
        Action->setObjectName("watermark.policy." + QString::number(I));
        Action->setChecked(I == policy_);
        connect(Action, &QAction::triggered, this, [this, I, Generation] {
            if (view_->bookGeneration_ != Generation || private_ || isPrivate() || dialog_)
                return;
            tabPolicy_ = I;
            policy_ = I;
            for (int Page : std::as_const(state_.automatic_))
                state_.applied_.remove(Page);
            state_.automatic_.clear();
            proposals_.clear();
            refresh();
        });
    }
    auto *Fill = Add("aiFill", tr("AI로 채우기"), true, [] {
        auto &Settings = ImageUpscaleSettings::Instance();
        Settings.SetAiFill(!Settings.AiFill());
    }, false);
    Fill->setCheckable(true);
    Fill->setChecked(ImageUpscaleSettings::Instance().AiFill());
    auto *Show = Add("showFills", tr("AI로 채운 자리 표시"), true, [this] {
        showFills_ = !showFills_;
        view_->viewport()->update();
    }, false);
    Show->setCheckable(true);
    Show->setChecked(showFills_);
    Add("marks", tr("찾은 표식…"), !private_ && !marks_.isEmpty(), [this] { manageMarks(); }, false);
    Add("profiles", tr("워터마크 프로필 관리…"), !private_ && storeOk_, [this] { manage(); }, false);
    if (private_ || !message_.isEmpty())
        Menu->addAction(private_ ? tr("시크릿 · 현재 탭에서만 사용") : message_)->setEnabled(false);
}

void ImageWatermarkController::report()
{
    auto *Panel = new QDialog(view_);
    dialog_ = Panel;
    Panel->setAttribute(Qt::WA_DeleteOnClose);
    Panel->setWindowTitle(tr("워터마크 · 자동 모드 판단 내역"));
    auto *Layout = new QVBoxLayout(Panel);
    auto *List = new QListWidget(Panel);
    Layout->addWidget(List);
    const int First = chapter(view_->index_);
    int Total = 0;
    for (int Page = First; Page < view_->book_->pages_.size() && chapter(Page) == First; ++Page)
    {
        ++Total;
        auto Reason = excluded(Page) ? tr("직접 제외") : reasons_.value(Page);
        if (!Reason.isEmpty() && !excluded(Page) && !fillStatus().isEmpty() && !marks_.isEmpty())
            Reason += " · " + fillStatus();
        if (Reason.isEmpty())
            continue;
        auto *Row = new QListWidgetItem(tr("%1장 · %2 · %3")
                                            .arg(Page + 1)
                                            .arg(Version(Page)               ? tr("적용")
                                                 : (proposals_.contains(Page) || candidates_.contains(Page)) ? tr("확인")
                                                                             : tr("원본"),
                                                 Reason),
                                        List);
        Row->setData(Qt::UserRole, Page);
    }
    Layout->addWidget(new QLabel(tr("이번 화 %1장 · 미검사 %2장   |   두 번 클릭하면 해당 장으로 이동합니다.")
                                     .arg(Total)
                                     .arg(Total - List->count())));
    connect(List, &QListWidget::itemActivated, Panel, [this, Panel](QListWidgetItem *Row) {
        const int Page = Row->data(Qt::UserRole).toInt();
        Panel->accept();
        view_->GoTo(Page);
    });
    List->setWordWrap(true);
    Panel->resize(600, 360);
    Panel->open();
}

void ImageWatermarkController::manageMarks()
{
    auto *Panel = new QDialog(view_);
    dialog_ = Panel;
    Panel->setObjectName("watermarkMarks");
    Panel->setAttribute(Qt::WA_DeleteOnClose);
    Panel->setWindowTitle(tr("찾은 표식"));
    auto *Layout = new QVBoxLayout(Panel);
    Layout->addWidget(new QLabel(tr("체크한 표식을 자동 보정에서 지웁니다. 선택은 다른 책에도 적용됩니다.")));
    auto *List = new QListWidget(Panel);
    List->setIconSize(QSize(112, 56));
    Layout->addWidget(List);
    QSet<QString> Listed;
    for (const auto &Item : std::as_const(marks_))
    {
        Listed.insert(Item.id_);
        const auto Text = tr("%1 · %2장에서 확인").arg(MarkPosition(marks_, Item.id_, false)).arg(Item.pages_) +
            (Item.printed_ ? tr(" · 책에 인쇄된 것으로 보임") : QString());
        auto *Row = new QListWidgetItem(QIcon(QPixmap::fromImage(Item.pattern_)), Text, List);
        Row->setData(Qt::UserRole, Item.id_);
        const bool On = choices_.value(Item.id_, policy_ == 3 && !Item.printed_);
        Row->setData(Qt::UserRole + 1, On);
        Row->setCheckState(On ? Qt::Checked : Qt::Unchecked);
    }
    auto *Buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    auto *Remove = Buttons->addButton(tr("저장본에서 삭제"), QDialogButtonBox::ActionRole);
    connect(Remove, &QPushButton::clicked, Panel, [List] { delete List->takeItem(List->currentRow()); });
    Layout->addWidget(Buttons);
    connect(Buttons, &QDialogButtonBox::rejected, Panel, &QDialog::reject);
    connect(Buttons, &QDialogButtonBox::accepted, Panel, [this, Panel, List, Listed]() mutable {
        if (isPrivate() || dialog_ != Panel) return;
        for (int I = 0; I < List->count(); ++I)
        {
            const auto *Row = List->item(I);
            const auto Id = Row->data(Qt::UserRole).toString();
            Listed.remove(Id);
            const bool On = Row->checkState() == Qt::Checked;
            if (On != Row->data(Qt::UserRole + 1).toBool()) choices_[Id] = On;
        }
        if (!Listed.isEmpty())
        {
            stopLearning();
            surveyed_ = true;
            learnedCount_ = 20;
            attempts_ = 5;
            recent_.clear();
            samples_.clear();
            marks_.removeIf([&](const Mark &Item) { return Listed.contains(Item.id_); });
            for (const auto &Id : std::as_const(Listed)) choices_.remove(Id);
            // 지운 표식을 찾으려고 책을 다시 훑지 않는다.
            for (qsizetype I = 0; I < surveys_.size(); ++I)
            {
                auto Entry = surveys_.at(I).toObject();
                QJsonArray Kept;
                for (const auto &Id : Entry["marks"].toArray())
                    if (!Listed.contains(Id.toString())) Kept.append(Id);
                Entry["marks"] = Kept;
                surveys_[I] = Entry;
            }
            for (auto &Ids : learned_) Ids.removeIf([&](const QString &Id) { return Listed.contains(Id); });
        }
        saveMarks();
        refresh();
        Panel->accept();
    });
    Panel->resize(510, 360);
    Panel->open();
}

void ImageWatermarkController::manage()
{
    auto *Panel = new QDialog(view_);
    dialog_ = Panel;
    Panel->setAttribute(Qt::WA_DeleteOnClose);
    Panel->setWindowTitle(tr("워터마크 프로필 관리"));
    auto *Layout = new QVBoxLayout(Panel);
    auto *List = new QListWidget(Panel);
    Layout->addWidget(
        new QLabel(tr("체크한 프로필만 자동 보정에 사용합니다. 반복 로고 탐색은 이 탭 자동 모드에서 설정하세요.")));
    Layout->addWidget(List);
    for (int I = 0; I < profiles_.size(); ++I)
    {
        auto *Row = new QListWidgetItem(profiles_[I].name_, List);
        Row->setData(Qt::UserRole, I);
        Row->setFlags(Row->flags() | Qt::ItemIsEditable | Qt::ItemIsUserCheckable);
        Row->setCheckState(profiles_[I].allowed_ ? Qt::Checked : Qt::Unchecked);
    }
    auto *Buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    auto *Remove = Buttons->addButton(tr("선택 삭제"), QDialogButtonBox::ActionRole);
    connect(Remove, &QPushButton::clicked, Panel, [List] { delete List->takeItem(List->currentRow()); });
    Layout->addWidget(Buttons);
    connect(Buttons, &QDialogButtonBox::rejected, Panel, &QDialog::reject);
    connect(Buttons, &QDialogButtonBox::accepted, Panel, [this, Panel, List] {
        if (isPrivate() || dialog_ != Panel)
            return;
        auto Old = profiles_;
        profiles_.clear();
        QSet<QString> Ids;
        for (int I = 0; I < List->count(); ++I)
        {
            const auto *Row = List->item(I);
            auto Rule = Old.at(Row->data(Qt::UserRole).toInt());
            Rule.allowed_ = Row->checkState() == Qt::Checked;
            if (!Row->text().trimmed().isEmpty())
                Rule.name_ = Row->text().trimmed().left(64);
            profiles_ << Rule;
            Ids.insert(Rule.id_);
        }
        const auto Previous = state_.assigned_;
        for (auto It = state_.assigned_.begin(); It != state_.assigned_.end();)
            if (!Ids.contains(It.value().toString()))
                It = state_.assigned_.erase(It);
            else
                ++It;
        if (!save())
        {
            profiles_ = Old;
            state_.assigned_ = Previous;
            return;
        }
        for (auto It = state_.chapterRules_.begin(); It != state_.chapterRules_.end();)
            if (!It->id_.isEmpty() && !Ids.contains(It->id_))
                It = state_.chapterRules_.erase(It);
            else
                ++It;
        for (auto It = state_.applied_.begin(); It != state_.applied_.end();)
            if (state_.automatic_.contains(It.key()) || (!It->id_.isEmpty() && !Ids.contains(It->id_)))
                It = state_.applied_.erase(It);
            else
                ++It;
        state_.automatic_.clear();
        undo_.reset();
        proposals_.clear();
        refresh();
        Panel->accept();
    });
    Panel->open();
}

namespace
{
class Selection final : public QWidget
{
  public:
    QImage image_;
    QRect area_, protect_, crop_;
    bool mask_ = true, selecting_ = false;
    QPoint start_, end_;
    std::function<void(QRect)> selected_;
    QRectF placement() const
    {
        QSizeF Size = crop_.size();
        Size.scale(size(), Qt::KeepAspectRatio);
        return QRectF((width() - Size.width()) / 2, (height() - Size.height()) / 2, Size.width(), Size.height());
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter Painter(this);
        Painter.fillRect(rect(), palette().window());
        const auto Box = placement();
        const auto Scale = double(image_.width()) / canvas_.width();
        Painter.drawImage(Box, image_,
                          QRectF(crop_.x() * Scale, crop_.y() * Scale, crop_.width() * Scale, crop_.height() * Scale));
        Painter.setClipRect(Box);
        Painter.translate(Box.topLeft());
        Painter.scale(Box.width() / crop_.width(), Box.height() / crop_.height());
        Painter.translate(-crop_.topLeft());
        const auto Draw = [&](QRect Area, QColor Color) {
            if (!Area.isValid())
                return;
            QPen Pen(Color, 2);
            Pen.setCosmetic(true);
            Painter.setPen(Pen);
            Color.setAlpha(55);
            Painter.setBrush(mask_ ? QBrush(Color) : Qt::NoBrush);
            Painter.drawRect(Area);
        };
        Draw(area_, QColor("#0986e5"));
        Draw(protect_, QColor("#eb7700"));
        if (selecting_)
            Draw(QRect(start_, end_).normalized(), Qt::green);
    }
    QSize canvas_;
    void mousePressEvent(QMouseEvent *Event) override
    {
        if (Event->button() != Qt::LeftButton || !placement().contains(Event->position()))
            return;
        start_ = end_ = watermark::SourcePoint(placement(), crop_, Event->position());
        selecting_ = true;
        setFocus();
    }
    void mouseMoveEvent(QMouseEvent *Event) override
    {
        if (!selecting_ || !placement().contains(Event->position()))
            return;
        end_ = watermark::SourcePoint(placement(), crop_, Event->position());
        update();
    }
    void mouseReleaseEvent(QMouseEvent *Event) override
    {
        if (!selecting_)
            return;
        mouseMoveEvent(Event);
        selecting_ = false;
        selected_(QRect(start_, end_).normalized());
        update();
    }
    void keyPressEvent(QKeyEvent *Event) override
    {
        if (selecting_ && Event->key() == Qt::Key_Escape)
        {
            selecting_ = false;
            update();
            return;
        }
        QWidget::keyPressEvent(Event);
    }
};
}

bool ImageWatermarkController::eventFilter(QObject *Object, QEvent *Event)
{
    if (compare_ &&
        (Event->type() == QEvent::FocusOut || Event->type() == QEvent::WindowDeactivate || Event->type() == QEvent::Hide))
    {
        compare_ = false;
        view_->invalidateRenders();
    }
    return QObject::eventFilter(Object, Event);
}

void ImageWatermarkController::review(const Target &Item, bool Direct)
{
    if (!valid(Item) || excluded(Item.page_) || dialog_)
        return;
    const int Page = Item.page_;
    const auto *Data = view_->pageSource(Page);
    const auto Original = Data->image_;
    if (Data->animated_ || view_->animationPage_ == Page)
    {
        notify(tr("움직이는 그림은 보정하지 않습니다."));
        return;
    }
    if (Original.sizeInBytes() > 96 * 1024 * 1024 || qint64(Original.width()) * Original.height() > 24000000 ||
        view_->pageWarnings_.contains(Page))
    {
        notify(tr("손상되었거나 너무 큰 이미지는 보정하지 않습니다."));
        return;
    }
    const auto Canvas = Data->SourceSize();
    if (!Direct && !proposals_.contains(Page) && state_.assigned_.contains(Item.key_))
    {
        for (const auto &Profile : std::as_const(profiles_))
            if (Profile.id_ == state_.assigned_.value(Item.key_).toString())
                proposals_.insert(Page, Profile);
    }
    draftPage_ = Page;
    draft_ = {};
    auto *Panel = new QDialog(view_, Qt::Tool);
    dialog_ = Panel;
    Panel->setAttribute(Qt::WA_DeleteOnClose);
    Panel->setObjectName("watermarkReview");
    Panel->setWindowTitle(tr("워터마크 보정 · %1장").arg(Page + 1));
    auto *Layout = new QVBoxLayout(Panel);
    auto *Scroll = new QScrollArea(Panel);
    Scroll->setWidgetResizable(true);
    Scroll->setFrameShape(QFrame::NoFrame);
    auto *Body = new QWidget;
    Scroll->setWidget(Body);
    Layout->addWidget(Scroll);
    auto *Form = new QFormLayout(Body);
    Form->setContentsMargins(1, 1, 1, 1);
    auto *Hint = new QLabel(tr("그림 위에서 보정할 영역을 드래그하세요. 원본은 유지됩니다."));
    Hint->setWordWrap(true);
    Form->addRow(Hint);
    auto *Preview = new Selection;
    Preview->setMinimumHeight(166);
    Preview->setFocusPolicy(Qt::StrongFocus);
    Preview->setCursor(Qt::CrossCursor);
    Preview->image_ = Original;
    Preview->canvas_ = Canvas;
    Preview->crop_ = Item.crop_;
    connect(view_, &ImageReadingView::Changed, Panel, [this, Preview, Original, Page] {
        Preview->image_ = Source(Page, Original);
        Preview->update();
    });
    Form->addRow(Preview);
    auto *Protect = new QCheckBox(tr("보호 영역 지정"));
    auto *Mask = new QCheckBox(tr("영역 표시"));
    Mask->setChecked(true);
    Form->addRow(Protect, Mask);
    auto *Numbers = new QHBoxLayout;
    std::array<QSpinBox *, 4> Values;
    const QStringList Names = {"X", "Y", tr("폭"), tr("높이")};
    for (int I = 0; I < 4; ++I)
    {
        Values[I] = new QSpinBox;
        Values[I]->setRange(0, I % 2 ? Canvas.height() : Canvas.width());
        Values[I]->setAccessibleName(Names[I]);
        Values[I]->setObjectName("watermarkCoord" + QString::number(I));
        Values[I]->setToolTip(Names[I]);
        Numbers->addWidget(Values[I]);
    }
    Form->addRow(tr("X · Y · 폭 · 높이 (원본 픽셀)"), Numbers);
    Form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto *Method = new QComboBox;
    Method->addItems({tr("반투명 패턴 완화"), tr("흰 여백 채우기 · 현재 한 장")});
    Method->setObjectName("watermarkMethod");
    Form->addRow(tr("방법"), Method);
    auto *Strength = new QSpinBox;
    Strength->setRange(0, 100);
    Strength->setSuffix("%");
    Strength->setObjectName("watermarkStrength");
    AppSettings Settings;
    Strength->setValue(Settings.value("imageView/watermark/defaultStrength").toInt());
    Form->addRow(tr("강도"), Strength);
    auto *Scope = new QCheckBox(tr("이번 화에서 확인된 장도 적용 (나중에 여는 장 포함)"));
    Scope->setObjectName("watermarkScope");
    Scope->setChecked(Settings.value("imageView/watermark/defaultScope").toInt() == 1);
    Form->addRow(Scope);
    auto *Count = new QLabel;
    Count->setWordWrap(true);
    Form->addRow(Count);
    auto *Save = new QCheckBox(tr("새 프로필로 저장"));
    Save->setObjectName("watermarkSave");
    auto *Name = new QLineEdit;
    Name->setMaxLength(64);
    Name->setPlaceholderText(tr("프로필 이름"));
    Name->setEnabled(false);
    Form->addRow(Save, Name);
    auto *Allow = new QCheckBox(tr("이 프로필의 자동 보정 허용"));
    Allow->setEnabled(false);
    Allow->setObjectName("watermarkAllow");
    Form->addRow(Allow);
    if (private_ || !storeOk_)
    {
        Save->setEnabled(false);
        Form->addRow(new QLabel(tr("현재 탭에만 적용 · 저장 안 함")));
    }
    connect(Save, &QCheckBox::toggled, Name, &QLineEdit::setEnabled);
    connect(Save, &QCheckBox::toggled, Allow, &QCheckBox::setEnabled);
    auto *Buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel);
    auto *Compare = Buttons->addButton(tr("누르고 원본 비교"), QDialogButtonBox::ActionRole);
    Compare->setObjectName("watermarkCompare");
    auto *Apply = Buttons->button(QDialogButtonBox::Apply);
    Apply->setObjectName("watermarkApply");
    Apply->setEnabled(false);
    Layout->addWidget(Buttons);
    Compare->installEventFilter(this);
    Panel->installEventFilter(this);
    connect(Compare, &QPushButton::pressed, Panel, [this, Preview, Original] {
        compare_ = true;
        Preview->image_ = Original;
        Preview->update();
        view_->invalidateRenders();
    });
    connect(Compare, &QPushButton::released, Panel, [this] {
        compare_ = false;
        view_->invalidateRenders();
        emit view_->Changed();
    });
    connect(Buttons, &QDialogButtonBox::rejected, Panel, &QDialog::reject);
    connect(Panel, &QDialog::finished, this, [this, Panel] {
        if (dialog_ != Panel)
            return;
        dialog_ = nullptr;
        compare_ = false;
        draftPage_ = -1;
        draft_ = {};
        refresh();
        if (view_->isVisible())
            view_->setFocus(Qt::OtherFocusReason);
    });

    // Freeze the decoded sample set while the user is editing. No archive reads on slider changes.
    watermark::SourceSizes Sizes{{Original.cacheKey(), Canvas}};
    QMap<int, QImage> Samples;
    Samples.insert(Page, Original);
    const int First = chapter(Page);
    int End = int(view_->book_->pages_.size());
    for (int Start : view_->book_->chapterStarts_)
        if (Start > First)
        {
            End = Start;
            break;
        }
    for (int Distance = 1; Distance <= 12 && Samples.size() < 8; ++Distance)
        for (int Other : {Page + Distance, Page - Distance})
        {
            if (Other < First || Other >= End || excluded(Other) || view_->pageWarnings_.contains(Other))
                continue;
            const auto *Neighbor = view_->pageSource(Other);
            if (Neighbor && !Neighbor->image_.isNull() && Neighbor->image_.sizeInBytes() <= 96 * 1024 * 1024)
            {
                Samples.insert(Other, Neighbor->image_);
                Sizes.insert(Neighbor->image_.cacheKey(), Neighbor->SourceSize());
            }
        }

    auto *Delay = new QTimer(Panel);
    Delay->setSingleShot(true);
    Delay->setInterval(90);
    auto Matches = std::make_shared<QList<int>>();
    auto Candidate = std::make_shared<Pattern>(Direct ? Pattern{} : state_.applied_.value(Page, proposals_.value(Page)));
    const auto Sync = [=] {
        const auto R = Protect->isChecked() ? Preview->protect_ : Preview->area_;
        int I = 0;
        for (int V : {R.x(), R.y(), R.width(), R.height()})
        {
            const QSignalBlocker Block(Values[I]);
            Values[I++]->setValue(V);
        }
        Preview->update();
    };
    const auto Schedule = [=, this] {
        if (dialog_ != Panel)
            return;
        Apply->setEnabled(false);
        ++serial_;
        stop_.request_stop();
        stop_ = std::stop_source();
        Delay->start();
        Preview->update();
    };
    Preview->selected_ = [=](QRect R) {
        if (Protect->isChecked())
            Preview->protect_ = R;
        else
            Preview->area_ = R;
        Sync();
        Schedule();
    };
    connect(Protect, &QCheckBox::toggled, Panel, [=] { Sync(); });
    connect(Mask, &QCheckBox::toggled, Panel, [=](bool On) {
        Preview->mask_ = On;
        Preview->update();
    });
    for (auto *Spin : Values)
        connect(Spin, &QSpinBox::valueChanged, Panel, [=] {
            const QRect R(Values[0]->value(), Values[1]->value(), Values[2]->value(), Values[3]->value());
            if (Protect->isChecked())
                Preview->protect_ = R;
            else
                Preview->area_ = R;
            Schedule();
        });
    connect(Method, &QComboBox::currentIndexChanged, Panel, [=, this](int Index) {
        Scope->setEnabled(Index == 0);
        Save->setEnabled(Index == 0 && !private_ && storeOk_);
        if (Index)
            Save->setChecked(false);
        Schedule();
    });
    connect(Strength, &QSpinBox::valueChanged, Panel, Schedule);
    connect(Scope, &QCheckBox::toggled, Panel, Schedule);
    connect(Delay, &QTimer::timeout, Panel, [=, this] {
        if (dialog_ != Panel || !valid(Item))
            return;
        Pattern Rule = *Candidate;
        const auto Area = Preview->area_;
        const bool Fill = Method->currentIndex() == 1;
        if (Area != Rule.Map(Rule.area_, Canvas) || Fill)
        {
            Rule = {};
            Rule.area_ = Area;
            Rule.canvas_ = Canvas;
            if (!Fill && Item.crop_.contains(Area))
                Rule.reference_ = watermark::Sample(Original, Rule.Map(Area, Original.size())).reference_;
        }
        Rule.protect_ = Preview->protect_;
        if (Rule.canvas_ != Canvas)
        {
            Rule.area_ = Area;
            Rule.canvas_ = Canvas;
        }
        Rule.strength_ = Strength->value();
        draftPage_ = Page;
        draft_ = Item.crop_.contains(Area) ? Rule : Pattern{};
        refresh();
        Matches->clear();
        if (!Item.crop_.contains(Area) || Rule.strength_ == 0 || Rule.protect_.contains(Area) ||
            (!Fill && Rule.reference_.isNull()) || (!Rule.protect_.isEmpty() && !Item.crop_.contains(Rule.protect_)))
        {
            Count->setText(tr("영역과 강도를 확인하세요."));
            return;
        }
        Matches->append(Page);
        const auto Serial = serial_;
        const auto Token = stop_.get_token();
        const bool Multiple = !Fill && Scope->isChecked();
        auto *Watcher = new QFutureWatcher<QList<int>>(Panel);
        connect(Watcher, &QFutureWatcher<QList<int>>::finished, Panel, [=, this] {
            Watcher->deleteLater();
            if (dialog_ != Panel || serial_ != Serial || !valid(Item))
                return;
            const auto Safe = Watcher->result();
            if (Multiple)
                Matches->append(Safe);
            Count->setText(Fill ? tr("선택한 영역 안의 그림과 글자도 하얗게 바뀝니다.")
                                : tr("이번 화 %1장 · 선택 1 · 추가 일치 %2 · 보류 %3 · 미검사 %4")
                                      .arg(End - First)
                                      .arg(Safe.size())
                                      .arg(Samples.size() - 1 - Safe.size())
                                      .arg(End - First - Samples.size()));
            Apply->setText(Multiple ? tr("이번 화 적용 · 현재 %1장 일치").arg(Matches->size()) : tr("1장 적용"));
            Apply->setEnabled(true);
        });
        Watcher->setFuture(QtConcurrent::run([Samples, Sizes, Page, Rule, First, Token] {
            QList<int> Safe;
            for (auto It = Samples.cbegin(); It != Samples.cend() && !Token.stop_requested(); ++It)
                if (It.key() != Page && It.key() != First &&
                    watermark::Check(It.value(), Rule, Sizes.value(It.value().cacheKey())).safe_)
                    Safe.append(It.key());
            return Safe;
        }));
    });
    connect(Apply, &QPushButton::clicked, Panel, [=, this] {
        if (!valid(Item) || dialog_ != Panel || Matches->isEmpty() || !Apply->isEnabled())
            return;
        auto Rule = draft_;
        const bool Persist = Save->isChecked() && !private_ && !Rule.reference_.isNull();
        if (Persist && storeOk_)
        {
            Rule.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
            Rule.name_ = Name->text().trimmed();
            if (Rule.name_.isEmpty())
                Rule.name_ = tr("패턴 %1").arg(profiles_.size() + 1);
            Rule.allowed_ = Allow->isChecked();
            profiles_ << Rule;
        }
        undo_ = state_;
        state_.blocked_ = state_.paused_ = false;
        const bool Multiple = Scope->isChecked() && !Rule.reference_.isNull();
        if (Multiple)
            state_.chapterRules_.insert(First, Rule);
        for (int Index : std::as_const(*Matches))
        {
            if (excluded(Index))
                continue;
            if (!Rule.id_.isEmpty())
                state_.assigned_.insert(identity(Index), Rule.id_);
            else
                state_.assigned_.remove(identity(Index));
            state_.applied_[Index] = Rule;
            if (Index == Page)
                state_.automatic_.remove(Index);
            else
                state_.automatic_.insert(Index);
        }
        const bool Saved = (!Persist && !undo_->blocked_ && undo_->assigned_ == state_.assigned_) || save();
        if (!Saved && Persist)
        {
            profiles_.removeLast();
            state_.assigned_ = undo_->assigned_;
        }
        Panel->accept();
        if (Saved)
            notify(Multiple ? tr("이번 화에 적용했습니다. 나중에 여는 장도 일치하면 보정합니다.")
                            : tr("1장에 적용했습니다 · 워터마크 메뉴에서 실행 취소"));
    });

    const bool Existing = state_.applied_.contains(Page);
    const auto SetCandidate = [=](Pattern Rule) {
        *Candidate = Rule;
        if (Rule.toon_)
            Method->setItemText(0, tr("11toon · 하단 문구와 테두리 보정"));
        else if (Rule.ungas_)
            Method->setItemText(0, tr("ungas · 양쪽에서 일치하는 글자만"));
        const auto Area = Rule.Map(Rule.area_, Canvas);
        if (Item.crop_.contains(Area))
        {
            Preview->area_ = Area;
            Preview->protect_ = Rule.Map(Rule.protect_, Canvas);
            if (Existing || !Rule.id_.isEmpty())
                Strength->setValue(Rule.strength_);
            if (Rule.reference_.isNull())
                Method->setCurrentIndex(1);
            Hint->setText(tr("파란색은 보정 영역, 주황색은 보호 영역입니다."));
        }
        else
            Hint->setText(tr("확인된 패턴이 없습니다. 그림 안에서 영역을 드래그하거나 좌표를 입력하세요."));
        Sync();
        Schedule();
    };
    Panel->resize(qMin(390, qMax(320, view_->width())), qBound(370, view_->height() - 30, 670));
    Panel->move(view_->mapToGlobal(QPoint(qMax(0, view_->width() - Panel->width() - 8), 12)));
    Panel->show();
    if (Direct || !Candidate->area_.isEmpty())
    {
        SetCandidate(*Candidate);
        return;
    }
    Hint->setText(tr("반복 패턴 찾는 중 · %1장").arg(Samples.size()));
    auto *Watcher = new QFutureWatcher<Pattern>(Panel);
    const auto Token = stop_.get_token();
    connect(Watcher, &QFutureWatcher<Pattern>::finished, Panel, [=, this] {
        Watcher->deleteLater();
        if (dialog_ == Panel && valid(Item) && !Token.stop_requested() && !Preview->selecting_)
            SetCandidate(Watcher->result());
    });
    Watcher->setFuture(QtConcurrent::run([Samples, Sizes, Token, Page] {
        auto Images = Samples.values();
        Images.move(Samples.keys().indexOf(Page), 0);
        auto Text = watermark::LearnLettering(Images, Sizes);
        if (Text.ungas_ || Text.toon_)
            return Text;
        auto Stamp = watermark::LearnStamp(Images, Token);
        return (Stamp.transmission_ || Stamp.badge_) ? Stamp : watermark::Discover(Images, Token);
    }));
}
}
