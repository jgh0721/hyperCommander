#include "stdafx.h"
#include "contentOracle.hpp"
#include "contentMemoryIndex.hpp"

/// 모듈
#include "content/hangulTokenizer.hpp"
#include "content/textNormalize.hpp"
#include "content/contentSegmentReader.hpp"
#include "content/contentSegmentMerge.hpp"
#include "content/contentSegmentWriter.hpp"
#include "content/volumeStore.hpp"
#include "commonLibs/win/cngSha256.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/sqlite/sqliteRuntime.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QElapsedTimer>
#include <QDir>
#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QThread>
#include <algorithm>
#include <array>
#include <climits>
#include <condition_variable>
#include <deque>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <windows.h>
#include <psapi.h>

namespace hc::index::content::bench
{
    namespace
    {
        using Db = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
        using Stmt = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
        constexpr int Repetitions = 5;
        constexpr int PageSize = 100;

        Db openDb(const QString& Path, int Flags)
        {
            Db Result(nullptr, sqlite3_close);
            if (!hc::sqlite::Runtime::Load()) return Result;
            sqlite3* Raw = nullptr;
            const auto Status = sqlite3_open_v2(Path.toUtf8().constData(), &Raw, Flags, nullptr);
            Result.reset(Raw);
            if (Status != SQLITE_OK || !RegisterHangulTokenizer(Raw)
                || sqlite3_exec(Raw, "PRAGMA cache_size=-8192; PRAGMA mmap_size=0", nullptr, nullptr, nullptr) != SQLITE_OK)
                Result.reset();
            return Result;
        }

        bool exec(sqlite3* Db, const char* Sql)
        {
            return sqlite3_exec(Db, Sql, nullptr, nullptr, nullptr) == SQLITE_OK;
        }

        Stmt prepare(sqlite3* Db, const char* Sql)
        {
            sqlite3_stmt* Raw = nullptr;
            sqlite3_prepare_v2(Db, Sql, -1, &Raw, nullptr);
            return Stmt(Raw, sqlite3_finalize);
        }

        bool bind(sqlite3_stmt* Stmt, int Slot, QByteArrayView Value)
        {
            return Value.size() <= INT_MAX
                && sqlite3_bind_text(Stmt, Slot, Value.data(), int(Value.size()), SQLITE_TRANSIENT) == SQLITE_OK;
        }

        double milliseconds(const QElapsedTimer& Timer) { return Timer.nsecsElapsed() / 1e6; }

        QJsonObject memory()
        {
            PROCESS_MEMORY_COUNTERS_EX Info{};
            if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Info), sizeof(Info)))
                return {};
            return {{"privateBytes", qint64(Info.PrivateUsage)}, {"peakPrivateBytes", qint64(Info.PeakPagefileUsage)},
                {"workingSetBytes", qint64(Info.WorkingSetSize)}, {"peakWorkingSetBytes", qint64(Info.PeakWorkingSetSize)}};
        }

        quint64 writtenBytes()
        {
            IO_COUNTERS Info{};
            return GetProcessIoCounters(GetCurrentProcess(), &Info) ? Info.WriteTransferCount : 0;
        }

        bool emitJson(QFile& Output, const QJsonObject& Object)
        {
            const auto Line = QJsonDocument(Object).toJson(QJsonDocument::Compact) + '\n';
            return Output.write(Line) == Line.size();
        }

        bool sampleMatch(const VolumePage& Page, std::span<const quint32> Expected)
        {
            return !Page.approximate_ && std::equal(Page.rows_.begin(), Page.rows_.end(), Expected.begin(), Expected.end(),
                [](FileKey Key, quint32 Id) { return Key == FileKey{Id, 1}; });
        }

        bool loadDocuments(const QString& Source, const Document& Add)
        {
            if (Source != "-") return ReadPack(Source, Add);
            const auto Corpus = LoadCorpus();
            if (!Corpus) return false;
            for (qsizetype I = 0; I < Corpus->documents_.size(); ++I) {
                const auto Body = Corpus->documents_[I].toUtf8();
                const auto Name = QByteArray::number(1'000'000 + I);
                if (!Add(quint32(I + 1), Name, Body.size(), Body)) return false;
            }
            return true;
        }

        std::optional<Answers> scan(const QString& Source, const QStringList& Queries)
        {
            if (Source != "-") return PackOracle(Source, Queries);
            const auto Corpus = LoadCorpus();
            if (!Corpus) return std::nullopt;
            return Oracle(Queries, Corpus->documents_);
        }

        bool build(const QString& Source, const QString& Path, QFile& Output)
        {
            if (QFileInfo::exists(Path)) return false;
            auto Db = openDb(Path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
            if (!Db || !exec(Db.get(), "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;"
                "CREATE TABLE docs(id INTEGER PRIMARY KEY,path TEXT NOT NULL);"
                "CREATE VIRTUAL TABLE terms USING fts5(body, tokenize='hcko1'); BEGIN")) return false;
            const auto Doc = prepare(Db.get(), "INSERT INTO docs VALUES(?1,?2)");
            const auto Terms = prepare(Db.get(), "INSERT INTO terms(rowid,body) VALUES(?1,?2)");
            if (!Doc || !Terms) return false;
            quint32 Count = 0;
            qint64 BodyBytes = 0;
            const auto Writes = writtenBytes();
            QElapsedTimer Timer;
            Timer.start();
            if (!loadDocuments(Source, [&](quint32 Id, QByteArrayView Name, quint64, QByteArrayView Body) {
                auto Text = QString::fromUtf8(Body).normalized(QString::NormalizationForm_C).toCaseFolded().toUtf8();
                if (sqlite3_reset(Doc.get()) != SQLITE_OK || sqlite3_reset(Terms.get()) != SQLITE_OK
                    || sqlite3_bind_int64(Doc.get(), 1, Id) != SQLITE_OK || !bind(Doc.get(), 2, Name)
                    || sqlite3_step(Doc.get()) != SQLITE_DONE
                    || sqlite3_bind_int64(Terms.get(), 1, Id) != SQLITE_OK || !bind(Terms.get(), 2, Text)
                    || sqlite3_step(Terms.get()) != SQLITE_DONE) return false;
                Count = Id;
                BodyBytes += Text.size();
                return Id % 2048 != 0 || exec(Db.get(), "COMMIT; BEGIN");
            }) || !exec(Db.get(), "COMMIT; PRAGMA wal_checkpoint(TRUNCATE)")) return false;
            return emitJson(Output, {{"mode", "fts-build"}, {"documents", qint64(Count)}, {"bodyBytes", BodyBytes},
                {"fileBytes", QFileInfo(Path).size()}, {"writtenBytes", qint64(writtenBytes() - Writes)},
                {"ms", milliseconds(Timer)}, {"memory", memory()}});
        }

        QByteArray phrase(const QString& Query)
        {
            auto Text = Query.normalized(QString::NormalizationForm_C).toCaseFolded();
            return ("\"" + Text.replace("\"", "\"\"") + "\"").toUtf8();
        }

        bool query(const QString& Path, const QStringList& Queries, const Answers* Expected, QFile& Output)
        {
            auto Db = openDb(Path, SQLITE_OPEN_READONLY);
            if (!Db) return false;
            auto First = prepare(Db.get(),
                "SELECT d.id FROM terms t JOIN docs d ON d.id=t.rowid WHERE terms MATCH ?1 ORDER BY d.path LIMIT ?2");
            auto All = prepare(Db.get(), "SELECT rowid FROM terms WHERE terms MATCH ?1 ORDER BY rowid");
            if (!First || !All || sqlite3_bind_int(First.get(), 2, PageSize) != SQLITE_OK) return false;
            for (qsizetype I = 0; I < Queries.size(); ++I) {
                if (Queries[I].isEmpty()) continue;
                const auto Match = phrase(Queries[I]);
                std::array<double, Repetitions> Samples{};
                int PageRows = 0;
                for (auto& Sample : Samples) {
                    sqlite3_reset(First.get());
                    if (!bind(First.get(), 1, Match)) return false;
                    QElapsedTimer Timer;
                    Timer.start();
                    PageRows = 0;
                    int Status;
                    while ((Status = sqlite3_step(First.get())) == SQLITE_ROW) ++PageRows;
                    if (Status != SQLITE_DONE) return false;
                    Sample = milliseconds(Timer);
                }
                std::sort(Samples.begin(), Samples.end());
                QJsonObject Row{{"mode", "fts-query"}, {"query", Queries[I]}, {"pageRows", PageRows}, {"firstPageMs", Samples[Repetitions / 2]}};
                if (Expected) {
                    sqlite3_reset(All.get());
                    if (!bind(All.get(), 1, Match)) return false;
                    Rows Hits;
                    int Status;
                    while ((Status = sqlite3_step(All.get())) == SQLITE_ROW) Hits.push_back(quint32(sqlite3_column_int64(All.get(), 0)));
                    if (Status != SQLITE_DONE) return false;
                    const auto& Truth = (*Expected)[I];
                    Rows Extra, Missing;
                    std::set_difference(Hits.begin(), Hits.end(), Truth.begin(), Truth.end(), std::back_inserter(Extra));
                    std::set_difference(Truth.begin(), Truth.end(), Hits.begin(), Hits.end(), std::back_inserter(Missing));
                    Row.insert("count", qint64(Hits.size()));
                    Row.insert("expected", qint64(Truth.size()));
                    Row.insert("extra", qint64(Extra.size()));
                    Row.insert("missing", qint64(Missing.size()));
                }
                if (!emitJson(Output, Row)) return false;
            }
            return true;
        }

        bool update(const QString& Path, int Limit, QFile& Output)
        {
            auto Db = openDb(Path, SQLITE_OPEN_READWRITE);
            if (!Db || Limit <= 0 || !exec(Db.get(), "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL")) return false;
            auto Max = prepare(Db.get(), "SELECT max(id) FROM docs");
            auto Change = prepare(Db.get(), "UPDATE terms SET body=body || ' benchmark-update' WHERE rowid=?1");
            if (!Max || !Change || sqlite3_step(Max.get()) != SQLITE_ROW) return false;
            Limit = int(std::min<sqlite3_int64>(Limit, sqlite3_column_int64(Max.get(), 0)));
            Max.reset();
            if (!Limit) return false;
            const auto Writes = writtenBytes();
            std::vector<double> Samples;
            Samples.reserve(Limit);
            for (int Id = 1; Id <= Limit; ++Id) {
                QElapsedTimer Timer;
                Timer.start();
                if (sqlite3_reset(Change.get()) != SQLITE_OK || sqlite3_bind_int(Change.get(), 1, Id) != SQLITE_OK
                    || sqlite3_step(Change.get()) != SQLITE_DONE) return false;
                Samples.push_back(milliseconds(Timer));
            }
            std::sort(Samples.begin(), Samples.end());
            return emitJson(Output, {{"mode", "fts-update"}, {"documents", Limit}, {"p50Ms", Samples[Limit / 2]},
                {"p95Ms", Samples[(size_t(Limit) * 95 - 1) / 100]}, {"writtenBytes", qint64(writtenBytes() - Writes)}});
        }

        bool fold(const QString& Path, QFile& Output)
        {
            auto Db = openDb(Path, SQLITE_OPEN_READWRITE);
            if (!Db) return false;
            QElapsedTimer Timer;
            const auto Writes = writtenBytes();
            Timer.start();
            if (!exec(Db.get(), "INSERT INTO terms(terms) VALUES('optimize'); PRAGMA wal_checkpoint(TRUNCATE)")) return false;
            return emitJson(Output, {{"mode", "fts-fold"}, {"ms", milliseconds(Timer)},
                {"writtenBytes", qint64(writtenBytes() - Writes)}, {"fileBytes", QFileInfo(Path).size()}, {"memory", memory()}});
        }

        bool queryMemory(const QString& Source, QFile& Output)
        {
            const auto Fixture = Source == "-" ? LoadCorpus() : std::nullopt;
            const auto Set = Fixture ? Fixture->queries_ : LoadQueries().value_or(QStringList{});
            const auto Expected = scan(Source, Set);
            if (Set.isEmpty() || !Expected) return false;

            std::vector<QueryPlan> Plans;
            for (const auto& Text : Set) Plans.push_back(PlanQuery(Text));
            Answers Actual(Plans.size());
            MemoryIndex Index;
            uint32_t Offset = 1;
            qint64 BodyBytes = 0, Tokens = 0, InitialTokens = 0, PositionTokens = 0, Positions = 0, PostingRows = 0;
            QElapsedTimer Timer;
            Timer.start();
            const auto Execute = [&] {
                Index.Seal();
                for (size_t I = 0; I < Plans.size(); ++I) {
                    const auto Hits = FindCandidates(Index, Plans[I]);
                    if (!Hits) return false;
                    const auto Page = VerifyPage(Index, Plans[I], *Hits, 0, Index.DocumentCount() + 1);
                    if (!Page || Page->approximate_) return false;
                    for (auto Id : Page->rows_) Actual[I].push_back(Offset + Id);
                }
                Offset += Index.DocumentCount();
                Tokens += Index.Tokens();
                InitialTokens += Index.InitialTokens();
                PositionTokens += Index.PositionTokens();
                Positions += Index.PositionBytes();
                PostingRows += Index.PostingRows();
                Index = MemoryIndex{};
                return true;
            };
            if (!loadDocuments(Source, [&](quint32, QByteArrayView, quint64, QByteArrayView Body) {
                auto Normalized = NormalizeText(QString::fromUtf8(Body));
                BodyBytes += Normalized.toUtf8().size();
                Index.Add(std::move(Normalized));
                // 표본 전체를 사설 메모리에 두지 않고 같은 문서 번호 순으로 작은 색인을 검증한다.
                return Index.PostingRows() < 1'000'000 || Execute();
            }) || !Execute()) return false;
            qint64 Differences = 0;
            for (size_t I = 0; I < Plans.size(); ++I) {
                const auto& Truth = (*Expected)[I];
                const bool Match = Actual[I] == Truth;
                Differences += !Match;
                if (!emitJson(Output, {{"mode", "memory-query"}, {"query", Set[qsizetype(I)]},
                    {"count", qint64(Actual[I].size())}, {"expected", qint64(Truth.size())}, {"match", Match}})) return false;
            }
            return emitJson(Output, {{"mode", "memory-query-summary"}, {"documents", qint64(Offset - 1)},
                {"bodyBytes", BodyBytes}, {"tokens", Tokens}, {"initialTokens", InitialTokens},
                {"positionTokens", PositionTokens}, {"positionVarintBytes", Positions}, {"postingRows", PostingRows}, {"differences", Differences},
                {"ms", milliseconds(Timer)}, {"memory", memory()}}) && Differences == 0;
        }

        bool buildSegment(const QString& Source, const QString& Path, QFile& Output)
        {
            const QFileInfo Info(Path);
            if (Info.exists()) return false;
            QElapsedTimer Timer;
            Timer.start();
            const auto Before = memory();
            const auto Writes = writtenBytes();
            std::unique_ptr<ContentSegmentWriter> Writer;
            qint64 BodyBytes = 0, Count = 0;
            const Document Add = [&](quint32 Id, QByteArrayView, quint64, QByteArrayView Body) {
                if (!Writer) Writer = std::make_unique<ContentSegmentWriter>(Info.absolutePath());
                const auto Text = NormalizeText(QString::fromUtf8(Body));
                BodyBytes += Text.toUtf8().size();
                ++Count;
                return Writer->Add(Id, Text);
            };
            if (!(Source == "-" ? loadDocuments(Source, Add) : ReadOrderedPack(Source, Add))
                || !Writer || !Writer->Finish(Path)) return false;
            const auto Bytes = QFileInfo(Path).size();
            return emitJson(Output, {{"mode", "segment-build"}, {"documents", Count}, {"bodyBytes", BodyBytes},
                {"fileBytes", Bytes}, {"ratio", BodyBytes ? double(Bytes) / BodyBytes : 0.0},
                {"postingRows", qint64(Writer->PostingRows())}, {"peakBufferedRows", qint64(Writer->PeakBufferedRows())},
                {"ms", milliseconds(Timer)}, {"writtenBytes", qint64(writtenBytes() - Writes)}, {"before", Before}, {"memory", memory()}});
        }

        bool querySegment(const QString& Path, const QString& Source, QFile& Output)
        {
            const auto Fixture = Source == "-" ? LoadCorpus() : std::nullopt;
            const auto Set = Fixture ? Fixture->queries_ : LoadQueries().value_or(QStringList{});
            if (Set.isEmpty()) return false;
            const auto Expected = Source.isEmpty() ? std::nullopt : scan(Source, Set);
            if (!Source.isEmpty() && !Expected) return false;
            const auto Before = memory();
            ContentSegmentReader Index;
            QElapsedTimer OpenTimer;
            OpenTimer.start();
            if (!Index.Open(Path)) return false;
            if (!emitJson(Output, {{"mode", "segment-open"}, {"ms", milliseconds(OpenTimer)}, {"before", Before}, {"open", memory()}}))
                return false;
            bool Matches = true;
            for (qsizetype I = 0; I < Set.size(); ++I) {
                const auto Plan = PlanQuery(Set[I]);
                std::array<double, Repetitions> CandidatesMs{}, PageMs{};
                QueryPage First;
                for (int Rep = 0; Rep < Repetitions; ++Rep) {
                    QElapsedTimer Timer;
                    Timer.start();
                    const auto Hits = FindCandidates(Index, Plan);
                    if (!Hits) return false;
                    CandidatesMs[Rep] = milliseconds(Timer);
                    const auto Page = VerifyPage(Index, Plan, *Hits, 0, PageSize);
                    if (!Page) return false;
                    PageMs[Rep] = milliseconds(Timer);
                    First = *Page;
                }
                std::sort(CandidatesMs.begin(), CandidatesMs.end());
                std::sort(PageMs.begin(), PageMs.end());
                QJsonObject Row{{"mode", "segment-query"}, {"query", Set[I]}, {"pageRows", qint64(First.rows_.size())},
                    {"candidatesMs", CandidatesMs[Repetitions / 2]}, {"firstPageMs", PageMs[Repetitions / 2]}};
                if (Expected) {
                    const auto Hits = FindCandidates(Index, Plan);
                    if (!Hits) return false;
                    const auto Page = VerifyPage(Index, Plan, *Hits, 0, UINT32_MAX);
                    if (!Page || Page->approximate_) return false;
                    Rows Actual;
                    for (auto Document : Page->rows_) {
                        const auto Id = Index.ContentOf(Document);
                        if (!Id) return false;
                        Actual.push_back(*Id);
                    }
                    std::sort(Actual.begin(), Actual.end());
                    const auto Match = Actual == (*Expected)[I];
                    Matches &= Match;
                    Row.insert("count", qint64(Actual.size()));
                    Row.insert("expected", qint64((*Expected)[I].size()));
                    Row.insert("match", Match);
                }
                if (!emitJson(Output, Row)) return false;
            }
            return Matches && emitJson(Output, {{"mode", "segment-query-memory"}, {"memory", memory()}});
        }

        bool volumeUpdate(const QString& Source, const QString& Workspace, QFile& Output)
        {
            QTemporaryDir Folder(QDir(Workspace).filePath("volume-update-XXXXXX"));
            if (!Folder.isValid()) return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            std::vector<double> UpsertTimes, CommitTimes;
            quint64 ExpectedCount = 0;
            qint64 Bytes = 0;
            {
                VolumeStore Store(Folder.path(), "vol-update", Options);
                if (!Store.Open()) return false;
                if (!ReadPack(Source, [&](quint32 Id, QByteArrayView, quint64 Size, QByteArrayView Raw) {
                    if (Id % 587 || CommitTimes.size() == 200) return true;
                    ContentKey Key;
                    Key.originalBytes_ = Raw.size();
                    Key.extractor_ = Key.version_ = 1;
                    if (!crypto::CngSha256::Hash(Raw.data(), size_t(Raw.size()), Key.sha256_)) return false;
                    auto Text = NormalizeText(QString::fromUtf8(Raw));
                    QElapsedTimer Timer;
                    Timer.start();
                    if (!Store.Upsert({Id, 1}, {Size, 10}, Key, std::move(Text))) return false;
                    UpsertTimes.push_back(milliseconds(Timer));
                    Timer.restart();
                    if (!Store.Commit(ContentCursor{1, ++ExpectedCount})) return false;
                    CommitTimes.push_back(milliseconds(Timer));
                    return true;
                }) || CommitTimes.empty()) return false;
                Bytes = Store.Stats().journalBytes_;
            }
            VolumeStore Reopened(Folder.path(), "vol-update", Options);
            if (!Reopened.Open() || Reopened.Cursor().usn_ != ExpectedCount
                || Reopened.Stats().catalog_.documents_ != ExpectedCount) return false;
            std::sort(UpsertTimes.begin(), UpsertTimes.end());
            std::sort(CommitTimes.begin(), CommitTimes.end());
            const auto Median = CommitTimes.size() / 2;
            const auto P95 = (CommitTimes.size() * 95 - 1) / 100;
            return emitJson(Output, {{"mode", "volume-update"}, {"documents", qint64(ExpectedCount)}, {"journalBytes", Bytes},
                {"upsertP50Ms", UpsertTimes[Median]}, {"upsertP95Ms", UpsertTimes[P95]}, {"commitP50Ms", CommitTimes[Median]},
                {"commitP95Ms", CommitTimes[P95]}, {"commitMaxMs", CommitTimes.back()}});
        }

        bool addSampleFile(ContentCatalog& Catalog, quint32 Id, quint64 Size, QByteArrayView Bytes, bool Edited)
        {
            ContentKey Key;
            Key.originalBytes_ = Bytes.size();
            Key.extractor_ = Edited ? 2 : 1;
            // 표본에서 중복 본문도 원래 파일별로 보존한다.
            Key.version_ = Id;
            if (!crypto::CngSha256::Hash(Bytes.data(), size_t(Bytes.size()), Key.sha256_)
                || !Catalog.Add({Key, 0, Id, 0, {}, 0})) return false;
            Catalog.Apply({{Id, 1}, {Size, Edited ? 2u : 1u}, Id, {}});
            return true;
        }

        bool seedVolumeJournal(const QString& Prefix)
        {
            ContentJournal Journal(Prefix + ".hccj");
            return Journal.Open() && Journal.Append(format::RecordKind::SwitchBase, 1, {1, 0}) && Journal.Rewrite({});
        }

        bool seedCatalog(const QString& Prefix, const CatalogSections& CatalogData,
            const std::function<bool(const QString&, std::span<const SegmentStreamSection>)>& Write)
        {
            const std::array Bytes{&CatalogData.files_, &CatalogData.refs_, &CatalogData.contents_, &CatalogData.hashes_, &CatalogData.tomb_};
            std::array<QBuffer, format::CatalogSections.size()> Buffers;
            std::array<SegmentStreamSection, format::CatalogSections.size()> Sections;
            for (size_t I = 0; I < Buffers.size(); ++I) {
                const auto Name = format::CatalogSections[I];
                Buffers[I].setData(*Bytes[I]);
                if (!Buffers[I].open(QIODevice::ReadOnly)) return false;
                Sections[I] = {QByteArray(Name.data(), Name.size()), &Buffers[I]};
            }
            return Write(Prefix + "-c1.hcci", Sections) && seedVolumeJournal(Prefix);
        }

        bool seedFoldVolume(const QString& Source, const QString& RawIndex, const QString& Prefix)
        {
            auto Base = std::make_shared<ContentSegmentReader>();
            if (!Base->Open(RawIndex)) return false;
            ContentCatalog Catalog;
            if (!ReadPack(Source, [&](quint32 Id, QByteArrayView, quint64 Size, QByteArrayView Raw) {
                return addSampleFile(Catalog, Id, Size, Raw, false);
            }) || Catalog.Stats().documents_ != Base->DocumentCount()) return false;
            return seedCatalog(Prefix, Catalog.BuildBase(Base->DocumentCount()), [&](const QString& Path, auto Sections) {
                QSaveFile File(Path);
                return File.open(QIODevice::WriteOnly) && MergeContentSegments(File, format::SectionAlignment,
                    Prefix, std::array{Base}, [](ContentId) { return true; }, Sections) && File.commit();
            });
        }

        QString editedText(QString Text, quint32 Id)
        {
            return Text + QStringLiteral(" benchmark revision %1").arg(Id);
        }

        bool buildFinalVolume(const QString& Source, const QSet<quint32>& Edited, const QString& Prefix)
        {
            ContentCatalog Catalog;
            ContentSegmentWriter Writer(QFileInfo(Prefix).absolutePath());
            DocumentId Count = 0;
            if (!ReadOrderedPack(Source, [&](quint32 Id, QByteArrayView, quint64 Size, QByteArrayView Raw) {
                auto Text = NormalizeText(QString::fromUtf8(Raw));
                const bool Replaced = Edited.contains(Id);
                if (Replaced) Text = editedText(std::move(Text), Id);
                const auto Normalized = Replaced ? Text.toUtf8() : QByteArray{};
                ++Count;
                return addSampleFile(Catalog, Id, Size, Replaced ? QByteArrayView(Normalized) : Raw, Replaced)
                    && Writer.Add(Id, Text);
            })) return false;
            return seedCatalog(Prefix, Catalog.BuildBase(Count), [&](const QString& Path, auto Sections) {
                return Writer.Finish(Path, Sections);
            });
        }

        bool copyVolume(const QDir& Folder, const QString& Source, const QString& Destination)
        {
            const auto BasePath = Folder.filePath(Source + "-c1.hcci");
            const auto CopyPath = Folder.filePath(Destination + "-c1.hcci");
            const auto Linked = CreateHardLinkW(reinterpret_cast<LPCWSTR>(CopyPath.utf16()),
                reinterpret_cast<LPCWSTR>(BasePath.utf16()), nullptr);
            return (Linked || QFile::copy(BasePath, CopyPath))
                && QFile::copy(Folder.filePath(Source + ".hccj"), Folder.filePath(Destination + ".hccj"));
        }

        struct FoldQuery
        {
            double candidates_ = 0, firstPage_ = 0;
            std::vector<FileKey> rows_;
        };

        std::optional<FoldQuery> timeFoldQuery(const VolumeStore& Store, const QString& Query)
        {
            QElapsedTimer Timer;
            Timer.start();
            const auto Search = Store.Search(Query);
            const auto Candidates = milliseconds(Timer);
            auto First = Search ? Search->Page(0, PageSize) : std::nullopt;
            const auto Page = milliseconds(Timer);
            if (!First) return std::nullopt;
            return FoldQuery{Candidates, Page, std::move(First->rows_)};
        }

        bool emitFoldQuery(QFile& Output, const char* Phase, const QString& Query, const FoldQuery& Value)
        {
            return emitJson(Output, {{"mode", "volume-fold-query"}, {"phase", Phase}, {"query", Query},
                {"candidatesMs", Value.candidates_}, {"firstPageMs", Value.firstPage_}, {"rows", qint64(Value.rows_.size())}});
        }

        double median(std::array<double, Repetitions> Values)
        {
            std::sort(Values.begin(), Values.end());
            return Values[Repetitions / 2];
        }

        // 같은 기본 파일의 매핑을 공유하고 실행 순서를 번갈아 시스템 부하의 차이를 줄인다.
        std::optional<std::array<FoldQuery, 2>> measureFoldPair(const VolumeStore& Clean, const VolumeStore& Mixed,
            const QString& Query, QFile& Output, const char* Baseline = "base", const char* Target = "delta")
        {
            const std::array Stores{&Clean, &Mixed};
            if (!timeFoldQuery(Clean, Query) || !timeFoldQuery(Mixed, Query)) return std::nullopt;
            std::array<std::array<double, Repetitions>, 2> Candidates{}, Page{};
            std::array<FoldQuery, 2> Result;
            for (int I = 0; I < Repetitions; ++I) {
                for (int Offset = 0; Offset < 2; ++Offset) {
                    const auto Index = (I + Offset) % 2;
                    auto Value = timeFoldQuery(*Stores[Index], Query);
                    if (!Value) return std::nullopt;
                    Candidates[Index][I] = Value->candidates_;
                    Page[Index][I] = Value->firstPage_;
                    Result[Index].rows_ = std::move(Value->rows_);
                }
            }
            for (size_t I = 0; I < Result.size(); ++I) {
                Result[I].candidates_ = median(Candidates[I]);
                Result[I].firstPage_ = median(Page[I]);
            }
            if (!emitFoldQuery(Output, Baseline, Query, Result[0]) || !emitFoldQuery(Output, Target, Query, Result[1]))
                return std::nullopt;
            return Result;
        }

        const QStringList FoldQueries{"include", "return", "copyright", "sqlite3_prepare", "hypercommander"};

        bool measureIdleVolume(const QString& Folder, QFile& Output)
        {
            const auto Prefix = QDir(Folder).filePath("vol-idle");
            if (!QFileInfo::exists(Prefix + "-c1.hcci")
                || (!QFileInfo::exists(Prefix + ".hccj") && !seedVolumeJournal(Prefix))) return false;
            const auto Baseline = memory();
            VolumeStore Store(Folder, "vol-idle");
            if (!Store.Open()) return false;
            const auto Opened = memory();
            for (const auto& Query : FoldQueries)
                if (!timeFoldQuery(Store, Query)) return false;
            const auto BeforeIdle = timeFoldQuery(Store, FoldQueries.front());
            if (!BeforeIdle) return false;
            if (!Store.Commit()) return false;
            const auto Queried = memory();
            QThread::msleep(8000);
            const auto Idle = memory();
            const auto AfterIdle = timeFoldQuery(Store, FoldQueries.front());
            if (!AfterIdle || AfterIdle->rows_ != BeforeIdle->rows_) return false;
            const auto Stats = Store.Stats();
            return emitJson(Output, {{"mode", "volume-idle"}, {"files", qint64(Stats.catalog_.files_)},
                {"baseBytes", qint64(Stats.baseBytes_)}, {"baseline", Baseline}, {"opened", Opened},
                {"queried", Queried}, {"idle", Idle}, {"idlePrivateIncrease", Idle["privateBytes"].toInteger()
                    - Baseline["privateBytes"].toInteger()}});
        }

        FoldAction legacyFold(const VolumeStats& Stats, uint64_t Now)
        {
            const auto Threshold = Stats.basePostings_ / 10 + (Stats.basePostings_ % 10 != 0);
            const auto Idle = Stats.basePostings_ / 50 + (Stats.basePostings_ % 50 != 0);
            if (Stats.deltaRecords_ && (Stats.deltaPostings_ >= Threshold
                || (Stats.deltaPostings_ >= Idle && Now - Stats.lastBaseFoldSeconds_ >= 12 * 3600)))
                return FoldAction::MergeBase;
            if (Stats.deltaRecords_ >= 10) return FoldAction::CompactJournal;
            if (Stats.journalBytes_ > format::RecordAlignment
                && Stats.activeRecordBytes_ < (Stats.journalBytes_ - format::RecordAlignment + 1) / 2)
                return FoldAction::RewriteJournal;
            return FoldAction::None;
        }

        bool simulateIdleFold(QFile& Output)
        {
            VolumeStats Stats;
            Stats.baseBytes_ = 6'766'247'936;
            Stats.basePostings_ = 1'250'000'000;
            Stats.lastBaseFoldSeconds_ = 1;
            Stats.journalBytes_ = format::RecordAlignment;
            uint64_t Written = 0, Edits = 0;
            unsigned Merges = 0, Compacts = 0, Rewrites = 0;
            const auto Rewrite = [&] {
                ++Rewrites;
                Stats.journalBytes_ = Stats.activeRecordBytes_ + format::RecordAlignment;
                Written += Stats.journalBytes_;
            };
            for (uint64_t Minute = 1; Minute <= 24 * 60; ++Minute) {
                const auto Changed = 1 + Minute % 2;
                Edits += Changed;
                const auto Bytes = Changed * 12 * 1024;
                Stats.activeRecordBytes_ += Bytes;
                Stats.journalBytes_ += Bytes;
                Stats.deltaPostings_ += Changed * 2000;
                ++Stats.deltaRecords_;
                Written += Bytes;
                const auto Now = 1 + Minute * 60;
                switch (legacyFold(Stats, Now)) {
                case FoldAction::MergeBase:
                    ++Merges;
                    Written += Stats.baseBytes_ + Stats.activeRecordBytes_;
                    Stats.deltaRecords_ = 0;
                    Stats.deltaPostings_ = Stats.activeRecordBytes_ = 0;
                    Stats.lastBaseFoldSeconds_ = Now;
                    Rewrite();
                    break;
                case FoldAction::CompactJournal:
                    ++Compacts;
                    // 압축 결과는 활성 크기로 놓고 임시 구역, 임시 이미지, 저널을 각각 한 번씩 기록한다고 본다.
                    Written += 3 * Stats.activeRecordBytes_;
                    Stats.journalBytes_ += Stats.activeRecordBytes_;
                    Stats.deltaRecords_ = 1;
                    if (Stats.journalBytes_ - Stats.activeRecordBytes_ - format::RecordAlignment
                        > (Stats.journalBytes_ - format::RecordAlignment) / 2) Rewrite();
                    break;
                case FoldAction::RewriteJournal:
                    Rewrite();
                    break;
                case FoldAction::None:
                    break;
                default:
                    return false;
                }
            }
            const auto Ratio = double(Written) / Stats.baseBytes_;
            return emitJson(Output, {{"mode", "idle-fold-simulation"}, {"hours", 24}, {"filesChanged", qint64(Edits)},
                {"baseBytes", qint64(Stats.baseBytes_)}, {"basePostings", qint64(Stats.basePostings_)},
                {"postingRowsPerEdit", 2000}, {"recordBytesPerEdit", 12 * 1024}, {"baseMerges", int(Merges)},
                {"journalCompacts", int(Compacts)}, {"journalRewrites", int(Rewrites)}, {"writtenBytes", qint64(Written)},
                {"writeRatio", Ratio}}) && Merges <= 1 && Ratio <= 1.2;
        }

        bool simulateJournalTiers(bool Legacy, QFile& Output)
        {
            constexpr uint64_t BaseBytes = 6'766'247'936, BasePostings = 1'250'000'000;
            constexpr uint64_t EditBytes = 12 * 1024, EditPostings = 2000;
            constexpr uint32_t Days = 30, Minutes = 1440;
            constexpr auto MarkerBytes = sizeof(format::RecordHeader) + sizeof(format::JournalRun);
            struct SimRun { JournalRunCost cost_; uint64_t journal_; };
            std::vector<SimRun> Runs;
            uint64_t Physical = format::RecordAlignment, Postings = 0, Compacted = 0, LastBase = 1;
            uint64_t Edits = 0, Total = 0, BaseTotal = 0, MaxWithoutBase = 0;
            uint32_t BaseMerges = 0, Compactions = 0, Rewrites = 0, PeakRuns = 0, CapCompactions = 0;
            for (uint32_t Day = 1; Day <= Days; ++Day) {
                uint64_t Written = 0, BaseWritten = 0;
                const auto Apply = [&](uint32_t Files, uint64_t Now) {
                    const auto Bytes = Files * EditBytes;
                    Runs.push_back({{Bytes, Bytes}, Bytes});
                    Postings += Files * EditPostings;
                    Edits += Files;
                    Physical += Bytes;
                    Written += Bytes;
                    PeakRuns = std::max(PeakRuns, uint32_t(Runs.size()));
                    for (;;) {
                        VolumeStats Stats;
                        Stats.baseBytes_ = BaseBytes;
                        Stats.basePostings_ = BasePostings;
                        Stats.lastBaseFoldSeconds_ = LastBase;
                        Stats.deltaRecords_ = uint32_t(Runs.size());
                        Stats.deltaPostings_ = Postings;
                        Stats.liveJournalBytes_ = format::RecordAlignment;
                        Stats.journalBytes_ = Physical;
                        Stats.compactBytesWritten_ = Compacted;
                        std::vector<JournalRunCost> Costs;
                        for (const auto& Run : Runs) {
                            Stats.activeRecordBytes_ += Run.cost_.bytes_;
                            Stats.liveJournalBytes_ += Run.journal_;
                            if (Run.journal_ != Run.cost_.bytes_) Stats.runBytes_ += Run.cost_.bytes_;
                            Costs.push_back(Run.cost_);
                        }
                        Stats.journalBytes_ += Stats.runBytes_;
                        const auto Plan = Legacy ? std::nullopt : ChooseJournalCompaction(Costs);
                        if (Plan) Stats.nextCompactBytes_ = Plan->bytes_;
                        const auto Action = Legacy ? legacyFold(Stats, Now)
                            : ChooseContentFold(Stats, {UINT64_MAX, 600, true, Now});
                        if (Action == FoldAction::None) return true;
                        if (Action == FoldAction::MergeBase) {
                            BaseWritten += BaseBytes + Stats.activeRecordBytes_ + format::RecordAlignment;
                            ++BaseMerges;
                            ++Rewrites;
                            Runs.clear();
                            Physical = format::RecordAlignment;
                            LastBase = Now;
                            Postings = Compacted = 0;
                            return true;
                        }
                        if (Action == FoldAction::RewriteJournal) {
                            ++Rewrites;
                            Physical = Stats.liveJournalBytes_;
                            Written += Physical;
                            if (Legacy) return true;
                        } else if (Action == FoldAction::CompactJournal) {
                            ++Compactions;
                            if (Legacy) {
                                const auto Active = Stats.activeRecordBytes_;
                                Written += 3 * Active;
                                Physical += Active;
                                Runs = {{{Active, Active}, Active}};
                                if (Physical - Active - format::RecordAlignment > (Physical - format::RecordAlignment) / 2) {
                                    ++Rewrites;
                                    Physical = Active + format::RecordAlignment;
                                    Written += Physical;
                                }
                                return true;
                            }
                            if (!Plan) return false;
                            if (Plan->count_ == 2) ++CapCompactions;
                            const auto First = Runs.begin() + Plan->first_;
                            Runs.insert(Runs.erase(First, First + Plan->count_), {{Plan->weight_, Plan->bytes_}, MarkerBytes});
                            // 출력과 최대 40%의 구역 임시 쓰기를 합산한다.
                            Written += Plan->bytes_ + 2 * Plan->bytes_ / 5 + MarkerBytes;
                            Physical += MarkerBytes;
                            Compacted += Plan->bytes_;
                        } else {
                            return false;
                        }
                    }
                };
                for (uint32_t Minute = 1; Minute <= Minutes; ++Minute) {
                    const auto Now = uint64_t((Day - 1) * Minutes + Minute) * 60 + 1;
                    if (!Apply(1 + Minute % 2, Now)) return false;
                    // 5천 건은 12 KiB 기준 32 MiB 저널 예산에 맞춰 두 커밋으로 넣는다.
                    if (Day % 3 == 0 && Minute == Minutes / 2 && (!Apply(2500, Now) || !Apply(2500, Now))) return false;
                }
                Total += Written + BaseWritten;
                BaseTotal += BaseWritten;
                if (!BaseWritten) MaxWithoutBase = std::max(MaxWithoutBase, Written);
                if (!emitJson(Output, {{"mode", "journal-fold-day"}, {"strategy", Legacy ? "e11" : "e12"},
                    {"day", int(Day)}, {"journalWriteBytes", qint64(Written)}, {"baseWriteBytes", qint64(BaseWritten)}})) return false;
            }
            const double Average = double(Total) / Days;
            return emitJson(Output, {{"mode", "journal-fold-simulation"}, {"strategy", Legacy ? "e11" : "e12"},
                {"days", int(Days)}, {"filesChanged", qint64(Edits)}, {"baseMerges", int(BaseMerges)},
                {"journalCompacts", int(Compactions)}, {"capCompacts", int(CapCompactions)}, {"journalRewrites", int(Rewrites)},
                {"peakRecords", int(PeakRuns)}, {"baseWriteBytes", qint64(BaseTotal)}, {"totalWriteBytes", qint64(Total)},
                {"averageDailyBytes", Average}, {"maxDayWithoutBaseBytes", qint64(MaxWithoutBase)}})
                && (Legacy || (Average <= 1e9 && MaxWithoutBase <= 500'000'000 && PeakRuns <= JournalRunLimit));
        }

        bool measureVolumePages(const QString& Folder, QFile& Output)
        {
            constexpr uint32_t Limit = 1024;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            VolumeStore Store(Folder, "vol-clean", Options);
            if (!Store.Open()) return false;
            const auto Reference = Store.Search(u"include");
            const auto Whole = Reference ? Reference->Page(0, UINT32_MAX) : std::nullopt;
            if (!Whole || Whole->approximate_ || Whole->rows_.empty()) return false;
            for (int Run = 0; Run < Repetitions; ++Run) {
                QElapsedTimer Timer;
                Timer.start();
                const auto Search = Store.Search(u"include");
                if (!Search) return false;
                const auto CandidateMs = milliseconds(Timer);
                Timer.restart();
                double FirstPageMs = 0, HalfMs = 0;
                std::vector<FileKey> Rows;
                size_t Offset = 0;
                while (true) {
                    const auto Page = Search->Page(Offset, Limit);
                    if (!Page) return false;
                    if (!Offset) FirstPageMs = milliseconds(Timer);
                    Rows.insert(Rows.end(), Page->rows_.begin(), Page->rows_.end());
                    if (!HalfMs && Rows.size() >= Whole->rows_.size() / 2) HalfMs = milliseconds(Timer);
                    if (Page->rows_.size() < Limit) break;
                    Offset += Limit;
                }
                const auto TotalMs = milliseconds(Timer);
                if (Rows != Whole->rows_ || Search->ExactCount() != std::optional<uint64_t>(Rows.size())) return false;
                if (!emitJson(Output, {{"mode", "volume-pages"}, {"run", Run + 1}, {"rows", qint64(Rows.size())},
                    {"pageSize", int(Limit)}, {"candidatesMs", CandidateMs}, {"firstPageMs", FirstPageMs},
                    {"halfPagesMs", HalfMs}, {"allPagesMs", TotalMs}, {"firstPageMultiple", TotalMs / FirstPageMs},
                    {"differences", 0}})) return false;
            }
            return true;
        }

        bool measureBatchRanks(const QString& Folder, QFile& Output)
        {
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            VolumeStore Store(Folder, "vol-clean", Options);
            if (!Store.Open()) return false;
            QHash<FileKey, quint64> ByKey;
            const auto Count = Store.Stats().catalog_.files_;
            ByKey.reserve(qsizetype(Count));
            for (quint64 I = 1; I <= Count; ++I) ByKey.insert({I, 1}, I * 0x9e3779b97f4a7c15ULL);
            const ContentOrder Order = [&](FileKey A, FileKey B) {
                return std::pair(ByKey.value(A), A) < std::pair(ByKey.value(B), B);
            };
            const ContentRanks Ranks = [&](std::span<const FileKey> Files, std::span<quint64> To) {
                std::transform(Files.begin(), Files.end(), To.begin(), [&](FileKey Key) { return ByKey.value(Key); });
                return true;
            };
            for (const auto& Query : FoldQueries) {
                const auto Search = [&](int Mode) {
                    return Store.Search(Query, {}, Mode == 1 ? Order : ContentOrder{}, nullptr,
                        ContentBoundary::None, Mode == 2 ? Ranks : ContentRanks{});
                };
                std::array<std::array<double, Repetitions>, 3> Candidates{}, Page{};
                for (int I = 0; I < 3; ++I) {
                    const auto Warm = Search(I);
                    if (!Warm || !Warm->Page(0, PageSize)) return false;
                }
                for (int I = 0; I < Repetitions; ++I) {
                    for (int Offset = 0; Offset < 3; ++Offset) {
                        const auto Mode = (I + Offset) % 3;
                        QElapsedTimer Timer;
                        Timer.start();
                        const auto Result = Search(Mode);
                        Candidates[Mode][I] = milliseconds(Timer);
                        if (!Result || !Result->Page(0, PageSize)) return false;
                        Page[Mode][I] = milliseconds(Timer);
                    }
                }
                for (int I = 0; I < 3; ++I) {
                    static constexpr std::array Names{"file-key", "callback", "ranks"};
                    if (!emitJson(Output, {{"mode", "volume-ranks"}, {"phase", Names[I]}, {"query", Query},
                        {"candidatesMs", median(Candidates[I])}, {"firstPageMs", median(Page[I])}})) return false;
                }
            }
            const auto Queries = LoadQueries();
            if (!Queries) return false;
            int Differences = 0;
            for (const auto& Query : *Queries) {
                const auto A = Store.Search(Query, {}, Order);
                const auto B = Store.Search(Query, {}, {}, nullptr, ContentBoundary::None, Ranks);
                const auto Before = A ? A->Page(0, UINT32_MAX) : std::nullopt;
                const auto After = B ? B->Page(0, UINT32_MAX) : std::nullopt;
                if (!Before || !After || Before->approximate_ || After->approximate_) return false;
                Differences += Before->rows_ != After->rows_;
            }
            return emitJson(Output, {{"mode", "volume-ranks-results"}, {"queries", Queries->size()},
                {"differences", Differences}}) && !Differences;
        }

        std::optional<qsizetype> countPageBlocks(const QDir& Root, const QString& Prefix, const std::vector<FileKey>& Keys)
        {
            auto Index = std::make_shared<ContentSegmentReader>();
            ContentCatalog Catalog;
            const auto Path = Root.filePath(Prefix + ".hcci");
            if (!Index->Open(Path) || !Catalog.Open(Index)) return std::nullopt;
            BodyStore Bodies;
            if (!Bodies.Open(Index->Section("docs"), Index->Section("blocks"), Index->Section("body"))) return std::nullopt;
            QSet<ContentId> Matches;
            for (const auto Key : Keys) {
                const auto File = Catalog.File(Key);
                if (!File) return std::nullopt;
                Matches.insert(File->content_);
            }
            QSet<uint32_t> Blocks;
            for (DocumentId Doc = 0; Doc < Bodies.Count(); ++Doc) {
                const auto Body = Bodies.Document(Doc);
                if (!Body) return std::nullopt;
                if (!Matches.remove(Body->content_) || !Body->bytes_) continue;
                auto Bytes = uint64_t(Body->bytes_) + Body->start_;
                for (auto Block = Body->block_; Bytes; ++Block) {
                    const auto Info = Bodies.Block(Block);
                    if (!Info) return std::nullopt;
                    Blocks.insert(Block);
                    Bytes -= std::min<uint64_t>(Bytes, Info->decoded_);
                }
            }
            return Matches.isEmpty() ? std::optional(Blocks.size()) : std::nullopt;
        }

        bool compareVolumeFixture(const QString& Folder, const QString& Mode, QFile& Output, bool Verify)
        {
            const bool Rebuild = Mode == "rebuild";
            if (!Rebuild && Mode != "delta") return false;
            const auto Left = Rebuild ? "vol-new" : "vol-clean";
            const auto Right = Rebuild ? "vol-fold" : "vol-mixed";
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            VolumeStore Baseline(Folder, Left, Options), Tested(Folder, Right, Options);
            if (!Baseline.Open() || !Tested.Open()) return false;
            if (Baseline.Stats().catalog_.files_ != Tested.Stats().catalog_.files_) return false;
            for (const auto& Query : FoldQueries) {
                const auto Timing = measureFoldPair(Baseline, Tested, Query, Output, Rebuild ? "fresh" : "base",
                    Rebuild ? "merged" : "delta");
                if (!Timing) return false;
                const auto& [Anchor, Sample] = *Timing;
                QJsonObject Diff{{"mode", "volume-perf-diff"}, {"comparison", Mode}, {"query", Query},
                    {"candidatesChange", Sample.candidates_ / Anchor.candidates_ - 1},
                    {"firstPageChange", Sample.firstPage_ / Anchor.firstPage_ - 1},
                    {"samePage", Anchor.rows_ == Sample.rows_}};
                if (Rebuild) {
                    const auto FreshBlocks = countPageBlocks(QDir(Folder), "vol-new-c1", Anchor.rows_);
                    const auto MergedBlocks = countPageBlocks(QDir(Folder), "vol-fold-c2", Sample.rows_);
                    if (!FreshBlocks || !MergedBlocks) return false;
                    Diff.insert("freshMatchBlocks", qint64(*FreshBlocks));
                    Diff.insert("mergedMatchBlocks", qint64(*MergedBlocks));
                }
                if (!emitJson(Output, Diff)) return false;
            }
            if (!Verify) return true;
            const auto Queries = LoadQueries();
            if (!Queries) return false;
            VolumeStore Reference(Folder, "vol-new", Options);
            if (!Rebuild && !Reference.Open()) return false;
            const auto& Expected = Rebuild ? Baseline : Reference;
            int Differences = 0;
            for (const auto& Query : *Queries) {
                const auto A = Expected.Search(Query), B = Tested.Search(Query);
                const auto Before = A ? A->Page(0, UINT32_MAX) : std::nullopt;
                const auto After = B ? B->Page(0, UINT32_MAX) : std::nullopt;
                if (!Before || !After || Before->approximate_ || After->approximate_) return false;
                Differences += Before->rows_ != After->rows_;
            }
            return emitJson(Output, {{"mode", "volume-perf-results"}, {"comparison", Mode},
                {"queries", Queries->size()}, {"differences", Differences}}) && Differences == 0;
        }

        struct CandidateCosts
        {
            qint64 dictionaryNs_ = 0, postingsNs_ = 0, positionsNs_ = 0;
            qint64 decodedRows_ = 0, matchedDocuments_ = 0;
        };

        // 검색 엔진의 핫 패스에는 계측 분기를 넣지 않고 같은 계획기의 구역 읽기를 잰다.
        class ProfiledIndex final : public QueryIndex
        {
        public:
            ProfiledIndex(const ContentSegmentReader& Reader, CandidateCosts& Costs) : reader_(Reader), costs_(Costs) {}
            DocumentId DocumentCount() const override { return reader_.DocumentCount(); }
            DocumentId PostingCount(Gram Key) const override
            {
                QElapsedTimer Timer;
                Timer.start();
                const auto Result = reader_.PostingCount(Key);
                costs_.dictionaryNs_ += Timer.nsecsElapsed();
                return Result;
            }
            bool ReadPostings(Gram Key, Postings& Rows) const override
            {
                QElapsedTimer Timer;
                Timer.start();
                const auto Result = reader_.ReadPostings(Key, Rows);
                costs_.postingsNs_ += Timer.nsecsElapsed();
                costs_.decodedRows_ += Rows.size();
                return Result;
            }
            bool ReadPositions(Gram Key, DocumentId Doc, std::vector<uint32_t>& Positions) const override
            {
                QElapsedTimer Timer;
                Timer.start();
                const auto Result = reader_.ReadPositions(Key, Doc, Positions);
                costs_.positionsNs_ += Timer.nsecsElapsed();
                return Result;
            }
            bool VisitKeys(Gram Start, Gram End, const std::function<bool(Gram)>& Visit) const override
            {
                return reader_.VisitKeys(Start, End, Visit);
            }
            std::optional<QString> ReadBody(DocumentId Doc) const override { return reader_.ReadBody(Doc); }
        private:
            const ContentSegmentReader& reader_;
            CandidateCosts& costs_;
        };

        bool profileCandidateFixture(const QString& Folder, QFile& Output)
        {
            const QDir Root(Folder);
            ContentSegmentReader Base;
            ContentJournal Journal(Root.filePath("vol-mixed.hccj"));
            const auto Records = Journal.Open();
            if (!Records || Records->empty() || Records->front().header_.generation_ != 1
                || !Base.Open(Root.filePath("vol-mixed-c1.hcci"))) return false;
            std::vector<std::unique_ptr<ContentSegmentReader>> Deltas;
            for (const auto I : ActiveContentRecords(*Records)) {
                const auto& Record = (*Records)[I];
                auto Delta = std::make_unique<ContentSegmentReader>();
                const bool Opened = Record.run_ ? Delta->Open(Journal.RunPath(Record.run_->file_))
                    : Delta->OpenMapped(Record.mapping_, Record.start_ + sizeof(Record.header_), Record.header_.payloadBytes_,
                        format::RecordAlignment);
                if (!Opened) return false;
                Deltas.push_back(std::move(Delta));
            }
            if (!emitJson(Output, {{"mode", "volume-perf-profile-records"}, {"deltas", qint64(Deltas.size())}})) return false;
            for (const auto& Query : FoldQueries) {
                const auto Plan = PlanQuery(Query);
                const auto Measure = [&](const char* Phase, auto Visit) {
                    QJsonArray Samples;
                    for (int Run = 0; Run <= Repetitions; ++Run) {
                        CandidateCosts Costs;
                        QElapsedTimer Timer;
                        Timer.start();
                        if (!Visit([&](const ContentSegmentReader& Reader) {
                            const auto Found = FindCandidates(ProfiledIndex(Reader, Costs), Plan);
                            if (!Found) return false;
                            Costs.matchedDocuments_ += Found->documents_.size();
                            return true;
                        })) return false;
                        const auto TotalMs = milliseconds(Timer);
                        if (Run) Samples.push_back(QJsonObject{{"planMs", TotalMs}, {"dictionaryMs", Costs.dictionaryNs_ / 1e6},
                            {"postingsMs", Costs.postingsNs_ / 1e6}, {"positionsMs", Costs.positionsNs_ / 1e6},
                            {"decodedRows", Costs.decodedRows_}, {"candidateDocuments", Costs.matchedDocuments_}});
                    }
                    return emitJson(Output, {{"mode", "volume-perf-profile"}, {"phase", Phase}, {"query", Query}, {"samples", Samples}});
                };
                if (!Measure("base", [&](auto Read) { return Read(Base); })
                    || !Measure("delta", [&](auto Read) {
                        return std::all_of(Deltas.cbegin(), Deltas.cend(), [&](const auto& Delta) { return Read(*Delta); });
                    })) return false;
            }
            return true;
        }

        bool checkVolumeOracle(const QString& Source, const QString& Folder, QFile& Output,
            std::initializer_list<ContentBoundary> Boundaries)
        {
            const auto Queries = LoadQueries();
            if (!Queries) return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            VolumeStore Store(Folder, "vol-clean", Options);
            if (!Store.Open()) return false;
            int Differences = 0;
            for (const auto Boundary : Boundaries) {
                const auto Expected = PackOracle(Source, *Queries, Boundary);
                if (!Expected) return false;
                const auto Mode = Boundary == ContentBoundary::WordStart ? "start" : Boundary == ContentBoundary::WordEnd ? "end" : "none";
                for (qsizetype I = 0; I < Queries->size(); ++I) {
                    const auto& Query = Queries->at(I);
                    const auto& Truth = (*Expected)[I];
                    const auto Search = Store.Search(Query, {}, {}, nullptr, Boundary);
                    const auto Page = Search ? Search->Page(0, UINT32_MAX) : std::nullopt;
                    if (!Page || Page->approximate_) return false;
                    const bool Match = sampleMatch(*Page, Truth);
                    Differences += !Match;
                    if (!emitJson(Output, {{"mode", "volume-boundary"}, {"boundary", Mode}, {"query", Query},
                        {"count", qint64(Page->count_)}, {"expected", qint64(Truth.size())}, {"match", Match}})) return false;
                }
                if (!Output.flush()) return false;
            }
            return emitJson(Output, {{"mode", "volume-boundary-results"}, {"queries", Queries->size() * qint64(Boundaries.size())},
                {"documents", qint64(Store.Stats().catalog_.documents_)}, {"differences", Differences}}) && !Differences;
        }

        bool profileUpdateBuffer(const QString& Source, const QString& Workspace, QFile& Output)
        {
            QTemporaryDir Folder(QDir(Workspace).filePath("volume-buffer-XXXXXX"));
            if (!Folder.isValid()) return false;
            const auto Queries = LoadQueries();
            if (!Queries) return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            quint32 Accepted = 0;
            double FlushMs = 0;
            QJsonObject Peak;
            {
                VolumeStore Store(Folder.path(), "vol-buffer", Options);
                if (!Store.Open()) return false;
                if (!ReadPack(Source, [&](quint32 Id, QByteArrayView, quint64 Size, QByteArrayView Raw) {
                    if (FlushMs) return true;
                    ContentKey Key;
                    Key.originalBytes_ = Raw.size();
                    Key.extractor_ = 1;
                    Key.version_ = Id;
                    if (!crypto::CngSha256::Hash(Raw.data(), size_t(Raw.size()), Key.sha256_)) return false;
                    auto Text = NormalizeText(QString::fromUtf8(Raw));
                    QElapsedTimer Timer;
                    Timer.start();
                    if (!Store.Upsert({Id, 1}, {Size, 1}, Key, std::move(Text))) return false;
                    const auto Elapsed = milliseconds(Timer);
                    Accepted = Id;
                    if (Store.Stats().deltaRecords_) FlushMs = Elapsed;
                    return true;
                }) || !FlushMs || !Store.Commit()) return false;
                Peak = memory();
                QStringList Documents;
                if (!ReadPack(Source, [&](quint32 Id, QByteArrayView, quint64, QByteArrayView Raw) {
                    if (Id <= Accepted) Documents.push_back(QString::fromUtf8(Raw));
                    return true;
                })) return false;
                const auto Expected = Oracle(*Queries, Documents);
                int Differences = 0;
                for (qsizetype I = 0; I < Queries->size(); ++I) {
                    const auto Search = Store.Search(Queries->at(I));
                    const auto Page = Search ? Search->Page(0, UINT32_MAX) : std::nullopt;
                    if (!Page || Page->approximate_) return false;
                    const auto& Truth = Expected[I];
                    Differences += !sampleMatch(*Page, Truth);
                }
                if (!emitJson(Output, {{"mode", "volume-buffer-results"}, {"queries", Queries->size()},
                    {"documents", qint64(Accepted)}, {"differences", Differences}}) || Differences) return false;
            }
            ContentJournal Journal(Folder.filePath("vol-buffer.hccj"));
            const auto Records = Journal.Open();
            ContentSegmentReader Index;
            if (!Records || Records->size() < 2) return false;
            const auto& First = (*Records)[1];
            if (!Index.OpenMapped(First.mapping_, First.start_ + sizeof(First.header_), First.header_.payloadBytes_, format::RecordAlignment)
                || !Index.PostingRows()) return false;
            return emitJson(Output, {{"mode", "volume-buffer"}, {"byteLimit", qint64(Options.updateBytes_)},
                {"firstDeltaPostings", qint64(Index.PostingRows())}, {"firstDeltaDocuments", qint64(Index.DocumentCount())},
                {"bytesPerPostingAtLimit", double(Options.updateBytes_) / Index.PostingRows()}, {"upsertWithAutoCommitMs", FlushMs},
                {"memory", Peak}});
        }

        bool measureBuildBudget(const QString& Workspace, uint64_t Count, QFile& Output)
        {
            if (!Count || Count > UINT32_MAX) return false;
            QTemporaryDir Folder(QDir(Workspace).filePath("volume-budget-XXXXXX"));
            if (!Folder.isValid()) return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            Options.updateBytes_ = 70'000'000;
            Options.updateRows_ = Options.buildRows_;
            VolumeStore Store(Folder.path(), "vol-budget", Options);
            if (!Store.Open()) return false;
            const auto Baseline = memory();
            const auto Writes = writtenBytes();
            QElapsedTimer Timer;
            Timer.start();
            for (uint64_t I = 1; I <= Count; ++I) {
                const auto Word = I % 4096 ? QStringLiteral("silver ibis") : QStringLiteral("amber llama");
                auto Body = Word + u' ' + QString::number(I);
                const auto Encoded = Body.toUtf8();
                ContentKey Key;
                Key.originalBytes_ = Encoded.size();
                Key.extractor_ = Key.version_ = 1;
                if (!crypto::CngSha256::Hash(Encoded.data(), size_t(Encoded.size()), Key.sha256_)
                    || !Store.Upsert({I, 1}, {Key.originalBytes_, 1}, Key, std::move(Body))) return false;
                if (I % 250'000 == 0 && (!emitJson(Output, {{"mode", "volume-build-milestone"}, {"files", qint64(I)},
                    {"generation", qint64(Store.Stats().generation_)}, {"ms", milliseconds(Timer)}, {"memory", memory()}}) || !Output.flush()))
                    return false;
            }
            const auto BeforeFinal = memory();
            if (!Store.RebuildBase()) return false;
            const auto Elapsed = milliseconds(Timer);
            const auto After = memory();
            const auto Written = writtenBytes() - Writes;
            const auto Status = Store.Stats();
            const auto Hits = Store.Search(u"amber llama");
            const auto Page = Hits ? Hits->Page(0, UINT32_MAX) : std::nullopt;
            if (!Page || Page->approximate_ || Page->rows_.size() != Count / 4096) return false;
            for (size_t I = 0; I < Page->rows_.size(); ++I)
                if (Page->rows_[I] != FileKey{(I + 1) * 4096, 1}) return false;
            if (Status.catalog_.files_ != Count || Status.catalog_.documents_ != Count || Status.catalog_.contents_ != Count) return false;
            Folder.setAutoRemove(false);
            return emitJson(Output, {{"mode", "volume-build-budget"}, {"files", qint64(Count)}, {"byteLimit", qint64(Options.updateBytes_)},
                {"generations", qint64(Status.generation_)}, {"baseBytes", qint64(Status.baseBytes_)}, {"ms", Elapsed},
                {"writtenBytes", qint64(Written)}, {"writeRatio", double(Written) / Status.baseBytes_},
                {"before", Baseline}, {"beforeFinalFold", BeforeFinal}, {"afterFinalFold", After},
                {"results", qint64(Page->rows_.size())}, {"differences", 0}, {"scratchName", QFileInfo(Folder.path()).fileName()}});
        }

        bool loadSampleInParallel(VolumeStore& Store, const QString& Source, unsigned Threads,
            uint64_t Offset = 0, uint64_t Limit = UINT32_MAX, uint64_t SyntheticDocuments = 0, uint64_t AliasCount = 0,
            uint64_t* Loaded = nullptr)
        {
            struct DocumentJob { quint64 id_, size_; QByteArray raw_; };
            std::deque<DocumentJob> Jobs;
            std::mutex Mutex;
            std::condition_variable JobReady, SpaceReady;
            bool Finished = false, Failed = false;
            std::vector<std::jthread> Workers;
            const auto Stop = [&] {
                {
                    std::lock_guard Lock(Mutex);
                    Finished = true;
                }
                JobReady.notify_all();
            };
            auto WakeOnExit = qScopeGuard(Stop);
            for (unsigned I = 0; I < Threads; ++I) Workers.emplace_back([&] {
                for (;;) {
                    DocumentJob Job;
                    {
                        std::unique_lock Lock(Mutex);
                        JobReady.wait(Lock, [&] { return Finished || Failed || !Jobs.empty(); });
                        if (Failed || Jobs.empty()) return;
                        Job = std::move(Jobs.front());
                        Jobs.pop_front();
                    }
                    SpaceReady.notify_one();
                    ContentKey Key;
                    Key.originalBytes_ = Job.raw_.size();
                    Key.extractor_ = Key.version_ = 1;
                    bool Added = crypto::CngSha256::Hash(Job.raw_.data(), size_t(Job.raw_.size()), Key.sha256_);
                    if (SyntheticDocuments) {
                        // 반복한 표본의 포스팅 규모를 유지한다. 파일 ID는 합성값만 사용한다.
                        std::memcpy(Key.sha256_.data(), &Job.id_, sizeof(Job.id_));
                    }
                    Added = Added && Store.Upsert({Job.id_, 1}, {Job.size_, 1}, Key, NormalizeText(QString::fromUtf8(Job.raw_)));
                    for (uint64_t Alias = Job.id_; Added && Alias <= AliasCount; Alias += SyntheticDocuments)
                        Added = Store.Upsert({SyntheticDocuments + Alias, 1}, {Job.size_, 1}, Key, std::nullopt);
                    if (Added) continue;
                    {
                        std::lock_guard Lock(Mutex);
                        Failed = true;
                    }
                    SpaceReady.notify_all();
                    JobReady.notify_all();
                    return;
                }
            });
            uint64_t Count = 0;
            const auto Read = ReadPack(Source, [&](quint32 Id, QByteArrayView, quint64 Size, QByteArrayView Raw) {
                if (Id > Limit) return true;
                {
                    std::unique_lock Lock(Mutex);
                    SpaceReady.wait(Lock, [&] { return Failed || Jobs.size() < 4 * Threads; });
                    if (Failed) return false;
                    Jobs.push_back({Offset + Id, Size, Raw.toByteArray()});
                    ++Count;
                }
                JobReady.notify_one();
                return true;
            });
            Stop();
            WakeOnExit.dismiss();
            Workers.clear();
            if (Loaded) *Loaded = Count;
            return Read && !Failed;
        }

        bool buildSampleVolume(const QString& Source, const QString& Workspace)
        {
            if (QFileInfo::exists(QDir(Workspace).filePath("vol-clean.hccj"))) return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            Options.updateRows_ = Options.buildRows_;
            Options.updateBytes_ = 70'000'000;
            VolumeStore Store(Workspace, "vol-clean", Options);
            return Store.Open() && loadSampleInParallel(Store, Source, 4) && Store.RebuildBase();
        }

        bool measureScaleBuild(const QString& Source, const QString& Workspace, uint64_t Documents, uint64_t Files, QFile& Output)
        {
            if (!Documents || Documents > UINT32_MAX || Files < Documents || Files > 3 * Documents) return false;
            QTemporaryDir Folder(QDir(Workspace).filePath("volume-scale-XXXXXX"));
            if (!Folder.isValid()) return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            Options.updateBytes_ = 70'000'000;
            Options.updateRows_ = Options.buildRows_;
            VolumeStore Store(Folder.path(), "vol-scale", Options);
            if (!Store.Open()) return false;
            const auto Writes = writtenBytes();
            QElapsedTimer Timer;
            Timer.start();
            for (uint64_t Completed = 0; Completed < Documents;) {
                uint64_t Count;
                if (!loadSampleInParallel(Store, Source, 4, Completed, Documents - Completed, Documents, Files - Documents, &Count)
                    || !Count || !Store.Commit()) return false;
                Completed += Count;
                const auto Stats = Store.Stats();
                if (!emitJson(Output, {{"mode", "scale-build-milestone"}, {"contents", qint64(Completed)},
                    {"files", qint64(Stats.catalog_.files_)}, {"generation", qint64(Stats.generation_)},
                    {"basePostings", qint64(Stats.basePostings_)}, {"deltaPostings", qint64(Stats.deltaPostings_)},
                    {"ms", milliseconds(Timer)}, {"memory", memory()}, {"writtenBytes", qint64(writtenBytes() - Writes)}}
                ) || !Output.flush()) return false;
            }
            const auto IngestMs = milliseconds(Timer);
            if (!Store.RebuildBase()) return false;
            const auto TotalMs = milliseconds(Timer);
            const auto Written = writtenBytes() - Writes;
            const auto Stats = Store.Stats();
            if (Stats.catalog_.files_ != Files || Stats.catalog_.contents_ != Documents || !Stats.baseBytes_ || Stats.deltaRecords_)
                return false;
            return emitJson(Output, {{"mode", "scale-build"}, {"contents", qint64(Documents)}, {"files", qint64(Files)},
                {"generation", qint64(Stats.generation_)}, {"basePostings", qint64(Stats.basePostings_)},
                {"baseBytes", qint64(Stats.baseBytes_)}, {"writtenBytes", qint64(Written)},
                {"writeRatio", double(Written) / Stats.baseBytes_}, {"ingestMs", IngestMs},
                {"mergeMs", TotalMs - IngestMs}, {"totalMs", TotalMs}, {"memory", memory()}});
        }

        bool prepareScaleMerge(const QString& Source, const QString& Workspace, QFile& Output)
        {
            const auto Prefix = QDir(Workspace).filePath("vol-scale");
            if (!QFileInfo::exists(Prefix + "-c1.hcci")
                || (!QFileInfo::exists(Prefix + ".hccj") && !seedVolumeJournal(Prefix)))
                return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            Options.updateRows_ = Options.buildRows_;
            Options.updateBytes_ = 70'000'000;
            VolumeStore Store(Workspace, "vol-scale", Options);
            if (!Store.Open()) return false;
            const auto Base = Store.Stats();
            const auto Threshold = (Base.basePostings_ + 9) / 10;
            if (!Threshold) return false;
            bool Ready = Base.deltaPostings_ >= Threshold;
            uint32_t Id = 0;
            for (int Pass = 0; Pass < 2 && !Ready; ++Pass) {
                if (!ReadPack(Source, [&](quint32, QByteArrayView, quint64 Size, QByteArrayView Raw) {
                    if (Ready) return true;
                    const FileKey File{UINT64_MAX - ++Id, UINT64_MAX};
                    if (Store.File(File)) return true;
                    ContentKey Key;
                    Key.originalBytes_ = Raw.size();
                    Key.extractor_ = UINT32_MAX;
                    Key.version_ = Id;
                    if (!crypto::CngSha256::Hash(Raw.data(), size_t(Raw.size()), Key.sha256_) || Store.HasContent(Key)
                        || !Store.Upsert(File, {Size, 1}, Key, NormalizeText(QString::fromUtf8(Raw)))) return false;
                    if (Id % 128 == 0) Ready = Store.Stats().deltaPostings_ >= Threshold;
                    return true;
                }) || !Store.Commit()) return false;
                Ready = Store.Stats().deltaPostings_ >= Threshold;
            }
            const auto Pending = Store.Stats();
            return emitJson(Output, {{"mode", "scale-merge-input"}, {"baseBytes", qint64(Base.baseBytes_)},
                    {"basePostings", qint64(Base.basePostings_)}, {"deltaPostings", qint64(Pending.deltaPostings_)},
                    {"deltaFraction", double(Pending.deltaPostings_) / Base.basePostings_},
                    {"addedFiles", qint64(Id)}, {"memory", memory()}})
                && Pending.generation_ == Base.generation_ && Pending.deltaPostings_ >= Threshold;
        }

        bool measureScaleMerge(const QString& Workspace, QFile& Output)
        {
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            VolumeStore Store(Workspace, "vol-scale", Options);
            if (!Store.Open()) return false;
            const auto Before = Store.Stats();
            auto Conditions = ReadFoldConditions(Workspace);
            Conditions.idleSeconds_ = 0;
            if (ChooseContentFold(Before, Conditions) != FoldAction::MergeBase) return false;
            QElapsedTimer Timer;
            const auto Writes = writtenBytes();
            const auto BeforeMemory = memory();
            Timer.start();
            if (Store.FoldIfNeeded(Conditions) != FoldAction::MergeBase) return false;
            const auto Ms = milliseconds(Timer);
            const auto After = Store.Stats();
            return After.generation_ == Before.generation_ + 1 && !After.deltaPostings_
                && After.basePostings_ == Before.basePostings_ + Before.deltaPostings_
                && After.catalog_.files_ == Before.catalog_.files_
                && emitJson(Output, {{"mode", "scale-merge"}, {"baseBytes", qint64(Before.baseBytes_)},
                    {"basePostings", qint64(Before.basePostings_)}, {"deltaPostings", qint64(Before.deltaPostings_)},
                    {"deltaFraction", double(Before.deltaPostings_) / Before.basePostings_},
                    {"mergedBytes", qint64(After.baseBytes_)}, {"writtenBytes", qint64(writtenBytes() - Writes)},
                    {"ms", Ms}, {"before", BeforeMemory}, {"memory", memory()}});
        }

        bool measureJournalWorkload(const QString& Source, const QString& Workspace, QFile& Output)
        {
            constexpr uint32_t Changes = 10'000, Batch = 100, Single = 200;
            const QDir Root(Workspace);
            const auto Prefix = Root.filePath("vol-clean");
            if (QFileInfo::exists(Prefix + ".hccj") || !seedVolumeJournal(Prefix) || !copyVolume(Root, "vol-clean", "vol-changed"))
                return false;
            std::vector<CatalogFile> Files;
            {
                auto Index = std::make_shared<ContentSegmentReader>();
                ContentCatalog Catalog;
                if (!Index->Open(Prefix + "-c1.hcci") || !Catalog.Open(Index)) return false;
                Catalog.VisitFiles([&](const CatalogFile& Row) {
                    if (Row.status_.Searchable()) Files.push_back(Row);
                    return Files.size() < Changes + Single;
                });
            }
            if (Files.size() != Changes + Single) return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            VolumeStore Clean(Workspace, "vol-clean", Options), Store(Workspace, "vol-changed", Options);
            if (!Clean.Open() || !Store.Open()) return false;
            const auto Base = Store.Stats();
            uint32_t Peak = 0, Compacts = 0, Rewrites = 0, Done = 0;
            const auto Drain = [&] {
                for (;;) {
                    const auto Action = Store.FoldIfNeeded({UINT64_MAX, 0, false});
                    if (Action == FoldAction::None) return true;
                    if (Action == FoldAction::CompactJournal) ++Compacts;
                    else if (Action == FoldAction::RewriteJournal) ++Rewrites;
                    else return false;
                }
            };
            QElapsedTimer Timer;
            Timer.start();
            const auto Writes = writtenBytes();
            if (!ReadPack(Source, [&](quint32 Id, QByteArrayView, quint64 Size, QByteArrayView Raw) {
                if (Id > Changes) return true;
                ContentKey Key;
                Key.originalBytes_ = Raw.size();
                Key.extractor_ = UINT32_MAX;
                Key.version_ = Id;
                const auto& File = Files[Id - 1];
                if (!crypto::CngSha256::Hash(Raw.data(), size_t(Raw.size()), Key.sha256_)
                    || !Store.Upsert(File.key_, {Size, File.meta_.modified_ + 1}, Key, NormalizeText(QString::fromUtf8(Raw))))
                    return false;
                ++Done;
                if (Id % Batch) return true;
                if (!Store.Commit(ContentCursor{1, Id})) return false;
                Peak = std::max(Peak, Store.Stats().deltaRecords_);
                return Drain();
            }) || Done != Changes) return false;
            const auto Delta = Store.Stats();
            if (Delta.generation_ != Base.generation_ || !Compacts) return false;
            if (!emitJson(Output, {{"mode", "journal-update-summary"}, {"files", int(Done)}, {"batchFiles", int(Batch)},
                {"baseBytes", qint64(Base.baseBytes_)}, {"deltaPostings", qint64(Delta.deltaPostings_)},
                {"deltaFraction", double(Delta.deltaPostings_) / Base.basePostings_},
                {"peakRecords", int(Peak)}, {"endRecords", int(Delta.deltaRecords_)},
                {"compactions", int(Compacts)}, {"standaloneRewrites", int(Rewrites)}, {"journalBytes", qint64(Delta.journalBytes_)},
                {"writtenBytes", qint64(writtenBytes() - Writes)}, {"ms", milliseconds(Timer)}, {"memory", memory()}}) || !Output.flush())
                return false;
            for (const auto& Query : FoldQueries) {
                const auto Pair = measureFoldPair(Clean, Store, Query, Output);
                if (!Pair) return false;
                const auto& [Before, After] = *Pair;
                if (!emitJson(Output, {{"mode", "journal-update-query"}, {"query", Query},
                    {"candidateChange", After.candidates_ / Before.candidates_ - 1},
                    {"firstPageChange", After.firstPage_ / Before.firstPage_ - 1}}) || !Output.flush()) return false;
            }
            std::array<double, Single> Commits;
            for (uint32_t I = 0; I < Single; ++I) {
                const auto Text = QStringLiteral("synthetic single journal update %1").arg(I);
                const auto Encoded = Text.toUtf8();
                ContentKey Key;
                Key.originalBytes_ = Encoded.size();
                Key.extractor_ = UINT32_MAX - 1;
                const auto& File = Files[Changes + I];
                if (!crypto::CngSha256::Hash(Encoded.data(), size_t(Encoded.size()), Key.sha256_)
                    || !Store.Upsert(File.key_, {Key.originalBytes_, File.meta_.modified_ + 1}, Key, Text)) return false;
                Timer.restart();
                if (!Store.Commit(ContentCursor{1, Changes + I + 1})) return false;
                Commits[I] = milliseconds(Timer);
                if (!Drain()) return false;
            }
            std::sort(Commits.begin(), Commits.end());
            return emitJson(Output, {{"mode", "journal-single-commits"}, {"commits", int(Single)},
                {"p50Ms", Commits[Single / 2]}, {"p95Ms", Commits[(Single * 95 - 1) / 100]}, {"maxMs", Commits.back()}});
        }

        bool measureParallelBuild(const QString& Source, const QString& Workspace, QFile& Output)
        {
            const auto Queries = LoadQueries();
            if (!Queries) return false;
            const auto Expected = PackOracle(Source, *Queries);
            if (!Expected) return false;
            const std::array ThreadCounts{1u, 4u, 4u, 1u};
            for (const auto Threads : ThreadCounts) {
                QTemporaryDir Folder(QDir(Workspace).filePath("volume-parallel-XXXXXX"));
                if (!Folder.isValid()) return false;
                VolumeOptions Options;
                Options.commitSeconds_ = 0;
                Options.updateBytes_ = 70'000'000;
                Options.updateRows_ = Options.buildRows_;
                VolumeStore Store(Folder.path(), "vol-parallel", Options);
                if (!Store.Open()) return false;
                QElapsedTimer Timer;
                Timer.start();
                if (!loadSampleInParallel(Store, Source, Threads) || !Store.Commit()) return false;
                const auto Elapsed = milliseconds(Timer);
                const auto Stats = Store.Stats();
                const auto Memory = memory();
                int Differences = 0;
                for (qsizetype I = 0; I < Queries->size(); ++I) {
                    const auto Search = Store.Search(Queries->at(I));
                    const auto Page = Search ? Search->Page(0, UINT32_MAX) : std::nullopt;
                    Differences += !Page || !sampleMatch(*Page, (*Expected)[I]);
                }
                if (!emitJson(Output, {{"mode", "volume-parallel"}, {"threads", int(Threads)},
                    {"documents", qint64(Stats.catalog_.documents_)}, {"ms", Elapsed},
                    {"documentsPerSecond", Stats.catalog_.documents_ * 1000.0 / Elapsed},
                    {"queries", Queries->size()}, {"differences", Differences}, {"memory", Memory}}) || !Output.flush() || Differences)
                    return false;
            }
            return true;
        }

        bool volumeFold(const QString& Source, const QString& RawIndex, const QString& Workspace, QFile& Output,
            bool SaveComparisons = false)
        {
            QTemporaryDir Folder(QDir(Workspace).filePath("volume-fold-XXXXXX"));
            if (!Folder.isValid() || !seedFoldVolume(Source, RawIndex, Folder.filePath("vol-fold"))) return false;
            if (!copyVolume(QDir(Folder.path()), "vol-fold", "vol-clean")) return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            VolumeStore Store(Folder.path(), "vol-fold", Options), Clean(Folder.path(), "vol-clean", Options);
            if (!Store.Open() || !Clean.Open()) return false;
            QSet<quint32> Edited;
            const auto Base = Store.Stats();
            const auto Target = Base.basePostings_ / 10 - Base.basePostings_ / 2000;
            uint64_t Rows = 0, Changes = 0;
            std::vector<Occurrence> Tokens;
            const auto Commit = [&] {
                if (!Store.Commit(ContentCursor{1, Changes})) return false;
                return Store.FoldIfNeeded({UINT64_MAX, 0, true}) != FoldAction::Failed;
            };
            if (!ReadPack(Source, [&](quint32 Id, QByteArrayView, quint64 Size, QByteArrayView Raw) {
                if (Id % 8 || Rows >= Target) return true;
                auto Text = editedText(NormalizeText(QString::fromUtf8(Raw)), Id);
                Tokenize(Text, Tokens);
                std::sort(Tokens.begin(), Tokens.end(), [](const Occurrence& A, const Occurrence& B) { return A.gram_ < B.gram_; });
                const auto Count = uint64_t(std::unique(Tokens.begin(), Tokens.end(), [](const Occurrence& A, const Occurrence& B) {
                    return A.gram_ == B.gram_;
                }) - Tokens.begin());
                if (Count > Target - Rows) return true;
                ContentKey Key;
                const auto Encoded = Text.toUtf8();
                Key.originalBytes_ = Encoded.size();
                Key.extractor_ = 2;
                Key.version_ = Id;
                if (!crypto::CngSha256::Hash(Encoded.data(), size_t(Encoded.size()), Key.sha256_)
                    || !Store.Upsert({Id, 1}, {Size, 2}, Key, std::move(Text))) return false;
                if (SaveComparisons) Edited.insert(Id);
                Rows += Count;
                return ++Changes % 450 != 0 || Commit();
            }) || !Commit()) return false;
            const auto Before = Store.Stats();
            if (!Before.activeRecordBytes_ || Before.generation_ != Base.generation_) return false;
            if (SaveComparisons && !copyVolume(QDir(Folder.path()), "vol-fold", "vol-mixed")) return false;
            std::vector<std::array<FoldQuery, 2>> BeforeQueries;
            for (const auto& Query : FoldQueries) {
                auto Pair = measureFoldPair(Clean, Store, Query, Output);
                if (!Pair) return false;
                BeforeQueries.push_back(std::move(*Pair));
            }
            if (!Output.flush()) return false;
            const auto StartedWrites = writtenBytes();
            QElapsedTimer Timer;
            Timer.start();
            if (Store.FoldIfNeeded({UINT64_MAX, 600, true, Before.lastBaseFoldSeconds_ + 12 * 3600}) != FoldAction::MergeBase) return false;
            const auto MergeMs = milliseconds(Timer);
            const auto Written = writtenBytes() - StartedWrites;
            bool Match = true;
            for (qsizetype I = 0; I < FoldQueries.size(); ++I) {
                const auto& Query = FoldQueries[I];
                const auto Folded = timeFoldQuery(Store, Query);
                if (!Folded || !emitFoldQuery(Output, "folded", Query, *Folded)) return false;
                const auto& [BaseQuery, DeltaQuery] = BeforeQueries[I];
                const auto Same = Folded->rows_ == DeltaQuery.rows_;
                Match &= Same;
                if (!emitJson(Output, {{"mode", "volume-fold-diff"}, {"query", Query},
                    {"candidatesChange", DeltaQuery.candidates_ / BaseQuery.candidates_ - 1},
                    {"firstPageChange", DeltaQuery.firstPage_ / BaseQuery.firstPage_ - 1}, {"sameRows", Same}})) return false;
            }
            if (!emitJson(Output, {{"mode", "volume-fold-summary"}, {"changedFiles", qint64(Changes)},
                {"basePostings", qint64(Before.basePostings_)}, {"deltaPostings", qint64(Before.deltaPostings_)},
                {"deltaFraction", double(Before.deltaPostings_) / Before.basePostings_},
                {"activeRecords", qint64(Before.deltaRecords_)}, {"activeDeltaBytes", qint64(Before.activeRecordBytes_)},
                {"baseBytes", qint64(Before.baseBytes_)}, {"foldedBaseBytes", qint64(Store.Stats().baseBytes_)},
                {"writeBytes", qint64(Written)}, {"writeAmplification", double(Written) / Before.activeRecordBytes_},
                {"foldMs", MergeMs}, {"sameRows", Match}, {"memory", memory()}}) || !Match || !Output.flush()) return false;
            if (!SaveComparisons) return true;
            if (!buildFinalVolume(Source, Edited, Folder.filePath("vol-new"))) return false;
            Folder.setAutoRemove(false);
            return emitJson(Output, {{"mode", "volume-perf-fixture"}, {"scratchName", QFileInfo(Folder.path()).fileName()}})
                && Output.flush();
        }
    }

    bool Run(QStringList Args, QFile& Output)
    {
        if (Args.isEmpty()) return false;
        const auto Command = Args.takeFirst();
        if (Command == "volume-update" && Args.size() == 2) return volumeUpdate(Args[0], Args[1], Output);
        if (Command == "volume-seed-base" && Args.size() == 3) {
            const auto Prefix = QDir(Args[2]).filePath("vol-clean");
            return !QFileInfo::exists(Prefix + ".hccj") && !QFileInfo::exists(Prefix + "-c1.hcci")
                && seedFoldVolume(Args[0], Args[1], Prefix);
        }
        if (Command == "volume-ranks" && Args.size() == 1) return measureBatchRanks(Args[0], Output);
        if (Command == "volume-rebuild" && Args.size() == 1) {
            if (!copyVolume(QDir(Args[0]), "vol-clean", "vol-rebuilt")) return false;
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            VolumeStore Store(Args[0], "vol-rebuilt", Options);
            return Store.Open() && Store.RebuildBase();
        }
        if (Command == "volume-fold" && Args.size() == 3) return volumeFold(Args[0], Args[1], Args[2], Output);
        if (Command == "volume-perf-prepare" && Args.size() == 3)
            return volumeFold(Args[0], Args[1], Args[2], Output, true);
        if (Command == "volume-perf-check" && (Args.size() == 2 || (Args.size() == 3 && Args[2] == "timing")))
            return compareVolumeFixture(Args[0], Args[1], Output, Args.size() == 2);
        if (Command == "volume-perf-profile" && Args.size() == 1)
            return profileCandidateFixture(Args[0], Output);
        if (Command == "volume-boundary" && Args.size() == 2)
            return checkVolumeOracle(Args[0], Args[1], Output, {ContentBoundary::WordStart, ContentBoundary::WordEnd});
        if (Command == "volume-oracle" && Args.size() == 2)
            return checkVolumeOracle(Args[0], Args[1], Output, {ContentBoundary::None});
        if (Command == "volume-buffer" && Args.size() == 2)
            return profileUpdateBuffer(Args[0], Args[1], Output);
        if (Command == "volume-build-budget" && Args.size() == 2)
            return measureBuildBudget(Args[0], Args[1].toULongLong(), Output);
        if (Command == "volume-build-sample" && Args.size() == 2) return buildSampleVolume(Args[0], Args[1]);
        if (Command == "volume-scale-build" && Args.size() == 4)
            return measureScaleBuild(Args[0], Args[1], Args[2].toULongLong(), Args[3].toULongLong(), Output);
        if (Command == "volume-scale-merge-prepare" && Args.size() == 2) return prepareScaleMerge(Args[0], Args[1], Output);
        if (Command == "volume-scale-merge" && Args.size() == 1) return measureScaleMerge(Args[0], Output);
        if (Command == "volume-journal-workload" && Args.size() == 2) return measureJournalWorkload(Args[0], Args[1], Output);
        if (Command == "volume-idle" && Args.size() == 1) return measureIdleVolume(Args[0], Output);
        if (Command == "simulate-idle-fold" && Args.isEmpty()) return simulateIdleFold(Output);
        if (Command == "simulate-journal-tiers" && Args.isEmpty())
            return simulateJournalTiers(true, Output) && simulateJournalTiers(false, Output);
        if (Command == "volume-pages" && Args.size() == 1) return measureVolumePages(Args[0], Output);
        if (Command == "volume-parallel" && Args.size() == 2) return measureParallelBuild(Args[0], Args[1], Output);
        if (Command == "query-memory" && Args.size() == 1) return queryMemory(Args[0], Output);
        if (Command == "build-segment" && Args.size() == 2) return buildSegment(Args[0], Args[1], Output);
        if (Command == "query-segment" && (Args.size() == 1 || Args.size() == 2))
            return querySegment(Args[0], Args.value(1), Output);
        if (Command == "build" && Args.size() == 2) return build(Args[0], Args[1], Output);
        if (Command == "update" && Args.size() == 2) return update(Args[0], Args[1].toInt(), Output);
        if (Command == "fold" && Args.size() == 1) return fold(Args[0], Output);
        if (Command == "memory" && Args.size() == 1) {
            const auto Before = memory();
            const auto Db = openDb(Args[0], SQLITE_OPEN_READONLY);
            return Db && emitJson(Output, {{"mode", "fts-memory"}, {"before", Before}, {"open", memory()}});
        }
        if ((Command == "truth" || Command == "query") && !Args.isEmpty() && Args.size() <= 2) {
            QStringList Queries;
            const auto Source = Args.size() == 2 ? Args[1] : Args[0];
            if (Source == "-") {
                const auto Corpus = LoadCorpus();
                if (!Corpus) return false;
                Queries = Corpus->queries_;
            } else {
                const auto Set = LoadQueries();
                if (!Set) return false;
                Queries = *Set;
            }
            std::optional<Answers> Expected;
            if (Command == "truth" || Args.size() == 2) {
                Expected = scan(Source, Queries);
                if (!Expected) return false;
            }
            if (Command == "query") return query(Args[0], Queries, Expected ? &*Expected : nullptr, Output);
            for (qsizetype I = 0; I < Queries.size(); ++I) {
                if (!emitJson(Output, {{"mode", "truth"}, {"query", Queries[I]}, {"count", qint64((*Expected)[I].size())}}))
                    return false;
            }
            return true;
        }
        return false;
    }
}

int main(int Argc, char** Argv)
{
    QCoreApplication App(Argc, Argv);
    auto Args = App.arguments().mid(1);
    QFile Output;
    if (Args.size() >= 2 && Args[0] == "--output") {
        Output.setFileName(Args[1]);
        Args.erase(Args.begin(), Args.begin() + 2);
        if (!Output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return 1;
    } else if (!Output.open(stdout, QIODevice::WriteOnly)) {
        return 1;
    }
    if (hc::index::content::bench::Run(Args, Output) && Output.flush()) return 0;
    std::fputs("hc_content_bench [--output NEW_JSONL] truth PACK|- | build PACK|- DB | "
        "query DB [PACK|-] | query-memory PACK|- | build-segment PACK|- INDEX | query-segment INDEX [PACK|-] | "
        "update DB LIMIT | memory DB | fold DB | volume-update PACK WORKSPACE | volume-fold PACK INDEX WORKSPACE | "
        "volume-perf-prepare PACK INDEX WORKSPACE | volume-perf-check WORKSPACE rebuild|delta [timing] | "
        "volume-perf-profile WORKSPACE | volume-boundary PACK WORKSPACE | volume-oracle PACK WORKSPACE | "
        "volume-buffer PACK WORKSPACE | "
        "volume-seed-base PACK INDEX WORKSPACE | volume-ranks WORKSPACE | volume-rebuild WORKSPACE | "
        "volume-build-budget WORKSPACE FILES | volume-build-sample PACK WORKSPACE | "
        "volume-scale-build PACK WORKSPACE CONTENTS FILES | "
        "volume-scale-merge-prepare PACK WORKSPACE | volume-scale-merge WORKSPACE | volume-journal-workload PACK WORKSPACE | "
        "volume-idle WORKSPACE | simulate-idle-fold | simulate-journal-tiers | "
        "volume-pages WORKSPACE | volume-parallel PACK WORKSPACE\n", stderr);
    return 1;
}
