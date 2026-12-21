#include "stdafx.h"
#include "volumeStore.hpp"

/// 모듈
#include "contentSegmentReader.hpp"
#include "contentSegmentMerge.hpp"
#include "contentSegmentWriter.hpp"
#include "propsStore.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryFile>
#include <QThreadPool>
#include <QtCore/qt_windows.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <deque>
#include <thread>
#include <io.h>

namespace hc::index::content
{
    namespace
    {
        using Clock = std::chrono::steady_clock;
        using format::RecordKind;
        using Reader = std::shared_ptr<ContentSegmentReader>;

        bool cancelled(const std::atomic_bool* Cancel) { return Cancel && Cancel->load(std::memory_order_relaxed); }

        class CountPool : public QThreadPool
        {
        public:
            CountPool()
            {
                setMaxThreadCount(int(std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u)));
                setThreadPriority(QThread::LowPriority);
            }
        };

        CountPool& countPool()
        {
            static CountPool Pool;
            return Pool;
        }

        bool flushFile(QFileDevice& File)
        {
            return File.flush() && FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(File.handle())));
        }

        uint64_t baseFoldTime(const QFileInfo& Base)
        {
            const auto Modified = Base.lastModified();
            return Modified.isValid() ? uint64_t(std::max<qint64>(0, Modified.toSecsSinceEpoch())) : 0;
        }

        template<typename T>
        void append(QByteArray& Bytes, const T& Value)
        {
            Bytes.append(reinterpret_cast<const char*>(&Value), sizeof(Value));
        }

        struct Sections
        {
            explicit Sections(const CatalogSections& Catalog)
            {
                const std::array Data{&Catalog.files_, &Catalog.refs_, &Catalog.contents_, &Catalog.hashes_, &Catalog.tomb_};
                for (size_t I = 0; I < buffers_.size(); ++I) {
                    const auto Name = format::CatalogSections[I];
                    buffers_[I].setData(*Data[I]);
                    buffers_[I].open(QIODevice::ReadOnly);
                    sources_[I] = {QByteArray(Name.data(), Name.size()), &buffers_[I]};
                }
            }
            std::array<QBuffer, format::CatalogSections.size()> buffers_;
            std::array<SegmentStreamSection, format::CatalogSections.size()> sources_;
        };

        Reader openRecord(const ContentJournalRecord& Record)
        {
            auto Index = std::make_shared<ContentSegmentReader>();
            return Index->OpenMapped(Record.mapping_, Record.start_ + sizeof(Record.header_),
                Record.header_.payloadBytes_, format::RecordAlignment) ? Index : Reader{};
        }

        struct Delta
        {
            ContentJournalRecord record_;
            Reader reader_;
            std::shared_ptr<std::atomic_bool> retired_;

            void Retire() const
            {
                if (retired_) retired_->store(true, std::memory_order_relaxed);
            }
        };

        bool writeRun(QTemporaryFile& File, const QString& Scratch, std::span<const Reader> Inputs,
            const std::atomic_bool* Cancel)
        {
            CatalogSections Tables;
            QHash<FileKey, CatalogFile> Edits;
            for (const auto& Index : Inputs) {
                const auto Contents = Index->Section("contents");
                const auto Files = Index->Section("files");
                if (Contents.size() % sizeof(CatalogContent) || Files.size() % sizeof(CatalogFile)) return false;
                Tables.contents_.append(Contents);
                for (qsizetype At = 0; At < Files.size(); At += sizeof(CatalogFile)) {
                    CatalogFile Row;
                    std::memcpy(&Row, Files.data() + At, sizeof(Row));
                    Edits.insert(Row.key_, Row);
                }
            }
            for (const auto& Row : Edits) append(Tables.files_, Row);
            Sections Extras(Tables);
            // 참조가 0인 본문도 나중 레코드에서 재사용할 수 있다. 제거는 기본 병합에서만 한다.
            return File.open() && MergeContentSegments(File, format::SectionAlignment, Scratch, Inputs,
                [](ContentId) { return true; }, Extras.sources_, Cancel) && flushFile(File)
                && VerifySegmentImage(File, format::SectionAlignment) && !cancelled(Cancel);
        }

        bool writeBase(QIODevice& Output, const QString& Scratch, const ContentCatalog& Catalog,
            std::span<const Reader> Indices, const std::atomic_bool* Cancel)
        {
            DocumentId Documents = 0;
            for (const auto& Index : Indices) {
                for (DocumentId Doc = 0; Doc < Index->DocumentCount(); ++Doc) {
                    if (cancelled(Cancel)) return false;
                    const auto Content = Index->ContentOf(Doc);
                    if (!Content) return false;
                    if (Catalog.RefCount(*Content)) ++Documents;
                }
            }
            std::array<QTemporaryFile, format::CatalogSections.size()> Spools;
            std::array<QFile*, format::CatalogSections.size()> Files{};
            std::array<SegmentStreamSection, format::CatalogSections.size()> Extras;
            for (size_t I = 0; I < Spools.size(); ++I) {
                Spools[I].setFileTemplate(Scratch + ".fold-catalog-XXXXXX");
                if (!Spools[I].open()) return false;
                Files[I] = &Spools[I];
                const auto Name = format::CatalogSections[I];
                Extras[I] = {QByteArray(Name.data(), Name.size()), Files[I]};
            }
            return Catalog.WriteBase(Files, Documents, Cancel)
                && MergeContentSegments(Output, format::SectionAlignment, Scratch, Indices,
                    [&](ContentId Id) { return Catalog.RefCount(Id) != 0; }, Extras, Cancel, true);
        }

        struct PreparedBody
        {
            ContentId id_ = NoContent;
            PreparedContent content_;
        };

        struct Pending
        {
            bool Empty() const { return files_.isEmpty() && contents_.empty(); }
            QHash<FileKey, CatalogFile> files_;
            QMap<FileKey, QByteArray> props_;
            std::vector<CatalogContent> contents_;
            std::vector<PreparedBody> bodies_;
            uint64_t rows_ = 0, bytes_ = 0;
            Clock::time_point since_{};
        };

        // 조회와 저널이 같은 불변 입력을 공유한다. 같은 세대에서 동시에 들어온 검색은
        // 한 번만 인코딩한다. 저장소 잠금 없이도 이전 세대의 검색을 끝낼 수 있다.
        struct Batch
        {
            Pending input_;
            QByteArray tombs_;
            std::mutex renderMutex_;
            bool scheduled_ = false;  // 저장소 잠금 아래에서만 접근
            std::shared_ptr<QByteArray> image_;
            Reader reader_;

            bool Render()
            {
                std::lock_guard Lock(renderMutex_);
                if (reader_) return true;
                if (input_.rows_ > UINT32_MAX) return false;
                ContentSegmentWriter Writer(uint32_t(std::max<uint64_t>(1, input_.rows_)));
                for (const auto& Body : input_.bodies_)
                    if (!Writer.AddPrepared(Body.id_, Body.content_)) return false;
                CatalogSections Catalog;
                for (const auto& File : std::as_const(input_.files_)) append(Catalog.files_, File);
                for (const auto& Content : input_.contents_) append(Catalog.contents_, Content);
                Catalog.tomb_ = tombs_;
                Sections Extras(Catalog);
                std::vector<SegmentStreamSection> Sources(Extras.sources_.begin(), Extras.sources_.end());
                if (!input_.props_.isEmpty()) Sources.push_back({"props", nullptr, [&](QIODevice& Output) {
                    return props::Write(Output, input_.props_);
                }});
                auto Payload = std::make_shared<QByteArray>();
                QBuffer Buffer(Payload.get());
                if (!Buffer.open(QIODevice::ReadWrite) || !Writer.WriteImage(Buffer, format::RecordAlignment, Sources))
                    return false;
                Reader Index(new ContentSegmentReader, [Payload](ContentSegmentReader* Index) { delete Index; });
                if (!Index->OpenView(*Payload, format::RecordAlignment)) return false;
                image_ = std::move(Payload);
                reader_ = std::move(Index);
                input_.files_ = {};
                input_.props_.clear();
                input_.contents_ = {};
                input_.bodies_ = {};
                tombs_.clear();
                return true;
            }
        };
    }

    struct VolumeSearch::State
    {
        struct Row { FileKey file_; ContentId content_; DocumentId document_; uint32_t index_; bool exact_; };
        QueryPlan plan_;
        std::vector<Reader> indices_;
        std::vector<Row> rows_;
        mutable std::mutex pageMutex_;
        mutable std::mutex verifiedMutex_;
        mutable std::timed_mutex countMutex_;
        mutable QHash<ContentId, bool> verified_;
        mutable std::optional<uint64_t> exactCount_;
        mutable std::vector<size_t> confirmedRows_;
        mutable size_t nextCandidate_ = 0;
        bool exact_ = true;

        bool rankRows(const ContentRanks& Callback, const std::atomic_bool* Cancel)
        {
            struct RankedRow { quint64 rank_; size_t row_; };
            std::vector<RankedRow> Ranked;
            {
                if (cancelled(Cancel)) return false;
                std::vector<FileKey> Files;
                Files.reserve(rows_.size());
                for (const auto& Row : rows_) Files.push_back(Row.file_);
                std::vector<quint64> Ranks(rows_.size());
                if (!Callback(Files, Ranks) || cancelled(Cancel)) return false;
                Ranked.reserve(Ranks.size());
                for (size_t I = 0; I < Ranks.size(); ++I) Ranked.push_back({Ranks[I], I});
            }
            std::sort(Ranked.begin(), Ranked.end(), [&](const RankedRow& A, const RankedRow& B) {
                if (A.rank_ != B.rank_) return A.rank_ < B.rank_;
                return rows_[A.row_].file_ < rows_[B.row_].file_;
            });
            // 순열의 각 순환만 옮겨 큰 결과 행 배열을 한 번 더 할당하지 않는다.
            for (size_t I = 0; I < Ranked.size(); ++I) {
                if (Ranked[I].row_ == I) continue;
                const auto First = rows_[I];
                auto At = I;
                while (Ranked[At].row_ != I) {
                    const auto Source = Ranked[At].row_;
                    rows_[At] = rows_[Source];
                    Ranked[At].row_ = At;
                    At = Source;
                }
                rows_[At] = First;
                Ranked[At].row_ = At;
            }
            return !cancelled(Cancel);
        }

        std::optional<bool> confirm(const Row& Row) const
        {
            if (Row.exact_) return true;
            {
                std::lock_guard Lock(verifiedMutex_);
                const auto Known = verified_.constFind(Row.content_);
                if (Known != verified_.cend()) return *Known;
            }
            const auto Confirmed = ConfirmCandidate(*indices_[Row.index_], plan_, Row.document_);
            if (Confirmed) {
                std::lock_guard Lock(verifiedMutex_);
                verified_.insert(Row.content_, *Confirmed);
            }
            return Confirmed;
        }

        bool scanTo(size_t Wanted, const std::atomic_bool* Cancel) const
        {
            while (nextCandidate_ < rows_.size() && confirmedRows_.size() < Wanted) {
                if (cancelled(Cancel)) return false;
                const auto Match = confirm(rows_[nextCandidate_]);
                if (!Match) return false;
                if (*Match) confirmedRows_.push_back(nextCandidate_);
                ++nextCandidate_;
            }
            if (nextCandidate_ == rows_.size()) {
                std::lock_guard Lock(verifiedMutex_);
                exactCount_ = confirmedRows_.size();
            }
            return true;
        }

        std::optional<uint64_t> knownCount() const
        {
            std::lock_guard Lock(verifiedMutex_);
            return exactCount_;
        }

        std::optional<uint64_t> countRange(const ContentSegmentReader& Index, ContentSegmentReader::Stream& Stream,
            std::span<const uint64_t> Keys, QByteArrayView Needle, BodyStore::Cache& Cache, QByteArray& Scratch,
            const std::atomic_bool* Cancel) const
        {
            struct Document
            {
                ContentId content_ = 0;
                DocumentId document_ = 0;
                size_t references_ = 0;
                std::optional<bool> match_;
            };
            std::array<Document, 64> Batch;
            uint64_t Count = 0;
            auto At = Keys.begin();
            while (At != Keys.end()) {
                if (cancelled(Cancel)) return std::nullopt;
                size_t Size = 0;
                while (Size < Batch.size() && At != Keys.end()) {
                    const auto Key = *At;
                    const auto Document = DocumentId(Key);
                    const auto Content = Index.ContentOf(Document);
                    if (!Content) return std::nullopt;
                    auto Next = At + 1;
                    if (Next != Keys.end() && *Next == Key) Next = std::upper_bound(Next, Keys.end(), Key);
                    Batch[Size++] = {*Content, Document, size_t(Next - At), std::nullopt};
                    At = Next;
                }
                const auto Documents = std::span(Batch).first(Size);
                {
                    std::lock_guard Lock(verifiedMutex_);
                    for (auto& Doc : Documents) {
                        if (const auto Known = verified_.constFind(Doc.content_); Known != verified_.cend()) Doc.match_ = *Known;
                    }
                }
                for (auto& Doc : Documents) {
                    if (cancelled(Cancel)) return std::nullopt;
                    if (!Doc.match_) {
                        const auto Text = Stream.ReadBodyUtf8(Doc.document_, Cache, Scratch, Cancel);
                        if (!Text || cancelled(Cancel)) return std::nullopt;
                        // 양쪽 모두 NFC와 case folding을 이미 거쳤다. 유효한 UTF-8의 바이트 일치는 코드 포인트 일치다.
                        // QString 변환이 앞쪽 BOM을 처리하는 경우와 정규식·초성은 페이지와 같은 판정기를 쓴다.
                        Doc.match_ = !Needle.empty() && !Text->startsWith(QByteArrayView("\xef\xbb\xbf", 3))
                            ? Text->contains(Needle) : MatchCandidate(QString::fromUtf8(*Text), plan_);
                    }
                    if (*Doc.match_) Count += Doc.references_;
                }
                {
                    std::lock_guard Lock(verifiedMutex_);
                    for (const auto& Doc : Documents) verified_.insert(Doc.content_, *Doc.match_);
                }
            }
            return Count;
        }

        std::optional<uint64_t> countSorted(std::vector<uint64_t>& Keys, QByteArrayView Needle,
            const std::atomic_bool* Cancel) const
        {
            struct CancelSort {};
            if (Cancel) {
                try {
                    size_t Compared = 0;
                    std::sort(Keys.begin(), Keys.end(), [&](uint64_t A, uint64_t B) {
                        if ((++Compared & 4095) == 0 && cancelled(Cancel)) throw CancelSort{};
                        return A < B;
                    });
                } catch (const CancelSort&) { return std::nullopt; }
            } else {
                std::sort(Keys.begin(), Keys.end());
            }

            // 작성기와 병합기는 본문을 문서 번호 순서로 쓴다. 블록을 공유하는 후보는 같은 작업에 둔다.
            constexpr size_t RangeRows = 512;
            struct Range { size_t first_, last_; };
            std::vector<Range> Ranges;
            for (size_t First = 0; First < Keys.size();) {
                if (cancelled(Cancel)) return std::nullopt;
                const auto Segment = Keys[First] >> 32;
                const auto End = size_t(std::upper_bound(Keys.begin() + First, Keys.end(), (Segment << 32) | UINT32_MAX) - Keys.begin());
                auto Last = std::min(End, First + RangeRows);
                if (Last != End) {
                    const auto& Index = *indices_[Segment];
                    auto Body = Index.BodyLocation(DocumentId(Keys[Last - 1]));
                    if (!Body) return std::nullopt;
                    while (Last != End) {
                        if (cancelled(Cancel)) return std::nullopt;
                        const auto Tail = uint64_t(Body->block_) + (uint64_t(Body->start_) + std::max(1u, Body->bytes_) - 1)
                            / format::BodyBlockBytes;
                        const auto Key = Keys[Last];
                        Body = Index.BodyLocation(DocumentId(Key));
                        if (!Body) return std::nullopt;
                        if (Body->block_ > Tail) break;
                        ++Last;
                        if (Last != End && Keys[Last] == Key)
                            Last = size_t(std::upper_bound(Keys.begin() + Last, Keys.begin() + End, Key) - Keys.begin());
                    }
                }
                Ranges.push_back({First, Last});
                First = Last;
            }

            std::atomic_size_t Next = 0;
            std::atomic_uint64_t Total = 0;
            std::atomic_bool Failed = false;
            const auto Work = [&] {
                BodyStore::Cache Cache;
                QByteArray Scratch;
                std::optional<ContentSegmentReader::Stream> Stream;
                uint32_t Previous = UINT32_MAX;
                uint64_t Count = 0;
                while (!cancelled(Cancel) && !Failed.load(std::memory_order_relaxed)) {
                    const auto I = Next.fetch_add(1, std::memory_order_relaxed);
                    if (I >= Ranges.size()) break;
                    const auto [First, Last] = Ranges[I];
                    const auto Segment = uint32_t(Keys[First] >> 32);
                    const auto& Index = *indices_[Segment];
                    if (Segment != Previous) {
                        Cache = {};
                        Stream.emplace(Index);
                        Previous = Segment;
                    }
                    const auto Result = countRange(Index, *Stream, std::span(Keys).subspan(First, Last - First), Needle, Cache, Scratch, Cancel);
                    if (!Result) { Failed.store(true, std::memory_order_relaxed); break; }
                    Count += *Result;
                }
                Total.fetch_add(Count, std::memory_order_relaxed);
            };

            auto& Pool = countPool();
            const auto Workers = std::min<size_t>(Ranges.size(), Pool.maxThreadCount());
            std::vector<std::future<void>> Helpers;
            Helpers.reserve(Workers);
            const auto Join = qScopeGuard([&] { for (auto& Helper : Helpers) if (Helper.valid()) Helper.wait(); });
            for (size_t I = 1; I < Workers; ++I) {
                std::packaged_task<void()> Helper(Work);
                auto Complete = Helper.get_future();
                // 대기열에 넣으면 모든 스레드가 다른 개수 작업의 도움 스레드를 기다릴 수 있다.
                if (!Pool.tryStart(std::move(Helper))) break;
                Helpers.push_back(std::move(Complete));
            }
            Work();
            for (auto& Helper : Helpers) Helper.get();
            if (Failed.load(std::memory_order_relaxed) || cancelled(Cancel)) return std::nullopt;
            return Total.load(std::memory_order_relaxed);
        }

        std::optional<uint64_t> count(const std::atomic_bool* Cancel) const
        {
            if (const auto Known = knownCount()) return Known;
            std::unique_lock Lock(countMutex_, std::defer_lock);
            while (!Lock.try_lock_for(std::chrono::milliseconds(5))) if (cancelled(Cancel)) return std::nullopt;
            if (cancelled(Cancel)) return std::nullopt;
            if (const auto Known = knownCount()) return Known;

            const auto Needle = plan_.initialPattern_.empty() && !plan_.boundaryPattern_ && QStringView(plan_.text_).isValidUtf16()
                ? plan_.text_.toUtf8() : QByteArray{};
            // 파일 참조가 많은 질의도 한 배열에서 정렬하고, UCS-4 변환을 하는 초성 질의에는 여유를 남긴다.
            // 작업 하나당 순서 배열은 각각 최대 16 MiB와 8 MiB다.
            constexpr size_t MaxKeys = 2 * 1024 * 1024;
            const auto MaxRows = plan_.initialPattern_.empty() ? MaxKeys : MaxKeys / 2;
            std::vector<uint64_t> Keys;
            Keys.reserve(std::min(rows_.size(), MaxRows));
            uint64_t Total = 0;
            for (const auto& Row : rows_) {
                if (cancelled(Cancel)) return std::nullopt;
                if (Row.exact_) { ++Total; continue; }
                Keys.push_back((uint64_t(Row.index_) << 32) | Row.document_);
                if (Keys.size() < MaxRows) continue;
                const auto Count = countSorted(Keys, Needle, Cancel);
                if (!Count) return std::nullopt;
                Total += *Count;
                Keys.clear();
            }
            if (!Keys.empty()) {
                const auto Count = countSorted(Keys, Needle, Cancel);
                if (!Count) return std::nullopt;
                Total += *Count;
            }
            if (cancelled(Cancel)) return std::nullopt;
            std::lock_guard CacheLock(verifiedMutex_);
            exactCount_ = Total;
            return Total;
        }
    };

    VolumeSearch::VolumeSearch(std::unique_ptr<State> State) : state_(std::move(State)) {}
    VolumeSearch::~VolumeSearch() = default;

    bool VolumeSearch::VisitCandidates(const std::function<bool(FileKey)>& Visit) const
    {
        return std::all_of(state_->rows_.begin(), state_->rows_.end(), [&](const State::Row& Row) { return Visit(Row.file_); });
    }

    std::optional<VolumePage> VolumeSearch::Page(uint64_t Offset, uint32_t Limit, const std::atomic_bool* Cancel) const
    {
        if (cancelled(Cancel)) return std::nullopt;
        const auto Candidates = state_->rows_.size();
        const auto Start = size_t(std::min<uint64_t>(Offset, Candidates));
        const auto End = Start + std::min<size_t>(Limit, Candidates - Start);
        VolumePage Page{{}, Candidates, false};
        if (state_->exact_) {
            Page.rows_.reserve(End - Start);
            for (auto I = Start; I < End; ++I) {
                if (cancelled(Cancel)) return std::nullopt;
                Page.rows_.push_back(state_->rows_[I].file_);
            }
            return Page;
        }
        std::lock_guard Lock(state_->pageMutex_);
        if (Limit && !state_->scanTo(End, Cancel)) return std::nullopt;
        if (const auto Count = state_->knownCount()) Page.count_ = *Count;
        else {
            Page.approximate_ = true;
            // 후보 수는 본문 대조 전의 상한이다(실측: QStringView 후보 798, 일치 285). 이미 대조한 후보의 일치 비율로 나머지를
            // 추정한다. 아직 대조하지 않았으면(Limit 0) 후보 수를 그대로 둔다. 결과는 확인 수 이상, 후보 수 이하다.
            const auto Scanned = state_->nextCandidate_;
            const auto Matched = state_->confirmedRows_.size();
            if (Scanned) Page.count_ = Matched + uint64_t(double(Candidates - Scanned) * double(Matched) / double(Scanned) + 0.5);
        }
        const auto Confirmed = state_->confirmedRows_.size();
        const auto Ready = std::min(End, Confirmed);
        for (auto I = Start; I < Ready; ++I) {
            if (cancelled(Cancel)) return std::nullopt;
            Page.rows_.push_back(state_->rows_[state_->confirmedRows_[I]].file_);
        }
        return Page;
    }

    std::optional<uint64_t> VolumeSearch::ExactCount(const std::atomic_bool* Cancel) const
    {
        if (cancelled(Cancel)) return std::nullopt;
        if (state_->exact_) return state_->rows_.size();
        return state_->count(Cancel);
    }

    std::future<void> VolumeSearch::CountAsync(std::shared_ptr<const std::atomic_bool> Cancel,
        std::function<void(std::optional<uint64_t>)> Notify) const
    {
        std::packaged_task<void()> Count([Weak = weak_from_this(), Cancel = std::move(Cancel), Notify = std::move(Notify)] {
            // 대기 중에 커서가 닫혀도 후보 배열과 매핑을 붙들어 두지 않는다.
            const auto Search = Weak.lock();
            Notify(Search ? Search->ExactCount(Cancel.get()) : std::nullopt);
        });
        auto Done = Count.get_future();
        countPool().start(std::move(Count));
        return Done;
    }

    struct VolumeStore::State
    {
        State(QString Folder, QString Key, VolumeOptions Options)
            : folder_(std::move(Folder)), key_(std::move(Key)), options_(Options),
            journal_(QDir(folder_).filePath(key_ + ".hccj")) {}

        ~State()
        {
            timer_.request_stop();
            tick_.notify_all();
        }

        QString basePath(uint64_t Generation) const
        {
            return QDir(folder_).filePath(key_ + "-c" + QString::number(Generation) + ".hcci");
        }

        QString scratchPrefix() const { return QDir(folder_).filePath(key_); }

        Reader openBase(uint64_t Generation, const std::shared_ptr<std::atomic_bool>& Retired) const
        {
            const auto Path = basePath(Generation);
            Reader Index(new ContentSegmentReader, [Path, Retired](ContentSegmentReader* Index) {
                delete Index;
                if (Retired->load(std::memory_order_relaxed)) QFile::remove(Path);
            });
            return Index->Open(Path) ? Index : Reader{};
        }

        Delta openDelta(const ContentJournalRecord& Record) const
        {
            if (!Record.run_) return {Record, openRecord(Record), {}};
            auto Retired = std::make_shared<std::atomic_bool>(false);
            const auto Path = journal_.RunPath(Record.run_->file_);
            Reader Index(new ContentSegmentReader, [Path, Retired](ContentSegmentReader* Index) {
                delete Index;
                if (Retired->load(std::memory_order_relaxed)) QFile::remove(Path);
            });
            if (!Index->Open(Path)) Index.reset();
            return {Record, std::move(Index), std::move(Retired)};
        }

        void removeOrphans() const
        {
            const QDir Root(folder_);
            const auto Prefix = key_ + "-c";
            QSet<uint64_t> Live;
            for (const auto& Item : deltas_)
                if (Item.record_.run_) Live.insert(Item.record_.run_->file_);
            for (const auto& Name : Root.entryList({Prefix + "*.hcci"}, QDir::Files | QDir::NoSymLinks)) {
                const auto Digits = QStringView(Name).mid(Prefix.size(), Name.size() - Prefix.size() - 5);
                if (Digits.isEmpty() || std::any_of(Digits.begin(), Digits.end(), [](QChar C) { return C < u'0' || C > u'9'; }))
                    continue;
                bool Ok = false;
                const auto Found = Digits.toULongLong(&Ok);
                if (Ok && Found != generation_ && !Live.contains(Found)) QFile::remove(Root.filePath(Name));
            }
            for (const auto& Name : Root.entryList({key_ + ".fold-base-??????", key_ + ".fold-delta-??????",
                key_ + ".fold-pos-??????", key_ + ".fold-catalog-??????", key_ + ".fold-docs-??????",
                key_ + ".fold-blocks-??????", key_ + ".hccj.swap-??????"}, QDir::Files | QDir::NoSymLinks | QDir::Hidden))
                QFile::remove(Root.filePath(Name));
        }

        // 수정 가능한 끝부분만 복사한다. 확정한 묶음은 이후 편집과 무관하게 유지한다.
        std::shared_ptr<Batch> snapshotBatch(bool Seal)
        {
            if (!preview_) {
                preview_ = std::make_shared<Batch>();
                if (Seal) preview_->input_ = std::move(pending_);
                else preview_->input_ = pending_;
                for (auto Id : pendingTombs_)
                    if (!catalog_.RefCount(Id)) append(preview_->tombs_, Id);
            }
            if (Seal) {
                sealed_.push_back(std::move(preview_));
                pending_ = {};
                pendingTombs_.clear();
                tick_.notify_all();
                return sealed_.back();
            }
            return preview_;
        }

        bool hasPending() const { return !sealed_.empty() || !pending_.Empty(); }

        Clock::time_point deadline() const
        {
            const auto Since = sealed_.empty() ? pending_.since_ : sealed_.front()->input_.since_;
            return Since + std::chrono::seconds(options_.commitSeconds_);
        }

        // 최초 구축과 검색이 없는 쓰기에는 원래의 큰 레코드를 쓴다. 최근 검색이 있었을
        // 때만 미리 정렬한다. 한도가 큰 설정에서도 한 커밋의 레코드 수는 제한한다.
        bool sliceReady() const
        {
            return !pending_.bodies_.empty() && sealed_.size() < 16
                && (pending_.rows_ >= 245000 || pending_.bytes_ >= 2 * 1024 * 1024);
        }

        bool appendBatch(ContentCursor Cursor)
        {
            while (base_ && deltas_.size() >= JournalRunLimit) {
                const auto Plan = planCompaction();
                if (!Plan) return false;
                VolumeStats Cost;
                Cost.nextCompactBytes_ = Plan->bytes_;
                if (ChooseContentFold(Cost, ReadFoldConditions(folder_)) != FoldAction::CompactJournal) return false;
                const auto Inputs = compactInputs(*Plan);
                QTemporaryFile Staged(scratchPrefix() + ".fold-delta-XXXXXX");
                if (!writeRun(Staged, scratchPrefix(), Inputs, nullptr)
                    || publishRun(*Plan, Inputs, Staged, nullptr) != FoldAction::CompactJournal) return false;
            }
            const auto& Item = sealed_.front();
            if (!Item->Render()) return false;
            auto Record = journal_.Append(RecordKind::Delta, generation_, Cursor, *Item->image_, observer_);
            if (!Record) return false;
            auto Index = openRecord(*Record);
            if (!Index) return false;
            deltas_.push_back({std::move(*Record), std::move(Index), {}});
            bufferedRows_ -= Item->input_.rows_;
            bufferedBytes_ -= Item->input_.bytes_;
            sealed_.pop_front();
            ++revision_;
            return true;
        }

        bool commit(ContentCursor Cursor)
        {
            if (!opened_) return false;
            const auto Previous = journal_.Cursor();
            if (Cursor.journalId_ == Previous.journalId_ && Cursor.usn_ < Previous.usn_) return false;
            if (!hasPending() && Cursor == Previous) return true;
            if (!pending_.Empty() || sealed_.empty()) snapshotBatch(true);
            // 앞 묶음까지만 내구화된 상태로 중단돼도 나머지 변경을 다시 읽도록,
            // 마지막 레코드에서만 요청한 USN으로 전진한다.
            while (!sealed_.empty())
                if (!appendBatch(sealed_.size() == 1 ? Cursor : Previous)) return false;
            return true;
        }

        std::vector<Reader> indices() const
        {
            std::vector<Reader> Result;
            if (base_) Result.push_back(base_);
            for (const auto& Item : deltas_) Result.push_back(Item.reader_);
            return Result;
        }

        void startPending()
        {
            if (!pending_.Empty()) return;
            pending_.since_ = Clock::now();
            tick_.notify_all();
        }

        void note(const CatalogFile& Row)
        {
            startPending();
            if (const auto Old = catalog_.File(Row.key_); Old && Old->content_ && Old->content_ != Row.content_)
                pendingTombs_.insert(Old->content_);
            if (!pending_.files_.contains(Row.key_)) {
                pending_.bytes_ += sizeof(CatalogFile);
                bufferedBytes_ += sizeof(CatalogFile);
            }
            preview_.reset();
            pending_.files_.insert(Row.key_, Row);
            catalog_.Apply(Row);
            ++revision_;
        }

        bool quota(uint64_t Rows, uint64_t Bytes)
        {
            return !hasPending() || (bufferedRows_ + Rows <= options_.updateRows_
                && bufferedBytes_ + Bytes <= options_.updateBytes_) || commit(journal_.Cursor());
        }

        bool commitIfFull()
        {
            if (bufferedRows_ >= options_.updateRows_ || bufferedBytes_ >= options_.updateBytes_)
                return commit(journal_.Cursor());
            if (options_.commitSeconds_ && sliceReady() && Clock::now() < prepareUntil_) snapshotBatch(true);
            return true;
        }

        std::unique_lock<std::mutex> lockBuildEdits()
        {
            std::unique_lock Lock(buildEdits_, std::defer_lock);
            if (!options_.commitSeconds_) Lock.lock();
            return Lock;
        }

        bool rewriteJournal()
        {
            std::vector<ContentJournalRecord> Records;
            Records.reserve(deltas_.size());
            for (const auto& Item : deltas_) Records.push_back(Item.record_);
            if (!journal_.Rewrite(Records)) return false;
            for (size_t I = 0; I < Records.size(); ++I) {
                deltas_[I].record_ = std::move(Records[I]);
                if (deltas_[I].record_.run_) continue;
                auto Index = openRecord(deltas_[I].record_);
                if (!Index) return false;
                deltas_[I].reader_ = std::move(Index);
            }
            return true;
        }

        std::optional<JournalCompaction> planCompaction() const
        {
            if (!base_) return std::nullopt;
            std::vector<JournalRunCost> Costs;
            Costs.reserve(deltas_.size());
            for (const auto& Item : deltas_) {
                const auto& Record = Item.record_;
                Costs.push_back(Record.run_ ? JournalRunCost{Record.run_->weight_, Record.run_->bytes_}
                    : JournalRunCost{Record.extent_, Record.extent_});
            }
            return ChooseJournalCompaction(Costs);
        }

        std::vector<Reader> compactInputs(JournalCompaction Plan) const
        {
            std::vector<Reader> Inputs;
            Inputs.reserve(Plan.count_);
            for (size_t I = Plan.first_; I < size_t(Plan.first_) + Plan.count_; ++I)
                Inputs.push_back(deltas_[I].reader_);
            return Inputs;
        }

        FoldAction publishRun(JournalCompaction Plan, std::span<const Reader> Inputs, QTemporaryFile& File,
            const std::atomic_bool* Cancel)
        {
            const auto Fingerprint = JournalRunFingerprint(File);
            if (!Fingerprint || journal_.Sequence() >= format::JournalRunFileBit - 1) return FoldAction::Failed;
            if (size_t(Plan.first_) + Plan.count_ > deltas_.size() || cancelled(Cancel)) return FoldAction::None;
            auto First = deltas_.begin() + Plan.first_;
            const auto End = First + Plan.count_;
            uint64_t Written = File.size();
            for (auto It = First; It != End; ++It) {
                if (It->reader_ != Inputs[It - First]) return FoldAction::None;
                if (const auto& Run = It->record_.run_) Written += std::min(Run->written_, UINT64_MAX - Written);
            }
            const auto Id = format::JournalRunFileBit | (journal_.Sequence() + 1);
            const auto Cursor = (End - 1)->record_.EndCursor();
            const format::JournalRun Run{Id, uint64_t(File.size()), Plan.weight_, Written, Cursor.journalId_, Cursor.usn_,
                Plan.first_, Plan.count_, *Fingerprint, 0};
            const auto Path = journal_.RunPath(Id);
            if (!File.rename(Path)) return FoldAction::Failed;
            File.setAutoRemove(false);
            auto RemoveUnpublished = qScopeGuard([&] { QFile::remove(Path); });
            const QByteArrayView Payload(reinterpret_cast<const char*>(&Run), sizeof(Run));
            auto Next = openDelta({{}, {}, {}, {}, Run});
            if (!Next.reader_) return FoldAction::Failed;
            if (observer_) observer_(CommitStage::RunWritten);
            if (cancelled(Cancel)) return FoldAction::None;
            // 실패가 flush 이후 발생했을 수도 있으므로 저널을 다시 열 때 게시 여부를 판정한다.
            RemoveUnpublished.dismiss();
            const auto Record = journal_.Append(RecordKind::Run, generation_, journal_.Cursor(), Payload, observer_);
            if (!Record) return FoldAction::Failed;
            Next.record_ = *Record;
            for (auto It = First; It != End; ++It) It->Retire();
            deltas_.insert(deltas_.erase(First, End), std::move(Next));
            ++revision_;
            return FoldAction::CompactJournal;
        }

        QString folder_, key_;
        VolumeOptions options_;
        ContentJournal journal_;
        ContentCatalog catalog_;
        Reader base_;
        std::shared_ptr<std::atomic_bool> retired_ = std::make_shared<std::atomic_bool>(false);
        std::vector<Delta> deltas_;
        Pending pending_;
        std::shared_ptr<Batch> preview_;
        std::deque<std::shared_ptr<Batch>> sealed_;
        uint64_t bufferedRows_ = 0, bufferedBytes_ = 0;
        Clock::time_point prepareUntil_{};
        QSet<ContentId> pendingTombs_;
        CommitObserver observer_;
        uint64_t generation_ = 0, revision_ = 0, baseBytes_ = 0, lastBaseFoldSeconds_ = 0;
        bool opened_ = false;
        bool catalogCheckpoint_ = false;
        bool foldDeferredForSpace_ = false;
        std::atomic_bool stopFold_ = false;
        std::mutex mutex_, foldMutex_, buildEdits_;
        std::condition_variable_any tick_;
        std::jthread timer_, foldTimer_;
    };

    VolumeStore::VolumeStore(QString DataFolder, QString VolumeKey, VolumeOptions Options)
        : state_(std::make_unique<State>(std::move(DataFolder), std::move(VolumeKey), Options)) {}

    VolumeStore::~VolumeStore()
    {
        state_->stopFold_.store(true);
        state_->timer_.request_stop();
        state_->foldTimer_.request_stop();
        state_->tick_.notify_all();
        if (state_->timer_.joinable()) state_->timer_.join();
        if (state_->foldTimer_.joinable()) state_->foldTimer_.join();
    }

    bool VolumeStore::Open()
    {
        auto& S = *state_;
        std::lock_guard Lock(S.mutex_);
        if (S.opened_) return true;
        if (!S.options_.updateRows_ || !S.options_.buildRows_ || !S.options_.updateBytes_
            || !S.key_.startsWith("vol-") || std::any_of(S.key_.begin(), S.key_.end(), [](QChar C) {
                return !C.isLetterOrNumber() && C != u'-' && C != u'{' && C != u'}';
            }) || !QDir().mkpath(S.folder_)) return false;
        ContentSegmentWriter::CleanupAbandoned(S.folder_);
        const auto Records = S.journal_.Open();
        if (!Records || Records->empty()) return false;
        auto First = Records->begin();
        for (auto It = First; It != Records->end(); ++It)
            if (It->header_.kind_ == RecordKind::SwitchBase) First = It;
        auto CatalogMarker = First;
        for (auto It = First + 1; It != Records->end(); ++It)
            if (It->header_.kind_ == RecordKind::SwitchCatalog) CatalogMarker = It;
        S.catalogCheckpoint_ = CatalogMarker != First;
        S.generation_ = CatalogMarker->header_.generation_;
        Reader CatalogBase;
        if (S.generation_) {
            CatalogBase = S.openBase(S.generation_, S.retired_);
            if (!CatalogBase) return false;
            const QFileInfo Published(S.basePath(S.generation_));
            S.baseBytes_ = Published.size();
            if (S.catalogCheckpoint_) {
                if (First->header_.generation_ || CatalogBase->DocumentCount() || CatalogBase->PostingRows()) return false;
            } else {
                S.base_ = CatalogBase;
                S.lastBaseFoldSeconds_ = baseFoldTime(Published);
            }
        }
        if (!S.catalog_.Open(CatalogBase, S.catalogCheckpoint_)) return false;
        S.deltas_.clear();
        for (const auto I : ActiveContentRecords(*Records)) {
            const auto It = Records->begin() + I;
            auto Item = S.openDelta(*It);
            if (!Item.reader_ || (It > CatalogMarker
                && !S.catalog_.Replay(Item.reader_->Section("files"), Item.reader_->Section("contents"))))
                return false;
            S.deltas_.push_back(std::move(Item));
        }
        S.removeOrphans();
        S.opened_ = true;
        if (S.options_.commitSeconds_) {
            S.timer_ = std::jthread([&S](std::stop_token Stop) {
                std::unique_lock Lock(S.mutex_);
                while (!Stop.stop_requested()) {
                    S.tick_.wait(Lock, Stop, [&] { return S.hasPending(); });
                    if (Stop.stop_requested()) break;
                    const auto Due = S.deadline();
                    if (Clock::now() >= Due) {
                        if (S.sealed_.empty()) S.snapshotBatch(true);
                        // 기한까지 들어온 묶음만 처리한다. 정렬 중 새 편집과 동시에 실행하거나
                        // 다른 커밋이 앞서 끝난 경우에는 같은 묶음을 두 번 기록하지 않는다.
                        const auto Next = S.sealed_.front();
                        Lock.unlock();
                        const bool Ready = Next->Render();
                        Lock.lock();
                        if (Stop.stop_requested() || S.sealed_.empty() || S.sealed_.front() != Next) continue;
                        if (!Ready || !S.appendBatch(S.journal_.Cursor()))
                            S.tick_.wait_for(Lock, Stop, std::chrono::seconds(1), [] { return false; });
                        continue;
                    }
                    const auto Unprepared = [&] {
                        return std::find_if(S.sealed_.begin(), S.sealed_.end(), [](const auto& Item) { return !Item->scheduled_; });
                    };
                    const auto It = Unprepared();
                    if (It != S.sealed_.end()) {
                        const auto Next = *It;
                        Next->scheduled_ = true;
                        Lock.unlock();
                        Next->Render();
                        Lock.lock();
                        continue;
                    }
                    S.tick_.wait_until(Lock, Stop, Due, [&] {
                        return !S.hasPending() || S.deadline() != Due || Unprepared() != S.sealed_.end();
                    });
                }
            });
            S.foldTimer_ = std::jthread([this, &S](std::stop_token Stop) {
                std::unique_lock Lock(S.mutex_);
                while (!Stop.stop_requested()) {
                    S.tick_.wait_for(Lock, Stop, std::chrono::seconds(5), [] { return false; });
                    if (Stop.stop_requested()) continue;
                    const auto Readers = S.indices();
                    const bool HasJournalData = S.journal_.Bytes() > format::RecordAlignment;
                    // 기본 파일을 쓰는 동안에도 별도의 커밋 타이머는 계속 실행한다.
                    Lock.unlock();
                    for (const auto& Reader : Readers) Reader->ReleaseIdleCache();
                    // 유휴·전원·공간이 모두 충분하다고 가정해도 후보가 없으면 OS 조회를 생략한다.
                    if (HasJournalData && ChooseContentFold(Stats(), {UINT64_MAX, UINT32_MAX, true,
                        uint64_t(QDateTime::currentSecsSinceEpoch())}) != FoldAction::None)
                        FoldIfNeeded(ReadFoldConditions(S.folder_), &S.stopFold_);
                    Lock.lock();
                }
            });
        }
        return true;
    }

    bool VolumeStore::HasContent(const ContentKey& Key) const
    {
        auto& S = *state_;
        std::lock_guard Lock(S.mutex_);
        return S.opened_ && S.catalog_.Find(Key).has_value();
    }

    std::optional<VolumeFile> VolumeStore::File(FileKey Key) const
    {
        auto& S = *state_;
        std::lock_guard Lock(S.mutex_);
        if (!S.opened_) return std::nullopt;
        const auto Row = S.catalog_.File(Key);
        if (!Row) return std::nullopt;
        VolumeFile Result{Row->meta_, std::nullopt, Row->status_};
        if (Row->content_) {
            const auto Content = S.catalog_.Content(Row->content_);
            if (!Content) return std::nullopt;
            Result.content_ = Content->key_;
        }
        return Result;
    }

    bool VolumeStore::ensureBuildCatalogRoom()
    {
        auto& S = *state_;
        if (S.options_.commitSeconds_) return true;
        {
            std::lock_guard Lock(S.mutex_);
            if (!S.opened_) return false;
            const auto Budget = std::min<uint64_t>(S.options_.updateBytes_, 70'000'000);
            if (S.catalog_.OverlayBytes() < Budget) return true;
        }
        // 구축 중 편집을 잠시 멈춰 큰 오버레이가 쌓이기 전에 세대를 매핑 파일로 옮긴다.
        return rebuildBase(nullptr, true);
    }

    bool VolumeStore::Upsert(FileKey File, FileMeta Meta, const ContentKey& Key, std::optional<QString> NormalizedBody, DocStatus Status)
    {
        auto& S = *state_;
        std::optional<PreparedContent> Prepared;
        for (;;) {
            auto Edits = S.lockBuildEdits();
            if (!ensureBuildCatalogRoom()) return false;
            std::unique_lock Lock(S.mutex_);
            if (!S.opened_ || Status.state_ >= DocState::Removed || Status.reserved_) return false;
            ContentId Id = NoContent;
            bool Added = false;
            if (Status.state_ != DocState::Excluded) {
                if (const auto Existing = S.catalog_.Find(Key)) {
                    Id = Existing->id_;
                    Status = Existing->status_;
                } else {
                    if (Status.Searchable() && !Prepared) {
                        if (!NormalizedBody) return false;
                        Lock.unlock();
                        if (Edits.owns_lock()) Edits.unlock();
                        Prepared = PrepareContent(*NormalizedBody);
                        if (!Prepared) return false;
                        // 그동안 같은 해시가 들어올 수 있으므로 저장 직전에 다시 찾는다.
                        continue;
                    }
                    const auto BodyBytes = Prepared ? uint64_t(Prepared->body_.capacity()) + uint64_t(Prepared->terms_.capacity())
                        + sizeof(PreparedBody) : 0;
                    const auto PostingRows = Prepared ? Prepared->rows_ : 0;
                    const auto Bytes = BodyBytes + sizeof(CatalogContent) + sizeof(CatalogFile);
                    if (!S.quota(PostingRows, Bytes)) return false;
                    Id = S.catalog_.NextId();
                    const CatalogContent Item{Key, 0, Id, 0, Status, 0};
                    if (!S.catalog_.Add(Item)) return false;
                    Added = true;
                    S.startPending();
                    S.bufferedRows_ += PostingRows;
                    S.bufferedBytes_ += Bytes - sizeof(CatalogFile);
                    S.pending_.contents_.push_back(Item);
                    S.pending_.rows_ += PostingRows;
                    S.pending_.bytes_ += Bytes - sizeof(CatalogFile);
                    if (Prepared) S.pending_.bodies_.push_back({Id, std::move(*Prepared)});
                }
            }
            const CatalogFile Row{File, Meta, Id, Status};
            if (S.catalog_.File(File) == Row) return true;
            if (!Added && !S.quota(0, sizeof(CatalogFile))) return false;
            S.note(Row);
            return S.commitIfFull();
        }
    }

    bool VolumeStore::UpsertProps(FileKey File, FileMeta Meta, QByteArray Bytes)
    {
        auto& S = *state_;
        if (!S.options_.props_ || Bytes.isEmpty() || Bytes.size() > props::MaxRecord) return false;
        const auto Record = props::Decode(Bytes);
        if (!Record || Record->file_.fileId_ != QByteArrayView(reinterpret_cast<const char*>(&File), sizeof(File)) ||
            quint64(Record->file_.rev_.size_) != Meta.size_ || quint64(Record->file_.rev_.mtime_) != Meta.modified_) return false;
        const auto Edits = S.lockBuildEdits();
        if (!ensureBuildCatalogRoom()) return false;
        std::lock_guard Lock(S.mutex_);
        const auto Size = uint64_t(Bytes.size()) + sizeof(props::Entry);
        if (!S.opened_ || !S.quota(0, Size + sizeof(CatalogFile))) return false;
        // Excluded는 본문 문서와 토큰이 없다는 뜻이다. 태그는 파일별로만 묶는다.
        S.note({File, Meta, NoContent, {DocState::Excluded}});
        S.pending_.props_.insert(File, std::move(Bytes));
        S.bufferedBytes_ += Size;
        S.pending_.bytes_ += Size;
        return S.commitIfFull();
    }

    std::optional<QString> VolumeStore::ReadBody(FileKey File, uint64_t Size, uint64_t Modified, const std::atomic_bool& Cancel) const
    {
        auto& S = *state_;
        std::vector<Reader> Indices;
        std::vector<std::shared_ptr<Batch>> Batches;
        CatalogFile Row;
        {
            std::lock_guard Lock(S.mutex_);
            if (Cancel || !S.opened_ || S.options_.props_) return {};
            const auto Current = S.catalog_.File(File);
            if (!Current || !Current->status_.Searchable() || !Current->content_
                || Current->meta_.size_ != Size || Current->meta_.modified_ != Modified) return {};
            Row = *Current;
            Indices = S.indices();
            Batches.assign(S.sealed_.begin(), S.sealed_.end());
            if (!S.pending_.bodies_.empty()) Batches.push_back(S.snapshotBatch(false));
        }
        // Upsert는 NextId 순서로 기록하고 병합은 이 순서를 보존한다. 문서 번호는 세그먼트마다 새로 센다.
        const auto Read = [&](const Reader& Index) -> std::optional<QString> {
            DocumentId Lo = 0, Hi = Index->DocumentCount();
            while (Lo < Hi && !Cancel) {
                const auto Mid = Lo + (Hi - Lo) / 2;
                const auto Id = Index->ContentOf(Mid);
                if (!Id) return {};
                if (*Id == Row.content_) return Index->ReadBody(Mid);
                if (*Id < Row.content_) Lo = Mid + 1;
                else Hi = Mid;
            }
            return {};
        };
        std::optional<QString> Body;
        for (const auto& Index : Indices) {
            if (Cancel) return {};
            if ((Body = Read(Index))) break;
        }
        if (!Body) for (const auto& Item : Batches) {
            if (Cancel || !Item->Render()) return {};
            if ((Body = Read(Item->reader_))) break;
        }
        std::lock_guard Lock(S.mutex_);
        if (Cancel || !S.opened_ || S.catalog_.File(File) != Row) return {};
        return Body;
    }

    std::optional<QByteArray> VolumeStore::CommittedProps(FileKey File) const
    {
        auto& S = *state_;
        std::lock_guard Lock(S.mutex_);
        if (!S.opened_ || !S.options_.props_ || !S.catalog_.File(File) || S.hasPending()) return {};
        const auto Indices = S.indices();
        for (auto It = Indices.rbegin(); It != Indices.rend(); ++It) {
            const auto Data = props::Lookup((*It)->Section("props"), File);
            if (!Data) continue;
            const auto Item = props::Decode(*Data);
            if (!Item || Item->file_.fileId_ != QByteArrayView(reinterpret_cast<const char*>(&File), sizeof(File))) return {};
            return Data;
        }
        return {};
    }

    bool VolumeStore::Remove(FileKey File)
    {
        auto& S = *state_;
        const auto Edits = S.lockBuildEdits();
        if (!ensureBuildCatalogRoom()) return false;
        std::lock_guard Lock(S.mutex_);
        if (!S.opened_) return false;
        if (!S.catalog_.File(File)) return true;
        if (!S.quota(0, sizeof(CatalogFile))) return false;
        S.note({File, {}, NoContent, {DocState::Removed}});
        if (S.options_.props_) S.pending_.props_.insert(File, QByteArray{});
        return S.commitIfFull();
    }

    bool VolumeStore::Relocate(FileKey File, FileMeta Meta)
    {
        auto& S = *state_;
        const auto Edits = S.lockBuildEdits();
        if (!ensureBuildCatalogRoom()) return false;
        std::lock_guard Lock(S.mutex_);
        if (!S.opened_) return false;
        auto From = S.catalog_.File(File);
        if (!From) return false;
        if (From->meta_ == Meta) return true;
        if (!S.quota(0, sizeof(CatalogFile))) return false;
        From->meta_ = Meta;
        S.note(*From);
        return S.commitIfFull();
    }

    bool VolumeStore::Commit(std::optional<ContentCursor> Cursor)
    {
        auto& S = *state_;
        const auto Edits = S.lockBuildEdits();
        std::unique_lock Lock(S.mutex_);
        if (S.options_.commitSeconds_ && S.hasPending()) {
            if (!S.pending_.Empty()) S.snapshotBatch(true);
            const auto Batches = S.sealed_;
            Lock.unlock();
            for (const auto& Item : Batches)
                if (!Item->Render()) return false;
            Lock.lock();
            // 준비 중 도착한 편집은 다음 커밋 몫이다. 타이머가 이미 기록한 묶음은 건너뛴다.
            const auto Previous = S.journal_.Cursor();
            if (Cursor && Cursor->journalId_ == Previous.journalId_ && Cursor->usn_ < Previous.usn_) return false;
            for (const auto& Item : Batches) {
                if (S.sealed_.empty() || S.sealed_.front() != Item) continue;
                if (!S.appendBatch(Item == Batches.back() ? Cursor.value_or(Previous) : Previous)) return false;
            }
            if (!Cursor || S.journal_.Cursor() == *Cursor) return true;
        }
        return S.commit(Cursor.value_or(S.journal_.Cursor()));
    }

    ContentCursor VolumeStore::Cursor() const
    {
        auto& S = *state_;
        std::lock_guard Lock(S.mutex_);
        return S.journal_.Cursor();
    }

    VolumeStats VolumeStore::Stats() const
    {
        auto& S = *state_;
        std::lock_guard Lock(S.mutex_);
        VolumeStats Result{S.catalog_.Stats(), S.generation_, S.baseBytes_, S.journal_.Bytes(),
            S.base_ ? S.base_->PostingRows() : 0, S.bufferedRows_, 0, uint32_t(S.deltas_.size()), S.foldDeferredForSpace_,
            S.lastBaseFoldSeconds_};
        Result.liveJournalBytes_ = format::RecordAlignment;
        for (const auto& Item : S.deltas_) {
            Result.deltaPostings_ += Item.reader_->PostingRows();
            Result.liveJournalBytes_ += Item.record_.extent_;
            if (const auto& Run = Item.record_.run_) {
                Result.runBytes_ += Run->bytes_;
                Result.compactBytesWritten_ += std::min(Run->written_, UINT64_MAX - Result.compactBytesWritten_);
            }
        }
        Result.activeRecordBytes_ = Result.liveJournalBytes_ - format::RecordAlignment + Result.runBytes_;
        Result.journalBytes_ += Result.runBytes_;
        if (const auto Plan = S.planCompaction()) Result.nextCompactBytes_ = Plan->bytes_;
        return Result;
    }

    std::optional<std::vector<ReconcileChange>> VolumeStore::Reconcile(const NameSnapshot& Snapshot) const
    {
        auto& S = *state_;
        ContentCatalog Catalog;
        {
            std::lock_guard Lock(S.mutex_);
            if (!S.opened_) return std::nullopt;
            Catalog = S.catalog_;
        }
        return Catalog.Reconcile(Snapshot);
    }

    std::shared_ptr<VolumeSearch> VolumeStore::Search(QStringView Query, const ContentFilter& Filter, const ContentOrder& Order,
        const std::atomic_bool* Cancel, ContentBoundary Boundary, const ContentRanks& Ranks) const
    {
        auto& S = *state_;
        auto Search = std::make_unique<VolumeSearch::State>();
        Search->plan_ = PlanQuery(Query, Boundary);
        ContentCatalog Catalog;
        std::vector<std::shared_ptr<Batch>> Batches;
        {
            std::lock_guard Lock(S.mutex_);
            if (!S.opened_ || cancelled(Cancel)) return {};
            S.prepareUntil_ = Clock::now() + std::chrono::seconds(30);
            if (S.sliceReady()) S.snapshotBatch(true);
            Search->indices_ = S.indices();
            Batches.assign(S.sealed_.begin(), S.sealed_.end());
            if (!S.pending_.bodies_.empty()) Batches.push_back(S.snapshotBatch(false));
            Catalog = S.catalog_;
        }
        for (const auto& Item : Batches) {
            if (cancelled(Cancel) || !Item->Render()) return {};
            Search->indices_.push_back(Item->reader_);
        }
        size_t FirstSegmentRows = 0;
        for (size_t I = 0; I < Search->indices_.size(); ++I) {
            const auto& Index = Search->indices_[I];
            const auto Hits = FindCandidates(*Index, Search->plan_, Cancel);
            if (!Hits) return {};
            const auto Start = Search->rows_.size();
            VolumeSearch::State::Row Row{{}, NoContent, 0, uint32_t(I), Hits->exact_};
            const auto Append = [&](FileKey Key) {
                Row.file_ = Key;
                Search->rows_.push_back(Row);
                return true;
            };
            std::function<bool(const CatalogFile&)> Accept;
            if (Filter) Accept = [&](const CatalogFile& File) {
                return !File.status_.Searchable() || !Filter(File) || Append(File.key_);
            };
            for (auto Doc : Hits->documents_) {
                if (cancelled(Cancel)) return {};
                const auto Content = Index->ContentOf(Doc);
                if (!Content) return {};
                Row.content_ = *Content;
                Row.document_ = Doc;
                if (Accept) {
                    if (!Catalog.VisitRefs(*Content, Accept)) return {};
                    continue;
                }
                const auto Keys = Catalog.RefKeys(*Content);
                if (!Keys) return {};
                for (auto Key : Keys->base_)
                    if (!Keys->edited_ || !Catalog.RefChanged(Key)) Append(Key);
                for (auto Key = Keys->overlayFirst_; Key != Keys->overlayEnd_; ++Key) Append(*Key);
            }
            if (Search->rows_.size() != Start) Search->exact_ &= Hits->exact_;
            if (I == 0) FirstSegmentRows = Search->rows_.size();
        }
        if (Ranks) {
            if (!Search->rankRows(Ranks, Cancel)) return {};
        } else if (Order) {
            std::sort(Search->rows_.begin(), Search->rows_.end(), [&](const auto& A, const auto& B) { return Order(A.file_, B.file_); });
        } else {
            const auto Less = [](const auto& A, const auto& B) { return A.file_ < B.file_; };
            const auto Begin = Search->rows_.begin(), End = Search->rows_.end();
            const auto Middle = Begin + FirstSegmentRows;
            // 기본과 델타의 키 순서를 각각 정렬한 뒤 선형으로 병합한다.
            std::sort(Begin, Middle, Less);
            std::sort(Middle, End, Less);
            if (Begin != Middle && Middle != End && Less(*Middle, *(Middle - 1)))
                std::inplace_merge(Begin, Middle, End, Less);
        }
        return std::shared_ptr<VolumeSearch>(new VolumeSearch(std::move(Search)));
    }

    bool VolumeStore::RebuildBase(const std::atomic_bool* Cancel)
    {
        const auto Edits = state_->lockBuildEdits();
        return rebuildBase(Cancel, false);
    }

    bool VolumeStore::rebuildBase(const std::atomic_bool* Cancel, bool BuildCheckpoint)
    {
        auto& S = *state_;
        std::unique_lock Fold(S.foldMutex_, std::defer_lock);
        if (BuildCheckpoint) Fold.lock();
        else if (!Fold.try_lock()) return false;
        ContentCatalog Catalog;
        std::vector<Reader> Indices;
        uint64_t Generation, Revision;
        bool CatalogOnly;
        {
            std::lock_guard Lock(S.mutex_);
        if (!S.opened_ || cancelled(Cancel) || S.generation_ >= format::JournalRunFileBit - 1 || !S.commit(S.journal_.Cursor())) return false;
            Catalog = S.catalog_;
            CatalogOnly = BuildCheckpoint && !S.base_ && !S.options_.props_;
            if (!CatalogOnly) Indices = S.indices();
            Generation = S.generation_ + 1;
            Revision = S.revision_;
        }
        const auto NewPath = S.basePath(Generation);
        QTemporaryFile Staged(S.scratchPrefix() + ".fold-base-XXXXXX");
        if (!Staged.open()) return false;
        const bool Written = CatalogOnly
            ? ContentSegmentWriter(1).WriteImage(Staged, format::SectionAlignment, Catalog.CheckpointSections(Cancel))
            : writeBase(Staged, S.scratchPrefix(), Catalog, Indices, Cancel);
        if (!Written || !flushFile(Staged) || !VerifySegmentImage(Staged, format::SectionAlignment) || cancelled(Cancel))
            return false;
        // 게시 세대의 수정 시각을 볼륨 메타데이터로 사용해 저널 축소와 재시작 때도 간격을 지킨다.
        Staged.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
        if (!Staged.rename(NewPath)) return false;
        Staged.setAutoRemove(false);
        auto RemoveUnpublished = qScopeGuard([&] { QFile::remove(NewPath); });
        const auto Retired = std::make_shared<std::atomic_bool>(false);
        auto NewBase = S.openBase(Generation, Retired);
        ContentCatalog NewCatalog;
        if (!NewBase || !NewCatalog.Open(NewBase, CatalogOnly)) return false;
        Indices.clear();
        std::lock_guard Lock(S.mutex_);
        if (Revision != S.revision_ || cancelled(Cancel)) {
            Retired->store(true);
            return false;
        }
        if (S.observer_) S.observer_(CommitStage::BaseWritten);
        if (cancelled(Cancel)) return false;
        RemoveUnpublished.dismiss();
        const auto Kind = CatalogOnly ? RecordKind::SwitchCatalog : RecordKind::SwitchBase;
        if (!S.journal_.Append(Kind, Generation, S.journal_.Cursor())) return false;
        S.retired_->store(true);
        S.retired_ = Retired;
        S.catalog_ = std::move(NewCatalog);
        S.generation_ = Generation;
        S.catalogCheckpoint_ = CatalogOnly;
        const QFileInfo Published(NewPath);
        S.baseBytes_ = Published.size();
        ++S.revision_;
        if (CatalogOnly) return true;
        S.base_ = std::move(NewBase);
        S.lastBaseFoldSeconds_ = baseFoldTime(Published);
        for (const auto& Item : S.deltas_) Item.Retire();
        S.deltas_.clear();
        // 교체 기록 자체가 커밋 지점이다. 오래 열린 읽기가 있으면 재작성은 나중에 재시도할 수 있다.
        S.rewriteJournal();
        return true;
    }

    FoldAction VolumeStore::FoldIfNeeded(FoldConditions Conditions, const std::atomic_bool* Cancel)
    {
        auto& S = *state_;
        if (cancelled(Cancel)) return FoldAction::None;
        auto FoldCost = Stats();
        // props에는 포스팅이 없다. 기본/델타 크기로 같은 병합 정책을 적용한다.
        if (S.options_.props_) {
            FoldCost.basePostings_ = std::max<uint64_t>(FoldCost.baseBytes_, format::DeltaByteLimit);
            FoldCost.deltaPostings_ = FoldCost.activeRecordBytes_;
        }
        auto Action = ChooseContentFold(FoldCost, Conditions);
        {
            std::lock_guard Lock(S.mutex_);
            // 구축 체크포인트 앞의 저널 레코드는 여전히 본문과 포스팅을 보유한다.
            if (S.catalogCheckpoint_) return FoldAction::None;
            S.foldDeferredForSpace_ = Action == FoldAction::DeferredSpace;
        }
        if (Action == FoldAction::None || Action == FoldAction::DeferredSpace) return Action;
        const bool Background = SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        const auto Restore = qScopeGuard([&] {
            if (Background) SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
        });
        if (Action == FoldAction::MergeBase) {
            if (RebuildBase(Cancel)) return Action;
            return cancelled(Cancel) ? FoldAction::None : FoldAction::Failed;
        }
        std::unique_lock Fold(S.foldMutex_, std::try_to_lock);
        if (!Fold.owns_lock()) return FoldAction::None;
        if (Action == FoldAction::RewriteJournal) {
            std::lock_guard Lock(S.mutex_);
            if (S.catalogCheckpoint_) return FoldAction::None;
            VolumeStats Cost;
            Cost.journalBytes_ = S.journal_.Bytes();
            Cost.liveJournalBytes_ = format::RecordAlignment;
            for (const auto& Item : S.deltas_) Cost.liveJournalBytes_ += Item.record_.extent_;
            const auto Current = ChooseContentFold(Cost, Conditions);
            if (Current != Action) {
                S.foldDeferredForSpace_ = Current == FoldAction::DeferredSpace;
                return Current;
            }
            return S.rewriteJournal() ? Action : FoldAction::Failed;
        }

        std::vector<Reader> Deltas;
        std::optional<JournalCompaction> Plan;
        {
            std::lock_guard Lock(S.mutex_);
            if (!S.opened_ || S.catalogCheckpoint_) return FoldAction::None;
            Plan = S.planCompaction();
            if (!Plan) return FoldAction::None;
            VolumeStats Cost;
            Cost.nextCompactBytes_ = Plan->bytes_;
            if (ChooseContentFold(Cost, Conditions) == FoldAction::DeferredSpace) {
                S.foldDeferredForSpace_ = true;
                return FoldAction::DeferredSpace;
            }
            Deltas = S.compactInputs(*Plan);
        }
        QTemporaryFile Staged(S.scratchPrefix() + ".fold-delta-XXXXXX");
        if (!writeRun(Staged, S.scratchPrefix(), Deltas, Cancel))
            return cancelled(Cancel) ? FoldAction::None : FoldAction::Failed;
        std::lock_guard Lock(S.mutex_);
        return S.publishRun(*Plan, Deltas, Staged, Cancel);
    }

    void VolumeStore::SetCommitObserver(CommitObserver Observer)
    {
        auto& S = *state_;
        std::lock_guard Lock(S.mutex_);
        S.observer_ = std::move(Observer);
    }
}
