#include "stdafx.h"
#include "imageWatermarkController.hpp"

/// 모듈
#include "imageReadingView.hpp"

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
struct Result
{
    watermark::Pattern rule_;
    QString reason_;
    QImage display_;
    bool automatic_ = false, verified_ = false;
};
QStringList Policies()
{
    return {QObject::tr("수동"), QObject::tr("자동 찾기"), QObject::tr("자동 보정 · 허용 프로필만"),
            QObject::tr("자동 보정 · 반복 로고 포함")};
}
}

ImageWatermarkController::ImageWatermarkController(ImageReadingView *View) : QObject(View), view_(View)
{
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
    int First = 0;
    for (int Start : view_->book_->chapterStarts_)
    {
        if (Start > Page)
            break;
        First = Start;
    }
    return First;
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
    path_ = QFileInfo(Settings.fileName()).absoluteDir().filePath("comic-watermarks-v1.json");
    bookId_ = Digest(view_->book_->path_ + "\n" + view_->book_->revision_);
    storeOk_ = watermark::Read(path_, store_);
    if (!storeOk_)
    {
        policy_ = 0;
        message_ = tr("프로필을 읽을 수 없어 수동 보정만 사용합니다.");
        return;
    }
    for (auto Value : store_["profiles"].toArray())
        profiles_ << Pattern::Decode(Value.toObject());
    const auto Book = store_["books"].toObject()[bookId_].toObject();
    state_.blocked_ = Book["blocked"].toBool();
    state_.assigned_ = Book["assigned"].toObject();
    for (auto Value : Book["excluded"].toArray())
        state_.excluded_.insert(Value.toString());
}

bool ImageWatermarkController::save()
{
    if (isPrivate() || private_)
        return true;
    auto Books = store_["books"].toObject();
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

void ImageWatermarkController::refresh()
{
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
    if (busy_ || compare_ ||
        (draftPage_ < 0 &&
         (state_.blocked_ || state_.paused_ || (!policy_ && state_.applied_.isEmpty() && state_.chapterRules_.isEmpty()))))
        return;

    // Only decoded pages participate. Never seek the archive, show a password prompt or wait for SMB.
    for (const auto &P : view_->placements())
    {
        const int Page = P.page_;
        if (!P.rect_.intersects(QRectF(view_->viewport()->rect())) || excluded(Page))
            continue;
        const auto *Data = view_->pageSource(Page);
        if (!Data || Data->image_.isNull())
            continue;
        const auto Image = Data->image_;
        const auto Key = Image.cacheKey();
        if (Version(Page))
            continue;
        // Avoid evicting one visible page to display the other half of a very large spread.
        int Pinned = 0;
        for (const auto &Other : view_->placements())
            if (Other.page_ != Page && Other.rect_.intersects(QRectF(view_->viewport()->rect())) && Version(Other.page_))
                Pinned += int(patches_.object(Other.page_)->image_.sizeInBytes() / 1024) + 1;
        if (Pinned + qint64(Image.width()) * Image.height() / 256 + 1 > patches_.maxCost())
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
        if (Image.sizeInBytes() > 96 * 1024 * 1024 || qint64(Image.width()) * Image.height() > 24000000 ||
            view_->pageWarnings_.contains(Page))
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
                    if (Neighbor && !Neighbor->image_.isNull())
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
        const auto Profiles = profiles_;
        const auto Rule = Preview ? draft_ : state_.applied_.value(Page);
        const auto Serial = serial_;
        const int ActivePage = view_->index_;
        const auto Token = stop_.get_token();
        const bool Allow = policy_ >= 2 && Page != First;
        const bool Repeated = policy_ == 3;
        const int Strength = defaultStrength_;
        const Pattern Previous = stamps_.contains(First) ? *stamps_.object(First) : Pattern{};
        auto *Watcher = new QFutureWatcher<Result>(this);
        busy_ = true;
        connect(Watcher, &QFutureWatcher<Result>::finished, this,
                [this, Watcher, Page, Key, ActivePage, Serial, First, Fixed, Count = Samples.size()] {
                    Watcher->deleteLater();
                    busy_ = false;
                    if (Serial != serial_ || isPrivate() != private_ || !view_->book_ || view_->suspended_ ||
                        view_->index_ != ActivePage || !view_->pageSource(Page) ||
                        view_->pageSource(Page)->image_.cacheKey() != Key)
                    {
                        view_->viewport()->update();
                        return;
                    }
                    const auto Output = Watcher->result();
                    checked_[Page] = Key;
                    sampleCount_[Page] = int(Count);
                    reasons_[Page] = Output.reason_;
                    if (!Fixed)
                    {
                        if (state_.automatic_.remove(Page))
                            state_.applied_.remove(Page);
                        proposals_.remove(Page);
                        if (Output.verified_ && Output.rule_.id_.isEmpty())
                            stamps_.insert(First, new Pattern(Output.rule_));
                        if (Output.rule_.area_.isValid())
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
                    if (!Output.display_.isNull())
                    {
                        patches_.insert(Page, new Patch{Key, Output.display_},
                                        int(Output.display_.sizeInBytes() / 1024) + 1);
                        view_->invalidateRenders();
                    }
                    view_->viewport()->update();
                    emit view_->Changed();
                });
        Watcher->setFuture(QtConcurrent::run([=] {
            Result Out;
            if (Fixed)
            {
                Out.display_ = watermark::Display(Image, Rule, Token, Original);
                Out.reason_ = QObject::tr("직접 지정");
                return Out;
            }
            // A user-approved chapter rule applies independently of discovery mode.
            // Check the actual decoded pixels on first display, including after cache eviction.
            if (!Scoped.reference_.isNull())
            {
                const auto Decision = watermark::Check(Image, Scoped, Original);
                if (Decision.safe_)
                {
                    Out.rule_ = Scoped;
                    Out.reason_ = QObject::tr("이번 화에 지정한 패턴 일치");
                    Out.automatic_ = true;
                    Out.display_ = watermark::Display(Image, Scoped, Token, Original);
                    return Out;
                }
                if (!Scan)
                {
                    Out.reason_ = Decision.reason_;
                    return Out;
                }
            }
            int Matches = 0;
            for (const auto &Profile : Profiles)
            {
                if (Token.stop_requested())
                    return Result{};
                const auto Decision = watermark::Check(Image, Profile, Original);
                if (Decision.score_ < 85)
                    continue;
                ++Matches;
                Out.rule_ = Profile;
                Out.reason_ = Profile.name_ + " · " + Decision.reason_;
                if (!Profile.allowed_)
                    Out.reason_ += QObject::tr(" · 자동 허용 안 함");
                Out.automatic_ = Allow && Decision.safe_ && Profile.allowed_ && Samples.size() >= 3;
                if (Out.automatic_)
                {
                    int Confirmed = 0;
                    for (const auto &Sample : Samples)
                        if (watermark::Check(Sample, Profile, Sizes.value(Sample.cacheKey())).score_ >= 97)
                            ++Confirmed;
                    if (Confirmed < 3)
                    {
                        Out.automatic_ = false;
                        Out.reason_ = QObject::tr("반복 일치 3장 미만");
                    }
                }
            }
            if (!Matches)
            {
                Out.rule_ = watermark::LearnLettering(Samples, Sizes);
                if (Out.rule_.ungas_ || Out.rule_.toon_)
                {
                    Out.rule_.strength_ = Strength;
                    Out.automatic_ = Allow && Repeated && Strength > 0;
                    const auto Name = Out.rule_.toon_ ? QStringLiteral("11toon") : QStringLiteral("ungas");
                    Out.reason_ = (Out.automatic_ ? QObject::tr("%1 · 일치한 글자 보정")
                                                  : QObject::tr("%1 · 반복 로고 포함 모드에서 자동 보정")).arg(Name);
                }
                else
                {
                    if (Samples.size() >= 3 && (Previous.transmission_ || Previous.badge_) &&
                        watermark::Check(Image, Previous).safe_)
                        Out.rule_ = Previous;
                    else
                        Out.rule_ = watermark::LearnStamp(Samples, Token);
                    if (Out.rule_.transmission_ || Out.rule_.badge_)
                    {
                        Out.verified_ = true;
                        Out.rule_.strength_ = Strength;
                        Out.automatic_ = Allow && Repeated && Strength > 0;
                        Out.reason_ = Out.automatic_ ? (Out.rule_.badge_ ? QObject::tr("오른쪽 아래 원형 로고 · 문구 보정")
                                                                         : QObject::tr("반복 반투명 로고 · 원화 명암 복원"))
                                                     : QObject::tr("반복 로고 확인 · 자동 보정에서 반복 로고 포함 선택");
                    }
                    else
                    {
                        Out.rule_ = watermark::Discover(Samples, Token);
                        Out.reason_ =
                            Out.rule_.area_.isValid() ? QObject::tr("미등록 후보 · 직접 확인") : QObject::tr("일치 없음");
                    }
                }
            }
            if (Samples.size() < 3)
                Out.reason_ = QObject::tr("표본 부족 · 3장 필요");
            else if (Matches > 1)
            {
                Out.automatic_ = false;
                Out.reason_ = QObject::tr("여러 프로필 일치 · 직접 확인");
            }
            else if (Page == First)
                Out.reason_ += QObject::tr(" · 첫 장 보호");
            if (Out.automatic_)
                Out.display_ = watermark::Display(Image, Out.rule_, Token, Original);
            return Out;
        }));
        return;
    }
}

QString ImageWatermarkController::Label() const
{
    if (state_.paused_)
        return tr("워터마크 · 중지");
    if (draftPage_ >= 0)
        return tr("워터마크 · 비교");
    if (view_->book_ && view_->groupCount(view_->index_) == 2)
    {
        const int First = view_->index_;
        const int Count = int(Version(First) != 0) + int(Version(First + 1) != 0);
        if (Count)
            return tr("워터마크 · 적용 %1/2").arg(Count);
        if (proposals_.contains(First + 1))
            return tr("워터마크 · 확인");
    }
    if (Version(view_->index_))
        return tr("워터마크 · 적용");
    if (proposals_.contains(view_->index_))
        return tr("워터마크 · 확인");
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
        return Status(false) + tr(" · 왼쪽 %1 | 오른쪽 %2").arg(Describe(Left), Describe(Right));
    }
    if (Detail && reasons_.contains(view_->index_))
        return Status(false) + " · " + reasons_.value(view_->index_);
    if (dialog_)
        return tr("보정 패널로 이동");
    if (state_.paused_)
        return tr("보정 다시 켜기");
    if (!state_.applied_.isEmpty())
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
    if (state_.applied_.isEmpty())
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
    if (Item.page_ >= 0 && (state_.applied_.contains(Item.page_) || state_.excluded_.contains(Item.key_)))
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
    };
    Add(
        "toggle", Status(), Enabled || !state_.applied_.isEmpty(), [this, Item] { toggle(Item); },
        state_.applied_.isEmpty());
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
        const auto Reason = excluded(Page) ? tr("직접 제외") : reasons_.value(Page);
        if (Reason.isEmpty())
            continue;
        auto *Row = new QListWidgetItem(tr("%1장 · %2 · %3")
                                            .arg(Page + 1)
                                            .arg(Version(Page)               ? tr("적용")
                                                 : proposals_.contains(Page) ? tr("검토")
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
    Panel->resize(490, 360);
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
