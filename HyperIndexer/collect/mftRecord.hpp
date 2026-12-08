#pragma once
#include <QByteArray>
#include <QString>
#include <bit>
#include <cstring>
#include <vector>

namespace hc::index::ntfs
{
    struct Attribute {
        quint32 type_{};
        QByteArrayView bytes_;
        QByteArrayView value_;
        bool resident_{};
        bool named_{};
    };

    template<typename T> T Field(QByteArrayView Bytes, qsizetype At)
    {
        T Value{};
        if (At >= 0 && Bytes.size() >= qsizetype(sizeof(T)) && At <= Bytes.size() - qsizetype(sizeof(T)))
            std::memcpy(&Value, Bytes.data() + At, sizeof(T));
        return Value;
    }

    inline bool Fixup(QByteArray& Record)
    {
        const QByteArrayView Bytes(Record);
        if (Bytes.size() < 48 || !Bytes.startsWith("FILE")) return false;
        const auto Offset = Field<quint16>(Bytes, 4), Count = Field<quint16>(Bytes, 6);
        if (Count < 2 || Offset < 8 || (Offset & 1) || Offset + Count * 2 > Bytes.size()
            || Bytes.size() % (Count - 1)) return false;
        const auto Sector = Bytes.size() / (Count - 1);
        if (Sector < 512 || Sector > 65536 || Offset + Count * 2 > Sector - 2) return false;
        const auto Signature = Field<quint16>(Bytes, Offset);
        for (unsigned I = 1; I < Count; ++I) {
            const auto Tail = Sector * I - 2;
            if (Field<quint16>(Bytes, Tail) != Signature) return false;
            const auto Original = Field<quint16>(Bytes, Offset + 2 * I);
            std::memcpy(Record.data() + Tail, &Original, 2);
        }
        return true;
    }

    template<class Visit> bool Attributes(QByteArrayView Bytes, Visit&& Visitor)
    {
        if (Bytes.size() < 48 || !Bytes.startsWith("FILE")) return false;
        const auto Used = Field<quint32>(Bytes, 24);
        quint32 At = Field<quint16>(Bytes, 20);
        if (Used > Bytes.size() || At < 42 || At >= Used || (At & 7)) return false;
        while (Used - At >= 4) {
            const auto Type = Field<quint32>(Bytes, At);
            if (Type == UINT32_MAX) return true;
            const auto Length = Field<quint32>(Bytes, At + 4);
            if (Length < 24 || Length > Used - At || (Length & 7)) return false;
            const auto Span = Bytes.sliced(At, Length);
            const auto Form = Field<quint8>(Span, 8);
            Attribute Item{Type, Span, {}, Form == 0, Span[9] != 0};
            if (Form > 1 || (Form && Length < 64)) return false;
            if (!Form) {
                const auto Size = Field<quint32>(Span, 16);
                const auto Start = Field<quint16>(Span, 20);
                if (Start < 24 || Start > Length || Size > Length - Start) return false;
                Item.value_ = Span.sliced(Start, Size);
            }
            if (!Visitor(Item)) return false;
            At += Length;
        }
        return false;
    }

    struct Extent { quint64 first_, disk_, count_; };
    inline bool AppendRuns(const Attribute& Item, quint64 VolumeClusters, std::vector<Extent>& Out)
    {
        const auto Start = Field<quint16>(Item.bytes_, 32);
        if (Item.resident_ || Start < 64 || Start >= Item.bytes_.size()) return false;
        auto Runs = Item.bytes_.sliced(Start);
        auto Vcn = Field<quint64>(Item.bytes_, 16);
        const auto Last = Field<quint64>(Item.bytes_, 24);
        qint64 Lcn = 0;
        while (!Runs.empty()) {
            const auto Header = quint8(Runs.front());
            if (!Header) return Last != UINT64_MAX && Vcn == Last + 1;
            const unsigned Sizes = Header & 15, Offsets = Header >> 4;
            if (!Sizes || Sizes > 8 || !Offsets || Offsets > 8 || Runs.size() < 1 + Sizes + Offsets) return false;
            quint64 Count = 0, Bits = 0;
            std::memcpy(&Count, Runs.data() + 1, Sizes);
            std::memcpy(&Bits, Runs.data() + 1 + Sizes, Offsets);
            if (Offsets < 8 && (Bits & (quint64(1) << (8 * Offsets - 1)))) Bits |= UINT64_MAX << (8 * Offsets);
            const auto Delta = std::bit_cast<qint64>(Bits);
            if (Delta < -Lcn || (Delta > 0 && Lcn > INT64_MAX - Delta)) return false;
            Lcn += Delta;
            if (!Count || quint64(Lcn) >= VolumeClusters || Count > VolumeClusters - quint64(Lcn) || Count > UINT64_MAX - Vcn) return false;
            Out.push_back({Vcn, quint64(Lcn), Count});
            Vcn += Count;
            Runs = Runs.sliced(1 + Sizes + Offsets);
        }
        return false;
    }
}
