#include "HyperIndexer/stdafx.h"
#include "tstFolderDelta.hpp"

/// 모듈
#include "HyperIndexer/indexCatalog.hpp"
#include "HyperIndexer/content/contentTestHooks.hpp"
#include "HyperIndexer/query/nameOrder.hpp"

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Indexer.hpp"
#include "UniqueLibs/indexClient.hpp"
#include "UniqueLibs/indexSearchWire.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QUuid>
#include <shlobj.h>
#include <shobjidl.h>
#include <knownfolders.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <functional>
#include <iterator>
#include <mutex>
#include <random>
#include <thread>

// 환경 변수
//  HC_FOLDER_DELTA_PARENT          시험 트리를 만들 폴더(기본: 현재 폴더). 다른 볼륨(예: ReFS)을 시험할 때 준다.
//                                  본문 색인의 기본 제외가 %TEMP%를 늘 빼므로 임시 폴더 아래는 쓰지 않는다.
//  HC_FOLDER_DELTA_STEPS           무작위 시험의 단계 수(패스마다, 기본 40). 긴 모드는 수천.
//  HC_FOLDER_DELTA_SEED            씨앗(기본 20261211). 패스마다 패스 번호를 더한다. 실패 메시지에 씨앗과 단계가 나온다.
//  HC_FOLDER_DELTA_PASSES          돌릴 패스(기본 "1,2"). 1: 제품 기본(숨김 항목 포함) + 작은 병합 기준, 2: 숨김 항목 제외.
//  HC_FOLDER_DELTA_CONTENT_EVERY   본문 검색 확인 간격(단계, 기본 4). 마지막 단계는 늘 확인한다.
//  HC_FOLDER_DELTA_MODE            baseline | strict | auto(기본). auto는 변경 기록 머리(HCIJ0002 = 부모 포인터 변경분)로 고른다.
//                                  baseline(master 추적): 알려진 결함 단계(폴더 특성 변경 무시, 숨김 폴더 안 변경)의 불일치는
//                                  재구축 요청으로 맞추고 센다. 추적이 넣은 폴더 행 크기(인덱스 할당이 있는 폴더는 4096)는 0으로 보고 센다.
//                                  strict: 불일치가 하나라도 있으면 실패, 색인기가 스스로 한 재구축도 0이어야 한다.
//  HC_FOLDER_DELTA_TIES            group(기본) | exact. 이름순에서 같은 이름끼리의 순서를 묶음으로 비교할지(설계 결정 1).
//  HC_FOLDER_DELTA_REPORT          패스·시나리오 집계를 JSON 한 줄씩 덧붙일 파일.
//  QTEST_FUNCTION_TIMEOUT          QtTest의 시험 함수 시간 제한(ms, 기본 300000). 긴 모드·시나리오·잠금 대기에는 늘려 준다.
//
// 시나리오 측정(FolderDeltaScenario, 설계 §9 표). 경로·이름·결과 행은 남기지 않고 시간·횟수·바이트만 낸다.
//  HC_FOLDER_DELTA_SCENARIO        측정용 임시 폴더(예: D:/hc-followup-folder-verify-tmp). 이름은 hc-로 시작하고 비어 있어야 하며 끝나면 지운다.
//                                  이 아래에 하위 1만·10만 항목 트리(작은 파일)를 만들고, 휴지통에는 이 아래 항목만 보내고 되살리고 지운다.
//  HC_FOLDER_DELTA_SCENARIO_ROOT   색인 루트(기본: 그 폴더의 볼륨 루트 — 재구축 비용이 실제와 같다).
//  HC_FOLDER_DELTA_SCENARIO_SIZES  하위 항목 수 목록(기본 "10000,100000").
//  HC_FOLDER_DELTA_SCENARIO_POLL_MS 변경 기록 읽기 간격(refsActiveMs·refsIdleMs). 0(기본)이면 제품 기본 설정.
//  HC_FOLDER_DELTA_LOCK            큰 실행 잠금 파일(인계 폴더의 bigrun.lock). 주면 잠금이 비고 같은 폴더 bigrun.queue의 첫 줄이
//                                  자기 이름이 될 때까지 기다렸다가 만들고 끝나면 지운다(공통 규칙 §3, §3-1).
//  HC_FOLDER_DELTA_LOCK_NAME       잠금 파일·순서표(bigrun.queue)의 작업 이름(기본 folder-verify). 잠금이 이미 이 이름이면 호출자가 쥔 것으로 보고 그대로 쓴다.
//  HC_FOLDER_DELTA_LOCK_DEQUEUE    1이면 끝날 때 순서표에서 자기 첫 줄도 지운다(측정 묶음의 마지막 실행에만).
//  HC_FOLDER_DELTA_LOCK_WAIT_MIN   잠금 대기 한도(분, 기본 240).
//  색인기는 hc-indexd.exe(사용자 모드, HC_CONTENT_MEASURE=1)를 따로 띄워 그 프로세스의 디스크 입출력만 잰다.

namespace hc::index::tests
{
    namespace
    {
        const std::atomic_bool NoStop{false};
        const QString ExcludedName = QStringLiteral("hcx-excl");

        QString Clean(const QString& Path) { return QDir::cleanPath(QDir::fromNativeSeparators(Path)); }

        QString ParentFolder()
        {
            const auto Custom = qEnvironmentVariable("HC_FOLDER_DELTA_PARENT");
            return Custom.isEmpty() ? QDir::currentPath() : Clean(Custom);
        }

        int EnvInt(const char* Name, int Default)
        {
            bool Ok = false;
            const auto Value = qEnvironmentVariableIntValue(Name, &Ok);
            return Ok ? Value : Default;
        }

        bool WriteBytes(const QString& Path, const QByteArray& Bytes)
        {
            QFile File(Path);
            return File.open(QIODevice::WriteOnly | QIODevice::Truncate) && File.write(Bytes) == Bytes.size();
        }

        void AppendReport(const QJsonObject& Item)
        {
            const auto Path = qEnvironmentVariable("HC_FOLDER_DELTA_REPORT");
            if (Path.isEmpty()) return;
            QFile File(Path);
            if (File.open(QIODevice::WriteOnly | QIODevice::Append)) File.write(QJsonDocument(Item).toJson(QJsonDocument::Compact) + '\n');
        }

        // 시험용 색인 설정: 이름 규칙 제외 폴더(hcx-excl)를 더하고, 변경 기록을 20 ms마다 읽게 한다(유휴 2 s를 기다리지 않게).
        QJsonObject CatalogConfig(bool HiddenAndSystem, int MergeEntries, const QString& ContentRoot, int PollMs)
        {
            auto Config = DefaultIndexerConfig();
            Config["exclude"] = QJsonArray{"System Volume Information", "$RECYCLE.BIN", ExcludedName};
            Config["hiddenAndSystem"] = HiddenAndSystem;
            Config["tracking"] = QJsonObject{{"ntfsWait", true}, {"refsActiveMs", PollMs}, {"refsIdleMs", PollMs}};
            Config["merge"] = QJsonObject{{"deltaEntries", MergeEntries}};
            Config["initialPriority"] = "normal";
            Config["threads"] = 2;
            Config["log"] = QJsonObject{{"level", "normal"}};
            auto Content = Config["content"].toObject();
            Content["enabled"] = !ContentRoot.isEmpty();
            Content["roots"] = ContentRoot.isEmpty() ? QJsonArray{} : QJsonArray{ContentRoot};
            Content["exclude"] = QJsonArray{};
            Config["content"] = Content;
            return Config;
        }

        QJsonObject Volume(const IndexCatalog& Catalog) { return Catalog.Stats()["volumes"].toArray().at(0).toObject(); }
        QString VolumeState(const IndexCatalog& Catalog) { return Volume(Catalog)["state"].toString(); }
        QString ContentState(const IndexCatalog& Catalog) { return Catalog.Stats()["content"].toObject()["state"].toString(); }

        // 모든 페이지를 모은다. 한 페이지는 MaxPayload(256 KB)에서 끊기므로 offset으로 이어 받는다.
        std::optional<QList<SearchRow>> Collect(const std::vector<std::shared_ptr<const VolumeView>>& Views, SearchRequest Request)
        {
            QList<SearchRow> Result;
            Request.offset_ = 0;
            Request.limit_ = 100000;
            for (;;) {
                const auto Page = SearchVolumes(Views, Request, NoStop);
                Result += Page.rows_;
                if (Page.rows_.isEmpty() || quint64(Result.size()) >= Page.total_)
                    return quint64(Result.size()) == Page.total_ ? std::optional(Result) : std::nullopt;
                Request.offset_ = quint32(Result.size());
            }
        }

        // 본문 검색 결과 경로(정렬). 본문 색인이 준비되지 않았으면 없음.
        std::optional<QStringList> ContentPaths(const IndexCatalog& Catalog, const QString& Text)
        {
            const std::atomic_bool Cancel{false};
            const auto Snapshot = Catalog.SnapshotContent({Text, "content", {}, 0, 1000}, Cancel, {});
            if (!Snapshot) return std::nullopt;
            QStringList Paths;
            for (quint32 Offset = 0;;) {
                const auto Page = Snapshot->Page(Offset, 1000);
                if (Page.rows_.isEmpty()) break;
                for (const auto& Row : Page.rows_) Paths.append(Row.path_);
                Offset += quint32(Page.rows_.size());
            }
            Paths.sort();
            return Paths;
        }

        // 데이터 폴더의 이름 색인 세대(vol-…-g<N>.hcix 중 가장 큰 N). 재구축·병합마다 하나씩 는다.
        quint64 LatestGeneration(const QString& Data)
        {
            static const QRegularExpression Pattern(QStringLiteral(R"(-g(\d+)\.hcix\z)"));
            quint64 Latest = 0;
            for (const auto& Name : QDir(Data).entryList({"vol-*.hcix"}, QDir::Files)) {
                const auto Match = Pattern.match(Name);
                if (Match.hasMatch()) Latest = std::max(Latest, Match.captured(1).toULongLong());
            }
            return Latest;
        }

        // 색인 기록(hc-indexd.log)의 재구축 사유별 횟수. 재구축은 매번 "stale" 상태를 사유와 함께 남긴다.
        QMap<QString, int> RebuildReasons(const QString& Data)
        {
            QMap<QString, int> Reasons;
            for (const auto* Name : {"hc-indexd.log.1", "hc-indexd.log"}) {
                QFile Log(QDir(Data).filePath(QString::fromLatin1(Name)));
                if (!Log.open(QIODevice::ReadOnly)) continue;
                while (!Log.atEnd()) {
                    const auto Item = QJsonDocument::fromJson(Log.readLine()).object();
                    if (Item["state"] == "stale") ++Reasons[Item["reason"].toString()];
                }
            }
            return Reasons;
        }

        QJsonObject ToJson(const QMap<QString, int>& Map)
        {
            QJsonObject Result;
            for (auto It = Map.cbegin(); It != Map.cend(); ++It) Result.insert(It.key(), It.value());
            return Result;
        }

        struct ObserverReset
        {
            ~ObserverReset() { testing::SetContentReadObserver({}); }
        };

        // 본문 쪽이 읽은 파일을 (파일 ID, 내용 해시)로 센다. 같은 쌍을 다시 읽으면 "내용이 그대로인 재추출"이다
        // (master는 폴더를 옮기면 하위 파일을 모두 내용 변경으로 보내 다시 읽는다. 설계 §7).
        class ReadLog
        {
        public:
            void Observe(const QString& Path)
            {
                QByteArray Key;
                const auto Native = QDir::toNativeSeparators(Path).toStdWString();
                const auto File = CreateFileW(Native.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (File != INVALID_HANDLE_VALUE) {
                    FILE_ID_INFO Id{};
                    if (GetFileInformationByHandleEx(File, FileIdInfo, &Id, sizeof(Id))) {
                        QCryptographicHash Hash(QCryptographicHash::Sha256);
                        QByteArray Buffer(65536, Qt::Uninitialized);
                        DWORD Got = 0;
                        BOOL Ok = TRUE;
                        while ((Ok = ReadFile(File, Buffer.data(), DWORD(Buffer.size()), &Got, nullptr)) && Got) Hash.addData(QByteArrayView(Buffer.constData(), Got));
                        if (Ok) Key = QByteArray(reinterpret_cast<const char*>(&Id), sizeof(Id)) + Hash.result();
                    }
                    CloseHandle(File);
                }
                std::lock_guard Lock(mutex_);
                ++reads_;
                if (Key.isEmpty()) { ++unresolved_; return; }
                if (seen_.contains(Key)) ++unchanged_;
                else seen_.insert(Key);
            }
            qint64 Reads() const { std::lock_guard Lock(mutex_); return reads_; }
            qint64 Unchanged() const { std::lock_guard Lock(mutex_); return unchanged_; }
            qint64 Unresolved() const { std::lock_guard Lock(mutex_); return unresolved_; }
        private:
            mutable std::mutex mutex_;
            QSet<QByteArray> seen_;
            qint64 reads_ = 0, unchanged_ = 0, unresolved_ = 0;
        };

        // ---------------------------------------------------------------- 무작위 트리

        struct Item
        {
            QString path_;
            bool directory_ = false;
            quint32 attributes_ = 0;
            bool underHidden_ = false;  // 조상 폴더 중 숨김이 있다
            bool excluded_ = false;     // 이름 규칙 제외 폴더(hcx-excl) 자신이거나 그 아래
        };

        // 디스크의 실제 트리(루트 제외). 숨김·시스템·제외 폴더 안도 모두 넣는다.
        QList<Item> Listing(const QString& Root)
        {
            QList<Item> Items;
            std::function<void(const QString&, bool, bool)> Walk = [&](const QString& Folder, bool Hidden, bool Excluded) {
                const auto Entries = QDir(Folder).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
                for (const auto& Info : Entries) {
                    Item Entry;
                    Entry.path_ = Clean(Info.absoluteFilePath());
                    Entry.directory_ = Info.isDir();
                    Entry.attributes_ = GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Entry.path_).utf16()));
                    Entry.underHidden_ = Hidden;
                    Entry.excluded_ = Excluded || (Entry.directory_ && !Info.fileName().compare(ExcludedName, Qt::CaseInsensitive));
                    Items.append(Entry);
                    if (Entry.directory_) Walk(Entry.path_, Hidden || (Entry.attributes_ & FILE_ATTRIBUTE_HIDDEN), Entry.excluded_);
                }
            };
            Walk(Root, false, false);
            return Items;
        }

        class RandomTree
        {
        public:
            RandomTree(QString Root, quint32 Seed, int Pass) : root_(std::move(Root)), rng_(Seed), pass_(Pass) {}

            int Pick(int Count) { return Count <= 1 ? 0 : std::uniform_int_distribution<int>(0, Count - 1)(rng_); }
            bool Chance(double P) { return std::uniform_real_distribution<double>(0, 1)(rng_) < P; }
            const QString& Root() const { return root_; }
            QString Sync() const { return root_ + QStringLiteral("/sync-%1.dat").arg(syncStep_); }
            void SetSyncStep(int Step) { syncStep_ = Step; }
            QString Token(int Id) const { return QStringLiteral("tk%1q%2z").arg(pass_).arg(Id); }

            // 본문 파일은 고유 토큰 하나와 채움 낱말("tk"를 만들지 않는 낱말)로 길이를 바꾼다.
            QByteArray Body(bool Text, int Id)
            {
                if (!Text) {
                    QByteArray Bytes(Pick(2000), Qt::Uninitialized);
                    for (auto& Byte : Bytes) Byte = char(Pick(256));
                    return Bytes;
                }
                static const char* Words[]{"alpha", "bravo", "delta", "echo", "golf", "hotel", "india", "lima", "mike", "oscar",
                    "papa", "romeo", "sierra", "uniform", "victor", "whiskey", "yankee", "zulu"};
                QByteArray Bytes = "fdx " + Token(Id).toLatin1();
                const auto Length = 20 + Pick(3000);
                while (Bytes.size() < Length) Bytes += ' ' + QByteArray(Words[Pick(int(std::size(Words)))]);
                return Bytes;
            }

            bool Create()
            {
                if (!QDir().mkpath(root_ + '/' + ExcludedName + "/parked0")) return false;
                if (!WriteBytes(root_ + '/' + ExcludedName + "/parked0/p.txt", Body(true, ++next_))) return false;
                if (!WriteBytes(Sync(), "s")) return false;
                QStringList Folders{root_};
                for (int I = 0; I < 8; ++I) {
                    const auto Parent = Folders[Pick(int(Folders.size()))];
                    const auto Path = Parent + '/' + (I % 4 == 3 ? QStringLiteral("docs") : QStringLiteral("d%1").arg(++next_));
                    if (QFileInfo::exists(Path)) continue;
                    if (!QDir().mkdir(Path)) return false;
                    Folders.append(Path);
                }
                for (int I = 0; I < 40; ++I) createFile(Folders[Pick(int(Folders.size()))]);
                return true;
            }

            struct Op
            {
                QString kind_;
                bool defect_ = false;  // master 추적의 알려진 결함 범위(baseline 모드에서 불일치를 재구축으로 맞춘다)
            };

            // 무작위 변경 하나를 디스크에 적용한다. 적용할 대상이 없으면 다른 종류를 고른다.
            std::optional<Op> Apply(bool HiddenIncluded)
            {
                const auto Items = Listing(root_);
                QList<Item> Files, Folders, Parked;
                QHash<QString, Item> ByPath;
                const auto Excluded = root_ + '/' + ExcludedName;
                for (const auto& Entry : Items) {
                    ByPath.insert(Entry.path_, Entry);
                    if (Entry.excluded_) {
                        if (Entry.directory_ && order::Directory(Entry.path_) == Excluded) Parked.append(Entry);
                        continue;
                    }
                    if (Entry.path_ == Sync()) continue;
                    (Entry.directory_ ? Folders : Files).append(Entry);
                }
                // 폴더 자신이 숨김이거나 숨김 폴더 아래인가(숨김 항목을 빼는 설정에서 master는 조상의 숨김을 보지 않는다).
                const auto HiddenFolder = [&](const QString& Folder) {
                    if (Folder == root_) return false;
                    const auto Entry = ByPath.value(Folder);
                    return Entry.underHidden_ || (Entry.attributes_ & FILE_ATTRIBUTE_HIDDEN);
                };
                const auto Defect = [&](bool Value) { return !HiddenIncluded && Value; };
                QList<Item> Destinations = Folders;
                Destinations.prepend(Item{root_, true});
                const auto Visible = Files.size() + Folders.size();
                std::array<double, 13> Weights{14, 8, 7, 8, 7, 10, 6, 4, 10, 4, 4, 4, 2};
                if (Visible > 250) { Weights[0] = 4; Weights[1] = 2; Weights[6] = 12; Weights[7] = 8; }
                if (Visible < 30) { Weights[6] = Weights[7] = Weights[9] = 0; }
                if (Files.isEmpty()) Weights[2] = Weights[4] = Weights[6] = Weights[8] = Weights[12] = 0;
                if (Folders.isEmpty()) Weights[3] = Weights[5] = Weights[7] = Weights[9] = Weights[11] = 0;
                if (Parked.isEmpty()) Weights[10] = 0;
                for (int Try = 0; Try < 20; ++Try) {
                    const auto Kind = std::discrete_distribution<int>(Weights.begin(), Weights.end())(rng_);
                    const auto File = Files.isEmpty() ? Item{} : Files[Pick(int(Files.size()))];
                    const auto Folder = Folders.isEmpty() ? Item{} : Folders[Pick(int(Folders.size()))];
                    const auto Destination = Destinations[Pick(int(Destinations.size()))].path_;
                    const auto Under = [](const QString& Path, const QString& Ancestor) {
                        return Path == Ancestor || Path.startsWith(Ancestor + '/');
                    };
                    switch (Kind) {
                    case 0:
                        if (createFile(Destination)) return Op{"create-file", Defect(HiddenFolder(Destination))};
                        break;
                    case 1:
                        if (createFolder(Destination)) return Op{"create-folder", Defect(HiddenFolder(Destination))};
                        break;
                    case 2: {
                        const auto Suffix = File.path_.endsWith(".txt") ? QStringLiteral("txt") : QStringLiteral("dat");
                        const auto Name = Suffix == "txt" && Chance(0.15) ? QStringLiteral("same.txt") : QStringLiteral("r%1.%2").arg(++next_).arg(Suffix);
                        if (moveItem(File.path_, FolderOf(File.path_) + '/' + Name)) return Op{"rename-file", Defect(File.underHidden_)};
                        break;
                    }
                    case 3: {
                        const auto Name = Chance(0.2) ? QStringLiteral("docs") : QStringLiteral("e%1").arg(++next_);
                        if (moveItem(Folder.path_, FolderOf(Folder.path_) + '/' + Name)) return Op{"rename-folder", Defect(Folder.underHidden_)};
                        break;
                    }
                    case 4:
                        if (Destination != FolderOf(File.path_) && moveItem(File.path_, Destination + '/' + LeafOf(File.path_)))
                            return Op{"move-file", Defect(File.underHidden_ || HiddenFolder(Destination))};
                        break;
                    case 5:
                        if (!Under(Destination, Folder.path_) && Destination != FolderOf(Folder.path_)
                            && moveItem(Folder.path_, Destination + '/' + LeafOf(Folder.path_)))
                            return Op{"move-folder", Defect(Folder.underHidden_ || HiddenFolder(Destination))};
                        break;
                    case 6:
                        if (QFile::remove(File.path_)) return Op{"delete-file", Defect(File.underHidden_)};
                        break;
                    case 7:
                        if (QDir(Folder.path_).removeRecursively()) return Op{"delete-folder", Defect(Folder.underHidden_)};
                        break;
                    case 8: {
                        const bool Text = File.path_.endsWith(".txt");
                        static const QRegularExpression Token(QStringLiteral("tk\\d+q(\\d+)z"));
                        int Id = ++next_;
                        if (Text && Chance(0.5)) {
                            // 토큰은 그대로 두고 길이만 바꾼다.
                            QFile Old(File.path_);
                            if (Old.open(QIODevice::ReadOnly)) {
                                const auto Match = Token.match(QString::fromLatin1(Old.read(64)));
                                if (Match.hasMatch()) Id = Match.captured(1).toInt();
                            }
                        }
                        if (WriteBytes(File.path_, Body(Text, Id))) return Op{"modify-file", Defect(File.underHidden_)};
                        break;
                    }
                    case 9: {
                        auto Target = Excluded + '/' + LeafOf(Folder.path_);
                        if (QFileInfo::exists(Target)) Target += QStringLiteral("-p%1").arg(++next_);
                        if (moveItem(Folder.path_, Target)) return Op{"exclude-enter", Defect(Folder.underHidden_)};
                        break;
                    }
                    case 10: {
                        const auto Source = Parked[Pick(int(Parked.size()))].path_;
                        if (moveItem(Source, Destination + '/' + LeafOf(Source))) return Op{"exclude-exit", Defect(HiddenFolder(Destination))};
                        break;
                    }
                    case 11:
                        if (toggleHidden(Folder)) return Op{"hide-folder", true};
                        break;
                    case 12:
                        if (toggleHidden(File)) return Op{"hide-file", Defect(File.underHidden_)};
                        break;
                    }
                }
                return std::nullopt;
            }

        private:
            bool createFile(const QString& Folder)
            {
                const auto Id = ++next_;
                const bool Text = Chance(0.6);
                const auto Name = Text && Chance(0.15) ? QStringLiteral("same.txt") : QStringLiteral("f%1.%2").arg(Id).arg(Text ? "txt" : "dat");
                const auto Path = Folder + '/' + Name;
                return !QFileInfo::exists(Path) && WriteBytes(Path, Body(Text, Id));
            }
            bool createFolder(const QString& Parent)
            {
                const auto Path = Parent + '/' + (Chance(0.2) ? QStringLiteral("docs") : QStringLiteral("d%1").arg(++next_));
                if (QFileInfo::exists(Path) || !QDir().mkdir(Path)) return false;
                for (int I = Pick(3); I > 0; --I) createFile(Path);
                return true;
            }
            static QString FolderOf(const QString& Path) { return order::Directory(Path).toString(); }
            static QString LeafOf(const QString& Path) { return order::Leaf(Path).toString(); }
            static bool moveItem(const QString& From, const QString& To)
            {
                if (From == To || QFileInfo::exists(To)) return false;
                return MoveFileExW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(From).utf16()),
                    reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(To).utf16()), 0);
            }
            static bool toggleHidden(const Item& Target)
            {
                const auto Path = reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Target.path_).utf16());
                const auto Attributes = GetFileAttributesW(Path);
                if (Attributes == INVALID_FILE_ATTRIBUTES) return false;
                return SetFileAttributesW(Path, (Attributes ^ FILE_ATTRIBUTE_HIDDEN) & ~FILE_ATTRIBUTE_DIRECTORY);
            }

            QString root_;
            std::mt19937 rng_;
            int pass_;
            int next_ = 0;
            int syncStep_ = 0;
        };

        // ---------------------------------------------------------------- 비교

        struct Comparison
        {
            QStringList problems_;
            int tieOnly_ = 0;               // 같은 이름끼리의 순서만 달랐던 정렬 비교 수
            QSet<QString> folderSizeRows_;  // baseline에서 0으로 맞춘 폴더 행(크기가 0이 아니던 것)
        };

        // 이름순에서 같은 이름(order::Name == 0)끼리의 순서는 결정 1에 따라 묶음 단위 집합으로 비교할 수 있다.
        bool SameOrder(const QList<SearchRow>& A, const QList<SearchRow>& B, bool NameTies, int& TieOnly)
        {
            if (A.size() != B.size()) return false;
            bool Exact = true;
            for (qsizetype I = 0; I < A.size() && Exact; ++I) Exact = A[I].path_ == B[I].path_;
            if (Exact) return true;
            if (!NameTies) return false;
            for (qsizetype I = 0; I < B.size();) {
                auto End = I + 1;
                while (End < B.size() && !order::Name(order::Leaf(B[End].path_), order::Leaf(B[I].path_))) ++End;
                QStringList X, Y;
                for (auto K = I; K < End; ++K) { X.append(A[K].path_); Y.append(B[K].path_); }
                X.sort();
                Y.sort();
                if (X != Y) return false;
                I = End;
            }
            ++TieOnly;
            return true;
        }

        // ZeroFolderSizes: 추적이 넣은 폴더 행의 크기를 0으로 보고 비교한다. 새 구축(폴더 수집기)은 폴더 크기를 0으로 넣지만
        // master의 ChangeJournal::Current()는 GetFileInformationByHandle 크기를 그대로 넣어, 인덱스 할당이 있는 폴더는 4096이 된다.
        void CompareRows(const QString& What, const std::optional<QList<SearchRow>>& Actual, const std::optional<QList<SearchRow>>& Expected,
            bool Ordered, bool NameTies, bool ZeroFolderSizes, const QString& Root, Comparison& Out)
        {
            if (!Actual || !Expected) { Out.problems_.append(What + QStringLiteral(": 페이지를 다 받지 못함")); return; }
            const QDir Base(Root);
            QHash<QString, std::pair<quint64, quint32>> A, B;
            for (const auto& Row : *Actual) {
                auto Size = Row.size_;
                if (ZeroFolderSizes && (Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY) && Size) {
                    Out.folderSizeRows_.insert(Row.path_);
                    Size = 0;
                }
                A.insert(Row.path_, {Size, Row.attributes_});
            }
            for (const auto& Row : *Expected) B.insert(Row.path_, {Row.size_, Row.attributes_});
            QStringList Missing, Extra, Different;
            for (auto It = B.cbegin(); It != B.cend(); ++It) {
                const auto Found = A.constFind(It.key());
                if (Found == A.cend()) Missing.append(Base.relativeFilePath(It.key()));
                else if (Found.value() != It.value())
                    Different.append(QStringLiteral("%1 (크기 %2/%3, 특성 %4/%5)").arg(Base.relativeFilePath(It.key())).arg(Found->first).arg(It->first)
                        .arg(Found->second, 0, 16).arg(It->second, 0, 16));
            }
            for (auto It = A.cbegin(); It != A.cend(); ++It) if (!B.contains(It.key())) Extra.append(Base.relativeFilePath(It.key()));
            if (A.size() != Actual->size()) Out.problems_.append(What + QStringLiteral(": 같은 경로가 두 번 나옴"));
            if (!Missing.isEmpty() || !Extra.isEmpty() || !Different.isEmpty()) {
                Missing.sort();
                Extra.sort();
                Out.problems_.append(QStringLiteral("%1: 빠짐 %2 [%3], 남음 %4 [%5], 다름 %6 [%7]").arg(What)
                    .arg(Missing.size()).arg(Missing.mid(0, 6).join(", ")).arg(Extra.size()).arg(Extra.mid(0, 6).join(", "))
                    .arg(Different.size()).arg(Different.mid(0, 4).join(", ")));
                return;
            }
            if (Ordered && !SameOrder(*Actual, *Expected, NameTies, Out.tieOnly_)) {
                qsizetype At = 0;
                while (At < Actual->size() && (*Actual)[At].path_ == (*Expected)[At].path_) ++At;
                Out.problems_.append(QStringLiteral("%1: 순서 다름(%2번째: %3 / 기대 %4)").arg(What).arg(At)
                    .arg(Base.relativeFilePath(Actual->value(At).path_), Base.relativeFilePath(Expected->value(At).path_)));
            }
        }

        // IndexCatalog의 공개 검색 결과를 같은 트리를 새로 만든 색인과 비교한다(설계 §9 정확성 비교).
        Comparison CompareAll(const IndexCatalog& Catalog, const std::shared_ptr<const VolumeView>& Fresh, const QString& Root,
            std::mt19937& Rng, const QStringList& Gone, bool NameTies, bool ZeroFolderSizes)
        {
            Comparison Out;
            const auto Live = Catalog.snapshot();
            const std::vector<std::shared_ptr<const VolumeView>> Expected{Fresh};
            const auto Query = [&](const QString& What, const SearchRequest& Request, bool Ordered, bool Ties) {
                CompareRows(What, Collect(Live, Request), Collect(Expected, Request), Ordered, Ties, ZeroFolderSizes, Root, Out);
            };
            for (const bool Descending : {false, true}) {
                SearchRequest Name{"", "contains", ""};
                Name.descending_ = Descending;
                Query(Descending ? QStringLiteral("전체·이름순(내림)") : QStringLiteral("전체·이름순"), Name, true, NameTies);
                SearchRequest Path{"", "contains", ""};
                Path.sort_ = SortColumn::Path;
                Path.descending_ = Descending;
                Query(Descending ? QStringLiteral("전체·경로순(내림)") : QStringLiteral("전체·경로순"), Path, true, false);
            }
            const auto Rows = Collect(Expected, {"", "contains", ""});
            QStringList Folders;
            if (Rows) for (const auto& Row : *Rows) if (Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY) Folders.append(Row.path_);
            const QDir Base(Root);
            for (const auto& Folder : QStringList{Root} + Folders + Gone) {
                const auto A = Catalog.Folder(Folder);
                const auto B = Fresh->Folder(Folder);
                if (A != B)
                    Out.problems_.append(QStringLiteral("폴더 크기 %1: %2 / 기대 %3").arg(Base.relativeFilePath(Folder),
                        A ? QString::number(*A) : QStringLiteral("없음"), B ? QString::number(*B) : QStringLiteral("없음")));
            }
            QStringList Scopes{Root};
            for (int I = 0; I < 3 && !Folders.isEmpty(); ++I) Scopes.append(Folders[std::uniform_int_distribution<int>(0, int(Folders.size()) - 1)(Rng)]);
            for (const auto& Scope : Scopes) {
                const auto Label = Base.relativeFilePath(Scope);
                Query(QStringLiteral("범위 %1").arg(Label), {"", "contains", Scope}, true, NameTies);
                Query(QStringLiteral("범위 %1 + '1'").arg(Label), {"1", "contains", Scope}, true, NameTies);
                SearchRequest ByPath{"", "contains", Scope};
                ByPath.sort_ = SortColumn::Path;
                Query(QStringLiteral("범위 %1 경로순").arg(Label), ByPath, true, false);
                Query(QStringLiteral("parent: %1").arg(Label), {QStringLiteral("parent:\"%1\"").arg(Scope), "everything", ""}, true, NameTies);
            }
            for (const auto& Folder : Gone.mid(0, 2))
                Query(QStringLiteral("parent: 사라진 %1").arg(Base.relativeFilePath(Folder)), {QStringLiteral("parent:\"%1\"").arg(Folder), "everything", ""}, true, NameTies);
            return Out;
        }

        // 기대 본문 결과: 새 구축의 .txt 파일 중 지금 내용에 그 토큰이 있는 것들(경로 정렬).
        QHash<QString, QStringList> ExpectedTokens(const QList<SearchRow>& Rows)
        {
            static const QRegularExpression Pattern(QStringLiteral("tk\\d+q\\d+z"));
            QHash<QString, QStringList> Tokens;
            for (const auto& Row : Rows) {
                if ((Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY) || !Row.size_ || !Row.path_.endsWith(".txt", Qt::CaseInsensitive)) continue;
                QFile File(Row.path_);
                if (!File.open(QIODevice::ReadOnly)) continue;
                const auto Text = QString::fromLatin1(File.readAll());
                for (auto It = Pattern.globalMatch(Text); It.hasNext();) Tokens[It.next().captured()].append(Row.path_);
            }
            for (auto& Paths : Tokens) Paths.sort();
            return Tokens;
        }

        // 단계마다 새 파일 키로 장벽을 만든다. 이전 단계의 닫힘 기록을 처리할 때 현재 파일 크기를 읽더라도 새 장벽과 혼동하지 않는다.
        bool WaitSynced(const IndexCatalog& Catalog, const QString& Sync, quint64 Size, int TimeoutMs)
        {
            QDeadlineTimer Until(TimeoutMs);
            do {
                const auto State = VolumeState(Catalog);
                if (State == "error") return false;
                if (State == "ready" || State == "catching-up") {
                    const auto Rows = Collect(Catalog.snapshot(), {order::Leaf(Sync).toString(), "contains", ""});
                    if (Rows) for (const auto& Row : *Rows) if (Row.path_ == Sync && Row.size_ == Size) return true;
                }
                QThread::msleep(5);
            } while (!Until.hasExpired());
            for (const auto& View : Catalog.snapshot()) {
                if (!View) continue;
                const auto Node = View->Locate(Sync);
                const auto Row = Node ? View->ActualRow(Node->key_) : std::nullopt;
                qInfo("shadow barrier timeout: state=%s, located=%d, indexedSize=%lld, diskSize=%lld, expectedSize=%llu",
                    qUtf8Printable(VolumeState(Catalog)), int(Node.has_value()), Row ? qint64(Row->size_) : -1,
                    QFileInfo(Sync).size(), Size);
            }
            return false;
        }

        struct PassOptions
        {
            int pass_ = 1;
            bool hidden_ = true;   // hiddenAndSystem: 숨김·시스템 항목을 색인한다
            int merge_ = 100000;   // merge.deltaEntries
            int steps_ = 40;
            quint32 seed_ = 0;
            int contentEvery_ = 4;
            bool nameTies_ = true;
        };

        void RunPass(const PassOptions& Options, QJsonObject& Report)
        {
            QElapsedTimer Clock;
            Clock.start();
            QTemporaryDir Parent(ParentFolder() + QStringLiteral("/hc-folder-delta-XXXXXX")), Data, Scratch;
            QVERIFY(Parent.isValid() && Data.isValid() && Scratch.isValid());
            const auto Root = Clean(Parent.path()) + "/tree";
            const auto DataPath = Clean(Data.path());
            RandomTree Tree(Root, Options.seed_, Options.pass_);
            QVERIFY(Tree.Create());
            // 관찰자는 색인(Catalog)이 멈춘 뒤에 지운다(선언 역순).
            const auto ObserverOff = qScopeGuard([] { testing::SetContentReadObserver({}); });
            ReadLog Reads;
            testing::SetContentReadObserver([&](const QString& Path) { Reads.Observe(Path); });
            std::atomic<int> Rescans = 0;
            IndexCatalog Catalog;
            QObject::connect(&Catalog, &IndexCatalog::Updated, &Catalog, [&](const QString&, const QStringList&, bool Rescan) {
                if (Rescan) ++Rescans;
            }, Qt::DirectConnection);
            const QStringList Rules{DataPath, "System Volume Information", "$RECYCLE.BIN", ExcludedName};
            Catalog.Start({Root}, DataPath, CatalogConfig(Options.hidden_, Options.merge_, Root, 20));
            QTRY_COMPARE_WITH_TIMEOUT(VolumeState(Catalog), QString("ready"), 60000);
            QTRY_COMPARE_WITH_TIMEOUT(ContentState(Catalog), QString("ready"), 60000);
            // 변경 기록으로 추적할 때만 의미가 있다(폴더 감시로 떨어지면 변경마다 재구축).
            QCOMPARE(Volume(Catalog)["tracking"].toString(), QString("usn"));
            auto Mode = qEnvironmentVariable("HC_FOLDER_DELTA_MODE");
            if (Mode.isEmpty() || Mode == "auto") {
                QByteArray Header;
                for (const auto& Name : QDir(DataPath).entryList({"vol-*.hcj"}, QDir::Files)) {
                    QFile Journal(QDir(DataPath).filePath(Name));
                    if (Journal.open(QIODevice::ReadOnly)) Header = Journal.read(8);
                }
                Mode = Header == "HCIJ0002" ? QStringLiteral("strict") : QStringLiteral("baseline");
            }
            const bool Strict = Mode == "strict";
            const auto InitialGeneration = Volume(Catalog)["generation"].toInteger();
            const auto Header = QStringLiteral("패스 %1 씨앗 %2").arg(Options.pass_).arg(Options.seed_);

            int Serial = 0;
            std::shared_ptr<VolumeView> Fresh;
            const auto Rebuild = [&]() -> bool {
                Fresh.reset();
                const auto File = QDir(Scratch.path()).filePath(QStringLiteral("fresh-%1.hcix").arg(++Serial));
                QFile::remove(QDir(Scratch.path()).filePath(QStringLiteral("fresh-%1.hcix").arg(Serial - 1)));
                if (!NameIndex::Build(Root, File, ScopeRules(Rules, Options.hidden_, 2), NoStop)) return false;
                auto Base = std::make_shared<NameIndex>();
                if (!Base->Open(File, Root)) return false;
                Fresh = std::make_shared<VolumeView>();
                Fresh->base_ = std::move(Base);
                return true;
            };
            QMap<QString, int> Kinds;
            int Ops = 0, DefectSteps = 0, Resyncs = 0, TieOnly = 0, ContentChecks = 0, ContentTokens = 0, FolderSizeRows = 0;
            qint64 SyncTotal = 0, SyncMax = 0;
            quint64 SyncSize = 1;
            QHash<QString, QStringList> LastTokens;
            QSet<QString> SeenTokens;
            QStringList PreviousFolders;
            for (int Step = 0; Step <= Options.steps_; ++Step) {
                bool KnownDefect = false;
                QStringList Applied;
                if (Step) {
                    const auto Count = 1 + Tree.Pick(4);
                    for (int I = 0; I < Count; ++I) {
                        const auto Op = Tree.Apply(Options.hidden_);
                        if (!Op) continue;
                        ++Ops;
                        ++Kinds[Op->kind_];
                        Applied.append(Op->kind_);
                        KnownDefect |= Op->defect_;
                    }
                    QVERIFY(QFile::remove(Tree.Sync()));
                    Tree.SetSyncStep(Step);
                    SyncSize = SyncSize % 997 + 1;
                    QVERIFY(WriteBytes(Tree.Sync(), QByteArray(int(SyncSize), 's')));
                }
                const auto Where = QStringLiteral("%1 단계 %2 [%3]").arg(Header).arg(Step).arg(Applied.join(' '));
                QElapsedTimer Waited;
                Waited.start();
                QVERIFY2(WaitSynced(Catalog, Tree.Sync(), SyncSize, 120000), qUtf8Printable(Where + QStringLiteral(": 추적이 따라잡지 못함")));
                SyncTotal += Waited.elapsed();
                SyncMax = std::max(SyncMax, Waited.elapsed());
                QVERIFY2(Rebuild(), qUtf8Printable(Where + QStringLiteral(": 새 구축 실패")));
                QStringList Gone;
                QStringList Folders;
                if (const auto Rows = Collect({Fresh}, {"", "contains", ""})) {
                    for (const auto& Row : *Rows) if (Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY) Folders.append(Row.path_);
                }
                for (const auto& Folder : PreviousFolders) if (!Folders.contains(Folder)) Gone.append(Folder);
                PreviousFolders = Folders;
                // 비교용 무작위 선택은 따로 뽑는다(재구축 맞춤 여부가 시점에 따라 달라도 같은 씨앗이면 같은 변경 순서가 되게).
                std::mt19937 Sampler(Options.seed_ * 7919u + quint32(Step));
                auto Result = CompareAll(Catalog, Fresh, Root, Sampler, Gone, Options.nameTies_, !Strict);
                if (!Result.problems_.isEmpty() && !Strict && KnownDefect) {
                    // master 추적의 알려진 결함(설계 §6: 폴더 특성 변경 무시, 숨김 폴더 안의 변경이 증분으로 들어옴): 재구축으로 맞추고 센다.
                    ++DefectSteps;
                    ++Resyncs;
                    const auto Generation = Volume(Catalog)["generation"].toInteger();
                    QVERIFY(Catalog.RequestRebuild(Root));
                    QTRY_VERIFY_WITH_TIMEOUT(Volume(Catalog)["generation"].toInteger() > Generation, 60000);
                    QVERIFY2(WaitSynced(Catalog, Tree.Sync(), SyncSize, 120000), qUtf8Printable(Where + QStringLiteral(": 재구축 뒤 따라잡지 못함")));
                    Result = CompareAll(Catalog, Fresh, Root, Sampler, Gone, Options.nameTies_, !Strict);
                }
                QVERIFY2(Result.problems_.isEmpty(), qUtf8Printable(Where + (KnownDefect ? QStringLiteral(" (알려진 결함 단계)") : QString{})
                    + "\n  " + Result.problems_.mid(0, 12).join("\n  ")));
                TieOnly += Result.tieOnly_;
                FolderSizeRows = std::max(FolderSizeRows, int(Result.folderSizeRows_.size()));

                if (Step && (Step % Options.contentEvery_ == 0 || Step == Options.steps_)) {
                    // 본문: 옮겨진 토큰 파일은 모두, 그 밖에 남은 토큰 2개와 사라진 토큰 2개를 새 경로·없음으로 확인한다.
                    const auto Rows = Collect({Fresh}, {"", "contains", ""});
                    QVERIFY(Rows);
                    const auto Tokens = ExpectedTokens(*Rows);
                    QStringList Sample, Present, Absent;
                    for (auto It = Tokens.cbegin(); It != Tokens.cend(); ++It) {
                        SeenTokens.insert(It.key());
                        if (LastTokens.value(It.key()) != It.value() && Sample.size() < 12) Sample.append(It.key());
                        else Present.append(It.key());
                    }
                    for (const auto& Token : std::as_const(SeenTokens)) if (!Tokens.contains(Token)) Absent.append(Token);
                    Present.sort();
                    Absent.sort();
                    for (int I = 0; I < 2 && !Present.isEmpty(); ++I) Sample.append(Present.takeAt(Tree.Pick(int(Present.size()))));
                    for (int I = 0; I < 2 && !Absent.isEmpty(); ++I) Sample.append(Absent.takeAt(Tree.Pick(int(Absent.size()))));
                    QDeadlineTimer Until(30000);
                    for (const auto& Token : std::as_const(Sample)) {
                        const auto Expected = Tokens.value(Token);
                        std::optional<QStringList> Actual;
                        while (!Until.hasExpired() && (Actual = ContentPaths(Catalog, Token)) != Expected) QThread::msleep(20);
                        QVERIFY2(Actual == Expected, qUtf8Printable(QStringLiteral("%1: 본문 %2 결과 %3 / 기대 %4").arg(Where, Token,
                            Actual ? Actual->join(", ") : QStringLiteral("(준비 안 됨)"), Expected.join(", "))));
                    }
                    ++ContentChecks;
                    ContentTokens += int(Sample.size());
                    LastTokens = Tokens;
                }
            }
            const auto Reasons = RebuildReasons(DataPath);
            const auto Generations = Volume(Catalog)["generation"].toInteger() - InitialGeneration;
            const int Rebuilds = Rescans.load() - Resyncs;
            auto IndexerReasons = Reasons;
            if (IndexerReasons.value("requested") <= Resyncs) IndexerReasons.remove("requested");
            else IndexerReasons["requested"] -= Resyncs;
            QJsonObject OpKinds;
            for (auto It = Kinds.cbegin(); It != Kinds.cend(); ++It) OpKinds.insert(It.key(), It.value());
            Report = QJsonObject{{"kind", "random"}, {"pass", Options.pass_}, {"seed", qint64(Options.seed_)}, {"mode", Mode},
                {"hiddenAndSystem", Options.hidden_}, {"mergeEntries", Options.merge_}, {"steps", Options.steps_}, {"ops", Ops}, {"opKinds", OpKinds},
                {"rebuilds", Rebuilds}, {"rebuildReasons", ToJson(IndexerReasons)}, {"resyncs", Resyncs}, {"knownDefectSteps", DefectSteps},
                {"merges", qint64(Generations - Rescans.load())}, {"tieOnlyOrders", TieOnly}, {"folderRowSizeDefects", FolderSizeRows},
                {"contentChecks", ContentChecks}, {"contentTokens", ContentTokens}, {"contentReads", Reads.Reads()},
                {"contentUnchangedRereads", Reads.Unchanged()}, {"contentUnresolvedReads", Reads.Unresolved()},
                {"syncMsTotal", SyncTotal}, {"syncMsMax", SyncMax}, {"elapsedMs", Clock.elapsed()}};
            if (Strict) QVERIFY2(Rebuilds == 0, qUtf8Printable(Header + QStringLiteral(": strict 모드에서 색인기가 재구축함 ")
                + QString::fromUtf8(QJsonDocument(ToJson(IndexerReasons)).toJson(QJsonDocument::Compact))));
        }

        // ---------------------------------------------------------------- 시나리오 측정(설계 §9)

        using Microsoft::WRL::ComPtr;
        // 휴지통 항목의 "원래 위치"(원래 부모 폴더). SCID_ORIGINAL_LOCATION = {PSGUID_DISPLACED, PID_DISPLACED_FROM}.
        const PROPERTYKEY DisplacedFrom{{0x9B174B33, 0x40FF, 0x11D2, {0xA2, 0x7E, 0x00, 0xC0, 0x4F, 0xC3, 0x08, 0x71}}, 2};

        // 셸 작업은 STA 스레드에서 한다(시험 스레드의 COM 상태와 섞지 않는다).
        bool OnShellThread(const std::function<bool()>& Body)
        {
            bool Ok = false;
            std::thread([&] {
                if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
                Ok = Body();
                CoUninitialize();
            }).join();
            return Ok;
        }

        bool ShellDelete(IShellItem* Item, bool Recycle)
        {
            ComPtr<IFileOperation> Operation;
            if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&Operation)))) return false;
            DWORD Flags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOFX_EARLYFAILURE;
            if (Recycle) Flags |= FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE;
            BOOL Aborted = FALSE;
            return SUCCEEDED(Operation->SetOperationFlags(Flags)) && SUCCEEDED(Operation->DeleteItem(Item, nullptr))
                && SUCCEEDED(Operation->PerformOperations()) && SUCCEEDED(Operation->GetAnyOperationsAborted(&Aborted)) && !Aborted;
        }

        // 휴지통 항목 중 원래 위치가 Under 아래인 것(이 시험이 보낸 것)만 Visit에 넘긴다. 다른 항목은 읽기만 하고 건드리지 않는다.
        bool ForRecycled(const QString& Under, const std::function<bool(IShellItem*, const QString&)>& Visit)
        {
            ComPtr<IShellItem> Bin;
            if (FAILED(SHGetKnownFolderItem(FOLDERID_RecycleBinFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&Bin)))) return false;
            ComPtr<IEnumShellItems> Items;
            if (FAILED(Bin->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&Items)))) return false;
            std::vector<std::pair<ComPtr<IShellItem>, QString>> Ours;
            for (ComPtr<IShellItem> Child; Items->Next(1, Child.ReleaseAndGetAddressOf(), nullptr) == S_OK;) {
                ComPtr<IShellItem2> Item;
                if (FAILED(Child.As(&Item))) continue;
                PWSTR From = nullptr, Name = nullptr;
                if (SUCCEEDED(Item->GetString(DisplacedFrom, &From)) && SUCCEEDED(Child->GetDisplayName(SIGDN_NORMALDISPLAY, &Name))) {
                    // 표시 이름이 원래 전체 경로로 나오기도 한다(Windows 11). 그때는 그대로 쓴다.
                    const auto Display = Clean(QString::fromWCharArray(Name));
                    const auto Original = QDir::isAbsolutePath(Display) ? Display : Clean(QString::fromWCharArray(From)) + '/' + Display;
                    if (Original.startsWith(Under + '/', Qt::CaseInsensitive)) Ours.emplace_back(Child, Original);
                }
                CoTaskMemFree(From);
                CoTaskMemFree(Name);
            }
            for (auto& [Child, Original] : Ours) if (!Visit(Child.Get(), Original)) break;
            return true;
        }

        bool RecycleFolder(const QString& Path)
        {
            return OnShellThread([&] {
                ComPtr<IShellItem> Item;
                return SUCCEEDED(SHCreateItemFromParsingName(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Path).utf16()), nullptr, IID_PPV_ARGS(&Item)))
                    && ShellDelete(Item.Get(), true);
            });
        }

        // 원래 위치가 Original인 휴지통 항목을 셸의 "undelete" 동사로 되살린다.
        bool RestoreFolder(const QString& Original)
        {
            return OnShellThread([&] {
                bool Found = false, Ok = false;
                ForRecycled(Original.section('/', 0, -2), [&](IShellItem* Child, const QString& Path) {
                    if (Path.compare(Original, Qt::CaseInsensitive)) return true;
                    Found = true;
                    ComPtr<IContextMenu> Menu;
                    if (FAILED(Child->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&Menu)))) return false;
                    const auto Popup = CreatePopupMenu();
                    Menu->QueryContextMenu(Popup, 0, 1, 0x7FFF, CMF_NORMAL);
                    CMINVOKECOMMANDINFOEX Info{};
                    Info.cbSize = sizeof(Info);
                    Info.fMask = CMIC_MASK_FLAG_NO_UI | CMIC_MASK_UNICODE;
                    Info.lpVerb = "undelete";
                    Info.lpVerbW = L"undelete";
                    Info.nShow = SW_HIDE;
                    Ok = SUCCEEDED(Menu->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&Info)));
                    DestroyMenu(Popup);
                    return false;
                });
                return Found && Ok;
            });
        }

        // 이 시험이 휴지통에 보낸 항목(원래 위치가 Under 아래)을 영구 삭제한다.
        int PurgeRecycled(const QString& Under)
        {
            int Count = 0;
            OnShellThread([&] {
                return ForRecycled(Under, [&](IShellItem* Child, const QString&) {
                    if (ShellDelete(Child, false)) ++Count;
                    return true;
                });
            });
            return Count;
        }

        // 하위 Count개 항목(폴더 + 1바이트 파일) 트리. 하위 폴더마다 파일 999개, Probe 파일 하나를 첫 하위 폴더에 둔다.
        bool MakeTree(const QString& Folder, int Count, const QString& Probe)
        {
            constexpr int PerFolder = 999;
            const int Folders = std::max(1, (Count + PerFolder) / (PerFolder + 1));
            if (!QDir().mkpath(Folder)) return false;
            std::atomic_bool Ok = true;
            std::atomic<int> Next = 0;
            std::vector<std::thread> Workers;
            for (int T = 0; T < 8; ++T) Workers.emplace_back([&] {
                for (int F; (F = Next++) < Folders && Ok;) {
                    const auto Sub = Folder + QStringLiteral("/s%1").arg(F);
                    if (!QDir().mkdir(Sub)) { Ok = false; return; }
                    const int Files = std::min(PerFolder, Count - Folders - F * PerFolder);
                    for (int I = 0; I < Files && Ok; ++I) {
                        const auto Path = QDir::toNativeSeparators(Sub + QStringLiteral("/x%1.dat").arg(I)).toStdWString();
                        const auto File = CreateFileW(Path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                        DWORD Done = 0;
                        if (File == INVALID_HANDLE_VALUE || !WriteFile(File, "x", 1, &Done, nullptr)) Ok = false;
                        if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
                    }
                }
            });
            for (auto& Worker : Workers) Worker.join();
            return Ok && WriteBytes(Folder + "/s0/" + Probe, "p");
        }

        double AvailableGb()
        {
            MEMORYSTATUSEX Status{};
            Status.dwLength = sizeof(Status);
            return GlobalMemoryStatusEx(&Status) ? double(Status.ullAvailPhys) / (1024.0 * 1024 * 1024) : 0;
        }

        // 큰 실행 직렬화(인계 폴더 공통 규칙 §3, §3-1).
        //  - 잠금 파일 첫 줄이 이미 이 작업 이름이면 호출자가 측정 묶음 전체를 쥔 것으로 보고 손대지 않는다(만들지도 지우지도 않음).
        //  - 아니면 잠금이 없고, 같은 폴더의 bigrun.queue가 없거나 그 첫 줄이 이 작업 이름일 때만 작업 이름·시각·PID를 적어 만든다.
        //    끝나면 잠금을 지운다. Dequeue면 순서표에서 자기 첫 줄도 지운다(묶음의 마지막 측정일 때만 켠다).
        class BigRunLock
        {
        public:
            BigRunLock(QString Path, bool Dequeue) : path_(std::move(Path)), dequeue_(Dequeue) {}
            ~BigRunLock()
            {
                if (!owned_) return;
                QFile::remove(path_);
                if (!dequeue_) return;
                QFile Queue(queuePath());
                if (!Queue.open(QIODevice::ReadOnly)) return;
                auto Lines = QString::fromUtf8(Queue.readAll()).split('\n');
                Queue.close();
                for (qsizetype I = 0; I < Lines.size(); ++I) {
                    if (Lines[I].trimmed().isEmpty()) continue;
                    if (Lines[I].trimmed() == name_) Lines.removeAt(I);
                    break;
                }
                if (Queue.open(QIODevice::WriteOnly | QIODevice::Truncate)) Queue.write(Lines.join('\n').toUtf8());
            }
            bool Acquire(const QString& Name, int TimeoutMinutes)
            {
                name_ = Name;
                if (firstLine(path_) == Name) return true;
                QDeadlineTimer Until(qint64(TimeoutMinutes) * 60000);
                do {
                    const bool MyTurn = !QFileInfo::exists(queuePath()) || firstLine(queuePath()) == Name;
                    QFile File(path_);
                    if (MyTurn && File.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
                        File.write(QStringLiteral("%1\n%2\nPID=%3\n").arg(Name, QDateTime::currentDateTime().toString(Qt::ISODateWithMs))
                            .arg(QCoreApplication::applicationPid()).toUtf8());
                        owned_ = true;
                        return true;
                    }
                    QThread::sleep(10);
                } while (!Until.hasExpired());
                return false;
            }
        private:
            QString queuePath() const { return QFileInfo(path_).dir().filePath("bigrun.queue"); }
            static QString firstLine(const QString& Path)
            {
                QFile File(Path);
                if (!File.open(QIODevice::ReadOnly)) return {};
                for (const auto& Line : QString::fromUtf8(File.readAll()).split('\n'))
                    if (!Line.trimmed().isEmpty()) return Line.trimmed();
                return {};
            }
            QString path_, name_;
            bool dequeue_;
            bool owned_ = false;
        };
        struct ProcessIo { qint64 read_ = 0, write_ = 0, other_ = 0, readOps_ = 0; };
        ProcessIo IoOf(qint64 Pid)
        {
            ProcessIo Result;
            const auto Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(Pid));
            if (!Process) return Result;
            IO_COUNTERS Counters{};
            if (GetProcessIoCounters(Process, &Counters)) {
                Result.read_ = qint64(Counters.ReadTransferCount);
                Result.write_ = qint64(Counters.WriteTransferCount);
                Result.other_ = qint64(Counters.OtherTransferCount);
                Result.readOps_ = qint64(Counters.ReadOperationCount);
            }
            CloseHandle(Process);
            return Result;
        }
    }

    void FolderDeltaRebuildKeepsContent()
    {
        ObserverReset Reset;
        QTemporaryDir Parent(ParentFolder() + QStringLiteral("/hc-folder-p1-XXXXXX")), Data;
        QVERIFY(Parent.isValid() && Data.isValid());
        const auto Root = Clean(Parent.path()) + "/tree";
        const auto DataPath = Clean(Data.path());
        const auto Edited = Root + "/notes/edit.txt";
        QVERIFY(QDir().mkpath(Root + "/notes"));
        QVERIFY(WriteBytes(Edited, "p1 original quiet marker"));
        QVERIFY(WriteBytes(Root + "/linked.dat", QByteArray(64, 'l')));

        // 본문 쪽이 edit.txt를 읽은 순간의 이름 색인 세대(데이터 폴더의 .hcix). 재구축 전에 읽었으면 재구축 전 세대다.
        std::mutex Mutex;
        QHash<QString, QList<quint64>> ReadGenerations;
        testing::SetContentReadObserver([&](const QString& Path) {
            const auto Current = Clean(Path);
            if (Current.compare(Edited, Qt::CaseInsensitive) && !Current.endsWith("/new-child.txt", Qt::CaseInsensitive)) return;
            const auto Generation = LatestGeneration(DataPath);
            std::lock_guard Lock(Mutex);
            ReadGenerations[Current].append(Generation);
        });
        std::function<void()> Armed;
        std::atomic_bool Applied = false;
        std::atomic<quint64> Before = 0;
        std::atomic<int> Rebuilds = 0;
        IndexCatalog Catalog;
        QObject::connect(&Catalog, &IndexCatalog::Updated, &Catalog, [&](const QString&, const QStringList&, bool Rescan) {
            if (!Rescan) return;
            std::function<void()> Work;
            {
                std::lock_guard Lock(Mutex);
                Work = std::exchange(Armed, {});
            }
            // 재구축 직후 추적 스레드 안에서 바꾼다. 이 스레드가 돌아가 다음 변경 기록을 읽을 때 아래 변경이 모두 한 배치로 들어온다.
            if (Work) Work();
            ++Rebuilds;
        }, Qt::DirectConnection);
        const auto Disarm = qScopeGuard([&] {
            std::lock_guard Lock(Mutex);
            Armed = {};
        });
        Catalog.Start({Root}, DataPath, CatalogConfig(true, 100000, Root, 20));
        QTRY_COMPARE_WITH_TIMEOUT(VolumeState(Catalog), QString("ready"), 30000);
        QTRY_COMPARE_WITH_TIMEOUT(ContentPaths(Catalog, "original quiet").value_or(QStringList{}), QStringList{Edited}, 30000);

        // 다음 자동 재구축은 직전 재구축의 소요 시간 4배(최소 1 s) 뒤라, 재구축 직후의 배치는 그만큼 재구축을 기다린다.
        // 그 사이 본문 검색이 수정 내용을 찾아야 한다(본문 쪽 디바운스 0.5 s). 시점이 밀리면 다시 해 본다(최대 3번).
        bool Early = false;
        for (int Attempt = 1; Attempt <= 3 && !Early; ++Attempt) {
            const auto Search = QStringLiteral("changed token%1").arg(Attempt);
            const auto Created = Root + QStringLiteral("/new-a%1/new-child.txt").arg(Attempt);
            const auto CreatedSearch = QStringLiteral("created token%1").arg(Attempt);
            const auto Text = QStringLiteral("p1 %1 %2").arg(Search, QString(Attempt * 9, QChar('x'))).toUtf8();
            Applied = false;
            {
                std::lock_guard Lock(Mutex);
                ReadGenerations.clear();
                Armed = [&, Attempt, Text, Created, CreatedSearch] {
                    // 폴더 구조 변경 2건(master: 한 배치 두 번째부터 재구축), 파일 내용 수정, 하드 링크(본체 뒤에도 재구축 원인).
                    QDir().mkdir(Root + QStringLiteral("/new-a%1").arg(Attempt));
                    QDir().mkdir(Root + QStringLiteral("/new-b%1").arg(Attempt));
                    WriteBytes(Edited, Text);
                    WriteBytes(Created, CreatedSearch.toUtf8());
                    CreateHardLinkW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Root + QStringLiteral("/link%1.dat").arg(Attempt)).utf16()),
                        reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Root + "/linked.dat").utf16()), nullptr);
                    Before = LatestGeneration(DataPath);
                    Applied = true;
                };
            }
            const auto Count = Rebuilds.load();
            QVERIFY(Catalog.RequestRebuild(Root));
            QTRY_VERIFY_WITH_TIMEOUT(Applied.load(), 30000);
            QTRY_COMPARE_WITH_TIMEOUT(ContentPaths(Catalog, Search).value_or(QStringList{}), QStringList{Edited}, 30000);
            QTRY_COMPARE_WITH_TIMEOUT(ContentPaths(Catalog, CreatedSearch).value_or(QStringList{}), QStringList{Created}, 30000);
            QTRY_VERIFY_WITH_TIMEOUT(Rebuilds.load() >= Count + 2, 30000);
            QTRY_COMPARE_WITH_TIMEOUT(VolumeState(Catalog), QString("ready"), 30000);
            QList<quint64> EditedGenerations, CreatedGenerations;
            {
                std::lock_guard Lock(Mutex);
                EditedGenerations = ReadGenerations.value(Edited);
                CreatedGenerations = ReadGenerations.value(Created);
            }
            const auto Generation = Before.load();
            Early = EditedGenerations.contains(Generation) && CreatedGenerations.contains(Generation);
            qInfo("P1 attempt %d: generation before rebuild %llu, edit read before rebuild %d, new file read before rebuild %d",
                Attempt, Generation, int(EditedGenerations.contains(Generation)), int(CreatedGenerations.contains(Generation)));
            // 재구축 뒤: 새 폴더가 이름 검색에 보이고, 본문 결과는 그대로다(재구축 뒤 Reconcile과 겹쳐도 같은 결과).
            const auto Folders = Collect(Catalog.snapshot(), {QStringLiteral("new-a%1").arg(Attempt), "contains", Root});
            QVERIFY(Folders && Folders->size() == 1);
            QCOMPARE(ContentPaths(Catalog, Search).value_or(QStringList{}), QStringList{Edited});
            QCOMPARE(ContentPaths(Catalog, CreatedSearch).value_or(QStringList{}), QStringList{Created});
            QCOMPARE(ContentPaths(Catalog, "original quiet").value_or(QStringList{"?"}), QStringList{});
        }
        QVERIFY2(Early, "재구축이 정해진 배치의 본문 수정이 재구축 전에 본문 검색에 반영되지 않음");
    }

    void FolderDeltaRandom()
    {
        ObserverReset Reset;
        const auto Steps = std::max(1, EnvInt("HC_FOLDER_DELTA_STEPS", 40));
        const auto Seed = quint32(EnvInt("HC_FOLDER_DELTA_SEED", 20261211));
        const auto Every = std::max(1, EnvInt("HC_FOLDER_DELTA_CONTENT_EVERY", 4));
        const bool Ties = qEnvironmentVariable("HC_FOLDER_DELTA_TIES") != "exact";
        auto Passes = qEnvironmentVariable("HC_FOLDER_DELTA_PASSES").split(',', Qt::SkipEmptyParts);
        if (Passes.isEmpty()) Passes = {"1", "2"};
        for (const auto& Name : std::as_const(Passes)) {
            PassOptions Options;
            Options.pass_ = Name.trimmed().toInt();
            QVERIFY2(Options.pass_ == 1 || Options.pass_ == 2, "HC_FOLDER_DELTA_PASSES는 1, 2");
            // 1: 제품 기본(숨김 항목 포함) + 작은 병합 기준(변경분 15건마다 병합, 병합 전후 비교)
            // 2: 숨김 항목을 빼는 설정(폴더 숨김 = 제외 범위 출입, 설계 §6 표)
            Options.hidden_ = Options.pass_ == 1;
            Options.merge_ = Options.pass_ == 1 ? 15 : 100000;
            Options.steps_ = Steps;
            Options.seed_ = Seed + quint32(Options.pass_);
            Options.contentEvery_ = Every;
            Options.nameTies_ = Ties;
            QJsonObject Report;
            RunPass(Options, Report);
            if (QTest::currentTestFailed()) return;
            qInfo("%s", QJsonDocument(Report).toJson(QJsonDocument::Compact).constData());
            AppendReport(Report);
        }
    }

    void FolderDeltaScenario()
    {
        const auto Requested = qEnvironmentVariable("HC_FOLDER_DELTA_SCENARIO");
        if (Requested.isEmpty()) QSKIP("HC_FOLDER_DELTA_SCENARIO(측정용 임시 폴더)가 있을 때만 돈다");
        const auto Work = Clean(Requested);
        QVERIFY2(QFileInfo(Work).fileName().startsWith("hc-", Qt::CaseInsensitive), "측정 폴더 이름은 hc-로 시작해야 한다(끝나면 통째로 지운다)");
        QVERIFY2(!QFileInfo::exists(Work) || QDir(Work).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot),
            "측정 폴더가 비어 있지 않다");
        const auto IndexRoot = Clean(qEnvironmentVariable("HC_FOLDER_DELTA_SCENARIO_ROOT", Work.left(3)));
        auto SizeList = qEnvironmentVariable("HC_FOLDER_DELTA_SCENARIO_SIZES", "10000,100000").split(',', Qt::SkipEmptyParts);
        const auto PollMs = EnvInt("HC_FOLDER_DELTA_SCENARIO_POLL_MS", 0);
        std::optional<BigRunLock> Lock;
        if (const auto LockPath = qEnvironmentVariable("HC_FOLDER_DELTA_LOCK"); !LockPath.isEmpty()) {
            Lock.emplace(LockPath, qEnvironmentVariable("HC_FOLDER_DELTA_LOCK_DEQUEUE") == "1");
            QVERIFY2(Lock->Acquire(qEnvironmentVariable("HC_FOLDER_DELTA_LOCK_NAME", "folder-verify"), EnvInt("HC_FOLDER_DELTA_LOCK_WAIT_MIN", 240)),
                "bigrun.lock을 얻지 못함(순서표 차례가 아니거나 다른 작업이 쥠)");
        }
        QVERIFY2(AvailableGb() >= 8, "사용 가능 메모리가 8 GB보다 적다");
        QVERIFY(QDir().mkpath(Work));
        const auto Cleanup = qScopeGuard([&] {
            const auto Purged = PurgeRecycled(Work);
            QDir(Work).removeRecursively();
            qInfo("cleanup: purged recycle-bin items %d, work folder left %d", Purged, int(QFileInfo::exists(Work)));
        });

        // 준비(재지 않음): 하위 N개 트리, 새 폴더 부모, 이동 대상, 본문 토큰 파일 200개. 색인기를 띄우기 전에 만들어 첫 구축에 넣는다.
        const auto Tag = QUuid::createUuid().toString(QUuid::Id128).left(8);
        QElapsedTimer Setup;
        Setup.start();
        QList<int> Sizes;
        for (const auto& Item : SizeList) Sizes.append(Item.trimmed().toInt());
        for (const auto Size : Sizes)
            QVERIFY2(MakeTree(Work + QStringLiteral("/big%1").arg(Size), Size, QStringLiteral("probe%1-%2.dat").arg(Size).arg(Tag)), "트리를 만들지 못함");
        QVERIFY(QDir().mkpath(Work + "/new100") && QDir().mkpath(Work + "/moved") && QDir().mkpath(Work + "/content/docs"));
        constexpr int ContentFiles = 200;
        for (int I = 0; I < ContentFiles; ++I)
            QVERIFY(WriteBytes(Work + QStringLiteral("/content/docs/c%1.txt").arg(I), QStringLiteral("tkscen%1z function return value setting %2")
                .arg(I).arg(QString(I % 50, QChar('w'))).toUtf8()));
        const auto SetupMs = Setup.elapsed();

        QTemporaryDir Data, Settings;
        QVERIFY(Data.isValid() && Settings.isValid());
        auto Config = DefaultIndexerConfig();
        if (PollMs > 0) Config["tracking"] = QJsonObject{{"ntfsWait", true}, {"refsActiveMs", PollMs}, {"refsIdleMs", PollMs}};
        auto ContentConfig = Config["content"].toObject();
        ContentConfig["enabled"] = true;
        ContentConfig["roots"] = QJsonArray{Work + "/content"};
        Config["content"] = ContentConfig;
        const auto ConfigFile = QDir(Settings.path()).filePath("HyperIndexer.json");
        QVERIFY(WriteBytes(ConfigFile, QJsonDocument(Config).toJson()));
        const auto Pipe = "hc-folder-scenario-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QProcess Server;
        auto Environment = QProcessEnvironment::systemEnvironment();
        Environment.insert("HC_CONTENT_MEASURE", "1");
        Server.setProcessEnvironment(Environment);
        Server.start(QCoreApplication::applicationDirPath() + "/hc-indexd.exe",
            {"user", "--pipe", Pipe, "--data", Data.path(), "--config", ConfigFile, "--root", IndexRoot});
        QVERIFY(Server.waitForStarted(10000));
        IndexClient Client(Pipe);
        const auto StopServer = qScopeGuard([&] {
            Client.Request(Message::Shutdown, {}, 30000);
            if (!Server.waitForFinished(60000)) Server.kill();
        });
        const auto Stats = [&] {
            const auto Reply = Client.Request(Message::Stats, {}, 5000);
            return Reply ? QJsonDocument::fromJson(*Reply).object() : QJsonObject{};
        };
        const auto VolumeOf = [&] { return Stats()["volumes"].toArray().at(0).toObject(); };
        const auto Query = [&](const SearchRequest& Request) -> std::optional<SearchPage> {
            const auto Reply = Client.Request(Message::Query, wire::Encode(Request), 30000);
            return Reply ? wire::DecodePage(*Reply) : std::nullopt;
        };
        const auto Paths = [&](const SearchRequest& Request) -> std::optional<QStringList> {
            const auto Page = Query(Request);
            if (!Page) return std::nullopt;
            QStringList Result;
            for (const auto& Row : Page->rows_) Result.append(Clean(Row.path_));
            return Result;
        };
        const auto Idle = [&] {
            const auto State = VolumeOf()["state"].toString();
            return State == "ready" || State == "catching-up";
        };
        QElapsedTimer Initial;
        Initial.start();
        QTRY_VERIFY_WITH_TIMEOUT(VolumeOf()["state"] == "ready", 30 * 60000);
        QTRY_VERIFY_WITH_TIMEOUT(Stats()["content"].toObject()["state"] == "ready", 30 * 60000);
        const auto InitialMs = Initial.elapsed();
        const auto Volume0 = VolumeOf();
        qInfo().noquote() << QStringLiteral("scenario setup %1 ms, first build+content %2 ms, entries %3, buildMs %4, filesystem %5, tracking %6")
            .arg(SetupMs).arg(InitialMs).arg(Volume0["entries"].toInteger()).arg(Volume0["buildMs"].toInteger())
            .arg(Volume0["filesystem"].toString(), Volume0["tracking"].toString());

        struct Counters { qint64 generation_ = 0; QMap<QString, int> reasons_; ProcessIo io_; qint64 hcj_ = 0; qint64 contentReads_ = 0; qint64 at_ = 0; qint64 sinceChange_ = 0; };
        QElapsedTimer Wall;
        Wall.start();
        qint64 LastGenerationChange = 0, LastGeneration = Volume0["generation"].toInteger();
        const auto Take = [&] {
            Counters Result;
            const auto All = Stats();
            Result.generation_ = All["volumes"].toArray().at(0).toObject()["generation"].toInteger();
            if (Result.generation_ != LastGeneration) { LastGeneration = Result.generation_; LastGenerationChange = Wall.elapsed(); }
            Result.sinceChange_ = Wall.elapsed() - LastGenerationChange;
            Result.reasons_ = RebuildReasons(Data.path());
            Result.io_ = IoOf(Server.processId());
            for (const auto& Name : QDir(Data.path()).entryList({"vol-*.hcj"}, QDir::Files)) Result.hcj_ += QFileInfo(QDir(Data.path()).filePath(Name)).size();
            Result.contentReads_ = All["content"].toObject()["measure"].toObject()["reads"].toInteger();
            Result.at_ = Wall.elapsed();
            return Result;
        };
        // 보일 때까지 기다린다(25 ms 간격). 메모리가 4 GB 아래로 떨어지면 그 측정을 멈춘다(-2). 시간 초과는 -1.
        const auto WaitFor = [&](const std::function<bool()>& Visible, qint64 TimeoutMs) -> qint64 {
            QElapsedTimer Timer;
            Timer.start();
            while (Timer.elapsed() < TimeoutMs) {
                if (Visible()) return Timer.elapsed();
                if (AvailableGb() < 4) return -2;
                const auto Generation = VolumeOf()["generation"].toInteger();
                if (Generation != LastGeneration) { LastGeneration = Generation; LastGenerationChange = Wall.elapsed(); }
                QThread::msleep(25);
            }
            return -1;
        };
        QJsonArray Results;
        const auto Record = [&](const QString& Name, int Size, qint64 ReflectMs, const Counters& Before, const Counters& After, QJsonObject Extra) {
            QMap<QString, int> Reasons;
            for (auto It = After.reasons_.cbegin(); It != After.reasons_.cend(); ++It)
                if (const auto Delta = It.value() - Before.reasons_.value(It.key())) Reasons.insert(It.key(), Delta);
            QJsonObject Item{{"kind", "scenario"}, {"scenario", Name}, {"size", Size}, {"reflectMs", ReflectMs},
                {"settleMs", After.at_ - Before.at_}, {"generations", After.generation_ - Before.generation_}, {"rebuildReasons", ToJson(Reasons)},
                {"msSinceGenerationChange", Before.sinceChange_},
                {"hcjBytesBefore", Before.hcj_}, {"hcjBytesAfter", After.hcj_},
                {"readBytes", After.io_.read_ - Before.io_.read_}, {"readOps", After.io_.readOps_ - Before.io_.readOps_},
                {"writeBytes", After.io_.write_ - Before.io_.write_}, {"otherBytes", After.io_.other_ - Before.io_.other_},
                {"contentReads", After.contentReads_ - Before.contentReads_}, {"buildMs", VolumeOf()["buildMs"].toInteger()},
                {"pollMs", PollMs}};
            for (auto It = Extra.begin(); It != Extra.end(); ++It) Item.insert(It.key(), It.value());
            qInfo("%s", QJsonDocument(Item).toJson(QJsonDocument::Compact).constData());
            AppendReport(Item);
            Results.append(Item);
        };
        // 측정 뒤에는 색인이 다시 쉬는 상태(재구축 없음)가 될 때까지 기다려 다음 측정과 섞이지 않게 한다.
        const auto Settle = [&] { return WaitFor(Idle, 20 * 60000) >= 0; };
        const auto SearchCost = [&](const QString& Label) {
            QJsonObject Costs;
            SearchRequest PathFirst{"", "contains", "", 0, 100};
            PathFirst.sort_ = SortColumn::Path;
            const QList<std::pair<QString, SearchRequest>> Requests{
                {"nameInclude", SearchRequest{"include", "contains", "", 0, 100}},
                {"nameReturn", SearchRequest{"return", "contains", "", 0, 100}},
                {"scopeWork", SearchRequest{"", "contains", Work, 0, 100}},
                {"pathFirstPage", PathFirst}};
            for (const auto& [Key, Request] : Requests) {
                QList<double> Times;
                qint64 Total = -1;
                for (int I = 0; I < 9; ++I) {
                    QElapsedTimer Timer;
                    Timer.start();
                    const auto Page = Query(Request);
                    Times.append(double(Timer.nsecsElapsed()) / 1e6);
                    if (Page) Total = qint64(Page->total_);
                }
                std::sort(Times.begin(), Times.end());
                Costs.insert(Key, QJsonObject{{"medianMs", Times[4]}, {"minMs", Times.front()}, {"count", Total}});
            }
            QJsonObject Item{{"kind", "search-cost"}, {"label", Label}, {"costs", Costs}};
            qInfo("%s", QJsonDocument(Item).toJson(QJsonDocument::Compact).constData());
            AppendReport(Item);
            Results.append(Item);
        };

        SearchCost("no-moved-folders");

        // 1) 새 폴더 100개를 한 배치에
        {
            QVERIFY(Settle());
            const auto Before = Take();
            for (int I = 0; I < 100; ++I) QVERIFY(QDir().mkdir(Work + QStringLiteral("/new100/n%1").arg(I)));
            const auto Parent = QStringLiteral("parent:\"%1/new100\"").arg(Work);
            const auto Reflect = WaitFor([&] { const auto Page = Query({Parent, "everything", ""}); return Page && Page->total_ == 100; }, 20 * 60000);
            QVERIFY(Settle());
            Record("new-folders", 100, Reflect, Before, Take(), {});
        }
        // 2) 폴더 이동 뒤 하위 파일 본문(하위 200개 이름 변경): 본문 결과가 새 경로로 바뀌는 시간과 본문 재추출 수
        {
            QVERIFY(Settle());
            const auto Before = Take();
            QVERIFY(QDir().rename(Work + "/content/docs", Work + "/content/docs-r"));
            const auto Expected = QStringList{Work + "/content/docs-r/c7.txt"};
            const auto Reflect = WaitFor([&] { return Paths({"tkscen7z", "content", ""}) == Expected; }, 20 * 60000);
            // 본문 재추출이 멈출 때까지(3 s 동안 그대로)
            qint64 Reads = -1;
            QElapsedTimer Quiet;
            Quiet.start();
            for (QDeadlineTimer Until(10 * 60000); !Until.hasExpired() && Quiet.elapsed() < 3000; QThread::msleep(100)) {
                const auto Now = Stats()["content"].toObject()["measure"].toObject()["reads"].toInteger();
                if (Now != Reads) { Reads = Now; Quiet.restart(); }
            }
            QVERIFY(Settle());
            const auto After = Take();
            const auto Sample = Paths({"tkscen150z", "content", ""});
            Record("content-folder-move", ContentFiles, Reflect, Before, After,
                {{"contentPathsUpdated", Sample == QStringList{Work + "/content/docs-r/c150.txt"}}});
        }
        // 3) 하위 N개 폴더: 이름 변경 → 다른 폴더 아래로 이동 → 휴지통 → 되살림
        for (const auto Size : std::as_const(Sizes)) {
            const auto Probe = QStringLiteral("probe%1-%2.dat").arg(Size).arg(Tag);
            const auto Original = Work + QStringLiteral("/big%1").arg(Size);
            const auto Renamed = Original + "-r";
            const auto Moved = Work + QStringLiteral("/moved/big%1-r").arg(Size);
            const auto ProbeAt = [&](const QString& Folder) {
                return [&, Folder] { return Paths({Probe, "contains", ""}) == QStringList{Folder + "/s0/" + Probe}; };
            };
            {
                QVERIFY(Settle());
                const auto Before = Take();
                QVERIFY(QDir().rename(Original, Renamed));
                const auto Reflect = WaitFor(ProbeAt(Renamed), 20 * 60000);
                QVERIFY(Settle());
                Record("rename", Size, Reflect, Before, Take(), {});
            }
            {
                QVERIFY(Settle());
                const auto Before = Take();
                QVERIFY(QDir().rename(Renamed, Moved));
                const auto Reflect = WaitFor(ProbeAt(Moved), 20 * 60000);
                QVERIFY(Settle());
                Record("move", Size, Reflect, Before, Take(), {});
            }
            if (Size == Sizes.last()) SearchCost(QStringLiteral("after-move-%1").arg(Size));
            {
                QVERIFY(Settle());
                const auto Before = Take();
                QElapsedTimer Operation;
                Operation.start();
                QVERIFY2(RecycleFolder(Moved), "휴지통으로 보내지 못함");
                const auto OperationMs = Operation.elapsed();
                bool Recycled = false;
                QStringList Seen;
                for (QDeadlineTimer Until(10000); !Recycled && !Until.hasExpired(); QThread::msleep(200)) {
                    Seen.clear();
                    OnShellThread([&] {
                        return ForRecycled(Work, [&](IShellItem*, const QString& Path) {
                            Seen.append(QDir(Work).relativeFilePath(Path));
                            Recycled |= !Path.compare(Moved, Qt::CaseInsensitive);
                            return true;
                        });
                    });
                }
                QVERIFY2(Recycled && !QFileInfo::exists(Moved), qUtf8Printable(QStringLiteral("휴지통에 들어가지 않음(영구 삭제되었거나 남아 있음). 휴지통의 측정 항목: [%1]")
                    .arg(Seen.join(", "))));
                const auto Reflect = WaitFor([&] { const auto Found = Paths({Probe, "contains", ""}); return Found && Found->isEmpty(); }, 20 * 60000);
                QVERIFY(Settle());
                Record("recycle", Size, Reflect, Before, Take(), {{"shellOperationMs", OperationMs}});
            }
            {
                QVERIFY(Settle());
                const auto Before = Take();
                QElapsedTimer Operation;
                Operation.start();
                QVERIFY2(RestoreFolder(Moved), "휴지통에서 되살리지 못함");
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(Moved + "/s0/" + Probe), 60000);
                const auto OperationMs = Operation.elapsed();
                const auto Reflect = WaitFor(ProbeAt(Moved), 20 * 60000);
                QVERIFY(Settle());
                Record("restore", Size, Reflect, Before, Take(), {{"shellOperationMs", OperationMs}});
            }
        }
        const auto Final = Take();
        QJsonObject Summary{{"kind", "scenario-summary"}, {"setupMs", SetupMs}, {"initialMs", InitialMs}, {"entries", Volume0["entries"].toInteger()},
            {"buildMs", Volume0["buildMs"].toInteger()}, {"filesystem", Volume0["filesystem"].toString()}, {"tracking", Volume0["tracking"].toString()},
            {"pollMs", PollMs}, {"notifyActive", VolumeOf()["notify"].toBool()},
            {"rebuildReasons", ToJson(Final.reasons_)}, {"generations", Final.generation_ - Volume0["generation"].toInteger()}};
        qInfo("%s", QJsonDocument(Summary).toJson(QJsonDocument::Compact).constData());
        AppendReport(Summary);
        for (const auto& Item : std::as_const(Results)) {
            const auto Object = Item.toObject();
            if (Object["kind"] == "scenario") QVERIFY2(Object["reflectMs"].toInteger() >= 0, qUtf8Printable(Object["scenario"].toString() + QStringLiteral(" 반영 실패")));
        }
    }
}
