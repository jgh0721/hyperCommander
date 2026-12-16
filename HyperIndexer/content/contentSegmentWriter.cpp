#include "stdafx.h"
#include "contentSegmentWriter.hpp"

/// 모듈
#include "postingCodec.hpp"
#include "propsFormat.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <lz4.h>
#include <queue>
#include <tuple>

namespace hc::index::content
{
    namespace
    {
        constexpr uint32_t PositionRow = uint32_t{1} << 31;
        constexpr size_t FanIn = 32;
        constexpr auto DirectoryPrefix = ".hc-content-run-";
        constexpr auto Marker = "HCCIRUN1";

        struct RunRow
        {
            Gram key_;
            DocumentId doc_;
            uint32_t value_;
        };
        static_assert(sizeof(RunRow) == 16);

        bool rowLess(const RunRow& A, const RunRow& B)
        {
            return std::tie(A.key_, A.doc_, A.value_) < std::tie(B.key_, B.doc_, B.value_);
        }

        bool cancelled(const std::atomic_bool* Cancel) { return Cancel && Cancel->load(std::memory_order_relaxed); }

        bool writeBytes(QIODevice& File, QByteArrayView Bytes)
        {
            return Bytes.isEmpty() || File.write(Bytes.data(), Bytes.size()) == Bytes.size();
        }

        template<typename T>
        bool writeRow(QIODevice& File, const T& Row)
        {
            return writeBytes(File, QByteArrayView(reinterpret_cast<const char*>(&Row), sizeof(Row)));
        }

        bool flush(QIODevice& Device)
        {
            auto* File = qobject_cast<QFileDevice*>(&Device);
            return !File || File->flush();
        }

        void sortOccurrences(std::vector<Occurrence>& Occurrences)
        {
            std::sort(Occurrences.begin(), Occurrences.end(), [](const Occurrence& A, const Occurrence& B) {
                if (A.gram_ != B.gram_) return A.gram_ < B.gram_;
                // 초성 외에는 위치가 아닌 마스크의 합집합만 기록한다.
                return HasInitialPositions(A.gram_) && A.position_ < B.position_;
            });
        }

        bool copyAll(QIODevice& From, QIODevice& To)
        {
            if (!flush(From) || !From.seek(0)) return false;
            QByteArray Chunk(128 * 1024, Qt::Uninitialized);
            while (!From.atEnd()) {
                const auto Read = From.read(Chunk.data(), Chunk.size());
                if (Read <= 0 || !writeBytes(To, QByteArrayView(Chunk.data(), Read))) return false;
            }
            return true;
        }

        template<typename Emit>
        bool mergeRuns(std::span<const QString> Paths, Emit&& Write, const std::atomic_bool* Cancel)
        {
            struct RunHead { RunRow row_; size_t file_; };
            const auto Later = [](const RunHead& A, const RunHead& B) { return rowLess(B.row_, A.row_); };
            std::priority_queue<RunHead, std::vector<RunHead>, decltype(Later)> Heads(Later);
            std::vector<std::unique_ptr<QFile>> Files;
            Files.reserve(Paths.size());
            const auto Advance = [&](size_t I) {
                RunRow Row;
                const auto Got = Files[I]->read(reinterpret_cast<char*>(&Row), sizeof(Row));
                if (Got == sizeof(Row)) {
                    Heads.push({Row, I});
                    return true;
                }
                return Got == 0 && Files[I]->error() == QFileDevice::NoError && Files[I]->atEnd();
            };
            for (const auto& Path : Paths) {
                auto File = std::make_unique<QFile>(Path);
                if (!File->open(QIODevice::ReadOnly) || File->size() % sizeof(RunRow)) return false;
                Files.push_back(std::move(File));
                if (!Advance(Files.size() - 1)) return false;
            }
            uint64_t Seen = 0;
            while (!Heads.empty()) {
                if ((Seen++ & 4095) == 0 && cancelled(Cancel)) return false;
                const auto Head = Heads.top();
                Heads.pop();
                if (!Write(Head.row_) || !Advance(Head.file_)) return false;
            }
            return !cancelled(Cancel);
        }
    }

    std::optional<PreparedContent> PrepareContent(QStringView Normalized)
    {
        if (quint64(Normalized.size()) >= PositionRow) return std::nullopt;
        PreparedContent Result;
        Result.body_ = Normalized.toUtf8();
        if (Result.body_.size() > UINT32_MAX) return std::nullopt;
        if (Result.body_.size() <= LZ4_MAX_INPUT_SIZE) {
            const auto Raw = int(Result.body_.size());
            QByteArray Packed(LZ4_compressBound(Raw), Qt::Uninitialized);
            const auto Stored = LZ4_compress_default(Result.body_.constData(), Packed.data(), Raw, int(Packed.size()));
            if (Stored > 0 && Stored < Raw) {
                Packed.resize(Stored);
                Result.expandedBytes_ = Raw;
                Result.body_ = std::move(Packed);
            }
        }
        Result.body_.squeeze();
        std::vector<Occurrence> Occurrences;
        Tokenize(Normalized, Occurrences);
        sortOccurrences(Occurrences);
        Gram PreviousKey = 0;
        for (size_t At = 0; At < Occurrences.size();) {
            const auto Key = Occurrences[At].gram_;
            const auto First = At;
            uint16_t Mask = 0;
            do {
                Mask |= Occurrences[At++].mask_;
            } while (At < Occurrences.size() && Occurrences[At].gram_ == Key);
            AppendVarint(Result.terms_, Key - PreviousKey);
            PreviousKey = Key;
            const auto Encoded = qToLittleEndian(Mask);
            Result.terms_.append(reinterpret_cast<const char*>(&Encoded), sizeof(Encoded));
            ++Result.rows_;
            // 일반 키는 일치 위치의 마스크만 유지하고 초성 인접 검사에 필요한 위치만 기록한다.
            if (HasInitialPositions(Key)) {
                AppendVarint(Result.terms_, At - First);
                uint32_t PreviousPosition = 0;
                for (auto I = First; I < At; ++I) {
                    AppendVarint(Result.terms_, Occurrences[I].position_ - PreviousPosition);
                    PreviousPosition = Occurrences[I].position_;
                }
                Result.rows_ += At - First;
            }
        }
        Result.terms_.squeeze();
        return Result;
    }

    struct ContentSegmentWriter::State
    {
        explicit State(const QString& Work, uint32_t BufferRows)
            : folder_(std::make_unique<QTemporaryDir>(QDir(Work).filePath(QString::fromLatin1(DirectoryPrefix) + "XXXXXX"))),
            limit_(BufferRows), lock_(std::make_unique<QLockFile>(folder_->filePath("owner.lock")))
        {
            lock_->setStaleLockTime(0);
            if (!limit_ || !folder_->isValid() || !lock_->tryLock(0)) return;
            QFile Owner(folder_->filePath("owner"));
            if (!Owner.open(QIODevice::WriteOnly | QIODevice::NewOnly) || Owner.write(Marker) != 8 || !Owner.flush()) return;
            init();
        }

        explicit State(uint32_t MemoryRows) : limit_(MemoryRows)
        {
            if (limit_) init();
        }

        void init()
        {
            const auto Open = [&](std::unique_ptr<QIODevice>& Device, const char* Name) {
                if (folder_) {
                    Device = std::make_unique<QFile>(folder_->filePath(QString::fromLatin1(Name)));
                    return Device->open(QIODevice::ReadWrite | QIODevice::NewOnly);
                }
                Device = std::make_unique<QBuffer>();
                return Device->open(QIODevice::ReadWrite);
            };
            if (!Open(dict_, "dict") || !Open(pm_, "pm") || !Open(cpos_, "cpos") || !Open(docs_, "docs")
                || !Open(blocks_, "blocks") || !Open(body_, "body") || !Open(groups_, "groups")
                || !Open(keys_, "keys")) return;
            rows_.reserve(limit_);
            bodyWriter_ = std::make_unique<BodyWriter>(*docs_, *blocks_, *body_);
            ready_ = true;
        }

        QString newRun()
        {
            return folder_->filePath(QStringLiteral("run-%1").arg(runNumber_++));
        }

        bool spill()
        {
            if (rows_.empty()) return true;
            std::sort(rows_.begin(), rows_.end(), rowLess);
            QFile Run(newRun());
            const auto Size = rows_.size() * sizeof(RunRow);
            if (!Run.open(QIODevice::WriteOnly | QIODevice::NewOnly)
                || Run.write(reinterpret_cast<const char*>(rows_.data()), Size) != Size || !Run.flush()) return false;
            runs_.push_back(Run.fileName());
            rows_.clear();
            return true;
        }

        bool append(RunRow Row)
        {
            if (rows_.size() >= limit_) return false;
            rows_.push_back(Row);
            peakRows_ = std::max(peakRows_, uint32_t(rows_.size()));
            return !folder_ || rows_.size() < limit_ || spill();
        }

        bool accumulateRuns(const std::atomic_bool* Cancel)
        {
            while (runs_.size() > FanIn) {
                std::vector<QString> Next;
                for (size_t I = 0; I < runs_.size(); I += FanIn) {
                    const auto Group = std::span<const QString>(runs_).subspan(I, std::min(FanIn, runs_.size() - I));
                    if (Group.size() == 1) {
                        Next.push_back(Group.front());
                        continue;
                    }
                    QFile Merged(newRun());
                    if (!Merged.open(QIODevice::WriteOnly | QIODevice::NewOnly)
                        || !mergeRuns(Group, [&](const RunRow& Row) { return writeRow(Merged, Row); }, Cancel)
                        || !Merged.flush()) return false;
                    Next.push_back(Merged.fileName());
                    for (const auto& Path : Group)
                        if (!QFile::remove(Path)) return false;
                }
                runs_ = std::move(Next);
            }
            return true;
        }

        bool encodeTerms(const std::atomic_bool* Cancel)
        {
            Gram Key = 0, Previous = 0;
            DocumentId Doc = 0;
            uint16_t Mask = 0;
            Postings Postings;
            std::vector<uint32_t> Positions;
            PositionWriter PositionOutput;
            QByteArray Entry;
            const auto EndDoc = [&] {
                if (!Mask) return false;
                Postings.push_back({Doc, Mask});
                if (HasInitialPositions(Key)) {
                    if (Positions.empty()) return false;
                    PositionOutput.Append(Positions);
                }
                Mask = 0;
                Positions.clear();
                return true;
            };
            const auto EndKey = [&] {
                if (keysWritten_ == UINT32_MAX) return false;
                const auto List = EncodePostings(Postings, docsWritten_);
                if (!List) return false;
                const auto Cpos = PositionOutput.Finish();
                if (keysWritten_ % format::DictionaryGroupKeys == 0) {
                    if (!writeRow(*groups_, format::DictionaryGroup{Key, quint64(keys_->pos()), quint64(pm_->pos()), quint64(cpos_->pos())}))
                        return false;
                    Previous = Key;
                }
                Entry.resize(0);
                AppendVarint(Entry, Key - Previous);
                AppendVarint(Entry, (uint64_t(Postings.size()) << 1) | List->bitmap_);
                AppendVarint(Entry, List->bytes_.size());
                AppendVarint(Entry, Cpos.size());
                if (!writeBytes(*keys_, Entry) || !writeBytes(*pm_, List->bytes_) || !writeBytes(*cpos_, Cpos)) return false;
                ++keysWritten_;
                postingsWritten_ += Postings.size();
                Previous = Key;
                Postings.clear();
                return true;
            };
            const auto Emit = [&](const RunRow& Row) {
                if (Key && (Row.key_ != Key || Row.doc_ != Doc) && !EndDoc()) return false;
                if (Key && Row.key_ != Key && !EndKey()) return false;
                Key = Row.key_;
                Doc = Row.doc_;
                if (Row.value_ & PositionRow) Positions.push_back(Row.value_ & ~PositionRow);
                else Mask |= uint16_t(Row.value_);
                return true;
            };
            if (folder_) {
                if (!mergeRuns(runs_, Emit, Cancel)) return false;
            } else {
                std::sort(rows_.begin(), rows_.end(), rowLess);
                for (size_t I = 0; I < rows_.size(); ++I) {
                    if ((I & 4095) == 0 && cancelled(Cancel)) return false;
                    if (!Emit(rows_[I])) return false;
                }
            }
            return !Key || (EndDoc() && EndKey());
        }

        bool seal(const std::atomic_bool* Cancel)
        {
            if (sealed_) return ready_;
            sealed_ = true;
            ready_ = ready_ && bodyWriter_->Finish() && (!folder_ || spill()) && !cancelled(Cancel);
            // 병합 단계에서는 업데이트 버퍼를 해제하고 한 키의 목록만 유지한다.
            if (folder_) std::vector<RunRow>().swap(rows_);
            std::vector<Occurrence>().swap(occurrences_);
            bodyWriter_.reset();
            if (!ready_ || !accumulateRuns(Cancel) || !encodeTerms(Cancel)) return ready_ = false;
            std::vector<RunRow>().swap(rows_);
            const auto Groups = uint32_t((uint64_t(keysWritten_) + format::DictionaryGroupKeys - 1) / format::DictionaryGroupKeys);
            if (!writeRow(*dict_, format::DictionaryHeader{Groups, keysWritten_}) || !copyAll(*groups_, *dict_) || !copyAll(*keys_, *dict_))
                return ready_ = false;
            for (auto* Source : std::array{dict_.get(), pm_.get(), cpos_.get(), docs_.get(), blocks_.get(), body_.get()})
                if (!flush(*Source)) return ready_ = false;
            return true;
        }

        std::vector<SegmentStreamSection> sections(QBuffer& Meta, std::span<const SegmentStreamSection> Extra)
        {
            const bool Props = std::any_of(Extra.begin(), Extra.end(), [](const auto& Section) { return Section.name_ == "props"; });
            const format::SegmentMeta Value{Props ? props::SegmentVersion : format::Version, format::TokenizerVersion,
                docsWritten_, 0, postingsWritten_};
            Meta.setData(QByteArray(reinterpret_cast<const char*>(&Value), sizeof(Value)));
            if (!Meta.open(QIODevice::ReadOnly)) return {};
            std::vector<SegmentStreamSection> Result{
                {"dict", dict_.get()}, {"pm", pm_.get()}, {"cpos", cpos_.get()}, {"docs", docs_.get()},
                {"blocks", blocks_.get()}, {"body", body_.get()}, {"meta", &Meta}
            };
            Result.insert(Result.end(), Extra.begin(), Extra.end());
            return Result;
        }

        std::unique_ptr<QTemporaryDir> folder_;
        uint32_t limit_;
        std::unique_ptr<QLockFile> lock_;
        std::unique_ptr<QIODevice> dict_, pm_, cpos_, docs_, blocks_, body_, groups_, keys_;
        std::unique_ptr<BodyWriter> bodyWriter_;
        std::vector<RunRow> rows_;
        std::vector<Occurrence> occurrences_;
        std::vector<QString> runs_;
        uint32_t runNumber_ = 0, peakRows_ = 0, keysWritten_ = 0, docsWritten_ = 0;
        uint64_t postingsWritten_ = 0;
        bool ready_ = false, sealed_ = false;
    };

    ContentSegmentWriter::ContentSegmentWriter(const QString& WorkDirectory, uint32_t BufferRows)
    {
        CleanupAbandoned(WorkDirectory);
        state_ = std::make_unique<State>(WorkDirectory, BufferRows);
    }

    ContentSegmentWriter::~ContentSegmentWriter() = default;

    ContentSegmentWriter::ContentSegmentWriter(uint32_t MemoryRows)
        : state_(std::make_unique<State>(MemoryRows)) {}

    bool ContentSegmentWriter::Add(ContentId Id, QStringView Normalized)
    {
        auto& State = *state_;
        if (!State.ready_ || State.sealed_ || State.docsWritten_ == UINT32_MAX || quint64(Normalized.size()) >= PositionRow)
            return false;
        Tokenize(Normalized, State.occurrences_);
        sortOccurrences(State.occurrences_);
        return AddPrepared(Id, Normalized, State.occurrences_);
    }

    bool ContentSegmentWriter::AddPrepared(ContentId Id, QStringView Normalized, std::span<const Occurrence> Occurrences)
    {
        auto& State = *state_;
        if (!State.ready_ || State.sealed_ || State.docsWritten_ == UINT32_MAX || quint64(Normalized.size()) >= PositionRow)
            return false;
        const auto Doc = State.docsWritten_;
        if (!State.bodyWriter_->Add(Id, Normalized.toUtf8())) return State.ready_ = false;
        for (size_t I = 0; I < Occurrences.size();) {
            const auto Key = Occurrences[I].gram_;
            const auto First = I;
            uint16_t Mask = 0;
            do {
                Mask |= Occurrences[I++].mask_;
            } while (I < Occurrences.size() && Occurrences[I].gram_ == Key);
            if (!State.append({Key, Doc, Mask})) return State.ready_ = false;
            if (HasInitialPositions(Key)) {
                for (auto J = First; J < I; ++J)
                    if (!State.append({Key, Doc, PositionRow | Occurrences[J].position_})) return State.ready_ = false;
            }
        }
        ++State.docsWritten_;
        return true;
    }

    bool ContentSegmentWriter::Finish(const QString& Path, std::span<const SegmentStreamSection> Extra, const std::atomic_bool* Cancel)
    {
        if (!state_->seal(Cancel) || cancelled(Cancel)) return false;
        QBuffer Meta;
        const auto Sections = state_->sections(Meta, Extra);
        if (!WriteSegmentImage(Path, Sections, format::SectionAlignment)) return false;
        QFile Result(Path);
        return Result.open(QIODevice::ReadOnly) && VerifySegmentImage(Result, format::SectionAlignment);
    }

    bool ContentSegmentWriter::AddPrepared(ContentId Id, const PreparedContent& Content)
    {
        auto& State = *state_;
        if (!State.ready_ || State.sealed_ || State.docsWritten_ == UINT32_MAX) return false;
        QByteArray Expanded;
        QByteArrayView Text(Content.body_);
        if (Content.expandedBytes_) {
            Expanded = QByteArray(Content.expandedBytes_, Qt::Uninitialized);
            if (LZ4_decompress_safe(Text.data(), Expanded.data(), int(Text.size()), int(Expanded.size())) != Expanded.size())
                return State.ready_ = false;
            Text = QByteArrayView(Expanded);
        }
        if (!State.bodyWriter_->Add(Id, Text)) return State.ready_ = false;
        auto Data = Content.terms_.constData();
        const auto End = Data + Content.terms_.size();
        Gram Key = 0;
        while (Data != End) {
            uint64_t Gap = 0;
            if (!ReadVarint(Data, End, Gap) || !Gap || Gap > UINT64_MAX - Key || End - Data < qsizetype(sizeof(uint16_t)))
                return State.ready_ = false;
            Key += Gap;
            const auto Mask = qFromLittleEndian<uint16_t>(Data);
            Data += sizeof(Mask);
            if (!State.append({Key, State.docsWritten_, Mask})) return State.ready_ = false;
            if (HasInitialPositions(Key)) {
                uint64_t Count = 0;
                if (!ReadVarint(Data, End, Count) || !Count || Count > uint64_t(End - Data)) return State.ready_ = false;
                uint32_t Position = 0;
                for (uint64_t I = 0; I < Count; ++I) {
                    if (!ReadVarint(Data, End, Gap) || Gap >= PositionRow - Position) return State.ready_ = false;
                    Position += uint32_t(Gap);
                    if (!State.append({Key, State.docsWritten_, PositionRow | Position})) return State.ready_ = false;
                }
            }
        }
        ++State.docsWritten_;
        return true;
    }

    bool ContentSegmentWriter::WriteImage(QIODevice& Output, qsizetype Alignment,
        std::span<const SegmentStreamSection> Extra, const std::atomic_bool* Cancel)
    {
        if (!state_->seal(Cancel) || cancelled(Cancel)) return false;
        QBuffer Meta;
        const auto Sections = state_->sections(Meta, Extra);
        return WriteSegmentImage(Output, Sections, Alignment);
    }

    uint32_t ContentSegmentWriter::PeakBufferedRows() const { return state_->peakRows_; }
    uint64_t ContentSegmentWriter::PostingRows() const { return state_->postingsWritten_; }

    void ContentSegmentWriter::CleanupAbandoned(const QString& WorkDirectory)
    {
        const QDir Root(WorkDirectory);
        const auto CanonicalRoot = Root.canonicalPath();
        if (CanonicalRoot.isEmpty()) return;
        for (const auto& Info : Root.entryInfoList({QString::fromLatin1(DirectoryPrefix) + "??????"},
            QDir::Dirs | QDir::Hidden | QDir::NoSymLinks | QDir::NoDotAndDotDot)) {
            if (QFileInfo(Info.canonicalFilePath()).absoluteDir().canonicalPath() != CanonicalRoot) continue;
            QDir Run(Info.absoluteFilePath());
            QFile Owner(Run.filePath("owner"));
            if (!Owner.open(QIODevice::ReadOnly) || Owner.size() != 8 || Owner.readAll() != Marker) continue;
            Owner.close();
            QLockFile Lock(Run.filePath("owner.lock"));
            Lock.setStaleLockTime(0);
            if (!Lock.tryLock(0)) continue;
            bool Complete = true;
            for (const auto& Item : Run.entryInfoList(QDir::Files | QDir::Hidden | QDir::System)) {
                if (Item.fileName() == "owner.lock" || Item.fileName() == "owner") continue;
                Complete &= QFile::remove(Item.absoluteFilePath());
            }
            if (Complete) Complete = Owner.remove();
            // Windows에서는 잠금이 살아 있는 동안 owner.lock을 지울 수 없다.
            Lock.unlock();
            if (Complete) Root.rmdir(Info.fileName());
        }
    }
}
