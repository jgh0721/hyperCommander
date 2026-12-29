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
#include <QPainter>
#include <algorithm>
#include <cstdlib>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document::watermark
{
    namespace
    {
        // 자리와 크기를 소수 픽셀까지 맞추므로 기본 세기에서는 남김없이 뺀다. 사용자가 세기를 낮췄으면 그대로 따른다.
        int footerStrength(const RepairTask& Task) { return Task.strength_ >= 90 ? 100 : Task.strength_; }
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
                    Out.rule_.strength_ = Out.rule_.toon_ ? footerStrength(Task) : Task.strength_;
                    Out.automatic_ = Allow && Repeated && Task.strength_ > 0;
                    const auto Name = Out.rule_.toon_ ? QStringLiteral("11toon") : QStringLiteral("ungas");
                    Out.reason_ = (Out.automatic_ ? QObject::tr("%1 · 일치한 글자 보정")
                                                  : QObject::tr("%1 · 반복 로고 포함 모드에서 자동 보정")).arg(Name);
                } else {
                    const auto& Previous = Task.previous_;
                    // 몇 장만 견준 로고는 회색 종이나 원화의 둥근 무늬를 로고로 잘못 보기도 하고 획의 둘레를 남긴다.
                    // 책을 다 배웠는데도 표식에 없는 것은 로고가 아니다.
                    if (Task.studied_) Out.rule_ = {};
                    else if (Samples.size() >= 3 && (Previous.transmission_ || Previous.badge_) && Check(Image, Previous).safe_) Out.rule_ = Previous;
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
        refused_.clear();
        for (auto Choice = Choices.cbegin(); Choice != Choices.cend(); ++Choice) if (!Choice.value()) refused_.insert(Choice.key());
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
    namespace
    {
    // Logos 는 이미 치운 색 로고
    RepairOutcome repairRest(const RepairTask& Task, const QList<MarkRepair::Item>& Logos, std::stop_token Stop)
    {
        auto Out = repairPattern(Task, Stop);
        const auto& Image = Task.image_;
        const auto& Original = Task.original_;
        // 이 책에서 배우지 못한 자리에서만 내장 로고를 쓴다. 배운 표식은 이 책의 화소에 그대로 맞는다.
        QList<Mark> Sites;
        const bool Built = Task.scan_ && Task.policy_ == 3 && Task.strength_ > 0 && !Task.fixed_;
        if (Built && !Stop.stop_requested()) Sites = SeekSites(Image, Original, true, Stop);
        // 사이트가 모든 책의 쪽 아래에 똑같이 찍는 문구는 아직 배우지 않은 책의 첫 쪽에서도 이 장만 보고 지울 수 있다.
        auto Footer = Built && !Out.automatic_ && Out.display_.isNull() && !Stop.stop_requested() ? FindFooter(Image, true) : Pattern{};
        const bool Sure = Footer.toon_;
        if ((Task.known_.isEmpty() && Sites.isEmpty() && !Sure) || Stop.stop_requested()) return Out;
        auto Found = RecognizeMarks({0, Image, Original}, Task.known_, Stop);
        const auto Cover = [](const Mark& Item) { QRectF Area(QPointF(), Item.pattern_.size()); Area.moveCenter(Item.center_); return Area; };
        Sites.removeIf([&](const Mark& Site) {
            return Task.refused_.contains(Site.id_) || std::any_of(Found.cbegin(), Found.cend(), [&](const Mark& Item) {
                return Cover(Item).contains(Site.center_) || Cover(Site).contains(Item.center_);
            });
        });
        if (!Sites.isEmpty()) Sites = RecognizeMarks({0, Image, Original}, Sites, Stop);
        // 배운 표식이 이 장에서 보이지 않았으면 화가 바뀌며 로고의 크기가 달라졌을 수 있다.
        QList<Mark> Own;
        for (const auto& Item : Task.known_) if (Task.enabled_.contains(Item.id_)) Own.append(Item);
        for (auto& Site : Sites) if (!Stop.stop_requested()) Site = BorrowMark(Image, Original, Own, Site, Stop);
        Found += Sites;
        // 번역자나 사이트가 화 중간에 로고를 다른 구석으로 옮기기도 한다. 어디서도 못 찾은 장에서만 장 전체를 훑는다.
        if (Built && Found.isEmpty() && !Sure && !Out.automatic_ && Out.display_.isNull() && !Stop.stop_requested()) Found = RoamMarks(Image, Original, Own, Stop);
        const auto Enabled = [&](const QString& Id) {
            return Task.enabled_.contains(Id) || std::any_of(Sites.cbegin(), Sites.cend(), [&](const Mark& Site) { return Site.id_ == Id; });
        };
        if (!Found.isEmpty()) Out.reason_ = QObject::tr("기존 방식 · %1").arg(Out.reason_);
        const auto Place = [&](const Mark& Item) {
            const qreal X = qreal(Image.width()) / Original.width(), Y = qreal(Image.height()) / Original.height();
            QRectF Area(QPointF(), Item.pattern_.size());
            Area.moveCenter(Item.center_);
            return QRectF(Area.x() * X, Area.y() * Y, Area.width() * X, Area.height() * Y);
        };
        // 배운 표식에는 여백과 곁의 다른 표식이 섞일 수 있으므로 넓이가 아니라 잉크가 들어 있는 만큼을 본다.
        const auto Share = [&](const Mark& Item, QRect Area) {
            const auto Spot = Place(Item);
            const auto& Ink = Item.pattern_;
            qint64 All = 0, Inside = 0;
            for (int Y = 0; Y < Ink.height(); ++Y)
                for (int X = 0; X < Ink.width(); ++X) {
                    const int Weight = Ink.constScanLine(Y)[4 * X + 3];
                    if (!Weight) continue;
                    All += Weight;
                    if (QRectF(Area).contains(Spot.x() + (X + .5) * Spot.width() / Ink.width(), Spot.y() + (Y + .5) * Spot.height() / Ink.height())) Inside += Weight;
                }
            return All ? double(Inside) / All : 0.;
        };
        // 로고 위에서 알아본 옅은 표식은 로고의 일부를 잘못 본 것이다.
        Found.removeIf([&](const Mark& Item) {
            return std::any_of(Logos.cbegin(), Logos.cend(), [&](const auto& Logo) { return Share(Item, Logo.area_) > .3; });
        });
        // 쪽 아래 문구 뒤에는 옅은 흰 띠가 깔려 있다. 흰 쪽에서 배운 표식은 그 띠를 몰라 색이 있거나 검은 바탕에 자국을 남긴다.
        // 되풀이되는 것은 배운 표식이 알려 주므로, 한 장만 보고도 띠까지 아는 내장 문구로 지운다.
        if (!Task.fixed_ && !Out.automatic_ && Out.display_.isNull() && Task.strength_ > 0 && !Stop.stop_requested() &&
            (Sure || std::any_of(Found.cbegin(), Found.cend(), [&](const Mark& Item) { return Enabled(Item.id_); }))) {
            if (!Sure) Footer = FindFooter(Image);
            const auto Area = Footer.Map(Footer.area_, Image.size());
            if (Footer.toon_ && (Sure || std::any_of(Found.cbegin(), Found.cend(), [&](const Mark& Item) {
                    return Enabled(Item.id_) && Share(Item, Area) > .7;
                }))) {
                Footer.strength_ = footerStrength(Task);
                Out.rule_ = Footer;
                Out.automatic_ = true;
                Out.verified_ = false;
                Out.reason_ = QObject::tr("%1 · 일치한 글자 보정").arg(QStringLiteral("11toon"));
                Out.display_ = Display(Image, Footer, Stop, Original);
            }
        }
        const auto& Applied = Task.fixed_ ? Task.rule_ : Out.rule_;
        const auto Used = Out.display_.isNull() ? QRect{} : Applied.Map(Applied.area_, Image.size());
        QList<Mark> Repair, Same;
        for (const auto& Item : Found) {
            Out.recognized_.append(Item.id_);
            if (!Enabled(Item.id_)) {
                Out.review_.append(Item.id_);
                continue;
            }
            // 같은 자리의 회색 흔적을 다시 역산하면 배경까지 밝아진다.
            if (Place(Item).intersects(Used) && (Task.fixed_ || !Out.rule_.toon_ || Share(Item, Used) > .1)) {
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
        const bool Letters = !Task.fixed_ && Out.rule_.ungas_;
        // 가는 글자만 있는 표식은 윤곽이 적어 다시 맞추면 원화에 끌려간다. 배운 견본 그대로가 더 깨끗했다(20장에서 15장과 4장).
        if (Letters)
            for (auto* List : {&Repair, &Same})
                for (auto& Item : *List) Item.source_.reset();
        if (Out.automatic_ && (Out.verified_ || Letters) && !Same.isEmpty() && !Stop.stop_requested()) {
            using State = MarkRepair::State;
            auto Base = Image;
            if (Letters && !Out.display_.isNull() && Image.format() != QImage::Format_Indexed8) {
                // 글자 견본은 한 장의 여러 자리를 고친다. 배운 표식이 없는 자리는 그 결과를 남긴다.
                Base = Out.display_.convertToFormat(Image.format());
                QPainter Painter(&Base);
                Painter.setCompositionMode(QPainter::CompositionMode_Source);
                for (const auto& Item : std::as_const(Same)) {
                    const auto Part = Place(Item).toAlignedRect();
                    Painter.drawImage(Part.topLeft(), Image, Part);
                }
            }
            Done = RepairMarks(Base, Original, Repair + Same, Stop);
            Out.replaced_ = std::all_of(Same.cbegin(), Same.cend(), [&](const Mark& M) {
                return std::any_of(Done.items_.cbegin(), Done.items_.cend(), [&](const auto& Item) {
                    return Item.mark_ == M.id_ && (Item.state_ == State::Restored ||
                                                   // 글자 견본은 AI 없이도 획을 옅게 만든다. 채울 수 없으면 그쪽이 낫다.
                                                   (Item.state_ == State::Partial && (Task.filling_ || !Letters)) ||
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
            for (const auto& Hole : std::as_const(Done.holes_)) Out.holes_.append({Hole.area_, Hole.mask_, Hole.kept_});
        }
        // 배운 자리에 표식이 없는 첫 장에서는 표지에 따로 붙인 판을 찾는다.
        for (qsizetype I = 0; Task.first_ && I < Task.known_.size() && !Stop.stop_requested(); ++I) {
            const auto& Item = Task.known_[I];
            // 내장 로고의 색 판은 앞서 따로 찾는다.
            if (Out.recognized_.contains(Item.id_) || !Enabled(Item.id_) || Item.id_.startsWith(QLatin1String("logo:"))) continue;
            const auto Hole = FindPasted(Image, Original, Item, Stop);
            // 다른 권에서 배운 같은 그림이 이미 덮은 자리는 다시 덮지 않는다.
            const auto Taken = [&](const auto& Old) { return Old.area_.contains(Hole->area_.center()); };
            if (!Hole || std::any_of(Out.holes_.cbegin(), Out.holes_.cend(), Taken) || std::any_of(Logos.cbegin(), Logos.cend(), Taken)) continue;
            Out.recognized_.append(Item.id_);
            Out.items_.removeIf([&](const MarkRepair::Item& Old) { return Old.mark_ == Item.id_; });
            Out.items_.append({Item.id_, MarkRepair::State::Covered, Hole->area_, 0});
            Out.holes_.append({Hole->area_, Hole->mask_});
        }
        return Out;
    }
    }
    static bool Wider(const RepairTask& Task, QRect Logo, std::stop_token Stop)
    {
        QList<Mark> Learned;
        for (const auto& Item : Task.known_)
            if (Task.enabled_.contains(Item.id_) && !Item.id_.startsWith(QLatin1String("logo:"))) Learned.append(Item);
        if (Learned.isEmpty()) return false;
        const auto Found = RecognizeMarks({0, Task.image_, Task.original_}, Learned, Stop);
        if (Found.isEmpty() || Stop.stop_requested()) return false;
        const auto Done = RepairMarks(Task.image_, Task.original_, Found, Stop);
        return std::any_of(Done.items_.cbegin(), Done.items_.cend(), [&](const MarkRepair::Item& Item) {
            const auto Size = [](QRect Area) { return qint64(Area.width()) * Area.height(); };
            return Item.state_ == MarkRepair::State::Covered && Item.area_.contains(Logo.center()) && Size(Item.area_) * 5 > Size(Logo) * 6;
        });
    }

    RepairOutcome RepairPage(const RepairTask& Task, std::stop_token Stop)
    {
        // 첫 장과 끝 장의 짙은 색 로고부터 치우고, 남은 옅은 표식을 그 그림에서 찾는다.
        if (Task.fixed_ || Task.policy_ != 3 || Task.strength_ <= 0) return repairRest(Task, {}, Stop);
        auto Logos = RepairPlates(Task.image_, Stop);
        auto Bright = RepairLogos(Logos.image_.isNull() ? Task.image_ : Logos.image_, Stop);
        if (!Bright.items_.isEmpty()) {
            Logos.image_ = std::move(Bright.image_);
            Logos.holes_ += Bright.holes_;
            Logos.items_ += Bright.items_;
        }
        if (Logos.items_.isEmpty() || Stop.stop_requested()) return repairRest(Task, {}, Stop);
        // 색 로고의 견본에 없는 원판이나 띠가 이 책에는 함께 찍히기도 한다. 이 책에서 배운 불투명한 판이 뚜렷이 넓으면 그쪽으로 한꺼번에 덮는다.
        if (Logos.items_.size() == 1 && Wider(Task, Logos.items_.first().area_, Stop)) return repairRest(Task, {}, Stop);
        auto Next = Task;
        // 색 로고에 가린 옅은 표식도 로고 밖에 비치는 만큼은 지운다. 구멍 안은 어차피 채우고, 바탕색으로 메운 곳은 끝났다.
        const auto Shut = Logos.holes_ + Bright.painted_;
        for (const auto& Item : Task.known_) {
            if (Shut.isEmpty() || !Task.enabled_.contains(Item.id_) || Stop.stop_requested()) continue;
            auto Clean = Logos.image_;
            const auto Area = RepairBeneath(Clean, Task.original_, Item, Shut, Stop);
            // 색 로고와 떨어진 자리의 표식은 가려진 것이 없다. 윤곽과 색까지 다듬는 보통의 길에 맡긴다.
            if (!Area || std::none_of(Shut.cbegin(), Shut.cend(), [&](const auto& Hole) { return Hole.area_.intersects(*Area); })) continue;
            Logos.image_ = std::move(Clean);
            Logos.items_.append({Item.id_, MarkRepair::State::Restored, *Area, 0});
            Next.known_.removeIf([&](const Mark& Old) { return Old.id_ == Item.id_; });
        }
        Next.image_ = Logos.image_;
        auto Out = repairRest(Next, Logos.items_, Stop);
        if (Out.display_.isNull()) Out.display_ = Logos.image_;
        Out.items_ = Logos.items_ + Out.items_;
        for (const auto& Hole : Logos.holes_) Out.holes_.append({Hole.area_, Hole.mask_, Hole.kept_});
        return Out;
    }
}

namespace hc::document
{
    namespace { constexpr qsizetype MemoryLimit = 256 * 1024 * 1024; }

    ImageWatermarkCleaner::ImageWatermarkCleaner(std::shared_ptr<ImageBook> Book, Rules Values)
        : book_(std::move(Book)), starts_(book_->chapterStarts_), lessons_(MarkChapters(*book_)), count_(int(book_->pages_.size())), rules_(std::move(Values)) {}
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
        if (count_ < 4) return;
        const auto Adopt = [this](const QList<watermark::Mark>& Found) {
            for (auto Item : Found) {
                const auto Same = [&](const watermark::Mark& Known) { return Known.id_ == Item.id_; };
                if (const auto Known = std::find_if(rules_.marks_.cbegin(), rules_.marks_.cend(), Same); Known != rules_.marks_.cend()) Item.printed_ |= Known->printed_;
                rules_.marks_.removeIf(Same);
                rules_.marks_.prepend(Item);
            }
        };
        if (rules_.learn_) {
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
            Adopt(Found);
            rules_.learn_ = false;
        }
        if (rules_.survey_) {
            // 화면에서 훑기를 마치기 전에 저장 창을 열었으면 여기서 마저 한다. 몇 장에만 찍힌 표식이 저장본에 남지 않는다.
            const auto Done = SurveyMarks(book_, rules_.marks_, Stop);
            if (Stop.stop_requested()) return;
            Adopt(Done.marks_);
            rules_.survey_ = false;
        }
    }
    // 여러 화를 묶은 책은 저장할 쪽이 있는 화만 그때 배운다.
    QList<watermark::Mark> ImageWatermarkCleaner::marks(int Index, std::stop_token Stop)
    {
        if (lessons_.isEmpty() || !rules_.policy_) return rules_.marks_;
        const int First = Chapter(lessons_, Index);
        auto Found = learned_.find(First);
        if (Found == learned_.end()) {
            QList<watermark::Mark> Own;
            if (const auto Ids = rules_.lessons_.constFind(First); Ids != rules_.lessons_.cend()) {
                for (const auto& Item : std::as_const(rules_.marks_)) if (Ids->contains(Item.id_)) Own.append(Item);
            } else {
                const auto Done = SurveyChapter(book_, First, rules_.marks_, Stop);
                if (Stop.stop_requested()) return rules_.marks_;
                Own = Done.marks_;
                for (auto It = Done.origins_.cbegin(); It != Done.origins_.cend(); ++It)
                    if (rules_.choices_.contains(It.value()) && !rules_.choices_.contains(It.key()))
                        rules_.choices_.insert(It.key(), rules_.choices_.value(It.value()));
            }
            Found = learned_.emplace(First, std::move(Own)).first;
        }
        auto All = Found->second;
        for (const auto& Item : std::as_const(rules_.marks_))
            if (std::none_of(Found->second.cbegin(), Found->second.cend(), [&](const auto& Own) { return Own.id_ == Item.id_; })) All.append(Item);
        return All;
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
        Task.studied_ = Task.scan_ && (!lessons_.isEmpty() || (rules_.whole_ && count_ >= StudyPages));
        Task.policy_ = rules_.policy_;
        Task.strength_ = rules_.strength_;
        Task.rule_ = rules_.pages_.value(Index);
        if (!Task.first_) Task.scoped_ = rules_.chapters_.value(First);
        if (!Task.fixed_ && !Task.scan_ && Task.scoped_.reference_.isNull()) return {};
        if (Task.scan_) Task.Use(marks(Index, Stop), rules_.choices_);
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
