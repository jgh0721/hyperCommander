#include "stdafx.h"
#include "recoveryTextFiles.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "documentStorageAdapter.hpp"
#include "documentTextCodec.hpp"
#include "UniqueLibs/scratchSession.hpp"

/// 공통 라이브러리
#include "../../commonLibs/Qt/sha256.hpp"

/// 외부 라이브러리
#include <lz4.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QFileInfo>
#include <QSaveFile>
#include <QStorageInfo>
#include <QTemporaryFile>
#include <QTimeZone>
#include <QUuid>
#include <QtEndian>
#include <algorithm>
#include <limits>
#include <new>

namespace hc::document
{
    using namespace storage;
    namespace
    {
        // Base file: signature, u64 text size, u32 block size, u32 0; per block u32 text size, u32 stored size with
        // PlainBlock set when the block did not shrink, data; an empty block; SHA-256 of the text; end mark.
        constexpr char BaseSignature[] = "HCBASE1\n", BaseEnd[] = "HCBASEND";
        // Edits file: signature, u64 section count, u64 inserted size, u64 text size; per section u64 offset with
        // InsertedSection set for inserted text, u64 size; the inserted text.
        constexpr char EditsSignature[] = "HCEDITS1";
        constexpr qint64 BaseHeader = 24, EditsHeader = 32, SectionBytes = 16;
        constexpr int BlockSize = 1024 * 1024;
        constexpr quint32 PlainBlock = 0x80000000u;
        constexpr quint64 InsertedSection = 1ULL << 63;

        Error Fail(const char* Code) { return {ErrorCategory::Unavailable, Code, {"document-recovery"}, {}, true}; }
        template<typename Number> void Put(QByteArray& Out, Number Value)
        {
            Value = qToLittleEndian(Value);
            Out.append(reinterpret_cast<const char*>(&Value), sizeof(Value));
        }
        template<typename Number> Number Get(const char* Data) { return qFromLittleEndian<Number>(Data); }
        bool WriteAll(QIODevice& Device, QByteArrayView Bytes) { return Device.write(Bytes.data(), Bytes.size()) == Bytes.size(); }
        bool ReadAll(QIODevice& Device, char* Data, qint64 Size) { return Device.read(Data, Size) == Size; }

        // Blocks of a base file in order.
        class BaseBlocks
        {
        public:
            explicit BaseBlocks(const QString& Path) : file_(Path), packed_(LZ4_compressBound(BlockSize), Qt::Uninitialized)
            {
                char Header[BaseHeader];
                if (!file_.open(QIODevice::ReadOnly) || !ReadAll(file_, Header, BaseHeader)
                    || QByteArrayView(Header, 8) != QByteArrayView(BaseSignature, 8) || Get<quint32>(Header + 16) != quint32(BlockSize)) return;
                bytes_ = Get<quint64>(Header + 8); valid_ = true;
            }
            bool Valid() const { return valid_; }
            std::uint64_t Bytes() const { return bytes_; }
            // Advances to the next block. False at the end and on damage; AtEnd() tells them apart.
            bool Next()
            {
                char Header[8];
                size_ = 0;
                if (!valid_ || end_ || !ReadAll(file_, Header, 8)) { valid_ = valid_ && end_; return false; }
                size_ = Get<quint32>(Header); stored_ = Get<quint32>(Header + 4) & ~PlainBlock; plain_ = Get<quint32>(Header + 4) & PlainBlock;
                if (!size_) { end_ = !stored_ && !plain_; valid_ = end_; return false; }
                if (size_ > quint32(BlockSize) || (plain_ ? stored_ != size_ : !stored_ || stored_ > quint32(packed_.size()))) { size_ = 0; valid_ = false; }
                return valid_;
            }
            bool AtEnd() const { return valid_ && end_; }
            quint32 Size() const { return size_; }
            bool Skip() { return file_.seek(file_.pos() + stored_); }
            bool Load(QByteArray& Out)
            {
                Out.resize(size_);
                if (plain_) return ReadAll(file_, Out.data(), size_);
                return ReadAll(file_, packed_.data(), stored_)
                    && LZ4_decompress_safe(packed_.constData(), Out.data(), int(stored_), int(size_)) == int(size_);
            }
            // After AtEnd().
            bool Closes(const QByteArray& Sha256)
            {
                char Tail[40];
                return ReadAll(file_, Tail, sizeof(Tail)) && file_.atEnd() && QByteArrayView(Tail, 32) == Sha256 && QByteArrayView(Tail + 32, 8) == QByteArrayView(BaseEnd, 8);
            }
        private:
            QFile file_;
            QByteArray packed_;
            std::uint64_t bytes_ = 0;
            quint32 size_ = 0, stored_ = 0;
            bool plain_ = false, valid_ = false, end_ = false;
        };

        struct ScratchMapping
        {
            QTemporaryFile file_;
            uchar* data_ = nullptr;
            explicit ScratchMapping(const QString& Template) : file_(Template) {}
            ~ScratchMapping() { if (data_) file_.unmap(data_); }
        };

        // The base text from the unchanged original file, checked against its SHA-256.
        Result<Unit> ReadOriginal(const RecoveryOriginal& Original, std::uint64_t BaseBytes,
            const std::function<bool(QByteArrayView)>& Sink, const OperationContext& Context)
        {
            const auto Changed = Fail("document-recovery-original-lost");
            if (!RecoveryOriginalPresent(Original)) return Changed;
            const auto Path = QString::fromStdString(Original.path_);
            const auto Sha256 = QByteArray::fromHex(QByteArray::fromStdString(Original.sha256_));
            if (Original.encoding_ != "UTF-8") {
                auto Input = ReadDocumentFile(Path, Context, true, {}, {}, {}, {}, false, QString::fromStdString(Original.encoding_));
                if (auto Stop = Context.Check({"document-recovery"})) return *Stop;
                if (!Input.HasValue() || Input.Value().hash_ != Sha256 || !Input.Value().textSnapshot_
                    || Input.Value().textSnapshot_->Size() != BaseBytes || !RecoveryOriginalPresent(Original)) return Changed;
                bool Written = true;
                for (std::size_t Offset = 0; Written && Offset < BaseBytes; Offset += BlockSize) {
                    if (auto Stop = Context.Check({"document-recovery"})) return *Stop;
                    Input.Value().textSnapshot_->ForEachRange(Offset, BlockSize, [&](std::string_view Part) {
                        Written = Written && Sink(QByteArrayView(Part.data(), qsizetype(Part.size())));
                    });
                    Context.Advance();
                }
                return Written ? Result<Unit>(Unit{}) : Result<Unit>(Fail("document-recovery-scratch"));
            }
            QFile File(Path);
            if (!File.open(QIODevice::ReadOnly)) return Changed;
            hc::crypto::Sha256 Digest; QByteArray Block(BlockSize, Qt::Uninitialized);
            qint64 Skip = Original.bom_ ? 3 : 0;
            std::uint64_t Passed = 0;
            for (;;) {
                if (auto Stop = Context.Check({"document-recovery"})) return *Stop;
                const auto Count = File.read(Block.data(), Block.size());
                if (Count < 0) return Changed;
                if (!Count) break;
                Digest.AddData(QByteArrayView(Block.constData(), Count));
                const auto From = std::min(Skip, Count); Skip -= From;
                if (Count > From && !Sink(QByteArrayView(Block.constData() + From, Count - From))) return Fail("document-recovery-scratch");
                Passed += std::uint64_t(Count - From);
                Context.Advance();
            }
            if (Passed != BaseBytes || Digest.Result() != Sha256 || !RecoveryOriginalPresent(Original)) return Changed;
            return Unit{};
        }
    }

    std::uint64_t RecoveryEdits::FileBytes() const { return EditsHeader + sections_.size() * SectionBytes + insertedBytes_; }

    RecoveryTextBase::RecoveryTextBase(const QString& DocumentId, TextSnapshot Text, std::optional<RecoveryOriginal> Original)
        : name_(DocumentId + "-" + QUuid::createUuid().toString(QUuid::Id128) + ".hcbase"), text_(std::move(Text)), original_(std::move(Original))
    {
        std::size_t Position = 0;
        text_.ForEachRun([&](const TextSnapshot::Run& Part) {
            ranges_.push_back({Part.source_, Part.offset_, Part.bytes_.size(), Position});
            Position += Part.bytes_.size();
        });
        std::sort(ranges_.begin(), ranges_.end(), [](const Range& Left, const Range& Right) {
            return Left.source_ != Right.source_ ? std::less<const void*>{}(Left.source_, Right.source_) : Left.offset_ < Right.offset_;
        });
    }
    RecoveryEdits RecoveryTextBase::Describe(const TextSnapshot& Text) const
    {
        RecoveryEdits Result; Result.textBytes_ = Text.Size();
        const auto Add = [&](bool Inserted, std::size_t Offset, std::size_t Size) {
            if (!Result.sections_.empty()) {
                auto& Last = Result.sections_.back();
                if (Last.inserted_ == Inserted && Last.offset_ + Last.size_ == Offset) { Last.size_ += Size; return; }
            }
            Result.sections_.push_back({Inserted, Offset, Size});
        };
        Text.ForEachRun([&](const TextSnapshot::Run& Part) {
            for (std::size_t Done = 0; Done < Part.bytes_.size();) {
                const auto At = Part.offset_ + Done;
                auto Count = Part.bytes_.size() - Done;
                const auto Next = std::upper_bound(ranges_.begin(), ranges_.end(), At, [&](std::size_t Offset, const Range& Item) {
                    return Item.source_ != Part.source_ ? std::less<const void*>{}(Part.source_, Item.source_) : Offset < Item.offset_;
                });
                if (Next != ranges_.begin()) {
                    const auto& Found = *std::prev(Next);
                    if (Found.source_ == Part.source_ && At - Found.offset_ < Found.size_) {
                        Count = std::min(Count, Found.size_ - (At - Found.offset_));
                        Add(false, Found.position_ + (At - Found.offset_), Count);
                        Done += Count; continue;
                    }
                }
                if (Next != ranges_.end() && Next->source_ == Part.source_) Count = std::min(Count, Next->offset_ - At);
                Add(true, std::size_t(Result.insertedBytes_), Count);
                Result.inserted_.push_back(Part.bytes_.substr(Done, Count));
                Result.insertedBytes_ += Count; Done += Count;
            }
        });
        return Result;
    }
    Result<Unit> RecoveryTextBase::Write(const QString& Root, std::stop_token Stop)
    {
        std::lock_guard Lock(writing_);
        if (stored_) return Unit{};
        const auto Path = Root + "/" + name_;
        if (auto Written = WriteRecoveryBase(Path, text_, Stop); !Written.HasValue()) return Written.Failure();
        // Records will rely on this file alone, so what the disk returns is checked, not what was sent.
        // The file is held from here on: no record refers to it yet, and another window tidies such files up.
        OperationContext Context; Context.stopToken_ = Stop;
        hold_.setFileName(Path);
        if (!hold_.open(QIODevice::ReadOnly)) { QFile::remove(Path); return Fail("document-recovery-base-write"); }
        if (auto Checked = ReadRecoveryBase(Path, text_.Size(), [](QByteArrayView) { return true; }, Context); !Checked.HasValue()) {
            hold_.close(); QFile::remove(Path); return Checked.Failure();
        }
        stored_ = true; return Unit{};
    }
    void RecoveryTextBase::Release()
    {
        std::lock_guard Lock(writing_);
        hold_.close(); stored_ = false;
    }

    void RecoveryTextState::Close()
    {
        stop_.request_stop();
        if (const auto Current = base()) Current->Release();
    }
    bool RecoveryTextState::Complete() const { const auto Current = base(); return !Current || Current->Stored(); }
    std::shared_ptr<RecoveryTextBase> RecoveryTextState::base() const { std::lock_guard Lock(mutex_); return base_; }
    void RecoveryTextState::setBase(std::shared_ptr<RecoveryTextBase> Base) { std::lock_guard Lock(mutex_); base_ = std::move(Base); }

    Error RecoveryWriteFailure(const QFileDevice& File, const char* Code)
    {
        // QSaveFile이 실패한 임시 파일을 지우기 전에 공간 부족을 구분한다.
        const auto Free = QStorageInfo(QFileInfo(File.fileName()).absolutePath()).bytesAvailable();
        if (File.error() == QFileDevice::ResourceError || (Free >= 0 && Free < 4096))
            return Fail("document-session-disk-full");
        return Fail(Code);
    }

    Result<Unit> WriteRecoveryBase(const QString& Path, const TextSnapshot& Text, std::stop_token Stop)
    {
        QSaveFile File(Path); File.setDirectWriteFallback(false);
        const auto Failed = [&] { return RecoveryWriteFailure(File, "document-recovery-base-write"); };
        if (!File.open(QIODevice::WriteOnly)) return Failed();
        QByteArray Head(BaseSignature, 8); Put(Head, quint64(Text.Size())); Put(Head, quint32(BlockSize)); Put(Head, quint32(0));
        if (!WriteAll(File, Head)) return Failed();
        hc::crypto::Sha256 Digest;
        QByteArray Block, Packed(LZ4_compressBound(BlockSize), Qt::Uninitialized);
        Block.reserve(BlockSize);
        for (std::size_t Offset = 0; Offset < Text.Size(); Offset += BlockSize) {
            if (Stop.stop_requested()) return Error{ErrorCategory::Cancelled, "cancelled", {"document-recovery"}};
            Block.resize(0);
            Text.ForEachRange(Offset, BlockSize, [&](std::string_view Part) { Block.append(Part.data(), qsizetype(Part.size())); });
            Digest.AddData(Block);
            const int Size = LZ4_compress_default(Block.constData(), Packed.data(), int(Block.size()), int(Packed.size()));
            const bool Plain = Size <= 0 || Size >= Block.size();
            Head.clear(); Put(Head, quint32(Block.size())); Put(Head, Plain ? quint32(Block.size()) | PlainBlock : quint32(Size));
            if (!WriteAll(File, Head) || !WriteAll(File, Plain ? QByteArrayView(Block) : QByteArrayView(Packed.constData(), Size))) return Failed();
        }
        const auto Tail = QByteArray(8, '\0') + Digest.Result() + QByteArray(BaseEnd, 8);
        return WriteAll(File, Tail) && File.commit() ? Result<Unit>(Unit{}) : Result<Unit>(Failed());
    }
    Result<Unit> ReadRecoveryBase(const QString& Path, std::uint64_t Bytes, const std::function<bool(QByteArrayView)>& Sink, const OperationContext& Context)
    {
        const auto Damaged = Fail("document-recovery-damaged");
        BaseBlocks Blocks(Path);
        if (!Blocks.Valid() || Blocks.Bytes() != Bytes) return Damaged;
        hc::crypto::Sha256 Digest; QByteArray Block; std::uint64_t Passed = 0;
        while (Blocks.Next()) {
            if (auto Stop = Context.Check({"document-recovery"})) return *Stop;
            if (Blocks.Size() > Bytes - Passed || !Blocks.Load(Block)) return Damaged;
            Digest.AddData(Block); Passed += std::uint64_t(Block.size());
            if (!Sink(Block)) return Fail("document-recovery-scratch");
            Context.Advance();
        }
        return Blocks.AtEnd() && Passed == Bytes && Blocks.Closes(Digest.Result()) ? Result<Unit>(Unit{}) : Result<Unit>(Damaged);
    }
    QByteArray ReadRecoveryBaseRange(const QString& Path, std::uint64_t Offset, qsizetype Count)
    {
        QByteArray Result, Block; BaseBlocks Blocks(Path); std::uint64_t Start = 0;
        while (Count > 0 && Blocks.Next()) {
            const std::uint64_t Size = Blocks.Size();
            if (Offset >= Start + Size) { if (!Blocks.Skip()) return {}; Start += Size; continue; }
            if (!Blocks.Load(Block)) return {};
            const auto Part = QByteArrayView(Block).sliced(qsizetype(Offset - Start)).first(std::min<qsizetype>(Count, qsizetype(Start + Size - Offset)));
            Result.append(Part); Count -= Part.size(); Offset += std::uint64_t(Part.size()); Start += Size;
        }
        return Result;
    }

    Result<QByteArray> WriteRecoveryEdits(const QString& Path, const RecoveryEdits& Edits)
    {
        QSaveFile File(Path); File.setDirectWriteFallback(false);
        const auto Failed = [&] { return RecoveryWriteFailure(File, "document-recovery-write"); };
        if (!File.open(QIODevice::WriteOnly)) return Failed();
        hc::crypto::Sha256 Digest;
        QByteArray Block(EditsSignature, 8);
        Put(Block, quint64(Edits.sections_.size())); Put(Block, quint64(Edits.insertedBytes_)); Put(Block, quint64(Edits.textBytes_));
        const auto Flush = [&] {
            Digest.AddData(Block);
            const bool Written = WriteAll(File, Block); Block.resize(0); return Written;
        };
        for (const auto& Item : Edits.sections_) {
            Put(Block, quint64(Item.offset_) | (Item.inserted_ ? InsertedSection : 0)); Put(Block, quint64(Item.size_));
            if (Block.size() >= BlockSize && !Flush()) return Failed();
        }
        for (auto Part : Edits.inserted_) while (!Part.empty()) {
            const auto Now = Part.substr(0, BlockSize);
            Block.append(Now.data(), qsizetype(Now.size())); Part.remove_prefix(Now.size());
            if (Block.size() >= BlockSize && !Flush()) return Failed();
        }
        if (!Flush() || !File.commit()) return Failed();
        return Digest.Result();
    }
    Result<RecoveryEditsFile> ReadRecoveryEdits(const QString& Path, const QByteArray& Sha256, std::uint64_t BaseBytes,
        const std::function<bool(QByteArrayView)>& Inserted, const OperationContext& Context)
    {
        const auto Damaged = Fail("document-recovery-damaged");
        QFile File(Path); char Header[EditsHeader];
        if (!File.open(QIODevice::ReadOnly) || !ReadAll(File, Header, EditsHeader) || QByteArrayView(Header, 8) != QByteArrayView(EditsSignature, 8)) return Damaged;
        const auto Count = Get<quint64>(Header + 8);
        RecoveryEditsFile Result; Result.insertedBytes_ = Get<quint64>(Header + 16); Result.textBytes_ = Get<quint64>(Header + 24);
        const auto Body = quint64(File.size() - EditsHeader);
        if (Count > Body / SectionBytes || Result.insertedBytes_ != Body - Count * SectionBytes) return Damaged;
        hc::crypto::Sha256 Digest; Digest.AddData(QByteArrayView(Header, EditsHeader));
        QByteArray Block(BlockSize, Qt::Uninitialized);
        Result.sections_.reserve(std::size_t(Count));
        std::uint64_t Total = 0;
        for (quint64 Left = Count; Left;) {
            const auto Now = std::min<quint64>(Left, BlockSize / SectionBytes); const auto Size = qsizetype(Now * SectionBytes);
            if (!ReadAll(File, Block.data(), Size)) return Damaged;
            Digest.AddData(QByteArrayView(Block.constData(), Size));
            for (quint64 At = 0; At < Now; ++At) {
                const auto Offset = Get<quint64>(Block.constData() + At * SectionBytes); const auto Length = Get<quint64>(Block.constData() + At * SectionBytes + 8);
                const bool Added = Offset & InsertedSection; const auto From = Offset & ~InsertedSection;
                const auto Limit = Added ? Result.insertedBytes_ : BaseBytes;
                if (!Length || From > Limit || Length > Limit - From || Length > Result.textBytes_ - Total) return Damaged;
                Total += Length; Result.sections_.push_back({Added, std::size_t(From), std::size_t(Length)});
            }
            Left -= Now;
        }
        if (Total != Result.textBytes_) return Damaged;
        for (std::uint64_t Left = Result.insertedBytes_; Left;) {
            if (auto Stop = Context.Check({"document-recovery"})) return *Stop;
            const auto Size = qsizetype(std::min<std::uint64_t>(Left, BlockSize));
            if (!ReadAll(File, Block.data(), Size)) return Damaged;
            const QByteArrayView Part(Block.constData(), Size); Digest.AddData(Part);
            if (!Inserted(Part)) return Fail("document-recovery-scratch");
            Left -= std::uint64_t(Size); Context.Advance();
        }
        if (Digest.Result() != Sha256) return Damaged;
        return Result;
    }

    QByteArray ReadRecoveryStart(const QString& Root, const RecoveryTextFiles& Files, qsizetype Limit)
    {
        QFile File(Root + "/" + QString::fromStdString(Files.edits_)); char Header[EditsHeader];
        if (Limit <= 0 || !File.open(QIODevice::ReadOnly) || !ReadAll(File, Header, EditsHeader) || QByteArrayView(Header, 8) != QByteArrayView(EditsSignature, 8)) return {};
        const auto Count = Get<quint64>(Header + 8);
        if (Count > quint64(File.size() - EditsHeader) / SectionBytes) return {};
        const auto InsertedAt = EditsHeader + qint64(Count) * SectionBytes;
        // Every section has at least one byte, so this many are enough.
        const auto Sections = File.read(qint64(std::min<quint64>(Count, quint64(Limit))) * SectionBytes);
        const auto BasePath = Root + "/" + QString::fromStdString(Files.base_);
        QFile Original;
        if (!QFileInfo::exists(BasePath)) {
            if (!Files.original_ || Files.original_->encoding_ != "UTF-8" || !RecoveryOriginalPresent(*Files.original_)) return {};
            Original.setFileName(QString::fromStdString(Files.original_->path_));
            if (!Original.open(QIODevice::ReadOnly)) return {};
        }
        QByteArray Result, Near; std::uint64_t NearAt = 0;
        for (qsizetype At = 0; At + SectionBytes <= Sections.size() && Result.size() < Limit; At += SectionBytes) {
            const auto Offset = Get<quint64>(Sections.constData() + At); const auto Size = Get<quint64>(Sections.constData() + At + 8);
            const auto Wanted = qsizetype(std::min<quint64>(Size, quint64(Limit - Result.size())));
            QByteArray Part;
            if (Offset & InsertedSection) {
                if (!File.seek(InsertedAt + qint64(Offset & ~InsertedSection))) return Result;
                Part = File.read(Wanted);
            } else if (Original.isOpen()) {
                if (!Original.seek(qint64(Offset) + (Files.original_->bom_ ? 3 : 0))) return Result;
                Part = Original.read(Wanted);
            } else {
                // Neighbouring sections usually lie in the part that was just read.
                if (Offset < NearAt || Offset + quint64(Wanted) > NearAt + quint64(Near.size())) { NearAt = Offset; Near = ReadRecoveryBaseRange(BasePath, Offset, qMax<qsizetype>(Wanted, 64 * 1024)); }
                Part = Near.mid(qsizetype(Offset - NearAt), Wanted);
            }
            Result += Part;
            if (Part.size() != Wanted) break;
        }
        return Result;
    }

    Result<TextSnapshot> ReadRecoveryText(const QString& Root, const RecoverySnapshot& Record, const OperationContext& Context)
    {
        if (!Record.files_) return Fail("document-recovery-damaged");
        const auto& Files = *Record.files_;
        auto Mapping = std::make_shared<ScratchMapping>(hc::scratch::Session::Current().Template("recovery-text"));
        if (!Mapping->file_.open()) return Fail("document-recovery-scratch");
        const auto Append = [&](QByteArrayView Part) { return WriteAll(Mapping->file_, Part); };
        const auto BasePath = Root + "/" + QString::fromStdString(Files.base_);
        Result<Unit> Base = QFileInfo::exists(BasePath) ? ReadRecoveryBase(BasePath, Files.baseBytes_, Append, Context) : Result<Unit>(Fail("document-recovery-original-lost"));
        if (auto Stop = Context.Check({"document-recovery"})) return *Stop;
        if (!Base.HasValue() && Base.Failure().code_ != "document-recovery-scratch" && Files.original_) {
            const auto Damage = Base.Failure();
            if (!Mapping->file_.seek(0) || !Mapping->file_.resize(0)) return Fail("document-recovery-scratch");
            Base = ReadOriginal(*Files.original_, Files.baseBytes_, Append, Context);
            // A damaged copy explains more than an original that moved on.
            if (!Base.HasValue() && Base.Failure().code_ == "document-recovery-original-lost") Base = Damage;
        }
        if (!Base.HasValue()) return Base.Failure();
        auto Edits = ReadRecoveryEdits(Root + "/" + QString::fromStdString(Files.edits_), QByteArray::fromHex(QByteArray::fromStdString(Record.checksum_)),
            Files.baseBytes_, Append, Context);
        if (!Edits.HasValue()) return Edits.Failure();
        const auto Bytes = std::size_t(Files.baseBytes_ + Edits.Value().insertedBytes_);
        if (!Mapping->file_.flush() || Mapping->file_.size() != qint64(Bytes)) return Fail("document-recovery-scratch");
        if (Bytes && !(Mapping->data_ = Mapping->file_.map(0, qint64(Bytes)))) return Fail("document-recovery-scratch");
        const std::string_view All(reinterpret_cast<const char*>(Mapping->data_), Bytes);
        const auto Empty = MakeDocumentTextSnapshot({}, QString::fromStdString(Record.nativeEncoding_), Record.nativeBom_);
        auto Text = Empty.Assemble(Mapping, All.substr(0, std::size_t(Files.baseBytes_)), All.substr(std::size_t(Files.baseBytes_)), Edits.Value().sections_);
        Context.Advance();
        if (Text.Size() != Files.textBytes_ || Text.ContentHash() != Files.textHash_) return Fail("document-recovery-damaged");
        return Text;
    }
    bool RecoveryOriginalPresent(const RecoveryOriginal& Original)
    {
        const QFileInfo Info(QString::fromStdString(Original.path_));
        return !Original.path_.empty() && Info.isFile() && std::uint64_t(Info.size()) == Original.size_
            && Info.lastModified(QTimeZone::UTC).toMSecsSinceEpoch() == Original.modifiedUtcMs_;
    }
}
