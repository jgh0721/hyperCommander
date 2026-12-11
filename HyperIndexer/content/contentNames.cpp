#include "stdafx.h"
#include "contentNames.hpp"

/// 모듈
#include "indexCatalog.hpp"
#include "query/nameOrder.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBitArray>
#include <QDir>
#include <algorithm>
#include <bit>
#include <vector>

namespace hc::index
{
    namespace
    {
        // Path가 Folder이거나 그 아래인가(대소문자 무시, 슬래시 경로).
        bool Within(const QString& Path, const QString& Folder)
        {
            const auto Base = QDir::cleanPath(Folder);
            if (!Path.startsWith(Base, Qt::CaseInsensitive)) return false;
            return Path.size() == Base.size() || Base.endsWith(u'/') || Path.at(Base.size()) == u'/';
        }

        // NameIndex::PathOf가 받아들이는 이름 조각인가(빈 이름·구분자·NUL·"."·".."이면 그 행의 경로는 비어 범위 밖이 된다).
        bool ValidName(QByteArrayView Name)
        {
            return !Name.empty() && !Name.contains('/') && !Name.contains('\\') && !Name.contains('\0') && Name != "." && Name != "..";
        }

        // 이름 색인 스냅샷(VolumeView) 하나를 본문 색인에 보이는 이름 원본으로 감싼다. 뷰는 바뀌지 않으므로 이 객체도 바뀌지 않는다.
        class ViewNames final : public ContentNames
        {
        public:
            ViewNames(std::shared_ptr<const VolumeView> View, ContentRankPath Path) : view_(std::move(View)), path_(Path) {}
            std::optional<SearchRow> Row(FileKey Key) const override
            {
                if (const auto It = view_->changes_.constFind(Key); It != view_->changes_.cend()) return It.value();
                for (const auto I : view_->base_->Find(Key))
                    if (!view_->hidden_.contains(I)) return view_->base_->Row(I);
                return std::nullopt;
            }
            bool Visit(const std::function<bool(FileKey, const SearchRow&)>& Visit, const std::atomic_bool& Stop) const override
            {
                // 기본 행은 경로 순(이름 색인의 경로 정렬)으로, 델타 행은 그 뒤에 넘긴다.
                const auto& Index = *view_->base_;
                for (const auto I : Index.Sorted(SortColumn::Path)) {
                    if (Stop) return false;
                    if ((Index.Attributes(I) & FILE_ATTRIBUTE_DIRECTORY) || view_->hidden_.contains(I)) continue;
                    const auto Key = Index.FileId(I);
                    if (view_->changes_.contains(Key)) continue;
                    if (!Visit(Key, Index.Row(I))) return false;
                }
                for (auto It = view_->changes_.cbegin(); It != view_->changes_.cend(); ++It) {
                    if (Stop) return false;
                    if (It.value() && !(It.value()->attributes_ & FILE_ATTRIBUTE_DIRECTORY) && !Visit(It.key(), *It.value())) return false;
                }
                return true;
            }
            bool VisitFiltered(const LeafFilter& Keep, const std::function<bool(FileKey, const SearchRow&)>& Visit, const std::atomic_bool& Stop) const override
            {
                // 기본 행은 잎 이름과 속성으로 먼저 거른다. 경로(PathOf: 부모를 따라 올라가며 이어 붙임)는 남은 행만 만든다.
                const auto& Index = *view_->base_;
                for (const auto I : Index.Sorted(SortColumn::Path)) {
                    if (Stop) return false;
                    const auto Attributes = Index.Attributes(I);
                    if ((Attributes & FILE_ATTRIBUTE_DIRECTORY) || view_->hidden_.contains(I)) continue;
                    if (Keep && !Keep(Index.FileName(I), Attributes)) continue;
                    const auto Key = Index.FileId(I);
                    if (view_->changes_.contains(Key)) continue;
                    if (!Visit(Key, Index.Row(I))) return false;
                }
                for (auto It = view_->changes_.cbegin(); It != view_->changes_.cend(); ++It) {
                    if (Stop) return false;
                    if (It.value() && !(It.value()->attributes_ & FILE_ATTRIBUTE_DIRECTORY) && !Visit(It.key(), *It.value())) return false;
                }
                return true;
            }
            bool VisitCandidates(const CandidateRules& Rules, const CandidateVisitor& Visit, const std::atomic_bool& Stop) const override
            {
                const auto& Index = *view_->base_;
                // 루트 제한이 이름 색인 루트보다 좁으면(일부 폴더만 본문 색인) 행마다 판정하는 기본 구현으로 간다.
                const auto Root = QDir::cleanPath(Index.Root());
                if (!std::any_of(Rules.roots_.cbegin(), Rules.roots_.cend(), [&](const QString& Item) { return Within(Root, Item); }))
                    return ContentNames::VisitCandidates(Rules, Visit, Stop);
                if (std::any_of(Rules.excludedFolders_.cbegin(), Rules.excludedFolders_.cend(), [&](const QString& Item) {
                    return !Item.isEmpty() && Within(Root, Item); })) return true;
                // 행 상태: 0 포함, 1 제외(그 행과 아래 전부). 부모 행 번호가 자식보다 작으므로 행 순서로 한 번에 채운다.
                const auto Count = quint32(Index.Count());
                std::vector<quint8> Excluded(Count, 0);
                for (const auto& Folder : Rules.excludedFolders_) {
                    if (Folder.isEmpty() || !Within(QDir::cleanPath(Folder), Root)) continue;
                    QBitArray Matches(static_cast<qsizetype>(Count));
                    if (Index.Locate(Folder, &Matches))
                        for (quint32 I = 0; I < Count; ++I) if (Matches.testBit(qsizetype(I))) Excluded[I] = 1;
                }
                for (quint32 I = 0; I < Count; ++I) {
                    if (Stop) return false;
                    const auto Parent = Index.Parent(I);
                    // PathOf가 빈 경로를 내는 행(부모 번호가 앞이 아니거나 이름이 경로 조각이 될 수 없음)은 범위 밖이다.
                    const auto Name = Index.FileName(I);
                    if ((Parent != VolumeRoot && (Parent >= I || Excluded[Parent])) || !ValidName(Name)) { Excluded[I] = 1; continue; }
                    if (Excluded[I]) continue;
                    const auto Attributes = Index.Attributes(I);
                    if (Attributes & FILE_ATTRIBUTE_DIRECTORY) {
                        if (Rules.excludedName_ && Rules.excludedName_(QString::fromUtf8(Name))) Excluded[I] = 1;
                        continue;
                    }
                    // 파일 행: 잎 이름 거르기를 먼저 하고(문자열을 만들지 않음), 남은 것만 제외 이름·파일 판정을 한다.
                    if (view_->hidden_.contains(I) || (Rules.leaf_ && !Rules.leaf_(Name, Attributes))) continue;
                    const auto Leaf = QString::fromUtf8(Name);
                    if (Rules.excludedName_ && Rules.excludedName_(Leaf)) continue;
                    const auto Key = Index.FileId(I);
                    if (view_->changes_.contains(Key) || !Rules.file_(Leaf, Index.Size(I), Attributes)) continue;
                    if (!Visit(Key, Leaf, Index.Size(I), Index.Modified(I), Attributes)) return false;
                }
                // 델타 행(이름 색인 기본 파일 뒤의 변경)은 경로가 있으므로 행 판정을 그대로 쓴다.
                for (auto It = view_->changes_.cbegin(); It != view_->changes_.cend(); ++It) {
                    if (Stop) return false;
                    const auto& Row = It.value();
                    if (!Row || (Row->attributes_ & FILE_ATTRIBUTE_DIRECTORY) || !Rules.row_(*Row)) continue;
                    if (!Visit(It.key(), order::Leaf(Row->path_), Row->size_, Row->modified_, Row->attributes_)) return false;
                }
                return true;
            }
            quint64 Count() const override { return quint64(view_->base_->Count()) + quint64(view_->changes_.size()); }
            RankFunction Ranks(SortColumn Column, bool Descending) const override
            {
                return [View = view_, Column, Descending, Path = path_](std::span<const FileKey> Files, std::span<quint64> Ranks) {
                    const auto& Index = *View->base_;
                    std::fill(Ranks.begin(), Ranks.end(), UINT64_MAX);
                    if (Files.empty()) return true;
                    // 후보 키 → 후보 번호(열린 주소 해시). 같은 키가 둘이면 첫 번호에 순위를 매기고 끝에 나머지로 옮긴다.
                    const auto Capacity = std::bit_ceil(Files.size() * 2 + 1);
                    std::vector<uint32_t> Slots(Capacity, UINT32_MAX);
                    const auto Hash = [&](FileKey Key) { return size_t((Key.low_ ^ (Key.high_ * 0x9E3779B97F4A7C15ull)) * 0xBF58476D1CE4E5B9ull) & (Capacity - 1); };
                    const auto Find = [&](FileKey Key) {
                        for (auto At = Hash(Key);; At = (At + 1) & (Capacity - 1)) {
                            if (Slots[At] == UINT32_MAX || Files[Slots[At]] == Key) return At;
                        }
                    };
                    for (size_t I = 0; I < Files.size(); ++I) {
                        const auto At = Find(Files[I]);
                        if (Slots[At] == UINT32_MAX) Slots[At] = uint32_t(I);
                    }
                    // 기본 행의 순위는 요청한 열의 정렬 배열 안 위치다(하드 링크는 앞선 행). 기본 행은 짝수 2(P+1),
                    // 그 앞에 끼어드는 델타 행은 홀수 2P+1이라 같은 자리의 기본 행보다 앞선다.
                    const auto Count = size_t(Index.Count());
                    const auto Sorted = Index.Sorted(Column);
                    const bool Lookup = Path == ContentRankPath::Lookup || (Path == ContentRankPath::Auto && Files.size() * LookupRatio <= Count);
                    if (Lookup) {
                        // 후보가 적으면 이름 색인 행을 처음부터 훑지 않는다. 1) 후보마다 파일 키로 기본 행을 찾아 (행, 후보 번호)를 모으고
                        // 행 비트맵(행 337만 개 = 420 KB, 캐시에 들어감)에 표시한다. 2) 정렬 배열을 훑으며 비트맵만 보고, 표시된 행이면
                        // 후보 번호를 이분 탐색한다. 표시한 행을 모두 만나면 멈춘다.
                        std::vector<std::pair<quint32, uint32_t>> Marked;
                        Marked.reserve(Files.size());
                        for (size_t I = 0; I < Files.size(); ++I) {
                            const auto Key = Files[I];
                            if (Slots[Find(Key)] != uint32_t(I) || View->changes_.contains(Key)) continue;
                            for (const auto Row : Index.Find(Key)) {
                                if (Row >= Count || (Index.Attributes(Row) & FILE_ATTRIBUTE_DIRECTORY) || View->hidden_.contains(Row)) continue;
                                Marked.push_back({Row, uint32_t(I)});
                            }
                        }
                        std::sort(Marked.begin(), Marked.end());
                        std::vector<quint64> Bits((Count + 63) / 64);
                        for (const auto& Item : Marked) Bits[Item.first >> 6] |= quint64(1) << (Item.first & 63);
                        auto Left = Marked.size();
                        for (size_t P = 0; P < Sorted.size() && Left; ++P) {
                            const auto Row = Sorted[P];
                            if (Row >= Count || !((Bits[Row >> 6] >> (Row & 63)) & 1)) continue;
                            const auto It = std::lower_bound(Marked.begin(), Marked.end(), std::pair<quint32, uint32_t>{Row, 0});
                            for (auto At = It; At != Marked.end() && At->first == Row; ++At, --Left) {
                                auto& Rank = Ranks[At->second];
                                if (Rank == UINT64_MAX) Rank = 2 * (quint64(P) + 1);
                            }
                        }
                    } else {
                        // 1) 이름 색인 행을 번호 순서로 훑어(파일 키를 순서대로 읽음) 후보인 행에 후보 번호를 적는다.
                        std::vector<uint32_t> RowCandidate(Count, UINT32_MAX);
                        for (size_t I = 0; I < Count; ++I) {
                            if (Index.Attributes(quint32(I)) & FILE_ATTRIBUTE_DIRECTORY) continue;
                            const auto Key = Index.FileId(quint32(I));
                            const auto Slot = Slots[Find(Key)];
                            if (Slot != UINT32_MAX && !View->changes_.contains(Key) && !View->hidden_.contains(quint32(I))) RowCandidate[I] = Slot;
                        }
                        // 2) 요청한 열의 정렬 배열을 한 번 훑어 위치를 순위로 준다.
                        for (size_t P = 0; P < Sorted.size(); ++P) {
                            const auto Row = Sorted[P];
                            if (Row >= Count || RowCandidate[Row] == UINT32_MAX) continue;
                            auto& Rank = Ranks[RowCandidate[Row]];
                            if (Rank == UINT64_MAX) Rank = 2 * (quint64(P) + 1);
                        }
                    }
                    // 3) 델타 행(이름 색인 기본 파일 뒤의 변경)은 정렬 배열 안 삽입 위치(홀수)로 준다.
                    for (auto It = View->changes_.cbegin(); It != View->changes_.cend(); ++It) {
                        if (!It.value()) continue;
                        const auto Slot = Slots[Find(It.key())];
                        if (Slot == UINT32_MAX) continue;
                        const auto& Target = *It.value();
                        const auto At = std::lower_bound(Sorted.begin(), Sorted.end(), Target, [&](quint32 I, const SearchRow& Value) {
                            return order::Less(Index.Row(I), Value, Column);
                        });
                        Ranks[Slot] = 2 * quint64(At - Sorted.begin()) + 1;
                    }
                    for (size_t I = 0; I < Files.size(); ++I) {
                        const auto First = Slots[Find(Files[I])];
                        if (First != uint32_t(I)) Ranks[I] = Ranks[First];
                    }
                    if (Descending)
                        for (auto& Rank : Ranks) if (Rank != UINT64_MAX) Rank = UINT64_MAX - 1 - Rank;
                    return true;
                };
            }
        private:
            // 후보 수 × 이 값이 이름 색인 행 수 이하이면 Lookup 길로 간다(D: 실측으로 정함).
            static constexpr size_t LookupRatio = 64;
            std::shared_ptr<const VolumeView> view_;
            ContentRankPath path_;
        };
    }

    std::shared_ptr<const ContentNames> ContentNamesOf(const std::shared_ptr<const VolumeView>& View, ContentRankPath Path)
    {
        return View && View->base_ ? std::make_shared<ViewNames>(View, Path) : nullptr;
    }
}
