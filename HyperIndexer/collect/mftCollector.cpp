#include "stdafx.h"
#include "mftCollector.hpp"
#include "mftRecord.hpp"
#include <QScopeGuard>
#include <winioctl.h>
#include <algorithm>
#include <map>

namespace hc::index
{
    namespace
    {
        using namespace ntfs;
        constexpr quint64 NumberMask = 0x0000ffffffffffffULL;
        constexpr DWORD Chunk = 4u << 20;
        struct Stream {
            std::vector<Extent> runs_;
            quint64 size_ = 0;
            QByteArray resident_;
        };
        struct Disk {
            HANDLE handle_ = INVALID_HANDLE_VALUE;
            char* buffer_ = nullptr;
            NTFS_VOLUME_DATA_BUFFER volume_{};
            ~Disk() {
                if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
                if (buffer_) VirtualFree(buffer_, 0, MEM_RELEASE);
            }
            bool open(const QString& Root)
            {
                if (Root.size() != 3 || VolumeId(Root).isEmpty()) return false;
                const auto Device = (QStringLiteral("\\\\.\\") + Root.left(2)).toStdWString();
                handle_ = CreateFileW(Device.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                DWORD Bytes = 0;
                if (handle_ == INVALID_HANDLE_VALUE || !DeviceIoControl(handle_, FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0,
                    &volume_, sizeof(volume_), &Bytes, nullptr) || Bytes < sizeof(volume_)) return false;
                const auto Sector = volume_.BytesPerSector, Cluster = volume_.BytesPerCluster, Record = volume_.BytesPerFileRecordSegment;
                if (Sector < 512 || Sector > 65536 || !std::has_single_bit(Sector) || Cluster < Sector || !std::has_single_bit(Cluster)
                    || Record < 512 || Record > 65536 || !std::has_single_bit(Record) || volume_.MftStartLcn.QuadPart < 0
                    || volume_.TotalClusters.QuadPart <= volume_.MftStartLcn.QuadPart || volume_.TotalClusters.QuadPart > INT64_MAX / Cluster
                    || volume_.MftValidDataLength.QuadPart <= 0 || volume_.MftValidDataLength.QuadPart % Record) return false;
                buffer_ = static_cast<char*>(VirtualAlloc(nullptr, Chunk + 2 * Sector, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
                return buffer_ != nullptr;
            }
            bool read(quint64 Offset, char* Target, DWORD Size) const
            {
                const auto Sector = volume_.BytesPerSector;
                const auto Limit = quint64(volume_.TotalClusters.QuadPart) * volume_.BytesPerCluster;
                if (Size > Chunk || Offset >= Limit || Size > Limit - Offset) return false;
                const DWORD Skip = Offset % Sector;
                LARGE_INTEGER At{};
                At.QuadPart = Offset - Skip;
                const DWORD Aligned = (Size + Skip + Sector - 1) / Sector * Sector;
                DWORD Read = 0;
                if (!SetFilePointerEx(handle_, At, nullptr, FILE_BEGIN) ||
                    !ReadFile(handle_, buffer_, Aligned, &Read, nullptr) || Read != Aligned) return false;
                std::memcpy(Target, buffer_ + Skip, Size);
                return true;
            }
            bool read(const Stream& File, quint64 Offset, char* Target, DWORD Size) const
            {
                const quint64 Cluster = volume_.BytesPerCluster;
                while (Size) {
                    const auto Vcn = Offset / Cluster;
                    auto Run = std::upper_bound(File.runs_.begin(), File.runs_.end(), Vcn,
                        [](quint64 Key, const Extent& Value) { return Key < Value.first_; });
                    if (Run == File.runs_.begin()) return false;
                    --Run;
                    if (Vcn - Run->first_ >= Run->count_) return false;
                    const auto Within = (Vcn - Run->first_) * Cluster + Offset % Cluster;
                    const DWORD Count = DWORD(std::min({quint64(Size), Run->count_ * Cluster - Within, quint64(Chunk)}));
                    if (!read(Run->disk_ * Cluster + Within, Target, Count)) return false;
                    Offset += Count;
                    Target += Count;
                    Size -= Count;
                }
                return true;
            }
            bool load(const Stream& File, QByteArray& Bytes, quint64 MaxSize) const
            {
                if (File.size_ > MaxSize || File.size_ > UINT32_MAX) return false;
                if (!File.resident_.isEmpty()) { Bytes = File.resident_; return Bytes.size() == File.size_; }
                Bytes.resize(qsizetype(File.size_));
                return read(File, 0, Bytes.data(), DWORD(Bytes.size()));
            }
        };

        bool AppendStream(const Attribute& Item, Stream& File, const Disk& Source)
        {
            if (Item.resident_) {
                if (!File.runs_.empty() || !File.resident_.isEmpty()) return false;
                File.resident_ = Item.value_.toByteArray();
                File.size_ = File.resident_.size();
                return true;
            }
            if (!File.resident_.isEmpty() || !AppendRuns(Item, Source.volume_.TotalClusters.QuadPart, File.runs_)) return false;
            std::sort(File.runs_.begin(), File.runs_.end(), [](const Extent& A, const Extent& B) { return A.first_ < B.first_; });
            if (!Field<quint64>(Item.bytes_, 16)) File.size_ = Field<quint64>(Item.bytes_, 48);
            return true;
        }

        bool Layout(const Disk& Source, Stream& Mft, QByteArray& Bitmap)
        {
            Stream Bits, List;
            QByteArray Record(Source.volume_.BytesPerFileRecordSegment, Qt::Uninitialized);
            if (!Source.read(quint64(Source.volume_.MftStartLcn.QuadPart) * Source.volume_.BytesPerCluster,
                Record.data(), DWORD(Record.size())) || !Fixup(Record)) return false;
            const auto BaseId = quint64(Field<quint16>(Record, 16)) << 48;
            const auto Streams = [&](const Attribute& Item) {
                if (Item.named_) return true;
                if (Item.type_ == 0x80) return AppendStream(Item, Mft, Source);
                if (Item.type_ == 0xb0) return AppendStream(Item, Bits, Source);
                if (Item.type_ == 0x20) return AppendStream(Item, List, Source);
                return true;
            };
            if (!Attributes(Record, Streams)) return false;
            if (List.size_) {
                QByteArray Buffer;
                if (!Source.load(List, Buffer, 64u << 20)) return false;
                QByteArrayView Entries(Buffer);
                std::vector<quint64> References;
                while (!Entries.empty()) {
                    if (Entries.size() < 26) return false;
                    const auto Size = Field<quint16>(Entries, 4);
                    if (Size < 26 || Size > Entries.size()) return false;
                    const auto Id = Field<quint64>(Entries, 16);
                    const auto Kind = Field<quint32>(Entries, 0);
                    if ((Id & NumberMask) && !Entries[6] && (Kind == 0x80 || Kind == 0xb0)
                        && std::find(References.begin(), References.end(), Id) == References.end()) References.push_back(Id);
                    Entries = Entries.sliced(Size);
                }
                for (const auto Id : References) {
                    const auto Number = Id & NumberMask;
                    if (Number > quint64(Source.volume_.MftValidDataLength.QuadPart) / Record.size() ||
                        !Source.read(Mft, Number * Record.size(), Record.data(), DWORD(Record.size())) || !Fixup(Record) ||
                        Field<quint64>(Record, 32) != BaseId || Field<quint16>(Record, 16) != (Id >> 48) || !Attributes(Record, Streams)) return false;
                }
            }
            const auto Count = quint64(Source.volume_.MftValidDataLength.QuadPart) / Record.size();
            if (Count >= VolumeRoot || Mft.size_ < quint64(Source.volume_.MftValidDataLength.QuadPart)
                || Bits.size_ < (Count + 7) / 8) return false;
            return Source.load(Bits, Bitmap, (VolumeRoot / 8ULL) + 65536);
        }

        struct Info {
            quint64 bytes_ = 0, modified_ = 0;
            quint32 attributes_ = 0;
            quint16 sequence_ = 0;
            bool base_ = false, directory_ = false, hasData_ = false;
        };
        struct Link {
            quint64 parent_, id_, fallbackSize_;
            quint32 offset_;
        };
        struct Records {
            QByteArrayView bitmap_;
            std::vector<quint32> first_;
            std::vector<Info> files_;
            std::map<quint64, Info> extra_;
            std::vector<Link> links_;
            QByteArray names_;
            void prepare(QByteArrayView Bitmap, quint64 Count)
            {
                bitmap_ = Bitmap.first(qsizetype((Count + 7) / 8));
                quint32 Used = 0;
                for (qsizetype I = 0; I < bitmap_.size(); ++I) {
                    if ((I % 32) == 0) first_.push_back(Used);
                    Used += std::popcount(quint8(bitmap_[I]));
                }
                files_.resize(Used);
                links_.reserve(Used);
            }
            Info* file(quint64 Number)
            {
                const auto Byte = qsizetype(Number / 8);
                const auto Mask = 1u << (Number % 8);
                if (Byte >= bitmap_.size() || !(quint8(bitmap_[Byte]) & Mask)) return nullptr;
                auto Rank = first_[Byte / 32];
                for (auto I = Byte - Byte % 32; I < Byte; ++I) Rank += std::popcount(quint8(bitmap_[I]));
                Rank += std::popcount(quint8(bitmap_[Byte]) & (Mask - 1));
                return &files_[Rank];
            }
            bool append(QByteArray& Record, quint64 Number)
            {
                if (!Fixup(Record)) return false;
                const auto Flags = Field<quint16>(Record, 22);
                if (!(Flags & 1)) return true;
                const auto Base = Field<quint64>(Record, 32);
                const auto Sequence = Field<quint16>(Record, 16);
                const auto Id = Base ? Base : (quint64(Sequence) << 48) | Number;
                auto* BaseFile = file(Id & NumberMask);
                if (!BaseFile) return true;
                auto& File = Base ? extra_[Id] : *BaseFile;
                if (!Base) {
                    File.base_ = true;
                    File.sequence_ = Sequence;
                    File.directory_ = (Flags & 2) != 0;
                }
                return Attributes(Record, [&](const Attribute& Item) {
                    if (Item.named_) return true;
                    if (Item.type_ == 0x10 && Item.resident_) {
                        if (Item.value_.size() < 36) return false;
                        File.modified_ = Field<quint64>(Item.value_, 8);
                        File.attributes_ = Field<quint32>(Item.value_, 32);
                    } else if (Item.type_ == 0x80 && (Item.resident_ || !Field<quint64>(Item.bytes_, 16))) {
                        File.bytes_ = Item.resident_ ? Item.value_.size() : Field<quint64>(Item.bytes_, 48);
                        File.hasData_ = true;
                    } else if (Item.type_ == 0x30 && Item.resident_ && (Id & NumberMask) >= 16) {
                        if (Item.value_.size() < 66) return false;
                        if (Item.value_[65] == 2) return true;
                        const auto Length = quint8(Item.value_[64]);
                        if (!Length || Item.value_.size() < 66 + 2 * Length) return false;
                        const auto Name = QString::fromUtf16(reinterpret_cast<const char16_t*>(Item.value_.data() + 66), Length);
                        if (Name == "." || Name == ".." || Name.contains('/') || Name.contains(QChar(92)) || Name.contains(QChar::Null))
                            return false;
                        const auto Encoded = Name.toUtf8();
                        if (names_.size() + Encoded.size() + 1 > UINT32_MAX || links_.size() >= VolumeRoot) return false;
                        links_.push_back({Field<quint64>(Item.value_, 0), Id, Field<quint64>(Item.value_, 48), quint32(names_.size())});
                        names_.append(Encoded).append('\0');
                    }
                    return true;
                });
            }
            bool flatten(const QString& Root, const ScopeRules& Rules, CollectedTree& Tree, const std::atomic_bool& Stop)
            {
                const auto* RootFile = file(5);
                if (!RootFile || !RootFile->base_) return false;
                for (const auto& [Id, Extra] : extra_) {
                    auto& File = *file(Id & NumberMask);
                    if (!File.base_ || File.sequence_ != (Id >> 48)) continue;
                    if (!File.modified_) { File.modified_ = Extra.modified_; File.attributes_ = Extra.attributes_; }
                    if (!File.hasData_ && Extra.hasData_) { File.bytes_ = Extra.bytes_; File.hasData_ = true; }
                }
                std::sort(links_.begin(), links_.end(), [](const Link& A, const Link& B) { return A.parent_ < B.parent_; });
                struct Directory { QString path_; quint64 id_; quint32 row_; };
                std::vector<Directory> Pending{{Root, (quint64(RootFile->sequence_) << 48) | 5, VolumeRoot}};
                QSet<quint64> Visited;
                Tree.entries_.reserve(links_.size());
                Tree.names_.reserve(names_.size());
                while (!Pending.empty() && !Stop) {
                    const auto Parent = std::move(Pending.back());
                    Pending.pop_back();
                    if (Visited.contains(Parent.id_)) return false;
                    Visited.insert(Parent.id_);
                    auto It = std::lower_bound(links_.begin(), links_.end(), Parent.id_,
                        [](const Link& Value, quint64 Id) { return Value.parent_ < Id; });
                    for (; It != links_.end() && It->parent_ == Parent.id_; ++It) {
                        const auto& File = *file(It->id_ & NumberMask);
                        if (!File.base_ || File.sequence_ != (It->id_ >> 48)) continue;
                        const char* Bytes = names_.constData() + It->offset_;
                        const auto Name = QString::fromUtf8(Bytes);
                        const auto Path = QDir(Parent.path_).filePath(Name);
                        const auto Attr = File.attributes_ | (File.directory_ ? FILE_ATTRIBUTE_DIRECTORY : 0);
                        if (Rules.Excludes(Path, Name, Attr, false)) continue;
                        const auto Row = quint32(Tree.entries_.size());
                        Tree.entries_.push_back({Parent.row_, quint32(Tree.names_.size()), Attr,
                            File.directory_ ? 0 : File.hasData_ ? File.bytes_ : It->fallbackSize_, File.modified_, {It->id_, 0}});
                        Tree.names_.append(Bytes).append('\0');
                        if (File.directory_ && !(Attr & FILE_ATTRIBUTE_REPARSE_POINT)) Pending.push_back({Path, It->id_, Row});
                    }
                }
                return !Stop;
            }
        };
    }

    bool CollectNtfs(const QString& Root, const ScopeRules& Rules, CollectedTree& Tree, const std::atomic_bool& Stop)
    {
        Disk Source;
        if (!Source.open(Root)) return false;
        Stream Mft;
        QByteArray Bitmap;
        if (!Layout(Source, Mft, Bitmap)) return false;
        const auto Size = Source.volume_.BytesPerFileRecordSegment;
        const auto Length = quint64(Source.volume_.MftValidDataLength.QuadPart);
        Records Parsed;
        Parsed.prepare(Bitmap, Length / Size);
        QByteArray Block(Chunk, Qt::Uninitialized);
        for (quint64 At = 0; At < Length && !Stop; At += Chunk) {
            const auto Bytes = DWORD(std::min(quint64(Chunk), Length - At));
            const auto First = At / Size, End = (At + Bytes) / Size;
            const auto Used = [&](quint64 I) { return (quint8(Bitmap[qsizetype(I / 8)]) & (1u << (I % 8))) != 0; };
            auto Begin = First, Last = End;
            while (Begin < End && !Used(Begin)) ++Begin;
            while (Last > Begin && !Used(Last - 1)) --Last;
            if (Begin == Last) continue;
            if (!Source.read(Mft, Begin * Size, Block.data(), DWORD((Last - Begin) * Size))) return false;
            for (auto I = Begin; I < Last; ++I) {
                if (!Used(I)) continue;
                auto Record = QByteArray::fromRawData(Block.data() + (I - Begin) * Size, Size);
                if (!Parsed.append(Record, I)) return false;
            }
        }
        return !Stop && Parsed.flatten(Root, Rules, Tree, Stop);
    }
}
