#include "stdafx.h"
#include "contentIndex.hpp"
#include "localFile.hpp"

/// 모듈
#include "contentSniff.hpp"
#include "extract.hpp"
#include "extractWorker.hpp"
#include "tagRangeSource.hpp"
#include "mediaCandidates.hpp"
#include "propsStore.hpp"
#include "textNormalize.hpp"
#include "volumeStore.hpp"
#include "query/nameOrder.hpp"
#ifdef HC_CONTENT_SHADOW
#include "contentShadow.hpp"
#endif
#ifdef HC_CONTENT_TEST_HOOKS
#include "contentTestHooks.hpp"
#endif

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Indexer.hpp"
#include "UniqueLibs/document/documentTextCodec.hpp"

/// 공통 라이브러리
#include "commonLibs/win/cngSha256.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStringTokenizer>
#include <algorithm>
#include <bit>
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <shared_mutex>
#include <thread>

namespace hc::index
{
    using namespace content;

    namespace
    {

        // 디바운스는 파일(키) 단위다. v1·v2 첫판은 볼륨 전체의 후행 500 ms였는데, 같은 볼륨에 500 ms보다 짧은 간격으로
        // 변경이 이어지면(로그 덧붙이기) 대기열이 FlushCount에 닿을 때까지 아무것도 처리하지 않았다(굶주림).
        // - 닫힌 변경(마지막 USN 기록이 닫힘)·내용이 아닌 변경(이름·특성)·삭제: CloseGather만 모은 뒤 처리한다.
        // - 닫힘 없는 내용 변경(아직 쓰는 중): 닫힘이 오거나 그 파일이 DebounceTime 동안 조용해질 때까지 기다린다.
        // - 방금(DebounceTime 안에) 처리한 파일이 또 바뀌면 처리 시각 + DebounceTime까지 미룬다(계속 쓰이는 파일을 쉬지 않고 다시 읽지 않게).
        // - 어떤 경우든 처음 대기열에 들어온 뒤 MaxPendingTime이 지나면 처리한다(계속 쓰이는 파일도 이 간격으로는 반영).
        constexpr auto DebounceTime = std::chrono::milliseconds(500);
        constexpr auto CloseGather = std::chrono::milliseconds(30);
        constexpr auto MaxPendingTime = std::chrono::milliseconds(2000);
        // 대기 키·경로가 이만큼 쌓이면 디바운스와 관계없이 그 볼륨의 대기열을 모두 처리한다.
        constexpr qsizetype FlushCount = 10000;
        // 키 대기열이 이만큼 쌓이면 개별 처리 대신 그 볼륨을 이름 색인과 맞춘다(Reconcile).
        constexpr qsizetype QueueLimit = 1'000'000;
        // 설계의 포스팅당 메모리(17.5 B, v1 연구 실측 100만당 16.6 MB + 여유)로 바이트 상한을 유도한다.
        // 엔진 델타는 실제로 토큰 위치·본문까지 들고 있어 포스팅 상한보다 이 바이트 상한이 먼저 걸린다(엔진 1차 최적화 후보).
        constexpr double BytesPerPosting = 17.5;
        // 추출기 판(ContentKey.version_). 추출·디코딩·정규화 규칙이 바뀌면 올려서 같은 바이트도 다시 색인하게 한다.
        constexpr uint32_t ExtractorVersion = 1;
        constexpr uint32_t TextExtractor = 0x100, HtmlTextExtractor = 0x101;
        constexpr auto StateFile = "content-state.json";

        bool WithinFolder(QStringView Path, QStringView Folder)
        {
            return !Folder.isEmpty() && Path.startsWith(Folder, Qt::CaseInsensitive)
                && (Path.size() == Folder.size() || Folder.endsWith(u'/') || Path[Folder.size()] == u'/');
        }

        bool Stopped(const std::atomic_bool& Flag) { return Flag.load(std::memory_order_relaxed); }

        // 파일을 내용 접근 없이(특성 읽기 권한만) 열어 파일 키를 얻는다. 내용을 읽지 않으므로 실시간 검사도 일으키지 않는다.
        std::optional<FileKey> FileIdOf(const QString& Path)
        {
            const auto Native = QDir::toNativeSeparators(Path).toStdWString();
            const auto Handle = CreateFileW(Native.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (Handle == INVALID_HANDLE_VALUE) return std::nullopt;
            const auto Close = qScopeGuard([&] { CloseHandle(Handle); });
            struct FileId { quint64 serial_; FileKey id_; } Info{};
            if (!GetFileInformationByHandleEx(Handle, static_cast<FILE_INFO_BY_HANDLE_CLASS>(18), &Info, sizeof(Info))) return std::nullopt;
            return Info.id_;
        }

        std::optional<SearchRow> RowOf(const QString& Path)
        {
            // 이름 스냅샷·발췌 권한 검사와 같은 FILETIME 정밀도를 유지한다.
            const auto Native = QDir::toNativeSeparators(Path).toStdWString();
            WIN32_FILE_ATTRIBUTE_DATA Info{};
            if (!GetFileAttributesExW(Native.c_str(), GetFileExInfoStandard, &Info)) return std::nullopt;
            const auto Size = quint64(Info.nFileSizeHigh) << 32 | Info.nFileSizeLow;
            const auto Modified = quint64(Info.ftLastWriteTime.dwHighDateTime) << 32 | Info.ftLastWriteTime.dwLowDateTime;
            return SearchRow{QDir::cleanPath(QFileInfo(Path).absoluteFilePath()), Size, Modified, Info.dwFileAttributes};
        }

        bool HtmlSuffix(QStringView Suffix)
        {
            // HTML 태그 제거(content.stripHtml)는 HTML 계열 텍스트에만 쓴다. 코드(<vector> 등)의 꺾쇠까지 지우지 않도록.
            static constexpr QStringView Html[]{u"html", u"htm", u"xhtml", u"xht", u"shtml", u"hta"};
            return std::any_of(std::begin(Html), std::end(Html), [&](QStringView Item) { return Suffix.compare(Item, Qt::CaseInsensitive) == 0; });
        }

        QStringView Suffix(QStringView Path)
        {
            const auto Slash = Path.lastIndexOf(u'/'), Dot = Path.lastIndexOf(u'.');
            return Dot > Slash ? Path.sliced(Dot + 1) : QStringView{};
        }

        // 폴더 순회 볼륨(이름 색인이 없거나 시험)의 이름 스냅샷. 바꿀 때는 복사본을 고쳐 새로 내보낸다(검색 커서가 옛것을 붙잡는다).
        class WalkNames final : public ContentNames
        {
        public:
            std::optional<SearchRow> Row(FileKey Key) const override
            {
                const auto It = rows_.constFind(Key);
                return It == rows_.cend() ? std::nullopt : std::optional(*It);
            }
            bool Visit(const std::function<bool(FileKey, const SearchRow&)>& Visit, const std::atomic_bool& Stop) const override
            {
                std::vector<std::pair<const SearchRow*, FileKey>> Ordered;
                Ordered.reserve(size_t(rows_.size()));
                for (auto It = rows_.cbegin(); It != rows_.cend(); ++It) Ordered.push_back({&It.value(), It.key()});
                std::sort(Ordered.begin(), Ordered.end(), [](const auto& A, const auto& B) {
                    return order::Less(*A.first, *B.first, SortColumn::Path);
                });
                for (const auto& [Row, Key] : Ordered) if (Stopped(Stop) || !Visit(Key, *Row)) return false;
                return true;
            }
            quint64 Count() const override { return quint64(rows_.size()); }
            void Put(FileKey Key, SearchRow Row)
            {
                if (const auto Old = rows_.constFind(Key); Old != rows_.cend()) byPath_.remove(Old->path_.toCaseFolded());
                byPath_.insert(Row.path_.toCaseFolded(), Key);
                rows_.insert(Key, std::move(Row));
            }
            void Drop(FileKey Key)
            {
                if (const auto Old = rows_.constFind(Key); Old != rows_.cend()) byPath_.remove(Old->path_.toCaseFolded());
                rows_.remove(Key);
            }
            std::optional<FileKey> KeyOf(const QString& Path) const
            {
                const auto It = byPath_.constFind(QDir::cleanPath(Path).toCaseFolded());
                return It == byPath_.cend() ? std::nullopt : std::optional(*It);
            }
        private:
            QHash<FileKey, SearchRow> rows_;
            QHash<QString, FileKey> byPath_;
        };

        using Clock = std::chrono::steady_clock;

        // 대기 중인 파일 키 하나(위 디바운스 규칙).
        struct PendingKey
        {
            bool data_ = false;                                 // 내용 변경이 한 번이라도 있었다
            bool closed_ = false;                               // 마지막 알림이 닫힘 뒤였다(쓰기가 끝났다)
            Clock::time_point first_, last_;                    // 대기열에 처음 들어온 시각, 마지막 알림 시각
        };

        struct Volume
        {
            QString guid_, key_;
            QStringList roots_;
            QString nameRoot_;                                  // 이름 색인 루트. 비면 폴더를 직접 훑는다.
            std::shared_ptr<const ContentNames> names_;         // 최신 이름 스냅샷(State::mutex_)
            std::shared_ptr<VolumeStore> store_;                // 검색은 storeMutex_ 공유, 교체는 단독
            mutable std::shared_mutex storeMutex_;
            std::atomic_bool capped_ = false;
            quint64 cap_ = 0;
            std::chrono::milliseconds slice_{};
            bool searchable_ = false; // State::mutex_ 아래에서 성공한 구축 또는 대조 결과만 게시한다.
            bool built_ = false, reconcile_ = true, broken_ = false;   // broken_: 쓰기 실패 뒤 다음 갱신 요청까지 쉰다
            QSet<FileKey> subtrees_;
            bool applyingSubtrees_ = false;
            std::shared_ptr<const ContentNames> beforeSubtrees_;
            QHash<FileKey, PendingKey> keys_;                   // 대기 중인 파일 키
            QHash<FileKey, Clock::time_point> recent_;          // DebounceTime 안에 처리한 키와 그 시각
            QStringList paths_;                                 // 대기 중인 경로(폴더 순회 볼륨, 닫힘 정보 없음 → 볼륨 단위 디바운스 + 상한)
            Clock::time_point touched_{}, pathsSince_{};        // 경로가 마지막으로 / 처음 들어온 시각
            bool Walks() const { return nameRoot_.isEmpty(); }

            Clock::time_point Due(FileKey Key, const PendingKey& Item) const
            {
                if (!Item.data_) return Item.last_ + CloseGather;
                auto At = Item.closed_ ? Item.last_ + CloseGather : Item.last_ + DebounceTime;
                if (const auto Done = recent_.constFind(Key); Done != recent_.cend()) At = std::max(At, *Done + DebounceTime);
                return std::min(At, Item.first_ + MaxPendingTime);
            }
            Clock::time_point PathsDue() const { return std::min(touched_ + DebounceTime, pathsSince_ + MaxPendingTime); }
        };

        struct Progress
        {
            std::atomic<quint64> done_ = 0, total_ = 0;
        };
    }

#ifdef HC_CONTENT_TEST_HOOKS
    namespace
    {
        struct TestHooks
        {
            std::mutex mutex_;
            testing::ContentReader reader_;
            std::function<void(const QString&)> observer_;
            std::atomic<qint64> stopAfter_ = 0;
            std::atomic<int> commitSeconds_ = 0;
        };
        TestHooks& Hooks()
        {
            static TestHooks Value;
            return Value;
        }
    }
    namespace testing
    {
        void SetContentReader(ContentReader Reader) { std::lock_guard Lock(Hooks().mutex_); Hooks().reader_ = std::move(Reader); }
        void SetContentReadObserver(std::function<void(const QString&)> Observer) { std::lock_guard Lock(Hooks().mutex_); Hooks().observer_ = std::move(Observer); }
        void SetContentBuildStopAfter(qint64 Files) { Hooks().stopAfter_ = Files; }
        void SetContentCommitSeconds(int Seconds) { Hooks().commitSeconds_ = Seconds; }
    }
#endif

    // ---------------------------------------------------------------- ContentNames

    bool ContentNames::VisitCandidates(const CandidateRules& Rules, const CandidateVisitor& Visit, const std::atomic_bool& Stop) const
    {
        return VisitFiltered(Rules.leaf_, [&](FileKey Key, const SearchRow& Row) {
            return !Rules.row_(Row) || Visit(Key, order::Leaf(Row.path_), Row.size_, Row.modified_, Row.attributes_);
        }, Stop);
    }

    ContentNames::RankFunction ContentNames::Ranks(SortColumn Column, bool Descending) const
    {
        return [Self = this, Column, Descending](std::span<const FileKey> Files, std::span<quint64> Ranks) {
            std::vector<std::optional<SearchRow>> Rows(Files.size());
            std::vector<uint32_t> Order(Files.size());
            for (size_t I = 0; I < Files.size(); ++I) { Rows[I] = Self->Row(Files[I]); Order[I] = uint32_t(I); }
            std::stable_sort(Order.begin(), Order.end(), [&](uint32_t A, uint32_t B) {
                if (!Rows[A] || !Rows[B]) return Rows[A].has_value() && !Rows[B].has_value();
                return Descending ? order::Less(*Rows[B], *Rows[A], Column) : order::Less(*Rows[A], *Rows[B], Column);
            });
            for (size_t P = 0; P < Order.size(); ++P) Ranks[Order[P]] = Rows[Order[P]] ? quint64(P) : UINT64_MAX;
            return true;
        };
    }

    // ---------------------------------------------------------------- ContentSnapshot

    struct ContentSnapshot::State
    {
        struct Source
        {
            std::shared_ptr<VolumeSearch> search_;
            std::shared_ptr<const ContentNames> names_;
            std::function<bool(FileKey, FileKey)> order_;
            uint64_t candidates_ = 0;
            bool exact_ = false;
            std::atomic<uint64_t> confirmed_ = 0;
            std::atomic_bool counted_ = false;
            // 여러 볼륨을 합칠 때 쓰는 앞 행 버퍼
            uint64_t next_ = 0;
            std::deque<SearchRow> ready_;
            bool ended_ = false;
        };
        SortColumn sort_ = SortColumn::Name;
        bool descending_ = false;
        quint64 revision_ = 0;
        std::vector<std::shared_ptr<Source>> sources_;
        std::shared_ptr<std::atomic_bool> cancel_;
        mutable std::mutex mutex_;
        quint64 position_ = 0;
        bool counting_ = false;

        explicit State(std::shared_ptr<std::atomic_bool> CursorCancel)
            : cancel_(CursorCancel ? std::move(CursorCancel) : std::make_shared<std::atomic_bool>(false)) {}

        ~State()
        {
            cancel_->store(true);
        }

        void beginCounts()
        {
            if (counting_ || Stopped(*cancel_)) return;
            counting_ = true;
            for (const auto& From : sources_) {
                if (From->counted_) continue;
                // 취소한 커서는 대기열의 개수 작업을 기다리지 않는다.
                From->search_->CountAsync(cancel_, [Weak = std::weak_ptr<Source>(From)](std::optional<uint64_t> Exact) {
                    if (!Exact) return;
                    if (const auto Target = Weak.lock()) {
                        Target->confirmed_ = *Exact;
                        Target->counted_ = true;
                    }
                });
            }
        }

        SearchPage count() const
        {
            SearchPage Page;
            Page.revision_ = revision_;
            for (const auto& Source : sources_) {
                if (Source->counted_.load()) Page.total_ += Source->confirmed_.load();
                else {
                    Page.total_ += Source->candidates_;
                    Page.approximate_ |= !Source->exact_;
                }
            }
            return Page;
        }

        // 한 볼륨에서 다음 행들을 받아 경로를 붙인다. 경로를 모르는 행(그 사이 지워진 파일)은 건너뛴다.
        // 엔진은 근사 검색의 확인 위치를 이어 가므로(E6) 필요한 만큼만 받는다. 첫 화면이 필요 이상의 후보 본문을 풀지 않게 한다.
        bool fill(Source& From, size_t Want)
        {
            while (From.ready_.size() < Want && !From.ended_) {
                const auto Batch = uint32_t(std::clamp<size_t>(Want - From.ready_.size(), 16, 1024));
                const auto Page = From.search_->Page(From.next_, Batch, cancel_.get());
                if (!Page) return false;
                From.next_ += Page->rows_.size();
                if (!Page->approximate_) {
                    From.confirmed_ = Page->count_;
                    From.counted_ = true;
                } else From.candidates_ = Page->count_;   // 대조한 만큼 좁혀진 추정치(확정 전 건수 표시)
                for (const auto Key : Page->rows_)
                    if (auto Row = From.names_->Row(Key)) From.ready_.push_back(std::move(*Row));
                if (Page->rows_.size() < Batch) From.ended_ = true;
            }
            return true;
        }

        void reset()
        {
            position_ = 0;
            for (auto& Source : sources_) { Source->next_ = 0; Source->ready_.clear(); Source->ended_ = false; }
        }

        bool less(const SearchRow& A, const SearchRow& B) const
        {
            return descending_ ? order::Less(B, A, sort_) : order::Less(A, B, sort_);
        }

        // 여러 볼륨의 결과를 요청한 열 순서로 합쳐 하나를 꺼낸다. 볼륨이 하나면 그 순서 그대로다.
        std::optional<SearchRow> take(bool& Failed)
        {
            Source* Best = nullptr;
            for (auto& Source : sources_) {
                if (!fill(*Source, 1)) { Failed = true; return std::nullopt; }
                if (Source->ready_.empty()) continue;
                if (!Best || less(Source->ready_.front(), Best->ready_.front())) Best = Source.get();
            }
            if (!Best) return std::nullopt;
            auto Row = std::move(Best->ready_.front());
            Best->ready_.pop_front();
            return Row;
        }

        bool ended() const
        {
            return std::all_of(sources_.begin(), sources_.end(), [](const auto& Source) { return Source->ended_ && Source->ready_.empty(); });
        }

        // 내보낸 위치(position_)는 경로를 붙일 수 있는 행만 센다. 그래서 이어 받는 페이지의 오프셋이 어긋나지 않고,
        // 끝까지 읽으면 건수가 내보낸 행 수로 확정된다.
        SearchPage page(quint32 Offset, quint32 Limit)
        {
            bool Failed = false;
            if (Offset < position_) reset();
            while (position_ < Offset && !Failed) {
                if (!take(Failed)) break;
                ++position_;
            }
            SearchPage Page;
            Page.revision_ = revision_;
            // 한 볼륨이면 이 페이지에 필요한 행만 한 번에 받는다(여러 볼륨이면 합치는 동안 볼륨마다 조금씩 받는다).
            if (sources_.size() == 1 && position_ == Offset && !fill(*sources_.front(), Limit)) Failed = true;
            while (!Failed && position_ == Offset + quint64(Page.rows_.size()) && quint32(Page.rows_.size()) < Limit) {
                auto Row = take(Failed);
                if (!Row) break;
                Page.rows_.append(std::move(*Row));
                ++position_;
            }
            if (!Failed && ended()) {
                Page.total_ = position_;
                return Page;
            }
            const auto Known = count();
            // 근사 건수도 지금까지 내보낸 행 수 이상이어야 한다(와이어 불변식 total_ ≥ 행 수).
            Page.total_ = std::max<quint64>(Known.total_, position_ + (Failed ? 0 : 1));
            Page.approximate_ = Known.approximate_ || Page.total_ != Known.total_;
            return Page;
        }
    };

    ContentSnapshot::ContentSnapshot() = default;
    ContentSnapshot::~ContentSnapshot() = default;
    ContentSnapshot::ContentSnapshot(ContentSnapshot&&) noexcept = default;
    ContentSnapshot& ContentSnapshot::operator=(ContentSnapshot&&) noexcept = default;

    SearchPage ContentSnapshot::Page(quint32 Offset, quint32 Limit) const
    {
        if (!state_) return {};
        std::lock_guard Lock(state_->mutex_);
        auto Page = state_->page(Offset, Limit);
        // 첫 페이지에서 조회에 필요한 본문을 확인한 뒤 백그라운드 개수 작업을 시작한다.
        state_->beginCounts();
        return Page;
    }

    SearchPage ContentSnapshot::Count() const
    {
        if (!state_) return {};
        std::lock_guard Lock(state_->mutex_);
        state_->beginCounts();
        return state_->count();
    }

    // ---------------------------------------------------------------- ContentIndex::State

    struct ContentIndex::State : std::enable_shared_from_this<ContentIndex::State>
    {
        // 설정(만든 뒤 바뀌지 않음)
        QString data_, folder_;
        QStringList roots_, excludedPaths_, excludedNames_;
        bool documents_ = false, text_ = true, stripHtml_ = false, props_ = false;
        qint64 maxBytes_ = 0;
        uint32_t updatePostings_ = format::UpdatePostingLimit, buildPostings_ = format::BuildPostingLimit;
        int buildSlots_ = 3;
        quint64 epoch_ = 0;
        QSet<QString> builtKeys_;   // 최초 구축이 끝난 볼륨 키(구축 중 중간 병합으로 세대 ≥ 1이어도 끝난 것은 아니다)
        std::vector<std::unique_ptr<Volume>> volumes_;

        // 작업 상태
        mutable std::mutex mutex_;
        std::condition_variable wake_;
        std::thread worker_;
        std::atomic_bool stop_ = false, failed_ = false, ready_ = false, migrating_ = false, rebuilding_ = false;
        bool refresh_ = false, rebuild_ = false, started_ = false;
        std::function<void()> migrationDone_;
        std::atomic<quint64> revision_ = 1;
        std::atomic<qint64> updatedMs_ = 0;
        Progress progress_;
        // 개발 빌드 실측 전용(HC_CONTENT_TIMING): 파일 하나 처리의 단계별 누적 시간(ns). 갱신 일감마다 적고 비운다.
        struct StageTimes
        {
            std::atomic<quint64> read_ = 0, hash_ = 0, decode_ = 0, normalize_ = 0, upsert_ = 0, texts_ = 0;
        };
        StageTimes stages_;

        // 준비 중인 토큰/정렬 버퍼의 추정치다. 저장소나 작업 큐 잠금을 잡은 채 기다리지 않는다.
        std::mutex prepareMutex_;
        std::condition_variable prepareReady_;
        quint64 preparing_ = 0;
#ifdef HC_CONTENT_TEST_HOOKS
        std::atomic<quint64> peakPreparing_ = 0;
#endif
        bool reservePreparation(quint64 Bytes)
        {
            MEMORYSTATUSEX Memory{sizeof(Memory)};
            constexpr quint64 MiB = 1024 * 1024;
            auto Budget = GlobalMemoryStatusEx(&Memory)
                ? std::clamp<quint64>(std::min(Memory.ullAvailPhys, Memory.ullAvailPageFile) / 8, 32 * MiB, 512 * MiB)
                : 128 * MiB;
#ifdef HC_CONTENT_TEST_HOOKS
            if (const auto Limit = qEnvironmentVariableIntValue("HC_CONTENT_TEST_PREPARE_MIB"); Limit > 0)
                Budget = quint64(Limit) * MiB;
#endif
            std::unique_lock Lock(prepareMutex_);
            // 한 문서만으로 예산을 넘는 경우에도 단독 진행을 허용한다.
            prepareReady_.wait(Lock, [&] { return stop_ || !preparing_ || preparing_ + Bytes <= Budget; });
            if (stop_) return false;
            preparing_ += Bytes;
#ifdef HC_CONTENT_TEST_HOOKS
            peakPreparing_ = std::max(peakPreparing_.load(), preparing_);
#endif
            return true;
        }
        // 개발 빌드 실측 전용(최종 D: 실측의 추출 통계, HC_CONTENT_MEASURE면 Status에 낸다): 개수·바이트·시간만 모은다.
        struct Measure
        {
            struct Kind { std::atomic<quint64> documents_ = 0, bytes_ = 0, extractUs_ = 0, workerCpuUs_ = 0; };
            std::array<Kind, 14> kinds_;                    // 0 텍스트, 1 HTML 텍스트, 2.. ExtractFormat(Docx=1)+1
            std::array<std::atomic<quint64>, 10> failures_{};  // ExtractFailure 값별
            std::atomic<quint64> reads_ = 0, readBytes_ = 0, dedupe_ = 0, excluded_ = 0, skipped_ = 0, truncated_ = 0;
        };
        Measure measure_;
        ExtractSupervisor* buildExtractor_ = nullptr;      // extractorMutex_: 구축 중인 감독(통계 읽기용)
        ExtractSupervisor::Statistics extractTotals_;      // extractorMutex_: 끝난 감독들의 합

        void retireExtractor(const ExtractSupervisor& Extractor)
        {
            const auto Stats = Extractor.Stats();
            extractTotals_.documents_ += Stats.documents_;
            extractTotals_.started_ += Stats.started_;
            extractTotals_.recycled_ += Stats.recycled_;
            extractTotals_.idleRestarts_ += Stats.idleRestarts_;
            extractTotals_.crashes_ += Stats.crashes_;
            extractTotals_.timeouts_ += Stats.timeouts_;
            extractTotals_.memoryLimits_ += Stats.memoryLimits_;
            extractTotals_.cancelled_ += Stats.cancelled_;
            extractTotals_.cacheHits_ += Stats.cacheHits_;
        }

        QJsonObject measureJson()
        {
            static constexpr const char* Kinds[]{"text", "html", "docx", "xlsx", "pptx", "hwpx", "hwp", "doc", "xls", "ppt", "pdf", "epub", "fb2", "rtf"};
            static_assert(std::size(Kinds) == std::tuple_size_v<decltype(measure_.kinds_)>);
            static constexpr const char* Failures[]{"none", "encrypted", "corrupt", "unsupported", "timeout", "crash", "memoryLimit",
                "cancelled", "tooLarge", "unavailable"};
            QJsonObject KindsJson, FailuresJson;
            for (size_t I = 0; I < measure_.kinds_.size(); ++I) {
                const auto& Kind = measure_.kinds_[I];
                if (!Kind.documents_) continue;
                KindsJson.insert(Kinds[I], QJsonObject{{"documents", qint64(Kind.documents_.load())}, {"bytes", qint64(Kind.bytes_.load())},
                    {"extractMs", qint64(Kind.extractUs_.load() / 1000)}, {"workerCpuMs", qint64(Kind.workerCpuUs_.load() / 1000)}});
            }
            for (size_t I = 1; I < measure_.failures_.size(); ++I)
                if (measure_.failures_[I]) FailuresJson.insert(Failures[I], qint64(measure_.failures_[I].load()));
            ExtractSupervisor::Statistics Stats;
            {
                std::lock_guard Lock(extractorMutex_);
                Stats = extractTotals_;
                const auto Add = [&](const ExtractSupervisor* Live) {
                    if (!Live) return;
                    const auto Now = Live->Stats();
                    Stats.documents_ += Now.documents_; Stats.started_ += Now.started_; Stats.recycled_ += Now.recycled_;
                    Stats.idleRestarts_ += Now.idleRestarts_; Stats.crashes_ += Now.crashes_; Stats.timeouts_ += Now.timeouts_;
                    Stats.memoryLimits_ += Now.memoryLimits_; Stats.cancelled_ += Now.cancelled_; Stats.cacheHits_ += Now.cacheHits_;
                };
                Add(buildExtractor_);
                Add(extractor_.get());
            }
            return QJsonObject{{"kinds", KindsJson}, {"failures", FailuresJson}, {"truncated", qint64(measure_.truncated_.load())},
                {"reads", qint64(measure_.reads_.load())}, {"readBytes", qint64(measure_.readBytes_.load())},
                {"dedupe", qint64(measure_.dedupe_.load())}, {"excluded", qint64(measure_.excluded_.load())},
                {"skipped", qint64(measure_.skipped_.load())},
                {"extractor", QJsonObject{{"documents", qint64(Stats.documents_)}, {"started", qint64(Stats.started_)},
                    {"recycled", qint64(Stats.recycled_)}, {"idleRestarts", qint64(Stats.idleRestarts_)}, {"crashes", qint64(Stats.crashes_)},
                    {"timeouts", qint64(Stats.timeouts_)}, {"memoryLimits", qint64(Stats.memoryLimits_)}, {"cancelled", qint64(Stats.cancelled_)},
                    {"cacheHits", qint64(Stats.cacheHits_)}}}};
        }
        std::unique_ptr<ExtractSupervisor> extractor_;   // 갱신용(슬롯 1)
        std::mutex extractorMutex_;
#ifdef HC_CONTENT_SHADOW
        std::unique_ptr<ContentShadow> shadow_;
#endif

        // ------------------------------------------------ 범위
        static bool IncludesPath(const QString& Path, const QStringList& Roots, const QStringList& ExcludedPaths,
            const QStringList& ExcludedNames, const QString& Data, const QString& Store)
        {
            if (WithinFolder(Path, Data) || WithinFolder(Path, Store)
                || !std::any_of(Roots.cbegin(), Roots.cend(), [&](const QString& Root) { return WithinFolder(Path, Root); })) return false;
            for (const auto& Folder : ExcludedPaths) if (WithinFolder(Path, Folder)) return false;
            for (const auto Part : qTokenize(QStringView(Path), u'/')) {
                if (std::any_of(ExcludedNames.cbegin(), ExcludedNames.cend(), [&](const QString& Name) {
                    return Part.compare(Name, Qt::CaseInsensitive) == 0;
                })) return false;
            }
            return true;
        }

        bool includes(const QString& Path) const
        {
            return IncludesPath(Path, roots_, excludedPaths_, excludedNames_, data_, folder_);
        }

        // 파일 자체(경로 제외)가 후보인가: 일반 파일, 0 < 크기 ≤ 상한, 형식이 켜져 있고 이진 확장자 거부 목록에 없음.
        bool fileCandidate(QStringView Leaf, quint64 Size, quint32 Attributes) const
        {
            if (props_) return Size && MediaCandidate(Leaf.toUtf8(), Attributes);
            if (!IsLocalFile(Attributes) || !Size || Size > quint64(maxBytes_)) return false;
            const auto Extension = Suffix(Leaf).toString().toLower();
            const bool Document = DocumentFormat(Extension);
            return Document ? documents_ : (text_ && !IsDeniedExtension(Extension));
        }

        // 본문 후보인가: 범위 안이고 fileCandidate. 거부 목록 파일은 열지 않으므로 카탈로그에도 올리지 않는다
        // (시작할 때 Reconcile이 다시 보지 않게 스냅샷에서도 뺀다).
        bool candidate(const SearchRow& Row) const
        {
            return fileCandidate(order::Leaf(Row.path_), Row.size_, Row.attributes_) && includes(Row.path_);
        }

        ContentNames::CandidateRules candidateRules() const
        {
            ContentNames::CandidateRules Rules;
            Rules.leaf_ = leafFilter();
            Rules.file_ = [this](QStringView Leaf, quint64 Size, quint32 Attributes) { return fileCandidate(Leaf, Size, Attributes); };
            Rules.excludedName_ = [this](QStringView Name) {
                return std::any_of(excludedNames_.cbegin(), excludedNames_.cend(), [&](const QString& Item) {
                    return Name.compare(Item, Qt::CaseInsensitive) == 0;
                });
            };
            Rules.excludedFolders_ = excludedPaths_ + QStringList{data_, folder_};
            Rules.roots_ = roots_;
            Rules.row_ = [this](const SearchRow& Row) { return candidate(Row); };
            return Rules;
        }

        // 이름 색인 순회에서 경로를 만들기 전에 거른다: 폴더·연결 지점, 꺼진 형식, 이진 확장자 거부 목록. candidate()의 부분집합이다.
        bool leafCandidate(QByteArrayView Leaf, quint32 Attributes) const
        {
            if (props_) return MediaCandidate(Leaf, Attributes);
            if (!IsLocalFile(Attributes)) return false;
            const auto Dot = Leaf.lastIndexOf('.');
            QString Extension;
            if (Dot >= 0 && Leaf.size() - Dot - 1 <= 16) Extension = QString::fromUtf8(Leaf.sliced(Dot + 1)).toLower();
            else if (Dot >= 0) return text_;
            return DocumentFormat(Extension) ? documents_ : (text_ && !IsDeniedExtension(Extension));
        }

        ContentNames::LeafFilter leafFilter() const
        {
            return [this](QByteArrayView Leaf, quint32 Attributes) { return leafCandidate(Leaf, Attributes); };
        }

        // 개발 빌드 실측 전용(HC_CONTENT_TIMING): 단계 시간과 개수만 적는다(경로·질의는 적지 않는다).
        void timing(const QString& Line) const
        {
#ifdef HC_CONTENT_TEST_HOOKS
            if (!qEnvironmentVariableIsSet("HC_CONTENT_TIMING")) return;
            QFile Log(QDir(folder_).filePath("content-timing.log"));
            if (Log.open(QIODevice::WriteOnly | QIODevice::Append)) Log.write((Line + '\n').toLatin1());
#else
            Q_UNUSED(Line);
#endif
        }

        FileMeta metaOf(QStringView Leaf, quint64 Size, quint64 Modified, quint32 Attributes) const
        {
            if (props_) return {Size, Modified, MediaFormat(Leaf), Attributes};
            const auto Extension = Suffix(Leaf);
            const auto Format = FormatFromExtension(Extension);
            const bool Html = Format == ExtractFormat::None && stripHtml_ && HtmlSuffix(Extension);
            return {Size, Modified, Html ? HtmlTextExtractor : quint32(Format), Attributes};
        }

        FileMeta metaOf(const SearchRow& Row) const
        {
            return metaOf(Row.path_, Row.size_, Row.modified_, Row.attributes_);
        }

        // ------------------------------------------------ 볼륨 키·세대
        QString keyFor(const QString& Guid, const QString& Root) const
        {
            // 볼륨 키에 정규화 설정(HTML 태그 제거)과 다시 만들기 세대를 넣는다. 둘 중 하나가 바뀌면 새 키로 처음부터 만든다.
            const auto Seed = props_ ? QStringLiteral("hc-props-v1|%1|%2|%3").arg(Guid.toLower(), Root.toCaseFolded()).arg(epoch_)
                : QStringLiteral("hc-content-v2|%1|%2|%3").arg(Guid.toLower(), stripHtml_ ? "html" : "plain").arg(epoch_);
            return (props_ ? "vol-props-" : "vol-") + Guid.toLower() + "-" +
                QString::fromLatin1(QCryptographicHash::hash(Seed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
        }

        void loadEpoch()
        {
            QFile File(QDir(folder_).filePath(props_ ? "props-state.json" : StateFile));
            if (!File.open(QIODevice::ReadOnly) || File.size() > 65536) return;
            const auto State = QJsonDocument::fromJson(File.readAll()).object();
            epoch_ = quint64(State["epoch"].toInteger());
            for (const auto& Key : State["built"].toArray()) builtKeys_.insert(Key.toString().toLower());
        }

        bool saveEpoch() const
        {
            if (!QDir().mkpath(folder_)) return false;
            QSaveFile File(QDir(folder_).filePath(props_ ? "props-state.json" : StateFile));
            QJsonArray Built;
            for (const auto& Key : builtKeys_) Built.append(Key);
            const auto Bytes = QJsonDocument(QJsonObject{{"epoch", qint64(epoch_)}, {"built", Built}}).toJson(QJsonDocument::Compact);
            return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() && File.commit();
        }

        // 지금 키에 속하지 않는 본문 색인 파일(설정·세대가 바뀐 옛 키, 더는 색인하지 않는 볼륨)을 지운다.
        // 다른 검색이 아직 매핑하고 있으면 지우지 못하고 남으며, 다음 시작 때 다시 지운다.
        void removeStaleStores() const
        {
            static const QRegularExpression Name(QStringLiteral(
                R"(\A(vol-(?:props-)?\{[0-9a-f-]{36}\}-[0-9a-f]{16})(?:-c[0-9]+\.hcci|\.hccj|\.fold-(?:base|delta|pos)-[0-9a-z]{6}|\.hccj\.swap-[0-9a-z]{6})\z)"),
                QRegularExpression::CaseInsensitiveOption);
            QSet<QString> Keys;
            for (const auto& Item : volumes_) Keys.insert(Item->key_.toLower());
            const QDir Root(folder_);
            for (const auto& File : Root.entryList({"vol-*"}, QDir::Files | QDir::Hidden | QDir::NoSymLinks)) {
                if (File.startsWith("vol-props-", Qt::CaseInsensitive) != props_) continue;
                const auto Match = Name.match(File);
                if (Match.hasMatch() && !Keys.contains(Match.captured(1).toLower())) QFile::remove(Root.filePath(File));
            }
        }

        void removeStoreFiles(const QString& Key) const
        {
            const QDir Root(folder_);
            for (const auto& File : Root.entryList({Key + "-c*.hcci", Key + ".hccj"}, QDir::Files | QDir::Hidden | QDir::NoSymLinks))
                QFile::remove(Root.filePath(File));
        }

        VolumeOptions storeOptions(bool Building) const
        {
            VolumeOptions Options;
            Options.props_ = props_;
            const auto Postings = Building ? buildPostings_ : updatePostings_;
            Options.updateRows_ = Postings;
            Options.buildRows_ = buildPostings_;
            Options.updateBytes_ = uint64_t(double(Postings) * BytesPerPosting);
            if (props_) Options.updateBytes_ = format::DeltaByteLimit;
            // 최초 구축 중에는 타이머(30 s 커밋, 저널 압축·기본 병합)를 끈다. 기본 파일이 없을 때의 저널 압축은 델타 10개마다
            // 쌓인 전체를 다시 써서 쓰기가 제곱으로 늘어난다. 구축은 델타를 쌓고 끝에 RebuildBase를 한 번 한다(설계 흐름도).
            Options.commitSeconds_ = Building ? 0 : format::CommitIntervalSeconds;
#ifdef HC_CONTENT_TEST_HOOKS
            // 음수면 갱신 모드에서도 타이머를 끈다(커밋은 ContentIndex가 직접, 유휴 병합 없음) — 큰 색인을 다시 여는 실측용.
            if (!Building && Hooks().commitSeconds_) Options.commitSeconds_ = uint32_t(std::max(0, Hooks().commitSeconds_.load()));
            // 개발 빌드 서버 실측 전용(HC_CONTENT_TIMERS_OFF): 첫 화면·유휴 메모리를 잴 때 엔진 유휴 병합이 끼어들지 않게 한다.
            if (qEnvironmentVariableIsSet("HC_CONTENT_TIMERS_OFF")) Options.commitSeconds_ = 0;
#endif
            return Options;
        }

        // 저장소를 연다. 형식·토크나이저 판이 달라 열리지 않으면 그 볼륨의 두 파일을 버리고 다시 만든다.
        bool openStore(Volume& Target, bool Building)
        {
            for (int Attempt = 0; Attempt < 2; ++Attempt) {
                auto Store = std::make_shared<VolumeStore>(folder_, Target.key_, storeOptions(Building));
                if (Store->Open()) {
                    std::unique_lock Lock(Target.storeMutex_);
                    Target.store_ = std::move(Store);
                    return true;
                }
                Store.reset();
                removeStoreFiles(Target.key_);
            }
            return false;
        }

        void closeStore(Volume& Target, bool CommitPending)
        {
            std::unique_lock Lock(Target.storeMutex_);
            if (Target.store_ && CommitPending) Target.store_->Commit();
            Target.store_.reset();
        }

        std::shared_ptr<VolumeStore> store(Volume& Target) const
        {
            std::shared_lock Lock(Target.storeMutex_);
            return Target.store_;
        }

        // ------------------------------------------------ 파일 하나 처리
        enum class Outcome { Done, Skipped, Failed };

        Outcome upsert(VolumeStore& Store, FileKey Key, const FileMeta& Meta, const ContentKey& Content, std::optional<QString> Body, DocStatus Status)
        {
#ifdef HC_CONTENT_SHADOW
            if (shadow_) shadow_->Upsert(Key, Content, Body, Status);
#endif
            return Store.Upsert(Key, Meta, Content, std::move(Body), Status) ? Outcome::Done : Outcome::Failed;
        }

        Outcome remove(VolumeStore& Store, FileKey Key)
        {
#ifdef HC_CONTENT_SHADOW
            if (shadow_) shadow_->Remove(Key);
#endif
            return Store.Remove(Key) ? Outcome::Done : Outcome::Failed;
        }

        Outcome processMedia(VolumeStore& Store, ExtractSupervisor* BuildExtractor, FileKey Key, const SearchRow& Row)
        {
            TagRangeSource Source(Row.path_);
            const auto& File = Source.Key();
            // 스냅샷과 열기 사이에 바뀐 파일을 옛 키로 저장하지 않는다.
            if (!Source.Valid() || File.fileId_ != QByteArrayView(reinterpret_cast<const char*>(&Key), sizeof(Key)) ||
                quint64(File.rev_.size_) != Row.size_ || quint64(File.rev_.mtime_) != Row.modified_)
                return remove(Store, Key);
            auto& Worker = BuildExtractor ? *BuildExtractor : updateExtractor();
            const auto Reply = Worker.ExtractTags(Source, Suffix(Row.path_).toString().toLower().toLatin1(), stop_);
            if (!BuildExtractor) extractorDue_ = Clock::now() + std::chrono::milliseconds(ExtractSupervisor::Options{}.idleExitMs_);
            if (Stopped(stop_)) return Outcome::Skipped;
            if (!Reply.Ok()) return remove(Store, Key);
            const auto Item = props::Project(File, QJsonDocument::fromJson(Reply.text_.toUtf8()).object());
            if (!Item) return remove(Store, Key);
            const auto Data = props::Encode(*Item);
            if (Data.isEmpty()) return remove(Store, Key);
            return Store.UpsertProps(Key, metaOf(Row), Data) ? Outcome::Done : Outcome::Failed;
        }

        // 읽기 → SHA-256 → 같은 내용이 있으면 참조만 → 없으면 추출·디코딩 → 정규화 → Upsert.
        Outcome process(VolumeStore& Store, ExtractSupervisor* BuildExtractor, FileKey Key, const std::optional<SearchRow>& Row)
        {
            if (!Row || !candidate(*Row)) return remove(Store, Key);
            if (props_) return processMedia(Store, BuildExtractor, Key, *Row);
#ifdef HC_CONTENT_TEST_HOOKS
            QElapsedTimer StageTimer;
            StageTimer.start();
            const auto Mark = [&StageTimer](std::atomic<quint64>& Total) { Total += quint64(StageTimer.nsecsElapsed()); StageTimer.restart(); };
#else
            const auto Mark = [](std::atomic<quint64>&) {};
#endif
            const auto Meta = metaOf(*Row);
            const auto Extension = Suffix(Row->path_).toString().toLower();
            const auto Format = FormatFromExtension(Extension);
            QByteArray Bytes;
#ifdef HC_CONTENT_TEST_HOOKS
            testing::ContentReader Reader;
            {
                std::lock_guard Lock(Hooks().mutex_);
                if (Hooks().observer_) Hooks().observer_(Row->path_);
                Reader = Hooks().reader_;
            }
            std::optional<QByteArray> Substitute = Reader ? Reader(Row->path_) : std::nullopt;
            CandidateRead Read;
            if (Substitute) { Bytes = std::move(*Substitute); Read.verdict_ = ReadVerdict::Read; }
            else Read = ReadContentCandidate(Row->path_, qint64(Row->size_), Format != ExtractFormat::None, Bytes);
#else
            const auto Read = ReadContentCandidate(Row->path_, qint64(Row->size_), Format != ExtractFormat::None, Bytes);
#endif
            Mark(stages_.read_);
            ++measure_.reads_;
            switch (Read.verdict_) {
            case ReadVerdict::Read: measure_.readBytes_ += quint64(Bytes.size()); break;
            case ReadVerdict::Denied: ++measure_.skipped_; return remove(Store, Key);
            case ReadVerdict::Binary:
            case ReadVerdict::Empty:
                // 열어 본 결과 본문이 없는 파일은 "제외"로 남겨, 크기·수정 시각이 바뀌기 전에는 다시 열지 않는다.
                ++measure_.excluded_;
                return upsert(Store, Key, Meta, {}, std::nullopt, {DocState::Excluded});
            default:
                // 잠겼거나 쓰는 중인 파일: 기록하지 않는다. 다음 변경 알림이나 시작할 때의 Reconcile이 다시 본다.
                ++measure_.skipped_;
                return Outcome::Skipped;
            }
            const bool Html = Format == ExtractFormat::None && stripHtml_ && HtmlSuffix(Extension);
            ContentKey Content;
            if (!hc::crypto::CngSha256::Hash(Bytes.constData(), size_t(Bytes.size()), Content.sha256_)) return Outcome::Skipped;
            Content.originalBytes_ = quint64(Bytes.size());
            Content.extractor_ = Format != ExtractFormat::None ? quint32(Format) : Html ? HtmlTextExtractor : TextExtractor;
            Content.version_ = ExtractorVersion;
            Mark(stages_.hash_);
            if (Store.HasContent(Content)) { ++measure_.dedupe_; return upsert(Store, Key, Meta, Content, std::nullopt, {}); }
            QString Text;
            DocStatus Status;
            auto& Kind = measure_.kinds_[Format != ExtractFormat::None ? std::min<size_t>(size_t(Format) + 1, measure_.kinds_.size() - 1) : Html ? 1 : 0];
            ++Kind.documents_;
            Kind.bytes_ += quint64(Bytes.size());
            QElapsedTimer KindTimer;
            KindTimer.start();
            if (Format != ExtractFormat::None) {
                const QByteArrayView KeyBytes(reinterpret_cast<const char*>(Content.sha256_.data()), qsizetype(Content.sha256_.size()));
                auto& Extractor = BuildExtractor ? *BuildExtractor : updateExtractor();
                auto Result = Extractor.Extract(Bytes, Format, MaxExtractChars, stop_, KeyBytes);
                if (!BuildExtractor) extractorDue_ = Clock::now() + std::chrono::milliseconds(ExtractSupervisor::Options{}.idleExitMs_);
                Kind.extractUs_ += quint64(KindTimer.nsecsElapsed() / 1000);
                Kind.workerCpuUs_ += Result.cpu100ns_ / 10;
                if (size_t(Result.failure_) < measure_.failures_.size()) ++measure_.failures_[size_t(Result.failure_)];
                if (Result.status_ == ExtractStatus::Truncated) ++measure_.truncated_;
                if (!Result.Ok()) {
                    // 워커를 띄우지 못했거나 취소된 것은 문서 탓이 아니므로 실패 목록에 올리지 않는다.
                    if (Result.failure_ == ExtractFailure::Unavailable || Result.failure_ == ExtractFailure::Cancelled) return Outcome::Skipped;
                    return upsert(Store, Key, Meta, Content, std::nullopt, {DocState::Failed, quint8(Result.failure_)});
                }
                Text = std::move(Result.text_);
                if (Result.status_ == ExtractStatus::Truncated) Status.state_ = DocState::Truncated;
            } else {
                auto Decoded = document::DecodeDocumentText(Bytes);
                if (!Decoded.HasValue()) return upsert(Store, Key, Meta, {}, std::nullopt, {DocState::Excluded});
                Text = std::move(Decoded.Value().text_);
                // v1과 같이 공백이 아닌 제어 문자가 섞인 텍스트는 이진으로 본다.
                if (std::any_of(Text.cbegin(), Text.cend(), [](QChar C) { return C.unicode() < 0x20 && !C.isSpace(); }))
                    return upsert(Store, Key, Meta, {}, std::nullopt, {DocState::Excluded});
            }
            Bytes.clear();
            if (Format == ExtractFormat::None) Kind.extractUs_ += quint64(KindTimer.nsecsElapsed() / 1000);
            Mark(stages_.decode_);
            auto Body = NormalizeText(Text, {.collapseWhitespace_ = true, .stripHtml_ = Html});
            Mark(stages_.normalize_);
            // UTF-16 단위당 토큰 최대 네 개와 벡터 여유 공간을 감안한다.
            const quint64 Charge = BuildExtractor && Body.size() >= 32768 ? quint64(Body.size()) * 96 : 0;
            if (Charge && !reservePreparation(Charge)) return Outcome::Skipped;
            const auto Release = qScopeGuard([&] {
                if (!Charge) return;
                {
                    std::lock_guard Lock(prepareMutex_);
                    preparing_ -= Charge;
                }
                prepareReady_.notify_all();
            });
            const auto Result = upsert(Store, Key, Meta, Content, std::move(Body), Status);
            Mark(stages_.upsert_);
            ++stages_.texts_;
            return Result;
        }

        // 갱신 스레드에서만 접근한다. 일반 텍스트 변경은 추출 워커의 수명을 연장하지 않는다.
        Clock::time_point extractorDue_ = Clock::time_point::max();

        void releaseExtractor()
        {
            std::unique_ptr<ExtractSupervisor> Retired;
            {
                std::lock_guard Lock(extractorMutex_);
                if (extractor_) retireExtractor(*extractor_);
                Retired = std::move(extractor_);
            }
            extractorDue_ = Clock::time_point::max();
            // 자식 종료 대기는 통계 잠금 밖에서 한다.
        }

        ExtractSupervisor& updateExtractor()
        {
            std::lock_guard Lock(extractorMutex_);
            if (!extractor_) extractor_ = std::make_unique<ExtractSupervisor>();
            return *extractor_;
        }

        void touch()
        {
            ++revision_;
            updatedMs_ = QDateTime::currentMSecsSinceEpoch();
        }

        // ------------------------------------------------ 폴더 순회(이름 색인이 없는 루트)
        std::shared_ptr<WalkNames> walk(const Volume& Target)
        {
            auto Names = std::make_shared<WalkNames>();
            QStringList Rules = excludedNames_ + excludedPaths_;
            Rules << data_ << folder_;
            const ScopeRules Filter(Rules, true, 0);
            for (const auto& Root : Target.roots_) {
                CollectedTree Tree;
                if (Stopped(stop_)) return {};
                if (!QFileInfo(Root).isDir() || !CollectDirectory(Root, Filter, Tree, stop_)) continue;
                std::vector<QString> Paths(Tree.Count());
                for (size_t I = 0; I < Tree.Count(); ++I) {
                    const auto Item = Tree.Row(I);
                    const auto& Parent = Item.parent_ == VolumeRoot ? Root : Paths[Item.parent_];
                    Paths[I] = (Parent.endsWith('/') ? Parent : Parent + '/') + QString::fromUtf8(Tree.Name(I));
                    if (Item.attributes_ & FILE_ATTRIBUTE_DIRECTORY) continue;
                    SearchRow Row{Paths[I], Item.size_, Item.modified_, Item.attributes_};
                    if (candidate(Row)) Names->Put(Item.id_, std::move(Row));
                }
            }
            return Names;
        }

        // ------------------------------------------------ 구축·맞추기
        NameSnapshot snapshotOf(const std::shared_ptr<const ContentNames>& Names)
        {
            return [this, Names](const NameVisitor& Visit) {
                const auto Rules = candidateRules();
#ifdef HC_CONTENT_TEST_HOOKS
                // 개발 빌드 실측 전용(HC_CONTENT_RECONCILE_CHECK): 폴더 단위 판정과 행마다 경로를 만드는 판정이 같은 집합을 내는지,
                // 각각 얼마나 걸리는지 적는다(개수·시간만).
                if (qEnvironmentVariableIsSet("HC_CONTENT_RECONCILE_CHECK")) {
                    QHash<FileKey, FileMeta> Fast, Slow;
                    QElapsedTimer Timer;
                    Timer.start();
                    Names->VisitCandidates(Rules, [&](FileKey Key, QStringView Leaf, quint64 Size, quint64 Modified, quint32 Attributes) {
                        Fast.insert(Key, metaOf(Leaf, Size, Modified, Attributes));
                        return true;
                    }, stop_);
                    const auto FastMs = Timer.restart();
                    Names->ContentNames::VisitCandidates(Rules, [&](FileKey Key, QStringView Leaf, quint64 Size, quint64 Modified, quint32 Attributes) {
                        Slow.insert(Key, metaOf(Leaf, Size, Modified, Attributes));
                        return true;
                    }, stop_);
                    const auto SlowMs = Timer.elapsed();
                    qint64 Different = 0;
                    for (auto It = Fast.cbegin(); It != Fast.cend(); ++It) if (Slow.value(It.key()) != It.value()) ++Different;
                    for (auto It = Slow.cbegin(); It != Slow.cend(); ++It) if (!Fast.contains(It.key())) ++Different;
                    timing(QStringLiteral("reconcile-check fast %1 slow %2 different %3 fast-ms %4 slow-ms %5")
                        .arg(Fast.size()).arg(Slow.size()).arg(Different).arg(FastMs).arg(SlowMs));
                }
#endif
                return Names->VisitCandidates(Rules, [&](FileKey Key, QStringView Leaf, quint64 Size, quint64 Modified, quint32 Attributes) {
                    return Visit(Key, metaOf(Leaf, Size, Modified, Attributes));
                }, stop_);
            };
        }

        // 구축 슬롯 수: 문서 추출 워커 하나가 Job 한도 192 MB까지 쓸 수 있으므로 슬롯 3개(최악 576 MB)로 묶는다.
        // 읽기 스레드는 따로 센다: 텍스트 파일은 추출 없이 디코딩만 하고, 파일 열기마다 Defender 검사(4–6 ms) 동안 기다리므로
        // 코어 절반(최대 8)까지 둔다. 큰 본문의 동시 준비량은 가용 메모리에 맞춰 제한한다.
        int buildThreads() const
        {
            if (props_) return 1;
            return std::clamp(int(std::thread::hardware_concurrency()) / 2, buildSlots_ + 1, 8);
        }

        // Count candidates in the name snapshot, never by walking an excluded subtree.
        bool sizeBudget(Volume& Target, const std::shared_ptr<const ContentNames>& Names)
        {
            quint64 Count = 0;
            if (!Names->VisitCandidates(candidateRules(), [&](FileKey, QStringView, quint64, quint64, quint32) {
                ++Count;
                return !stop_;
            }, stop_)) return false;
            Target.cap_ = std::bit_ceil(std::max<quint64>(128ull << 20, Count * 2048));
            const auto Drive = QDir::toNativeSeparators(Target.nameRoot_.left(3)).toStdWString();
            const auto Factor = GetDriveTypeW(Drive.c_str()) == DRIVE_REMOVABLE ? 3 : 1;
            const auto Ms = Count * 829 * 125 * Factor / 10000;
            Target.slice_ = std::chrono::minutes(15 * std::max<quint64>(1, (Ms + 899999) / 900000));
            return true;
        }

        bool checkpoint(Volume& Target, VolumeStore& Store)
        {
            if (!Store.Commit()) return false;
            const auto Over = [&] {
                const auto Stats = Store.Stats();
                return Stats.baseBytes_ + Stats.journalBytes_ + Stats.runBytes_ > Target.cap_;
            };
            if (!Over()) return true;
            if (!Store.RebuildBase(&stop_)) return false;
            Target.capped_ = Over();
            return true;
        }

        // 최초 구축(또는 중단된 구축 이어 하기). 이름 스냅샷을 경로 순으로 넣어 본문 블록이 경로 순으로 모이게 하고,
        // 델타를 저널에 쌓았다가 끝에 기본 파일을 한 번 만든다.
        bool build(Volume& Target, const std::shared_ptr<const ContentNames>& Names)
        {
            auto Store = store(Target);
            if (!Store) return false;
            const auto Until = Clock::now() + Target.slice_;
            bool Yield = false;
            const auto Stats = Store->Stats();
            const bool Fresh = !Stats.catalog_.files_ && !Stats.deltaRecords_;
            std::vector<ReconcileChange> Changes;
            if (!Fresh) {
                // 중단된 구축: 이미 넣은 파일(크기·수정 시각 같음)은 건너뛰고 나머지만 넣는다.
                auto Found = Store->Reconcile(snapshotOf(Names));
                if (!Found) return false;
                Changes = std::move(*Found);
                for (const auto& Change : Changes)
                    if (Change.removed_ && (Stopped(stop_) || remove(*Store, Change.key_) == Outcome::Failed)) return false;
            }
            const auto Pending = [&](FileKey Key) {
                if (Fresh) return true;
                const auto It = std::lower_bound(Changes.begin(), Changes.end(), Key, [](const ReconcileChange& A, FileKey B) { return A.key_ < B; });
                return It != Changes.end() && It->key_ == Key && !It->removed_;
            };
            progress_.total_ += Names->Count();
            ExtractSupervisor::Options Options;
            Options.slots_ = buildSlots_;
            ExtractSupervisor Extractor(Options);
            {
                std::lock_guard Lock(extractorMutex_);
                buildExtractor_ = &Extractor;
            }
            const auto Retire = qScopeGuard([&] {
                std::lock_guard Lock(extractorMutex_);
                retireExtractor(Extractor);
                buildExtractor_ = nullptr;
            });
            std::mutex QueueMutex;
            std::condition_variable QueueReady, QueueSpace;
            std::deque<std::pair<FileKey, SearchRow>> Queue;
            bool Produced = false;
            std::atomic_bool Broken = false, Interrupted = false;
            std::atomic<qint64> Processed = 0;
            // 구축 중 기본 병합은 엔진이 한다(E4: 타이머 없는 구축 모드에서 카탈로그 오버레이가 바이트 예산에 닿기 전에 세대를 게시).
            // 그래서 중간 세대가 있어도 구축이 끝난 것은 아니며, 끝난 볼륨은 content-state.json의 built 목록으로 안다.
            // 작업자는 서로 기다리지 않고 Upsert를 병렬로 부른다(E8: 본문 준비·토큰화는 저장소 잠금 밖).
            const auto Worker = [&] {
                SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
                // 끝나는 작업자가 대기열 자리를 기다리는 생산자를 깨운다(실패·중단으로 먼저 끝날 때).
                const auto Wake = qScopeGuard([&] { QueueSpace.notify_all(); });
                for (;;) {
                    std::pair<FileKey, SearchRow> Item;
                    {
                        std::unique_lock Lock(QueueMutex);
                        QueueReady.wait(Lock, [&] { return !Queue.empty() || Produced || Stopped(stop_) || Broken || Interrupted; });
                        if (Queue.empty() || Stopped(stop_) || Broken || Interrupted) return;
                        Item = std::move(Queue.front());
                        Queue.pop_front();
                    }
                    QueueSpace.notify_one();
                    if (process(*Store, &Extractor, Item.first, Item.second) == Outcome::Failed) Broken = true;
                    ++progress_.done_;
                    if (props_ && (++Processed % 256 == 0 || Clock::now() >= Until)) {
                        if (!checkpoint(Target, *Store)) Broken = true;
                        if (!Broken && (Target.capped_ || Clock::now() >= Until)) {
                            Yield = true;
                            Interrupted = true;
                        }
                    }
#ifdef HC_CONTENT_TEST_HOOKS
                    if (const auto Limit = Hooks().stopAfter_.load(); Limit && (props_ ? Processed.load() : ++Processed) >= Limit) Interrupted = true;
#endif
                }
            };
            std::vector<std::thread> Threads;
            for (int I = 0, Count = buildThreads(); I < Count; ++I) Threads.emplace_back(Worker);
            const auto Visited = Names->VisitFiltered(leafFilter(), [&](FileKey Key, const SearchRow& Row) {
                if (!candidate(Row) || !Pending(Key)) { ++progress_.done_; return true; }
                std::unique_lock Lock(QueueMutex);
                QueueSpace.wait(Lock, [&] { return Queue.size() < 256 || Stopped(stop_) || Broken || Interrupted; });
                if (Stopped(stop_) || Broken || Interrupted) return false;
                Queue.emplace_back(Key, Row);
                QueueReady.notify_one();
                return true;
            }, stop_);
            {
                std::lock_guard Lock(QueueMutex);
                Produced = true;
            }
            QueueReady.notify_all();
            QueueSpace.notify_all();
            for (auto& Thread : Threads) Thread.join();
            Extractor.Shutdown();
            if (Yield) return true; // 다음 회차에서 커밋한 키를 건너뛴다.
            if (Interrupted) {
                // 시험 훅: 구축 도중 멈춤. 쌓은 델타만 커밋하고 기본 파일은 만들지 않는다(비정상 종료 뒤와 같은 상태).
                Store->Commit();
                return false;
            }
            if (!Visited || Broken || Stopped(stop_) || !Store->Commit()) return false;
#ifdef HC_CONTENT_SHADOW
            if (shadow_) shadow_->Flush();
#endif
            QElapsedTimer Final;
            Final.start();
            if (!Store->RebuildBase(&stop_)) return false;
            timing(QStringLiteral("build-final-merge-ms %1 generation-before %2").arg(Final.elapsed()).arg(Store->Stats().generation_));
            Store.reset();
            closeStore(Target, false);
            if (!openStore(Target, false)) return false;
            {
                std::lock_guard Lock(mutex_);
                builtKeys_.insert(Target.key_.toLower());
                saveEpoch();
            }
            Target.built_ = true;
            touch();
            return true;
        }

        // 카탈로그와 이름 스냅샷을 비교해(파일 키·크기·수정 시각) 다른 것만 다시 읽는다.
        bool reconcile(Volume& Target, const std::shared_ptr<const ContentNames>& Names)
        {
            auto Store = store(Target);
            if (!Store) return false;
            QElapsedTimer Timer;
            Timer.start();
            const auto Changes = Store->Reconcile(snapshotOf(Names));
            if (!Changes) return false;
            timing(QStringLiteral("reconcile-ms %1 changes %2").arg(Timer.elapsed()).arg(Changes->size()));
            for (const auto& Change : *Changes) {
                if (Stopped(stop_)) return false;
                const auto Result = Change.removed_ ? remove(*Store, Change.key_) : process(*Store, nullptr, Change.key_, Names->Row(Change.key_));
                if (Result == Outcome::Failed) return false;
            }
            if (!Changes->empty()) touch();
            return true;
        }

        bool processKeys(Volume& Target, const std::shared_ptr<const ContentNames>& Names, const QHash<FileKey, bool>& Keys)
        {
            auto Store = store(Target);
            if (!Store) return false;
            qint64 Skipped = 0;
            for (auto It = Keys.cbegin(); It != Keys.cend(); ++It) {
                if (Stopped(stop_)) return false;
                const auto Row = Names->Row(It.key());
                // 내용 변경이 없는 알림(이름 바꾸기·이동·특성)은 카탈로그의 크기·수정 시각·추출 형식이 같으면 열지 않는다(엔진 File 조회).
                // 엔진은 경로를 모르므로 바뀔 것이 없고, 특성만 다르면 메타만 고친다.
                if (!props_ && !It.value() && Row && candidate(*Row)) {
                    const auto Known = Store->File(It.key());
                    const auto Meta = metaOf(*Row);
                    if (Known && Known->meta_.size_ == Meta.size_ && Known->meta_.modified_ == Meta.modified_
                        && Known->meta_.format_ == Meta.format_) {
                        if (Known->meta_ != Meta && !Store->Relocate(It.key(), Meta)) return false;
                        ++Skipped;
                        continue;
                    }
                }
                if (process(*Store, nullptr, It.key(), Row) == Outcome::Failed) return false;
            }
            timing(QStringLiteral("keys %1 unopened %2 texts %3 read-us %4 hash-us %5 decode-us %6 normalize-us %7 upsert-us %8")
                .arg(Keys.size()).arg(Skipped).arg(stages_.texts_.exchange(0)).arg(stages_.read_.exchange(0) / 1000)
                .arg(stages_.hash_.exchange(0) / 1000).arg(stages_.decode_.exchange(0) / 1000)
                .arg(stages_.normalize_.exchange(0) / 1000).arg(stages_.upsert_.exchange(0) / 1000));
            if (!Keys.isEmpty()) touch();
            return true;
        }

        // 경로 변경(폴더 순회 볼륨): 있는 파일은 파일 키를 얻어 다시 읽고, 없는 파일은 옛 스냅샷에서 키를 찾아 뺀다.
        bool processPaths(Volume& Target, const QStringList& Paths)
        {
            auto Store = store(Target);
            std::shared_ptr<const ContentNames> Current;
            {
                std::lock_guard Lock(mutex_);
                Current = Target.names_;
            }
            const auto* Old = dynamic_cast<const WalkNames*>(Current.get());
            if (!Store || !Old) return false;
            auto Next = std::make_shared<WalkNames>(*Old);
            QHash<FileKey, std::optional<SearchRow>> Work;
            for (const auto& Path : Paths) {
                const auto Clean = QDir::cleanPath(Path);
                auto Row = RowOf(Clean);
                const auto Key = Row ? FileIdOf(Clean) : std::nullopt;
                if (Row && Key) {
                    if (candidate(*Row)) Next->Put(*Key, *Row);
                    else { Next->Drop(*Key); Row.reset(); }
                    Work.insert(*Key, std::move(Row));
                } else if (const auto Known = Old->KeyOf(Clean); Known && !Work.contains(*Known)) {
                    Next->Drop(*Known);
                    Work.insert(*Known, std::nullopt);
                }
            }
            {
                std::lock_guard Lock(mutex_);
                Target.names_ = Next;
            }
            for (auto It = Work.cbegin(); It != Work.cend(); ++It) {
                if (Stopped(stop_)) return false;
                if (process(*Store, nullptr, It.key(), It.value()) == Outcome::Failed) return false;
            }
            if (!Work.isEmpty()) touch();
            return true;
        }

        // ------------------------------------------------ 첫 실행 전환
        void finishMigration()
        {
            // 새 형식이 모든 볼륨에서 완성된 뒤에만 지운다. 그 전에 끝나면 다음 실행이 전환을 이어 간다.
            bool Removed = true;
            for (const auto* Name : {"content.db", "content.db-wal", "content.db-shm", "content.db-journal",
                "content.db.build", "content.db.build-wal", "content.db.build-shm", "content.db.build-journal"}) {
                const auto Path = QDir(data_).filePath(QString::fromLatin1(Name));
                if (QFileInfo::exists(Path) && !QFile::remove(Path)) Removed = false;
            }
            if (!Removed) return;
            migrating_ = false;
            std::function<void()> Done;
            {
                std::lock_guard Lock(mutex_);
                Done = migrationDone_;
            }
            if (Done) Done();
        }

        // ------------------------------------------------ 작업 스레드
        bool pendingWork(Clock::time_point Now, Clock::time_point& Next) const
        {
            if (refresh_ || rebuild_) return true;
            bool Work = false;
            for (const auto& Item : volumes_) {
                const bool Available = Item->names_ || Item->Walks();
                if (!Available || Item->broken_ || Item->capped_) continue;
                if (!Item->built_ || Item->reconcile_) return true;
                if (!Item->subtrees_.isEmpty()) return true;
                if (Item->keys_.isEmpty() && Item->paths_.isEmpty()) continue;
                if (Item->keys_.size() + Item->paths_.size() >= FlushCount) { Work = true; continue; }
                for (auto It = Item->keys_.cbegin(); It != Item->keys_.cend(); ++It) {
                    const auto Due = Item->Due(It.key(), *It);
                    if (Due <= Now) { Work = true; break; }
                    Next = std::min(Next, Due);
                }
                if (!Item->paths_.isEmpty()) {
                    const auto Due = Item->PathsDue();
                    if (Due <= Now) Work = true;
                    else Next = std::min(Next, Due);
                }
            }
            return Work;
        }

        // 처리할 때가 된 키·경로만 꺼낸다(mutex_). 대기열이 FlushCount 이상이면 모두 꺼낸다.
        static void takeDue(Volume& Item, Clock::time_point Now, QHash<FileKey, bool>& Keys, QStringList& Paths)
        {
            Item.recent_.removeIf([&](const auto& Entry) { return Entry.value() + DebounceTime <= Now; });
            const bool All = Item.keys_.size() + Item.paths_.size() >= FlushCount;
            for (auto It = Item.keys_.begin(); It != Item.keys_.end();) {
                if (All || Item.Due(It.key(), *It) <= Now) {
                    Keys.insert(It.key(), It->data_);
                    It = Item.keys_.erase(It);
                } else ++It;
            }
            if (!Item.paths_.isEmpty() && (All || Item.PathsDue() <= Now)) Paths.swap(Item.paths_);
        }

        void run()
        {
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
            const auto Restore = qScopeGuard([] { SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END); });
            if (!QDir().mkpath(folder_)) { failed_ = true; return; }
            removeStaleStores();
            // 저장소를 먼저 열어 이미 완성된 볼륨(기본 파일 세대 ≥ 1)을 안다. 구축 중이던 볼륨은 타이머 없이 연다.
            for (auto& Item : volumes_) {
                if (!openStore(*Item, true)) { failed_ = true; continue; }
                if (store(*Item)->Stats().generation_ && builtKeys_.contains(Item->key_.toLower())) {
                    closeStore(*Item, false);
                    Item->built_ = openStore(*Item, false);
                }
            }
            for (;;) {
                bool Rebuild = false;
                {
                    std::unique_lock Lock(mutex_);
                    for (;;) {
                        if (stop_) break;
                        if (Clock::now() >= extractorDue_) {
                            Lock.unlock();
                            releaseExtractor();
                            Lock.lock();
                            continue;
                        }
                        auto Next = std::min(extractorDue_, Clock::now() + std::chrono::hours(1));
                        if (pendingWork(std::chrono::steady_clock::now(), Next)) break;
                        updateReady();
                        wake_.wait_until(Lock, Next);
                    }
                    if (stop_) break;
                    Rebuild = std::exchange(rebuild_, false);
                    if (std::exchange(refresh_, false) || Rebuild) {
                        // 갱신 요청은 쉬던 볼륨도 다시 맞춘다. 오류 표시는 다시 실패하면 다시 켠다.
                        for (auto& Item : volumes_) { Item->reconcile_ = true; Item->broken_ = false; Item->capped_ = false; }
                        failed_ = false;
                    }
                }
                if (Rebuild) {
                    releaseExtractor();
                    rebuilding_ = true;
                    ready_ = false;
                    {
                        std::lock_guard Lock(mutex_);
                        for (auto& Item : volumes_) Item->searchable_ = false;
                    }
                    ++epoch_;
                    builtKeys_.clear();
                    saveEpoch();
                    for (auto& Item : volumes_) {
                        closeStore(*Item, false);
                        Item->key_ = keyFor(Item->guid_, Item->roots_.front());
                        Item->built_ = false;
                        if (!openStore(*Item, true)) failed_ = true;
                    }
                    removeStaleStores();
                    progress_.done_ = progress_.total_ = 0;
#ifdef HC_CONTENT_SHADOW
                    if (shadow_) shadow_->Reset();
#endif
                }
                for (auto& Item : volumes_) {
                    if (Stopped(stop_)) break;
                    std::shared_ptr<const ContentNames> Names, BeforeSubtrees;
                    QHash<FileKey, bool> Keys;
                    QHash<FileKey, PendingKey> Deferred;
                    QSet<FileKey> Subtrees;
                    QStringList Paths;
                    bool Reconcile;
                    {
                        std::lock_guard Lock(mutex_);
                        Names = Item->names_;
                        Reconcile = Item->reconcile_;
                        if ((!Item->Walks() && !Names) || Item->broken_ || Item->capped_) continue;
                        // 맞추기(Reconcile)는 대기 키를 모두 덮는다. 아니면 처리할 때가 된 것만 꺼내고 나머지는 남겨 둔다.
                        if (Reconcile) Item->keys_.clear();
                        takeDue(*Item, Clock::now(), Keys, Paths);
                        Subtrees.swap(Item->subtrees_);
                        BeforeSubtrees.swap(Item->beforeSubtrees_);
                        Item->applyingSubtrees_ = !Subtrees.isEmpty();
                        if (!Subtrees.isEmpty()) Deferred = Item->keys_;
                        Item->reconcile_ = false;
                    }
                    const auto FinishSubtrees = qScopeGuard([&] {
                        if (Subtrees.isEmpty()) return;
                        std::lock_guard Lock(mutex_);
                        Item->applyingSubtrees_ = false;
                    });
                    if (!store(*Item) && !openStore(*Item, !Item->built_)) {
                        // 열지 못한 볼륨은 다음 갱신 요청까지 쉰다(같은 실패를 되풀이하지 않게).
                        failed_ = true;
                        std::lock_guard Lock(mutex_);
                        Item->broken_ = true;
                        continue;
                    }
                    if (Item->Walks() && (Reconcile || !Names || !Item->built_)) {
                        auto Walked = walk(*Item);
                        if (!Walked) continue;
                        std::lock_guard Lock(mutex_);
                        Item->names_ = Names = Walked;
                    }
                    bool Ok = true;
                    if (props_ && (!Item->cap_ || Reconcile) && !sizeBudget(*Item, Names)) return;
                    if (!Item->built_) {
                        Ok = build(*Item, Names);
                    } else {
                        if (Reconcile) {
                            Ok = reconcile(*Item, Names);
                            Keys.clear();
                        } else if (!Subtrees.isEmpty()) {
                            const auto Add = [&](FileKey Key) {
                                // A subtree update cannot read a file ahead of its write debounce.
                                if (!Keys.contains(Key) && !Deferred.contains(Key)) Keys.insert(Key, false);
                                return !stop_;
                            };
                            // The old view finds files that left scope and the new view
                            // finds files that entered it. Keep any explicit write signal.
                            for (const auto Key : Subtrees) {
                                if ((BeforeSubtrees && !BeforeSubtrees->VisitSubtree(Key, Add, stop_))
                                    || !Names->VisitSubtree(Key, Add, stop_)) { Ok = false; break; }
                            }
                        }
                        if (Ok && !Keys.isEmpty()) Ok = processKeys(*Item, Names, Keys);
                        if (Ok && !Keys.isEmpty()) {
                            const auto Done = Clock::now();
                            std::lock_guard Lock(mutex_);
                            for (auto It = Keys.cbegin(); It != Keys.cend(); ++It) if (It.value()) Item->recent_.insert(It.key(), Done);
                        }
                        if (Ok && !Paths.isEmpty()) Ok = processPaths(*Item, Paths);
                    }
                    if (Ok && props_) {
                        if (!Item->built_ || Item->capped_) continue;
                        const auto Store = store(*Item);
                        Ok = Store && checkpoint(*Item, *Store);
                        if (Item->capped_) continue;
                    }
                    if (Ok) {
                        std::lock_guard Lock(mutex_);
                        if (!Item->searchable_) {
                            Item->searchable_ = true;
                            touch();
                        }
                    } else if (!Stopped(stop_)) {
                        // 쓰기 실패(디스크 부족 등)는 오류로 알리고, 다음 갱신 요청 때 그 볼륨을 다시 맞춘다.
                        failed_ = true;
                        std::lock_guard Lock(mutex_);
                        Item->reconcile_ = true;
                        Item->broken_ = true;
                    }
                }
                if (Stopped(stop_)) break;
                rebuilding_ = false;
                {
                    std::lock_guard Lock(mutex_);
                    updateReady();
                }
                if (ready_ && migrating_) finishMigration();
            }
            for (auto& Item : volumes_) closeStore(*Item, true);
            releaseExtractor();
        }

        void updateReady()
        {
            const bool All = std::all_of(volumes_.begin(), volumes_.end(), [](const auto& Item) { return Item->searchable_; });
            if (All && !ready_) touch();
            ready_ = All && !rebuilding_;
            if (All && !failed_) progress_.done_ = progress_.total_.load();
        }

        Volume* volumeOf(const QString& Path) const
        {
            for (const auto& Item : volumes_)
                if (std::any_of(Item->roots_.begin(), Item->roots_.end(), [&](const QString& Root) { return WithinFolder(Path, Root); }))
                    return Item.get();
            return nullptr;
        }
    };

    // ---------------------------------------------------------------- ContentIndex

    ContentIndex::ContentIndex(const QString& Data, const QJsonObject& Config, const QStringList& IndexedRoots, const QStringList& NameRoots,
        Kind Mode)
        : state_(std::make_shared<State>())
    {
        auto& S = *state_;
        S.props_ = Mode == Kind::Properties;
        if (S.props_) S.buildSlots_ = 1;
        S.data_ = QDir::cleanPath(QDir::fromNativeSeparators(Data));
        const auto Location = QDir::cleanPath(QDir::fromNativeSeparators(Config["location"].toString()));
        S.folder_ = Config["location"].toString().isEmpty() ? S.data_ : Location;
        S.documents_ = Config["office"].toBool();
        S.text_ = Config["text"].toBool(true);
        S.stripHtml_ = Config["stripHtml"].toBool(false);
        S.maxBytes_ = std::clamp(Config["maxFileKb"].toInteger(512), qint64(1), qint64(16384)) * 1024;
        const auto Limit = [](const QJsonValue& Value, qint64 Default) {
            const auto Number = Value.toInteger(Default);
            return uint32_t(ContentPostingLimitValid(Number) ? Number : Default);
        };
        S.updatePostings_ = Limit(Config["updatePostings"], format::UpdatePostingLimit);
        S.buildPostings_ = Limit(Config["buildPostings"], format::BuildPostingLimit);
        // 첫 실행 전환: 설정이 v1(hcko1)이거나 v1 색인 파일이 남아 있으면 새 형식을 다 만든 뒤 v1 파일을 지운다.
        S.migrating_ = !S.props_ && (Config["tokenizer"].toString() != QLatin1String(format::TokenizerName.data(), qsizetype(format::TokenizerName.size()))
            || QFileInfo::exists(QDir(S.data_).filePath("content.db")));
        if (!S.props_) {
            for (const auto& Item : ContentExcludedFolders(Config["exclude"].toVariant().toStringList()))
                (QDir::isAbsolutePath(Item) ? S.excludedPaths_ : S.excludedNames_).append(Item);
        }
        S.revision_ = QRandomGenerator::global()->generate64() | 1;
        S.loadEpoch();
        const auto ConfiguredRoots = Config["roots"].toVariant().toStringList();
        QStringList Names;
        for (const auto& Root : NameRoots) Names.append(QDir::cleanPath(QDir::fromNativeSeparators(Root)));
        for (const auto& Path : ConfiguredRoots.isEmpty() ? IndexedRoots : ConfiguredRoots) {
            const auto Root = QDir::cleanPath(QDir::fromNativeSeparators(Path));
            const auto Guid = VolumeId(Root);
            if (Guid.isEmpty() || S.roots_.contains(Root, Qt::CaseInsensitive)) continue;
            S.roots_.append(Root);
            auto It = std::find_if(S.volumes_.begin(), S.volumes_.end(), [&](const auto& Item) { return !S.props_ && !Item->guid_.compare(Guid, Qt::CaseInsensitive); });
            if (It == S.volumes_.end()) {
                auto Item = std::make_unique<Volume>();
                Item->guid_ = Guid;
                Item->key_ = S.keyFor(Guid, Root);
                It = S.volumes_.insert(S.volumes_.end(), std::move(Item));
            }
            (*It)->roots_.append(Root);
        }
        // 볼륨의 모든 본문 루트를 덮는 이름 색인 루트가 있으면 그 스냅샷을 쓰고, 없으면 그 볼륨은 폴더를 직접 훑는다.
        for (auto& Item : S.volumes_) {
            if (S.props_) {
                // 이름 스냅샷이 없으면 기다린다. 독자적인 폴더 순회는 이름 범위의 제외 규칙을 우회할 수 있다.
                Item->nameRoot_ = Item->roots_.front();
                continue;
            }
            for (const auto& Name : Names) {
                if (std::all_of(Item->roots_.begin(), Item->roots_.end(), [&](const QString& Root) { return WithinFolder(Root, Name); })) {
                    Item->nameRoot_ = Name;
                    break;
                }
            }
        }
#ifdef HC_CONTENT_SHADOW
        if (!S.props_) S.shadow_ = ContentShadow::FromEnvironment(S.folder_);
#endif
        S.started_ = true;
        S.worker_ = std::thread([State = state_.get()] { State->run(); });
    }

    ContentIndex::~ContentIndex() { Stop(); }

    void ContentIndex::Stop()
    {
        auto& S = *state_;
        {
            std::lock_guard Lock(S.mutex_);
            S.stop_ = true;
        }
        S.wake_.notify_all();
        S.prepareReady_.notify_all();
        if (S.worker_.joinable()) S.worker_.join();
        // 작업 스레드가 끝나며 저장소를 닫았다. 다른 ContentIndex가 같은 파일을 열기 전에 남은 저장소도 닫는다.
        for (auto& Item : S.volumes_) S.closeStore(*Item, true);
        S.ready_ = false;
    }

    QString ContentIndex::Folder() const { return state_->folder_; }

    void ContentIndex::SetMigrationDone(std::function<void()> Done)
    {
        std::lock_guard Lock(state_->mutex_);
        state_->migrationDone_ = std::move(Done);
    }

    void ContentIndex::Refresh(bool Rebuild)
    {
        auto& S = *state_;
        {
            std::lock_guard Lock(S.mutex_);
            S.refresh_ = true;
            S.rebuild_ |= Rebuild;
        }
        S.wake_.notify_all();
    }

    void ContentIndex::Changed(const QStringList& Paths, const QList<ContentRelocation>& Relocations)
    {
        auto& S = *state_;
        {
            std::lock_guard Lock(S.mutex_);
            const auto Now = std::chrono::steady_clock::now();
            const auto Add = [&](const QString& Raw) {
                const auto Path = QDir::cleanPath(QDir::fromNativeSeparators(Raw));
                auto* Target = S.volumeOf(Path);
                if (!Target || !Target->Walks()) return;
                if (Target->paths_.isEmpty()) Target->pathsSince_ = Now;
                Target->paths_.append(Path);
                Target->touched_ = Now;
                if (Target->paths_.size() > QueueLimit) { Target->paths_.clear(); Target->reconcile_ = true; }
            };
            for (const auto& Path : Paths) Add(Path);
            for (const auto& Move : Relocations) { Add(Move.from_); Add(Move.to_); }
        }
        S.wake_.notify_all();
    }

    void ContentIndex::NamesChanged(const QString& NameRoot, std::shared_ptr<const ContentNames> Names, const QList<ContentKeyChange>& Changes, bool Rebuilt)
    {
        auto& S = *state_;
        const auto Root = QDir::cleanPath(QDir::fromNativeSeparators(NameRoot));
        {
            std::lock_guard Lock(S.mutex_);
            const auto Now = std::chrono::steady_clock::now();
            for (auto& Item : S.volumes_) {
                if (Item->nameRoot_.compare(Root, Qt::CaseInsensitive)) continue;
                if (!Names) {
                    // 이름 색인을 쓸 수 없게 된 루트(오류)는 폴더 순회로 바꾼다.
                    if (!S.props_) Item->nameRoot_.clear();
                    Item->names_.reset();
                    Item->reconcile_ = true;
                    continue;
                }
                const auto Previous = std::exchange(Item->names_, Names);
                const auto Reconcile = [&] {
                    Item->reconcile_ = true;
                    Item->keys_.clear();
                    Item->subtrees_.clear();
                    Item->beforeSubtrees_.reset();
                };
                if (Rebuilt || !Previous) { Reconcile(); continue; }
                if (Item->reconcile_) continue;
                const auto Overlaps = [&](const QString& Path) {
                    return !Path.isEmpty() && std::any_of(Item->roots_.cbegin(), Item->roots_.cend(), [&](const QString& Root) {
                        return WithinFolder(Path, Root) || WithinFolder(Root, Path);
                    });
                };
                for (const auto& Change : Changes) {
                    if (Change.subtree_) {
                        if (!Overlaps(Previous->SubtreePath(Change.key_)) && !Overlaps(Names->SubtreePath(Change.key_))) continue;
                        Item->subtrees_.insert(Change.key_);
                        if (!Item->beforeSubtrees_) Item->beforeSubtrees_ = Previous;
                    } else {
                        auto It = Item->keys_.find(Change.key_);
                        if (It == Item->keys_.end()) It = Item->keys_.insert(Change.key_, PendingKey{false, false, Now, Now});
                        It->data_ = It->data_ || Change.data_;
                        It->closed_ = Change.closed_;
                        It->last_ = Now;
                    }
                }
                if (Item->keys_.size() + Item->subtrees_.size() > QueueLimit) Reconcile();
            }
        }
        S.wake_.notify_all();
    }

    std::optional<ContentSnapshot> ContentIndex::Snapshot(const SearchRequest& Request, const std::atomic_bool& Cancel,
        std::shared_ptr<std::atomic_bool> CursorCancel) const
    {
        auto& S = *state_;
        const bool AllReady = S.ready_;
        if (S.rebuilding_ || Stopped(Cancel) || Stopped(S.stop_) || (CursorCancel && Stopped(*CursorCancel))) return std::nullopt;
        if (Request.revision_ && Request.revision_ != S.revision_) return std::nullopt;
        QString Query = Request.text_;
        const auto Boundary = TakeBoundary(Query);
        if (NormalizeText(Query).size() < 2) return std::nullopt;
        const auto Scope = QDir::cleanPath(QDir::fromNativeSeparators(Request.scope_));
        const bool Scoped = !Request.scope_.isEmpty();
        auto Snapshot = std::make_shared<ContentSnapshot::State>(std::move(CursorCancel));
        Snapshot->sort_ = Request.sort_;
        Snapshot->descending_ = Request.descending_;
        Snapshot->revision_ = S.revision_;
        for (const auto& Item : S.volumes_) {
            const bool Inside = !Scoped || std::all_of(Item->roots_.begin(), Item->roots_.end(), [&](const QString& Root) { return WithinFolder(Root, Scope); });
            const bool ContainsScope = Scoped && std::any_of(Item->roots_.begin(), Item->roots_.end(), [&](const QString& Root) { return WithinFolder(Scope, Root); });
            const bool Overlaps = Inside || ContainsScope || std::any_of(Item->roots_.begin(), Item->roots_.end(), [&](const QString& Root) { return WithinFolder(Root, Scope); });
            if (!Overlaps) continue;
            if (Scoped && !AllReady && !ContainsScope) return std::nullopt;
            std::shared_ptr<const ContentNames> Names;
            bool SubtreePending;
            {
                std::lock_guard Lock(S.mutex_);
                if (S.rebuilding_) return std::nullopt;
                // 전체 검색에서는 게시된 볼륨만 병합한다. 지정한 범위를 다른 볼륨으로 대체하지 않는다.
                if (!Item->searchable_ || !Item->names_) {
                    if (Scoped || AllReady) return std::nullopt;
                    continue;
                }
                Names = Item->names_;
                SubtreePending = Item->applyingSubtrees_ || !Item->subtrees_.isEmpty();
            }
            ContentFilter Filter;
            if (SubtreePending) {
                // The new name snapshot becomes visible before the old content
                // membership is erased. Apply the live scope during that window.
                Filter = [Names, Scope, Inside, Roots = Item->roots_, ExcludedPaths = S.excludedPaths_,
                    ExcludedNames = S.excludedNames_, Data = S.data_, Store = S.folder_](const CatalogFile& File) {
                    const auto Row = Names->Row(File.key_);
                    return Row && (Inside || WithinFolder(Row->path_, Scope))
                        && State::IncludesPath(Row->path_, Roots, ExcludedPaths, ExcludedNames, Data, Store);
                };
            } else if (!Inside) Filter = [Names, Scope](const CatalogFile& File) {
                const auto Row = Names->Row(File.key_);
                return Row && WithinFolder(Row->path_, Scope);
            };
            auto Source = std::make_shared<ContentSnapshot::State::Source>();
            Source->names_ = Names;
            QElapsedTimer Timer;
            Timer.start();
            {
                std::shared_lock Lock(Item->storeMutex_);
                if (!Item->store_ || S.rebuilding_) return std::nullopt;
                // 정렬은 엔진이 후보마다 비교 함수를 부르지 않도록 순위를 한 번에 받아 정수로 한다(이름 색인 정렬 배열을 한 번 훑음).
                auto Ranks = Names->Ranks(Request.sort_, Request.descending_);
#ifdef HC_CONTENT_TEST_HOOKS
                // 개발 빌드 실측 전용: 정렬 비용을 따로 보려고 파일 키 순서로 둔다.
                if (qEnvironmentVariableIsSet("HC_CONTENT_UNSORTED")) Ranks = {};
#endif
                Source->search_ = Item->store_->Search(Query, Filter, {}, &Cancel, Boundary, Ranks);
            }
#ifdef HC_CONTENT_TEST_HOOKS
            if (qEnvironmentVariableIsSet("HC_CONTENT_TIMING")) {
                // 개발 빌드 실측 전용: 검색 단계 시간과 후보 수만 적는다(질의·경로는 적지 않는다).
                QFile Log(QDir(S.folder_).filePath("content-timing.log"));
                if (Log.open(QIODevice::WriteOnly | QIODevice::Append))
                    Log.write(QStringLiteral("search-ms %1 candidates %2\n").arg(Timer.elapsed())
                        .arg(Source->search_ ? qint64(Source->search_->Page(0, 0, &Cancel).value_or(VolumePage{}).count_) : -1).toLatin1());
            }
#endif
            if (!Source->search_) return std::nullopt;
            const auto First = Source->search_->Page(0, 0, &Cancel);
            if (!First) return std::nullopt;
            Source->candidates_ = First->count_;
            Source->exact_ = !First->approximate_;
            if (Source->exact_) { Source->confirmed_ = First->count_; Source->counted_ = true; }
            Snapshot->sources_.push_back(std::move(Source));
        }
        if (!AllReady && Snapshot->sources_.empty()) return std::nullopt;
#ifdef HC_CONTENT_SHADOW
        if (S.shadow_ && !Scoped) {
            std::vector<FileKey> Keys;
            bool Complete = true;
            for (auto& Source : Snapshot->sources_) {
                const auto All = Source->search_->Page(0, UINT32_MAX, &Cancel);
                if (!All) { Complete = false; break; }
                Keys.insert(Keys.end(), All->rows_.begin(), All->rows_.end());
            }
            std::vector<std::shared_ptr<VolumeStore>> Stores;
            for (auto& Item : S.volumes_) if (auto Store = S.store(*Item)) Stores.push_back(std::move(Store));
            const auto Current = [&Stores](FileKey Key) -> std::optional<ContentKey> {
                for (const auto& Store : Stores) if (auto File = Store->File(Key)) return File->content_;
                return std::nullopt;
            };
            if (Complete) S.shadow_->Compare(Query, Boundary, Keys, Current);
        }
#endif
        ContentSnapshot Result;
        Result.state_ = std::move(Snapshot);
        return Result;
    }

    std::optional<SearchPage> ContentIndex::Search(const SearchRequest& Request, const std::atomic_bool& Cancel) const
    {
        auto Snapshot = this->Snapshot(Request, Cancel);
        if (!Snapshot) return std::nullopt;
        return Snapshot->Page(Request.offset_, Request.limit_);
    }

    SnippetRow ContentIndex::Snippet(const meta::FileKey& File, const QueryPlan& Plan, const std::atomic_bool& Cancel) const
    {
        auto& S = *state_;
        auto* Volume = S.volumeOf(File.path_);
        if (Cancel || !Volume || S.props_ || File.fileId_.size() != sizeof(FileKey)) return {};
        FileKey Id;
        std::memcpy(&Id, File.fileId_.data(), sizeof(Id));
        std::shared_ptr<const ContentNames> Names;
        quint64 Revision;
        const auto Available = [&] {
            return Volume->searchable_ && !Volume->broken_ && !S.stop_ && !S.rebuilding_ && !Volume->reconcile_
                && !Volume->keys_.contains(Id) && !Volume->applyingSubtrees_ && Volume->subtrees_.empty();
        };
        {
            std::lock_guard Lock(S.mutex_);
            if (!Available()) return {};
            Names = Volume->names_;
            Revision = S.revision_;
        }
        if (!Names) return {};
        const auto Row = Names->Row(Id);
        if (!Row || Row->path_ != File.path_ || Row->size_ != quint64(File.rev_.size_)
            || Row->modified_ != quint64(File.rev_.mtime_) || !S.candidate(*Row)) return {};
        const auto Store = S.store(*Volume);
        if (!Store || VolumeId(File.path_.left(3)) != Volume->guid_) return {};
        const auto Text = Store->ReadBody(Id, Row->size_, Row->modified_, Cancel);
        if (!Text) return {};
        auto Result = Excerpt(*Text, Plan, Cancel);
        std::lock_guard Lock(S.mutex_);
        if (!Available() || Names != Volume->names_ || Revision != S.revision_ || Cancel) return {};
        return Result;
    }

    meta::ReadResult ContentIndex::Properties(const meta::FileKey& File, const QStringList& Fields) const
    {
        auto& S = *state_;
        meta::ReadResult Result{meta::ReadState::Miss, File};
        auto* Volume = S.volumeOf(File.path_);
        if (!Volume) { Result.errorCode_ = "outside"; return Result; }
        if (!S.props_ || File.fileId_.size() != sizeof(FileKey)) return Result;
        FileKey Id;
        std::memcpy(&Id, File.fileId_.data(), sizeof(Id));
        std::shared_ptr<const ContentNames> Names;
        {
            std::lock_guard Lock(S.mutex_);
            if (Volume->capped_) { Result.errorCode_ = "size-limit"; return Result; }
            if (!Volume->searchable_ || Volume->broken_ || S.stop_ || S.rebuilding_ || Volume->reconcile_
                || Volume->keys_.contains(Id) || Volume->applyingSubtrees_ || !Volume->subtrees_.empty()) return Result;
            Names = Volume->names_;
            Result.generation_ = S.revision_;
        }
        if (!Names) return Result;
        const auto Row = Names->Row(Id);
        if (!Row || Row->path_ != File.path_ || !S.candidate(*Row)) { Result.errorCode_ = "outside"; return Result; }
        for (const auto& Field : Fields)
            if (!props::Stored(Field)) { Result.errorCode_ = "not-stored"; return Result; }
        const auto Store = S.store(*Volume);
        if (!Store || VolumeId(File.path_.left(3)) != Volume->guid_) return Result;
        const auto Bytes = Store->CommittedProps(Id);
        const auto Record = Bytes ? props::Decode(*Bytes) : std::nullopt;
        if (!Record || Record->truncated_) return Result;
        auto Current = Record->file_;
        Current.path_ = File.path_;
        if (Current != File) { Result.state_ = meta::ReadState::Stale; return Result; }
        {
            std::lock_guard Lock(S.mutex_);
            if (Names != Volume->names_ || Result.generation_ != S.revision_ || S.rebuilding_ || S.stop_ || Volume->capped_) return Result;
        }
        Result.state_ = meta::ReadState::Hit;
        for (const auto& Field : Fields)
            if (Record->fields_.contains(Field)) Result.fields_.insert(Field, Record->fields_.value(Field));
        return Result;
    }

    QJsonObject ContentIndex::Status() const
    {
        auto& S = *state_;
        qint64 Files = 0, Documents = 0, Failed = 0, Truncated = 0, Bytes = 0;
        bool Deferred = false;
        // 개발 빌드 실측 전용(HC_CONTENT_MEASURE): 엔진 세대·델타 레코드·저널 크기(저널 압축 전후 비교용).
        quint64 Generation = 0, DeltaRecords = 0, JournalBytes = 0, ActiveBytes = 0, DeltaPostings = 0, BasePostings = 0, BaseBytes = 0;
        quint64 RunBytes = 0, LiveJournalBytes = 0, CompactWritten = 0, NextCompact = 0;
        for (const auto& Item : S.volumes_) {
            std::shared_lock Lock(Item->storeMutex_);
            if (!Item->store_) continue;
            const auto Stats = Item->store_->Stats();
            Files += qint64(Stats.catalog_.files_);
            Documents += qint64(Stats.catalog_.documents_);
            Failed += qint64(Stats.catalog_.failed_);
            Truncated += qint64(Stats.catalog_.truncated_);
            Bytes += qint64(Stats.baseBytes_ + Stats.journalBytes_);
            Deferred |= Stats.foldDeferredForSpace_;
            Generation = std::max<quint64>(Generation, Stats.generation_);
            DeltaRecords += Stats.deltaRecords_;
            JournalBytes += Stats.journalBytes_;
            ActiveBytes += Stats.activeRecordBytes_;
            DeltaPostings += Stats.deltaPostings_;
            BasePostings += Stats.basePostings_;
            BaseBytes += Stats.baseBytes_;
            RunBytes += Stats.runBytes_;
            LiveJournalBytes += Stats.liveJournalBytes_;
            CompactWritten += Stats.compactBytesWritten_;
            NextCompact += Stats.nextCompactBytes_;
        }
        QJsonObject Result{{"state", S.failed_ ? "error" : S.ready_ ? "ready" : "building"}, {"roots", S.roots_.size()},
            {"documents", Documents}, {"files", Files}, {"failed", Failed}, {"truncated", Truncated},
            {"updatedMs", S.updatedMs_.load()}, {"bytes", Bytes}, {"folder", S.folder_}, {"format", "v2"}};
        if (S.props_ && std::any_of(S.volumes_.begin(), S.volumes_.end(), [](const auto& V) { return V->capped_.load(); }))
            Result.insert("state", "size-limit");
        if (!S.props_) {
            QJsonArray Volumes;
            std::lock_guard Lock(S.mutex_);
            for (const auto& Item : S.volumes_) {
                const bool Ready = Item->searchable_ && Item->names_ && !S.rebuilding_;
                Volumes.append(QJsonObject{{"root",Item->roots_.front()},{"state",Ready ? "ready" : "building"}});
            }
            Result.insert("volumes",Volumes);
        }
        if (S.migrating_) Result.insert("migrating", true);
        if (Deferred) Result.insert("foldDeferred", true);
#ifdef HC_CONTENT_SHADOW
        if (S.shadow_) Result.insert("shadow", QJsonObject{{"queries", qint64(S.shadow_->Queries())}, {"mismatches", qint64(S.shadow_->Mismatches())},
            {"stale", qint64(S.shadow_->Stale())}, {"unjudged", qint64(S.shadow_->Unjudged())}});
#endif
#ifdef HC_CONTENT_TEST_HOOKS
        if (qEnvironmentVariableIsSet("HC_CONTENT_MEASURE")) {
            Result.insert("measure", S.measureJson());
            Result.insert("engine", QJsonObject{{"generation", qint64(Generation)}, {"deltaRecords", qint64(DeltaRecords)},
                {"journalBytes", qint64(JournalBytes)}, {"activeRecordBytes", qint64(ActiveBytes)}, {"deltaPostings", qint64(DeltaPostings)},
                {"basePostings", qint64(BasePostings)}, {"baseBytes", qint64(BaseBytes)}, {"runBytes", qint64(RunBytes)},
                {"liveJournalBytes", qint64(LiveJournalBytes)}, {"compactBytesWritten", qint64(CompactWritten)}, {"nextCompactBytes", qint64(NextCompact)}});
        }
#endif
#ifdef HC_CONTENT_TEST_HOOKS
        Result.insert("peakPrepareEstimate", qint64(S.peakPreparing_.load()));
#endif
        if (!S.ready_) Result.insert("progress", QJsonObject{{"done", qint64(S.progress_.done_.load())}, {"total", qint64(S.progress_.total_.load())}});
        return Result;
    }

    bool ContentIndex::Relocate(const QString& Location, bool Move)
    {
        auto& S = *state_;
        const auto Target = QDir::cleanPath(QDir::fromNativeSeparators(Location));
        Stop();
        if (!Target.compare(S.folder_, Qt::CaseInsensitive)) return true;
        if (Target.size() < 3 || !Target[0].isLetter() || Target.mid(1, 2) != ":/" || !QDir().mkpath(Target)) return false;
        // 옮길 파일: 본문 색인 v2 저장소 파일과 세대 상태 파일. 병합 임시 파일은 옮기지 않고 지운다.
        static const QRegularExpression Owned(QStringLiteral(R"(\A(?:vol-\{[0-9a-f-]{36}\}-[0-9a-f]{16}(?:-c[0-9]+\.hcci|\.hccj)|content-state\.json)\z)"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression Scratch(QStringLiteral(R"(\Avol-\{[0-9a-f-]{36}\}-[0-9a-f]{16}\.(?:fold-(?:base|delta|pos)|hccj\.swap)-[0-9a-z]{6}\z)"),
            QRegularExpression::CaseInsensitiveOption);
        const QDir From(S.folder_), To(Target);
        QStringList Files, Copied;
        for (const auto& Name : From.entryList(QDir::Files | QDir::Hidden | QDir::NoSymLinks)) {
            if (Owned.match(Name).hasMatch()) Files.append(Name);
            else if (Scratch.match(Name).hasMatch()) QFile::remove(From.filePath(Name));
        }
        if (Move) {
            for (const auto& Name : Files) {
                const auto Destination = To.filePath(Name);
                if (QFileInfo::exists(Destination)) QFile::remove(Destination);
                if (!QFile::copy(From.filePath(Name), Destination) || QFileInfo(Destination).size() != QFileInfo(From.filePath(Name)).size()) {
                    for (const auto& Done : Copied) QFile::remove(To.filePath(Done));
                    QFile::remove(Destination);
                    return false;
                }
                Copied.append(Name);
            }
        }
        // 아직 매핑한 검색 커서가 있으면 지우지 못한 파일이 남는다. 그 파일은 새 위치의 색인과 무관하다.
        for (const auto& Name : Files) QFile::remove(From.filePath(Name));
        return true;
    }
}
