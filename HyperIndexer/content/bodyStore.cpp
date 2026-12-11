#include "stdafx.h"
#include "bodyStore.hpp"

/// 외부 라이브러리
#include <lz4.h>
#include <lz4hc.h>

/// 플랫폼/프레임워크 헤더파일
#include <algorithm>
#include <bit>

namespace hc::index::content
{
    namespace
    {
        static_assert(std::endian::native == std::endian::little);
        constexpr int Level = 9;

        template<typename T>
        bool writeRow(QIODevice& Output, const T& Row)
        {
            return Output.write(reinterpret_cast<const char*>(&Row), sizeof(Row)) == sizeof(Row);
        }

        template<typename T>
        std::optional<T> rowAt(QByteArrayView View, uint32_t Id)
        {
            const auto Offset = quint64(Id) * sizeof(T);
            if (Offset + sizeof(T) > quint64(View.size())) return std::nullopt;
            T Row;
            std::memcpy(&Row, View.data() + Offset, sizeof(Row));
            return Row;
        }
    }

    struct BodyWriter::Encoder
    {
        ~Encoder() { LZ4_freeStreamHC(state_); }
        LZ4_streamHC_t* state_ = LZ4_createStreamHC();
        QByteArray compressed_ = QByteArray(LZ4_compressBound(format::BodyBlockBytes), Qt::Uninitialized);
    };

    BodyWriter::BodyWriter(QIODevice& Documents, QIODevice& Blocks, QIODevice& Body)
        : encoder_(std::make_unique<Encoder>()), documents_(Documents), blocks_(Blocks), body_(Body)
    {
        raw_.reserve(format::BodyBlockBytes);
    }

    BodyWriter::~BodyWriter() = default;

    bool BodyWriter::Add(ContentId Content, QByteArrayView Utf8)
    {
        if (quint64(Utf8.size()) > UINT32_MAX) return false;
        const BodyDocument Row{Content, nextBlock_, uint32_t(raw_.size()), uint32_t(Utf8.size())};
        if (!writeRow(documents_, Row)) return false;
        while (!Utf8.empty()) {
            const auto Copy = std::min<qsizetype>(Utf8.size(), format::BodyBlockBytes - raw_.size());
            raw_.append(Utf8.first(Copy));
            Utf8 = Utf8.sliced(Copy);
            if (raw_.size() == format::BodyBlockBytes && !flushBlock()) return false;
        }
        return true;
    }

    bool BodyWriter::Finish() { return raw_.isEmpty() || flushBlock(); }

    bool BodyWriter::flushBlock()
    {
        if (nextBlock_ == UINT32_MAX || !encoder_->state_) return false;
        const auto Packed = LZ4_compress_HC_extStateHC(encoder_->state_, raw_.constData(), encoder_->compressed_.data(),
            int(raw_.size()), int(encoder_->compressed_.size()), Level);
        const auto Data = Packed > 0 && Packed < raw_.size()
            ? QByteArrayView(encoder_->compressed_.constData(), Packed) : QByteArrayView(raw_);
        const BodyBlock Block{quint64(body_.pos()), uint32_t(Data.size()), uint32_t(raw_.size())};
        if (!writeRow(blocks_, Block) || body_.write(Data.data(), Data.size()) != Data.size()) return false;
        ++nextBlock_;
        raw_.resize(0);
        return true;
    }

    bool BodyStore::Open(QByteArrayView Documents, QByteArrayView Blocks, QByteArrayView Body)
    {
        if (!Open(Documents, Blocks, uint64_t(Body.size()))) return false;
        body_ = Body;
        return true;
    }

    bool BodyStore::Open(QByteArrayView Documents, QByteArrayView Blocks, uint64_t BodyBytes)
    {
        if (Documents.size() % sizeof(BodyDocument) || Blocks.size() % sizeof(BodyBlock)
            || quint64(Documents.size() / sizeof(BodyDocument)) > UINT32_MAX
            || quint64(Blocks.size() / sizeof(BodyBlock)) > UINT32_MAX) return false;
        documents_ = Documents;
        blocks_ = Blocks;
        body_ = {};
        bodyBytes_ = BodyBytes;
        return true;
    }

    DocumentId BodyStore::Count() const { return DocumentId(documents_.size() / sizeof(BodyDocument)); }

    std::optional<BodyDocument> BodyStore::Document(DocumentId Id) const { return rowAt<BodyDocument>(documents_, Id); }

    std::optional<BodyBlock> BodyStore::Block(uint32_t Id) const
    {
        const auto Block = rowAt<BodyBlock>(blocks_, Id);
        if (!Block || !Block->stored_ || Block->stored_ > Block->decoded_ || Block->decoded_ > format::BodyBlockBytes
            || Block->start_ > bodyBytes_ || Block->stored_ > bodyBytes_ - Block->start_) return std::nullopt;
        return Block;
    }

    template<typename Loader>
    QByteArrayView BodyStore::readBlock(uint32_t Id, Cache& Cache, const Loader& Load) const
    {
        auto* Oldest = &Cache.slots_.front();
        for (auto& Slot : Cache.slots_) {
            if (Slot.block_ == Id) {
                Slot.age_ = ++Cache.nextAge_;
                return Slot.bytes_;
            }
            if (Slot.age_ < Oldest->age_) Oldest = &Slot;
        }
        const auto Row = Block(Id);
        if (!Row) return {};
        const auto Data = Load(Row->start_, Row->stored_);
        if (Data.size() != Row->stored_) return {};
        Oldest->block_ = UINT32_MAX;
        Oldest->bytes_.resize(Row->decoded_);
        if (Row->stored_ == Row->decoded_) std::memcpy(Oldest->bytes_.data(), Data.data(), Data.size());
        else if (LZ4_decompress_safe(Data.data(), Oldest->bytes_.data(), Row->stored_, Row->decoded_) != int(Row->decoded_))
            return {};
        Oldest->block_ = Id;
        Oldest->age_ = ++Cache.nextAge_;
        return Oldest->bytes_;
    }

    std::optional<QString> BodyStore::Read(DocumentId Id, Cache& Cache) const
    {
        return Read(Id, Cache, body_);
    }

    std::optional<QString> BodyStore::Read(DocumentId Id, Cache& Cache, QByteArrayView Body) const
    {
        QByteArray Scratch;
        const auto Text = readUtf8(Id, Cache, Scratch, [&](uint64_t Offset, uint32_t Bytes) {
            return Offset <= uint64_t(Body.size()) && Bytes <= uint64_t(Body.size()) - Offset
                ? Body.sliced(Offset, Bytes) : QByteArrayView{};
        }, nullptr);
        return Text ? std::optional(QString::fromUtf8(*Text)) : std::nullopt;
    }

    std::optional<QString> BodyStore::Read(DocumentId Id, Cache& Cache, const ReadBytes& Load) const
    {
        QByteArray Scratch;
        const auto Text = ReadUtf8(Id, Cache, Scratch, Load, nullptr);
        return Text ? std::optional(QString::fromUtf8(*Text)) : std::nullopt;
    }

    std::optional<QByteArrayView> BodyStore::ReadUtf8(DocumentId Id, Cache& Cache, QByteArray& Scratch,
        const ReadBytes& Load, const std::atomic_bool* Cancel) const
    {
        return readUtf8(Id, Cache, Scratch, Load, Cancel);
    }

    template<typename Loader>
    std::optional<QByteArrayView> BodyStore::readUtf8(DocumentId Id, Cache& Cache, QByteArray& Scratch,
        const Loader& Load, const std::atomic_bool* Cancel) const
    {
        const auto Row = Document(Id);
        if (!Row) return std::nullopt;
        if (!Row->bytes_) return QByteArrayView{};
        auto Block = readBlock(Row->block_, Cache, Load);
        if (Block.size() <= Row->start_) return std::nullopt;
        Block = Block.sliced(Row->start_);
        if (quint64(Block.size()) >= Row->bytes_) {
            const auto Text = Block.first(Row->bytes_);
            return Text.isValidUtf8() ? std::optional(Text) : std::nullopt;
        }
        // UTF-8 문자 하나가 블록 경계를 걸칠 수 있어 모든 바이트를 이은 다음 디코딩한다.
        Scratch.resize(0);
        Scratch.append(Block);
        uint64_t Next = quint64(Row->block_) + 1;
        while (Scratch.size() < Row->bytes_ && Next < UINT32_MAX) {
            if (Cancel && Cancel->load(std::memory_order_relaxed)) return std::nullopt;
            Block = readBlock(uint32_t(Next++), Cache, Load);
            if (Block.isEmpty()) return std::nullopt;
            Scratch.append(Block.first(std::min<qsizetype>(Row->bytes_ - Scratch.size(), Block.size())));
        }
        const QByteArrayView Text(Scratch);
        return Text.size() == Row->bytes_ && Text.isValidUtf8() ? std::optional(Text) : std::nullopt;
    }
}
