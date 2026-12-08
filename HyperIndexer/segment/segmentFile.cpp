#include "stdafx.h"
#include "segmentFile.hpp"
#include <QSaveFile>
#include <QSet>
#include <QScopeGuard>
#include <array>
#include <bit>
#include <limits>

namespace hc::index
{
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
}
