#include "stdafx.h"
#include "legacyOffice.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtEndian>
#include <QtCore/qt_windows.h>
#include <objbase.h>
#include <algorithm>
#include <map>
#include <vector>

namespace hc::index::content
{
    namespace
    {
        quint16 U16(QByteArrayView Bytes, qsizetype At) { return qFromLittleEndian<quint16>(Bytes.data() + At); }
        quint32 U32(QByteArrayView Bytes, qsizetype At) { return qFromLittleEndian<quint32>(Bytes.data() + At); }

        template<class T>
        struct ComRef
        {
            T* value_ = nullptr;
            ~ComRef() { if (value_) value_->Release(); }
            T** operator&() { return &value_; }
            T* operator->() const { return value_; }
        };

        QString HrText(const char* Prefix, HRESULT Hr)
        {
            return QStringLiteral("%1 0x%2").arg(QLatin1StringView(Prefix)).arg(quint32(Hr), 8, 16, QLatin1Char('0'));
        }

        // 스트림 읽기 실패를 실패 사유로 바꾼다. 없는 스트림은 형식마다 뜻이 달라 호출자가 따로 다룬다.
        ExtractFailure StreamFailure(CompoundFile::Read Result, const char* Name, QString& Reason)
        {
            Reason = QLatin1StringView(Name) + (Result == CompoundFile::Read::TooLarge ? QStringLiteral("-stream-size") : QStringLiteral("-stream-read"));
            return ExtractFailure::Corrupt;
        }

        // [MS-DOC] 2.4.1: 압축 조각의 0x80–0x9F는 CP1252로 옮긴다(그 밖은 Latin-1과 같다).
        constexpr char16_t Cp1252High[32]{
            0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
            0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
        };
        char16_t Cp1252(quint8 Byte) { return Byte >= 0x80 && Byte < 0xA0 ? Cp1252High[Byte - 0x80] : char16_t(Byte); }

        // Word 본문 글자 하나를 싱크로 옮긴다. 필드는 0x13 명령 0x14 결과 0x15이고, 명령 부분(중첩 포함)은 버리고 결과만 남긴다.
        class WordText
        {
        public:
            void Put(char16_t Unit, TextSink& Sink)
            {
                switch (Unit) {
                case 0x13:
                    // 악성 문서가 0x13만 수백만 개 넣어도 스택이 자라지 않게 막는다. 넘친 필드는 명령으로 보지 않는다.
                    if (fields_.size() < 1024) {
                        fields_.push_back(0);
                        ++hidden_;
                    }
                    return;
                case 0x14:
                    if (!fields_.empty() && fields_.back() == 0) {
                        fields_.back() = 1;
                        --hidden_;
                    }
                    return;
                case 0x15:
                    if (!fields_.empty()) {
                        if (fields_.back() == 0) --hidden_;
                        fields_.pop_back();
                    }
                    return;
                default:
                    break;
                }
                if (hidden_) return;
                switch (Unit) {
                case 0x0D: case 0x0B: case 0x0C: case 0x0E: Sink.LineBreak(); return;   // 문단·줄·쪽·단 나눔
                case 0x07: Sink.Append(u'\t'); return;                                  // 표 칸·행 끝
                case 0x1E: Sink.Append(u'-'); return;                                   // 줄 안 나눔 하이픈
                case 0x1F: return;                                                      // 선택 하이픈
                case 0xA0: Sink.Append(u' '); return;
                default: Sink.Append(Unit); return;                                     // 나머지 제어 문자(그림·각주 표식)는 싱크가 버린다
                }
            }

        private:
            std::vector<quint8> fields_;    // 0 = 명령, 1 = 결과
            int hidden_ = 0;
        };

        // SST와 뒤따르는 CONTINUE 레코드를 이어 읽는다. 글자 배열이 레코드 경계에서 끊기면 다음 레코드 첫 바이트가
        // 새 fHighByte 플래그이므로 압축(8비트)·비압축(16비트)이 경계마다 바뀔 수 있다([MS-XLS] 2.5.293).
        class SegmentReader
        {
        public:
            explicit SegmentReader(std::vector<QByteArrayView> Segments) : segments_(std::move(Segments)) {}
            bool AtEnd()
            {
                settle();
                return index_ >= segments_.size();
            }
            bool Byte(quint8& Value)
            {
                settle();
                if (index_ >= segments_.size()) return false;
                Value = quint8(segments_[index_][at_++]);
                return true;
            }
            bool U16(quint16& Value)
            {
                quint8 A = 0, B = 0;
                if (!Byte(A) || !Byte(B)) return false;
                Value = quint16(A | (B << 8));
                return true;
            }
            bool U32(quint32& Value)
            {
                quint16 A = 0, B = 0;
                if (!U16(A) || !U16(B)) return false;
                Value = quint32(A) | (quint32(B) << 16);
                return true;
            }
            bool Skip(quint64 Count)
            {
                while (Count) {
                    settle();
                    if (index_ >= segments_.size()) return false;
                    const auto Take = std::min<quint64>(Count, quint64(segments_[index_].size() - at_));
                    at_ += qsizetype(Take);
                    Count -= Take;
                }
                return true;
            }
            bool Chars(quint32 Count, bool High, QString& Out)
            {
                bool First = true;
                while (Count) {
                    if (index_ < segments_.size() && at_ == segments_[index_].size()) {
                        // 글자 배열 중간의 경계(또는 머리 바로 뒤의 경계): 다음 레코드가 플래그 바이트로 시작한다.
                        ++index_;
                        at_ = 0;
                        if (index_ >= segments_.size() || segments_[index_].isEmpty()) return false;
                        High = (quint8(segments_[index_][at_++]) & 0x01) != 0;
                    } else if (First) {
                        settleEmpty();
                    }
                    First = false;
                    if (index_ >= segments_.size()) return false;
                    const auto Segment = segments_[index_];
                    const auto Available = Segment.size() - at_;
                    const auto Take = std::min<qsizetype>(Count, High ? Available / 2 : Available);
                    if (Take == 0) {
                        // 16비트 글자가 레코드 경계에 걸쳐 끊긴 경우: 이런 배치는 허용되지 않는다.
                        if (Available) return false;
                        continue;
                    }
                    for (qsizetype I = 0; I < Take; ++I)
                        Out.append(QChar(High ? qFromLittleEndian<quint16>(Segment.data() + at_ + I * 2) : quint8(Segment[at_ + I])));
                    at_ += High ? Take * 2 : Take;
                    Count -= quint32(Take);
                }
                return true;
            }

        private:
            // 비어 있는 CONTINUE를 건너뛰고, 현재 레코드를 다 읽었으면 다음 레코드로 넘어간다(글자 배열 밖에서는 플래그 없음).
            void settle()
            {
                while (index_ < segments_.size() && at_ >= segments_[index_].size()) {
                    ++index_;
                    at_ = 0;
                }
            }
            void settleEmpty()
            {
                while (index_ < segments_.size() && segments_[index_].isEmpty()) ++index_;
            }

            std::vector<QByteArrayView> segments_;
            size_t index_ = 0;
            qsizetype at_ = 0;
        };

        // [MS-CFB] 구조 검사. Windows 구조적 저장소는 섹터 체인이 자기 자신을 가리켜도 오류 없이 같은 섹터를 되풀이해 읽으므로
        // (2026-12-11 시험에서 확인), 열기 전에 모든 체인을 한 번 걸어 순환·교차·범위 밖·길이 부족을 손상으로 거른다.
        // 디렉터리 트리(왼쪽·오른쪽·자식 링크)의 순환도 이름 찾기를 끝없이 돌게 하므로 함께 본다.
        class CfbCheck
        {
        public:
            explicit CfbCheck(QByteArrayView Bytes) : bytes_(Bytes) {}

            bool Run(QString& Reason)
            {
                if (bytes_.size() < 512) return fail(Reason, "cfb-short");
                const auto Major = U16(bytes_, 0x1A), Shift = U16(bytes_, 0x1E);
                if (!((Major == 3 && Shift == 9) || (Major == 4 && Shift == 12)) || U16(bytes_, 0x20) != 6 || U32(bytes_, 0x38) != 4096)
                    return fail(Reason, "cfb-header");
                sector_ = qsizetype(1) << Shift;
                if (bytes_.size() < sector_ * 2) return fail(Reason, "cfb-short");
                // 마지막 섹터가 덜 찬 파일도 있다: 시작 위치가 파일 안이면 섹터로 센다. 내용을 읽는 섹터(FAT·DIFAT·디렉터리·
                // 미니 FAT)는 full()로 끝까지 있는지 따로 본다.
                count_ = quint32((bytes_.size() - 1) / sector_);
                used_.assign(count_, false);
                const quint32 FatSectors = U32(bytes_, 0x2C), DirectoryStart = U32(bytes_, 0x30), MiniFatStart = U32(bytes_, 0x3C),
                              MiniFatSectors = U32(bytes_, 0x40), DifatStart = U32(bytes_, 0x44), DifatSectors = U32(bytes_, 0x48);
                if (FatSectors == 0 || FatSectors > count_ || DifatSectors > count_) return fail(Reason, "cfb-fat-count");
                // FAT 섹터 목록: 머리의 109개 + DIFAT 체인.
                std::vector<quint32> FatList;
                FatList.reserve(FatSectors);
                for (quint32 I = 0; I < std::min<quint32>(FatSectors, 109); ++I) FatList.push_back(U32(bytes_, 0x4C + 4 * I));
                quint32 Difat = DifatStart;
                const auto PerDifat = quint32(sector_ / 4 - 1);
                for (quint32 Step = 0; FatList.size() < FatSectors; ++Step) {
                    if (Step >= DifatSectors || !claim(Difat) || !full(Difat)) return fail(Reason, "cfb-difat");
                    const auto At = offset(Difat);
                    for (quint32 I = 0; I < PerDifat && FatList.size() < FatSectors; ++I) FatList.push_back(U32(bytes_, At + 4 * I));
                    Difat = U32(bytes_, At + 4 * PerDifat);
                }
                fat_.reserve(size_t(FatSectors) * size_t(sector_ / 4));
                for (const auto Sector : FatList) {
                    if (!claim(Sector) || !full(Sector)) return fail(Reason, "cfb-fat-sector");
                    const auto At = offset(Sector);
                    for (qsizetype I = 0; I < sector_ / 4; ++I) fat_.push_back(U32(bytes_, At + 4 * I));
                }
                std::vector<quint32> Directory;
                if (!walk(fat_, DirectoryStart, 0, used_, count_, &Directory) || Directory.empty()
                    || !std::all_of(Directory.begin(), Directory.end(), [&](quint32 Sector) { return full(Sector); }))
                    return fail(Reason, "cfb-directory-chain");
                const auto PerSector = sector_ / 128;
                const auto Entries = quint32(Directory.size() * size_t(PerSector));
                const auto Entry = [&](quint32 Index) { return offset(Directory[Index / PerSector]) + qsizetype(Index % PerSector) * 128; };
                const auto Root = Entry(0);
                if (quint8(bytes_[Root + 0x42]) != 5) return fail(Reason, "cfb-root");
                const auto Size = [&](qsizetype At) {
                    // v3는 크기 상위 32비트를 쓰지 않는다(쓰레기일 수 있다).
                    return Major == 3 ? quint64(U32(bytes_, At + 0x78)) : qFromLittleEndian<quint64>(bytes_.data() + At + 0x78);
                };
                // 미니 스트림(루트 항목의 체인)과 미니 FAT.
                const auto MiniStreamSize = Size(Root);
                std::vector<quint32> MiniStream;
                if (MiniStreamSize && !walk(fat_, U32(bytes_, Root + 0x74), sectors(MiniStreamSize, sector_), used_, count_, &MiniStream))
                    return fail(Reason, "cfb-mini-stream");
                std::vector<quint32> MiniFatChain;
                if (MiniFatSectors && (!walk(fat_, MiniFatStart, MiniFatSectors, used_, count_, &MiniFatChain)
                    || !std::all_of(MiniFatChain.begin(), MiniFatChain.end(), [&](quint32 Sector) { return full(Sector); })))
                    return fail(Reason, "cfb-mini-fat");
                std::vector<quint32> MiniFat;
                for (const auto Sector : MiniFatChain)
                    for (qsizetype I = 0; I < sector_ / 4; ++I) MiniFat.push_back(U32(bytes_, offset(Sector) + 4 * I));
                const auto MiniCount = quint32(std::min<quint64>(sectors(MiniStreamSize, 64), quint64(MiniStream.size()) * quint64(sector_ / 64)));
                std::vector<bool> MiniUsed(MiniCount, false);
                std::vector<bool> Seen(Entries, false);
                std::vector<quint32> Pending{0};
                // 디렉터리 트리를 루트부터 걸으며 링크 순환과 각 스트림의 체인을 확인한다.
                while (!Pending.empty()) {
                    const auto Index = Pending.back();
                    Pending.pop_back();
                    if (Index >= Entries || Seen[Index]) return fail(Reason, "cfb-directory-tree");
                    Seen[Index] = true;
                    const auto At = Entry(Index);
                    const auto Type = quint8(bytes_[At + 0x42]);
                    if (Index != 0 && Type != 1 && Type != 2) return fail(Reason, "cfb-directory-entry");
                    for (const qsizetype Link : {qsizetype(0x44), qsizetype(0x48), qsizetype(0x4C)}) {
                        const auto Next = U32(bytes_, At + Link);
                        if (Next != 0xFFFFFFFFu) Pending.push_back(Next);
                    }
                    if (Type != 2) continue;
                    const auto Length = Size(At);
                    if (Length == 0) continue;
                    const auto Start = U32(bytes_, At + 0x74);
                    const bool Ok = Length < 4096 ? walk(MiniFat, Start, sectors(Length, 64), MiniUsed, MiniCount, nullptr)
                                                  : walk(fat_, Start, sectors(Length, sector_), used_, count_, nullptr);
                    if (!Ok) return fail(Reason, "cfb-stream-chain");
                }
                return true;
            }

        private:
            static quint32 sectors(quint64 Length, qsizetype Size) { return quint32(std::min<quint64>((Length + quint64(Size) - 1) / quint64(Size), 0xFFFFFFFFull)); }
            qsizetype offset(quint32 Sector) const { return (qsizetype(Sector) + 1) * sector_; }
            bool full(quint32 Sector) const { return offset(Sector) + sector_ <= bytes_.size(); }
            bool claim(quint32 Sector)
            {
                if (Sector >= count_ || used_[Sector]) return false;
                used_[Sector] = true;
                return true;
            }
            // Start부터 체인을 걷는다. Need가 0이 아니면 적어도 그만큼의 섹터가 있어야 한다(넉넉한 체인은 허용).
            // 이미 다른 체인이 쓴 섹터를 다시 밟으면 순환 또는 교차 연결이다.
            static bool walk(const std::vector<quint32>& Table, quint32 Start, quint32 Need, std::vector<bool>& Used, quint32 Limit, std::vector<quint32>* Chain)
            {
                quint32 Length = 0;
                for (quint32 Sector = Start; Sector != 0xFFFFFFFEu; Sector = Table[Sector]) {
                    if (Sector >= Limit || Sector >= Table.size() || Used[Sector]) return false;
                    Used[Sector] = true;
                    if (Chain) Chain->push_back(Sector);
                    ++Length;
                }
                return Length >= Need;
            }
            static bool fail(QString& Reason, const char* Code)
            {
                Reason = QLatin1StringView(Code);
                return false;
            }

            QByteArrayView bytes_;
            qsizetype sector_ = 512;
            quint32 count_ = 0;
            std::vector<bool> used_;
            std::vector<quint32> fat_;
        };

        // BIFF8 XLUnicodeString(cch 16비트) 또는 ShortXLUnicodeString(cch 8비트) — 한 레코드 안에서 끝난다.
        bool RecordString(QByteArrayView Record, qsizetype At, bool ShortLength, QString& Out)
        {
            const qsizetype Header = ShortLength ? 2 : 3;
            if (At + Header > Record.size()) return false;
            const quint32 Count = ShortLength ? quint8(Record[At]) : U16(Record, At);
            const bool High = (quint8(Record[At + Header - 1]) & 0x01) != 0;
            const auto Data = At + Header;
            const auto Need = qsizetype(Count) * (High ? 2 : 1);
            // 길이가 레코드를 넘으면 있는 만큼만 읽는다(손상 레코드 하나 때문에 문서 전체를 버리지 않는다).
            const auto Usable = std::min<qsizetype>(Need, Record.size() - Data) / (High ? 2 : 1);
            Out.clear();
            Out.reserve(Usable);
            for (qsizetype I = 0; I < Usable; ++I)
                Out.append(QChar(High ? U16(Record, Data + I * 2) : quint16(quint8(Record[Data + I]))));
            return true;
        }
    }

    CompoundFile::~CompoundFile()
    {
        if (root_) root_->Release();
    }

    ExtractFailure CompoundFile::Open(QByteArrayView Bytes, QString& Reason)
    {
        if (!Bytes.startsWith(QByteArrayView("\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8))) {
            Reason = QStringLiteral("not-cfb");
            return ExtractFailure::Unsupported;
        }
        if (!CfbCheck(Bytes).Run(Reason)) return ExtractFailure::Corrupt;
        const auto Memory = GlobalAlloc(GMEM_MOVEABLE, SIZE_T(Bytes.size()));
        if (!Memory) {
            Reason = QStringLiteral("cfb-alloc");
            return ExtractFailure::MemoryLimit;
        }
        auto* Pointer = GlobalLock(Memory);
        if (!Pointer) {
            GlobalFree(Memory);
            Reason = QStringLiteral("cfb-alloc");
            return ExtractFailure::MemoryLimit;
        }
        std::memcpy(Pointer, Bytes.data(), size_t(Bytes.size()));
        GlobalUnlock(Memory);
        ComRef<ILockBytes> Lock;
        // fDeleteOnRelease: 저장소가 마지막 참조를 놓을 때 HGLOBAL도 풀린다.
        if (FAILED(CreateILockBytesOnHGlobal(Memory, TRUE, &Lock))) {
            GlobalFree(Memory);
            Reason = QStringLiteral("cfb-lockbytes");
            return ExtractFailure::MemoryLimit;
        }
        // 직접 모드 읽기 전용: 임시 파일(STGM_TRANSACTED의 스크래치)을 만들지 않으므로 Low IL에서도 열린다.
        const HRESULT Hr = StgOpenStorageOnILockBytes(Lock.value_, nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &root_);
        if (FAILED(Hr)) {
            root_ = nullptr;
            Reason = HrText("cfb-open", Hr);
            return ExtractFailure::Corrupt;
        }
        size_ = quint64(Bytes.size());
        return ExtractFailure::None;
    }

    CompoundFile::Read CompoundFile::ReadStream(QStringView Path, quint64 MaxBytes, QByteArray& Out) const
    {
        Out.clear();
        if (!root_ || Path.isEmpty()) return Read::Failed;
        const auto Parts = Path.split(u'/');
        ComRef<IStorage> Storage;
        root_->AddRef();
        Storage.value_ = root_;
        for (qsizetype I = 0; I + 1 < Parts.size(); ++I) {
            const auto Name = Parts[I].toString().toStdWString();
            ComRef<IStorage> Child;
            const HRESULT Hr = Storage->OpenStorage(Name.c_str(), nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &Child);
            if (FAILED(Hr)) return Hr == STG_E_FILENOTFOUND || Hr == STG_E_PATHNOTFOUND ? Read::Missing : Read::Failed;
            std::swap(Storage.value_, Child.value_);
        }
        const auto Name = Parts.back().toString().toStdWString();
        ComRef<IStream> Stream;
        const HRESULT Hr = Storage->OpenStream(Name.c_str(), nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &Stream);
        if (FAILED(Hr)) return Hr == STG_E_FILENOTFOUND || Hr == STG_E_PATHNOTFOUND ? Read::Missing : Read::Failed;
        STATSTG Info{};
        if (FAILED(Stream->Stat(&Info, STATFLAG_NONAME))) return Read::Failed;
        const auto Size = Info.cbSize.QuadPart;
        if (Size > MaxBytes || Size > size_) return Read::TooLarge;
        Out.resize(qsizetype(Size));
        quint64 Done = 0;
        while (Done < Size) {
            ULONG Count = 0;
            const auto Want = ULONG(std::min<quint64>(Size - Done, 1u << 20));
            if (FAILED(Stream->Read(Out.data() + Done, Want, &Count)) || Count == 0) {
                Out.clear();
                return Read::Failed;
            }
            Done += Count;
        }
        return Read::Ok;
    }

    bool CompoundFile::Exists(QStringView Path) const
    {
        if (!root_ || Path.isEmpty() || Path.contains(u'/')) return false;
        const auto Name = Path.toString().toStdWString();
        ComRef<IStream> Stream;
        if (SUCCEEDED(root_->OpenStream(Name.c_str(), nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &Stream))) return true;
        ComRef<IStorage> Storage;
        return SUCCEEDED(root_->OpenStorage(Name.c_str(), nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &Storage));
    }

    namespace
    {
        // Word 6.0/95: 빠른 저장이 아닌(fComplex 0) 문서는 본문·각주·머리글이 fcMin부터 fcMac까지 이어진 8비트 글자다.
        // 코드 페이지는 FIB의 언어 ID(lid)로 정한다(한국어 0x0412 → CP949). 빠른 저장 문서의 조각 표는 지원하지 않는다.
        // D: 구형 .doc 138개 중 1개가 Word 6.0이었다.
        ExtractFailure ExtractWord6Text(const QByteArray& Word, quint16 Flags, TextSink& Sink, QString& Reason)
        {
            if (Word.size() < 0x38) {
                Reason = QStringLiteral("doc-fib-short");
                return ExtractFailure::Corrupt;
            }
            if (Flags & 0x0004) {
                Reason = QStringLiteral("doc-word6-complex");
                return ExtractFailure::Unsupported;
            }
            const quint32 Min = U32(Word, 0x18), Max = U32(Word, 0x1C);
            if (Min > Max || Max > quint32(Word.size()) || Min < 0x20) {
                Reason = QStringLiteral("doc-word6-range");
                return ExtractFailure::Corrupt;
            }
            UINT Page = 1252;
            DWORD Value = 0;
            if (GetLocaleInfoW(MAKELCID(U16(Word, 0x06), SORT_DEFAULT), LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                    reinterpret_cast<LPWSTR>(&Value), sizeof(Value) / sizeof(wchar_t)) && Value > 0 && IsValidCodePage(Value))
                Page = Value;
            if (Max == Min) return ExtractFailure::None;
            const auto* Data = Word.constData() + Min;
            const int Length = int(Max - Min);
            const int Need = MultiByteToWideChar(Page, 0, Data, Length, nullptr, 0);
            std::wstring Text(size_t(std::max(Need, 0)), L'\0');
            if (Need <= 0 || MultiByteToWideChar(Page, 0, Data, Length, Text.data(), Need) != Need) {
                Reason = QStringLiteral("doc-word6-decode");
                return ExtractFailure::Corrupt;
            }
            WordText Out;
            for (const auto Unit : Text) {
                if (Sink.Full()) break;
                Out.Put(char16_t(Unit), Sink);
            }
            Reason = QStringLiteral("doc-word6");
            return ExtractFailure::None;
        }
    }

    ExtractFailure ExtractWordText(const CompoundFile& File, TextSink& Sink, QString& Reason)
    {
        QByteArray Word;
        if (const auto Result = File.ReadStream(u"WordDocument", MaxExtractInput, Word); Result != CompoundFile::Read::Ok) {
            if (Result != CompoundFile::Read::Missing) return StreamFailure(Result, "doc", Reason);
            Reason = QStringLiteral("doc-no-worddocument");
            return ExtractFailure::Corrupt;
        }
        // FibBase 32바이트 + csw.
        if (Word.size() < 34) {
            Reason = QStringLiteral("doc-fib-short");
            return ExtractFailure::Corrupt;
        }
        const auto Ident = U16(Word, 0);
        if (Ident == 0xA5DB) {
            Reason = QStringLiteral("doc-word2");
            return ExtractFailure::Unsupported;
        }
        // 0xA5EC: Word 97 이후(그리고 일부 Word 95), 0xA5DC: Word 6.0.
        if (Ident != 0xA5EC && Ident != 0xA5DC) {
            Reason = QStringLiteral("doc-fib-ident 0x%1").arg(Ident, 4, 16, QLatin1Char('0'));
            return ExtractFailure::Corrupt;
        }
        const auto Flags = U16(Word, 0x0A);
        // fEncrypted(0x0100), fObfuscated(0x8000: XOR 난독화도 fEncrypted와 함께 켜진다). Word 6/95도 같은 비트다.
        if (Flags & (0x0100 | 0x8000)) {
            Reason = QStringLiteral("doc-encrypted");
            return ExtractFailure::Encrypted;
        }
        // nFib: Word 97 이후는 0x00C1(2000 이후도 FibBase에는 0x00C1). Word 6/95(0x0065–0x0068)는 FIB 배치가 다르다.
        if (Ident == 0xA5DC || U16(Word, 2) < 0x00C0) return ExtractWord6Text(Word, Flags, Sink, Reason);
        // FibRgW97(csw × 2) → FibRgLw97(cslw × 4) → cbRgFcLcb → FibRgFcLcb. 길이 필드로 위치를 셈해 nFib 변종에 맞춘다.
        qsizetype At = 32;
        At += 2 + qsizetype(U16(Word, At)) * 2;
        if (At + 2 > Word.size()) {
            Reason = QStringLiteral("doc-fib-short");
            return ExtractFailure::Corrupt;
        }
        At += 2 + qsizetype(U16(Word, At)) * 4;
        if (At + 2 > Word.size()) {
            Reason = QStringLiteral("doc-fib-short");
            return ExtractFailure::Corrupt;
        }
        const auto Pairs = U16(Word, At);
        At += 2;
        // fcClx/lcbClx는 FibRgFcLcb97의 34번째 쌍(0-기준 33).
        if (Pairs < 34 || At + 34 * 8 > Word.size()) {
            Reason = QStringLiteral("doc-fib-clx");
            return ExtractFailure::Corrupt;
        }
        const quint32 FcClx = U32(Word, At + 33 * 8), LcbClx = U32(Word, At + 33 * 8 + 4);
        QByteArray Table;
        if (const auto Result = File.ReadStream((Flags & 0x0200) ? u"1Table" : u"0Table", MaxExtractInput, Table); Result != CompoundFile::Read::Ok) {
            if (Result != CompoundFile::Read::Missing) return StreamFailure(Result, "doc-table", Reason);
            Reason = QStringLiteral("doc-no-table");
            return ExtractFailure::Corrupt;
        }
        if (LcbClx < 5 || quint64(FcClx) + LcbClx > quint64(Table.size())) {
            Reason = QStringLiteral("doc-clx-range");
            return ExtractFailure::Corrupt;
        }
        const QByteArrayView Clx(Table.constData() + FcClx, LcbClx);
        qsizetype P = 0;
        // Prc(clxt 0x01) 묶음을 건너뛰고 Pcdt(clxt 0x02)를 찾는다.
        while (P < Clx.size() && quint8(Clx[P]) == 0x01) {
            if (P + 3 > Clx.size()) break;
            const auto Size = qint16(U16(Clx, P + 1));
            if (Size < 0) break;
            P += 3 + Size;
        }
        if (P + 5 > Clx.size() || quint8(Clx[P]) != 0x02) {
            Reason = QStringLiteral("doc-clx-pcdt");
            return ExtractFailure::Corrupt;
        }
        const quint32 Lcb = U32(Clx, P + 1);
        P += 5;
        // PlcPcd = CP (n + 1)개 × 4 + PCD n개 × 8.
        if (Lcb > quint64(Clx.size() - P) || Lcb < 4 || (Lcb - 4) % 12) {
            Reason = QStringLiteral("doc-plcpcd");
            return ExtractFailure::Corrupt;
        }
        const auto Count = (Lcb - 4) / 12;
        const auto Cps = Clx.sliced(P, 4 * (Count + 1));
        const auto Pcds = Clx.sliced(P + 4 * (Count + 1), 8 * Count);
        WordText Text;
        // 본문·각주·머리글·메모·미주·글상자는 모두 CP 순서로 이어진 조각들이다. 하위 문서도 검색 대상이므로 전부 읽는다.
        for (quint32 I = 0; I < Count && !Sink.Full(); ++I) {
            const auto Start = U32(Cps, I * 4), End = U32(Cps, (I + 1) * 4);
            if (End < Start) {
                Reason = QStringLiteral("doc-piece-order");
                return ExtractFailure::Corrupt;
            }
            const quint64 Length = End - Start;
            const auto Raw = U32(Pcds, I * 8 + 2);
            const bool Compressed = (Raw & 0x40000000u) != 0;
            const quint64 Fc = Raw & 0x3FFFFFFFu;
            const quint64 Offset = Compressed ? Fc / 2 : Fc, Bytes = Compressed ? Length : Length * 2;
            if (Offset + Bytes > quint64(Word.size())) {
                Reason = QStringLiteral("doc-piece-range");
                return ExtractFailure::Corrupt;
            }
            const auto* Data = Word.constData() + Offset;
            for (quint64 C = 0; C < Length && !Sink.Full(); ++C)
                Text.Put(Compressed ? Cp1252(quint8(Data[C])) : qFromLittleEndian<quint16>(Data + C * 2), Sink);
        }
        return ExtractFailure::None;
    }

    ExtractFailure ExtractExcelText(const CompoundFile& File, TextSink& Sink, QString& Reason)
    {
        QByteArray Book;
        if (const auto Result = File.ReadStream(u"Workbook", MaxExtractInput, Book); Result != CompoundFile::Read::Ok) {
            if (Result != CompoundFile::Read::Missing) return StreamFailure(Result, "xls", Reason);
            // Excel 5/95(BIFF5/7)는 스트림 이름이 Book이다.
            const bool Biff5 = File.Exists(u"Book");
            Reason = Biff5 ? QStringLiteral("xls-biff5") : QStringLiteral("xls-no-workbook");
            return Biff5 ? ExtractFailure::Unsupported : ExtractFailure::Corrupt;
        }
        if (Book.size() < 8 || U16(Book, 0) != 0x0809) {
            Reason = QStringLiteral("xls-bof");
            return ExtractFailure::Corrupt;
        }
        if (U16(Book, 4) != 0x0600) {
            Reason = QStringLiteral("xls-biff-version");
            return ExtractFailure::Unsupported;
        }
        std::map<quint32, QString> Sheets;      // 시트 BOF의 스트림 위치 → 시트 이름
        QString Pool;                           // SST 글자를 이어 붙인 것
        std::vector<std::pair<quint32, quint32>> Strings;
        std::vector<bool> Emitted;
        QString Cell;
        int Eofs = 0;
        qsizetype At = 0;
        while (At + 4 <= Book.size() && !Sink.Full()) {
            const auto Type = U16(Book, At);
            const qsizetype Length = U16(Book, At + 2);
            if (At + 4 + Length > Book.size()) {
                // 마지막 EOF 뒤의 채움 바이트는 흔하다. 첫 EOF 전에 레코드가 스트림을 넘으면 손상이다.
                if (Eofs) break;
                Reason = QStringLiteral("xls-record-range");
                return ExtractFailure::Corrupt;
            }
            const QByteArrayView Record(Book.constData() + At + 4, Length);
            qsizetype Next = At + 4 + Length;
            switch (Type) {
            case 0x002F:    // FILEPASS
                Reason = QStringLiteral("xls-encrypted");
                return ExtractFailure::Encrypted;
            case 0x000A:    // EOF
                ++Eofs;
                break;
            case 0x0809:    // BOF: 시트 하위 스트림의 시작이면 시트 이름을 먼저 낸다.
                if (const auto It = Sheets.find(quint32(At)); It != Sheets.end()) {
                    Sink.Append(It->second);
                    Sink.LineBreak();
                    Sheets.erase(It);
                }
                break;
            case 0x0085:    // BOUNDSHEET: lbPlyPos, hsState, dt, ShortXLUnicodeString
                if (Length >= 8 && RecordString(Record, 6, true, Cell)) Sheets[U32(Record, 0)] = Cell;
                break;
            case 0x00FC: {  // SST + CONTINUE
                std::vector<QByteArrayView> Segments{Record};
                while (Next + 4 <= Book.size() && U16(Book, Next) == 0x003C) {
                    const qsizetype Size = U16(Book, Next + 2);
                    if (Next + 4 + Size > Book.size()) {
                        Reason = QStringLiteral("xls-continue-range");
                        return ExtractFailure::Corrupt;
                    }
                    Segments.emplace_back(Book.constData() + Next + 4, Size);
                    Next += 4 + Size;
                }
                SegmentReader Reader(std::move(Segments));
                quint32 Total = 0, Unique = 0;
                if (!Reader.U32(Total) || !Reader.U32(Unique)) {
                    Reason = QStringLiteral("xls-sst-header");
                    return ExtractFailure::Corrupt;
                }
                // 항목은 적어도 3바이트이므로 실제 개수는 스트림 길이로 묶인다. 선언값만 믿고 미리 잡지 않는다.
                Strings.reserve(std::min<quint32>(Unique, quint32(Book.size() / 3)));
                for (quint32 I = 0; I < Unique; ++I) {
                    // 일부 작성기는 cstUnique를 실제보다 크게 적는다 — 끝에 닿으면 거기서 멈춘다.
                    if (Reader.AtEnd()) break;
                    quint16 Count = 0, Runs = 0;
                    quint8 Flags = 0;
                    quint32 Extra = 0;
                    if (!Reader.U16(Count) || !Reader.Byte(Flags) || ((Flags & 0x08) && !Reader.U16(Runs))
                        || ((Flags & 0x04) && !Reader.U32(Extra))) {
                        Reason = QStringLiteral("xls-sst-string");
                        return ExtractFailure::Corrupt;
                    }
                    const auto Start = quint32(Pool.size());
                    if (!Reader.Chars(Count, (Flags & 0x01) != 0, Pool)) {
                        Reason = QStringLiteral("xls-sst-chars");
                        return ExtractFailure::Corrupt;
                    }
                    Strings.emplace_back(Start, quint32(Count));
                    if (!Reader.Skip(quint64(Runs) * 4 + Extra)) break;
                }
                Emitted.assign(Strings.size(), false);
                break;
            }
            case 0x00FD:    // LABELSST: rw, col, ixfe, isst
                if (Length >= 10) {
                    const auto Index = U32(Record, 6);
                    if (Index < Strings.size() && !Emitted[Index]) {
                        Emitted[Index] = true;
                        Sink.Append(QStringView(Pool).sliced(Strings[Index].first, Strings[Index].second));
                        Sink.LineBreak();
                    }
                }
                break;
            case 0x0204:    // LABEL
            case 0x00D6:    // RSTRING
                if (RecordString(Record, 6, false, Cell)) {
                    Sink.Append(Cell);
                    Sink.LineBreak();
                }
                break;
            default:
                break;
            }
            At = Next;
        }
        // 셀이 가리키지 않은 공유 문자열과 BOF를 찾지 못한 시트 이름도 검색되도록 끝에 붙인다.
        for (size_t I = 0; I < Strings.size() && !Sink.Full(); ++I) {
            if (Emitted[I]) continue;
            Sink.Append(QStringView(Pool).sliced(Strings[I].first, Strings[I].second));
            Sink.LineBreak();
        }
        for (const auto& Sheet : Sheets) {
            if (Sink.Full()) break;
            Sink.Append(Sheet.second);
            Sink.LineBreak();
        }
        return ExtractFailure::None;
    }

    ExtractFailure ExtractPowerPointText(const CompoundFile& File, TextSink& Sink, QString& Reason)
    {
        QByteArray User;
        // CurrentUserAtom(머리 8바이트 + size 4바이트) 다음의 headerToken: 0xF3D1C4DF면 암호화된 문서다.
        if (File.ReadStream(u"Current User", 4096, User) == CompoundFile::Read::Ok && User.size() >= 16 && U32(User, 12) == 0xF3D1C4DFu) {
            Reason = QStringLiteral("ppt-encrypted");
            return ExtractFailure::Encrypted;
        }
        QByteArray Document;
        if (const auto Result = File.ReadStream(u"PowerPoint Document", MaxExtractInput, Document); Result != CompoundFile::Read::Ok) {
            if (Result != CompoundFile::Read::Missing) return StreamFailure(Result, "ppt", Reason);
            Reason = QStringLiteral("ppt-no-document");   // PowerPoint 95 이전 형식 등
            return ExtractFailure::Unsupported;
        }
        // 레코드 머리: recVer(4비트)·recInstance(12비트), recType, recLen. recVer 0xF가 컨테이너다.
        std::vector<qsizetype> Ends;
        qsizetype At = 0;
        bool Overrun = false;
        while (At + 8 <= Document.size() && !Sink.Full()) {
            while (!Ends.empty() && At >= Ends.back()) Ends.pop_back();
            const qsizetype Limit = Ends.empty() ? Document.size() : Ends.back();
            if (At + 8 > Limit) {
                At = Limit;   // 컨테이너 끝의 남는 바이트
                continue;
            }
            const auto Version = U16(Document, At) & 0x0F;
            const auto Type = U16(Document, At + 2);
            const quint64 Length = U32(Document, At + 4);
            if (quint64(At) + 8 + Length > quint64(Limit)) {
                Overrun = true;
                break;
            }
            if (Type == 0x2F14) {   // CryptSession10Container
                Reason = QStringLiteral("ppt-encrypted");
                return ExtractFailure::Encrypted;
            }
            if (Version == 0x0F) {
                // MainMaster(0x03F8)의 자리표시 글("마스터 제목 스타일 편집" 등)은 문서 내용이 아니므로 건너뛴다.
                if (Type == 0x03F8) {
                    At += 8 + qsizetype(Length);
                    continue;
                }
                if (Ends.size() >= 64) {
                    Reason = QStringLiteral("ppt-depth");
                    return ExtractFailure::Corrupt;
                }
                Ends.push_back(At + 8 + qsizetype(Length));
                At += 8;
                continue;
            }
            const auto* Data = Document.constData() + At + 8;
            if (Type == 0x0FA0) {           // TextCharsAtom: UTF-16LE. 0x0D 문단, 0x0B 줄바꿈
                for (quint64 I = 0; I + 1 < Length && !Sink.Full(); I += 2) Sink.Append(char16_t(qFromLittleEndian<quint16>(Data + I)));
                Sink.LineBreak();
            } else if (Type == 0x0FA8) {    // TextBytesAtom: UTF-16의 하위 바이트만(Latin-1)
                Sink.AppendLatin1(QByteArrayView(Data, qsizetype(Length)));
                Sink.LineBreak();
            }
            At += 8 + qsizetype(Length);
        }
        if (Overrun && Sink.Size() == 0) {
            Reason = QStringLiteral("ppt-record-range");
            return ExtractFailure::Corrupt;
        }
        return ExtractFailure::None;
    }
}
