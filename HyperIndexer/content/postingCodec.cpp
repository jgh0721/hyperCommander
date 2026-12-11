#include "stdafx.h"
#include "postingCodec.hpp"

/// 모듈
#include "contentFormat.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QtEndian>
#include <bit>
#include <limits>
#include <utility>

namespace hc::index::content
{
    namespace
    {
        constexpr auto Step = format::PostingSkipInterval;
        constexpr auto SkipBytes = sizeof(uint32_t) * 2;

        template<typename T>
        void appendLe(QByteArray& Bytes, T Value)
        {
            const auto Encoded = qToLittleEndian(Value);
            Bytes.append(reinterpret_cast<const char*>(&Encoded), sizeof(Encoded));
        }

        struct PostingView
        {
            QByteArrayView ids_;
            QByteArrayView masks_;
            QByteArrayView skips_;
        };

        std::optional<PostingView> view(QByteArrayView Bytes, uint32_t Count, uint32_t Documents, bool Bitmap)
        {
            if (!Count || Count > Documents) return std::nullopt;
            const auto Masks = qsizetype(Count) * sizeof(uint16_t);
            const auto Skips = qsizetype((Count - 1) / Step) * SkipBytes;
            if (quint64(Bytes.size()) <= Masks + Skips) return std::nullopt;
            const auto Ids = qsizetype(Bytes.size() - Masks - Skips);
            if (Bitmap && Ids != (quint64(Documents) + 7) / 8) return std::nullopt;
            return PostingView{Bytes.first(Ids), Bytes.sliced(Ids, Masks), Bytes.last(Skips)};
        }

        bool nextId(const char*& Data, const char* End, bool First, uint32_t& Id, uint32_t Documents)
        {
            uint64_t Difference = 0;
            if (!ReadVarint(Data, End, Difference) || (!First && !Difference) || Difference >= Documents
                || uint64_t(Id) + Difference >= Documents) return false;
            Id += uint32_t(Difference);
            return true;
        }
    }

    void AppendVarint(QByteArray& Bytes, uint64_t Value)
    {
        char Buffer[10];
        auto* Out = Buffer;
        while (Value >= 128) {
            *Out++ = char((Value & 127) | 128);
            Value >>= 7;
        }
        *Out++ = char(Value);
        Bytes.append(Buffer, Out - Buffer);
    }

    bool ReadVarint(const char*& Data, const char* End, uint64_t& Value)
    {
        Value = 0;
        for (unsigned Shift = 0; Shift < 64 && Data != End; Shift += 7) {
            const auto Byte = static_cast<unsigned char>(*Data++);
            if (Shift == 63 && Byte > 1) return false;
            Value |= uint64_t(Byte & 127) << Shift;
            if (!(Byte & 128)) return true;
        }
        return false;
    }

    std::optional<EncodedPostings> EncodePostings(std::span<const Posting> Rows, DocumentId Documents)
    {
        if (Rows.empty() || Rows.size() > Documents) return std::nullopt;
        const bool Bitmap = Rows.size() * 8 >= Documents;
        QByteArray Ids, Masks, Skips;
        if (Bitmap) Ids.resize((quint64(Documents) + 7) / 8, 0);
        else Ids.reserve(Rows.size());
        Masks.reserve(Rows.size() * sizeof(uint16_t));
        Skips.reserve((Rows.size() - 1) / Step * SkipBytes);
        uint32_t Previous = 0;
        for (size_t I = 0; I < Rows.size(); ++I) {
            const auto [Id, Mask] = Rows[I];
            if (Id >= Documents || (I && Id <= Previous) || !(Mask & 255)) return std::nullopt;
            if (Bitmap) Ids.data()[Id >> 3] |= char(1 << (Id & 7));
            else AppendVarint(Ids, Id - Previous);
            appendLe(Masks, Mask);
            if (I && I % Step == 0) {
                if (quint64(Ids.size()) > UINT32_MAX) return std::nullopt;
                appendLe(Skips, Id);
                appendLe(Skips, Bitmap ? uint32_t{} : uint32_t(Ids.size()));
            }
            Previous = Id;
        }
        Ids += Masks;
        Ids += Skips;
        return EncodedPostings{std::move(Ids), Bitmap};
    }

    bool DecodePostings(QByteArrayView Bytes, DocumentId Count, DocumentId Documents, bool Bitmap, Postings& Output)
    {
        Output.clear();
        const auto View = view(Bytes, Count, Documents, Bitmap);
        if (!View) return false;
        Output.reserve(Count);
        const auto Add = [&](uint32_t Id) {
            if (Output.size() == Count || Id >= Documents) return false;
            const auto Mask = qFromLittleEndian<uint16_t>(View->masks_.data() + Output.size() * sizeof(uint16_t));
            if (!(Mask & 255)) return false;
            Output.push_back({Id, Mask});
            return true;
        };
        if (Bitmap) {
            uint32_t First = 0;
            for (auto Bits : View->ids_) {
                auto Active = static_cast<unsigned char>(Bits);
                while (Active) {
                    if (!Add(First + std::countr_zero(Active))) return false;
                    Active &= Active - 1;
                }
                First += 8;
            }
        } else {
            auto Data = View->ids_.data();
            const auto End = View->ids_.end();
            uint32_t Id = 0;
            for (uint32_t I = 0; I < Count; ++I)
                if (!nextId(Data, End, !I, Id, Documents) || !Add(Id)) return false;
            if (Data != End) return false;
        }
        return Output.size() == Count;
    }

    std::optional<uint32_t> PostingOrdinal(QByteArrayView Bytes, DocumentId Count, DocumentId Documents, bool Bitmap, DocumentId Want)
    {
        const auto View = view(Bytes, Count, Documents, Bitmap);
        if (!View || Want >= Documents) return std::nullopt;
        const auto Skips = uint32_t(View->skips_.size() / SkipBytes);
        uint32_t Lo = 0, Hi = Skips;
        while (Lo < Hi) {
            const auto Middle = Lo + (Hi - Lo) / 2;
            const auto Id = qFromLittleEndian<uint32_t>(View->skips_.data() + Middle * SkipBytes);
            if (Id <= Want) Lo = Middle + 1;
            else Hi = Middle;
        }
        uint32_t Ordinal = Lo * Step;
        auto Data = View->ids_.data();
        uint32_t Id = 0;
        if (Lo) {
            const auto Skip = View->skips_.data() + (Lo - 1) * SkipBytes;
            Id = qFromLittleEndian<uint32_t>(Skip);
            const auto Offset = qFromLittleEndian<uint32_t>(Skip + sizeof(Id));
            if (Id >= Documents || Id > Want || Offset > View->ids_.size()) return std::nullopt;
            if (Id == Want) return Ordinal;
            ++Ordinal;
            Data += Offset;
        }
        if (Bitmap) {
            const auto Last = Want >> 3;
            const auto LastBits = static_cast<unsigned char>(View->ids_.at(Last));
            if (!(LastBits & (1u << (Want & 7)))) return std::nullopt;
            const uint32_t Start = Lo ? Id + 1 : 0;
            for (uint32_t I = Start >> 3; I <= Last; ++I) {
                auto Bits = static_cast<unsigned char>(View->ids_.at(I));
                if (I == Start >> 3) Bits &= static_cast<unsigned char>(255u << (Start & 7));
                if (I == Last) Bits &= static_cast<unsigned char>((1u << (Want & 7)) - 1);
                Ordinal += std::popcount(Bits);
            }
            return Ordinal < Count ? std::optional(Ordinal) : std::nullopt;
        }
        for (; Ordinal < Count; ++Ordinal) {
            if (!nextId(Data, View->ids_.end(), !Ordinal, Id, Documents) || Id > Want) return std::nullopt;
            if (Id == Want) return Ordinal;
        }
        return std::nullopt;
    }

    void PositionWriter::Append(std::span<const uint32_t> Positions)
    {
        if (rows_ && rows_ % Step == 0) appendLe(skips_, uint64_t(bytes_.size()));
        ++rows_;
        AppendVarint(bytes_, Positions.size());
        uint32_t Previous = 0;
        for (auto Position : Positions) {
            AppendVarint(bytes_, Position - Previous);
            Previous = Position;
        }
    }

    QByteArray PositionWriter::Finish()
    {
        bytes_ += skips_;
        skips_.clear();
        rows_ = 0;
        return std::exchange(bytes_, {});
    }

    bool DecodePositions(QByteArrayView Bytes, uint32_t Count, uint32_t Ordinal, std::vector<uint32_t>& Output)
    {
        Output.clear();
        if (Ordinal >= Count) return false;
        const auto Table = qsizetype((Count - 1) / Step) * sizeof(uint64_t);
        if (quint64(Bytes.size()) <= Table) return false;
        const auto End = Bytes.end() - Table;
        const auto Block = Ordinal / Step;
        const auto Offset = Block ? qFromLittleEndian<uint64_t>(End + (Block - 1) * sizeof(uint64_t)) : 0;
        if (Offset >= quint64(End - Bytes.data())) return false;
        auto Data = Bytes.data() + Offset;
        for (auto Row = Block * Step; Row <= Ordinal; ++Row) {
            uint64_t Positions = 0;
            if (!ReadVarint(Data, End, Positions) || !Positions || Positions > quint64(End - Data)) return false;
            uint64_t At = 0;
            for (uint64_t I = 0; I < Positions; ++I) {
                uint64_t Delta = 0;
                if (!ReadVarint(Data, End, Delta) || Delta > UINT32_MAX - At || (I && !Delta)) return false;
                At += Delta;
                if (Row == Ordinal) Output.push_back(uint32_t(At));
            }
        }
        return true;
    }

    bool VisitEncodedPositionRows(QByteArrayView Bytes, uint32_t Count, const std::function<bool(uint32_t, QByteArrayView)>& Visit)
    {
        if (!Count) return false;
        const auto Table = qsizetype((Count - 1) / Step) * sizeof(uint64_t);
        if (Bytes.size() <= Table) return false;
        auto Data = Bytes.data();
        const auto End = Bytes.end() - Table;
        for (uint32_t Row = 0; Row < Count; ++Row) {
            if (Row && Row % Step == 0
                && qFromLittleEndian<uint64_t>(End + (Row / Step - 1) * sizeof(uint64_t)) != uint64_t(Data - Bytes.data()))
                return false;
            const auto Start = Data;
            uint64_t Positions = 0;
            if (!ReadVarint(Data, End, Positions) || !Positions || Positions > quint64(End - Data)) return false;
            uint64_t At = 0;
            for (uint64_t I = 0; I < Positions; ++I) {
                uint64_t Delta = 0;
                if (!ReadVarint(Data, End, Delta) || Delta > UINT32_MAX - At || (I && !Delta)) return false;
                At += Delta;
            }
            if (!Visit(Row, QByteArrayView(Start, Data - Start))) return false;
        }
        return Data == End;
    }
}
