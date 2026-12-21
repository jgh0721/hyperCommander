#include "commonLibs/storage/search.hpp"
#include "UniqueLibs/qtSearch.hpp"
#include "UniqueLibs/koreanSearchPattern.hpp"
#include "UniqueLibs/everythingSearchSession.hpp"
#include "everythingStreamFixture.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "memoryStorage.hpp"
#include "UniqueLibs/folderSize.hpp"
#include "HyperSearchIndexer/searchIndexPath.hpp"
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QtTest>
#include <set>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QDialog>
#include <QLabel>
#include <QComboBox>
#include "UniqueLibs/indexEngine.hpp"
#include "UniqueLibs/indexFolderSizes.hpp"

using namespace hc::storage;
class SearchTests : public QObject {
    Q_OBJECT
private slots:
    void tagExpressions() {
        using hc::index::TagExpression;
        const auto Query = TagExpression::Parse(R"(ext:mp3 artist:"ONE Two" tag.year:>=2020)");
        QVERIFY(Query.valid_);
        QCOMPARE(Query.names_,"ext:mp3");
        QCOMPARE(Query.Fields(),QStringList({"tag.artist","tag.year"}));
        hc::meta::ReadResult Song;
        Song.state_ = hc::meta::ReadState::Hit;
        Song.fields_["tag.artist"] = {{QString("first")},{QString("one two three")}};
        Song.fields_["tag.year"] = {{qint64(2020)}};
        QVERIFY(Query.Matches(Song));
        QVERIFY(!TagExpression::Parse("tag.year:>2020").Matches(Song));
        QVERIFY(!TagExpression::Parse("artist:=one").Matches(Song));
        QVERIFY(!TagExpression::Parse("tag.year:abc").valid_);
        QVERIFY(!TagExpression::Parse("tag.unknown:x").valid_);
        QVERIFY(!TagExpression::Parse("artist:one | x").valid_);
        QVERIFY(TagExpression::Parse(R"("artist:one" name:two path:C:/ size:>20 dm:today)").terms_.empty());
        Song.state_ = hc::meta::ReadState::Denied;
        QVERIFY(!Query.Matches(Song));
    }
    void koreanPatternRanges() {
        using namespace hc::quickfind;
        const QString Initials = QStringLiteral("ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ");
        for (int Cho = 0; Cho < Initials.size(); ++Cho) {
            QCOMPARE(ChoseongIndex(Initials[Cho]), Cho);
            QRegularExpression Re("\\A" + ChoseongAtom(Cho) + "\\z"); QVERIFY(Re.isValid());
            QVERIFY(Re.match(QString(Initials[Cho])).hasMatch());
            for (int Offset = 0; Offset < 588; ++Offset) {
                const QString Syllable(QChar(ushort(0xac00 + Cho * 588 + Offset)));
                QVERIFY(Re.match(Syllable).hasMatch());
                QVERIFY(Re.match(Syllable.normalized(QString::NormalizationForm_D)).hasMatch());
            }
            if (Cho) QVERIFY(!Re.match(QString(QChar(ushort(0xac00 + Cho * 588 - 1)))).hasMatch());
            if (Cho < 18) QVERIFY(!Re.match(QString(QChar(ushort(0xac00 + (Cho + 1) * 588)))).hasMatch());
        }
    }
    void koreanPatternCompositionAndLiteral() {
        using namespace hc::quickfind;
        const auto Matches = [](const QString& Query, const QString& Name, int Composition = -1) {
            return QRegularExpression(KoreanSearchPattern(Query, "starts", Composition)).match(Name).hasMatch();
        };
        QVERIFY(Matches("ㅎㄱ", "한글.txt"));
        QVERIFY(Matches("ㅎ글", QStringLiteral("한글.txt").normalized(QString::NormalizationForm_D)));
        QVERIFY(!Matches("하", "한"));
        QVERIFY(!Matches("하", QStringLiteral("한").normalized(QString::NormalizationForm_D)));
        QVERIFY(Matches("하", "한", 0));
        QVERIFY(Matches("한", "하나", 0)); QVERIFY(!Matches("한", "하나"));
        QVERIFY(Matches("닭", "달기", 0));
        QVERIFY(Matches("a.[ㅎ]", "a.[한]")); QVERIFY(!Matches("a.[ㅎ]", "ax한"));
        QVERIFY(!QRegularExpression(KoreanSearchPattern("ㅎㄱ", "ends")).match("보고서_한글.txt").hasMatch());
        QVERIFY(QRegularExpression(KoreanSearchPattern("ㅎㄱ", "ends")).match("보고서_한글").hasMatch());
    }
private slots:
    void everythingDisplayIntervalSettings() {
        using hc::quickfind::Settings;
        QVERIFY(Settings::FromJson({}).everythingKorean_);
        QVERIFY(!Settings::FromJson({{"everythingKorean", false}}).everythingKorean_);
        QVERIFY(hc::quickfind::Matches("한글.txt", "ㅎㄱ", "korean:starts"));
        QVERIFY(!hc::quickfind::Matches("한글.txt", "ㅎㄱ", "starts"));
        QVERIFY(hc::quickfind::Matches("하나.txt", "한", "korean:starts:0"));
        QVERIFY(!hc::quickfind::Matches("하나.txt", "한", "korean:starts"));
        QCOMPARE(Settings::FromJson({}).everythingDisplayIntervalMs_, 500);
        for (const auto Value : {QJsonValue(0), QJsonValue(-1), QJsonValue(49), QJsonValue(5001), QJsonValue(500.5), QJsonValue("1000"), QJsonValue(true)})
            QCOMPARE(Settings::FromJson({{"everythingDisplayIntervalMs", Value}}).everythingDisplayIntervalMs_, 500);
        for (const int Value : {50, 501, 1000, 5000}) {
            const auto SettingsValue = Settings::FromJson({{"everythingDisplayIntervalMs", Value}});
            QCOMPARE(SettingsValue.everythingDisplayIntervalMs_, Value);
            QCOMPARE(Settings::FromJson(SettingsValue.ToJson()).everythingDisplayIntervalMs_, Value);
        }
    }
    void everythingStreamAllResultsAndCancellation() {
        QTemporaryDir Dir; QVERIFY(Dir.isValid()); QJsonArray Paths;
        for (int I = 0; I < 10001; ++I) {
            const auto Path = Dir.filePath(QStringLiteral("검색-%1.txt").arg(I));
            QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("test"); Paths.append(Path);
        }
        QFile Fixture(Dir.filePath("input.json")); QVERIFY(Fixture.open(QIODevice::WriteOnly));
        Fixture.write(QJsonDocument(Paths).toJson()); Fixture.close();
        qputenv("HC_EVERYTHING_TEST_INPUT", Fixture.fileName().toUtf8()); qputenv("HC_EVERYTHING_TEST_MODE", "slow");
        const auto Restore = qScopeGuard([] { qunsetenv("HC_EVERYTHING_TEST_INPUT"); qunsetenv("HC_EVERYTHING_TEST_MODE"); });
        hc::search::EverythingSession Session(nullptr, MakeNativeReadProvider(LocatorKind::Local), MakeNativeReadProvider(LocatorKind::Smb));
        std::set<std::string> Seen; QString Status; int Calls = 0;
        Session.append_ = [&](auto Entries) { ++Calls; for (const auto& Entry : Entries) { QVERIFY(Entry.id_.revision_); QVERIFY(FilesystemPath(Entry)); QCOMPARE(*FilesystemPath(Entry), Entry.locator_.root_); Seen.insert(Entry.locator_.root_); } };
        Session.status_ = [&](const QString& Text) { Status = Text; };
        Session.Start("검색", "contains", 5000, QCoreApplication::applicationFilePath());
        QTRY_VERIFY_WITH_TIMEOUT(!Seen.empty(), 5000); QVERIFY(Seen.size() < 10001);
        Session.SetDisplayInterval(50);
        QTRY_VERIFY_WITH_TIMEOUT(!Session.Running(), 30000);
        QCOMPARE(Seen.size(), size_t(10001)); QVERIFY(Calls > 1); QVERIFY(!Status.contains("부분"));
        hc::search::EverythingSession Cancelled(nullptr, MakeNativeReadProvider(LocatorKind::Local), MakeNativeReadProvider(LocatorKind::Smb));
        int Appended = 0; Cancelled.append_ = [&](auto Entries) { Appended += int(Entries.size()); };
        Cancelled.Start("검색", "starts", 50, QCoreApplication::applicationFilePath());
        QTRY_VERIFY_WITH_TIMEOUT(Appended > 0, 5000); Cancelled.Cancel(); const auto Before = Appended;
        QTest::qWait(250); QCOMPARE(Appended, Before); QVERIFY(!Cancelled.Running());
    }
    void indexCoverageByScope() {
        using namespace hc::index;
        const QJsonArray Volumes{QJsonObject{{"root", "C:/"}, {"state", "catching-up"}},
            QJsonObject{{"root", "D:/docs"}, {"state", "stale"}}, QJsonObject{{"root", "I:/"}, {"state", "error"}}};
        const auto Global = VolumeAvailability(Volumes, {});
        QVERIFY(Global.searchable_); QVERIFY(Global.detail_.contains("I:/"));
        QVERIFY(VolumeAvailability(Volumes, "c:/").searchable_);
        QVERIFY(VolumeAvailability(Volumes, "D:\\docs\\nested").searchable_);
        QVERIFY(VolumeAvailability(Volumes, "D:/").detail_.contains("일부 하위 폴더"));
        QVERIFY(!VolumeAvailability(Volumes, "D:/docs-old").searchable_);
        QVERIFY(!VolumeAvailability(Volumes, "I:/").searchable_);
        QVERIFY(!VolumeAvailability({}, {}).searchable_);
    }
    void nativeIndexConsumers() {
        using namespace hc::index;
        IndexClient Client;
        if (Client.Request(Message::Ping)) QSKIP("The product instance is already in use");
        QTemporaryDir Source, Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QVERIFY(QDir(Source.path()).mkdir("nested"));
        QFile File(Source.filePath("nested/item.txt"));
        QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("abc"), 3); File.close();
        QProcess Server;
        for (int I = 0; I < 65; ++I) {
            QFile Candidate(Source.filePath(QString("track%1.mp3").arg(I)));
            QVERIFY(Candidate.open(QIODevice::WriteOnly));
            QCOMPARE(Candidate.write("audio"),5);
        }
        // The absent second root stays unavailable even after the first root is searchable.
        Server.start(QCoreApplication::applicationDirPath() + "/hc-indexd.exe",
            {"user", "--root", Source.path(), "--root", Data.filePath("absent"), "--data", Data.path(), "--config", Data.filePath("index.json")});
        QVERIFY(Server.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(ReadyForSearch(Client, Source.path()), 10000);
        {
            IndexClient::Connection Connection;
            SearchRequest Q{"^track[0-9]+[.]mp3$", "everything", Source.path(), 0, 5};
            Q.sdkFlags_ = MatchRegex | MatchCase;
            const auto First = ReadIndexPage(Connection, Q, {});
            QVERIFY(First.page_ && First.page_->total_ == 65 && First.page_->rows_.size() == 5);
            Q.revision_ = First.page_->revision_;
            Q.offset_ = 5;
            const auto Next = ReadIndexPage(Connection, Q, {});
            QVERIFY(Next.page_ && Next.page_->rows_.size() == 5);
            QVERIFY(First.page_->rows_.front().path_ != Next.page_->rows_.front().path_);
        }
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        for (const auto& Engine : {QString("auto"), QString("hcindex")}) {
            hc::search::EverythingSession Session(nullptr, Reader, {});
            int Rows = 0;
            Session.append_ = [&](auto Items) { Rows += int(Items.size()); };
            Session.Start("item", "starts", 50, {}, Engine);
            QTRY_VERIFY_WITH_TIMEOUT(!Session.Running(), 5000);
            QCOMPARE(Rows, 1);
        }
        // Two fully filtered pages must not end the search or reset its cursor.
        hc::search::EverythingSession Tags(nullptr, Reader, {});
        std::atomic_int Visited = 0;
        int Matched = 0;
        Tags.tags_ = [&](const QStringList& Paths,const QStringList& Fields,std::stop_token) {
            QList<hc::meta::ReadResult> Replies;
            if (Fields != QStringList{"tag.artist"}) return Replies;
            for (const auto& Path : Paths) {
                hc::meta::ReadResult R;
                R.key_.path_ = Path;
                R.state_ = hc::meta::ReadState::Hit;
                R.fields_["tag.artist"] = {{QString(++Visited == 65 ? "Match" : "Other")}};
                Replies.append(R);
            }
            return Replies;
        };
        Tags.append_ = [&](auto Items) { Matched += int(Items.size()); };
        Tags.Start("ext:mp3 artist:match","starts",50,{},"hcindex");
        QTRY_VERIFY_WITH_TIMEOUT(!Tags.Running(),10000);
        QCOMPARE(Visited.load(),65);
        QCOMPARE(Matched,1);
        EntrySnapshot Target;
        Target.name_ = "nested";
        const auto Sizes = hc::folders::NativeSizes(Source.path(), {Target}, {});
        QVERIFY(Sizes && Sizes->value("nested") == 3);
        auto Scope = hc::search::MakeHcIndexSearch(Reader)->Search({{LocatorKind::Local, Source.path().toStdString()}}, hc::search::Compile("ext:txt").Value());
        QVERIFY(Scope.HasValue());
        auto Page = Scope.Value()->Next(10, {}).get();
        QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().matches_.size(), size_t(1));
        const auto Missing = Data.filePath("absent");
        auto NoScope = hc::search::MakeHcIndexSearch(Reader)->Search({{LocatorKind::Local, Missing.toStdString()}}, hc::search::Compile("ext:txt").Value());
        QVERIFY(NoScope.HasValue());
        const auto Failure = NoScope.Value()->Next(10, {}).get();
        QVERIFY(!Failure.HasValue()); QCOMPARE(Failure.Failure().code_, std::string("hc-index-scope-unavailable"));
        QString Reason;
        QVERIFY(!hc::folders::NativeSizes(Missing, {Target}, {}, &Reason));
        QVERIFY(Reason.contains(Missing));
        // Content indexing is disabled in this fixture. Auto must launch the
        // regular Everything helper and explain the transition.
        hc::search::EverythingSession Fallback(nullptr, Reader, {});
        QString Status;
        Fallback.status_ = [&](const QString& Text) { Status = Text; };
        Fallback.Start("content:hc-test-8b7560a4", "starts", 50, {}, "auto");
        QTRY_VERIFY_WITH_TIMEOUT(Fallback.findChild<QProcess*>(), 5000);
        QVERIFY(Fallback.findChild<QProcess*>()->program().endsWith("/hc-search-index.exe"));
        QVERIFY(Status.contains("Everything으로 전환"));
        Fallback.Cancel();
        QVERIFY(Client.Request(Message::Shutdown));
        QVERIFY(Server.waitForFinished());
    }
    void everythingStreamProtocolFailure() {
        QTemporaryDir Dir; QFile Fixture(Dir.filePath("input.json")); QVERIFY(Fixture.open(QIODevice::WriteOnly));
        Fixture.write(QJsonDocument(QJsonArray{Dir.filePath("missing.txt")}).toJson()); Fixture.close();
        qputenv("HC_EVERYTHING_TEST_INPUT", Fixture.fileName().toUtf8()); qputenv("HC_EVERYTHING_TEST_MODE", "bad-sequence");
        const auto Restore = qScopeGuard([] { qunsetenv("HC_EVERYTHING_TEST_INPUT"); qunsetenv("HC_EVERYTHING_TEST_MODE"); });
        hc::search::EverythingSession Session(nullptr, MakeNativeReadProvider(LocatorKind::Local), MakeNativeReadProvider(LocatorKind::Smb));
        QString Status; Session.status_ = [&](const QString& Text) { Status = Text; };
        Session.Start("a", "contains", 50, QCoreApplication::applicationFilePath());
        QTRY_VERIFY_WITH_TIMEOUT(!Session.Running(), 5000); QVERIFY(Status.contains("부분"));
    }
    void folderSizeTraversalAndPolicies() {
        test::MemoryProvider Provider;
        const auto Folder = Provider.Add(Provider.Root(), "folder", {}, true);
        const auto Root = Provider.Stat(Folder, {}).get().Value();
        Provider.Add(Root.locator_, "one", std::vector<std::byte>(3));
        const auto Nested = Provider.Add(Root.locator_, "nested", {}, true);
        Provider.Add(Provider.Stat(Nested, {}).get().Value().locator_, "two", std::vector<std::byte>(7));
        OperationContext Context; Context.maxPageItems_ = 1;
        auto Size = hc::folders::Measure(Provider, Root, Context); QVERIFY(Size.HasValue()); QCOMPARE(Size.Value(), 10u);
        const auto Empty = Provider.Add(Root.locator_, "empty", {}, true);
        Size = hc::folders::Measure(Provider, Provider.Stat(Empty, {}).get().Value(), Context); QVERIFY(Size.HasValue()); QCOMPARE(Size.Value(), 0u);
        auto Missing = Root; Missing.locator_.root_ += "/missing";
        QVERIFY(!hc::folders::Measure(Provider, Missing, Context).HasValue());
        Context.maxEnumerationEntries_ = 1; QVERIFY(!hc::folders::Measure(Provider, Root, Context).HasValue());
        std::stop_source Stop; Stop.request_stop(); Context.stopToken_ = Stop.get_token();
        Size = hc::folders::Measure(Provider, Root, Context); QVERIFY(!Size.HasValue()); QCOMPARE(Size.Failure().category_, ErrorCategory::Cancelled);
        const Locator Local{LocatorKind::Local, "C:\\fixture"}, Network{LocatorKind::Smb, "\\\\server\\share"};
        QVERIFY(!hc::folders::Automatic("manual", Local)); QVERIFY(hc::folders::Automatic("local", Local));
        QVERIFY(!hc::folders::Automatic("local", Network)); QVERIFY(hc::folders::Automatic("all", Network));
        QVERIFY(!hc::folders::Automatic("everything", Network)); QVERIFY(!hc::folders::Automatic("all", {LocatorKind::Archive, "archive.zip"}));
        const Locator UncLocal{LocatorKind::Local, "\\\\server\\share\\folder"};
        const Locator ExtendedUnc{LocatorKind::Local, "\\\\?\\UNC\\server\\share\\folder"};
        const Locator Redirected{LocatorKind::Smb, "\\\\tsclient\\C\\folder"};
        for (const auto& At : {Network, UncLocal, ExtendedUnc, Redirected}) {
            QVERIFY(hc::folders::IsNetwork(At));
            for (const auto* Mode : {"manual", "local", "everything"}) QVERIFY(!hc::folders::Automatic(Mode, At));
            QVERIFY(hc::folders::Automatic("all", At));
            const auto RemoteId = Provider.Add(At, "measured", {}, true);
            const auto Remote = Provider.Stat(RemoteId, {}).get().Value();
            Provider.Add(Remote.locator_, "data", std::vector<std::byte>(11));
            const auto Measured = hc::folders::Measure(Provider, Remote, {});
            QVERIFY(Measured.HasValue()); QCOMPARE(Measured.Value(), 11u);
            const auto IndexDenied = hc::folders::Indexed(QString::fromStdString(At.root_), {}, "must-not-start.exe");
            QVERIFY(!IndexDenied.HasValue()); QCOMPARE(IndexDenied.Failure().code_, std::string("folder-size-index-local-only"));
        }
        const auto Drives = GetLogicalDrives();
        for (int I = 0; I < 26; ++I) if (Drives & (1u << I)) {
            const auto Drive = QString(QChar('A' + I)) + ":\\";
            if (GetDriveTypeW(reinterpret_cast<LPCWSTR>(Drive.utf16())) == DRIVE_REMOTE)
                QVERIFY(hc::folders::IsNetwork({LocatorKind::Local, (Drive + "folder").toStdString()}));
        }
    }
    void folderSizeIndexParentPaths() {
        QVERIFY(hc::search::IndexParentMatches("D:", "D:/"));
        QVERIFY(hc::search::IndexParentMatches("d:", "D:\\"));
        QVERIFY(hc::search::IndexParentMatches("D:\\", "D:/"));
        QVERIFY(hc::search::IndexParentMatches("D:\\AI", "d:/AI/"));
        QVERIFY(hc::search::IndexParentMatches("\\\\server\\share", "//server/share/"));
        QVERIFY(!hc::search::IndexParentMatches("C:", "D:/"));
        QVERIFY(!hc::search::IndexParentMatches("D:", "D:/AI"));
        QVERIFY(!hc::search::IndexParentMatches("D:\\AI\\nested", "D:/AI"));
        QVERIFY(!hc::search::IndexParentMatches("D:AI", "D:/AI"));
    }
    void folderSizeIndexProtocol() {
        const auto Previous = qgetenv("HC_FOLDER_SIZE_TEST_HELPER");
        const auto Restore = qScopeGuard([&] { if (Previous.isNull()) qunsetenv("HC_FOLDER_SIZE_TEST_HELPER"); else qputenv("HC_FOLDER_SIZE_TEST_HELPER", Previous); });
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        qputenv("HC_FOLDER_SIZE_TEST_HELPER", "valid");
        auto Sizes = hc::folders::Indexed(Directory.path(), {}, QCoreApplication::applicationFilePath());
        QVERIFY(Sizes.HasValue()); QCOMPARE(Sizes.Value().value("empty"), 0u); QCOMPARE(Sizes.Value().value("large"), 9007199254740993ull);
        qputenv("HC_FOLDER_SIZE_TEST_HELPER", "malformed");
        QVERIFY(!hc::folders::Indexed(Directory.path(), {}, QCoreApplication::applicationFilePath()).HasValue());
        qputenv("HC_FOLDER_SIZE_TEST_HELPER", "slow"); std::stop_source Stop; Stop.request_stop(); OperationContext Context; Context.stopToken_ = Stop.get_token();
        Sizes = hc::folders::Indexed(Directory.path(), Context, QCoreApplication::applicationFilePath());
        QVERIFY(!Sizes.HasValue()); QCOMPARE(Sizes.Failure().category_, ErrorCategory::Cancelled);
    }
    void recursivePagesAndLimits() {
        auto Provider = std::make_shared<test::MemoryProvider>();
        const auto Root = Provider->Root();
        auto Folder = Provider->Add(Root, "folder", {}, true);
        const auto Child = Provider->Stat(Folder, {}).get().Value().locator_;
        for (int I = 0; I < 600; ++I) Provider->Add(I < 300 ? Root : Child, "file" + std::to_string(I) + ".txt");
        auto Factory = MakeEnumeratingSearch(Provider);
        auto Open = Factory->Search({Root}, [](const auto& Entry) { return !Entry.directory_; }); QVERIFY(Open.HasValue());
        std::set<std::string> Names;
        for (int Pages = 0; Pages < 100; ++Pages) {
            auto Page = Open.Value()->Next(17, {}).get(); QVERIFY(Page.HasValue()); QVERIFY(Page.Value().matches_.size() <= 17);
            for (const auto& Entry : Page.Value().matches_) QVERIFY(Names.insert(Entry.name_).second);
            if (Page.Value().end_) break;
        }
        QCOMPARE(Names.size(), 600u);
        auto Shallow = Factory->Search({Root, false}, [](const auto&) { return true; });
        int Count = 0; bool End = false;
        while (!End) { auto Page = Shallow.Value()->Next(256, {}).get(); QVERIFY(Page.HasValue()); Count += int(Page.Value().matches_.size()); End = Page.Value().end_; }
        QCOMPARE(Count, 301);
        auto Limited = Factory->Search({Root, true, 32, 10}, [](const auto&) { return true; });
        auto Page = Limited.Value()->Next(256, {}).get(); QVERIFY(Page.HasValue()); QVERIFY(Page.Value().partial_); QVERIFY(Page.Value().end_); QCOMPARE(Page.Value().visited_, 10u);
        auto Empty = Factory->Search({Root}, [](const auto&) { return false; });
        auto First = Empty.Value()->Next(3, {}).get(); QVERIFY(First.HasValue()); QVERIFY(!First.Value().end_); QCOMPARE(First.Value().visited_, 256u);
        std::stop_source Stop; Stop.request_stop(); OperationContext Context; Context.stopToken_ = Stop.get_token();
        QCOMPARE(Open.Value()->Next(5, Context).get().Failure().category_, ErrorCategory::Cancelled);
        QCOMPARE(Open.Value()->Next(0, {}).get().Failure().category_, ErrorCategory::InvalidRequest);
        Context = {}; Context.deadline_ = std::chrono::steady_clock::now();
        QCOMPARE(Open.Value()->Next(5, Context).get().Failure().code_, std::string("deadline-exceeded"));
    }
    void unicodeAndMetadata() {
        EntrySnapshot Entry; Entry.name_ = "한글 ÉTÉ.txt"; Entry.locator_ = {LocatorKind::Local, "C:/한글/ÉTÉ.txt"}; Entry.id_ = {{"local"}, "id", IdentityScope::Persistent, ResourceRevision{"1"}};
        hc::search::MetadataSnapshot Values{{QString::fromStdString(Serialize(Entry.id_)), {{"author", "작성자"}}}};
        auto Matcher = hc::search::Compile("name:été ext:TXT author:작성", Values); QVERIFY(Matcher.HasValue()); QVERIFY(Matcher.Value()(Entry));
        Entry.id_.revision_ = ResourceRevision{"2"}; QVERIFY(!Matcher.Value()(Entry));
        QVERIFY(!hc::search::Compile("name:").HasValue());
        Entry.directory_ = true; QVERIFY(!hc::search::Compile("ext:txt").Value()(Entry));
    }
    void archiveScope() {
        Locator Root{LocatorKind::Archive, "fixture.zip", {{"wcx", "/"}}}; auto Child = Root; Child.nesting_[0].entry_ = "/nested";
        EntrySnapshot Folder; Folder.directory_ = true; Folder.name_ = "nested"; Folder.locator_ = Child;
        EntrySnapshot File; File.name_ = "한글.txt"; File.locator_ = Child; File.locator_.nesting_[0].entry_ += "/한글.txt";
        auto Provider = MakeArchiveReadProvider(Root, {{Root, {Folder}}, {Child, {File}}});
        auto Cursor = MakeEnumeratingSearch(Provider)->Search({Root}, hc::search::Compile("ext:txt").Value()); QVERIFY(Cursor.HasValue());
        auto Page = Cursor.Value()->Next(10, {}).get(); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().matches_.size(), 1u); QCOMPARE(Page.Value().matches_[0].locator_, File.locator_);
        QVERIFY(!hc::search::MakeEverythingSearch("missing.exe")->Search({Root}, [](const auto&) { return true; }).HasValue());
    }
    void nativeFreshnessAndDialog() {
        QTemporaryDir Dir; QVERIFY(Dir.isValid());
        QFile File(Dir.filePath("search.txt")); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("before"); File.close();
        const Locator Root{LocatorKind::Local, QDir::toNativeSeparators(Dir.path()).toStdString()}; auto Provider = MakeNativeReadProvider(LocatorKind::Local);
        auto Cursor = MakeEnumeratingSearch(Provider)->Search({Root}, [](const auto&) { return true; });
        auto Page = Cursor.Value()->Next(10, {}).get(); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().matches_.size(), 1u);
        const auto Original = Page.Value().matches_[0]; QVERIFY(File.open(QIODevice::WriteOnly)); File.write("different size"); File.close();
        QCOMPARE(Provider->Stat(Original.id_, {}).get().Failure().category_, ErrorCategory::StaleRevision);
        QWidget Parent; bool Activated = false;
        hc::search::Show(&Parent, Provider, Root, {}, [&](const auto&) { Activated = true; });
        auto* Dialog = Parent.findChild<QDialog*>("hc.searchDialog"); QVERIFY(Dialog);
        auto* Engine = Dialog->findChild<QComboBox*>("hc.search.engine");
        QVERIFY(Engine);
        for (const auto* Choice : {"auto", "hcindex", "everything", "direct"}) QVERIFY(Engine->findData(Choice) >= 0);
        QCOMPARE(hc::index::SearchEngine({{"engine", "index"}}), QString("hcindex"));
        QCOMPARE(hc::index::SearchEngine({{"indexEngine", "everything"}, {"engine", "index"}}), QString("everything"));
        Engine->setCurrentIndex(Engine->findData("direct"));
        Dialog->findChild<QLineEdit*>("hc.search.query")->setText("ext:txt");
        auto* Start = Dialog->findChild<QPushButton*>("hc.search.start"); Start->click();
        auto* Results = Dialog->findChild<QTreeWidget*>("hc.search.results");
        QTRY_COMPARE_WITH_TIMEOUT(Results->topLevelItemCount(), 1, 5000);
        QVERIFY(Dialog->findChild<QLabel*>("hc.search.status")->text().contains(QString::fromUtf8("완료")));
        QMetaObject::invokeMethod(Results, "itemDoubleClicked", Q_ARG(QTreeWidgetItem*, Results->topLevelItem(0)), Q_ARG(int, 0)); QVERIFY(Activated);
        QPointer<QDialog> Guard(Dialog); Dialog->close(); QTRY_VERIFY(Guard.isNull());
        auto Missing = hc::search::MakeEverythingSearch(Dir.filePath("absent.exe"))->Search({Root}, [](const auto&) { return true; });
        QVERIFY(Missing.HasValue()); QCOMPARE(Missing.Value()->Next(10, {}).get().Failure().code_, std::string("search-index-helper-unavailable"));
    }
    void indexPagesScopeAndCancellation() {
        QTemporaryDir Dir; QVERIFY(Dir.isValid());
        const auto Path = Dir.filePath(QString::fromUtf8("한글.txt"));
        { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("fresh"); }
        QJsonArray Paths{Path, Dir.path() + "-outside/escape.txt", Dir.filePath("removed.txt"), Path};
        { QFile Fixture(Dir.filePath("index.json")); QVERIFY(Fixture.open(QIODevice::WriteOnly)); Fixture.write(QJsonDocument(Paths).toJson()); }
        qputenv("HC_SEARCH_TEST_HELPER", "1");
        const auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        const auto Factory = hc::search::MakeEverythingSearch(QCoreApplication::applicationFilePath(), Reader);
        auto Cursor = Factory->Search({{LocatorKind::Local, Dir.path().toStdString()}}, [](const auto&) { return true; }); QVERIFY(Cursor.HasValue());
        auto Page = Cursor.Value()->Next(2, {}).get(); QVERIFY(Page.HasValue());
        QCOMPARE(Page.Value().freshness_, SearchFreshness::IndexUnverified); QCOMPARE(Page.Value().matches_.size(), 1u);
        QCOMPARE(Page.Value().matches_[0].size_, 5u); QVERIFY(Page.Value().partial_); QVERIFY(!Page.Value().end_);
        const auto Original = Reader->Resolve({LocatorKind::Local, QDir::toNativeSeparators(Path).toStdString()}, {}).get(); QVERIFY(Original.HasValue());
        QCOMPARE(Page.Value().matches_[0].id_, Original.Value().id_); // Reuse the tab's provider session for metadata identity.
        Page = Cursor.Value()->Next(2, {}).get(); QVERIFY(Page.HasValue()); QVERIFY(Page.Value().end_); QVERIFY(Page.Value().partial_); QVERIFY(Page.Value().matches_.empty());
        Cursor = Factory->Search({{LocatorKind::Local, Dir.path().toStdString()}}, [](const auto&) { return true; });
        qputenv("HC_SEARCH_TEST_HELPER", "slow"); std::stop_source Stop; OperationContext Context; Context.stopToken_ = Stop.get_token();
        auto Pending = Cursor.Value()->Next(2, Context); QTest::qWait(100); Stop.request_stop();
        QVERIFY(Pending.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        QCOMPARE(Pending.get().Failure().category_, ErrorCategory::Cancelled);
        qunsetenv("HC_SEARCH_TEST_HELPER");
    }
    void externalProviders() {
        const auto Local = qEnvironmentVariable("HC_SEARCH_LIVE_SCOPE"), Smb = qEnvironmentVariable("HC_SEARCH_LIVE_SMB");
        if (Local.isEmpty() && Smb.isEmpty()) QSKIP("Opt-in real Everything/SMB environment validation");
        OperationContext Context; Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        if (!Local.isEmpty()) {
            auto Reader = MakeNativeReadProvider(LocatorKind::Local);
            auto Search = hc::search::MakeEverythingSearch(QCoreApplication::applicationDirPath() + "/hc-search-index.exe", Reader);
            auto Open = Search->Search({{LocatorKind::Local, Local.toStdString()}}, hc::search::Compile("ext:txt").Value()); QVERIFY(Open.HasValue());
            std::set<std::string> Names; bool End = false, Unicode = false;
            for (int I = 0; I < 20 && !End; ++I) {
                auto Page = Open.Value()->Next(64, Context).get(); QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
                QCOMPARE(Page.Value().freshness_, SearchFreshness::IndexUnverified); QVERIFY(!Page.Value().partial_);
                for (const auto& Entry : Page.Value().matches_) {
                    QVERIFY(Names.insert(Serialize(Entry.locator_)).second); QVERIFY(Reader->Stat(Entry.id_, Context).get().HasValue());
                    if (Entry.name_ == "한글.txt") Unicode = true;
                }
                End = Page.Value().end_;
            }
            QVERIFY(End); QCOMPARE(Names.size(), 301u); QVERIFY(Unicode); qInfo() << "Real Everything: 301 files, paged, unique, revision checked";
        }
        if (!Smb.isEmpty()) {
            auto Search = MakeEnumeratingSearch(MakeNativeReadProvider(LocatorKind::Smb));
            auto Open = Search->Search({{LocatorKind::Smb, Smb.toStdString()}, false, 0, 256}, [](const auto&) { return true; }); QVERIFY(Open.HasValue());
            auto Page = Open.Value()->Next(32, Context).get(); QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
            QVERIFY(Page.Value().matches_.size() <= 32); QCOMPARE(Page.Value().freshness_, SearchFreshness::Enumerated);
            qInfo() << "Real SMB read-only search:" << Page.Value().matches_.size() << "results";
        }
    }
};
int main(int Argc, char** Argv) {
    if (Argc == 4 && QByteArray(Argv[1]) == "--quick-find-stream" && qEnvironmentVariableIsSet("HC_EVERYTHING_TEST_INPUT"))
        return EverythingStreamFixture(Argc, Argv);
    if (Argc == 3 && QByteArray(Argv[1]) == "--folder-sizes" && qEnvironmentVariableIsSet("HC_FOLDER_SIZE_TEST_HELPER")) {
        QCoreApplication App(Argc, Argv);
        const auto Mode = qgetenv("HC_FOLDER_SIZE_TEST_HELPER"); if (Mode == "slow") QThread::msleep(5000);
        QFile Output; if (!Output.open(stdout, QIODevice::WriteOnly)) return 6;
        Output.write(Mode == "malformed" ? "{\"sizes\":[{\"name\":\"bad\",\"bytes\":\"-1\"}]}"
            : "{\"sizes\":[{\"name\":\"empty\",\"bytes\":\"0\"},{\"name\":\"large\",\"bytes\":\"9007199254740993\"}]}");
        return 0;
    }
    if (Argc == 4 && qEnvironmentVariableIsSet("HC_SEARCH_TEST_HELPER")) {
        QCoreApplication App(Argc, Argv);
        if (qEnvironmentVariable("HC_SEARCH_TEST_HELPER") == "slow") QThread::msleep(5000);
        QFile Fixture(QDir(App.arguments()[1]).filePath("index.json")); if (!Fixture.open(QIODevice::ReadOnly)) return 2;
        const auto All = QJsonDocument::fromJson(Fixture.readAll()).array(); QJsonArray Page;
        const int Offset = App.arguments()[2].toInt(), Limit = App.arguments()[3].toInt();
        for (int I = Offset; I < All.size() && I < Offset + Limit; ++I) Page.append(All[I]);
        QFile Output; if (!Output.open(stdout, QIODevice::WriteOnly)) return 3;
        Output.write(QJsonDocument(QJsonObject{{"paths", Page}, {"total", All.size()}}).toJson()); return 0;
    }
    QApplication App(Argc, Argv); SearchTests Tests; return QTest::qExec(&Tests, Argc, Argv);
}
#include "tstSearch.moc"
