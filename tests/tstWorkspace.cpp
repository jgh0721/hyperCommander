#include <QtTest>
#include <QTemporaryDir>
#include <algorithm>
#include <QJsonDocument>
#include <QJsonArray>
#include "UniqueLibs/qtWorkspaceState.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"
#include "UniqueLibs/qtDirectoryTracker.hpp"
#include "UniqueLibs/tabs/tabGroups.hpp"

using namespace hc::workspace;
class WorkspaceTests : public QObject {
    Q_OBJECT
private:
    State example() {
        State Value;
        TabState Left; Left.id_ = "left-1"; Left.location_ = {hc::storage::LocatorKind::Local, "C:\\data"};
        Left.selection_ = {"selection"}; Left.focus_ = "focused"; Left.view_ = {{"hidden", true}};
        Left.history_ = {{hc::storage::LocatorKind::Smb, "\\\\server\\share"}};
        Value.left_.tabs_.append(Left);
        auto Right = Left; Right.id_ = "right-1"; Right.location_ = {hc::storage::LocatorKind::Plugin, "\\\\plugin\\missing\\"};
        Right.provider_ = "removed-plugin"; Value.right_.tabs_.append(Right);
        Value.geometry_ = QByteArray("\0\1\2", 3); Value.layout_ = "layout";
        Value.defaults_ = {{"columns", QJsonObject{{"name", QJsonObject{{"value", 25}, {"unit", "percent"}}}}}};
        return Value;
    }
private slots:
    void tabGroups()
    {
        using hc::tabs::Group;
        hc::workspace::TabState Tab; Tab.id_ = "one"; Tab.location_ = {hc::storage::LocatorKind::Local, "C:\\Synthetic"}; Tab.name_ = QStringLiteral("초안"); Tab.color_ = 3;
        Tab.lock_ = {hc::workspace::TabLockKind::Open, {hc::storage::LocatorKind::Local, "C:\\Synthetic"}};
        const Group Value{QStringLiteral("월말 보고"), {Tab}, {Tab, Tab}, true};
        const auto Read = hc::tabs::ReadGroups({{"version", 1}, {"items", QJsonArray{hc::tabs::EncodeGroup(Value), QJsonObject{{"name", "empty"}}, QJsonObject{{"name", ""}, {"left", QJsonArray{}}}}}});
        QCOMPARE(Read.size(), 1); QCOMPARE(Read[0].name_, Value.name_); QVERIFY(Read[0].replace_);
        QCOMPARE(Read[0].left_.size(), 1); QCOMPARE(Read[0].right_.size(), 2);
        QCOMPARE(Read[0].left_[0].name_, Tab.name_); QCOMPARE(Read[0].left_[0].color_, 3); QCOMPARE(Read[0].left_[0].lock_.kind_, hc::workspace::TabLockKind::Open);
        QVERIFY(Read[0].left_[0].location_ == Tab.location_);
        QVERIFY(hc::tabs::ReadGroups({{"version", 2}, {"items", QJsonArray{hc::tabs::EncodeGroup(Value)}}}).isEmpty());
    }
    void remoteLocations()
    {
        namespace R = hc::remote::panel;
        const auto A = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto B = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto Root = "sftp://" + A + "/";
        const auto First = R::ParsePath(Root + "srv");
        const auto Other = R::ParsePath("sftp://" + B + "/srv");
        const auto Nested = R::ParsePath(Root + "srv/a%21.zip!/b.zip!/%FA/dir");
        QVERIFY(First && Other && Nested);
        QCOMPARE(PluginPath(*First), Root + "srv");
        QVERIFY(LocationKey(*First) != LocationKey(*Other));
        auto State = example();
        auto& Tab = State.left_.tabs_.first();
        Tab.location_ = *Nested;
        Tab.history_.clear();
        RecordNavigation(Tab, *First);
        RecordNavigation(Tab, *Other);
        RecordNavigation(Tab, *Nested);
        const auto Loaded = Decode(Encode(State));
        QVERIFY(Loaded.writable_);
        const auto& Saved = Loaded.state_.left_.tabs_.first();
        QVERIFY(Saved.location_ == *Nested && Saved.history_ == Tab.history_);
        auto At = RecoveryParentLocation(*Nested);
        QCOMPARE(R::Path(At), Root + "srv/a%21.zip!/b.zip!/%FA");
        At = RecoveryParentLocation(At);
        QCOMPARE(R::Path(At), Root + "srv/a%21.zip!/b.zip!/");
        At = RecoveryParentLocation(At);
        QCOMPARE(R::Path(At), Root + "srv/a%21.zip!/");
        QVERIFY(RecoveryParentLocation(At) == *First);
        QJsonObject Profile{{"type","sftp"},{"id",A},{"name","before"}};
        QCOMPARE(R::Label(*First, {{"items",QJsonArray{Profile}}}), QString("before › srv"));
        Profile["name"] = "after";
        QCOMPARE(R::Label(*First, {{"items",QJsonArray{Profile}}}, true), QString("after:/srv"));
        QCOMPARE(R::Label(*First, {}), Root + "srv");
        const QJsonObject Profiles{{"items", QJsonArray{Profile}}};
        QVERIFY(R::Aliases("after:/docs", Profiles).contains(A));
        for (auto Path : {"wfx:id:hash/C:/docs", "dopus:test/C:/docs", "shell:/docs", "not-found:/docs", "D:/docs"})
            QVERIFY(R::Aliases(Path, Profiles).isEmpty());
        auto Special = R::ParsePath(Root + "folder › part");
        QVERIFY(Special);
        QCOMPARE(R::LastSegment(*Special, Profiles), QString("folder › part"));
        auto Invalid = EncodeLocation(*First);
        Invalid["kind"] = int(hc::storage::LocatorKind::Local);
        QVERIFY(!DecodeLocation(Invalid));
        for (auto Path : {"a/%2e%2e", "a/%2F", "a!/%00", "a!/../b", "a//b"})
            QVERIFY(!R::ParsePath(Root + Path));
    }

    void recoveryParentLocations_data()
    {
        using hc::storage::LocatorKind;
        QTest::addColumn<int>("Kind"); QTest::addColumn<QString>("Path");
        QTest::addColumn<int>("ParentKind"); QTest::addColumn<QString>("Parent");
        const auto Drives = QStringLiteral("::{20D04FE0-3AEA-1069-A2D8-08002B30309D}");
        QTest::newRow("missing-child") << int(LocatorKind::Local) << "Z:\\gone\\child" << int(LocatorKind::Local) << "Z:\\gone";
        QTest::newRow("drive-parent") << int(LocatorKind::Local) << "Z:/gone/" << int(LocatorKind::Local) << "Z:\\";
        QTest::newRow("disconnected-root") << int(LocatorKind::Local) << "Z:\\" << int(LocatorKind::Shell) << Drives;
        QTest::newRow("extended-root") << int(LocatorKind::Local) << "\\\\?\\Z:\\" << int(LocatorKind::Shell) << Drives;
        QTest::newRow("unc-child") << int(LocatorKind::Smb) << "\\\\server\\share\\gone" << int(LocatorKind::Smb) << "\\\\server\\share";
        QTest::newRow("unc-share") << int(LocatorKind::Smb) << "\\\\server\\share\\" << int(LocatorKind::Smb) << "\\\\server";
        QTest::newRow("unc-server") << int(LocatorKind::Smb) << "\\\\server" << int(LocatorKind::Shell) << Drives;
        QTest::newRow("extended-unc") << int(LocatorKind::Smb) << "\\\\?\\UNC\\server\\share" << int(LocatorKind::Smb) << "\\\\server";
        QTest::newRow("missing-plugin") << int(LocatorKind::Plugin) << "\\\\plugin\\missing" << int(LocatorKind::Shell) << Drives;
        QTest::newRow("missing-archive") << int(LocatorKind::Archive) << "C:/gone/archive.zip" << int(LocatorKind::Local) << "C:\\gone";
    }
    void recoveryParentLocations()
    {
        QFETCH(int, Kind); QFETCH(QString, Path); QFETCH(int, ParentKind); QFETCH(QString, Parent);
        const auto Value = RecoveryParentLocation({hc::storage::LocatorKind(Kind), Path.toStdString()});
        QCOMPARE(int(Value.kind_), ParentKind); QCOMPARE(QString::fromStdString(Value.root_), Parent);
        QVERIFY(Value.nesting_.empty());
    }

    void navigationHistoryBranchesAndRoundTrips() {
        using namespace hc::storage;
        TabState Tab; Tab.id_ = "history";
        const Locator A{LocatorKind::Local, "C:/A"}, B{LocatorKind::Local, "C:/B"}, C{LocatorKind::Local, "C:/C"};
        RecordNavigation(Tab, A); RecordNavigation(Tab, B); RecordNavigation(Tab, C);
        QCOMPARE(Tab.historyIndex_, 2); QCOMPARE(Tab.history_.size(), 3);
        RecordNavigation(Tab, B, 1); QCOMPARE(Tab.historyIndex_, 1); QCOMPARE(Tab.history_.size(), 3);
        RecordNavigation(Tab, B); QCOMPARE(Tab.history_.size(), 3);
        RecordNavigation(Tab, A); QCOMPARE(Tab.historyIndex_, 2); QCOMPARE(Tab.history_.back(), A);
        Tab.location_ = A;
        auto Value = example(); Value.left_.tabs_ = {Tab}; Value.commandHistory_ = {"echo hello", "cd C:/A"};
        const auto Restored = Decode(Encode(Value)); QVERIFY(Restored.writable_);
        QCOMPARE(Restored.state_.left_.tabs_[0].historyIndex_, 2); QCOMPARE(Restored.state_.commandHistory_, Value.commandHistory_);
        for (int Index = 0; Index < 70; ++Index) RecordNavigation(Tab, {LocatorKind::Local, "C:/" + std::to_string(Index)});
        QCOMPARE(Tab.history_.size(), 64); QCOMPARE(Tab.historyIndex_, 63);
        auto Json = QJsonDocument::fromJson(Encode(Value)).object(); auto Pane = Json["left"].toObject();
        auto Tabs = Pane["tabs"].toArray(); auto Item = Tabs[0].toObject(); Item.remove("historyIndex"); Tabs[0] = Item; Pane["tabs"] = Tabs; Json["left"] = Pane;
        const auto Old = Decode(QJsonDocument(Json).toJson()); QVERIFY(Old.writable_); QCOMPARE(Old.state_.left_.tabs_[0].historyIndex_, 2);
        Item["historyIndex"] = 99; Tabs[0] = Item; Pane["tabs"] = Tabs; Json["left"] = Pane;
        QVERIFY(!Decode(QJsonDocument(Json).toJson()).writable_);
    }
    void revisionMetadataAndSearch() {
        using namespace hc::storage;
        EntrySnapshot Entry; Entry.name_ = "Report.txt"; Entry.size_ = 42;
        Entry.locator_ = {LocatorKind::Local, "C:/Report.txt"};
        Entry.id_ = {{"disk"}, "file-id", IdentityScope::Persistent, ResourceRevision{"v1"}};
        DirectoryIndex Index; Index.Publish({Entry}); const auto Generation = Index.Generation();
        QVERIFY(Index.Put(Entry, {{"author", "Kim"}}, Generation));
        QVERIFY(Index.Matches(Entry, "ext:txt author:kim")); QVERIFY(!Index.Matches(Entry, "ext:png"));
        Index.Publish({Entry}); QCOMPARE(Index.Metadata(Entry).value("author"), QString("Kim"));
        QVERIFY(Index.Put(Entry, {{"author", "Kim"}}, Generation));
        const auto Old = Entry;
        Entry.id_.revision_->token_ = "v2"; Index.Publish({Entry}); QVERIFY(Index.Metadata(Entry).isEmpty());
        QVERIFY(!Index.Put(Old, {{"author", "stale"}}, Generation));
        QVERIFY(!Index.Matches(Entry, "author:kim"));
        Entry.id_.revision_.reset(); Index.Publish({Entry}); QVERIFY(Index.Put(Entry, {{"author", "Lee"}}, Index.Generation()));
        const auto UnversionedGeneration = Index.Generation();
        Index.Publish({Entry}); QVERIFY(Index.Metadata(Entry).isEmpty());
        QVERIFY(!Index.Put(Entry, {{"author", "stale"}}, UnversionedGeneration));
        Index.Publish({}); QVERIFY(!Index.Put(Entry, {{"author", "gone"}}, Index.Generation()));
    }
    void indexKeepsRowsWithoutEntryCopies() {
        // 색인은 행마다 항목 사본 · 선택 키 문자열을 두지 않는다(해시 · 지문 · 행 번호만). 찾기 · 이어 붙이기 · 바꾸기 · 값 보존은 그대로다.
        using namespace hc::storage;
        static_assert(sizeof(DirectoryIndex::Record) <= 64, "an index record must stay a fixed-size fingerprint");
        const auto Make = [](const std::string& Path, const std::string& Revision) {
            EntrySnapshot Entry; Entry.name_ = Path.substr(Path.rfind('\\') + 1); Entry.size_ = 10;
            Entry.locator_ = {LocatorKind::Local, Path};
            Entry.id_ = {{"local"}, "native:" + Path, IdentityScope::NavigationSession, ResourceRevision{Revision}};
            return Entry;
        };
        const auto A = Make("C:\\Dir\\a.txt", "1"), B = Make("C:\\Dir\\b.txt", "1"), C = Make("C:\\Dir\\c.txt", "1");
        DirectoryIndex Index; Index.Publish({A, B});
        QCOMPARE(Index.Count(), 2); QCOMPARE(Index.Row(SelectionKey(A)), 0); QCOMPARE(Index.Row(SelectionKey(B)), 1);
        QCOMPARE(Index.Row(SelectionKey(C)), -1); QCOMPARE(Index.Row(QString()), -1);
        Index.Append({C}, 2); QCOMPARE(Index.Count(), 3); QCOMPARE(Index.Row(SelectionKey(C)), 2);
        QVERIFY(Index.Put(B, {{"author", "Kim"}}, Index.Generation()));
        const auto Search = Index.SearchMetadata(); QCOMPARE(Search.size(), 1);
        QCOMPARE(Search.firstKey(), QString::fromStdString(Serialize(B.id_))); QCOMPARE(Search.first().value("author"), QString("Kim"));
        // 같은 판으로 다시 열거하면 값이 남고, 바뀐 항목(Replace)은 값을 버리되 행은 그대로다.
        Index.Publish({A, B, C}); QCOMPARE(Index.Metadata(B).value("author"), QString("Kim"));
        auto Changed = B; Changed.size_ = 11; Index.Replace(Changed);
        QVERIFY(Index.Metadata(Changed).isEmpty()); QCOMPARE(Index.Row(SelectionKey(Changed)), 1);
        // 다른 위치 · 다른 ID로 같은 키를 찾으면 값을 내주지 않는다.
        auto Other = B; Other.id_.key_ = "native:other"; QVERIFY(!Index.Put(Other, {{"x", "y"}}, Index.Generation()));
        const auto Taken = Index.Take(); QCOMPARE(Taken.size(), 3); QCOMPARE(Index.Count(), 0); QCOMPARE(Index.Row(SelectionKey(A)), -1);
    }
    void pluginSelectionSurvivesHostRestart() {
        hc::storage::EntrySnapshot Entry;
        Entry.locator_ = {hc::storage::LocatorKind::Plugin, "wfx://session-a/folder/file"};
        const auto Key = SelectionKey(Entry); Entry.locator_.root_ = "wfx://session-b/folder/file";
        QCOMPARE(SelectionKey(Entry), Key);
        Entry.locator_.root_ = "wfx:session-a:\\folder\\file";
        QCOMPARE(SelectionKey(Entry), Key);
        Entry.locator_.root_ = "dopus:session-b:\\folder\\file";
        QCOMPARE(SelectionKey(Entry), Key);
        Entry.locator_.root_ = "wfx:session-a:\\..\\file";
        QVERIFY(PluginPath(Entry.locator_).isEmpty());
    }
    void roundTripAndInheritance() {
        const auto Value = example(); const auto Bytes = Encode(Value); const auto Restored = Decode(Bytes);
        QVERIFY(Restored.writable_); QCOMPARE(Encode(Restored.state_), Bytes);
        const auto Merged = MergeView(Value.defaults_, {{"columns", QJsonObject{{"name", QJsonObject{{"value", 40}}}}}});
        QCOMPARE(Merged["columns"].toObject()["name"].toObject()["unit"].toString(), QString("percent"));
        QCOMPARE(Merged["columns"].toObject()["name"].toObject()["value"].toInt(), 40);
    }
    void builtInProviderPathsFollowTheInstallLayout() {
        // Archive tabs saved before the layout change name <ROOT>/BuiltInPlugin/<Name>/<manifest>.
        auto Value = example(); auto& Tab = Value.right_.tabs_[0];
        Tab.provider_ = "D:/Utils/HyperCommander/BuiltInPlugin/SevenZip/sevenzip.json";
        Tab.historyConnections_ = {{"key", QJsonObject{{"provider", R"(D:\Utils\HyperCommander\BuiltInPlugin\IsoImage\isoimage.json)"}, {"nativeRoot", ""}}}};
        const auto Restored = Decode(Encode(Value)); QVERIFY(Restored.writable_);
        const auto& Migrated = Restored.state_.right_.tabs_[0];
        QCOMPARE(Migrated.provider_, QString("D:/Utils/HyperCommander/Third-Party/SevenZip/sevenzip.json"));
        QCOMPARE(Migrated.historyConnections_["key"].toObject()["provider"].toString(), QString("D:/Utils/HyperCommander/Addons/WCX/IsoImage/isoimage.json"));
        // User plugin paths and nested folders below a built-in name are left alone.
        Tab.provider_ = "C:/Plugins/BuiltInPlugin/SevenZip/sub/other.json";
        QCOMPARE(Decode(Encode(Value)).state_.right_.tabs_[0].provider_, Tab.provider_);
    }
    void legacyMigration() {
        const QJsonObject Pane{{"active", 0}, {"tabs", QJsonArray{QJsonObject{{"path", "C:\\legacy"}}}}};
        const auto Loaded = Decode(QJsonDocument(QJsonObject{{"version", 1}, {"id", "legacy"}, {"activePane", 0}, {"left", Pane}, {"right", Pane}}).toJson());
        QVERIFY(Loaded.writable_); QVERIFY(Loaded.state_.left_.tabs_[0].id_ != Loaded.state_.right_.tabs_[0].id_);
        QCOMPARE(QJsonDocument::fromJson(Encode(Loaded.state_)).object()["version"].toInt(), 2);
    }
    void corruptAndFutureStayUntouched() {
        QTemporaryDir Directory;
        const auto Path = Directory.filePath("workspace.json");
        for (const auto& Bytes : {QByteArray("broken"), QByteArray("{\"schemaVersion\":99}"), QByteArray(16 * 1024 * 1024 + 1, 'x')}) {
            { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write(Bytes), Bytes.size()); }
            hc::settings::JsonStore Settings(Path); auto Loaded = Load(Settings);
            QVERIFY(!Loaded.writable_); QVERIFY(!Save(Settings, Loaded, example()));
            QFile File(Path); QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), Bytes);
        }
        auto Object = QJsonDocument::fromJson(Encode(example())).object();
        Object["right"] = Object["left"]; QVERIFY(!Decode(QJsonDocument(Object).toJson()).writable_);
    }
    void lockedSaveCanBeRetried() {
        QTemporaryDir Directory; hc::settings::JsonStore Settings(Directory.filePath("workspace.json")); auto Previous = Load(Settings);
        { QLockFile Lock(Settings.FileName() + ".lock"); QVERIFY(Lock.tryLock()); QVERIFY(!Save(Settings, Previous, example())); }
        QVERIFY(Save(Settings, Previous, example()));
        hc::settings::JsonStore Restart(Settings.FileName()); QCOMPARE(Load(Restart).state_.id_, example().id_);
    }
    void concurrentSessionPreserved() {
        QTemporaryDir Directory; hc::settings::JsonStore Settings(Directory.filePath("workspace.json"));
        auto First = Load(Settings); auto Second = First; QVERIFY(Save(Settings, First, example()));
        QVERIFY(!Save(Settings, Second, example()));
        auto Value = example(); Value.id_ = "next"; QVERIFY(Save(Settings, First, Value));
        QCOMPARE(Load(Settings).state_.id_, QString("next"));
    }
    void sessionIdentityNotPersisted() {
        hc::storage::EntrySnapshot Entry; Entry.id_ = {{"provider"}, "session-1"}; Entry.locator_.root_ = "C:\\file";
        const auto Before = SelectionKey(Entry); Entry.id_.key_ = "session-2"; QCOMPARE(SelectionKey(Entry), Before);
        Entry.id_.scope_ = hc::storage::IdentityScope::Persistent;
        const auto Persistent = SelectionKey(Entry); Entry.locator_.root_ = "C:\\renamed"; QCOMPARE(SelectionKey(Entry), Persistent);
    }
    void watchCoalescingAndLostEventRescan() {
        QTemporaryDir Directory; QtDirectoryTracker Tracker; Tracker.SetIntervals(20, 10000);
        QSignalSpy Refresh(&Tracker, &QtDirectoryTracker::RefreshRequired);
        Tracker.SetLocation("directory", Directory.path());
        for (int I = 0; I < 20; ++I) Tracker.Invalidate();
        QTRY_COMPARE(Refresh.size(), 1);
        Tracker.SetLocation("other"); Tracker.Invalidate(); Tracker.SetLocation({});
        QTest::qWait(50); QCOMPARE(Refresh.size(), 1);
        hc::refresh::Settings Settings; Settings.fallbackEnabled = true; Tracker.Configure(Settings);
        Tracker.SetIntervals(10, 40); Tracker.SetLocation("unwatchable-provider");
        QTRY_VERIFY(Refresh.size() > 1);
        Tracker.SetLocation({});
    }
    void realDirectoryNotification() {
        QTemporaryDir Directory; QtDirectoryTracker Tracker; Tracker.SetIntervals(10, 10000);
        QSignalSpy Names(&Tracker, &QtDirectoryTracker::NamesChanged); Tracker.SetLocation("local", Directory.path());
        QFile File(Directory.filePath("new.txt")); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("new"); File.close();
        QTRY_VERIFY_WITH_TIMEOUT(!Names.isEmpty(), 3000);
        QVERIFY(Names.constFirst().constFirst().toStringList().contains("new.txt"));
    }
    void refreshFallbackAndSuspension() {
        QtDirectoryTracker Tracker; Tracker.SetIntervals(5, 30);
        QSignalSpy Refresh(&Tracker, &QtDirectoryTracker::RefreshRequired);
        Tracker.SetLocation("unsupported");
        QVERIFY(!Tracker.PollingActive()); QTest::qWait(100); QVERIFY(Refresh.isEmpty());
        hc::refresh::Settings Settings; Settings.fallbackEnabled = true; Tracker.Configure(Settings);
        Tracker.SetIntervals(5, 30); QVERIFY(Tracker.PollingActive());
        QTRY_VERIFY(Refresh.size() >= 2);
        Tracker.SetSuspended(true); const auto Count = Refresh.size();
        for (int I = 0; I < 10; ++I) Tracker.Invalidate();
        QTest::qWait(100); QCOMPARE(Refresh.size(), Count); QVERIFY(!Tracker.PollingActive());
        Tracker.SetBusy(true); Tracker.SetSuspended(false);
        QTest::qWait(80); QCOMPARE(Refresh.size(), Count);
        Tracker.SetBusy(false); QTRY_VERIFY(Refresh.size() > Count);
        Settings.fallbackEnabled = false; Tracker.Configure(Settings);
        Tracker.SetLocation({}); const auto Stopped = Refresh.size();
        QTest::qWait(80); QCOMPARE(Refresh.size(), Stopped);
    }
    void notificationFiltersAndExclusions() {
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        QFile File(Directory.filePath("existing.txt")); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("a"); File.close();
        QtDirectoryTracker Tracker; hc::refresh::Settings Settings;
        Settings.metadata = false; Settings.fallbackEnabled = true; Tracker.Configure(Settings);
        Tracker.SetIntervals(5, 30); Tracker.SetLocation("local", Directory.path());
        QVERIFY(Tracker.NotificationsAvailable()); QVERIFY(!Tracker.PollingActive());
        QSignalSpy Refresh(&Tracker, &QtDirectoryTracker::RefreshRequired);
        QSignalSpy Names(&Tracker, &QtDirectoryTracker::NamesChanged);
        const auto changed = [&](const QString& name) {
            return std::any_of(Names.cbegin(), Names.cend(), [&](const auto& signal) {
                return signal.constFirst().toStringList().contains(name);
            });
        };
        QVERIFY(File.open(QIODevice::Append)); File.write("more"); File.close();
        QTest::qWait(120); QVERIFY(Refresh.isEmpty()); QVERIFY(Names.isEmpty());
        QVERIFY(QFile::rename(File.fileName(), Directory.filePath("renamed.txt")));
        QTRY_VERIFY(changed("existing.txt") && changed("renamed.txt")); Names.clear();
        Settings.names = false; Settings.metadata = true; Tracker.Configure(Settings);
        QTRY_VERIFY(!Refresh.isEmpty()); Refresh.clear();
        QFile Renamed(Directory.filePath("renamed.txt")); QVERIFY(Renamed.open(QIODevice::Append)); Renamed.write("metadata"); Renamed.close();
        QTRY_VERIFY(changed("renamed.txt"));
        Tracker.SetLocation({}); Refresh.clear(); Names.clear();
        Settings.excludedDrives = "X:;Y:"; Tracker.Configure(Settings);
        Tracker.SetLocation("excluded", {}, "X:/folder");
        QVERIFY(!Tracker.PollingActive()); Tracker.Invalidate(); QTest::qWait(60); QVERIFY(Refresh.isEmpty()); QVERIFY(Names.isEmpty());
        QVERIFY(Settings.Excludes("x:/folder")); QVERIFY(!Settings.Excludes("Z:/folder"));
        Settings.excludedDrives = "\\\\server\\share";
        QVERIFY(Settings.Excludes("\\\\SERVER\\share\\child")); QVERIFY(!Settings.Excludes("\\\\server\\share-other"));
    }
};
QTEST_GUILESS_MAIN(WorkspaceTests)
#include "tstWorkspace.moc"
