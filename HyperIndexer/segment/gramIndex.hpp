#pragma once
#include "UniqueLibs/koreanSearchPattern.hpp"
#include <QHash>
#include <QSet>
#include <span>
#include <optional>
#include <algorithm>
#include <vector>

namespace hc::index
{
    inline constexpr quint32 GramBlockSize = 128;
    inline constexpr quint32 InitialPairTag = 2u << 24;
    struct PostingRange { quint32 key_, start_, end_; };

    inline void VisitGrams(QByteArrayView Text, quint32 Tag, auto&& Visit)
    {
        quint32 Key = 0;
        for (qsizetype I = 0; I < Text.size(); ++I) {
            Key = ((Key << 8) | quint8(Text[I])) & 0xffffff;
            if (I >= 2) Visit(Tag | Key);
        }
    }
    inline QByteArray Initials(const QString& Text)
    {
        QByteArray Key;
        for (const auto Ch : Text) {
            const auto C = Ch.unicode();
            const int Index = C >= 0xac00 && C <= 0xd7a3 ? (C - 0xac00) / 588 : quickfind::ChoseongIndex(Ch);
            Key.append(char(Index + 1));
        }
        return Key;
    }
    class GramBuilder
    {
    public:
        void Add(const QString& Name)
        {
            const auto Folded = Name.normalized(QString::NormalizationForm_C).toCaseFolded();
            VisitGrams(Folded.toUtf8(), 0, [&](quint32 Key) { keys_.insert(Key); });
            const auto Cho = Initials(Folded);
            if (Cho.count(char(0)) != Cho.size()) {
                VisitGrams(Cho, 1u << 24, [&](quint32 Key) { keys_.insert(Key); });
                for (qsizetype I = 1; I < Cho.size(); ++I) {
                    if (Cho[I - 1] && Cho[I]) keys_.insert(InitialPairTag | (quint32(quint8(Cho[I - 1])) << 8) | quint8(Cho[I]));
                }
            }
        }
        void FinishBlock(quint32 Block)
        {
            for (auto Key : std::as_const(keys_)) {
                auto& Item = lists_[Key];
                quint32 Delta = Block - Item.last_;
                while (Delta >= 128) {
                    Item.bytes_.append(char((Delta & 127) | 128));
                    Delta >>= 7;
                }
                Item.bytes_.append(char(Delta));
                Item.last_ = Block;
            }
            keys_.clear();
        }
        bool Pack(std::vector<PostingRange>& Dict, QByteArray& Data)
        {
            auto Keys = lists_.keys();
            std::sort(Keys.begin(), Keys.end());
            for (const auto Key : Keys) {
                auto It = lists_.find(Key);
                if (quint64(Data.size()) + It->bytes_.size() > UINT32_MAX) return false;
                const auto Start = quint32(Data.size());
                Data.append(It->bytes_);
                Dict.push_back({Key, Start, quint32(Data.size())});
                lists_.erase(It);
            }
            return true;
        }
    private:
        struct Posting { quint32 last_ = 0; QByteArray bytes_; };
        QHash<quint32, Posting> lists_;
        QSet<quint32> keys_;
    };

    // Intersect selective required grams. The full matcher still verifies the resulting blocks.
    inline std::optional<std::vector<quint32>> CandidateBlocks(const QString& Text, const QString& Match,
        std::span<const PostingRange> Dict, QByteArrayView Data, size_t Entries)
    {
        const auto Folded = Text.normalized(QString::NormalizationForm_C).toCaseFolded();
        if (Folded.isEmpty()) return {};
        const PostingRange* Best = nullptr;
        const PostingRange* Second = nullptr;
        bool Absent = false;
        const auto Select = [&](quint32 Key) {
            auto It = std::lower_bound(Dict.begin(), Dict.end(), Key, [](const PostingRange& Item, quint32 K) { return Item.key_ < K; });
            if (It == Dict.end() || It->key_ != Key) Absent = true;
            else if (&*It != Best && &*It != Second) {
                if (!Best || It->end_ - It->start_ < Best->end_ - Best->start_) {
                    Second = Best; Best = &*It;
                } else if (!Second || It->end_ - It->start_ < Second->end_ - Second->start_) Second = &*It;
            }
        };
        if (Match.startsWith("korean:")) {
            // A composing final syllable can split into two. Only committed initials constrain candidates.
            if (Match.count(':') > 1) return {};
            const auto Cho = Initials(Folded);
            if (Cho.contains(char(0))) {
                // The Korean matcher also accepts ordinary input. Literal ASCII
                // runs still constrain its matches, even in mixed-script names.
                QByteArray Literal;
                for (const auto Ch : Folded) {
                    const auto C = Ch.unicode();
                    // Both the stored NFC/folded name and a literal s use 's' for
                    // the Unicode long s (ſ). Keep this gram for terms like "ost".
                    if (C >= 0x20 && C < 0x7f && C != 'i' && C != 'k') Literal.append(char(C));
                    else { VisitGrams(Literal, 0, Select); Literal.clear(); }
                }
                VisitGrams(Literal, 0, Select);
            }
            // Older segments lack pair postings. Keep their ordinary scan for two initials.
            else if (Cho.size() == 2 && !Dict.empty() && Dict.back().key_ >= InitialPairTag)
                Select(InitialPairTag | (quint32(quint8(Cho[0])) << 8) | quint8(Cho[1]));
            else VisitGrams(Cho, 1u << 24, Select);
        } else {
            VisitGrams(Folded.toUtf8(), 0, Select);
        }
        if (Absent) return std::vector<quint32>{};
        if (!Best) return {};
        const auto Decode = [&](const PostingRange& Range) -> std::optional<std::vector<quint32>> {
            if (Range.start_ > Range.end_ || Range.end_ > Data.size()) return {};
            std::vector<quint32> Result;
            quint64 Block = 0, Delta = 0;
            unsigned Shift = 0;
            for (const auto C : Data.sliced(Range.start_, Range.end_ - Range.start_)) {
                if (Shift > 28) return {};
                Delta |= quint64(quint8(C) & 127) << Shift;
                if (quint8(C) & 128) { Shift += 7; continue; }
                Block += Delta;
                if (Block * GramBlockSize >= Entries || (!Result.empty() && Block <= Result.back())) return {};
                Result.push_back(quint32(Block));
                Delta = Shift = 0;
            }
            if (Shift) return {};
            return Result;
        };
        auto Result = Decode(*Best);
        if (Result && Second && Second->end_ - Second->start_ <= 4ULL * (Best->end_ - Best->start_)) {
            if (const auto Other = Decode(*Second)) {
                std::vector<quint32> Both;
                std::set_intersection(Result->begin(), Result->end(), Other->begin(), Other->end(), std::back_inserter(Both));
                return Both;
            }
        }
        return Result;
    }
}
