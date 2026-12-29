#include "UniqueLibs/workspace/workspaceState.hpp"
#include "UniqueLibs/tabs/tabGroups.hpp"
#include <QDataStream>
#include <QTemporaryDir>
#include <QtTest>

using namespace hc::workspace;

class MigrationTests : public QObject {
    Q_OBJECT
    static QByteArray bytes(const QString& Path) {
        QFile File(Path);
        return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{};
    }
    static void compareSaved(const Session& Value, const QJsonObject& Source) {
        QCOMPARE(Value.workspaces_.size(), 1);
        const auto& Page = Value.workspaces_.first();
        QCOMPARE(Value.current_, Page.id_);
        QCOMPARE(Value.geometry_.toBase64(), Source["geometry"].toString().toLatin1());
        QCOMPARE(Value.defaults_, Source["defaults"].toObject());
        QCOMPARE(QJsonArray::fromStringList(Value.commandHistory_), Source["commandHistory"].toArray());
        QCOMPARE(Page.solo_, Source["solo"].toObject());
        QCOMPARE(Page.panels_.size(), 2);
        QCOMPARE(Page.activePanel_, Page.panels_[Source["activePane"].toInt()].id_);
        QDataStream Stream(QByteArray::fromBase64(Source["layout"].toString().toLatin1()));
        qint32 Magic, Version, Count, Left, Right;
        Stream >> Magic >> Version >> Count >> Left >> Right;
        QCOMPARE(Stream.status(), QDataStream::Ok);
        QCOMPARE(Magic, 255);
        QCOMPARE(Count, 2);
        QVERIFY(Left > 0 && Right > 0);
        QCOMPARE(Page.layout_.Root().ratio_.size(), 2);
        QCOMPARE(Page.layout_.Root().ratio_[0], double(Left) / (Left + Right));
        for (int I = 0; I < 2; ++I) {
            const auto& Panel = Page.panels_[I];
            QCOMPARE(Panel.columnKey_, I == 0 ? "cmpLeftPanel" : "cmpRightPanel");
            const auto Old = Source[I == 0 ? "left" : "right"].toObject();
            QCOMPARE(Panel.active_, Old["active"].toInt());
            const auto Tabs = Old["tabs"].toArray();
            QCOMPARE(Panel.tabs_.size(), Tabs.size());
            for (int J = 0; J < Tabs.size(); ++J) {
                const auto& Tab = Panel.tabs_[J];
                const auto Saved = Tabs[J].toObject();
                QCOMPARE(Tab.id_, Saved["id"].toString());
                QCOMPARE(Tab.name_, Saved["name"].toString());
                QCOMPARE(Tab.color_, Saved["color"].toInt());
                QCOMPARE(EncodeLocation(Tab.location_), Saved["location"].toObject());
                const auto Encoded = EncodeTab(Tab);
                QCOMPARE(Encoded.value("lock"), Saved.value("lock"));
                QCOMPARE(Tab.view_, Saved["view"].toObject());
                // 변환기에 같은 누락이 생겨도 알아내도록 원본 JSON과 직접 비교한다.
                QCOMPARE(Encoded, Saved);
            }
        }
    }
private slots:
    void singleWindowBytes() {
        // 새 필드가 없던 형식 3의 고정 바이트. 새 인코더로 기대값을 만들지 않는다.
        const QByteArray Before =
            R"({"commandHistory":["dir"],"current":"w","defaults":{},"geometry":"AQI=","previous":"","version":3,)"
            R"("workspaces":[{"activePanel":"p","icon":"folder","id":"w","layout":{"panel":"p"},"name":"files",)"
            R"("panels":[{"active":0,"columnKey":"left","id":"p","name":"","tabs":[{"focus":"","history":[],)"
            R"("historyConnections":{},"historyIndex":-1,"id":"t","location":{"kind":0,"nesting":[],"root":"C:/data"},)"
            R"("nativeRoot":"","provider":"","selection":[],"view":{}}]}],"solo":{},"startup":"last","target":""}]})";
        const auto Loaded = DecodeSession(Before);
        QVERIFY(Loaded.error_.isEmpty() && Loaded.dropped_.isEmpty());
        QCOMPARE(Loaded.state_.windows_.size(), 1);
        QVERIFY(Loaded.state_.windows_.first().first_);
        QCOMPARE(EncodeSession(Loaded.state_), Before);
        auto Old = Loaded.state_;
        Old.geometry_ = "next";
        Old.workspaces_.append(DefaultSession().workspaces_.first());
        Old.current_ = Old.workspaces_.last().id_;
        const auto Edited = DecodeSession(EncodeSession(Old));
        QCOMPARE(Edited.state_.current_, Old.current_);
        QCOMPARE(Edited.state_.geometry_, Old.geometry_);
        Old = Loaded.state_;
        Old.windows_.clear();
        QCOMPARE(EncodeSession(Old), Before);
    }
    void previousReaderFields() {
        auto S = DefaultSession();
        S.workspaces_.append(DefaultSession().workspaces_.first());
        S.workspaces_.append(DefaultSession().workspaces_.first());
        const auto Main = S.workspaces_[1].id_, Last = S.workspaces_[2].id_;
        S.windows_ = {{"last", Last, Main, "other", false, "first"}, {"first", Main, Last, "main", true}};
        S.workspaces_[2].window_ = "detached";
        S.closed_.append(ClosedWorkspace{QDateTime::currentDateTimeUtc(), DefaultSession().workspaces_.first(), "closed"});
        const auto Bytes = EncodeSession(S);
        auto Root = QJsonDocument::fromJson(Bytes).object();
        QCOMPARE(Root["version"].toInt(), 3);
        QCOMPARE(Root["windows"].toArray().size(), 2);
        QCOMPARE(Root["closed"].toArray().size(), 1);
        QCOMPARE(Root["current"].toString(), Main);
        QCOMPARE(Root["previous"].toString(), Last);
        QCOMPARE(QByteArray::fromBase64(Root["geometry"].toString().toLatin1()), QByteArray("main"));
        // 모르는 항목으로 이름을 바꿔 읽으면 예전 해독기가 보는 필드들만 쓰인다.
        Root["unknownWindows"] = Root.take("windows");
        Root["unknownClosed"] = Root.take("closed");
        auto Array = Root["workspaces"].toArray();
        auto Detached = Array.last().toObject();
        QVERIFY(Detached.contains("window"));
        Detached["unknownWindow"] = Detached.take("window");
        Array[Array.size() - 1] = Detached;
        QVERIFY(!Array.last().toObject().contains("window"));
        Root["workspaces"] = Array;
        const auto Legacy = DecodeSession(QJsonDocument(Root).toJson());
        QVERIFY(Legacy.error_.isEmpty() && Legacy.dropped_.isEmpty() && Legacy.skipped_.isEmpty());
        QCOMPARE(Legacy.state_.windows_.size(), 1);
        QVERIFY(Legacy.state_.closed_.isEmpty());
        S.current_ = Main;
        S.previous_ = Last;
        S.geometry_ = "main";
        S.windows_.clear();
        S.closed_.clear();
        S.workspaces_[2].window_.clear();
        QCOMPARE(EncodeSession(Legacy.state_), EncodeSession(S));
    }
    void legacyProfile() {
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const auto Path = Dir.filePath("HyperCommander.json");
        QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/legacy-v2.json"), Path));
        const auto Profile = QJsonDocument::fromJson(bytes(Path)).object();
        const auto Source = Profile["workspace"].toObject();
        QCOMPARE(Source["version"].toInt(), 2);
        QVERIFY(Source["solo"].toObject()["active"].toBool());
        const auto Left = Source["left"].toObject()["tabs"].toArray();
        const auto Right = Source["right"].toObject()["tabs"].toArray();
        QCOMPARE(Left.size(), 6);
        QCOMPARE(Right.size(), 7);
        QVERIFY(!Left[0].toObject()["view"].toObject()["columnOrderV2"].toArray().isEmpty());
        QCOMPARE(Left[1].toObject()["lock"].toObject()["kind"].toString(), "closed");
        QCOMPARE(Left[1].toObject()["color"].toInt(), 3);
        QCOMPARE(Right[1].toObject()["lock"].toObject()["kind"].toString(), "open");
        const auto Location = [&](int Index) { return Left[Index].toObject()["location"].toObject(); };
        QCOMPARE(Location(2)["nesting"].toArray().first().toObject()["entry"].toString(), "docs");
        QVERIFY(Location(3)["root"].toString().startsWith("sftp://"));
        QVERIFY(Location(4)["root"].toString().startsWith("::{645FF040"));
        QVERIFY(Location(5)["root"].toString().startsWith("git://"));
        const QStringList Tools{"tag", "registry", "environment", "processes", "services"};
        for (int I = 0; I < Tools.size(); ++I)
            QCOMPARE(Right[I + 2].toObject()["view"].toObject()["system"].toObject()["kind"].toString(), Tools[I]);

        hc::settings::JsonStore Store(Path, hc::defaults::StoreDefaults(), nullptr, hc::settings::JsonStore::Scope::Standalone,
                                      hc::settings::ProfilePartition(true, Dir.path(), {}));
        auto Loaded = LoadSession(Store);
        QVERIFY2(Loaded.writable_ && Loaded.migrated_ && !Loaded.damaged_, qPrintable(Loaded.error_));
        const auto First = Loaded.state_;
        compareSaved(First, Source);
        if (QTest::currentTestFailed()) return;
        const auto Backup = Dir.filePath("workspace.v2.json");
        QCOMPARE(QJsonDocument::fromJson(bytes(Backup)).object(), Source);
        QVERIFY2(SaveSession(Store, Loaded, First), qPrintable(Loaded.error_));
        QVERIFY(Store.Reload());
        const auto Again = LoadSession(Store);
        QVERIFY(Again.writable_ && !Again.migrated_ && !Again.damaged_);
        QVERIFY(Again.skipped_.isEmpty() && Again.dropped_.isEmpty());
        compareSaved(Again.state_, Source);
        QCOMPARE(QJsonDocument::fromJson(bytes(Backup)).object(), Source);
        const auto New = QJsonDocument::fromJson(bytes(Path)).object();
        QCOMPARE(New["workspace"].toObject()["version"].toInt(), 3);
        QCOMPARE(New["tabGroups"], Profile["tabGroups"]);
        const auto Groups = hc::tabs::ReadGroups(New["tabGroups"].toObject());
        QCOMPARE(Groups.size(), 1);
        QCOMPARE(Groups.first().name_, "모아 두기");
        QVERIFY(Groups.first().replace_);
        QCOMPARE(Groups.first().left_.size(), 1);
        QCOMPARE(Groups.first().right_.size(), 1);
        QCOMPARE(Groups.first().left_.first().id_, Left.first().toObject()["id"].toString());
        QCOMPARE(Groups.first().right_.first().id_, Right.first().toObject()["id"].toString());
    }
    void protectedInput_data() {
        QTest::addColumn<QString>("File");
        QTest::newRow("broken-json") << "broken.json";
        QTest::newRow("truncated") << "truncated.json";
        QTest::newRow("future-version") << "future-v4.json";
    }
    void protectedInput() {
        QFETCH(QString, File);
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const auto Path = Dir.filePath("HyperCommander.json");
        QVERIFY(QFile::copy(QFINDTESTDATA(QString("fixtures/") + File), Path));
        const auto Before = bytes(Path);
        QVERIFY(!Before.isEmpty());
        hc::settings::JsonStore Store(Path);
        auto Loaded = LoadSession(Store);
        QVERIFY(!Loaded.writable_);
        if (File == "future-v4.json") {
            QVERIFY(Store.Writable());
            QCOMPARE(Loaded.error_, "workspace-unsupported-version");
        } else QVERIFY(Loaded.error_.endsWith(": invalid-json"));
        QVERIFY(!SaveSession(Store, Loaded, DefaultSession()));
        QCOMPARE(bytes(Path), Before);
        QVERIFY(!QFileInfo::exists(Dir.filePath("workspace.v2.json")));
    }
};

QTEST_GUILESS_MAIN(MigrationTests)
#include "migrationTests.moc"
