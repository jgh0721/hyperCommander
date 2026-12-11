#include "stdafx.h"
#include "segmentFile.hpp"
#include "commonLibs/storage/crc32c.hpp"
#include <QSaveFile>
#include <QSet>
#include <QScopeGuard>
#include <QtCore/qt_windows.h>
#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <vector>

namespace hc::index
{
    std::shared_ptr<const SegmentMapping> SegmentMapping::Open(qintptr FileHandle)
    {
        const auto Mapping = CreateFileMappingW(reinterpret_cast<HANDLE>(FileHandle), nullptr, PAGE_READONLY, 0, 0, nullptr);
        return Mapping ? std::shared_ptr<const SegmentMapping>(new SegmentMapping(Mapping)) : nullptr;
    }

    SegmentMapping::~SegmentMapping() { CloseHandle(mapping_); }

    SegmentMapping::View SegmentMapping::Map(quint64 Offset, quint64 Bytes) const
    {
        if (!Bytes) return {};
        static const auto Granularity = [] {
            SYSTEM_INFO Info{};
            GetSystemInfo(&Info);
            return quint64(Info.dwAllocationGranularity);
        }();
        const auto Extra = Offset % Granularity;
        const auto Base = Offset - Extra;
        if (Bytes > quint64(std::numeric_limits<qsizetype>::max()) - Extra) return {};
        const auto Address = MapViewOfFile(mapping_, FILE_MAP_READ, DWORD(Base >> 32), DWORD(Base), size_t(Extra + Bytes));
        if (!Address) return {};
        return {std::shared_ptr<const void>(Address, [](const void* Pointer) { UnmapViewOfFile(Pointer); }),
            QByteArrayView(static_cast<const char*>(Address) + Extra, qsizetype(Bytes))};
    }

    namespace
    {
        constexpr qint64 Page = 4096;
        struct Header {
            char magic_[8];
            quint32 version_;
            quint32 count_;
            quint64 size_;
            char reserved_[40];
        };
        struct Entry {
            char name_[24];
            quint64 offset_;
            quint64 size_;
        };
        static_assert(std::endian::native == std::endian::little);
        static_assert(sizeof(Header) == 64 && sizeof(Entry) == 40);
        constexpr int MaxSections = int((Page - sizeof(Header)) / sizeof(Entry));

        bool ValidName(QByteArrayView Name)
        {
            return !Name.empty() && Name.size() < 24 && !Name.contains('\0');
        }
        quint64 Padding(quint64 Size)
        {
            return (Page - Size % Page) % Page;
        }

        constexpr QByteArrayView Checksummed = "CRC32C01";
        constexpr qsizetype CrcOffset = offsetof(Header, reserved_) + Checksummed.size();
        constexpr size_t MaxCheckedSections = (Page - sizeof(Header)) / (sizeof(Entry) + sizeof(quint32));

        struct CheckedEntry { Entry data_; quint32 crc_; };

        bool validAlignment(qsizetype Alignment) { return Alignment == 64 || Alignment == Page; }

        quint64 alignUp(quint64 Size, qsizetype Alignment)
        {
            return (Size + Alignment - 1) & ~quint64(Alignment - 1);
        }

        qsizetype checkedDirectoryBytes(quint32 Count, qsizetype Alignment)
        {
            return qsizetype(alignUp(sizeof(Header) + Count * (sizeof(Entry) + sizeof(quint32)), Alignment));
        }

        quint32 directoryCrc(QByteArrayView Directory)
        {
            constexpr quint32 Zero = 0;
            auto Crc = storage::Crc32c(Directory.data(), CrcOffset);
            Crc = storage::Crc32c(&Zero, sizeof(Zero), Crc);
            return storage::Crc32c(Directory.data() + CrcOffset + sizeof(Zero),
                size_t(Directory.size() - CrcOffset - sizeof(Zero)), Crc);
        }

        qsizetype directoryLength(QByteArrayView Prefix, quint64 ImageBytes, qsizetype Alignment)
        {
            if (!validAlignment(Alignment) || Prefix.size() < qsizetype(sizeof(Header))) return 0;
            Header Head{};
            std::memcpy(&Head, Prefix.data(), sizeof(Head));
            if (std::memcmp(Head.magic_, "HCIXSEG1", 8) || Head.version_ != 1 || !Head.count_
                || Head.count_ > MaxCheckedSections || Head.size_ != ImageBytes
                || std::memcmp(Head.reserved_, Checksummed.data(), Checksummed.size())) return 0;
            const auto Bytes = checkedDirectoryBytes(Head.count_, Alignment);
            return quint64(Bytes) <= ImageBytes ? Bytes : 0;
        }

        QByteArray entryName(const Entry& Item)
        {
            const auto End = static_cast<const char*>(std::memchr(Item.name_, 0, sizeof(Item.name_)));
            return End ? QByteArray(Item.name_, End - Item.name_) : QByteArray{};
        }

        bool readDirectory(QByteArrayView Directory, quint64 Total, qsizetype Alignment, std::vector<CheckedEntry>& Entries)
        {
            const auto Bytes = directoryLength(Directory, Total, Alignment);
            if (!Bytes || Directory.size() < Bytes) return false;
            quint32 Expected = 0;
            std::memcpy(&Expected, Directory.data() + CrcOffset, sizeof(Expected));
            if (directoryCrc(Directory.first(Bytes)) != Expected) return false;
            Header Head{};
            std::memcpy(&Head, Directory.data(), sizeof(Head));
            const auto Checksums = Directory.data() + sizeof(Header) + Head.count_ * sizeof(Entry);
            QSet<QByteArray> Seen;
            Entries.resize(Head.count_);
            quint64 Offset = Bytes;
            for (quint32 I = 0; I < Head.count_; ++I) {
                auto& Item = Entries[I];
                std::memcpy(&Item.data_, Directory.data() + sizeof(Header) + I * sizeof(Entry), sizeof(Entry));
                std::memcpy(&Item.crc_, Checksums + I * sizeof(quint32), sizeof(quint32));
                const auto Name = entryName(Item.data_);
                if (!ValidName(Name) || Seen.contains(Name) || Item.data_.offset_ != Offset
                    || Offset > Total || Item.data_.size_ > Total - Offset) return false;
                Seen.insert(Name);
                Offset += alignUp(Item.data_.size_, Alignment);
            }
            return Offset == Total;
        }

        bool writeAll(QIODevice& Output, QByteArrayView Bytes)
        {
            while (!Bytes.isEmpty()) {
                const auto Written = Output.write(Bytes.data(), Bytes.size());
                if (Written <= 0) return false;
                Bytes = Bytes.sliced(Written);
            }
            return true;
        }

        class SectionSink final : public QIODevice
        {
        public:
            explicit SectionSink(QIODevice& Output) : output_(Output)
            {
                buffer_.reserve(Chunk);
                open(QIODevice::WriteOnly);
            }

            bool Finish() { return flush(); }
            qint64 pos() const override { return position_; }
            uint32_t Crc() const { return crc_; }

        protected:
            qint64 readData(char*, qint64) override { return -1; }
            qint64 writeData(const char* Data, qint64 Size) override
            {
                if (Size < 0 || Size > std::numeric_limits<qint64>::max() - position_) return -1;
                if (Size > Chunk - buffer_.size() && !flush()) return -1;
                if (Size >= Chunk) {
                    if (!writeAll(output_, QByteArrayView(Data, Size))) return -1;
                    crc_ = storage::Crc32c(Data, size_t(Size), crc_);
                } else {
                    buffer_.append(Data, Size);
                }
                position_ += Size;
                return Size;
            }

        private:
            bool flush()
            {
                if (buffer_.isEmpty()) return true;
                if (!writeAll(output_, buffer_)) return false;
                crc_ = storage::Crc32c(buffer_.constData(), size_t(buffer_.size()), crc_);
                buffer_.resize(0);
                return true;
            }

            static constexpr qsizetype Chunk = 256 * 1024;
            QIODevice& output_;
            QByteArray buffer_;
            qint64 position_ = 0;
            uint32_t crc_ = 0;
        };
    }

    bool SegmentFile::Write(const QString& Path, const QList<SegmentSection>& Sections)
    {
        if (Sections.empty() || Sections.size() > MaxSections) return false;
        std::array<char, Page> Directory{};
        Header Head{{'H','C','I','X','S','E','G','1'}, 1, quint32(Sections.size()), Page, {}};
        QSet<QByteArray> Seen;
        for (qsizetype I = 0; I < Sections.size(); ++I) {
            const auto& Section = Sections[I];
            if (!ValidName(Section.name_) || Seen.contains(Section.name_)) return false;
            Seen.insert(Section.name_);
            Entry Item{};
            std::memcpy(Item.name_, Section.name_.constData(), Section.name_.size());
            Item.offset_ = Head.size_;
            Item.size_ = quint64(Section.data_.size());
            const auto Bytes = Item.size_ + Padding(Item.size_);
            if (Bytes > quint64(std::numeric_limits<qint64>::max()) - Head.size_) return false;
            Head.size_ += Bytes;
            std::memcpy(Directory.data() + sizeof(Header) + I * sizeof(Entry), &Item, sizeof(Entry));
        }
        std::memcpy(Directory.data(), &Head, sizeof(Head));
        QSaveFile File(Path);
        if (!File.open(QIODevice::WriteOnly) || File.write(Directory.data(), Page) != Page) return false;
        constexpr std::array<char, Page> Zero{};
        for (const auto& Section : Sections) {
            const auto Bytes = Section.data_.size();
            if (Bytes && File.write(Section.data_.data(), Bytes) != Bytes) return false;
            const auto Tail = qint64(Padding(Bytes));
            if (Tail && File.write(Zero.data(), Tail) != Tail) return false;
        }
        return File.commit();
    }

    bool SegmentFile::Open(const QString& Path)
    {
        sections_.clear();
        if (mapping_) file_.unmap(mapping_);
        mapping_ = nullptr;
        file_.close();
        file_.setFileName(Path);
        if (!file_.open(QIODevice::ReadOnly) || file_.size() < Page) return false;
        const auto Directory = file_.read(Page);
        if (Directory.size() != Page) return false;
        Header Head{};
        std::memcpy(&Head, Directory.constData(), sizeof(Head));
        if (std::memcmp(Head.magic_, "HCIXSEG1", 8) || Head.version_ != 1 || !Head.count_
            || Head.count_ > MaxSections || Head.size_ != quint64(file_.size())) return false;
        auto* Data = file_.map(0, file_.size());
        if (!Data) return false;
        auto Cleanup = qScopeGuard([&] { file_.unmap(Data); });
        QHash<QByteArray, QByteArrayView> Verified;
        quint64 Next = Page;
        for (quint32 I = 0; I < Head.count_; ++I) {
            Entry Item{};
            std::memcpy(&Item, Directory.constData() + sizeof(Header) + I * sizeof(Entry), sizeof(Entry));
            const auto End = static_cast<const char*>(std::memchr(Item.name_, 0, sizeof(Item.name_)));
            if (!End) return false;
            const QByteArray Name(Item.name_, End - Item.name_);
            if (!ValidName(Name) || Verified.contains(Name) || Item.offset_ != Next
                || Next > Head.size_ || Item.size_ > Head.size_ - Next) return false;
            Verified.insert(Name, QByteArrayView(reinterpret_cast<const char*>(Data + Next), qsizetype(Item.size_)));
            Next += Item.size_ + Padding(Item.size_);
        }
        if (Next != Head.size_) return false;
        mapping_ = Data;
        Cleanup.dismiss();
        sections_ = std::move(Verified);
        return true;
    }

    bool SegmentImage::Open(QByteArrayView Bytes, qsizetype Alignment)
    {
        sections_.clear();
        std::vector<CheckedEntry> Entries;
        if (!readDirectory(Bytes, quint64(Bytes.size()), Alignment, Entries)) return false;
        for (const auto& Item : Entries)
            sections_.insert(entryName(Item.data_), {Bytes.sliced(Item.data_.offset_, Item.data_.size_), Item.crc_});
        return true;
    }

    std::vector<SegmentSectionRange> ReadSegmentRanges(QByteArrayView Directory, quint64 Total, qsizetype Alignment)
    {
        std::vector<CheckedEntry> Entries;
        if (!readDirectory(Directory, Total, Alignment, Entries)) return {};
        std::vector<SegmentSectionRange> Ranges;
        Ranges.reserve(Entries.size());
        for (const auto& Entry : Entries)
            Ranges.push_back({entryName(Entry.data_), Entry.data_.offset_, Entry.data_.size_, Entry.crc_});
        return Ranges;
    }

    bool SegmentImage::VerifySections() const
    {
        return !sections_.isEmpty() && std::all_of(sections_.begin(), sections_.end(), [](const CheckedSection& Item) {
            return storage::Crc32c(Item.data_.data(), size_t(Item.data_.size())) == Item.crc_;
        });
    }

    QByteArrayView SegmentImage::Section(const QByteArray& Name) const
    {
        const auto It = sections_.constFind(Name);
        return It == sections_.cend() ? QByteArrayView{} : It->data_;
    }

    bool WriteSegmentImage(QIODevice& Output, std::span<const SegmentStreamSection> Sections, qsizetype Alignment)
    {
        if (!validAlignment(Alignment) || Sections.empty() || Sections.size() > MaxCheckedSections
            || Output.isSequential() || !Output.isWritable()) return false;
        const auto Start = Output.pos();
        if (Start < 0 || Start > std::numeric_limits<qint64>::max() - Page) return false;
        const auto DirectoryBytes = checkedDirectoryBytes(quint32(Sections.size()), Alignment);
        QByteArray Directory(DirectoryBytes, char(0));
        if (!writeAll(Output, Directory)) return false;
        Header Head{{'H','C','I','X','S','E','G','1'}, 1, quint32(Sections.size()), quint64(DirectoryBytes), {}};
        std::memcpy(Head.reserved_, Checksummed.data(), Checksummed.size());
        std::array<char, Page> Zero{};
        QByteArray Chunk(256 * 1024, Qt::Uninitialized);
        QSet<QByteArray> Seen;
        for (size_t I = 0; I < Sections.size(); ++I) {
            const auto& Section = Sections[I];
            const auto Source = Section.source_;
            if (!ValidName(Section.name_) || Seen.contains(Section.name_) || (bool(Source) == bool(Section.stream_))) return false;
            if (Source && (!Source->isReadable() || Source->isSequential() || !Source->seek(0) || Source->size() < 0)) return false;
            Seen.insert(Section.name_);
            Entry Item{};
            std::memcpy(Item.name_, Section.name_.constData(), Section.name_.size());
            Item.offset_ = Head.size_;
            quint32 Crc = 0;
            if (Source) {
                Item.size_ = quint64(Source->size());
                for (quint64 Left = Item.size_; Left;) {
                    const auto Got = Source->read(Chunk.data(), qint64(std::min<quint64>(Left, Chunk.size())));
                    if (Got <= 0 || !writeAll(Output, QByteArrayView(Chunk.data(), Got))) return false;
                    Crc = storage::Crc32c(Chunk.data(), size_t(Got), Crc);
                    Left -= Got;
                }
            } else {
                SectionSink Buffer(Output);
                if (!Section.stream_(Buffer) || !Buffer.Finish()) return false;
                Item.size_ = Buffer.pos();
                Crc = Buffer.Crc();
            }
            const auto Extent = alignUp(Item.size_, Alignment);
            if (Extent > quint64(std::numeric_limits<qint64>::max() - Start) - Head.size_) return false;
            if (!writeAll(Output, QByteArrayView(Zero.data(), Extent - Item.size_))) return false;
            std::memcpy(Directory.data() + sizeof(Header) + I * sizeof(Entry), &Item, sizeof(Item));
            std::memcpy(Directory.data() + sizeof(Header) + Sections.size() * sizeof(Entry) + I * sizeof(quint32),
                &Crc, sizeof(Crc));
            Head.size_ += Extent;
        }
        std::memcpy(Directory.data(), &Head, sizeof(Head));
        const auto Crc = directoryCrc(Directory);
        std::memcpy(Directory.data() + CrcOffset, &Crc, sizeof(Crc));
        return Output.seek(Start) && writeAll(Output, Directory) && Output.seek(Start + qint64(Head.size_));
    }

    bool WriteSegmentImage(const QString& Path, std::span<const SegmentStreamSection> Sections, qsizetype Alignment)
    {
        QSaveFile File(Path);
        return File.open(QIODevice::WriteOnly) && WriteSegmentImage(File, Sections, Alignment) && File.commit();
    }

    bool VerifySegmentImage(QIODevice& Input, qsizetype Alignment)
    {
        if (!Input.isReadable() || Input.isSequential() || !Input.seek(0) || Input.size() < 0) return false;
        const auto Total = quint64(Input.size());
        auto Directory = Input.read(sizeof(Header));
        const auto Length = directoryLength(Directory, Total, Alignment);
        if (!Length) return false;
        Directory += Input.read(Length - sizeof(Header));
        std::vector<CheckedEntry> Entries;
        if (!readDirectory(Directory, Total, Alignment, Entries)) return false;
        QByteArray Chunk(256 * 1024, Qt::Uninitialized);
        for (const auto& Item : Entries) {
            if (!Input.seek(Item.data_.offset_)) return false;
            quint32 Crc = 0;
            for (auto Left = Item.data_.size_; Left;) {
                const auto Got = Input.read(Chunk.data(), qint64(std::min<quint64>(Left, Chunk.size())));
                if (Got <= 0) return false;
                Crc = storage::Crc32c(Chunk.data(), size_t(Got), Crc);
                Left -= Got;
            }
            if (Crc != Item.crc_) return false;
        }
        return true;
    }
}
