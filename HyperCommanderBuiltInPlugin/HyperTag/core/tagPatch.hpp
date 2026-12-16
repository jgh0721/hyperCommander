#pragma once
#include <QByteArray>
#include <QString>
#include <QtEndian>
#include <optional>
#include <array>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <string>

namespace hc::tag
{
    inline bool writableCopy(HANDLE File)
    {
        FILE_STANDARD_INFO Standard{};
        FILE_ATTRIBUTE_TAG_INFO Info{};
        if (!GetFileInformationByHandleEx(File,FileStandardInfo,&Standard,sizeof Standard) || Standard.Directory ||
            Standard.NumberOfLinks!=1 || Standard.DeletePending ||
            !GetFileInformationByHandleEx(File,FileAttributeTagInfo,&Info,sizeof Info) || Info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            return false;
        std::wstring Name(32768,L'\0');
        const auto N = GetFinalPathNameByHandleW(File,Name.data(),DWORD(Name.size()),FILE_NAME_OPENED);
        if (N<41 || N>=Name.size()) return false;
        Name.resize(N);
        if (!Name.ends_with(L".tmp") || Name.compare(N-40,4,L".hc-")!=0) return false;
        return Name.find_first_not_of(L"0123456789abcdef",N-36)==N-4;
    }

    // The pilot formats only allow one bounded byte substitution. All bytes outside
    // that interval (including unknown tags, artwork and media) must be identical.
    struct Patch {
        qint64 offset_;
        QByteArray before_, after_;
        bool padding_ = false;
    };
    inline QByteArray bytesAt(HANDLE File, qint64 At, qint64 Count)
    {
        if (At < 0 || Count < 1 || Count > 8 * 1024 * 1024) return {};
        LARGE_INTEGER Pos{};
        Pos.QuadPart = At;
        QByteArray Bytes(Count, Qt::Uninitialized);
        DWORD Read{};
        if (!SetFilePointerEx(File, Pos, nullptr, FILE_BEGIN) || !ReadFile(File, Bytes.data(), DWORD(Count), &Read, nullptr)
            || Read != Count) return {};
        return Bytes;
    }

    inline std::optional<Patch> tagPatch(HANDLE File, const QString& Format, const QString& Key,
        const QByteArray& Before, const QByteArray& After)
    {
        LARGE_INTEGER Length{};
        if (Before.isEmpty() || After.isEmpty() || Before == After || Before.size()>4096 || After.size()>4096 ||
            Before.contains('\0') || After.contains('\0') || !GetFileSizeEx(File,&Length)) return {};
        if (Format=="mp3" && Key=="tag.title" && Before.size()==After.size() && bytesAt(File,Length.QuadPart-128,3)!="TAG") {
            const auto Header = bytesAt(File,0,21);
            if (Header.size()!=21 || !Header.startsWith(QByteArray("ID3\x04\0\0",6)) || Header.mid(10,4)!="TIT2"
                || Header[18] || Header[19] || Header[20]!=3) return {};
            auto size = [&](int Pos) -> qint64 {
                qint64 Value = 0;
                for (int I=0; I<4; ++I) {
                    const auto Byte = uchar(Header[Pos+I]);
                    if (Byte & 128) return -1;
                    Value = Value * 128 + Byte;
                }
                return Value;
            };
            if (size(14) != Before.size()+1 || size(6)<10+size(14) || size(6)+10>=Length.QuadPart ||
                bytesAt(File,21,Before.size()) != Before) return {};
            return Patch{21,Before,After};
        }
        if (Format=="jpg" && Key=="tag.comment" && Before.size()==After.size()) {
            auto Header = bytesAt(File,0,12);
            if (Header.size()!=12 || Header.left(4)!=QByteArray::fromHex("ffd8ffe1") || Header.mid(6)!=QByteArray("Exif\0\0",6)) return {};
            auto Tiff = bytesAt(File,12,qFromBigEndian<quint16>(Header.constData()+4)-8);
            if (Tiff.size()<26 || !Tiff.startsWith(QByteArray::fromHex("49492a0008000000"))) return {};
            auto Count = qFromLittleEndian<quint16>(Tiff.constData()+8);
            if (Count==0 || 14+12*Count>Tiff.size() || Before.size()<4) return {};
            const auto* Field = Tiff.constData()+10;
            if (qFromLittleEndian<quint16>(Field)!=270 || qFromLittleEndian<quint16>(Field+2)!=2 ||
                qFromLittleEndian<quint32>(Field+4)!=Before.size()+1) return {};
            qint64 Offset = qFromLittleEndian<quint32>(Field+8);
            if (Offset<14+12*Count || Offset+Before.size()+1!=Tiff.size() || Tiff.mid(Offset)!=Before+'\0') return {};
            for (const auto C : After) if (uchar(C)<32 || uchar(C)>126) return {};
            return Patch{12+Offset,Before,After};
        }
        if (Format!="mp4" || Key!="tag.title") return {};
        // Only nonfragmented MP4, one moov and a disjoint mdat. Reject extended
        // boxes, duplicate containers and any padding that contains nonzero data.
        qint64 Start = 0, End = Length.QuadPart;
        int Budget = 4096;
        bool Body = false, Brand = false;
        std::array<qint64,6> Ancestors{};
        int Depth = 0;
        qint64 MovieEnd = 0;
        for (auto Type : {"moov","udta","meta","ilst","\xa9nam","data"}) {
            qint64 Found = -1, Size = 0;
            const QByteArray Name(Type,4);
            for (auto At=Start; At<End;) {
                if (End-At<8 || --Budget<0) return {};
                const auto Box = bytesAt(File,At,8);
                if (Box.size()!=8) return {};
                const qint64 Bytes = qFromBigEndian<quint32>(Box.constData());
                if (Bytes<8 || Bytes>End-At) return {};
                const auto Id = Box.mid(4);
                if (Name=="moov") {
                    if (Id=="mdat" && Bytes>8) Body = true;
                    if (Id=="ftyp" && !At) Brand = true;
                    if (Id=="moof") return {};
                }
                if (Id==Name) {
                    if (Found>=0) return {};
                    Found = At;
                    Size = Bytes;
                }
                At += Bytes;
            }
            if (Found<0 || !Body || !Brand) return {};
            Ancestors[Depth++] = Found;
            if (Name=="moov") MovieEnd = Found+Size;
            if (Name=="data") {
                if (Size!=16+Before.size() || bytesAt(File,Found+8,8)!=QByteArray::fromHex("0000000100000000")
                    || bytesAt(File, Found+16, Before.size())!=Before || Found!=Start) return {};
                const auto Free = End-Found-Size;
                if (Free==0 && Before.size()==After.size()) return Patch{Found+16,Before,After};
                const auto Growth = After.size()-Before.size();
                if (Growth>0 && Free-Growth<8) {
                    // Copy only. Grow the enclosing boxes into an adjacent top-level
                    // free atom. No media offsets or bytes beyond that header move.
                    const auto Head = Ancestors.front();
                    const auto Span = MovieEnd-Head;
                    const auto Old = bytesAt(File,Head,Span+8+Growth);
                    if (Old.size()!=Span+8+Growth || Old.mid(Span+4,4)!="free" ||
                        Old.right(Growth)!=QByteArray(Growth,0)) return {};
                    const qint64 Available = qFromBigEndian<quint32>(Old.constData()+Span);
                    if (Available<Growth+8 || Available>Length.QuadPart-MovieEnd) return {};
                    auto New = Old.left(Span+8);
                    New.replace(Found-Head+16,Before.size(),After);
                    for (auto At : Ancestors) {
                        const auto N = qFromBigEndian<quint32>(Old.constData()+(At-Head));
                        qToBigEndian<quint32>(quint32(N+Growth),New.data()+(At-Head));
                    }
                    qToBigEndian<quint32>(quint32(Available-Growth),New.data()+Span+Growth);
                    return Patch{Head,Old,New,false};
                }
                if (Free<8 || Free>1024*1024 || Free-Growth<8) return {};
                const auto Padding = bytesAt(File,Found+Size,Free);
                if (Padding.size()!=Free || qFromBigEndian<quint32>(Padding.constData())!=Free || Padding.mid(4,4)!="free"
                    || Padding.mid(8)!=QByteArray(Free-8,0)) return {};
                auto Old = bytesAt(File,Found,Size+Free);
                if (Old.size()!=Size+Free) return {};
                auto New = Old.left(16)+After+QByteArray(Free+Before.size()-After.size(),0);
                qToBigEndian<quint32>(quint32(16+After.size()),New.data());
                qToBigEndian<quint32>(quint32(New.size()-16-After.size()),New.data()+16+After.size());
                memcpy(New.data()+20+After.size(),"free",4);
                return Patch{Found,Old,New,true};
            }
            Start = Found+8+(Name=="meta" ? 4 : 0);
            End = Found+Size;
        }
        return {};
    }
}
