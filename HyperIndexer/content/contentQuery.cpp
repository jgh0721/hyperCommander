#include "stdafx.h"
#include "contentQuery.hpp"

/// 모듈
#include "textNormalize.hpp"

/// 고유 라이브러리
#include "UniqueLibs/koreanSearchPattern.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <algorithm>
#include <array>
#include <bit>

namespace hc::index::content
{
    namespace
    {
        bool cancelled(const std::atomic_bool* Cancel)
        {
            return Cancel && Cancel->load(std::memory_order_relaxed);
        }

        std::optional<Candidates> prefixCandidates(const QueryIndex& Index, const QueryPlan& Plan, const std::atomic_bool* Cancel)
        {
            // 같은 문서가 접두 범위 내 여러 키에 나오므로 비트 벡터에서 합집합을 구한다.
            std::vector<bool> Seen(Index.DocumentCount());
            Postings List;
            const bool Ok = Index.VisitKeys(Plan.terms_.front().key_, Plan.prefixEnd_, [&](Gram Key) {
                if (cancelled(Cancel) || !Index.ReadPostings(Key, List)) return false;
                for (auto Row : List) Seen[Row.document_] = true;
                return true;
            });
            if (!Ok) return std::nullopt;
            Candidates Result;
            for (size_t I = 0; I < Seen.size(); ++I)
                if (Seen[I]) Result.documents_.push_back(DocumentId(I));
            Result.exact_ = !Plan.boundaryPattern_ || Result.documents_.empty();
            return Result;
        }

        uint8_t startMask(Posting Row, const QueryGram& Term)
        {
            if (Term.following_ && !(Row.mask_ & Term.following_)) return 0;
            // 모든 위치 마스크를 질의 시작 위치 기준으로 돌려서 하나의 교집합으로 거른다.
            return std::rotr(uint8_t(Row.mask_), int(Term.position_ & 7));
        }

        std::optional<bool> adjacentPositions(const QueryIndex& Index, const QueryPlan& Plan, DocumentId Document,
            std::vector<uint32_t>& Starts, std::vector<uint32_t>& Positions)
        {
            if (!Index.ReadPositions(Plan.terms_.front().key_, Document, Starts)) return std::nullopt;
            for (size_t I = 1; I < Plan.terms_.size() && !Starts.empty(); ++I) {
                const auto& Term = Plan.terms_[I];
                if (!Index.ReadPositions(Term.key_, Document, Positions)) return std::nullopt;
                size_t At = 0, Write = 0;
                for (auto Start : Starts) {
                    const auto Want = uint64_t(Start) + Term.position_;
                    while (At < Positions.size() && Positions[At] < Want) ++At;
                    if (At == Positions.size()) break;
                    if (Positions[At] == Want) Starts[Write++] = Start;
                }
                Starts.resize(Write);
            }
            return !Starts.empty();
        }
    }

    ContentBoundary TakeBoundary(QString& Query)
    {
        if (Query.startsWith(QLatin1String("startwith:"), Qt::CaseInsensitive)) {
            Query.remove(0, 10);
            return ContentBoundary::WordStart;
        }
        if (Query.startsWith(QLatin1String("endwith:"), Qt::CaseInsensitive)) {
            Query.remove(0, 8);
            return ContentBoundary::WordEnd;
        }
        return ContentBoundary::None;
    }

    SnippetRow Excerpt(QStringView Text, const QueryPlan& Plan, const std::atomic_bool& Cancel)
    {
        if (Cancel || Plan.text_.isEmpty()) return {};
        SnippetRow Row;
        const auto Hit = [&](qsizetype Start, qsizetype End) {
            if (Row.hits_++) return;
            // Main.snippet: 앞 6, 뒤 40. 잘리는 경계에서 서로게이트 쌍을 나누지 않는다.
            auto A = std::max<qsizetype>(0, Start - 6);
            auto B = std::min(Text.size(), End + 40);
            if (A && Text[A].isLowSurrogate()) ++A;
            if (B < Text.size() && Text[B].isLowSurrogate()) --B;
            if (A) Row.text_ += u'…';
            Row.start_ = quint32(Start - A + Row.text_.size());
            Row.length_ = quint32(End - Start);
            Row.text_ += Text.sliced(A, B - A);
            if (B < Text.size()) Row.text_ += u'…';
        };
        if (Plan.boundaryPattern_) {
            auto Matches = Plan.boundaryPattern_->globalMatchView(Text);
            while (!Cancel && Matches.hasNext()) {
                const auto Match = Matches.next();
                Hit(Match.capturedStart(), Match.capturedEnd());
            }
        } else {
            // 정규화된 본문에서 초성 대체는 한 UTF-16 단위 대 한 단위다.
            const auto N = Plan.text_.size();
            for (qsizetype I = 0; !Cancel && I + N <= Text.size();) {
                if (Plan.initialPattern_.empty()) {
                    I = Text.indexOf(Plan.text_, I);
                    if (I < 0) break;
                } else if (!std::equal(Plan.text_.cbegin(), Plan.text_.cend(), Text.cbegin() + I, [](QChar Want, QChar Actual) {
                    return Want == Actual || (IsInitial(Want.unicode()) && InitialOf(Actual.unicode()) == Want.unicode());
                })) {
                    ++I;
                    continue;
                }
                Hit(I, I + N);
                I += N;
            }
        }
        return Cancel || Row.text_.size() > wire::MaxSnippetPhrase + 48 || !wire::ValidSnippet(Row) ? SnippetRow{} : Row;
    }

    QueryPlan PlanQuery(QStringView Input, ContentBoundary Boundary)
    {
        QueryPlan Plan;
        Plan.text_ = NormalizeText(Input);
        const auto Points = Plan.text_.toUcs4();
        if (Points.isEmpty()) return Plan;
        const bool WithInitials = std::any_of(Points.begin(), Points.end(), IsInitial);
        const bool ContainsSyllable = std::any_of(Points.begin(), Points.end(), [](CodePoint Character) {
            return Character >= 0xac00 && Character <= 0xd7a3;
        });
        if (WithInitials) Plan.initialPattern_.assign(Points.begin(), Points.end());
        const auto Width = std::min<qsizetype>(3, Points.size());
        const bool Prefix = Width == 1 || (Width == 2 && !std::all_of(Points.begin(), Points.end(), IsHangul));
        bool EveryTermHasPositions = true;
        for (qsizetype I = 0; I <= Points.size() - Width; ++I) {
            const auto Window = std::span(Points.constData() + I, size_t(Width));
            const bool UseInitial = std::any_of(Window.begin(), Window.end(), IsInitial);
            EveryTermHasPositions &= UseInitial;
            std::array<CodePoint, 3> KeyPoints{};
            for (size_t J = 0; J < Window.size(); ++J)
                KeyPoints[J] = UseInitial ? InitialOf(Window[J]) : Window[J];
            const auto Key = MakeGram(std::span(KeyPoints).first(Window.size()), UseInitial);
            const auto Following = !WithInitials && I + Width < Points.size() ? NextCharacterBit(Points[I + Width]) : uint16_t{};
            Plan.terms_.push_back({Key, uint32_t(I), Following});
        }
        if (Prefix) Plan.prefixEnd_ = PrefixEnd(Plan.terms_.front().key_, Width);
        Plan.exactPositions_ = WithInitials && EveryTermHasPositions && !ContainsSyllable && Plan.terms_.size() > 1;
        Plan.verifyText_ = (WithInitials && ContainsSyllable) || (Plan.terms_.size() > 1 && !Plan.exactPositions_);
        if (Boundary != ContentBoundary::None) {
            // v1과 같은 낱말 경계를 토큰 후보의 본문 확인에서 적용한다.
            auto Pattern = quickfind::KoreanSearchPattern(Plan.text_, QStringLiteral("contains"));
            if (Boundary == ContentBoundary::WordStart) Pattern = QStringLiteral("(?<![^\\s\\p{P}])(?:") + Pattern + ')';
            if (Boundary == ContentBoundary::WordEnd) Pattern = "(?:" + Pattern + QStringLiteral(")(?![^\\s\\p{P}])");
            Plan.boundaryPattern_.emplace(std::move(Pattern));
            Plan.verifyText_ = true;
        }
        return Plan;
    }

    std::optional<Candidates> FindCandidates(const QueryIndex& Index, const QueryPlan& Plan, const std::atomic_bool* Cancel)
    {
        if (cancelled(Cancel)) return std::nullopt;
        if (Plan.terms_.empty()) return Candidates{};
        if (Plan.prefixEnd_) return prefixCandidates(Index, Plan, Cancel);

        struct Ranked { DocumentId count_; const QueryGram* term_; };
        std::vector<Ranked> Sorted;
        Sorted.reserve(Plan.terms_.size());
        for (const auto& Term : Plan.terms_) {
            const auto Count = Index.PostingCount(Term.key_);
            if (!Count) return Candidates{};
            Sorted.push_back({Count, &Term});
        }
        std::sort(Sorted.begin(), Sorted.end(), [](Ranked A, Ranked B) { return A.count_ < B.count_; });

        Postings Found, List;
        if (!Index.ReadPostings(Sorted.front().term_->key_, Found)) return std::nullopt;
        for (auto& Row : Found) Row.mask_ = startMask(Row, *Sorted.front().term_);
        for (size_t I = 1; I < Sorted.size() && !Found.empty(); ++I) {
            const auto& Term = *Sorted[I].term_;
            if (cancelled(Cancel) || !Index.ReadPostings(Term.key_, List)) return std::nullopt;
            size_t Read = 0, Write = 0;
            for (auto Row : Found) {
                while (Read < List.size() && List[Read].document_ < Row.document_) ++Read;
                if (Read == List.size()) break;
                if (List[Read].document_ != Row.document_) continue;
                Row.mask_ &= startMask(List[Read], Term);
                if (Row.mask_) Found[Write++] = Row;
            }
            Found.resize(Write);
        }
        Candidates Result;
        Result.documents_.reserve(Found.size());
        std::vector<uint32_t> Starts, Positions;
        for (auto Row : Found) {
            if (cancelled(Cancel)) return std::nullopt;
            if (!Row.mask_) continue;
            if (Plan.exactPositions_) {
                const auto Exact = adjacentPositions(Index, Plan, Row.document_, Starts, Positions);
                if (!Exact) return std::nullopt;
                if (!*Exact) continue;
            }
            Result.documents_.push_back(Row.document_);
        }
        Result.exact_ = !Plan.verifyText_ || Result.documents_.empty();
        return Result;
    }

    std::optional<bool> ConfirmCandidate(const QueryIndex& Index, const QueryPlan& Plan, DocumentId Id)
    {
        const auto Text = Index.ReadBody(Id);
        if (!Text) return std::nullopt;
        return MatchCandidate(*Text, Plan);
    }

    bool MatchCandidate(QStringView Text, const QueryPlan& Plan)
    {
        if (Plan.boundaryPattern_) return Plan.boundaryPattern_->matchView(Text).hasMatch();
        if (Plan.initialPattern_.empty()) return Text.contains(Plan.text_);
        const auto Points = Text.toUcs4();
        const auto Match = std::search(Points.begin(), Points.end(), Plan.initialPattern_.begin(), Plan.initialPattern_.end(),
            [](CodePoint Actual, CodePoint Want) { return Actual == Want || (IsInitial(Want) && InitialOf(Actual) == Want); });
        return Match != Points.end();
    }

    std::optional<QueryPage> VerifyPage(const QueryIndex& Index, const QueryPlan& Plan, const Candidates& Hits,
        uint64_t Offset, uint32_t Limit, const std::atomic_bool* Cancel)
    {
        if (cancelled(Cancel)) return std::nullopt;
        QueryPage Page{{}, Hits.documents_.size(), !Hits.exact_};
        if (!Limit) return Page;
        if (Hits.exact_) {
            const auto Start = std::min<uint64_t>(Offset, Hits.documents_.size());
            const auto End = Start + std::min<uint64_t>(Limit, Hits.documents_.size() - Start);
            Page.rows_.assign(Hits.documents_.begin() + ptrdiff_t(Start), Hits.documents_.begin() + ptrdiff_t(End));
            return Page;
        }
        uint64_t Matched = 0;
        for (auto Id : Hits.documents_) {
            if (cancelled(Cancel)) return std::nullopt;
            const auto Exact = ConfirmCandidate(Index, Plan, Id);
            if (!Exact) return std::nullopt;
            if (!*Exact) continue;
            if (Matched++ < Offset) continue;
            Page.rows_.push_back(Id);
            if (Page.rows_.size() == Limit) return Page;
        }
        Page.approximate_ = false;
        Page.count_ = Matched;
        return Page;
    }

    std::optional<uint64_t> CountExact(const QueryIndex& Index, const QueryPlan& Plan, const Candidates& Hits,
        const std::atomic_bool* Cancel)
    {
        if (cancelled(Cancel)) return std::nullopt;
        if (Hits.exact_) return Hits.documents_.size();
        uint64_t Count = 0;
        for (auto Id : Hits.documents_) {
            if (cancelled(Cancel)) return std::nullopt;
            const auto Exact = ConfirmCandidate(Index, Plan, Id);
            if (!Exact) return std::nullopt;
            Count += *Exact;
        }
        return Count;
    }
}
