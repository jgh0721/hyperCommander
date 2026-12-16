#include "stdafx.h"
#include "contentSegmentReader.hpp"

/// 모듈
#include "postingCodec.hpp"
#include "propsStore.hpp"

/// 공통 라이브러리
#include "commonLibs/storage/crc32c.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QtEndian>
#include <algorithm>
#include <io.h>
#include <limits>
#include <mutex>

namespace hc::index::content
{
    namespace
    {
        using Clock = std::chrono::steady_clock;
        constexpr auto CacheIdle = std::chrono::seconds(5);
        enum BulkSection : size_t { PostingSection, PositionSection, BodySection, BulkCount };
        const std::array<QByteArray, BulkCount> BulkNames{"pm", "cpos", "body"};

        template<typename Row>
        bool readRow(QByteArrayView Bytes, Row& Result)
        {
            if (Bytes.size() != sizeof(Result)) return false;
            std::memcpy(&Result, Bytes.data(), sizeof(Result));
            return true;
        }
    }

    struct ContentSegmentReader::FileMappings
    {
        using View = SegmentMapping::View;

        explicit FileMappings(std::shared_ptr<const SegmentMapping> Mapping) : mapping_(std::move(Mapping)) {}

        bool open(uint64_t Offset, uint64_t Bytes, qsizetype Alignment)
        {
            if (!mapping_ || Bytes > UINT64_MAX - Offset) return false;
            const auto Directory = mapping_->Map(Offset, std::min<uint64_t>(Bytes, format::SectionAlignment));
            if (!Directory.owner_) return false;
            directory_ = ReadSegmentRanges(Directory.bytes_, Bytes, Alignment);
            if (directory_.empty()) return false;
            windowBytes_ = Alignment == format::RecordAlignment ? 128 * 1024 : 4 * 1024 * 1024;
            for (auto& Range : directory_) {
                Range.offset_ += Offset;
                const auto Bulk = std::find(BulkNames.begin(), BulkNames.end(), Range.name_);
                if (Bulk != BulkNames.end()) {
                    bulk_[Bulk - BulkNames.begin()] = Range;
                } else {
                    auto Mapped = mapping_->Map(Range.offset_, Range.bytes_);
                    if (Range.bytes_ && !Mapped.owner_) return false;
                    fixed_.insert(Range.name_, std::move(Mapped));
                    if (Range.name_ == "dict") dict_ = Range;
                }
            }
            return true;
        }

        View bulk(BulkSection Kind, bool Pin = false) const
        {
            const auto& Range = bulk_[Kind];
            if (!Range.bytes_) return {};
            QMutexLocker Lock(&bulkMutex_);
            lastBulkRead_ = Clock::now();
            auto& Mapped = active_[Kind];
            if (!Mapped.owner_) Mapped = mapping_->Map(Range.offset_, Range.bytes_);
            if (Pin) pinned_[Kind] = true;
            return Mapped;
        }

        void releaseIdle(Clock::time_point Now) const
        {
            std::unique_lock Lock(bulkMutex_, std::try_to_lock);
            if (!Lock || Now - lastBulkRead_ < CacheIdle) return;
            for (size_t I = 0; I < active_.size(); ++I)
                if (!pinned_[I]) active_[I] = {};
        }

        bool verify() const
        {
            constexpr uint64_t Window = 4 * 1024 * 1024;
            for (const auto& Range : directory_) {
                uint32_t Crc = 0;
                for (uint64_t At = 0; At < Range.bytes_;) {
                    const auto Bytes = std::min(Window, Range.bytes_ - At);
                    const auto View = mapping_->Map(Range.offset_ + At, Bytes);
                    if (!View.owner_) return false;
                    Crc = storage::Crc32c(View.bytes_.data(), size_t(Bytes), Crc);
                    At += Bytes;
                }
                if (Crc != Range.crc_) return false;
            }
            return true;
        }

        std::shared_ptr<const SegmentMapping> mapping_;
        std::vector<SegmentSectionRange> directory_;
        QHash<QByteArray, View> fixed_;
        std::array<SegmentSectionRange, BulkCount> bulk_{};
        SegmentSectionRange dict_{};
        uint64_t windowBytes_ = 0;
        mutable QMutex bulkMutex_;
        mutable std::array<View, BulkCount> active_;
        mutable std::array<bool, BulkCount> pinned_{};
        mutable Clock::time_point lastBulkRead_;
    };

    ContentSegmentReader::ContentSegmentReader() = default;
    ContentSegmentReader::~ContentSegmentReader() = default;

    void ContentSegmentReader::close()
    {
        image_ = {};
        meta_ = {};
        dictionaryHeader_ = {};
        groups_ = dictionary_ = postings_ = positions_ = {};
        postingBytes_ = positionBytes_ = 0;
        body_ = {};
        cache_ = {};
        file_.reset();
        lastBodyRead_ = {};
    }

    bool ContentSegmentReader::Open(const QString& Path, bool Verify)
    {
        QFile File(Path);
        if (!File.open(QIODevice::ReadOnly)) {
            close();
            return false;
        }
        return OpenMapped(SegmentMapping::Open(_get_osfhandle(File.handle())), 0, File.size(), format::SectionAlignment, Verify);
    }

    bool ContentSegmentReader::OpenMapped(std::shared_ptr<const SegmentMapping> Mapping, uint64_t Offset, uint64_t Bytes,
        qsizetype Alignment, bool Verify)
    {
        close();
        file_ = std::make_unique<FileMappings>(std::move(Mapping));
        if (file_->open(Offset, Bytes, Alignment) && openSections(Verify)) return true;
        close();
        return false;
    }

    bool ContentSegmentReader::OpenView(QByteArrayView Bytes, qsizetype Alignment, bool Verify)
    {
        close();
        if (openImage(Bytes, Alignment, Verify)) return true;
        close();
        return false;
    }

    bool ContentSegmentReader::openImage(QByteArrayView Bytes, qsizetype Alignment, bool Verify)
    {
        return image_.Open(Bytes, Alignment) && openSections(Verify);
    }

    bool ContentSegmentReader::openSections(bool Verify)
    {
        if (Verify && !VerifySections()) return false;
        for (auto Name : format::SegmentSections) {
            const QByteArray Key(Name.data(), Name.size());
            if (file_) {
                if (std::none_of(file_->directory_.begin(), file_->directory_.end(),
                    [&](const SegmentSectionRange& Item) { return Item.name_ == Key; })) return false;
            } else if (!image_.Contains(Key)) {
                return false;
            }
        }
        if (!readRow(Section("meta"), meta_) || meta_.tokenizerVersion_ != format::TokenizerVersion) return false;
        const bool Props = file_ ? file_->fixed_.contains("props") : image_.Contains("props");
        if (Props ? (meta_.version_ != props::SegmentVersion || !props::Validate(Section("props")))
                  : meta_.version_ != format::Version) return false;
        const auto Dict = Section("dict");
        if (Dict.size() < sizeof(dictionaryHeader_) || !readRow(Dict.first(sizeof(dictionaryHeader_)), dictionaryHeader_))
            return false;
        const auto Count = dictionaryHeader_.keys_;
        if (dictionaryHeader_.groups_ != (uint64_t(Count) + format::DictionaryGroupKeys - 1) / format::DictionaryGroupKeys)
            return false;
        const auto GroupBytes = uint64_t(dictionaryHeader_.groups_) * sizeof(format::DictionaryGroup);
        if (GroupBytes > quint64(Dict.size() - sizeof(dictionaryHeader_))) return false;
        groups_ = Dict.sliced(sizeof(dictionaryHeader_), GroupBytes);
        dictionary_ = Dict.sliced(sizeof(dictionaryHeader_) + GroupBytes);
        postings_ = image_.Section("pm");
        positions_ = image_.Section("cpos");
        postingBytes_ = file_ ? file_->bulk_[PostingSection].bytes_ : postings_.size();
        positionBytes_ = file_ ? file_->bulk_[PositionSection].bytes_ : positions_.size();
        if ((!Count && (!dictionary_.empty() || postingBytes_ || positionBytes_)) ||
            (Count && (dictionary_.empty() || !postingBytes_))) return false;
        const auto Docs = Section("docs"), Blocks = Section("blocks");
        const bool Opened = file_ ? body_.Open(Docs, Blocks, file_->bulk_[BodySection].bytes_)
            : body_.Open(Docs, Blocks, image_.Section("body"));
        return Opened && body_.Count() == meta_.documents_;
    }

    bool ContentSegmentReader::VerifySections() const { return file_ ? file_->verify() : image_.VerifySections(); }

    QByteArrayView ContentSegmentReader::Section(const QByteArray& Name) const
    {
        if (!file_) return image_.Section(Name);
        const auto Bulk = std::find(BulkNames.begin(), BulkNames.end(), Name);
        if (Bulk != BulkNames.end()) return file_->bulk(BulkSection(Bulk - BulkNames.begin()), true).bytes_;
        const auto Found = file_->fixed_.constFind(Name);
        return Found == file_->fixed_.cend() ? QByteArrayView{} : Found->bytes_;
    }

    format::DictionaryGroup ContentSegmentReader::group(uint32_t Index) const
    {
        format::DictionaryGroup Result;
        std::memcpy(&Result, groups_.data() + size_t(Index) * sizeof(Result), sizeof(Result));
        return Result;
    }

    uint32_t ContentSegmentReader::groupFor(Gram Key) const
    {
        uint32_t First = 0, Last = dictionaryHeader_.groups_;
        while (First < Last) {
            const auto Middle = First + (Last - First) / 2;
            if (group(Middle).firstKey_ <= Key) First = Middle + 1;
            else Last = Middle;
        }
        return First ? First - 1 : 0;
    }

    bool ContentSegmentReader::readTerm(const char*& Data, const char* End, Gram Key,
        uint64_t Post, uint64_t Pos, Term& Output) const
    {
        uint64_t Flags, PostBytes, PosBytes;
        if (!ReadVarint(Data, End, Flags) || Flags < 2 || (Flags >> 1) > meta_.documents_
            || !ReadVarint(Data, End, PostBytes) || !ReadVarint(Data, End, PosBytes)
            || !PostBytes || Post > postingBytes_ || PostBytes > postingBytes_ - Post
            || Pos > positionBytes_ || PosBytes > positionBytes_ - Pos
            || bool(PosBytes) != HasInitialPositions(Key)) return false;
        Output = {Key, Post, PostBytes, Pos, PosBytes, uint32_t(Flags >> 1), bool(Flags & 1)};
        return true;
    }

    bool ContentSegmentReader::nextTerm(TermCursor& Cursor, std::optional<Term>& Output, Stream& Reader) const
    {
        Output.reset();
        if (Cursor.ordinal_ == dictionaryHeader_.keys_) return true;
        const bool First = Cursor.ordinal_ % format::DictionaryGroupKeys == 0;
        if (First) {
            const auto [Key, Offset, Post, Pos] = group(Cursor.ordinal_ / format::DictionaryGroupKeys);
            if (Offset >= quint64(dictionary_.size())) return false;
            Cursor.offset_ = Offset;
            Cursor.key_ = Key;
            Cursor.posting_ = Post;
            Cursor.position_ = Pos;
        }
        uint64_t Delta;
        auto& [Offset, Post, Pos, Key, Ordinal] = Cursor;
        auto Bytes = dictionary_.sliced(Offset);
        if (file_) {
            constexpr qsizetype MaxTermBytes = 4 * 10;
            Bytes = Reader.read(file_->dict_, Reader.dictWindow_,
                file_->dict_.bytes_ - dictionary_.size() + Offset, std::min(MaxTermBytes, Bytes.size()));
        }
        if (Bytes.empty()) return false;
        auto Data = Bytes.data();
        const auto End = Bytes.end();
        if (!ReadVarint(Data, End, Delta) || (First ? Delta != 0 : !Delta) || Delta > UINT64_MAX - Key) return false;
        Key += Delta;
        Term Row{};
        if (!readTerm(Data, End, Key, Post, Pos, Row)) return false;
        Output = Row;
        Post += Row.postBytes_;
        Pos += Row.posBytes_;
        Offset += Data - Bytes.data();
        ++Ordinal;
        return true;
    }

    bool ContentSegmentReader::visitTerms(Gram First, Gram EndKey, const std::function<bool(const Term&)>& Visit) const
    {
        for (auto Index = groupFor(First); Index < dictionaryHeader_.groups_; ++Index) {
            auto [Key, Offset, Post, Pos] = group(Index);
            if (Key >= EndKey) return true;
            if (Offset >= quint64(dictionary_.size())) return false;
            auto Data = dictionary_.data() + Offset;
            const auto End = dictionary_.end();
            const auto Keys = std::min(format::DictionaryGroupKeys, dictionaryHeader_.keys_ - Index * format::DictionaryGroupKeys);
            for (uint32_t I = 0; I < Keys; ++I) {
                uint64_t Delta;
                if (!ReadVarint(Data, End, Delta) || (I ? !Delta : Delta != 0) || Delta > UINT64_MAX - Key) return false;
                Key += Delta;
                if (Key >= EndKey) return true;
                Term Row{};
                if (!readTerm(Data, End, Key, Post, Pos, Row) || (Key >= First && !Visit(Row))) return false;
                Post += Row.postBytes_;
                Pos += Row.posBytes_;
            }
        }
        return true;
    }

    std::optional<ContentSegmentReader::Term> ContentSegmentReader::term(Gram Key) const
    {
        if (Key == UINT64_MAX) return std::nullopt;
        std::optional<Term> Result;
        if (!visitTerms(Key, Key + 1, [&](const Term& Row) {
            Result = Row;
            return true;
        })) return std::nullopt;
        return Result;
    }

    DocumentId ContentSegmentReader::DocumentCount() const { return meta_.documents_; }

    DocumentId ContentSegmentReader::PostingCount(Gram Key) const
    {
        const auto Row = term(Key);
        return Row ? Row->count_ : 0;
    }

    bool ContentSegmentReader::VisitKeys(Gram First, Gram End, const std::function<bool(Gram)>& Visit) const
    {
        return visitTerms(First, End, [&](const Term& Row) { return Visit(Row.key_); });
    }

    bool ContentSegmentReader::ReadPostings(Gram Key, Postings& Output) const
    {
        const auto Row = term(Key);
        if (!Row) {
            Output.clear();
            return false;
        }
        const auto Page = file_ ? file_->bulk(PostingSection) : FileMappings::View{{}, postings_};
        return !Page.bytes_.empty() && DecodePostings(Page.bytes_.sliced(Row->postOffset_, Row->postBytes_),
            Row->count_, meta_.documents_, Row->bitmap_, Output);
    }

    bool ContentSegmentReader::ReadPositions(Gram Key, DocumentId Document, std::vector<uint32_t>& Output) const
    {
        const auto Row = term(Key);
        if (!Row || !Row->posBytes_) return false;
        const auto Posting = file_ ? file_->bulk(PostingSection) : FileMappings::View{{}, postings_};
        const auto Position = file_ ? file_->bulk(PositionSection) : FileMappings::View{{}, positions_};
        if (Posting.bytes_.empty() || Position.bytes_.empty()) return false;
        const auto Ordinal = PostingOrdinal(Posting.bytes_.sliced(Row->postOffset_, Row->postBytes_),
            Row->count_, meta_.documents_, Row->bitmap_, Document);
        return Ordinal && DecodePositions(Position.bytes_.sliced(Row->posOffset_, Row->posBytes_), Row->count_, *Ordinal, Output);
    }

    std::optional<ContentId> ContentSegmentReader::ContentOf(DocumentId Id) const
    {
        const auto Row = body_.Document(Id);
        return Row ? std::optional(Row->content_) : std::nullopt;
    }

    std::optional<QString> ContentSegmentReader::ReadBody(DocumentId Id, BodyStore::Cache& Cache) const
    {
        if (!file_) return body_.Read(Id, Cache);
        const auto View = file_->bulk(BodySection);
        return body_.Read(Id, Cache, View.bytes_);
    }

    std::optional<QString> ContentSegmentReader::ReadBody(DocumentId Id) const
    {
        QMutexLocker Lock(&cacheMutex_);
        lastBodyRead_ = Clock::now();
        return ReadBody(Id, cache_);
    }

    void ContentSegmentReader::ReleaseIdleCache() const
    {
        const auto Now = Clock::now();
        if (file_) file_->releaseIdle(Now);
        std::unique_lock Lock(cacheMutex_, std::try_to_lock);
        if (Lock && Now - lastBodyRead_ >= CacheIdle) cache_ = {};
    }

    QByteArrayView ContentSegmentReader::Stream::read(const SegmentSectionRange& Range, Window& Window,
        uint64_t Offset, uint64_t Bytes)
    {
        const auto WindowBytes = uint64_t(Window.data_.bytes_.size());
        if (Offset >= Window.offset_ && Offset - Window.offset_ <= WindowBytes
            && Bytes <= WindowBytes - (Offset - Window.offset_))
            return Window.data_.bytes_.sliced(Offset - Window.offset_, Bytes);
        if (!Bytes || Offset > Range.bytes_ || Bytes > Range.bytes_ - Offset) return {};
        const auto& File = *index_.file_;
        // 저널 구역은 페이지에 맞춰 열되 한 구역의 앞부분을 넘어가지 않는다.
        const auto Aligned = Offset - std::min(Offset, (Range.offset_ + Offset) % format::SectionAlignment);
        const auto Size = std::min(Range.bytes_ - Aligned, std::max(File.windowBytes_, Offset + Bytes - Aligned));
        Window = {File.mapping_->Map(Range.offset_ + Aligned, Size), Aligned};
        return Window.data_.owner_ ? Window.data_.bytes_.sliced(Offset - Aligned, Bytes) : QByteArrayView{};
    }

    bool ContentSegmentReader::Stream::NextTerm(TermCursor& Cursor, std::optional<Term>& Output)
    {
        return index_.nextTerm(Cursor, Output, *this);
    }

    bool ContentSegmentReader::Stream::ReadPostings(const Term& Row, Postings& Output)
    {
        const auto Data = index_.file_
            ? read(index_.file_->bulk_[PostingSection], postingWindow_, Row.postOffset_, Row.postBytes_)
            : index_.postings_.sliced(Row.postOffset_, Row.postBytes_);
        return DecodePostings(Data, Row.count_, index_.DocumentCount(), Row.bitmap_, Output);
    }

    bool ContentSegmentReader::Stream::VisitPositionRows(const Term& Row, const std::function<bool(uint32_t, QByteArrayView)>& Visit)
    {
        if (!index_.file_)
            return VisitEncodedPositionRows(index_.positions_.sliced(Row.posOffset_, Row.posBytes_), Row.count_, Visit);
        const auto& Range = index_.file_->bulk_[PositionSection];
        constexpr auto Step = format::PostingSkipInterval;
        if (Row.count_ <= Step) {
            const auto Page = read(Range, positionWindow_, Row.posOffset_, Row.posBytes_);
            return VisitEncodedPositionRows(Page, Row.count_, Visit);
        }
        constexpr uint64_t SkipBytes = sizeof(uint64_t);
        const auto TableBytes = uint64_t((Row.count_ - 1) / Step) * SkipBytes;
        if (Row.posBytes_ <= TableBytes) return false;
        const auto DataBytes = Row.posBytes_ - TableBytes;
        uint64_t Start = 0;
        for (uint32_t I = 0; I < Row.count_;) {
            const auto Count = std::min(Step, Row.count_ - I);
            auto End = DataBytes;
            if (I + Count < Row.count_) {
                const auto Table = read(Range, positionTableWindow_,
                    Row.posOffset_ + DataBytes + uint64_t(I / Step) * SkipBytes, SkipBytes);
                if (Table.empty()) return false;
                End = qFromLittleEndian<uint64_t>(Table.data());
                if (End > DataBytes) return false;
            }
            if (End <= Start) return false;
            const auto Page = read(Range, positionWindow_, Row.posOffset_ + Start, End - Start);
            if (!VisitEncodedPositionRows(Page, Count, [&](uint32_t Ordinal, QByteArrayView Data) {
                return Visit(I + Ordinal, Data);
            })) return false;
            Start = End;
            I += Count;
        }
        return true;
    }

    std::optional<QString> ContentSegmentReader::Stream::ReadBody(DocumentId Id, BodyStore::Cache& Cache)
    {
        if (!index_.file_) return index_.body_.Read(Id, Cache);
        return index_.body_.Read(Id, Cache, [&](uint64_t Offset, uint32_t Bytes) {
            return read(index_.file_->bulk_[BodySection], bodyWindow_, Offset, Bytes);
        });
    }

    std::optional<QByteArrayView> ContentSegmentReader::Stream::ReadBodyUtf8(DocumentId Id, BodyStore::Cache& Cache,
        QByteArray& Scratch, const std::atomic_bool* Cancel)
    {
        const QByteArrayView Body = index_.file_ ? QByteArrayView{} : index_.Section("body");
        return index_.body_.ReadUtf8(Id, Cache, Scratch, [&](uint64_t Offset, uint32_t Bytes) {
            if (index_.file_) return read(index_.file_->bulk_[BodySection], bodyWindow_, Offset, Bytes);
            return Offset <= uint64_t(Body.size()) && Bytes <= uint64_t(Body.size()) - Offset
                ? Body.sliced(Offset, Bytes) : QByteArrayView{};
        }, Cancel);
    }
}
