#include "HyperIndexer/stdafx.h"
#include "tstContentIndex.hpp"

/// 모듈
#include "HyperIndexer/content/contentIndex.hpp"
#include "HyperIndexer/content/contentTestHooks.hpp"
#include "HyperIndexer/content/textNormalize.hpp"
#include "HyperIndexer/content/volumeStore.hpp"
#include "HyperIndexer/content/propsStore.hpp"
#include "HyperIndexer/content/tagRangeSource.hpp"
#include "HyperIndexer/content/extractWorker.hpp"
#include "HyperIndexer/content/contentSegmentReader.hpp"
#include "HyperIndexer/content/mediaCandidates.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/byteSource.hpp"
#include <QLibrary>
#include <winioctl.h>
#include <io.h>
#include "HyperIndexer/content/contentNames.hpp"
#include "HyperIndexer/indexCatalog.hpp"
#include "HyperIndexer/indexConfig.hpp"
#include "HyperIndexer/indexDataStorage.hpp"
#include "HyperIndexer/query/nameOrder.hpp"
#include "contentBench/contentOracle.hpp"

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Indexer.hpp"
#include "UniqueLibs/indexClient.hpp"
#include "UniqueLibs/indexSearchWire.hpp"
#include "UniqueLibs/indexSnippetClient.hpp"

/// 공통 라이브러리
#include "commonLibs/system/defenderExclusion.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QMap>
#include <QProcess>
#include <QLocalServer>
#include <future>
#include <QUuid>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QtEndian>
#include <psapi.h>
#include <atomic>
#include <cmath>
#include <iostream>
#include <mutex>
#include <numeric>
#include <random>
#include <thread>

namespace hc::index::tests
{
    namespace
    {
        // 시험 원본 폴더는 현재 폴더 아래에 만든다. 기본 제외 목록이 임시 폴더(%TEMP%)를 늘 빼기 때문이다.
        QString SourceTemplate(const char* Name) { return QDir::current().filePath(QString::fromLatin1(Name) + "-XXXXXX"); }

        QJsonObject Options(const QStringList& Roots, QJsonObject Extra = {})
        {
            auto Value = DefaultIndexerConfig()["content"].toObject();
            Value["roots"] = QJsonArray::fromStringList(Roots);
            Value["exclude"] = QJsonArray{};
            for (auto It = Extra.begin(); It != Extra.end(); ++It) Value[It.key()] = It.value();
            return Value;
        }

        bool Write(const QString& Path, const QByteArray& Bytes)
        {
            QDir().mkpath(QFileInfo(Path).absolutePath());
            QFile File(Path);
            return File.open(QIODevice::WriteOnly | QIODevice::Truncate) && File.write(Bytes) == Bytes.size();
        }

        qint64 Count(const ContentIndex& Index, const QString& Text, const QString& Scope = {})
        {
            const std::atomic_bool Cancel{false};
            const auto Snapshot = Index.Snapshot({Text, "content", Scope, 0, 1000}, Cancel);
            if (!Snapshot) return -1;
            // 끝까지 읽으면 건수가 확정된다.
            qint64 Rows = 0;
            for (quint32 Offset = 0;;) {
                const auto Page = Snapshot->Page(Offset, 1000);
                Rows += Page.rows_.size();
                Offset += quint32(Page.rows_.size());
                if (Page.rows_.isEmpty()) return Page.approximate_ ? -2 : Rows;
            }
        }

        QStringList Paths(const ContentIndex& Index, const QString& Text)
        {
            const std::atomic_bool Cancel{false};
            const auto Page = Index.Search({Text, "content", {}, 0, 1000}, Cancel);
            QStringList Result;
            if (Page) for (const auto& Row : Page->rows_) Result.append(Row.path_);
            return Result;
        }

        QString State(const ContentIndex& Index) { return Index.Status()["state"].toString(); }

        // 시험용 이름 원본: 파일 키 → 행. 이름 색인 스냅샷과 같이 만든 뒤 바뀌지 않는다.
        class FakeNames final : public ContentNames
        {
        public:
            explicit FakeNames(QHash<FileKey, SearchRow> Rows) : rows_(std::move(Rows)) {}
            std::optional<SearchRow> Row(FileKey Key) const override
            {
                const auto It = rows_.constFind(Key);
                return It == rows_.cend() ? std::nullopt : std::optional(*It);
            }
            bool Visit(const std::function<bool(FileKey, const SearchRow&)>& Visit, const std::atomic_bool& Stop) const override
            {
                for (auto It = rows_.cbegin(); It != rows_.cend(); ++It) if (Stop || !Visit(It.key(), It.value())) return false;
                return true;
            }
            quint64 Count() const override { return quint64(rows_.size()); }
        private:
            QHash<FileKey, SearchRow> rows_;
        };

        SearchRow RowFor(const QString& Path)
        {
            const QFileInfo Info(Path);
            return {QDir::cleanPath(Info.absoluteFilePath()), quint64(Info.size()),
                quint64(Info.lastModified().toMSecsSinceEpoch() + 11644473600000LL) * 10000, FILE_ATTRIBUTE_NORMAL};
        }

        struct HookReset
        {
            ~HookReset()
            {
                testing::SetContentReader({});
                testing::SetContentReadObserver({});
                testing::SetContentBuildStopAfter(0);
                testing::SetContentCommitSeconds(0);
            }
        };

        QStringList Journals(const QString& Folder) { return QDir(Folder).entryList({"vol-*.hccj"}, QDir::Files); }
    }

    void ContentPropsIndex()
    {
        using namespace content;
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-props")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Root = Source.path();
        QFile Fixture(QFINDTESTDATA("data/tags/core/sample.mp4"));
        QVERIFY(Fixture.open(QIODevice::ReadOnly));
        auto Bytes = Fixture.readAll();
        const auto Moov = Bytes.indexOf("moov") - 4;
        QVERIFY(Moov > 0);
        const auto Path = Source.filePath("late.mp4");
        QFile Large(Path);
        QVERIFY(Large.open(QIODevice::WriteOnly));
        DWORD Out{};
        QVERIFY(DeviceIoControl(reinterpret_cast<HANDLE>(_get_osfhandle(int(Large.handle()))), FSCTL_SET_SPARSE,
            nullptr, 0, nullptr, 0, &Out, nullptr));
        constexpr quint32 Gap = 3u << 30;
        char Free[8]{0, 0, 0, 0, 'f', 'r', 'e', 'e'};
        qToBigEndian(Gap, Free);
        QVERIFY(Large.write(Bytes.first(Moov)) == Moov && Large.write(Free, 8) == 8);
        QVERIFY(Large.seek(Moov + Gap) && Large.write(Bytes.sliced(Moov)) == Bytes.size() - Moov);
        Large.close();
        QVERIFY(Write(Source.filePath("skip.txt"), "plain text"));
        QVERIFY(Write(Source.filePath("excluded.mp4"), Bytes));
        const auto Metadata = [](const QString& Name) {
            TagRangeSource File(Name);
            const auto& K = File.Key();
            FileKey Id{};
            if (K.fileId_.size() == sizeof(Id)) std::memcpy(&Id, K.fileId_.data(), sizeof(Id));
            return std::pair{Id, SearchRow{Name, quint64(K.rev_.size_), quint64(K.rev_.mtime_), FILE_ATTRIBUTE_NORMAL}};
        };
        const auto [Id, Row] = Metadata(Path);
        QVERIFY(Id != FileKey{});
        const auto Config = IndexConfig::Properties(Data.path());
        const auto PropsFiles = [&] { return QDir(Data.path()).entryList({"vol-props-*-c*.hcci"}, QDir::Files); };
        {
            IndexCatalog Catalog;
            auto Settings = DefaultIndexerConfig();
            Settings["exclude"] = QJsonArray{"excluded.mp4"};
            Settings["log"] = QJsonObject{{"level", "off"}};
            Settings["content"] = QJsonObject{{"enabled", false}, {"maxFileKb", 1}};
            Catalog.Start({Root}, Data.path(), Settings);
            QCOMPARE(Catalog.Stats()["content"].toObject()["state"].toString(), QString("disabled"));
            QTRY_VERIFY_WITH_TIMEOUT(!PropsFiles().empty(), 30000);
        }
        const auto Key = Journals(Data.path()).value(0).chopped(5);
        QVERIFY(Key.startsWith("vol-props-"));
        const VolumeOptions Props{.commitSeconds_ = 0, .props_ = true};
        QByteArray Original;
        {
            VolumeStore Store(Data.path(), Key, Props);
            QVERIFY(Store.Open());
            QCOMPARE(Store.Stats().catalog_.files_, 1ull);
            Original = Store.CommittedProps(Id).value_or(QByteArray{});
            const auto Decoded = props::Decode(Original);
            QVERIFY(Decoded && Decoded->fields_.contains("tag.video.width") && Decoded->fields_.contains("tag.title"));
        }
        const auto Next = Source.filePath("rename.mp4");
        QVERIFY(QFile::rename(Path, Next));
        const auto [MovedId, Moved] = Metadata(Next);
        QCOMPARE(MovedId, Id);
        auto Rows = QHash<FileKey, SearchRow>{{Id, Moved}};
        {
            ContentIndex Index(Data.path(), Config, {Root}, {Root}, ContentIndex::Kind::Properties);
            Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
            QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);
            const auto Before = Index.Status()["updatedMs"].toInteger();
            Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {{Id, false}}, false);
            QTRY_VERIFY_WITH_TIMEOUT(Index.Status()["updatedMs"].toInteger() > Before, 10000);
        }
        {
            VolumeStore Store(Data.path(), Key, Props);
            QVERIFY(Store.Open());
            const auto Current = props::Decode(Store.CommittedProps(Id).value_or(QByteArray{}));
            QVERIFY(Current && Current->fields_ == props::Decode(Original)->fields_);
            QCOMPARE(Current->file_.rev_.ctime_, TagRangeSource(Next).Key().rev_.ctime_);
        }
        const auto Music = Source.filePath("audio.flac");
        QVERIFY(QFile::copy(QFINDTESTDATA("data/tags/core/sample.flac"), Music));
        const auto [AudioId, Audio] = Metadata(Music);
        Rows.insert(AudioId, Audio);
        testing::SetContentBuildStopAfter(1);
        {
            ContentIndex Index(Data.path(), Config, {Root}, {Root}, ContentIndex::Kind::Properties);
            Index.Refresh(true);
            Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
            QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("error"), 20000);
        }
        testing::SetContentBuildStopAfter(0);
        {
            ContentIndex Index(Data.path(), Config, {Root}, {Root}, ContentIndex::Kind::Properties);
            Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
            QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);
            QCOMPARE(Index.Status()["files"].toInt(), 2);
            Rows.remove(Id);
            QVERIFY(QFile::remove(Next));
            Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {{Id, true}}, false);
            QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["files"].toInt(), 1, 10000);
        }
        VolumeStore Rebuilt(Data.path(), Journals(Data.path()).front().chopped(5), Props);
        QVERIFY(Rebuilt.Open() && !Rebuilt.CommittedProps(Id));
        const auto Saved = props::Decode(Rebuilt.CommittedProps(AudioId).value_or(QByteArray{}));
        QVERIFY(Saved && Saved->fields_.contains("tag.title"));
        // 같은 합성 파일을 HCXW를 거치지 않고 코어 ABI로 직접 판독해 비교한다.
        QLibrary Core(QCoreApplication::applicationDirPath() + "/Addons/WDX/HyperTag/hc_tag_core.dll");
        const auto Get = reinterpret_cast<decltype(&HcTagGetApi)>(Core.resolve("HcTagGetApi"));
        QVERIFY(Get);
        const auto Api = Get(HC_TAG_ABI_VERSION);
        QVERIFY(tag::Compatible(Api));
        QFile File(Music);
        QVERIFY(File.open(QIODevice::ReadOnly));
        HcTagSource Direct{sizeof(Direct), HC_TAG_ABI_VERSION, &File,
            [](void* F) -> int64_t { return static_cast<QFile*>(F)->size(); },
            [](void* F, int64_t At, char* Buffer, int64_t Count) -> int64_t {
                auto* Input = static_cast<QFile*>(F);
                return Input->seek(At) ? Input->read(Buffer, Count) : -1;
            }, [](void*) { return 0; }, [](void*) { return 0; }};
        const QByteArray Query = R"({"protocol":1,"format":"flac"})";
        HcTagBuffer Result{};
        const auto Release = qScopeGuard([&] { if (Result.data) Api->free(Result); });
        QCOMPARE(Api->read(&Direct, {Query.data(), uint64_t(Query.size())}, &Result), HC_TAG_OK);
        const auto Read = props::Project(TagRangeSource(Music).Key(), QJsonDocument::fromJson(QByteArray(Result.data, Result.size)).object());
        QVERIFY(Read && Read->fields_ == Saved->fields_ && Read->providers_ == Saved->providers_);
    }

    void ContentPropsMeasure()
    {
        using namespace content;
        if (!qEnvironmentVariableIsSet("HC_PROPS_BENCH")) QSKIP("HC_PROPS_BENCH");
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        QStringList Paths;
        const auto Root = qEnvironmentVariable("HC_PROPS_SAMPLE");
        if (Root.isEmpty()) {
            const auto Folder = QFileInfo(QFINDTESTDATA("data/tags/core/sample.flac")).dir();
            const auto Kind = qEnvironmentVariable("HC_PROPS_BENCH");
            const QStringList Types = Kind == "video" ? QStringList{"mp4", "mkv"}
                : Kind == "photo" ? QStringList{"jpg", "png"} : QStringList{"flac"};
            const int Files = Types.size() == 1 ? 10000 : 1000;
            for (int I = 0; I < Files; ++I) {
                const auto Ext = Types[I % Types.size()];
                Paths.append(Temp.filePath(QString::number(I) + "." + Ext));
                QVERIFY(QFile::copy(Folder.filePath("sample." + Ext), Paths.last()));
            }
        } else {
            QRandomGenerator Random(0x153104);
            QMap<QString, QStringList> Strata;
            QMap<QString, int> Seen;
            const auto Native = QDir::toNativeSeparators(Root);
            QStringList Dirs{Native.startsWith("\\\\") ? "\\\\?\\UNC\\" + Native.mid(2) : "\\\\?\\" + Native};
            if (!Dirs.front().endsWith('\\')) Dirs.front().append('\\');
            QDeadlineTimer Limit(1800000);
            int Skipped = 0;
            while (!Dirs.empty() && !Limit.hasExpired()) {
                const auto Folder = Dirs.takeLast();
                WIN32_FIND_DATAW Entry{};
                const auto Handle = FindFirstFileExW((Folder + "*").toStdWString().c_str(), FindExInfoBasic, &Entry,
                    FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
                if (Handle == INVALID_HANDLE_VALUE) { ++Skipped; continue; }
                const auto Close = qScopeGuard([&] { FindClose(Handle); });
                do {
                    const auto Name = QString::fromWCharArray(Entry.cFileName);
                    if (Name == "." || Name == "..") continue;
                    const auto Flags = Entry.dwFileAttributes;
                    if (Flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | 0x440000)) continue;
                    if (Flags & FILE_ATTRIBUTE_DIRECTORY) {
                        if ((Folder + Name).compare("\\\\?\\D:\\Utils\\HyperCommander", Qt::CaseInsensitive) &&
                            Name.compare("HyperCommanderIndex", Qt::CaseInsensitive)) Dirs.append(Folder + Name + '\\');
                        continue;
                    }
                    if (!MediaCandidate(Name.toUtf8(), Flags)) continue;
                    const auto Size = (quint64(Entry.nFileSizeHigh) << 32) | Entry.nFileSizeLow;
                    const auto Group = Name.sliced(Name.lastIndexOf('.') + 1).toLower() + QString::number(Size < (1 << 20) ? 0 :
                        Size < (100 << 20) ? 1 : Size < (1 << 30) ? 2 : 3);
                    auto& Items = Strata[Group];
                    const auto Count = ++Seen[Group];
                    if (Items.size() < 16) Items.append(Folder + Name);
                    else if (const auto Slot = Random.bounded(quint64(Count)); Slot < 16) Items[Slot] = Folder + Name;
                } while (FindNextFileW(Handle, &Entry));
                if (GetLastError() != ERROR_NO_MORE_FILES) ++Skipped;
            }
            for (const auto& Items : Strata) Paths += Items;
            qInfo() << "METRIC candidates" << std::accumulate(Seen.cbegin(), Seen.cend(), 0LL) << "remaining" << Dirs.size() << "skippedDirs" << Skipped;
            QVERIFY(!Paths.isEmpty());
        }
        const auto Memory = [] {
            PROCESS_MEMORY_COUNTERS Info{sizeof(Info)};
            GetProcessMemoryInfo(GetCurrentProcess(), &Info, sizeof(Info));
            return Info.PeakWorkingSetSize;
        };
        const auto StartMemory = Memory();
        VolumeStore Store(Temp.path(), "vol-props", {.commitSeconds_ = 0, .props_ = true});
        QVERIFY(Store.Open());
        ExtractSupervisor Supervisor;
        std::atomic_bool Cancel{false};
        QList<qint64> Times, Open;
        int Failed = 0, Limited = 0, Unsupported = 0, NoId = 0, MaxReads = 0;
        qint64 MaxBytes = 0, TotalBytes = 0;
        QElapsedTimer Total;
        Total.start();
        for (const auto& Path : Paths) {
            QElapsedTimer Timer;
            Timer.start();
            TagRangeSource Source(Path);
            Open.append(Timer.nsecsElapsed() / 1000);
            Timer.restart();
            const auto Result = Supervisor.ExtractTags(Source, QFileInfo(Path).suffix().toLower().toLatin1(), Cancel);
            Times.append(Timer.nsecsElapsed() / 1000);
            MaxReads = std::max(MaxReads, Source.Requests());
            MaxBytes = std::max(MaxBytes, Source.Bytes());
            TotalBytes += Source.Bytes();
            if (Result.failure_ == ExtractFailure::TooLarge) { ++Limited; continue; }
            if (Result.failure_ == ExtractFailure::Unsupported) { ++Unsupported; continue; }
            if (!Result.Ok()) { ++Failed; continue; }
            const auto Item = props::Project(Source.Key(), QJsonDocument::fromJson(Result.text_.toUtf8()).object());
            if (!Item) { ++Failed; continue; }
            auto Data = *Item;
            FileKey Id{};
            if (Data.file_.fileId_.size() != sizeof(Id)) { ++NoId; continue; }
            std::memcpy(&Id, Data.file_.fileId_.data(), sizeof(Id));
            const auto& Rev = Data.file_.rev_;
            QVERIFY(Store.UpsertProps(Id, {quint64(Rev.size_), quint64(Rev.mtime_), MediaFormat(Path)}, props::Encode(Data)));
        }
        QVERIFY(Store.Commit());
        const auto Collected = Total.elapsed();
        QVERIFY(Store.RebuildBase());
        const auto Elapsed = Total.elapsed();
        const auto Stats = Supervisor.Stats();
        const auto Volume = Store.Stats();
        ContentSegmentReader Segment;
        QVERIFY(Segment.Open(Temp.filePath("vol-props-c1.hcci"), true));
        std::sort(Times.begin(), Times.end());
        std::sort(Open.begin(), Open.end());
        const auto N = Times.size();
        qInfo() << "METRIC files/stored/fail/limit/unsupported/noid" << N << Volume.catalog_.files_ << Failed << Limited << Unsupported << NoId
            << "ms/foldIncluded" << Collected << Elapsed << "usRead50/95/99" << Times[(N-1)/2] << Times[(95*N-1)/100] << Times[(99*N-1)/100]
            << "usOpen50/95" << Open[(N-1)/2] << Open[(95*N-1)/100] << "maxReads/maxBytes/total" << MaxReads << MaxBytes << TotalBytes;
        qInfo() << "METRIC props/base/journal" << Segment.Section("props").size() << Volume.baseBytes_ << Volume.journalBytes_
            << "peakParentBefore/After/worker" << StartMemory << Memory() << Stats.peakWorkerBytes_
            << "workers/crashes/timeouts/oom" << Stats.started_ << Stats.crashes_ << Stats.timeouts_ << Stats.memoryLimits_;
        QVERIFY(MaxBytes <= meta::limits::IndexReadBytes && !Stats.crashes_ && !Stats.memoryLimits_);
        if (Root.isEmpty()) QCOMPARE(Volume.catalog_.files_, quint64(N));
    }

    void ContentMigration()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-migrate")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QVERIFY(Write(Source.filePath("report.txt"), "retained exact phrase"));
        for (int I = 0; I < 30; ++I) QVERIFY(Write(Source.filePath(QStringLiteral("part%1.txt").arg(I)), QStringLiteral("migration body %1 common marker").arg(I).toUtf8()));
        // v1 색인 파일(내용은 상관없다): 전환이 끝나기 전에는 남고, 끝나면 모두 지워져야 한다.
        const QStringList Legacy{"content.db", "content.db-wal", "content.db-shm", "content.db-journal"};
        for (const auto& Name : Legacy) QVERIFY(Write(Data.filePath(Name), "legacy fts5"));
        auto Config = Options({Source.path()}, {{"tokenizer", "hcko1"}});

        // 1) 구축 도중 멈춤(비정상 종료와 같은 상태): 델타만 저널에 남고 content.db는 그대로다.
        testing::SetContentBuildStopAfter(5);
        {
            ContentIndex Index(Data.path(), Config);
            Index.Refresh();
            QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("error"), 20000);
            QVERIFY(Index.Status()["migrating"].toBool());
            QVERIFY(!Index.Search({"common marker", "content", {}, 0, 10}, std::atomic_bool{false}));
        }
        testing::SetContentBuildStopAfter(0);
        for (const auto& Name : Legacy) QVERIFY2(QFileInfo::exists(Data.filePath(Name)), qPrintable(Name));
        QCOMPARE(Journals(Data.path()).size(), 1);
        QVERIFY(QFileInfo(Data.filePath(Journals(Data.path()).front())).size() > 64);

        // 2) 다시 시작: 이미 넣은 파일은 다시 읽지 않고 나머지만 넣어 완성한 뒤 v1 파일을 지운다.
        std::atomic<int> Reads = 0;
        testing::SetContentReadObserver([&](const QString&) { ++Reads; });
        std::atomic_bool Migrated = false;
        ContentIndex Index(Data.path(), Config);
        Index.SetMigrationDone([&] { Migrated = true; });
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(Migrated.load(), 5000);
        QVERIFY2(Reads.load() <= 31 - 5, qPrintable(QString::number(Reads.load())));
        for (const auto& Name : Legacy) QVERIFY2(!QFileInfo::exists(Data.filePath(Name)), qPrintable(Name));
        QVERIFY(!Index.Status().contains("migrating"));
        QCOMPARE(Count(Index, "exact phrase"), 1);
        QCOMPARE(Count(Index, "common marker"), 30);

        // 3) 다시 만들기: 새 세대 키로 처음부터 만들고 옛 파일은 지운다.
        const std::atomic_bool Cancel{false};
        const SearchRequest Query{"exact phrase", "content", Source.path(), 0, 10};
        const auto Original = Index.Search(Query, Cancel);
        QVERIFY(Original && Original->total_ == 1);
        const auto Before = Journals(Data.path());
        Index.Refresh(true);
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const auto Page = Index.Search(Query, Cancel);
            return Page && Page->total_ == 1 && Page->revision_ != Original->revision_;
        }(), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(Journals(Data.path()).size() == 1 && Journals(Data.path()) != Before, 5000);

        // 4) 지운 파일은 다음 갱신에서 빠진다.
        QVERIFY(QFile::remove(Source.filePath("report.txt")));
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "exact phrase"), 0, 10000);

        // 기존 hcko1 설정은 검증에서 거부되지 않는다(색인기가 뜨지 못하면 안 된다).
        QTemporaryDir ConfigDir;
        auto Full = DefaultIndexerConfig();
        auto Content = Full["content"].toObject();
        Content["tokenizer"] = "hcko1";
        Full["content"] = Content;
        QVERIFY(Write(ConfigDir.filePath("HyperIndexer.json"), QJsonDocument(Full).toJson()));
        IndexConfig Loaded(ConfigDir.filePath("HyperIndexer.json"));
        QVERIFY(Loaded.Load());
        QCOMPARE(Loaded.Value()["content"].toObject()["tokenizer"].toString(), QString("hcko1"));
    }

    void ContentBuildResumeAfterMerge()
    {
        // 구축 중 엔진이 세대를 게시(E4: 카탈로그 오버레이가 바이트 예산에 닿으면)한 뒤 중단되면 기본 파일 세대는 1 이상이지만
        // 구축은 끝나지 않았다. 다시 시작하면 이미 넣은 파일은 다시 읽지 않고 나머지를 넣어 완성해야 한다
        // (세대만 보고 완성으로 보면 나머지가 갱신 모드로 늦게 들어간다). 바이트 예산 = 구축 포스팅 상한 × 17.5 B이므로
        // 상한을 최소(10만 → 1.75 MB)로 두고, 파일은 만들지 않고 이름 원본과 읽기 훅으로 6만 개를 넣는다.
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-merge-resume")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Root = QDir::cleanPath(Source.path());
        constexpr int Files = 60000, StopAfter = 50000;
        QHash<FileKey, SearchRow> Rows;
        for (int I = 0; I < Files; ++I)
            Rows.insert({quint64(I + 1), 0xBEEFull}, {Root + QStringLiteral("/g%1/m%2.txt").arg(I / 1000).arg(I), 40, 133000000000000000ull, FILE_ATTRIBUTE_NORMAL});
        testing::SetContentReader([Root](const QString& Path) -> std::optional<QByteArray> {
            if (!Path.startsWith(Root + "/g")) return std::nullopt;
            return QStringLiteral("merge resume body %1").arg(Path.section('/', -1)).toUtf8();
        });
        const auto Config = Options({Root}, {{"buildPostings", 100000}});
        testing::SetContentBuildStopAfter(StopAfter);
        {
            ContentIndex Index(Data.path(), Config, {}, {Root});
            Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
            QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("error"), 120000);
        }
        testing::SetContentBuildStopAfter(0);
        QVERIFY2(!QDir(Data.path()).entryList({"vol-*-c*.hcci"}, QDir::Files).isEmpty(), "엔진이 구축 중 세대를 게시하지 않았다");
        std::atomic<int> Reads = 0;
        testing::SetContentReadObserver([&](const QString&) { ++Reads; });
        ContentIndex Index(Data.path(), Config, {}, {Root});
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 120000);
        QCOMPARE(Index.Status()["files"].toInteger(), qint64(Files));
        QCOMPARE(Count(Index, "merge resume body m59999"), 1);
        QVERIFY2(Reads.load() <= Files - StopAfter + 64, qPrintable(QString::number(Reads.load())));
        QFile Saved(Data.filePath("content-state.json"));
        QVERIFY(Saved.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(Saved.readAll()).object()["built"].toArray().size(), 1);
    }

    void ContentConcurrentSearch()
    {
        HookReset Reset;
        // 커밋 주기를 1초로 줄이면 델타가 곧 저널에 기록되고, 작은 기본 파일에서는 델타가 기본의 10%를 넘어 기본 병합도 일어난다.
        testing::SetContentCommitSeconds(1);
        QTemporaryDir Source(SourceTemplate("hc-content-concurrent")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        constexpr int Files = 120;
        for (int I = 0; I < Files; ++I)
            QVERIFY(Write(Source.filePath(QStringLiteral("doc%1.txt").arg(I)), QStringLiteral("stable lantern %1 version zero").arg(I).toUtf8()));
        ContentIndex Index(Data.path(), Options({Source.path()}));
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);
        const auto StartBytes = Index.Status()["bytes"].toInteger();

        std::atomic_bool Done = false;
        std::atomic<int> Searches = 0, Wrong = 0;
        std::thread Reader([&] {
            while (!Done) {
                const auto Total = Count(Index, "stable lantern");
                ++Searches;
                if (Total != Files) ++Wrong;
            }
        });
        auto Join = qScopeGuard([&] { Done = true; Reader.join(); });
        // 고칠 때마다 크기가 달라지도록 판 번호를 늘린다. 저장 → 알림 → 커밋(1 s) → 병합이 검색과 겹친다.
        for (int Round = 1; Round <= 6; ++Round) {
            QStringList Changed;
            for (int I = Round % 3; I < Files; I += 3) {
                const auto Path = Source.filePath(QStringLiteral("doc%1.txt").arg(I));
                QVERIFY(Write(Path, QStringLiteral("stable lantern %1 version %2 %3").arg(I).arg(Round).arg(QString(Round, u'x')).toUtf8()));
                Changed.append(Path);
            }
            Index.Changed(Changed);
            QTest::qWait(700);
        }
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "version 6"), Files / 3, 10000);
        QTest::qWait(2500);
        Done = true;
        Join.dismiss();
        Reader.join();
        QVERIFY(Searches.load() > 10);
        QCOMPARE(Wrong.load(), 0);
        QVERIFY(Index.Status()["bytes"].toInteger() != StartBytes);
        QCOMPARE(Count(Index, "stable lantern"), Files);
    }

    void ContentLargeSnapshot()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-large")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        // 파일을 만들지 않고 이름 원본과 읽기 훅으로 21만 행을 만든다(v1 스냅샷 상한 20만 행·32 MB를 넘는다).
        constexpr int Rows = 210000;
        const auto Root = QDir::cleanPath(Source.path());
        QHash<FileKey, SearchRow> Names;
        Names.reserve(Rows);
        for (int I = 0; I < Rows; ++I)
            Names.insert({quint64(I + 1), 0xC0DEull}, {Root + QStringLiteral("/fake/d%1/f%2.txt").arg(I / 1000).arg(I), 40, 133000000000000000ull, FILE_ATTRIBUTE_NORMAL});
        testing::SetContentReader([Root](const QString& Path) -> std::optional<QByteArray> {
            if (!Path.startsWith(Root + "/fake/")) return std::nullopt;
            return QByteArray("generated shared needle body for paging");
        });
        ContentIndex Index(Data.path(), Options({Root}), {}, {Root});
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Names), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 120000);
        QCOMPARE(Index.Status()["files"].toInteger(), qint64(Rows));

        const std::atomic_bool Cancel{false};
        const auto Snapshot = Index.Snapshot({"shared needle", "content", {}, 0, 1000}, Cancel);
        QVERIFY(Snapshot);
        const auto First = Snapshot->Page(0, 1000);
        QCOMPARE(First.rows_.size(), 1000);
        QVERIFY(First.total_ >= quint64(First.rows_.size()));
        // 여러 낱말 질의는 본문 확인이 필요하므로 처음에는 근사일 수 있다. 와이어는 그 표시를 그대로 옮긴다.
        const auto Decoded = wire::DecodePage(wire::Encode(First));
        QVERIFY(Decoded);
        QCOMPARE(Decoded->approximate_, First.approximate_);
        quint64 Seen = First.rows_.size();
        auto Previous = First.rows_.back();
        for (int I = 1; I < First.rows_.size(); ++I) QVERIFY(!order::Less(First.rows_[I], First.rows_[I - 1], SortColumn::Name));
        for (;;) {
            const auto Page = Snapshot->Page(quint32(Seen), 1000);
            QVERIFY(Page.total_ >= Seen + Page.rows_.size());
            if (Page.rows_.isEmpty()) {
                QVERIFY(!Page.approximate_);
                QCOMPARE(Page.total_, quint64(Rows));
                break;
            }
            QVERIFY(!order::Less(Page.rows_.front(), Previous, SortColumn::Name));
            Previous = Page.rows_.back();
            Seen += Page.rows_.size();
        }
        QCOMPARE(Seen, quint64(Rows));
        // 건수 확정기가 끝나면 커서의 건수도 정확해진다.
        QTRY_VERIFY_WITH_TIMEOUT(!Snapshot->Count().approximate_ && Snapshot->Count().total_ == quint64(Rows), 10000);
        // 앞 페이지로 돌아가도 같은 행을 다시 낸다.
        QCOMPARE(Snapshot->Page(0, 1000).rows_.front().path_, First.rows_.front().path_);
    }

    void ContentRelocateKeys()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-relocate")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Root = QDir::cleanPath(Source.path());
        QVERIFY(Write(Root + "/a.txt", "alpha relocate token"));
        QVERIFY(Write(Root + "/b.txt", "bravo relocate token"));
        const FileKey A{1, 7}, B{2, 7};
        QHash<FileKey, SearchRow> Rows{{A, RowFor(Root + "/a.txt")}, {B, RowFor(Root + "/b.txt")}};
        ContentIndex Index(Data.path(), Options({Root}), {}, {Root});
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);
        QCOMPARE(Count(Index, "relocate token"), 2);

        // 이름 바꾸기: 같은 볼륨 안에서는 파일 키가 그대로이므로 엔진은 바뀌지 않고 경로만 새 스냅샷에서 온다.
        QVERIFY(QFile::rename(Root + "/a.txt", Root + "/renamed.txt"));
        Rows[A] = RowFor(Root + "/renamed.txt");
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {{A, false}}, false);
        QTRY_VERIFY_WITH_TIMEOUT(Paths(Index, "alpha relocate").value(0) == Root + "/renamed.txt", 10000);

        // 하위 폴더로 이동
        QVERIFY(QDir(Root).mkdir("sub"));
        QVERIFY(QFile::rename(Root + "/b.txt", Root + "/sub/b.txt"));
        Rows[B] = RowFor(Root + "/sub/b.txt");
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {{B, false}}, false);
        QTRY_VERIFY_WITH_TIMEOUT(Paths(Index, "bravo relocate").value(0) == Root + "/sub/b.txt", 10000);
        QCOMPARE(Count(Index, "relocate token", Root + "/sub"), 1);

        // 삭제
        QVERIFY(QFile::remove(Root + "/renamed.txt"));
        Rows.remove(A);
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {{A, true}}, false);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "relocate token"), 1, 10000);
        QCOMPARE(Count(Index, "alpha relocate"), 0);
    }

    void ContentPreparationBudget()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-prepare")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Root = QDir::cleanPath(Source.path());
        constexpr auto Setting = "HC_CONTENT_TEST_PREPARE_MIB";
        const auto Previous = qgetenv(Setting);
        qputenv(Setting, "4");
        const auto Restore = qScopeGuard([&] {
            if (Previous.isNull()) qunsetenv(Setting);
            else qputenv(Setting, Previous);
        });
        QHash<FileKey, SearchRow> Rows;
        for (int I = 0; I < 12; ++I) {
            const auto Path = Root + QStringLiteral("/doc%1.txt").arg(I);
            const auto Body = QString(I ? 35000 : 60000, QChar(0xac00)) + QStringLiteral(" marker %1").arg(I);
            QVERIFY(Write(Path, Body.toUtf8()));
            Rows.insert({quint64(I + 1), 7}, RowFor(Path));
        }
        ContentIndex Index(Data.path(), Options({Root}), {}, {Root});
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 30000);
        QCOMPARE(Count(Index, "marker"), 12);
        QCOMPARE(Index.Status()["peakPrepareEstimate"].toInteger(), qint64(60009 * 96));
    }

    void ContentFormatChange()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-format")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Root = QDir::cleanPath(Source.path());
        const auto Plain = Root + "/a.txt", Html = Root + "/a.html";
        QVERIFY(Write(Plain, "<div title=\"hiddenword\">visibleword</div>"));
        const FileKey Key{11, 9};
        QHash<FileKey, SearchRow> Rows{{Key, RowFor(Plain)}};
        ContentIndex Index(Data.path(), Options({Root}, {{"stripHtml", true}}), {}, {Root});
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "hiddenword"), 1, 20000);
        QVERIFY(QFile::rename(Plain, Html));
        Rows[Key].path_ = Html;
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {{Key, false}}, false);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "hiddenword"), 0, 10000);
        QCOMPARE(Count(Index, "visibleword"), 1);
        QVERIFY(QFile::rename(Html, Plain));
        Rows[Key].path_ = Plain;
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "hiddenword"), 1, 10000);
    }

    void ContentRtfText()
    {
        // .rtf는 기본 설정(문서 끔, 텍스트 켬)에서도 RTF 추출기로 읽는다. 한글은 \uN?(음수 포함)과 \'hh(CP949)로 적힌다.
        // 예전에는 원문 텍스트로 토큰화되어 영문만 검색되고 한글은 검색되지 않았으며, 제어어(fonttbl 등)가 본문 토큰이 되었다.
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-rtf")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Root = QDir::cleanPath(Source.path());
        const auto Rtf = Root + "/note.rtf";
        QVERIFY(Write(Rtf, "{\\rtf1\\ansi\\ansicpg949\\deff0{\\fonttbl{\\f0 Malgun Gothic;}}\\f0 asciimarker "
            "\\u-10916?\\u-20992?\\u-11172?\\u-15651? \\'c7\\'d1\\'b1\\'b9 end}"));
        const FileKey Key{21, 3};
        QHash<FileKey, SearchRow> Rows{{Key, RowFor(Rtf)}};
        ContentIndex Index(Data.path(), Options({Root}), {}, {Root});
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "asciimarker"), 1, 20000);
        QCOMPARE(Count(Index, QStringLiteral("한글표식")), 1);     // \u-10916? \u-20992? \u-11172? \u-15651?
        QCOMPARE(Count(Index, QStringLiteral("한국")), 1);         // \'c7\'d1 \'b1\'b9 (CP949)
        QCOMPARE(Count(Index, "fonttbl"), 0);
        QCOMPARE(Count(Index, "ansicpg949"), 0);
    }

    void ContentWorkerReuse()
    {
        QTemporaryDir Source(SourceTemplate("hc-content-worker")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Previous = qgetenv("HC_CONTENT_MEASURE");
        qputenv("HC_CONTENT_MEASURE", "1");
        const auto Restore = qScopeGuard([&] {
            if (Previous.isNull()) qunsetenv("HC_CONTENT_MEASURE");
            else qputenv("HC_CONTENT_MEASURE", Previous);
        });
        const auto Root = Source.path();
        ContentIndex Index(Data.path(), Options({Root}, {{"office", true}}), {}, {Root});
        QHash<FileKey, SearchRow> Rows;
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 10000);
        const auto Started = [&] {
            return Index.Status().value("measure").toObject().value("extractor").toObject().value("started").toInteger();
        };
        const bool Measure = qEnvironmentVariableIsSet("HC_INDEX_PERF");
        const int N = Measure ? 20 : 3;
        for (int I = 1; I <= N + 1; ++I) {
            if (I > N) {
                if (!Measure) break;
                QTest::qWait(31000);
            }
            const FileKey Key{quint64(I), 22};
            const auto Word = "article" + QString::number(I) + "marker";
            const auto Path = Source.filePath(Word + ".fb2");
            QVERIFY(Write(Path, "<FictionBook><body><section><p>" + Word.toUtf8() + "</p></section></body></FictionBook>"));
            Rows.insert(Key, RowFor(Path));
            Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {{Key, true}}, false);
            QTRY_COMPARE_WITH_TIMEOUT(Count(Index, Word), 1, 5000);
            QCOMPARE(Started(), I <= N ? 1 : 2);
        }
    }

    void ContentKeyDebounce()
    {
        // 본문 디바운스는 파일 단위다. 볼륨 전체 후행 500 ms였을 때는 아래 busy처럼 같은 볼륨에 계속 바뀌는 파일이 있으면
        // 다른 파일(other)도 busy가 멈출 때까지 읽지 않았다. 시각 비교 대신 순서로 판정한다(바쁜 시험 기계에서 흔들리지 않게):
        // busy를 100 ms마다 계속 알리는 동안 other와 busy가 모두 읽혀야 하고, 닫힌 other가 상한(2 s)을 기다린 busy보다 먼저다.
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-debounce")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Root = QDir::cleanPath(Source.path());
        QVERIFY(Write(Root + "/busy.log", "busy append line"));
        QVERIFY(Write(Root + "/other.txt", "other quiet body"));
        QVERIFY(Write(Root + "/open.txt", "open writer body"));
        const FileKey Busy{1, 9}, Other{2, 9}, Open{3, 9};
        const auto Names = std::make_shared<FakeNames>(QHash<FileKey, SearchRow>{{Busy, RowFor(Root + "/busy.log")},
            {Other, RowFor(Root + "/other.txt")}, {Open, RowFor(Root + "/open.txt")}});
        ContentIndex Index(Data.path(), Options({Root}), {}, {Root});
        Index.NamesChanged(Root, Names, {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);

        std::mutex Mutex;
        QHash<QString, QList<qint64>> Reads;
        QElapsedTimer Clock;
        Clock.start();
        testing::SetContentReadObserver([&](const QString& Path) {
            std::lock_guard Lock(Mutex);
            Reads[QFileInfo(Path).fileName()].append(Clock.elapsed());
        });
        const auto ReadsOf = [&](const QString& Leaf) {
            std::lock_guard Lock(Mutex);
            return Reads.value(Leaf);
        };

        // 1) busy: 쓰는 중(닫힘 없음) 알림을 100 ms마다. other: 닫힌 변경 한 번.
        bool OtherSent = false;
        qint64 Stopped = -1;
        for (QElapsedTimer Run; !Run.isValid() || Run.elapsed() < 20000;) {
            if (!Run.isValid()) Run.start();
            Index.NamesChanged(Root, Names, {{Busy, true, false}}, false);
            if (!OtherSent && Run.elapsed() >= 300) {
                Index.NamesChanged(Root, Names, {{Other, true, true}}, false);
                OtherSent = true;
            }
            if (!ReadsOf("other.txt").isEmpty() && !ReadsOf("busy.log").isEmpty()) { Stopped = Clock.elapsed(); break; }
            QThread::msleep(100);
        }
        QVERIFY2(Stopped >= 0, "busy가 계속 바뀌는 동안 other 또는 busy가 반영되지 않았다(굶주림 또는 상한 없음)");
        const auto OtherReads = ReadsOf("other.txt"), BusyReads = ReadsOf("busy.log");
        QVERIFY(OtherReads.front() < BusyReads.front());
        // 계속 바뀌는 파일은 알림마다가 아니라 상한마다 읽는다.
        QVERIFY2(BusyReads.size() <= 2, qPrintable(QString::number(BusyReads.size())));

        // 2) open: 쓰는 중이면 조용해지기(500 ms) 전에는 읽지 않고, 닫힘이 오면 읽는다.
        Index.NamesChanged(Root, Names, {{Open, true, false}}, false);
        QThread::msleep(250);
        QVERIFY(ReadsOf("open.txt").isEmpty());
        Index.NamesChanged(Root, Names, {{Open, true, true}}, false);
        QTRY_VERIFY_WITH_TIMEOUT(!ReadsOf("open.txt").isEmpty(), 10000);
    }

    void ContentSharedBodies()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-shared")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        for (const auto* Name : {"one.txt", "two.txt", "three.txt"}) QVERIFY(Write(Source.filePath(Name), "shared refcount marker body"));
        QVERIFY(Write(Source.filePath("other.txt"), "different refcount marker body"));
        ContentIndex Index(Data.path(), Options({Source.path()}));
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);
        QCOMPARE(Count(Index, "shared refcount"), 3);
        QCOMPARE(Count(Index, "refcount marker"), 4);
        QCOMPARE(Index.Status()["files"].toInteger(), 4);
        QVERIFY(QFile::remove(Source.filePath("two.txt")));
        Index.Changed({Source.filePath("two.txt")});
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "shared refcount"), 2, 10000);
        QVERIFY(Write(Source.filePath("three.txt"), "rewritten refcount marker"));
        Index.Changed({Source.filePath("three.txt")});
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "shared refcount"), 1, 10000);
        QCOMPARE(Count(Index, "rewritten refcount"), 1);
        // 남은 하나도 지워지면 그 본문은 검색되지 않는다(공간은 다음 병합 때 회수).
        QVERIFY(QFile::remove(Source.filePath("one.txt")));
        Index.Changed({Source.filePath("one.txt")});
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "shared refcount"), 0, 10000);
        QCOMPARE(Index.Status()["files"].toInteger(), 2);
    }

    void ContentStatusCounts()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-status")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QVERIFY(Write(Source.filePath("damaged.docx"), "PK truncated archive"));
        // 출력 상한(2M UTF-16 단위)을 넘는 FB2: 앞부분은 색인되고 상태는 "잘림"이다.
        QByteArray Book("<?xml version='1.0' encoding='utf-8'?><FictionBook xmlns='http://www.gribuser.ru/xml/fictionbook/2.0'><body><section><p>truncated head marker ");
        const QByteArray Line = QStringLiteral("가나다라마바사아자차카타파하 ").toUtf8();
        while (Book.size() < 7 * 1024 * 1024) Book += Line;
        Book += "tail never indexed</p></section></body></FictionBook>";
        QVERIFY(Write(Source.filePath("long.fb2"), Book));
        QVERIFY(Write(Source.filePath("plain.txt"), "plain status marker"));
        ContentIndex Index(Data.path(), Options({Source.path()}, {{"office", true}, {"maxFileKb", 16384}}));
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 60000);
        const auto Status = Index.Status();
        QCOMPARE(Status["failed"].toInteger(), 1);
        QCOMPARE(Status["truncated"].toInteger(), 1);
        QCOMPARE(Count(Index, "truncated head marker"), 1);
        QCOMPARE(Count(Index, "tail never indexed"), 0);
        QCOMPARE(Count(Index, "plain status"), 1);
    }

    void ContentNameRebuildNoReads()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-norebuild")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Root = QDir::cleanPath(Source.path());
        QHash<FileKey, SearchRow> Rows;
        for (int I = 0; I < 8; ++I) {
            const auto Path = Root + QStringLiteral("/n%1.txt").arg(I);
            QVERIFY(Write(Path, QStringLiteral("rebuild quiet %1 marker").arg(I).toUtf8()));
            Rows.insert({quint64(100 + I), 9}, RowFor(Path));
        }
        std::atomic<int> Reads = 0;
        testing::SetContentReadObserver([&](const QString&) { ++Reads; });
        ContentIndex Index(Data.path(), Options({Root}), {}, {Root});
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);
        QCOMPARE(Reads.load(), 8);
        // 이름 색인을 다시 만들어도(같은 파일 키, 같은 크기·수정 시각) 본문 쪽은 파일을 하나도 열지 않는다.
        Reads = 0;
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTest::qWait(1500);
        QCOMPARE(Reads.load(), 0);
        QCOMPARE(Count(Index, "rebuild quiet"), 8);
        // 하나만 바뀐 채 다시 만들면 그 하나만 연다.
        const auto Changed = Root + "/n3.txt";
        QVERIFY(Write(Changed, "rebuild quiet changed marker with more text"));
        Rows[{103, 9}] = RowFor(Changed);
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "changed marker"), 1, 10000);
        QCOMPARE(Reads.load(), 1);

        // 다른 볼륨(HC_TEST_SECOND_VOLUME=<다른 고정 볼륨의 폴더>가 있을 때만): 한 볼륨의 이름 색인을 다시 만들면 다른 볼륨의
        // 본문 쪽 파일은 하나도 열지 않는다(v1은 모든 본문 루트를 다시 훑었다).
        const auto Second = qEnvironmentVariable("HC_TEST_SECOND_VOLUME");
        if (Second.isEmpty() || VolumeId(Second) == VolumeId(Root)) return;
        QTemporaryDir Other(QDir(Second).filePath("hc-content-second-XXXXXX")), OtherData;
        QVERIFY(Other.isValid() && OtherData.isValid());
        const auto OtherRoot = QDir::cleanPath(Other.path());
        QHash<FileKey, SearchRow> OtherRows;
        for (int I = 0; I < 4; ++I) {
            const auto Path = OtherRoot + QStringLiteral("/o%1.txt").arg(I);
            QVERIFY(Write(Path, QStringLiteral("second volume %1 marker").arg(I).toUtf8()));
            OtherRows.insert({quint64(500 + I), 9}, RowFor(Path));
        }
        std::atomic<int> OtherReads = 0;
        testing::SetContentReadObserver([&](const QString& Path) { ++(Path.startsWith(OtherRoot, Qt::CaseInsensitive) ? OtherReads : Reads); });
        ContentIndex Both(OtherData.path(), Options({Root, OtherRoot}), {}, {Root, OtherRoot});
        QVERIFY(!Both.Snapshot({"rebuild quiet","content",{},0,10},std::atomic_bool{false}));
        Both.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        // 전체 범위에는 게시된 볼륨만 포함하고, 미준비 볼륨을 명시하면 다른 범위로 넓히지 않는다.
        QTRY_COMPARE_WITH_TIMEOUT(Count(Both, "rebuild quiet", Root), 8, 20000);
        QCOMPARE(Count(Both, "second volume", OtherRoot), -1);
        QCOMPARE(Count(Both, "rebuild quiet"), 8);
        QCOMPARE(Count(Both, "second volume"), 0);
        const auto Volumes = Both.Status()["volumes"].toArray();
        QCOMPARE(Volumes.size(),2);
        QCOMPARE(Volumes[0].toObject()["state"].toString(),QString("ready"));
        QCOMPARE(Volumes[1].toObject()["state"].toString(),QString("building"));
        Both.NamesChanged(OtherRoot, std::make_shared<FakeNames>(OtherRows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Both), QString("ready"), 20000);
        QCOMPARE(Count(Both, "second volume"), 4);
        Reads = 0;
        OtherReads = 0;
        QVERIFY(Write(Changed, "rebuild quiet changed again with a different length"));
        Rows[{103, 9}] = RowFor(Changed);
        Both.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Both, "changed again"), 1, 10000);
        QCOMPARE(Reads.load(), 1);
        QCOMPARE(OtherReads.load(), 0);
    }

    void ContentFolderSubtreeChanges()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-subtree")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QDir Scope(Source.path());
        QVERIFY(Write(Scope.filePath("included/source/one.txt"), "folder transfer plain marker"));
        QVERIFY(Scope.mkpath("outside"));
        const std::atomic_bool Stop{false};
        const auto Segment = Data.filePath("names.hcix");
        QVERIFY(NameIndex::Build(Scope.path(), Segment, ScopeRules({}, true, 1), Stop));
        auto Base = std::make_shared<NameIndex>();
        QVERIFY(Base->Open(Segment, Scope.path()));
        const auto Folder = Base->Locate(Scope.filePath("included/source"));
        const auto Included = Base->Locate(Scope.filePath("included"));
        const auto Outside = Base->Locate(Scope.filePath("outside"));
        QVERIFY(Folder && Included && Outside);
        const auto Key = Base->FileId(*Folder);
        const auto MakeView = [&](quint32 Parent, QByteArray Leaf) {
            auto View = std::make_shared<VolumeView>();
            View->base_ = Base;
            View->ApplyTree({{Key, {Base->FileId(Parent), std::move(Leaf), 0, Base->Modified(*Folder), FILE_ATTRIBUTE_DIRECTORY}}});
            return ContentNamesOf(View);
        };
        auto Original = std::make_shared<VolumeView>();
        Original->base_ = Base;
        std::atomic<int> Reads = 0;
        testing::SetContentReadObserver([&](const QString&) { ++Reads; });
        const auto Under = Scope.filePath("included");
        ContentIndex Index(Data.path(), Options({Under}), {}, {Scope.path()});
        Index.NamesChanged(Scope.path(), ContentNamesOf(Original), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);
        QCOMPARE(Count(Index, "plain marker"), 1);
        QCOMPARE(Reads.exchange(0), 1);

        QVERIFY(Scope.rename("included/source", "included/same"));
        Index.NamesChanged(Scope.path(), MakeView(*Included, "same"), {{Key, false, true, true}}, false);
        QTest::qWait(1100);
        QCOMPARE(Count(Index, "plain marker"), 1);
        QCOMPARE(Reads.load(), 0);
        const auto Hit = Index.Search({"plain marker", "content", {}}, Stop);
        QVERIFY(Hit && Hit->rows_.size() == 1);
        QCOMPARE(Hit->rows_.first().path_, Scope.filePath("included/same/one.txt"));

        QVERIFY(Scope.rename("included/same", "outside/moved"));
        Index.NamesChanged(Scope.path(), MakeView(*Outside, "moved"), {{Key, false, true, true}}, false);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "plain marker"), 0, 10000);
        // The pending-scope filter hides the hit before the store removes it.
        QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["files"].toInteger(), 0, 10000);
        QCOMPARE(Reads.load(), 0);

        QVERIFY(Scope.rename("outside/moved", "included/back"));
        Index.NamesChanged(Scope.path(), MakeView(*Included, "back"), {{Key, false, true, true}}, false);
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "plain marker"), 1, 10000);
        QCOMPARE(Reads.load(), 1);
    }

    void ContentRestartReconcile()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-restart")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        for (int I = 0; I < 6; ++I) QVERIFY(Write(Source.filePath(QStringLiteral("r%1.txt").arg(I)), QStringLiteral("restart keeper %1").arg(I).toUtf8()));
        QVERIFY(Write(Source.filePath("gone.txt"), "restart vanished text"));
        {
            ContentIndex Index(Data.path(), Options({Source.path()}));
            Index.Refresh();
            QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 20000);
            QCOMPARE(Count(Index, "restart keeper"), 6);
        }
        // 꺼져 있는 동안: 하나 고치고, 하나 지우고, 하나 더한다.
        QVERIFY(Write(Source.filePath("r2.txt"), "restart keeper 2 edited while stopped"));
        QVERIFY(QFile::remove(Source.filePath("gone.txt")));
        QVERIFY(Write(Source.filePath("added.txt"), "restart newcomer text"));
        std::atomic<int> Reads = 0;
        testing::SetContentReadObserver([&](const QString&) { ++Reads; });
        ContentIndex Index(Data.path(), Options({Source.path()}));
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(Count(Index, "restart newcomer"), 1, 20000);
        QCOMPARE(Count(Index, "edited while stopped"), 1);
        QCOMPARE(Count(Index, "restart vanished"), 0);
        QCOMPARE(Count(Index, "restart keeper"), 6);
        QCOMPARE(Reads.load(), 2);
    }

    void ContentCrashChild()
    {
        const auto Spec = qEnvironmentVariable("HC_TEST_CONTENT_CRASH").split('|');
        if (Spec.size() != 2) QSKIP("ContentCrashRestart가 띄운 자식에서만 돈다");
        testing::SetContentCommitSeconds(1);
        ContentIndex Index(Spec[0], Options({Spec[1]}));
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 60000);
        Write(QDir(Spec[0]).filePath("child.ready"), "1");
        // 부모가 강제로 끝낼 때까지 파일을 고치고 알린다(커밋·병합이 계속 일어난다).
        for (int Round = 1; Round < 100000; ++Round) {
            QStringList Changed;
            for (int I = Round % 4; I < 40; I += 4) {
                const auto Path = QDir(Spec[1]).filePath(QStringLiteral("c%1.txt").arg(I));
                Write(Path, QStringLiteral("crash item %1 round %2 %3").arg(I).arg(Round).arg(QString(Round % 7, u'z')).toUtf8());
                Changed.append(Path);
            }
            Index.Changed(Changed);
            QTest::qWait(150);
        }
    }

    void ContentCrashRestart()
    {
        HookReset Reset;
        QTemporaryDir Source(SourceTemplate("hc-content-crash")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        for (int I = 0; I < 40; ++I) QVERIFY(Write(Source.filePath(QStringLiteral("c%1.txt").arg(I)), QStringLiteral("crash item %1 round 0").arg(I).toUtf8()));
        for (int Attempt = 0; Attempt < 3; ++Attempt) {
            QFile::remove(Data.filePath("child.ready"));
            QProcess Child;
            auto Environment = QProcessEnvironment::systemEnvironment();
            Environment.insert("HC_TEST_CONTENT_CRASH", QDir::cleanPath(Data.path()) + '|' + QDir::cleanPath(Source.path()));
            Child.setProcessEnvironment(Environment);
            Child.start(QCoreApplication::applicationFilePath(), {"contentCrashChild"});
            QVERIFY(Child.waitForStarted(10000));
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(Data.filePath("child.ready")), 60000);
            // 커밋·병합이 도는 중 아무 때나 강제 종료(TerminateProcess)
            QTest::qWait(400 + QRandomGenerator::global()->bounded(1600));
            Child.kill();
            QVERIFY(Child.waitForFinished(10000));
            // 남은 추출 워커가 있으면 Job이 함께 끝낸다. 다시 열면 저널 끝을 잘라 내고 Reconcile로 디스크와 맞춘다.
            ContentIndex Index(Data.path(), Options({Source.path()}));
            Index.Refresh();
            QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 30000);
            for (int I = 0; I < 40; ++I) {
                QFile File(Source.filePath(QStringLiteral("c%1.txt").arg(I)));
                QVERIFY(File.open(QIODevice::ReadOnly));
                const auto Text = QString::fromUtf8(File.readAll());
                const auto Round = Text.section(' ', 4, 4);
                QTRY_COMPARE_WITH_TIMEOUT(Count(Index, QStringLiteral("item %1 round %2").arg(I).arg(Round)), 1, 10000);
            }
            QCOMPARE(Count(Index, "crash item"), 40);
        }
    }

    void ContentNameRanks()
    {
        QTemporaryDir Source(SourceTemplate("hc-content-ranks")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const QStringList Names{"b.txt", "a.txt", "C.md", "sub/a2.txt", "sub/z.txt", "10.txt", "9.txt"};
        for (int I = 0; I < Names.size(); ++I) QVERIFY(Write(Source.filePath(Names[I]), QByteArray(I + 1, 'x')));
        std::atomic_bool Stop{false};
        const auto File = Data.filePath("ranks.hcix");
        QVERIFY(NameIndex::Build(Source.path(), File, ScopeRules({}, true, 1), Stop));
        auto Base = std::make_shared<NameIndex>();
        QVERIFY(Base->Open(File, Source.path()));
        auto View = std::make_shared<VolumeView>();
        View->base_ = Base;
        // 델타 행 하나(기본 파일 뒤에 생긴 파일)와 지워진 행 하나를 더한다.
        std::vector<FileKey> Keys;
        QHash<FileKey, SearchRow> Rows;
        for (quint32 I = 0; I < quint32(Base->Count()); ++I) {
            const auto Row = Base->Row(I);
            if (Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY) continue;
            Keys.push_back(Base->FileId(I));
            Rows.insert(Keys.back(), Row);
        }
        QCOMPARE(Keys.size(), size_t(Names.size()));
        const FileKey Added{0xADDull, 0xADDull};
        const SearchRow AddedRow{QDir::cleanPath(Source.path()) + "/aa.txt", 3, Rows.value(Keys.front()).modified_, FILE_ATTRIBUTE_NORMAL};
        const auto Gone = Keys.back();
        View->ApplyTree({{Added, {ScopeRootKey, "aa.txt", AddedRow.size_, AddedRow.modified_, AddedRow.attributes_}},
            {Gone, {{}, {}, 0, 0, 0, EntryKind::Deleted}}});
        Keys.push_back(Added);
        Rows.insert(Added, AddedRow);
        // 후보 행을 찾는 두 길(파일 키로 찾기·이름 색인 전체 훑기)이 같은 순위를 내야 한다. 같은 키가 두 번 와도 같은 순위다.
        Keys.push_back(Keys.front());
        Rows.insert(Keys.back(), Rows.value(Keys.front()));
        for (const auto Path : {ContentRankPath::Scan, ContentRankPath::Lookup})
        for (const auto Column : {SortColumn::Name, SortColumn::Path, SortColumn::Size, SortColumn::Modified}) {
            const auto Snapshot = ContentNamesOf(View, Path);
            QVERIFY(Snapshot);
            for (const bool Descending : {false, true}) {
                std::vector<quint64> Ranks(Keys.size());
                QVERIFY(Snapshot->Ranks(Column, Descending)(Keys, Ranks));
                QCOMPARE(Ranks.back(), Ranks.front());
                // 지워진 행은 끝(UINT64_MAX), 나머지는 order::Less와 같은 순서여야 한다.
                std::vector<size_t> Order(Keys.size());
                std::iota(Order.begin(), Order.end(), size_t(0));
                std::sort(Order.begin(), Order.end(), [&](size_t A, size_t B) { return Ranks[A] != Ranks[B] ? Ranks[A] < Ranks[B] : Keys[A] < Keys[B]; });
                QCOMPARE(Ranks[size_t(std::find(Keys.begin(), Keys.end(), Gone) - Keys.begin())], UINT64_MAX);
                QCOMPARE(Keys[Order.back()], Gone);
                for (size_t I = 1; I + 1 < Order.size(); ++I) {
                    const auto& Before = Rows[Keys[Order[I - 1]]];
                    const auto& After = Rows[Keys[Order[I]]];
                    QVERIFY2(!(Descending ? order::Less(Before, After, Column) : order::Less(After, Before, Column)),
                        qPrintable(QStringLiteral("%1 %2 %3 > %4").arg(int(Column)).arg(Descending).arg(order::Leaf(Before.path_).toString(), order::Leaf(After.path_).toString())));
                }
            }
        }
    }

    void ContentNameCandidates()
    {
        // 이름 색인 스냅샷의 폴더 단위 후보 판정이 행마다 경로를 만드는 판정(기본 구현)과 같은 집합을 내는지 본다.
        QTemporaryDir Source(SourceTemplate("hc-content-candidates")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const QStringList Files{"a.txt", "b.bin", "empty.txt", "big.txt", "sub/c.md", "sub/.git/config.txt", "sub/.GIT/x.txt",
            "node_modules/p/q.js", "keep/node_modules.txt", "data/idx.txt", "data2/d.txt", "skip/me/s.txt", "skip/mex.txt", "deep/1/2/3/e.txt"};
        for (const auto& Name : Files) {
            const QByteArray Body = Name == "empty.txt" ? QByteArray{} : Name == "big.txt" ? QByteArray(5000, 'x') : Name.toUtf8();
            QVERIFY(Write(Source.filePath(Name), Body));
        }
        std::atomic_bool Stop{false};
        const auto File = Data.filePath("candidates.hcix");
        QVERIFY(NameIndex::Build(Source.path(), File, ScopeRules({}, true, 1), Stop));
        auto Base = std::make_shared<NameIndex>();
        QVERIFY(Base->Open(File, Source.path()));
        auto View = std::make_shared<VolumeView>();
        View->base_ = Base;
        const auto RootPath = QDir::cleanPath(Source.path());
        // 델타 행 하나(기본 뒤에 생긴 파일)와 숨긴 기본 행 하나(지워진 파일).
        const FileKey Added{0xADDull, 0xADDull};
        const auto Sub = Base->Locate(RootPath + "/sub");
        const auto Gone = Base->Locate(RootPath + "/deep/1/2/3/e.txt");
        QVERIFY(Sub && Gone);
        View->ApplyTree({{Added, {Base->FileId(*Sub), "new.txt", 4, 133000000000000000ull, FILE_ATTRIBUTE_NORMAL}},
            {Base->FileId(*Gone), {{}, {}, 0, 0, 0, EntryKind::Deleted}}});
        const auto Within = [](const QString& Path, const QString& Folder) {
            const auto Base = QDir::cleanPath(Folder);
            return Path.startsWith(Base, Qt::CaseInsensitive) && (Path.size() == Base.size() || Path.at(Base.size()) == u'/');
        };
        for (const auto& Roots : {QStringList{RootPath}, QStringList{RootPath + "/sub", RootPath + "/deep"}}) {
            ContentNames::CandidateRules Rules;
            Rules.leaf_ = [](QByteArrayView Leaf, quint32 Attributes) { return !(Attributes & FILE_ATTRIBUTE_DIRECTORY) && !Leaf.endsWith(".bin"); };
            Rules.file_ = [](QStringView Leaf, quint64 Size, quint32 Attributes) {
                return !(Attributes & FILE_ATTRIBUTE_DIRECTORY) && Size && Size <= 4096 && !Leaf.endsWith(u".bin");
            };
            Rules.excludedName_ = [](QStringView Name) { return !Name.compare(u".git", Qt::CaseInsensitive) || !Name.compare(u"node_modules", Qt::CaseInsensitive); };
            Rules.excludedFolders_ = {RootPath + "/data", RootPath + "/skip/me", "Z:/elsewhere"};
            Rules.roots_ = Roots;
            Rules.row_ = [&](const SearchRow& Row) {
                if (!Rules.file_(order::Leaf(Row.path_), Row.size_, Row.attributes_)) return false;
                if (!std::any_of(Rules.roots_.cbegin(), Rules.roots_.cend(), [&](const QString& Item) { return Within(Row.path_, Item); })) return false;
                if (std::any_of(Rules.excludedFolders_.cbegin(), Rules.excludedFolders_.cend(), [&](const QString& Item) { return Within(Row.path_, Item); })) return false;
                for (const auto Part : qTokenize(QStringView(Row.path_), u'/')) if (Rules.excludedName_(Part)) return false;
                return true;
            };
            const auto Names = ContentNamesOf(View);
            QVERIFY(Names);
            QMap<FileKey, QString> Fast, Slow;
            const auto Collect = [](QMap<FileKey, QString>& Into) {
                return [&Into](FileKey Key, QStringView Leaf, quint64 Size, quint64 Modified, quint32 Attributes) {
                    Into.insert(Key, QStringLiteral("%1|%2|%3|%4").arg(Leaf).arg(Size).arg(Modified).arg(Attributes));
                    return true;
                };
            };
            QVERIFY(Names->VisitCandidates(Rules, Collect(Fast), Stop));
            QVERIFY(Names->ContentNames::VisitCandidates(Rules, Collect(Slow), Stop));
            QCOMPARE(Fast, Slow);
            QStringList Leaves;
            for (const auto& Value : Fast) Leaves.append(Value.section('|', 0, 0));
            Leaves.sort();
            if (Roots.size() == 1) QCOMPARE(Leaves, (QStringList{"a.txt", "c.md", "d.txt", "mex.txt", "new.txt", "node_modules.txt"}));
            else QCOMPARE(Leaves, (QStringList{"c.md", "new.txt"}));
        }
    }

    void ContentRankMeasure()
    {
        // HC_CONTENT_RANK_DATA=<색인 데이터 폴더>|<루트>: 그 폴더의 이름 색인(.hcix)으로 일괄 순위 콜백만 후보 수별로 잰다.
        // 두 길(Lookup·Scan)의 순서가 같은지도 본다. 경로·이름은 출력하지 않는다.
        const auto Existing = qEnvironmentVariable("HC_CONTENT_RANK_DATA").split('|');
        if (Existing.size() != 2) QSKIP("HC_CONTENT_RANK_DATA가 있을 때만 돈다");
        const auto NameFiles = QDir(Existing[0]).entryList({"vol-*-g*.hcix"}, QDir::Files);
        QCOMPARE(NameFiles.size(), 1);
        auto Base = std::make_shared<NameIndex>();
        QVERIFY(Base->Open(QDir(Existing[0]).filePath(NameFiles.front()), Existing[1]));
        auto View = std::make_shared<VolumeView>();
        View->base_ = Base;
        std::vector<FileKey> All;
        for (quint32 I = 0; I < quint32(Base->Count()); ++I)
            if (!(Base->Attributes(I) & FILE_ATTRIBUTE_DIRECTORY)) All.push_back(Base->FileId(I));
        std::mt19937_64 Random(7);
        std::shuffle(All.begin(), All.end(), Random);
        std::cout << "rows " << Base->Count() << " files " << All.size() << std::endl;
        for (const size_t K : {size_t(100), size_t(1000), size_t(3000), size_t(10000), size_t(30000), size_t(100000), size_t(300000), size_t(1000000)}) {
            if (K > All.size()) break;
            const std::span<const FileKey> Files(All.data(), K);
            for (const auto Column : {SortColumn::Name, SortColumn::Size}) {
                std::vector<quint64> Expected;
                QString Line = QStringLiteral("rank-ms k %1 column %2").arg(K).arg(int(Column));
                for (const auto Path : {ContentRankPath::Scan, ContentRankPath::Lookup, ContentRankPath::Auto}) {
                    const auto Ranks = ContentNamesOf(View, Path)->Ranks(Column, false);
                    std::vector<quint64> Got(K);
                    QList<double> Times;
                    for (int Rep = 0; Rep < 5; ++Rep) {
                        QElapsedTimer Timer;
                        Timer.start();
                        QVERIFY(Ranks(Files, Got));
                        Times.append(double(Timer.nsecsElapsed()) / 1e6);
                    }
                    std::sort(Times.begin(), Times.end());
                    if (Expected.empty()) Expected = Got;
                    else QVERIFY(Got == Expected);
                    Line += QStringLiteral(" %1 %2").arg(Path == ContentRankPath::Scan ? "scan" : Path == ContentRankPath::Lookup ? "lookup" : "auto")
                        .arg(Times[2], 0, 'f', 2);
                }
                std::cout << Line.toStdString() << std::endl;
            }
        }
    }

    void SnippetWireAndText()
    {
        using namespace content;
        std::atomic_bool Cancel{false};
        const auto Find = [&](QStringView Body, QString Query) {
            const auto Boundary = TakeBoundary(Query);
            return Excerpt(NormalizeText(Body), PlanQuery(Query, Boundary), Cancel);
        };
        const auto Row = Find(QStringLiteral("0123456789Alpha\nalpha ") + QString(50, 'y'), "ALPHA");
        QCOMPARE(Row.hits_, 2u);
        QCOMPARE(Row.start_, 7u);
        QCOMPARE(Row.length_, 5u);
        QCOMPARE(Row.text_, QString("…456789alpha alpha ") + QString(33, 'y') + "…");
        QCOMPARE(Find(u"aaaaa", "aa").hits_, 2u);
        QCOMPARE(Find(u"보고서 보고", "ㅂㄱ").hits_, 2u);
        QCOMPARE(Find(u"보고서 보고", "endwith:ㅂㄱ").hits_, 1u);
        QCOMPARE(Find(u"본보고,보고서", "startwith:보고").hits_, 1u);
        QCOMPARE(Find(u"e\u0301COLE", "Éco").text_, QString("école"));
        const auto Emoji = Find(u"🌙12345🌙달", "🌙달");
        QCOMPARE(Emoji.start_, 6u);
        QCOMPARE(Emoji.length_, 3u);
        QVERIFY(Emoji.text_.isValidUtf16());
        QVERIFY(!Find(u"가나다", "ab").hits_);
        Cancel = true;
        QVERIFY(!Find(u"보고서", "ㅂㄱ").hits_);
        QVERIFY(ValidRequest({MaxPayload, Message::Snippet, 0, 17}));
        QVERIFY(!ValidRequest({MaxPayload + 1, Message::Snippet, 0, 17}));
        SnippetRequest Request{"글자", {}};
        QVERIFY(wire::Encode(Request).isEmpty());
        SnippetPage Page;
        for (int I = 0; I < 64; ++I) {
            Request.files_.append({QString("C:/%1.txt").arg(I), quint64(I)});
            Page.rows_.append(I % 2 ? Row : SnippetRow{});
        }
        const auto Bytes = wire::Encode(Request);
        const auto Decoded = wire::DecodeSnippetRequest(Bytes);
        QVERIFY(Decoded && Decoded->files_.size() == 64 && Decoded->files_.last().modified_ == 63);
        auto Reply = wire::Encode(Page);
        const auto Result = wire::DecodeSnippetPage(Reply);
        QVERIFY(Result && Result->rows_.size() == 64);
        QCOMPARE(Result->rows_[1].text_, Row.text_);
        QVERIFY(!wire::DecodeSnippetRequest(Bytes.chopped(1)));
        QVERIFY(!wire::DecodeSnippetRequest(Bytes + 'x'));
        QVERIFY(!wire::DecodeSnippetPage(Reply.chopped(1)));
        QVERIFY(!wire::DecodeSnippetPage(Reply + 'x'));
        auto Invalid = Bytes;
        Invalid[4] = char(0xff);
        QVERIFY(!wire::DecodeSnippetRequest(Invalid));
        Invalid = Bytes;
        Invalid[4 + Request.phrase_.toUtf8().size()] = char(65);
        QVERIFY(!wire::DecodeSnippetRequest(Invalid));
        Invalid[4 + Request.phrase_.toUtf8().size()] = 0;
        QVERIFY(!wire::DecodeSnippetRequest(Invalid));
        Reply[4] = 1; // 빈 행에 일치 수만 넣은 잘못된 응답
        QVERIFY(!wire::DecodeSnippetPage(Reply));
        QVERIFY(!wire::ValidSnippet({QString("🌙"), 1, 1, 1}));
        Request.files_.append({"C:/extra", 1});
        Page.rows_.append(SnippetRow{});
        QVERIFY(wire::Encode(Request).isEmpty());
        QVERIFY(wire::Encode(Page).isEmpty());
        Request.files_.removeLast();
        for (auto& File : Request.files_) File.path_ = QString(32767, 'x');
        QVERIFY(wire::Encode(Request).isEmpty());
        QVERIFY(!wire::DecodeSnippetRequest(QByteArray(MaxPayload + 1, 0)));

        // 기존 v1 서버: Hello만 회신하고 Snippet이 실제로 전송되지 않았는지 본다.
        QLocalServer Old;
        const auto Pipe = QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(Old.listen(Pipe));
        auto Pending = std::async(std::launch::async, [Pipe] {
            IndexClient::Connection Session;
            return ReadSnippets(IndexClient(Pipe), Session, {"xx", {{"C:/a", 1}}}).status_;
        });
        QTRY_VERIFY_WITH_TIMEOUT(Old.hasPendingConnections(), 1000);
        auto* Peer = Old.nextPendingConnection();
        const auto Hello = Frame(Message::Hello, 1, 0, propsWire::Hello());
        QTRY_VERIFY_WITH_TIMEOUT(Peer->bytesAvailable() >= Hello.size(), 1000);
        QCOMPARE(Peer->readAll(), Hello);
        Peer->write(Frame(Message::Hello, 1, Final, R"({"version":1,"mode":"user"})"));
        Peer->flush();
        QTRY_VERIFY_WITH_TIMEOUT(Pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready, 2000);
        QVERIFY(Pending.get() == SnippetStatus::Unsupported);
        QVERIFY(!Peer->bytesAvailable());
    }

    void SnippetServer()
    {
        QTemporaryDir Source(SourceTemplate("hc-snippet")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Path = Source.filePath("a.txt"), Other = Source.filePath("b.txt");
        const auto Bytes = QStringLiteral("before 보고서와 보고 그리고 🌙달").toUtf8();
        QVERIFY(Write(Path, Bytes));
        QVERIFY(Write(Other, Bytes));
        for (int I = 0; I < 62; ++I) QVERIFY(Write(Source.filePath(QString("sample%1.txt").arg(I)), Bytes));
        const auto Pipe = "hc-snippet-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        IndexConfig Config(Data.filePath("config.json"));
        auto Settings = DefaultIndexerConfig();
        Settings["content"] = Options({Source.path()}, {{"enabled", true}});
        QVERIFY(Config.Save(QJsonDocument(Settings).toJson()));
        QProcess Server;
        Server.start(QCoreApplication::applicationDirPath() + "/hc-indexd.exe", {"user", "--root", Source.path(),
            "--data", Data.filePath("data"), "--config", Data.filePath("config.json"), "--pipe", Pipe});
        QVERIFY(Server.waitForStarted());
        IndexClient Client(Pipe);
        const auto Close = qScopeGuard([&] {
            Client.Request(Message::Shutdown, {}, 3000);
            if (Server.state() != QProcess::NotRunning) Server.waitForFinished(5000);
        });
        IndexClient::Connection Session;
        SearchRequest Query{"보고", "content", Source.path(), 0, 1};
        const auto First = [&] {
            const auto Reply = Client.Request(Session, Message::Query, wire::Encode(Query), 3000);
            return Reply ? wire::DecodePage(*Reply).value_or(SearchPage{}) : SearchPage{};
        };
        SearchPage Page;
        QTRY_VERIFY_WITH_TIMEOUT((Page = First()).rows_.size() == 1, 15000);
        const auto File = Page.rows_.front();
        QCOMPARE(File.path_, Path);
        SnippetRequest Request{"ㅂㄱ", {{Path, File.modified_}, {Path, File.modified_ + 1}, {Source.filePath("absent"), 0}}};
        const auto Parts = ReadSnippets(Client, Session, Request);
        QVERIFY(Parts.status_ == SnippetStatus::Ok);
        QCOMPARE(Parts.page_.rows_.size(), 3);
        QCOMPARE(Parts.page_.rows_[0].hits_, 2u);
        QCOMPARE(Parts.page_.rows_[0].text_.mid(Parts.page_.rows_[0].start_, Parts.page_.rows_[0].length_), QString("보고"));
        QVERIFY(!Parts.page_.rows_[1].hits_ && !Parts.page_.rows_[2].hits_);
        Query.revision_ = Page.revision_;
        Query.offset_ = 1;
        const auto Next = Client.Request(Session, Message::Page, wire::Encode(Query), 3000);
        QVERIFY(Next);
        const auto Second = wire::DecodePage(*Next);
        QVERIFY(Second && Second->rows_.size() == 1 && Second->rows_.front().path_ == Other);
        Request.files_.clear();
        Query.limit_ = 64;
        Query.revision_ = Query.offset_ = 0;
        const auto All = First();
        QCOMPARE(All.rows_.size(), 64);
        for (const auto& Row : All.rows_) Request.files_.append({Row.path_, Row.modified_});
        QElapsedTimer Timer;
        Timer.start();
        const auto Many = ReadSnippets(Client, Session, Request);
        const auto Time = Timer.nsecsElapsed();
        QVERIFY(Many.status_ == SnippetStatus::Ok && Many.page_.rows_.size() == 64);
        for (const auto& Item : Many.page_.rows_) QCOMPARE(Item.hits_, 2u);
        qInfo() << "snippet rows/request bytes/reply bytes/microseconds" << Many.page_.rows_.size()
                << wire::Encode(Request).size() << wire::Encode(Many.page_).size() << Time / 1000;
        std::stop_source Stop;
        Stop.request_stop();
        QVERIFY(ReadSnippets(Client, Session, Request, Stop.get_token()).status_ == SnippetStatus::Cancelled);
        // 한 번의 쓰기로 작업과 취소를 보내어 작업 풀의 완료 통지보다 먼저 취소한다.
        QLocalSocket Stream;
        Stream.connectToServer(Pipe);
        QVERIFY(Stream.waitForConnected(2000));
        QByteArray Id;
        wire::Append(Id, quint32(31));
        const auto Both = Frame(Message::Snippet, 31, 0, wire::Encode(Request)) + Frame(Message::Cancel, 32, 0, Id);
        QCOMPARE(Stream.write(Both), Both.size());
        Stream.flush();
        const auto Expected = Frame(Message::Cancel, 32, Final, "found") + Frame(Message::Snippet, 31, Final | Cancelled, {});
        QTRY_VERIFY_WITH_TIMEOUT(Stream.bytesAvailable() >= Expected.size(), 3000);
        QCOMPARE(Stream.readAll(), Expected);
        Request.files_.resize(1);
        QVERIFY(QFile::rename(Path, Source.filePath("moved.txt")));
        const auto Moved = ReadSnippets(Client, Session, Request);
        QVERIFY(Moved.status_ == SnippetStatus::Ok && !Moved.page_.rows_.first().hits_);
        QVERIFY(Write(Path, "changed"));
        const auto Changed = ReadSnippets(Client, Session, Request);
        QVERIFY(Changed.status_ == SnippetStatus::Ok && !Changed.page_.rows_.first().hits_);
        QVERIFY(QFile::remove(Path));
        const auto Deleted = ReadSnippets(Client, Session, Request);
        QVERIFY(Deleted.status_ == SnippetStatus::Ok && !Deleted.page_.rows_.first().hits_);
    }

    void ContentPageWire()
    {
        SearchPage Exact{3, {{"C:/a.txt", 1, 2, 3}}, 9};
        const auto Bytes = wire::Encode(Exact);
        // 정확한 페이지는 꼬리가 없다(예전 바이트와 같다): 8 + 8 + 4 + (4 + 8 + 8 + 8 + 4)
        QCOMPARE(Bytes.size(), 8 + 8 + 4 + 4 + 8 + 8 + 8 + 4);
        auto Decoded = wire::DecodePage(Bytes);
        QVERIFY(Decoded && !Decoded->approximate_ && Decoded->total_ == 3 && Decoded->rows_.size() == 1);
        auto Approximate = Exact;
        Approximate.approximate_ = true;
        const auto Tail = wire::Encode(Approximate);
        QCOMPARE(Tail.size(), Bytes.size() + 1);
        Decoded = wire::DecodePage(Tail);
        QVERIFY(Decoded && Decoded->approximate_ && Decoded->rows_.front().path_ == "C:/a.txt");
        // 모르는 꼬리 비트, 남는 바이트, 0 표시는 거부한다. 건수 < 행 수도 거부한다.
        auto Bad = Tail;
        Bad.back() = char(0x02);
        QVERIFY(!wire::DecodePage(Bad));
        QVERIFY(!wire::DecodePage(Tail + QByteArray(1, '\0')));
        QVERIFY(!wire::DecodePage(Bytes + QByteArray(1, '\0')));
        SearchPage Short{0, {{"C:/a.txt", 1, 2, 3}}, 9, true};
        QVERIFY(!wire::DecodePage(wire::Encode(Short)));
    }

    void ContentShadowMeasure()
    {
        // HC_CONTENT_SHADOW_PACK=<표본 팩 폴더> 또는 HC_CONTENT_SHADOW_DATA=<색인 데이터 폴더>|<본문 루트>, 작업 폴더 HC_CONTENT_SHADOW_WORK.
        // 경로·본문은 출력하지 않고 질의와 개수만 낸다. 그림자 로그(compare.log)는 데이터 폴더 안에 남는다(로컬 전용).
        const auto Pack = qEnvironmentVariable("HC_CONTENT_SHADOW_PACK");
        const auto Existing = qEnvironmentVariable("HC_CONTENT_SHADOW_DATA").split('|');
        const auto Work = qEnvironmentVariable("HC_CONTENT_SHADOW_WORK");
        if ((Pack.isEmpty() && Existing.size() != 2) || Work.isEmpty()) QSKIP("HC_CONTENT_SHADOW_PACK 또는 HC_CONTENT_SHADOW_DATA와 HC_CONTENT_SHADOW_WORK가 있을 때만 돈다");
        HookReset Reset;
        const auto All = content::bench::LoadQueries();
        QVERIFY(All && !All->isEmpty());
        // 제품 본문 검색은 정규화한 질의가 2자 이상이어야 한다(v1과 같음). 그보다 짧은 질의(한 글자·공백·빈 질의)는 비교에서 뺀다.
        QStringList Eligible;
        for (const auto& Query : *All) if (content::NormalizeText(Query).size() >= 2) Eligible.append(Query);
        const auto* Queries = &Eligible;
        std::cout << "queries " << All->size() << " eligible " << Eligible.size() << std::endl;
        // 질의 × (보통·startwith·endwith)를 모아 본문을 한 번만 훑어 비교한다.
        qputenv("HC_CONTENT_SHADOW", "1");
        qputenv("HC_CONTENT_SHADOW_BATCH", QByteArray::number(Queries->size() * 3));
        const auto Unset = qScopeGuard([] { qunsetenv("HC_CONTENT_SHADOW"); qunsetenv("HC_CONTENT_SHADOW_BATCH"); });
        std::unique_ptr<ContentIndex> Index;
        QElapsedTimer Timer;
        Timer.start();
        if (!Pack.isEmpty()) {
            // 팩 문서를 파일로 풀지 않는다: 이름 원본에 가짜 경로를, 읽기 훅에 팩 안 위치를 준다.
            const auto Root = QDir::cleanPath(QDir(Work).filePath("pack-root"));
            QVERIFY(QDir().mkpath(Root));
            struct Slice { int part_; qint64 offset_; quint32 bytes_; };
            auto Slices = std::make_shared<QHash<QString, Slice>>();
            auto Parts = std::make_shared<QStringList>();
            QHash<FileKey, SearchRow> Rows;
            for (const auto& Info : QDir(Pack).entryInfoList({"*.bin"}, QDir::Files, QDir::Name)) {
                QFile Part(Info.absoluteFilePath());
                QVERIFY(Part.open(QIODevice::ReadOnly));
                Parts->append(Info.absoluteFilePath());
                while (Part.pos() < Part.size()) {
                    const auto Header = Part.read(16);
                    QCOMPARE(Header.size(), 16);
                    const auto NameBytes = qFromLittleEndian<quint32>(Header.constData());
                    const auto BodyBytes = qFromLittleEndian<quint32>(Header.constData() + 12);
                    QVERIFY(Part.seek(Part.pos() + NameBytes));
                    const auto Id = quint64(Rows.size() + 1);
                    const auto Path = Root + QStringLiteral("/d%1/p%2.txt").arg(Id / 1000).arg(Id);
                    Slices->insert(Path, {int(Parts->size() - 1), Part.pos(), BodyBytes});
                    Rows.insert({Id, 0x5EEDull}, {Path, quint64(BodyBytes ? BodyBytes : 1), 133000000000000000ull, FILE_ATTRIBUTE_NORMAL});
                    QVERIFY(Part.seek(Part.pos() + BodyBytes));
                }
            }
            testing::SetContentReader([Slices, Parts](const QString& Path) -> std::optional<QByteArray> {
                const auto It = Slices->constFind(Path);
                if (It == Slices->cend()) return std::nullopt;
                QFile Part(Parts->at(It->part_));
                if (!Part.open(QIODevice::ReadOnly) || !Part.seek(It->offset_)) return QByteArray{};
                return Part.read(It->bytes_);
            });
            auto Config = Options({Root}, {{"maxFileKb", 16384}});
            Index = std::make_unique<ContentIndex>(QDir(Work).filePath("pack-data"), Config, QStringList{}, QStringList{Root});
            Index->NamesChanged(Root, std::make_shared<FakeNames>(std::move(Rows)), {}, true);
        } else {
            // 이미 만든 색인(D: 실측): 같은 데이터 폴더의 이름 색인(.hcix)을 열어 제품과 같은 이름 원본으로 붙인다.
            // 폴더를 다시 훑지 않으므로 경로 수백만 개를 메모리에 들지 않는다.
            const auto NameFiles = QDir(Existing[0]).entryList({"vol-*-g*.hcix"}, QDir::Files);
            QCOMPARE(NameFiles.size(), 1);
            auto Base = std::make_shared<NameIndex>();
            QVERIFY(Base->Open(QDir(Existing[0]).filePath(NameFiles.front()), Existing[1]));
            auto View = std::make_shared<VolumeView>();
            View->base_ = std::move(Base);
            const auto Root = QDir::cleanPath(Existing[1]);
            // 엔진 유휴 병합(기본 전체 재작성, 작업 집합 수 GB)이 비교와 겹치지 않게 타이머를 끈다. Reconcile 변경은 ContentIndex가 커밋한다.
            testing::SetContentCommitSeconds(-1);
            Index = std::make_unique<ContentIndex>(Existing[0], Options({}, {{"exclude", QJsonArray{".git", "_build", "node_modules"}}}),
                QStringList{Root}, QStringList{Root});
            Index->NamesChanged(Root, ContentNamesOf(View), {}, true);
        }
        QTRY_COMPARE_WITH_TIMEOUT(State(*Index), QString("ready"), 6 * 3600 * 1000);
        FILETIME Created{}, Exited{}, Kernel{}, User{};
        GetProcessTimes(GetCurrentProcess(), &Created, &Exited, &Kernel, &User);
        const auto Ticks = [](FILETIME Time) { return (quint64(Time.dwHighDateTime) << 32) | Time.dwLowDateTime; };
        std::cout << "ready-ms " << Timer.elapsed() << " process-cpu-ms " << (Ticks(Kernel) + Ticks(User)) / 10000
                  << " files " << Index->Status()["files"].toInteger() << std::endl;
        const std::atomic_bool Cancel{false};
        Timer.restart();
        int Issued = 0;
        for (const auto* Prefix : {"", "startwith:", "endwith:"}) {
            for (const auto& Query : *Queries) {
                const auto Snapshot = Index->Snapshot({QString::fromLatin1(Prefix) + Query, "content", {}, 0, 100}, Cancel);
                if (!Snapshot) std::cout << "skip " << Prefix << "(query " << Queries->indexOf(Query) << ")" << std::endl;
                else ++Issued;
            }
        }
        const auto Shadow = Index->Status()["shadow"].toObject();
        std::cout << "shadow queries " << Shadow["queries"].toInteger() << " mismatches " << Shadow["mismatches"].toInteger()
                  << " stale " << Shadow["stale"].toInteger() << " unjudged " << Shadow["unjudged"].toInteger()
                  << " compare-ms " << Timer.elapsed() << std::endl;
        QCOMPARE(Issued, int(Queries->size() * 3));
        QCOMPARE(Shadow["queries"].toInteger(), qint64(Issued));
        QCOMPARE(Shadow["mismatches"].toInteger(), 0);
        // 처음부터 그림자를 켠 팩 실행에는 그림자와 다른 파일이 없어야 한다. 이미 만든 색인(D:)은 그림자를 끈 실행에서 반영된
        // 변경이 있을 수 있어 그 수만 보고한다.
        if (!Pack.isEmpty()) {
            QCOMPARE(Shadow["stale"].toInteger(), 0);
            QCOMPARE(Shadow["unjudged"].toInteger(), 0);
        }
    }

    void ContentUpdateMeasure()
    {
        // 파일 읽기는 훅이 메모리에서 주므로(Defender·디스크 제외) 재는 값은 해시 → 디코딩 → 정규화 → 토큰화 → 델타 → 커밋의 CPU다.
        const auto Pack = qEnvironmentVariable("HC_CONTENT_UPDATE_PACK");
        const auto Work = qEnvironmentVariable("HC_CONTENT_SHADOW_WORK");
        if (Pack.isEmpty() || Work.isEmpty()) QSKIP("HC_CONTENT_UPDATE_PACK과 HC_CONTENT_SHADOW_WORK가 있을 때만 돈다");
        HookReset Reset;
        const auto Root = QDir::cleanPath(QDir(Work).filePath("update-root"));
        QVERIFY(QDir().mkpath(Root));
        // 본문은 메모리에 올리지 않고 팩 안 위치만 들고 읽는다(표본 1.1 GB).
        QHash<FileKey, SearchRow> Rows;
        struct Slice { int part_; qint64 offset_; quint32 bytes_; };
        auto Slices = std::make_shared<QHash<QString, Slice>>();
        auto Parts = std::make_shared<QStringList>();
        auto Revision = std::make_shared<std::atomic<int>>(0);
        for (const auto& Info : QDir(Pack).entryInfoList({"*.bin"}, QDir::Files, QDir::Name)) {
            QFile Part(Info.absoluteFilePath());
            QVERIFY(Part.open(QIODevice::ReadOnly));
            Parts->append(Info.absoluteFilePath());
            while (Part.pos() < Part.size()) {
                const auto Header = Part.read(16);
                QCOMPARE(Header.size(), 16);
                const auto NameBytes = qFromLittleEndian<quint32>(Header.constData());
                const auto BodyBytes = qFromLittleEndian<quint32>(Header.constData() + 12);
                QVERIFY(Part.seek(Part.pos() + NameBytes));
                const auto Id = quint64(Rows.size() + 1);
                const auto Path = Root + QStringLiteral("/d%1/p%2.txt").arg(Id / 1000).arg(Id);
                Slices->insert(Path, {int(Parts->size() - 1), Part.pos(), BodyBytes});
                Rows.insert({Id, 0xF00Dull}, {Path, quint64(BodyBytes ? BodyBytes : 1), 133000000000000000ull, FILE_ATTRIBUTE_NORMAL});
                QVERIFY(Part.seek(Part.pos() + BodyBytes));
            }
        }
        testing::SetContentReader([Slices, Parts, Revision](const QString& Path) -> std::optional<QByteArray> {
            const auto It = Slices->constFind(Path);
            if (It == Slices->cend()) return std::nullopt;
            QFile Part(Parts->at(It->part_));
            if (!Part.open(QIODevice::ReadOnly) || !Part.seek(It->offset_)) return QByteArray{};
            auto Body = Part.read(It->bytes_);
            const int Round = Revision->load();
            return Round ? Body + "\nupdate revision " + QByteArray::number(Round) : Body;
        });
        ContentIndex Index(QDir(Work).filePath("update-data"), Options({Root}, {{"maxFileKb", 16384}}), {}, {Root});
        Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), {}, true);
        QTRY_COMPARE_WITH_TIMEOUT(State(Index), QString("ready"), 3600 * 1000);
        std::atomic<int> Reads = 0;
        testing::SetContentReadObserver([&](const QString&) { ++Reads; });
        const auto Cpu = [] {
            FILETIME Create{}, Exit{}, Kernel{}, User{};
            GetProcessTimes(GetCurrentProcess(), &Create, &Exit, &Kernel, &User);
            return (quint64(Kernel.dwHighDateTime) << 32 | Kernel.dwLowDateTime) + (quint64(User.dwHighDateTime) << 32 | User.dwLowDateTime);
        };
        constexpr int Files = 10000;
        std::vector<FileKey> Keys;
        for (auto It = Rows.cbegin(); It != Rows.cend() && int(Keys.size()) < Files; ++It) Keys.push_back(It.key());
        for (int Round = 1; Round <= 2; ++Round) {
            *Revision = Round;
            QList<ContentKeyChange> Changes;
            for (const auto Key : Keys) {
                auto& Row = Rows[Key];
                Row.modified_ += 10000000;
                Row.size_ += 20;
                Changes.append({Key, true});
            }
            const auto Before = Cpu();
            QElapsedTimer Wall;
            Wall.start();
            Index.NamesChanged(Root, std::make_shared<FakeNames>(Rows), Changes, false);
            // 처리 완료는 읽기 훅 횟수로 본다(검색으로 확인하면 그 CPU가 섞인다). 마지막 파일의 Upsert가 끝나도록 잠깐 더 기다린다.
            QTRY_VERIFY_WITH_TIMEOUT(Reads.load() >= Files * Round, 600000);
            QTest::qWait(300);
            const auto Used = Cpu() - Before;
            QCOMPARE(Count(Index, QStringLiteral("update revision %1").arg(Round)), qint64(Files));
            std::cout << "update round " << Round << " files " << Files << " cpu-ms-per-file " << double(Used) / 1e4 / Files
                      << " wall-ms " << Wall.elapsed() << std::endl;
        }
    }

    void ContentMemoryMeasure()
    {
        const auto Folder = qEnvironmentVariable("HC_CONTENT_MEMORY_DATA");
        if (Folder.isEmpty()) QSKIP("HC_CONTENT_MEMORY_DATA가 있을 때만 돈다");
        const auto Private = [] {
            PROCESS_MEMORY_COUNTERS_EX Counters{};
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Counters), sizeof(Counters));
            return qint64(Counters.PrivateUsage);
        };
        for (const auto& Journal : QDir(Folder).entryList({"vol-*.hccj"}, QDir::Files)) {
            const auto Key = Journal.chopped(5);
            const auto Start = Private();
            content::VolumeOptions Options;
            Options.commitSeconds_ = 0;   // 타이머(커밋·병합) 없이 연 상태만 잰다
            auto Store = std::make_unique<content::VolumeStore>(Folder, Key, Options);
            QVERIFY(Store->Open());
            const auto Opened = Private();
            const auto Stats = Store->Stats();
            const std::atomic_bool Cancel{false};
            {
                const auto Search = Store->Search(u"include", {}, {}, &Cancel);
                QVERIFY(Search);
                const auto During = Private();
                QVERIFY(Search->Page(0, 100, &Cancel));
                std::cout << "search-include-private-mb " << double(During - Opened) / 1048576 << std::endl;
            }
            const auto After = Private();
            Store.reset();
            const auto Closed = Private();
            std::cout << "engine-open-private-mb " << double(Opened - Start) / 1048576 << " after-search-mb " << double(After - Start) / 1048576
                      << " after-close-mb " << double(Closed - Start) / 1048576 << " files " << Stats.catalog_.files_ << " contents " << Stats.catalog_.contents_ << std::endl;
        }
    }

    void ContentDefenderStatus()
    {
        // 등록·해제는 관리자 권한이 필요해 자동 시험에서 하지 않는다(설정 화면 → 관리자 도우미 index.defender).
        const auto Status = hc::system::QueryDefenderStatus();
        if (Status.availability == hc::system::DefenderAvailability::Unknown) QSKIP("Defender 상태를 읽을 수 없는 환경");
        if (Status.availability != hc::system::DefenderAvailability::Active) return;
        HANDLE Token = nullptr;
        TOKEN_ELEVATION Elevation{};
        DWORD Size = 0;
        QVERIFY(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token));
        GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Size);
        CloseHandle(Token);
        uint32_t Error = 0;
        const auto Excluded = hc::system::DefenderProcessExcluded(L"C:\\hc-content-test\\not-installed\\hc-indexd.exe", &Error);
        // 일반 권한으로는 목록이 가려진다(설정 화면이 마지막 등록 결과를 보이는 이유). 관리자면 이 가짜 경로는 목록에 없다.
        if (!Elevation.TokenIsElevated) QVERIFY(!Excluded);
        else QVERIFY(Excluded && !*Excluded);
    }

    void ContentDataFiles()
    {
        const QString Guid = "{0f1e2d3c-4b5a-6978-8796-a5b4c3d2e1f0}";
        for (const auto& Name : {"vol-" + Guid + "-0123456789abcdef-g4.hcix", "vol-" + Guid + "-0123456789abcdef.hcj",
            "vol-" + Guid + "-0123456789abcdef01234567-0123456789abcdef.hcj",
            "vol-" + Guid + "-0123456789abcdef-c12.hcci", "vol-" + Guid.toUpper() + "-0123456789ABCDEF.hccj",
            "vol-" + Guid + "-0123456789abcdef.fold-base-a1B2c3", "vol-" + Guid + "-0123456789abcdef.fold-delta-zzzzzz",
            "vol-" + Guid + "-0123456789abcdef.fold-pos-000000", "vol-" + Guid + "-0123456789abcdef.hccj.swap-Ab12Cd",
            "vol-props-" + Guid + "-0123456789abcdef-c5.hcci", "vol-props-" + Guid + "-0123456789abcdef.hccj",
            QString("props-state.json"), QString("content-state.json"), QString("content.db"), QString("content.db-wal"), QString("hc-indexd.log.1")})
            QVERIFY2(IndexDataFile(Name), qPrintable(Name));
        for (const auto& Name : {"vol-" + Guid + "-0123456789abcde-c1.hcci", "vol-" + Guid + "-0123456789abcdef-c.hcci",
            "vol-" + Guid + "-0123456789abcdef.fold-base-12345", "vol-" + Guid + "-0123456789abcdef.hccj.swap-1234567",
            "vol-" + Guid + "-0123456789abcdef-c1.hcci.tmp", QString("content-state.json.bak"), QString("notes.txt"),
            QString("..\\content.db"), "vol-" + Guid + "-0123456789abcdef.fold-other-123456"})
            QVERIFY2(!IndexDataFile(Name), qPrintable(Name));

        // 설정 검증: tokenizer hcko1·hcko2, 포스팅 상한 범위, 색인 파일 위치(빈 값 또는 로컬 절대 경로).
        QTemporaryDir Folder;
        const auto Check = [&](const std::function<void(QJsonObject&)>& Edit) {
            auto Full = DefaultIndexerConfig();
            auto Content = Full["content"].toObject();
            Edit(Content);
            Full["content"] = Content;
            const auto Path = Folder.filePath("HyperIndexer.json");
            Write(Path, QJsonDocument(Full).toJson());
            IndexConfig Config(Path);
            return Config.Load();
        };
        QVERIFY(Check([](QJsonObject&) {}));
        QCOMPARE(DefaultIndexerConfig()["content"].toObject()["tokenizer"].toString(), QString("hcko2"));
        QVERIFY(!Check([](QJsonObject& C) { C["tokenizer"] = "hcko3"; }));
        QVERIFY(Check([](QJsonObject& C) { C["updatePostings"] = 100000; C["buildPostings"] = 32000000; }));
        QVERIFY(!Check([](QJsonObject& C) { C["updatePostings"] = 99999; }));
        QVERIFY(!Check([](QJsonObject& C) { C["buildPostings"] = 32000001; }));
        QVERIFY(Check([](QJsonObject& C) { C["location"] = "D:/Index"; }));
        QVERIFY(!Check([](QJsonObject& C) { C["location"] = "relative/index"; }));
        QVERIFY(!Check([](QJsonObject& C) { C["stripHtml"] = "yes"; }));
    }

    void IndexLatencyMeasure()
    {
        // 환경 변수: HC_INDEX_LATENCY_PIPE(떠 있는 hc-indexd 파이프), HC_INDEX_LATENCY_DIR(자기 소유 폴더, 색인 루트 안),
        // HC_INDEX_LATENCY_OUT(결과 JSON), HC_INDEX_LATENCY_SCENARIOS(basic,busy,bulk,idle), HC_INDEX_LATENCY_REPS(25),
        // HC_INDEX_LATENCY_IDLE_S(600), HC_INDEX_LATENCY_CONTENT(1 = 본문도 잰다), HC_INDEX_LATENCY_TAG(결과 표시).
        // 오래 도는 시험이므로 QTEST_FUNCTION_TIMEOUT을 늘려 부른다.
        const auto Pipe = qEnvironmentVariable("HC_INDEX_LATENCY_PIPE");
        const auto Output = qEnvironmentVariable("HC_INDEX_LATENCY_OUT");
        const auto Folder = QDir::cleanPath(QDir::fromNativeSeparators(qEnvironmentVariable("HC_INDEX_LATENCY_DIR")));
        if (Pipe.isEmpty() || Output.isEmpty() || qEnvironmentVariable("HC_INDEX_LATENCY_DIR").isEmpty())
            QSKIP("HC_INDEX_LATENCY_PIPE·HC_INDEX_LATENCY_DIR·HC_INDEX_LATENCY_OUT이 있을 때만 돈다");
        const auto Scenarios = qEnvironmentVariable("HC_INDEX_LATENCY_SCENARIOS", "basic").split(',', Qt::SkipEmptyParts);
        const int Reps = std::max(1, qEnvironmentVariableIntValue("HC_INDEX_LATENCY_REPS") > 0 ? qEnvironmentVariableIntValue("HC_INDEX_LATENCY_REPS") : 25);
        const int IdleSeconds = qEnvironmentVariableIntValue("HC_INDEX_LATENCY_IDLE_S") > 0 ? qEnvironmentVariableIntValue("HC_INDEX_LATENCY_IDLE_S") : 600;
        const bool Bodies = qEnvironmentVariable("HC_INDEX_LATENCY_CONTENT", "1") != "0";
        QVERIFY(QFileInfo(Folder).isDir());
        IndexClient Client(Pipe);
        QVERIFY(Client.Request(Message::Ping, {}, 2000).has_value());
        const auto Run = QString::number(QRandomGenerator::global()->generate() | 0x10000000u, 16);
        // 확인 간격(수 ms)을 기본 타이머 틱(15.6 ms)으로 늘리지 않도록 고해상도 대기 타이머를 쓴다.
        const auto NapTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        QVERIFY(NapTimer);
        const auto CloseNapTimer = qScopeGuard([&] { CloseHandle(NapTimer); });
        const auto Nap = [&](int Milliseconds) {
            LARGE_INTEGER Due{};
            Due.QuadPart = -10000LL * Milliseconds;
            if (SetWaitableTimer(NapTimer, &Due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(NapTimer, INFINITE);
        };
        std::mt19937 Random(QRandomGenerator::global()->generate());
        const auto Pause = [&](int Low, int High) { QThread::msleep(std::uniform_int_distribution<int>(Low, High)(Random)); };

        QList<double> QueryMs;
        const auto Ask = [&](const SearchRequest& Request) -> std::optional<SearchPage> {
            QElapsedTimer Timer;
            Timer.start();
            const auto Reply = Client.Request(Message::Query, wire::Encode(Request), 10000);
            QueryMs.append(double(Timer.nsecsElapsed()) / 1e6);
            return Reply ? wire::DecodePage(*Reply) : std::nullopt;
        };
        const auto NameCount = [&](const QString& Text, const QString& Scope) -> qint64 {
            const auto Page = Ask(SearchRequest{Text, "contains", Scope, 0, 1});
            return Page ? qint64(Page->total_) : -1;
        };
        // 한 파일짜리 본문 질의: 확인된 행이 있으면 보인 것이다(근사 건수와 관계없이).
        const auto BodyRows = [&](const QString& Text, const QString& Scope) -> qint64 {
            const auto Page = Ask(SearchRequest{Text, "content", Scope, 0, 10});
            return Page ? qint64(Page->rows_.size()) : -1;
        };
        // 많은 파일의 본문 질의: 같은 커서로 근사 표시가 꺼질 때까지 다시 물어 정확 건수를 받는다(hc-indexd bench --exact와 같다).
        const auto BodyExact = [&](const QString& Text, const QString& Scope) -> qint64 {
            IndexClient::Connection Session;
            SearchRequest Request{Text, "content", Scope, 0, 1};
            auto Reply = Client.Request(Session, Message::Query, wire::Encode(Request), 30000);
            auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
            QElapsedTimer Timer;
            Timer.start();
            while (Page && Page->approximate_ && Timer.elapsed() < 60000) {
                QThread::msleep(20);
                Request.revision_ = Page->revision_;
                Reply = Client.Request(Session, Message::Page, wire::Encode(Request), 30000);
                Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
            }
            return Page && !Page->approximate_ ? qint64(Page->total_) : -1;
        };
        const auto Put = [](const QString& Path, const QByteArray& Bytes) {
            QFile File(Path);
            if (!File.open(QIODevice::WriteOnly | QIODevice::Truncate) || File.write(Bytes) != Bytes.size()) return false;
            File.close();
            return true;
        };
        // 볼륨 상태에서 숫자 항목만 남긴다(데이터 폴더 경로 등은 결과에 쓰지 않는다).
        const auto VolumeCounters = [&] {
            QJsonArray Result;
            const auto Reply = Client.Request(Message::Stats, {}, 5000);
            if (!Reply) return Result;
            for (const auto& Item : QJsonDocument::fromJson(*Reply).object()["volumes"].toArray()) {
                const auto V = Item.toObject();
                QJsonObject Kept;
                for (const auto* Key : {"filesystem", "state", "waitJournal", "pollMs", "notify", "wakes", "polls", "ignoredWakes", "generation", "entries"})
                    if (V.contains(QLatin1String(Key))) Kept.insert(QLatin1String(Key), V[QLatin1String(Key)]);
                Result.append(Kept);
            }
            return Result;
        };

        struct Metric { QList<double> samples_; int timeouts_ = 0; };
        QMap<QString, Metric> Metrics;
        // Checks를 함께 돌려 각각 처음 참이 된 시각(Start부터 ms)을 표본으로 적는다. TimeoutMs가 지나면 시간 초과로 센다.
        using Check = std::pair<QString, std::function<bool()>>;
        const auto Watch = [&](const QElapsedTimer& Start, int TimeoutMs, int PollMs, const std::vector<Check>& Checks) {
            std::vector<double> At(Checks.size(), -1);
            for (size_t Left = Checks.size(); Left;) {
                for (size_t I = 0; I < Checks.size(); ++I)
                    if (At[I] < 0 && Checks[I].second()) { At[I] = double(Start.nsecsElapsed()) / 1e6; --Left; }
                if (!Left || Start.elapsed() > TimeoutMs) break;
                Nap(PollMs);
            }
            for (size_t I = 0; I < Checks.size(); ++I) {
                auto& Item = Metrics[Checks[I].first];
                if (At[I] < 0) ++Item.timeouts_;
                else Item.samples_.append(At[I]);
            }
        };
        const auto Number = [](int Value, int Width) { return QStringLiteral("%1").arg(Value, Width, 10, QChar('0')); };
        QJsonObject Result{{"tag", qEnvironmentVariable("HC_INDEX_LATENCY_TAG")}, {"reps", Reps}, {"scenarios", QJsonArray::fromStringList(Scenarios)},
            {"countersBefore", VolumeCounters()}};

        if (Scenarios.contains("basic")) {
            // 만들기 → 고치기 → 이름 바꾸기 → 지우기. 사이에 0.4~1.6 s를 쉬어 주기 읽기의 위상을 고르게 섞는다.
            for (int I = 0; I < Reps; ++I) {
                const auto N = Number(I, 3);
                const auto Created = "hclat-" + Run + "-" + N, Renamed = "hclatr-" + Run + "-" + N;
                const auto First = "qzx" + Run + "c" + N, Second = "qzx" + Run + "m" + N;
                const auto Path = Folder + "/" + Created + ".txt", Moved = Folder + "/" + Renamed + ".txt";
                QVERIFY(Put(Path, "latency probe " + First.toUtf8() + "\r\n"));
                QElapsedTimer Start;
                Start.start();
                std::vector<Check> Checks{{"create.name", [&] { return NameCount(Created, Folder) == 1; }}};
                if (Bodies) Checks.push_back({"create.content", [&] { return BodyRows(First, Folder) >= 1; }});
                Watch(Start, 15000, 5, Checks);
                Pause(400, 1600);
                QVERIFY(Put(Path, "latency probe " + Second.toUtf8() + "\r\n"));
                Start.restart();
                if (Bodies) Watch(Start, 15000, 5, {{"modify.content", [&] { return BodyRows(Second, Folder) >= 1; }}});
                Pause(400, 1600);
                QVERIFY(QFile::rename(Path, Moved));
                Start.restart();
                Watch(Start, 15000, 5, {{"rename.name", [&] { return NameCount(Renamed, Folder) == 1 && NameCount(Created, Folder) == 0; }}});
                Pause(400, 1600);
                QVERIFY(QFile::remove(Moved));
                Start.restart();
                Checks = {{"delete.name", [&] { return NameCount(Renamed, Folder) == 0; }}};
                if (Bodies) Checks.push_back({"delete.content", [&] { return BodyRows(Second, Folder) == 0; }});
                Watch(Start, 15000, 5, Checks);
                Pause(400, 1600);
            }
        }

        if (Scenarios.contains("busy")) {
            // 로그처럼 200 ms마다 열고-덧붙이고-닫는 파일이 있는 동안 다른 파일 만들기의 반영 시간.
            const auto Log = Folder + "/hclat-busy-" + Run + ".log";
            std::atomic_bool Writing = true;
            std::atomic<int> Appends = 0;
            std::thread Writer([&] {
                while (Writing) {
                    QFile File(Log);
                    if (File.open(QIODevice::WriteOnly | QIODevice::Append) && File.write("busy probe line\r\n") > 0) ++Appends;
                    File.close();
                    QThread::msleep(200);
                }
            });
            QThread::sleep(2);
            QStringList Created;
            for (int I = 0; I < Reps && !QTest::currentTestFailed(); ++I) {
                const auto N = Number(I, 3);
                const auto Leaf = "hclatb-" + Run + "-" + N, Token = "qzx" + Run + "b" + N;
                Created.append(Folder + "/" + Leaf + ".txt");
                if (!Put(Created.back(), "busy neighbour " + Token.toUtf8() + "\r\n")) break;
                QElapsedTimer Start;
                Start.start();
                std::vector<Check> Checks{{"busy.name", [&] { return NameCount(Leaf, Folder) == 1; }}};
                if (Bodies) Checks.push_back({"busy.content", [&] { return BodyRows(Token, Folder) >= 1; }});
                Watch(Start, 10000, 5, Checks);
                Pause(1000, 1600);
            }
            Writing = false;
            Writer.join();
            Result["busyAppends"] = Appends.load();
            for (const auto& Path : Created) QFile::remove(Path);
            QFile::remove(Log);
            QThread::sleep(3);
        }

        if (Scenarios.contains("bulk")) {
            // 파일 1만 개를 한 폴더에 바로 만든 뒤 모두 보일 때까지(쓰기 시작부터와 쓰기가 끝난 뒤부터). 이름은 이 스레드가 20 ms마다,
            // 본문 정확 건수는 다른 스레드가 묻는다(무거운 건수 질의가 이름 확인 간격을 벌리지 않게). 폴더 만들기(구조 변경)는 재기 전에
            // 반영을 기다린다. HC_INDEX_LATENCY_BULK_REPS번 되풀이한다(기본 1).
            constexpr int Files = 10000;
            const int Rounds = std::max(1, qEnvironmentVariableIntValue("HC_INDEX_LATENCY_BULK_REPS"));
            const auto Record = [&](const QString& Name, double Value) {
                if (Value < 0) ++Metrics[Name].timeouts_;
                else Metrics[Name].samples_.append(Value);
            };
            for (int Round = 0; Round < Rounds; ++Round) {
                const auto Leaf = "hclatk-" + Run + "-" + Number(Round, 2), Bulk = Folder + "/" + Leaf, Token = "qzx" + Run + "bulk" + Number(Round, 2);
                QVERIFY(QDir().mkdir(Bulk));
                QElapsedTimer Settle;
                Settle.start();
                while (NameCount(Leaf, Folder) < 1 && Settle.elapsed() < 600000) QThread::msleep(100);
                QThread::sleep(3);
                QElapsedTimer Start;
                Start.start();
                for (int I = 0; I < Files; ++I)
                    QVERIFY(Put(Bulk + "/" + Leaf + "-" + Number(I, 5) + ".txt", "bulk probe " + Token.toUtf8() + " " + QByteArray::number(I) + "\r\n"));
                const double Written = double(Start.nsecsElapsed()) / 1e6;
                Metrics["bulk.write"].samples_.append(Written);
                std::atomic<double> BodyAt = -1;
                std::atomic_bool Quit = false;
                std::thread Counter;
                if (Bodies) Counter = std::thread([&] {
                    while (!Quit && Start.elapsed() < 900000) {
                        if (BodyExact(Token, Bulk) == Files) { BodyAt = double(Start.nsecsElapsed()) / 1e6; return; }
                        QThread::msleep(100);
                    }
                });
                double NameAt = -1;
                while (Start.elapsed() < 900000) {
                    if (NameCount(Leaf + "-", Bulk) == Files) { NameAt = double(Start.nsecsElapsed()) / 1e6; break; }
                    Nap(20);
                }
                if (Counter.joinable()) Counter.join();
                Quit = true;
                Record("bulk.name", NameAt);
                Record("bulk.name.afterWrite", NameAt < 0 ? -1 : NameAt - Written);
                if (Bodies) {
                    Record("bulk.content", BodyAt);
                    Record("bulk.content.afterWrite", BodyAt < 0 ? -1 : BodyAt - Written);
                }
                Start.restart();
                QVERIFY(QDir(Bulk).removeRecursively());
                Watch(Start, 900000, 50, {{"bulk.delete.name", [&] { return NameCount(Leaf, Folder) == 0; }}});
                QThread::sleep(10);
            }
        }

        if (Scenarios.contains("idle")) {
            // 변경 없는 IdleSeconds 동안 색인기 프로세스의 CPU 시간과 깨어난 횟수.
            const auto Name = (QStringLiteral("\\\\.\\pipe\\") + Pipe).toStdWString();
            WaitNamedPipeW(Name.c_str(), 5000);
            const auto PipeHandle = CreateFileW(Name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(PipeHandle != INVALID_HANDLE_VALUE);
            ULONG Pid = 0;
            const bool Known = GetNamedPipeServerProcessId(PipeHandle, &Pid);
            CloseHandle(PipeHandle);
            QVERIFY(Known && Pid);
            const auto Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
            QVERIFY(Process);
            const auto Close = qScopeGuard([&] { CloseHandle(Process); });
            const auto Cpu = [&] {
                FILETIME Create{}, Exit{}, Kernel{}, User{};
                GetProcessTimes(Process, &Create, &Exit, &Kernel, &User);
                return (quint64(Kernel.dwHighDateTime) << 32 | Kernel.dwLowDateTime) + (quint64(User.dwHighDateTime) << 32 | User.dwLowDateTime);
            };
            QThread::sleep(5);
            const auto Before = VolumeCounters();
            const auto CpuBefore = Cpu();
            QElapsedTimer Idle;
            Idle.start();
            QThread::sleep(unsigned(IdleSeconds));
            const auto CpuAfter = Cpu();
            Result["idle"] = QJsonObject{{"seconds", double(Idle.elapsed()) / 1000.0}, {"cpuMs", double(CpuAfter - CpuBefore) / 1e4},
                {"countersBefore", Before}, {"countersAfter", VolumeCounters()}};
        }

        // 표본 집계: 중앙값과 95번째 백분위(최근접 순위).
        QJsonObject Summary;
        const auto Percentile = [](QList<double> Sorted, double P) {
            if (Sorted.isEmpty()) return QJsonValue(QJsonValue::Null);
            const auto Rank = std::clamp(qsizetype(std::ceil(P * double(Sorted.size()))) - 1, qsizetype(0), Sorted.size() - 1);
            return QJsonValue(Sorted[Rank]);
        };
        for (auto It = Metrics.begin(); It != Metrics.end(); ++It) {
            auto Sorted = It->samples_;
            std::sort(Sorted.begin(), Sorted.end());
            QJsonArray Samples;
            for (const auto Value : It->samples_) Samples.append(std::round(Value * 10.0) / 10.0);
            Summary[It.key()] = QJsonObject{{"n", Sorted.size()}, {"timeouts", It->timeouts_}, {"medianMs", Percentile(Sorted, 0.5)},
                {"p95Ms", Percentile(Sorted, 0.95)}, {"minMs", Sorted.isEmpty() ? QJsonValue() : Sorted.front()},
                {"maxMs", Sorted.isEmpty() ? QJsonValue() : Sorted.back()}, {"samples", Samples}};
            std::cout << qPrintable(It.key()) << " n=" << Sorted.size() << " timeouts=" << It->timeouts_ << " median="
                << Percentile(Sorted, 0.5).toDouble() << " p95=" << Percentile(Sorted, 0.95).toDouble() << std::endl;
        }
        std::sort(QueryMs.begin(), QueryMs.end());
        Result["metrics"] = Summary;
        Result["queryMs"] = QJsonObject{{"n", QueryMs.size()}, {"median", Percentile(QueryMs, 0.5)}, {"p95", Percentile(QueryMs, 0.95)}};
        Result["countersAfter"] = VolumeCounters();
        QFile File(Output);
        QVERIFY(File.open(QIODevice::WriteOnly | QIODevice::Truncate));
        File.write(QJsonDocument(Result).toJson());
    }
}
