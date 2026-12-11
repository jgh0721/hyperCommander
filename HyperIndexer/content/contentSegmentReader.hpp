#pragma once

/// 모듈
#include "bodyStore.hpp"
#include "contentQuery.hpp"
#include "segment/segmentFile.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QMutex>
#include <chrono>

namespace hc::index::content
{
    class ContentSegmentReader final : public QueryIndex
    {
    public:
        struct Term
        {
            Gram key_;
            uint64_t postOffset_, postBytes_, posOffset_, posBytes_;
            uint32_t count_;
            bool bitmap_;
        };
        class TermCursor
        {
            friend class ContentSegmentReader;
            uint64_t offset_ = 0, posting_ = 0, position_ = 0;
            Gram key_ = 0;
            uint32_t ordinal_ = 0;
        };
        class Stream
        {
        public:
            explicit Stream(const ContentSegmentReader& Index) : index_(Index) {}
            bool NextTerm(TermCursor& Cursor, std::optional<Term>& Output);
            bool ReadPostings(const Term& Row, Postings& Output);
            bool VisitPositionRows(const Term& Row, const std::function<bool(uint32_t, QByteArrayView)>& Visit);
            std::optional<QString> ReadBody(DocumentId Id, BodyStore::Cache& Cache);
            std::optional<QByteArrayView> ReadBodyUtf8(DocumentId Id, BodyStore::Cache& Cache, QByteArray& Scratch,
                const std::atomic_bool* Cancel);
            void ReleaseBody() { bodyWindow_ = {}; }
        private:
            friend class ContentSegmentReader;
            struct Window
            {
                SegmentMapping::View data_;
                uint64_t offset_ = 0;
            };
            QByteArrayView read(const SegmentSectionRange& Range, Window& Window, uint64_t Offset, uint64_t Bytes);
            const ContentSegmentReader& index_;
            Window dictWindow_, postingWindow_, positionWindow_, positionTableWindow_, bodyWindow_;
        };

        ContentSegmentReader();
        ~ContentSegmentReader() override;
        bool Open(const QString& Path, bool VerifySections = false);
        bool OpenMapped(std::shared_ptr<const SegmentMapping> Mapping, uint64_t Offset, uint64_t Bytes, qsizetype Alignment,
            bool VerifySections = false);
        bool OpenView(QByteArrayView Bytes, qsizetype Alignment, bool VerifySections = false);
        bool VerifySections() const;
        uint64_t PostingRows() const { return meta_.postings_; }
        std::optional<ContentId> ContentOf(DocumentId Id) const;
        std::optional<BodyDocument> BodyLocation(DocumentId Id) const { return body_.Document(Id); }
        QByteArrayView Section(const QByteArray& Name) const;
        std::optional<QString> ReadBody(DocumentId Id, BodyStore::Cache& Cache) const;
        void ReleaseIdleCache() const;

        DocumentId DocumentCount() const override;
        DocumentId PostingCount(Gram Key) const override;
        bool VisitKeys(Gram First, Gram End, const std::function<bool(Gram)>& Visit) const override;
        bool ReadPostings(Gram Key, Postings& Output) const override;
        bool ReadPositions(Gram Key, DocumentId Document, std::vector<uint32_t>& Output) const override;
        std::optional<QString> ReadBody(DocumentId Id) const override;
    private:
        struct FileMappings;
        void close();
        bool openImage(QByteArrayView Bytes, qsizetype Alignment, bool VerifySections);
        bool openSections(bool VerifySections);
        format::DictionaryGroup group(uint32_t Index) const;
        uint32_t groupFor(Gram Key) const;
        bool readTerm(const char*& Data, const char* End, Gram Key, uint64_t Post, uint64_t Pos, Term& Output) const;
        bool nextTerm(TermCursor& Cursor, std::optional<Term>& Output, Stream& Reader) const;
        bool visitTerms(Gram First, Gram End, const std::function<bool(const Term&)>& Visit) const;
        std::optional<Term> term(Gram Key) const;

        std::unique_ptr<FileMappings> file_;
        SegmentImage image_;
        format::SegmentMeta meta_{};
        format::DictionaryHeader dictionaryHeader_{};
        QByteArrayView groups_, dictionary_, postings_, positions_;
        uint64_t postingBytes_ = 0, positionBytes_ = 0;
        BodyStore body_;
        mutable QMutex cacheMutex_;
        mutable BodyStore::Cache cache_;
        mutable std::chrono::steady_clock::time_point lastBodyRead_;
    };
}
