#include "stdafx.h"
#include "contentJournal.hpp"

/// 공통 라이브러리
#include "commonLibs/storage/crc32c.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryFile>
#include <QtCore/qt_windows.h>
#include <algorithm>
#include <bit>

namespace hc::index::content
{
    namespace
    {
        using format::RecordHeader;
        using format::RecordKind;
        static_assert(std::endian::native == std::endian::little);
        constexpr uint64_t ReadWindow = 4 * 1024 * 1024;

        constexpr uint64_t extent(uint64_t Payload)
        {
            return (sizeof(RecordHeader) + Payload + format::RecordAlignment - 1) & ~uint64_t(format::RecordAlignment - 1);
        }

        uint32_t checksum(RecordHeader Header, QByteArrayView Payload)
        {
            Header.crc32c_ = 0;
            const auto Seed = storage::Crc32c(&Header, sizeof(Header));
            return storage::Crc32c(Payload.data(), size_t(Payload.size()), Seed);
        }

        RecordHeader header(RecordKind Kind, uint64_t Generation, uint64_t Sequence, ContentCursor Cursor, QByteArrayView Payload)
        {
            RecordHeader Head{};
            std::memcpy(Head.magic_, format::RecordMagic.data(), sizeof(Head.magic_));
            Head.version_ = format::Version;
            Head.tokenizerVersion_ = format::TokenizerVersion;
            Head.kind_ = Kind;
            Head.generation_ = Generation;
            Head.sequence_ = Sequence;
            Head.usn_ = Cursor.usn_;
            Head.journalId_ = Cursor.journalId_;
            Head.payloadBytes_ = Payload.size();
            Head.crc32c_ = checksum(Head, Payload);
            return Head;
        }

        bool knownVersion(const RecordHeader& Head)
        {
            return !std::memcmp(Head.magic_, format::RecordMagic.data(), sizeof(Head.magic_))
                && Head.version_ == format::Version && Head.tokenizerVersion_ == format::TokenizerVersion;
        }

        bool dataRecord(RecordKind Kind) { return Kind == RecordKind::Delta || Kind == RecordKind::Compact || Kind == RecordKind::Run; }

        std::optional<format::JournalRun> readRun(QByteArrayView Payload)
        {
            if (Payload.size() != sizeof(format::JournalRun)) return std::nullopt;
            format::JournalRun Run{};
            std::memcpy(&Run, Payload.data(), sizeof(Run));
            if (!(Run.file_ & format::JournalRunFileBit) || Run.bytes_ < format::SectionAlignment
                || !Run.weight_ || Run.written_ < Run.bytes_ || Run.reserved_ || Run.count_ == 1) return std::nullopt;
            return Run;
        }

        QByteArrayView runPayload(const format::JournalRun& Run)
        {
            return {reinterpret_cast<const char*>(&Run), sizeof(Run)};
        }

        void applyRecord(std::vector<size_t>& Active, const ContentJournalRecord& Record, size_t Index)
        {
            using enum RecordKind;
            if (Record.header_.kind_ == SwitchBase || Record.header_.kind_ == Compact) Active.clear();
            if (Record.run_) {
                const auto First = Active.begin() + Record.run_->first_;
                Active.insert(Active.erase(First, First + Record.run_->count_), Index);
            } else if (dataRecord(Record.header_.kind_)) {
                Active.push_back(Index);
            }
        }

        bool seek(HANDLE File, uint64_t Position)
        {
            LARGE_INTEGER Offset{};
            Offset.QuadPart = Position;
            return SetFilePointerEx(File, Offset, nullptr, FILE_BEGIN) != 0;
        }

        bool write(HANDLE File, const void* Data, uint64_t Size)
        {
            auto At = static_cast<const char*>(Data);
            while (Size) {
                DWORD Written = 0;
                const auto Chunk = DWORD(std::min<uint64_t>(Size, 1u << 20));
                if (!WriteFile(File, At, Chunk, &Written, nullptr) || !Written) return false;
                Size -= Written;
                At += Written;
            }
            return true;
        }

        std::optional<uint32_t> streamPayload(const SegmentMapping& Mapping, uint64_t Offset, RecordHeader Header,
            QIODevice* Output = nullptr)
        {
            Header.crc32c_ = 0;
            auto Crc = storage::Crc32c(&Header, sizeof(Header));
            for (uint64_t Left = Header.payloadBytes_; Left;) {
                const auto Bytes = std::min(Left, ReadWindow);
                const auto Page = Mapping.Map(Offset, Bytes);
                if (!Page.owner_ || (Output && Output->write(Page.bytes_.data(), Bytes) != Bytes)) return std::nullopt;
                Crc = storage::Crc32c(Page.bytes_.data(), size_t(Bytes), Crc);
                Offset += Bytes;
                Left -= Bytes;
            }
            return Crc;
        }

        bool installJournal(HANDLE File, const QString& Path)
        {
            const auto Name = QDir::toNativeSeparators(QFileInfo(Path).absoluteFilePath());
            const auto NameBytes = size_t(Name.size()) * sizeof(wchar_t);
            QByteArray Buffer(offsetof(FILE_RENAME_INFO, FileName) + NameBytes + sizeof(wchar_t), char(0));
            auto* Rename = reinterpret_cast<FILE_RENAME_INFO*>(Buffer.data());
            Rename->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
            Rename->FileNameLength = DWORD(NameBytes);
            std::memcpy(Rename->FileName, Name.utf16(), NameBytes);
            // 새 이름으로 연 독자만 교체된 파일을 보며 기존 매핑은 스냅샷의 수명까지 유효하다.
            return SetFileInformationByHandle(File, FileRenameInfoEx, Rename, DWORD(Buffer.size())) != 0;
        }
    }

    struct ContentJournal::State
    {
        explicit State(QString Path) : path_(std::move(Path)) {}
        ~State() { close(); }

        void close()
        {
            if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
            file_ = INVALID_HANDLE_VALUE;
        }

        bool open(DWORD Creation)
        {
            file_ = CreateFileW(reinterpret_cast<LPCWSTR>(path_.utf16()), GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, Creation, FILE_ATTRIBUTE_NORMAL, nullptr);
            return file_ != INVALID_HANDLE_VALUE;
        }

        QString path_;
        HANDLE file_ = INVALID_HANDLE_VALUE;
        uint64_t bytes_ = 0, generation_ = 0, sequence_ = 0;
        ContentCursor cursor_;
        bool poisoned_ = false;
    };

    ContentJournal::ContentJournal(QString Path) : state_(std::make_unique<State>(std::move(Path))) {}
    ContentJournal::~ContentJournal() = default;

    QString ContentJournal::RunPath(uint64_t File) const
    {
        return state_->path_.chopped(5) + "-c" + QString::number(File) + ".hcci";
    }

    std::optional<uint32_t> JournalRunFingerprint(QIODevice& File)
    {
        if (File.size() < format::SectionAlignment || !File.seek(0)) return std::nullopt;
        const auto Head = File.read(format::SectionAlignment);
        if (ReadSegmentRanges(Head, File.size(), format::SectionAlignment).empty()) return std::nullopt;
        return storage::Crc32c(Head.data(), size_t(Head.size()));
    }

    std::vector<size_t> ActiveContentRecords(std::span<const ContentJournalRecord> Records)
    {
        std::vector<size_t> Active;
        for (size_t I = 0; I < Records.size(); ++I) applyRecord(Active, Records[I], I);
        return Active;
    }

    std::optional<std::vector<ContentJournalRecord>> ContentJournal::Open()
    {
        auto& S = *state_;
        S.close();
        if (!S.open(OPEN_ALWAYS)) return std::nullopt;
        LARGE_INTEGER Length{};
        if (!GetFileSizeEx(S.file_, &Length) || Length.QuadPart < 0) return std::nullopt;
        S.bytes_ = Length.QuadPart;
        S.generation_ = S.sequence_ = 0;
        S.cursor_ = {};
        S.poisoned_ = false;
        if (!S.bytes_) {
            const auto Initial = Append(RecordKind::Checkpoint, 0, {});
            return Initial ? std::optional(std::vector{*Initial}) : std::nullopt;
        }

        auto Owner = SegmentMapping::Open(reinterpret_cast<qintptr>(S.file_));
        if (!Owner) return std::nullopt;
        std::vector<ContentJournalRecord> Records;
        std::vector<size_t> Active;
        uint64_t Position = 0;
        while (S.bytes_ - Position >= sizeof(RecordHeader)) {
            RecordHeader Head{};
            const auto HeadPage = Owner->Map(Position, sizeof(Head));
            if (!HeadPage.owner_) return std::nullopt;
            std::memcpy(&Head, HeadPage.bytes_.data(), sizeof(Head));
            // 본문·props가 같은 레코드 외피와 CRC를 쓴다. 다른 판은 잘린 꼬리로 간주해 지우지 않는다.
            if (!std::memcmp(Head.magic_, format::RecordMagic.data(), sizeof(Head.magic_)) && !knownVersion(Head))
                return std::nullopt;
            if (!knownVersion(Head) || Head.payloadBytes_ > S.bytes_ - Position - sizeof(Head)) break;
            const auto Extent = extent(Head.payloadBytes_);
            if (Extent > S.bytes_ - Position) break;
            const auto Crc = streamPayload(*Owner, Position + sizeof(Head), Head);
            if (!Crc) return std::nullopt;
            if (*Crc != Head.crc32c_) break;
            if (Records.empty()) {
                if (Head.kind_ != RecordKind::Checkpoint || Head.payloadBytes_) return std::nullopt;
            } else {
                if (S.sequence_ == UINT64_MAX || Head.sequence_ != S.sequence_ + 1) break;
                if (Head.kind_ == RecordKind::SwitchBase || Head.kind_ == RecordKind::SwitchCatalog) {
                    if (Head.payloadBytes_ || S.generation_ == UINT64_MAX || Head.generation_ != S.generation_ + 1) break;
                } else if (!dataRecord(Head.kind_) || !Head.payloadBytes_ || Head.generation_ != S.generation_) {
                    break;
                }
            }
            ContentJournalRecord Record{Head, Position, Extent, {}};
            if (Head.kind_ == RecordKind::Run) {
                if (Head.payloadBytes_ != sizeof(format::JournalRun)) break;
                const auto Payload = Owner->Map(Position + sizeof(Head), Head.payloadBytes_);
                if (!Payload.owner_) return std::nullopt;
                Record.run_ = readRun(Payload.bytes_);
                if (!Record.run_ || Record.run_->first_ > Active.size()
                    || Record.run_->count_ > Active.size() - Record.run_->first_
                    || (!Record.run_->count_ && Record.run_->first_ != Active.size())) break;
            }
            applyRecord(Active, Record, Records.size());
            Records.push_back(std::move(Record));
            Position += Extent;
            S.generation_ = Head.generation_;
            S.sequence_ = Head.sequence_;
            S.cursor_ = {Head.journalId_, Head.usn_};
        }
        if (Records.empty()) return std::nullopt;
        // 대체되고 지워진 파일은 열지 않는다. 아직 참조하는 파일이 손상됐으면 그 참조 앞부터 다시 판단한다.
        for (;;) {
            const auto Bad = std::find_if(Active.begin(), Active.end(), [&](size_t I) {
                if (!Records[I].run_) return false;
                const auto& Run = *Records[I].run_;
                QFile File(RunPath(Run.file_));
                return !File.open(QIODevice::ReadOnly) || uint64_t(File.size()) != Run.bytes_
                    || JournalRunFingerprint(File) != Run.headerCrc_;
            });
            if (Bad == Active.end()) break;
            Position = Records[*Bad].start_;
            Records.resize(*Bad);
            Active = ActiveContentRecords(Records);
        }
        if (Position != S.bytes_) {
            // Windows에서는 매핑을 닫아야 잘린 끝을 파일에서 제거할 수 있다.
            Owner.reset();
            if (!seek(S.file_, Position) || !SetEndOfFile(S.file_) || !FlushFileBuffers(S.file_)) return std::nullopt;
            S.bytes_ = Position;
            Owner = SegmentMapping::Open(reinterpret_cast<qintptr>(S.file_));
            if (!Owner) return std::nullopt;
        }
        const auto& Tail = Records.back().header_;
        S.generation_ = Tail.generation_;
        S.sequence_ = Tail.sequence_;
        S.cursor_ = {Tail.journalId_, Tail.usn_};
        for (auto& Record : Records)
            if (Record.header_.payloadBytes_ && !Record.run_) Record.mapping_ = Owner;
        return Records;
    }

    std::optional<ContentJournalRecord> ContentJournal::Append(RecordKind Kind, uint64_t Generation,
        ContentCursor Cursor, QByteArrayView Payload, const CommitObserver& Observe)
    {
        auto& S = *state_;
        if (S.file_ == INVALID_HANDLE_VALUE || S.poisoned_ || S.sequence_ == UINT64_MAX) return std::nullopt;
        if (Kind == RecordKind::Checkpoint) {
            if (S.bytes_ || !Payload.empty()) return std::nullopt;
        } else if (Kind == RecordKind::SwitchBase || Kind == RecordKind::SwitchCatalog) {
            if (!S.bytes_ || S.generation_ == UINT64_MAX || Generation != S.generation_ + 1 || !Payload.empty()) return std::nullopt;
        } else if (!S.bytes_ || !dataRecord(Kind) || Generation != S.generation_ || Payload.empty()) {
            return std::nullopt;
        }
        const auto Run = Kind == RecordKind::Run ? readRun(Payload) : std::nullopt;
        if (Kind == RecordKind::Run && !Run) return std::nullopt;
        const auto Head = header(Kind, Generation, S.bytes_ ? S.sequence_ + 1 : 0, Cursor, Payload);
        const auto Extent = extent(Payload.size());
        if (S.bytes_ > INT64_MAX - Extent) return std::nullopt;
        const auto Start = S.bytes_;
        // 쓰기 실패 뒤에는 범위를 이어 쓰지 않고 다음 시작의 CRC 복구에 맡긴다.
        S.poisoned_ = true;
        if (!seek(S.file_, Start) || !write(S.file_, &Head, sizeof(Head))) return std::nullopt;
        if (Observe) Observe(CommitStage::HeaderWritten);
        constexpr std::array<char, format::RecordAlignment> Padding{};
        if (!write(S.file_, Payload.data(), Payload.size())
            || !write(S.file_, Padding.data(), Extent - sizeof(Head) - Payload.size())) return std::nullopt;
        if (Observe) Observe(CommitStage::BeforeFlush);
        if (!FlushFileBuffers(S.file_)) return std::nullopt;
        ContentJournalRecord Record{Head, Start, Extent, {}, Run};
        if (!Payload.empty() && !Run) {
            Record.mapping_ = SegmentMapping::Open(reinterpret_cast<qintptr>(S.file_));
            if (!Record.mapping_) return std::nullopt;
        }
        S.bytes_ += Extent;
        S.generation_ = Generation;
        S.sequence_ = Head.sequence_;
        S.cursor_ = Cursor;
        S.poisoned_ = false;
        return Record;
    }

    bool ContentJournal::Rewrite(std::span<ContentJournalRecord> LiveRecords)
    {
        auto& S = *state_;
        if (S.poisoned_ || S.file_ == INVALID_HANDLE_VALUE) return false;
        if (LiveRecords.size() > S.sequence_) return false;
        std::vector<ContentJournalRecord> Rewritten;
        Rewritten.reserve(LiveRecords.size());
        uint64_t NewSize = 0;
        QString Address;
        {
            QTemporaryFile File(S.path_ + ".swap-XXXXXX");
            if (!File.open()) return false;
            const auto First = S.sequence_ - LiveRecords.size();
            // 복사한 첫 참조가 사라져도 가장 최근 커서에서 시작해 이전 변경을 건너뛰지 않는다.
            const auto Checkpoint = header(RecordKind::Checkpoint, S.generation_, First,
                LiveRecords.empty() ? S.cursor_ : ContentCursor{}, {});
            if (File.write(reinterpret_cast<const char*>(&Checkpoint), sizeof(Checkpoint)) != sizeof(Checkpoint)) return false;
            auto Sequence = First;
            for (const auto& Record : LiveRecords) {
                const auto Start = uint64_t(File.pos());
                if (Record.run_) {
                    auto Run = *Record.run_;
                    Run.first_ = uint32_t(Rewritten.size());
                    Run.count_ = 0;
                    const auto Payload = runPayload(Run);
                    const auto Head = header(RecordKind::Run, S.generation_, ++Sequence, Record.EndCursor(), Payload);
                    if (File.write(reinterpret_cast<const char*>(&Head), sizeof(Head)) != sizeof(Head)
                        || File.write(Payload.data(), Payload.size()) != Payload.size()) return false;
                    Rewritten.push_back({Head, Start, extent(Payload.size()), {}, Run});
                    continue;
                }
                auto Head = Record.header_;
                Head.kind_ = RecordKind::Delta;
                Head.generation_ = S.generation_;
                Head.sequence_ = ++Sequence;
                const auto Extent = extent(Head.payloadBytes_);
                constexpr std::array<char, format::RecordAlignment> Padding{};
                const auto Tail = Extent - sizeof(Head) - Head.payloadBytes_;
                if (!Record.mapping_ || !File.seek(Start + sizeof(Head))) return false;
                const auto Crc = streamPayload(*Record.mapping_, Record.start_ + sizeof(Head), Head, &File);
                if (!Crc || (Tail && File.write(Padding.data(), Tail) != Tail)) return false;
                Head.crc32c_ = *Crc;
                if (!File.seek(Start) || File.write(reinterpret_cast<const char*>(&Head), sizeof(Head)) != sizeof(Head)
                    || !File.seek(Start + Extent)) return false;
                Rewritten.push_back({Head, Start, Extent, {}});
            }
            if (!File.flush()) return false;
            NewSize = uint64_t(File.pos());
            Address = QDir::toNativeSeparators(File.fileName());
            // QTemporaryFile::close는 임시 파일 핸들을 재열기용으로 유지한다.
            // DELETE 권한을 가진 핸들로 다시 열기 전에 객체 수명을 끝낸다.
            File.setAutoRemove(false);
        }
        const auto Remove = qScopeGuard([&] { QFile::remove(Address); });
        const auto Handle = CreateFileW(reinterpret_cast<LPCWSTR>(Address.utf16()), GENERIC_READ | GENERIC_WRITE | DELETE,
            FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (Handle == INVALID_HANDLE_VALUE) return false;
        auto Close = qScopeGuard([&] { CloseHandle(Handle); });
        const auto Mapping = SegmentMapping::Open(reinterpret_cast<qintptr>(Handle));
        if (!Mapping) return false;
        for (auto& Record : Rewritten)
            if (!Record.run_) Record.mapping_ = Mapping;
        if (!FlushFileBuffers(Handle) || !installJournal(Handle, S.path_)) return false;
        S.close();
        S.file_ = Handle;
        Close.dismiss();
        S.bytes_ = NewSize;
        std::move(Rewritten.begin(), Rewritten.end(), LiveRecords.begin());
        return true;
    }

    uint64_t ContentJournal::Bytes() const { return state_->bytes_; }
    uint64_t ContentJournal::Sequence() const { return state_->sequence_; }
    ContentCursor ContentJournal::Cursor() const { return state_->cursor_; }
}
