#pragma once

/// 모듈
#include "contentFormat.hpp"
#include "contentTokenizer.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QByteArray>
#include <QByteArrayView>
#include <QIODevice>
#include <QString>
#include <array>
#include <functional>
#include <memory>
#include <optional>

namespace hc::index::content
{
    using ContentId = uint32_t;

    struct BodyDocument
    {
        ContentId content_;
        uint32_t block_;
        uint32_t start_;
        uint32_t bytes_;
    };

    struct BodyBlock
    {
        uint64_t start_;
        uint32_t stored_;
        uint32_t decoded_;
    };
    static_assert(sizeof(BodyDocument) == 16 && sizeof(BodyBlock) == 16);

    class BodyWriter
    {
    public:
        BodyWriter(QIODevice& Documents, QIODevice& Blocks, QIODevice& Body);
        ~BodyWriter();
        bool Add(ContentId Content, QByteArrayView Utf8);
        bool Finish();
    private:
        bool flushBlock();
        struct Encoder;
        std::unique_ptr<Encoder> encoder_;
        QIODevice& documents_;
        QIODevice& blocks_;
        QIODevice& body_;
        QByteArray raw_;
        uint32_t nextBlock_ = 0;
    };

    class BodyStore
    {
    public:
        class Cache
        {
            friend class BodyStore;
            struct Slot
            {
                QByteArray bytes_;
                uint64_t age_ = 0;
                uint32_t block_ = UINT32_MAX;
            };
            std::array<Slot, format::BodyCacheBlocks> slots_;
            uint64_t nextAge_ = 0;
        };

        bool Open(QByteArrayView Documents, QByteArrayView Blocks, QByteArrayView Body);
        bool Open(QByteArrayView Documents, QByteArrayView Blocks, uint64_t BodyBytes);
        DocumentId Count() const;
        std::optional<BodyDocument> Document(DocumentId Id) const;
        std::optional<BodyBlock> Block(uint32_t Id) const;
        std::optional<QString> Read(DocumentId Id, Cache& Cache) const;
        std::optional<QString> Read(DocumentId Id, Cache& Cache, QByteArrayView Body) const;
        using ReadBytes = std::function<QByteArrayView(uint64_t, uint32_t)>;
        std::optional<QString> Read(DocumentId Id, Cache& Cache, const ReadBytes& Load) const;
    private:
        template<typename Loader>
        QByteArrayView readBlock(uint32_t Id, Cache& Cache, const Loader& Load) const;
        template<typename Loader>
        std::optional<QString> read(DocumentId Id, Cache& Cache, const Loader& Load) const;
        QByteArrayView documents_;
        QByteArrayView blocks_;
        QByteArrayView body_;
        uint64_t bodyBytes_ = 0;
    };
}
