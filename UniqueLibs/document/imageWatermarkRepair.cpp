#include "stdafx.h"
#include "imageWatermarkRepair.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "imageBook.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QObject>
#include <algorithm>
#include <cstdlib>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document::watermark
{
    namespace
    {
        // 사용자가 정한 패턴, 저장한 프로필, 가까운 장끼리 견주어 찾은 로고
        RepairOutcome repairPattern(const RepairTask& Task, std::stop_token Stop)
        {
            RepairOutcome Out;
            const auto& Image = Task.image_;
            const auto& Original = Task.original_;
            if (Task.fixed_) {
                Out.display_ = Display(Image, Task.rule_, Stop, Original);
                Out.reason_ = QObject::tr("직접 지정");
                return Out;
            }
            // A user-approved chapter rule applies independently of discovery mode.
            // Check the actual decoded pixels on first display, including after cache eviction.
            if (!Task.scoped_.reference_.isNull()) {
                const auto Decision = Check(Image, Task.scoped_, Original);
                if (Decision.safe_) {
                    Out.rule_ = Task.scoped_;
                    Out.reason_ = QObject::tr("이번 화에 지정한 패턴 일치");
                    Out.automatic_ = true;
                    Out.display_ = Display(Image, Task.scoped_, Stop, Original);
                    return Out;
                }
                if (!Task.scan_) {
                    Out.reason_ = Decision.reason_;
                    return Out;
                }
            }
            const bool Allow = Task.policy_ >= 2 && !Task.first_, Repeated = Task.policy_ == 3;
            if (!Task.suggest_ && !Allow) return Out;
            const auto& Samples = Task.samples_;
            int Matches = 0;
            for (const auto& Profile : Task.profiles_) {
                if (Stop.stop_requested()) return {};
                const auto Decision = Check(Image, Profile, Original);
                if (Decision.score_ < 85) continue;
                ++Matches;
                Out.rule_ = Profile;
                Out.reason_ = Profile.name_ + " · " + Decision.reason_;
                if (!Profile.allowed_) Out.reason_ += QObject::tr(" · 자동 허용 안 함");
                Out.automatic_ = Allow && Decision.safe_ && Profile.allowed_ && Samples.size() >= 3;
                if (Out.automatic_) {
                    int Confirmed = 0;
                    for (const auto& Sample : Samples)
                        if (Check(Sample, Profile, Task.sizes_.value(Sample.cacheKey())).score_ >= 97) ++Confirmed;
                    if (Confirmed < 3) {
                        Out.automatic_ = false;
                        Out.reason_ = QObject::tr("반복 일치 3장 미만");
                    }
                }
            }
            if (!Matches && (Task.suggest_ || Repeated)) {
                Out.rule_ = LearnLettering(Samples, Task.sizes_);
                if (Out.rule_.ungas_ || Out.rule_.toon_) {
                    Out.rule_.strength_ = Task.strength_;
                    Out.automatic_ = Allow && Repeated && Task.strength_ > 0;
                    const auto Name = Out.rule_.toon_ ? QStringLiteral("11toon") : QStringLiteral("ungas");
                    Out.reason_ = (Out.automatic_ ? QObject::tr("%1 · 일치한 글자 보정")
                                                  : QObject::tr("%1 · 반복 로고 포함 모드에서 자동 보정")).arg(Name);
                } else {
                    const auto& Previous = Task.previous_;
                    if (Samples.size() >= 3 && (Previous.transmission_ || Previous.badge_) && Check(Image, Previous).safe_) Out.rule_ = Previous;
                    else Out.rule_ = LearnStamp(Samples, Stop);
                    if (Out.rule_.transmission_ || Out.rule_.badge_) {
                        Out.verified_ = true;
                        Out.rule_.strength_ = Task.strength_;
                        Out.automatic_ = Allow && Repeated && Task.strength_ > 0;
                        Out.reason_ = Out.automatic_ ? (Out.rule_.badge_ ? QObject::tr("오른쪽 아래 원형 로고 · 문구 보정")
                                                                         : QObject::tr("반복 반투명 로고 · 원화 명암 복원"))
                                                     : QObject::tr("반복 로고 확인 · 자동 보정에서 반복 로고 포함 선택");
                    } else {
                        Out.rule_ = Task.suggest_ ? Discover(Samples, Stop) : Pattern{};
                        Out.reason_ = Out.rule_.area_.isValid() ? QObject::tr("미등록 후보 · 직접 확인") : QObject::tr("일치 없음");
                    }
                }
            }
            if (Samples.size() < 3) Out.reason_ = QObject::tr("표본 부족 · 3장 필요");
            else if (Matches > 1) {
                Out.automatic_ = false;
                Out.reason_ = QObject::tr("여러 프로필 일치 · 직접 확인");
            } else if (Task.first_) Out.reason_ += QObject::tr(" · 첫 장 보호");
            if (Out.automatic_) Out.display_ = Display(Image, Out.rule_, Stop, Original);
            return Out;
        }
    }
    void RepairTask::Use(const QList<Mark>& Marks, const QHash<QString, bool>& Choices)
    {
        known_ = Marks;
        enabled_.clear();
        for (auto& Item : known_) {
            if (policy_ >= 2 && Choices.value(Item.id_, policy_ == 3 && !Item.printed_)) enabled_.insert(Item.id_);
            // 인쇄 표식도 후보로 보여 주되, 사용자가 켰을 때만 복원 목록에 넣는다.
            Item.printed_ = false;
        }
    }
    bool Repairable(const QImage& Image)
    {
        return !Image.isNull() && Image.sizeInBytes() <= 96 * 1024 * 1024 && qint64(Image.width()) * Image.height() <= 24000000;
    }
    RepairOutcome RepairPage(const RepairTask& Task, std::stop_token Stop)
    {
        auto Out = repairPattern(Task, Stop);
        if (Task.known_.isEmpty() || Stop.stop_requested()) return Out;
        const auto& Image = Task.image_;
        const auto& Original = Task.original_;
        const auto Found = RecognizeMarks({0, Image, Original}, Task.known_, Stop);
        if (!Found.isEmpty()) Out.reason_ = QObject::tr("기존 방식 · %1").arg(Out.reason_);
        const auto& Applied = Task.fixed_ ? Task.rule_ : Out.rule_;
        const auto Used = Out.display_.isNull() ? QRect{} : Applied.Map(Applied.area_, Image.size());
        QList<Mark> Repair, Same;
        for (const auto& Item : Found) {
            Out.recognized_.append(Item.id_);
            if (!Task.enabled_.contains(Item.id_)) {
                Out.review_.append(Item.id_);
                continue;
            }
            // 같은 자리의 회색 흔적을 다시 역산하면 배경까지 밝아진다.
            QRectF Area(QPointF(), Item.pattern_.size());
            Area.moveCenter(Item.center_);
            const qreal X = qreal(Image.width()) / Original.width(), Y = qreal(Image.height()) / Original.height();
            if (QRectF(Area.x() * X, Area.y() * Y, Area.width() * X, Area.height() * Y).intersects(Used)) {
                Out.overlap_.append(Item.id_);
                Same.append(Item);
                continue;
            }
            Repair.append(Item);
        }
        for (const auto& Item : Task.known_)
            if (!Out.recognized_.contains(Item.id_)) Out.items_.append({Item.id_, MarkRepair::State::Absent, {}, 0});
        // 기존 방식이 이 장에서 스스로 찾은 로고는 몇 장만 보고 지워 자국이 남기 쉽다. 책 전체에서 배운
        // 표식으로 되살릴 수 있으면 그쪽만 쓴다. 사용자가 정한 패턴과 저장한 프로필은 그대로 앞선다.
        MarkRepair Done;
        if (Out.automatic_ && Out.verified_ && !Same.isEmpty() && !Stop.stop_requested()) {
            using State = MarkRepair::State;
            Done = RepairMarks(Image, Original, Repair + Same, Stop);
            Out.replaced_ = std::all_of(Same.cbegin(), Same.cend(), [&](const Mark& M) {
                return std::any_of(Done.items_.cbegin(), Done.items_.cend(), [&](const auto& Item) {
                    return Item.mark_ == M.id_ && (Item.state_ == State::Restored || Item.state_ == State::Partial ||
                                                   (Item.state_ == State::Text && !Done.image_.isNull()) ||
                                                   (Item.state_ == State::Covered && Task.filling_));
                });
            });
            if (Out.replaced_) {
                Out.automatic_ = false;
                Out.display_ = {};
                Out.overlap_.clear();
                Out.reason_ = QObject::tr("배운 표식이 같은 자리를 되살림");
                Repair += Same;
            }
        }
        if (!Repair.isEmpty() && !Stop.stop_requested()) {
            if (!Out.replaced_) Done = RepairMarks(Out.display_.isNull() ? Image : Out.display_, Original, Repair, Stop);
            if (!Done.image_.isNull()) Out.display_ = std::move(Done.image_);
            Out.items_.append(Done.items_);
            for (const auto& Hole : std::as_const(Done.holes_)) Out.holes_.append({Hole.area_, Hole.mask_});
        }
        return Out;
    }
}

namespace hc::document
{
    namespace { constexpr qsizetype MemoryLimit = 256 * 1024 * 1024; }

    ImageWatermarkCleaner::ImageWatermarkCleaner(std::shared_ptr<ImageBook> Book, Rules Values)
        : book_(std::move(Book)), starts_(book_->chapterStarts_), count_(int(book_->pages_.size())), rules_(std::move(Values)) {}
    int ImageWatermarkCleaner::Chapter(const QList<int>& Starts, int Index)
    {
        int First = 0;
        for (const int Start : Starts) {
            if (Start > Index) break;
            First = Start;
        }
        return First;
    }
    ImageWatermarkCleaner::Page ImageWatermarkCleaner::Read(int Index, std::stop_token Stop)
    {
        std::lock_guard Lock(reading_);
        return read(Index, Stop);
    }
    ImageWatermarkCleaner::Page ImageWatermarkCleaner::read(int Index, std::stop_token Stop)
    {
        if (const auto Found = cache_.find(Index); Found != cache_.end()) return Found->second;
        storage::OperationContext Context;
        Context.stopToken_ = Stop;
        const auto Read = ReadImagePage(book_, Index, Context);
        if (!Read.HasValue()) return {{}, QString::fromStdString(Read.Failure().code_)};
        const Page Result{Read.Value().image_, Read.Value().image_.isNull() ? QStringLiteral("image-export-read") : QString(), Read.Value().warning_, Read.Value().animated_};
        if (!Result.error_.isEmpty()) return Result;
        cache_[Index] = Result;
        qsizetype Bytes = 0;
        for (const auto& [Key, Value] : cache_) Bytes += Value.image_.sizeInBytes();
        // 지금 읽는 자리에서 먼 쪽부터 놓는다.
        while (cache_.size() > 1 && Bytes > MemoryLimit) {
            const auto First = cache_.begin(), Last = std::prev(cache_.end());
            const auto Far = std::abs(First->first - Index) >= std::abs(Last->first - Index) ? First : Last;
            Bytes -= Far->second.image_.sizeInBytes();
            cache_.erase(Far);
        }
        return Result;
    }
    void ImageWatermarkCleaner::Learn(std::stop_token Stop)
    {
        std::lock_guard Lock(reading_);
        if (!rules_.learn_ || count_ < 4) return;
        const int Count = std::min(16, count_);
        QList<watermark::MarkSample> Samples;
        qsizetype Bytes = 0;
        for (int I = 0; I < Count && Bytes < MemoryLimit; ++I) {
            if (Stop.stop_requested()) return;
            const int Index = int(qint64(I) * (count_ - 1) / (Count - 1));
            const auto Source = read(Index, Stop);
            // 고치지 않기로 한 쪽도 배우는 데에는 쓴다. 화면과 같은 장으로 배워야 같은 결과가 나온다.
            if (Source.animated_ || !Source.warning_.isEmpty() || !watermark::Repairable(Source.image_)) continue;
            watermark::MarkSample Sample{Index, Source.image_, Source.image_.size()};
            // 화면에서 배울 때와 같이, 큰 장은 줄여서 다른 표본의 자리를 남긴다.
            if (Sample.image_.sizeInBytes() > 12 * 1024 * 1024)
                Sample.image_ = Sample.image_.scaled(1200, 1666, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            Bytes += Sample.image_.sizeInBytes();
            Samples.append(Sample);
        }
        const auto Found = watermark::LearnMarks(Samples, rules_.marks_, Stop);
        if (Stop.stop_requested()) return;
        for (auto Item : Found) {
            const auto Same = [&](const watermark::Mark& Known) { return Known.id_ == Item.id_; };
            if (const auto Known = std::find_if(rules_.marks_.cbegin(), rules_.marks_.cend(), Same); Known != rules_.marks_.cend()) Item.printed_ |= Known->printed_;
            rules_.marks_.removeIf(Same);
            rules_.marks_.prepend(Item);
        }
        rules_.learn_ = false;
    }
    std::optional<watermark::RepairTask> ImageWatermarkCleaner::Gather(int Index, const Page& Source, bool Filling, std::stop_token Stop)
    {
        std::lock_guard Lock(reading_);
        if (rules_.excluded_.contains(Index) || Source.animated_ || !Source.warning_.isEmpty() || !watermark::Repairable(Source.image_)) return {};
        const int First = Chapter(starts_, Index);
        watermark::RepairTask Task;
        Task.image_ = Source.image_;
        Task.original_ = Source.image_.size();
        Task.fixed_ = rules_.pages_.contains(Index);
        Task.first_ = Index == First;
        Task.scan_ = rules_.policy_ != 0;
        Task.suggest_ = false;
        Task.filling_ = Filling;
        Task.policy_ = rules_.policy_;
        Task.strength_ = rules_.strength_;
        Task.rule_ = rules_.pages_.value(Index);
        if (!Task.first_) Task.scoped_ = rules_.chapters_.value(First);
        if (!Task.fixed_ && !Task.scan_ && Task.scoped_.reference_.isNull()) return {};
        if (Task.scan_) Task.Use(rules_.marks_, rules_.choices_);
        Task.samples_ = {Source.image_};
        Task.sizes_.insert(Source.image_.cacheKey(), Task.original_);
        // 기존 방식은 같은 화의 가까운 장끼리 견준다. 저절로 고칠 수 없는 장이면 이웃을 읽을 까닭이 없다.
        const bool Profiles = std::any_of(rules_.profiles_.cbegin(), rules_.profiles_.cend(), [](const auto& Item) { return Item.allowed_; });
        if (Task.fixed_ || Task.first_ || !(rules_.policy_ == 3 || (rules_.policy_ == 2 && Profiles))) return Task;
        Task.profiles_ = rules_.profiles_;
        const int Limit = rules_.policy_ == 3 ? 8 : 4;
        qsizetype Bytes = Source.image_.sizeInBytes();
        for (int Delta = 1; Delta <= 8 && Task.samples_.size() < Limit; ++Delta)
            for (const int Other : {Index + Delta, Index - Delta}) {
                if (Task.samples_.size() >= Limit || (Task.samples_.size() >= 3 && Bytes > MemoryLimit * 3 / 4)) break;
                if (Other < First || Other >= count_ || Chapter(starts_, Other) != First || rules_.excluded_.contains(Other)) continue;
                if (Stop.stop_requested()) return {};
                const auto Neighbor = read(Other, Stop);
                if (Neighbor.image_.isNull() || Neighbor.animated_ || !Neighbor.warning_.isEmpty()) continue;
                Task.samples_.append(Neighbor.image_);
                Task.sizes_.insert(Neighbor.image_.cacheKey(), Neighbor.image_.size());
                Bytes += Neighbor.image_.sizeInBytes();
            }
        return Task;
    }
    watermark::RepairOutcome ImageWatermarkCleaner::Repair(int Index, watermark::RepairTask Task, std::stop_token Stop)
    {
        const int First = Chapter(starts_, Index);
        { std::lock_guard Lock(stampMutex_); Task.previous_ = stamps_.value(First); }
        auto Out = watermark::RepairPage(Task, Stop);
        if (Out.verified_ && Out.rule_.id_.isEmpty() && !Stop.stop_requested()) {
            std::lock_guard Lock(stampMutex_);
            stamps_.insert(First, Out.rule_);
        }
        return Out;
    }
}
