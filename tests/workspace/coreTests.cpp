#include "UniqueLibs/workspace/layoutTree.hpp"
#include "UniqueLibs/workspace/ui/workspaceBooks.hpp"
#include "UniqueLibs/workspace/workspaceState.hpp"
#include "UniqueLibs/workspace/closedWorkspaces.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"
#include "UniqueLibs/workspace/workspaceMenu.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"
#include "UniqueLibs/workspace/draftStore.hpp"
#include <QSplitter>
#include <QtTest>
#include <numeric>
#include <random>

using namespace hc::workspace;
using Preset = PanelLayout::Preset;

class CoreTests : public QObject {
    Q_OBJECT
private slots:
    void windowsAndClosed() {
        auto S = DefaultSession();
        while (S.workspaces_.size() < 3) S.workspaces_.append(DefaultSession().workspaces_.first());
        const auto A = S.workspaces_[0].id_, B = S.workspaces_[1].id_, C = S.workspaces_[2].id_;
        const WindowPosition Place{{-1800, 150, 1000, 700}, {"ext", {-1920, 0, 1920, 1040}}};
        S.workspaces_[1].position_ = Place;
        S.workspaces_[1].window_ = "old";
        S.windows_ = {{"b", B, C, "detached", false, "a", Place}, {"a", A, B, "main", true}};
        auto Closed = DefaultSession().workspaces_.first();
        Closed.fixed_ = Closed.panels_;
        Closed.startup_ = Startup::Fixed;
        SetViewerSession(Closed.panels_[1].tabs_[0], "held");
        const auto Time = QDateTime::currentDateTimeUtc();
        RememberClosed(S, {Time, Closed, "closed", Place}, 10);
        auto Bytes = EncodeSession(S);
        const auto Loaded = DecodeSession(Bytes);
        QVERIFY(Loaded.writable_ && Loaded.error_.isEmpty() && Loaded.dropped_.isEmpty());
        QCOMPARE(Loaded.state_.windows_, S.windows_);
        QCOMPARE(Loaded.state_.geometry_, "main");
        QCOMPARE(Loaded.state_.workspaces_[1].position_, Place);
        QCOMPARE(Loaded.state_.closed_.size(), 1);
        QCOMPARE(Loaded.state_.closed_.first().closedAt_, Time);
        QCOMPARE(Loaded.state_.closed_.first().position_, Place);
        QCOMPARE(Loaded.state_.closed_.first().workspace_.fixed_.size(), 2);
        QVERIFY(ClosedIds(Loaded.state_).viewers_.contains("held"));
        QCOMPARE(EncodeSession(Loaded.state_), Bytes);
        S.windows_.removeLast();
        QCOMPARE(DecodeSession(EncodeSession(S)).state_.current_, B);
        QCOMPARE(DecodeSession(EncodeSession(S)).state_.previous_, C);
        QCOMPARE(DecodeSession(EncodeSession(S)).state_.geometry_, "detached");

        auto Root = hc::settings::JsonObject(Bytes);
        auto Windows = Root["windows"].toArray();
        auto First = Windows.first().toObject();
        First["first"] = true;
        auto Repeated = First;
        Repeated["id"] = "duplicate";
        auto Gone = Repeated;
        Gone["current"] = "unknown";
        auto SameId = First;
        SameId["current"] = C;
        Root["windows"] = QJsonArray{Gone, First, Repeated, SameId, Windows.last(), 3};
        auto List = Root["closed"].toArray();
        auto Invalid = List.first().toObject();
        Invalid["closedAt"] = "invalid";
        auto Broken = List.first().toObject();
        Broken["workspace"] = QJsonObject{};
        Root["closed"] = QJsonArray{Invalid, List.first(), Broken};
        auto Pages = Root["workspaces"].toArray();
        auto Page = Pages.at(1).toObject();
        Page["window"] = QJsonObject{{"geometry", "%%"}};
        Pages[1] = Page;
        Root["workspaces"] = Pages;
        const auto Read = [&] { return DecodeSession(QJsonDocument(Root).toJson()); };
        const auto Partial = Read();
        QCOMPARE(Partial.state_.workspaces_.size(), 3);
        QVERIFY(Partial.state_.workspaces_[1].window_.isEmpty());
        QCOMPARE(Partial.state_.windows_.size(), 2);
        QCOMPARE(Partial.state_.windows_[0].id_, "b");
        QVERIFY(Partial.state_.windows_[0].first_ && !Partial.state_.windows_[1].first_);
        QCOMPARE(Partial.state_.closed_.size(), 1);
        QCOMPARE(Partial.dropped_, (QStringList{"workspaces[].window", "windows", "closed"}));
        Root["closed"] = 123;
        for (const auto& Bad : QJsonArray{false, QJsonArray{}, QJsonArray{Gone}}) {
            Root["windows"] = Bad;
            const auto Fallback = Read();
            QCOMPARE(Fallback.state_.windows_.size(), 1);
            QCOMPARE(Fallback.state_.windows_.first().current_, A);
            QCOMPARE(Fallback.state_.windows_.first().geometry_, "main");
            QVERIFY(Fallback.state_.closed_.isEmpty());
            QCOMPARE(Fallback.state_.workspaces_.size(), 3);
            QCOMPARE(Fallback.dropped_, Partial.dropped_);
        }
    }
    void closedRetention() {
        auto S = DefaultSession();
        auto Page = DefaultSession().workspaces_.first();
        const auto Tab = Page.panels_[0].tabs_[0].id_;
        SetViewerSession(Page.panels_[0].tabs_[0], "old");
        const auto Removed = RememberClosed(S, {{}, Page}, 0);
        QVERIFY(Removed.tabs_.contains(Tab) && Removed.viewers_.contains("old") && S.closed_.isEmpty());
        for (int I = 0; I < 21; ++I) {
            auto W = I ? DefaultSession().workspaces_.first() : Page;
            W.name_ = QString::number(I);
            const auto Gone = RememberClosed(S, {{}, W}, 20);
            QCOMPARE(Gone.tabs_.contains(Tab), I == 20);
            QCOMPARE(Gone.viewers_.contains("old"), I == 20);
        }
        QCOMPARE(S.closed_.size(), 20);
        QCOMPARE(S.closed_.first().workspace_.name_, "20");
        QCOMPARE(S.closed_.last().workspace_.name_, "1");
        QCOMPARE(TrimClosed(S, 10).tabs_.size(), 20);
        QCOMPARE(TrimClosed(S, 5).tabs_.size(), 10);
        QCOMPARE(ClosedIds(S).tabs_.size(), 10);
        const auto Shared = S.closed_.last().workspace_.panels_[0].tabs_[0].id_;
        SetViewerSession(S.workspaces_[0].panels_[0].tabs_[0], "shared");
        SetViewerSession(S.closed_.last().workspace_.panels_[1].tabs_[0], "shared");
        RememberClosed(S, S.closed_.last(), 10);
        const auto Gone = TrimClosed(S, 5);
        QVERIFY(!Gone.tabs_.contains(Shared));
        const auto All = ClearClosed(S);
        QVERIFY(All.tabs_.contains(Shared) && !All.viewers_.contains("shared"));
        QVERIFY(S.closed_.isEmpty());
    }
    void reopenClosed() {
        auto S = DefaultSession();
        auto W = S.workspaces_.first();
        const Terminal Info{"server", "home", "pwsh"};
        auto& Shell = W.panels_[0].tabs_[0];
        Shell.view_["output"] = "secret";
        SetTerminal(Shell, Info);
        auto& Doc = W.panels_[1].tabs_[0];
        SetViewerSession(Doc, "keep");
        SetDetail(Doc, {{"panel", W.panels_[0].id_}, {"at", Shell.id_}});
        W.target_ = W.panels_[1].id_;
        W.fixed_ = W.panels_;
        RememberClosed(S, {{}, W, "closed"}, 10);
        QVERIFY(!ReopenClosed(S, -1) && !ReopenClosed(S, 1));
        const auto Opened = ReopenClosed(S, 0);
        QVERIFY(Opened && S.closed_.isEmpty());
        QCOMPARE(Opened->geometry_, "closed");
        QCOMPARE(S.workspaces_.size(), 2);
        const auto& Back = S.workspaces_.last();
        QVERIFY(Back.id_ != W.id_);
        QCOMPARE(Back.activePanel_, Back.panels_[0].id_);
        QCOMPARE(Back.target_, Back.panels_[1].id_);
        QVERIFY(Back.layout_.Contains(Back.activePanel_) && Back.layout_.Contains(Back.target_));
        const auto& NewShell = Back.panels_[0].tabs_[0];
        QCOMPARE(Back.fixed_[0].tabs_[0].id_, NewShell.id_);
        QVERIFY(NewShell.id_ != Shell.id_ && TerminalOf(NewShell) == Info);
        QVERIFY(!NewShell.view_.contains("output"));
        const auto& NewDoc = Back.panels_[1].tabs_[0];
        QCOMPARE(ViewerSessionOf(NewDoc), "keep");
        QCOMPARE(DetailOf(NewDoc)["panel"].toString(), Back.activePanel_);
        QCOMPARE(DetailOf(NewDoc)["at"].toString(), NewShell.id_);
        QCOMPARE(DecodeSession(EncodeSession(S)).state_.workspaces_.size(), 2);
        RememberClosed(S, {{}, W}, 5);
        while (S.workspaces_.size() < 32) S.workspaces_.append(DefaultSession().workspaces_.first());
        QVERIFY(!ReopenClosed(S, 0));
        QCOMPARE(S.closed_.size(), 1);
    }
    void windowPlacement() {
        const WorkArea Main{"main", {0, 0, 1600, 860}};
        // 왼쪽 모니터는 1920 물리 픽셀, 150 % 배율. 논리 화면 사이에 틈이 있다.
        const WorkArea Left{"left", {-1920, 0, 1280, 680}};
        const QRect Source(100, 120, 800, 500);
        const QVector<WorkArea> Areas{Main, Left};
        const auto First = PlaceWindow(Source, Areas);
        QCOMPARE(First.visible_.frame_, Source.translated(32, 32));
        const WindowPosition Saved{{-1890, 80, 810, 550}, Left};
        QCOMPARE(PlaceWindow(Source, Areas, Saved).visible_, Saved);
        const auto Drop = PlaceWindow(Source, Areas, Saved, QPoint(75, 65));
        QCOMPARE(Drop.visible_.frame_, QRect(75, 65, 810, 550));
        QVERIFY(!Drop.missing_);
        const auto Gap = PlaceWindow(Source, Areas, {}, QPoint(-500, 200));
        QVERIFY(Left.area_.contains(Gap.visible_.frame_));
        const WindowPosition Large{{100, 40, 1500, 800}, Main};
        const auto Unplug = PlaceWindow(Source, {Left}, Large);
        QCOMPARE(Unplug.visible_.frame_, Left.area_);
        QVERIFY(Unplug.missing_ && *Unplug.missing_ == Large);
        QCOMPARE(PlaceWindow(Source, Areas, *Unplug.missing_).visible_, Large);
        const WorkArea Moved{"left", {1920, 0, 1280, 680}};
        QCOMPARE(PlaceWindow(Source, {Moved}, Saved).visible_.frame_, QRect(1950, 80, 810, 550));
        QVERIFY(!PlaceWindow(Source, {}).visible_.frame_.isValid());
    }
    void bookWorkspaceRoundTrip()
    {
        using namespace hc::ui::workspace;
        auto S = DefaultSession();
        auto& Space = S.workspaces_[0];
        Space.name_ = "서적";
        Space.icon_ = "book";
        SizeBookPanels(Space.layout_);
        auto& Left = Space.panels_[0].tabs_;
        auto Files = Left[0];
        Files.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        Left[0].view_["system"] = BookSystem(true, true);
        Left.append(Files);
        Space.panels_[1].tabs_[0].view_["system"] = BookSystem(false, false);
        const auto Saved = EncodeSession(S);
        const auto Read = DecodeSession(Saved);
        QVERIFY(Read.error_.isEmpty());
        QCOMPARE(EncodeSession(Read.state_), Saved);
        const auto& Value = Read.state_.workspaces_.first();
        QCOMPARE(Value.layout_.Root().ratio_, (QList<double>{.57, .43}));
        QCOMPARE(Value.icon_, "book");
        QCOMPARE(Value.panels_[0].tabs_.size(), 2);
        const auto Shelf = Value.panels_[0].tabs_[0].view_["system"].toObject();
        QCOMPARE(Shelf["kind"].toString(), "books.shelf");
        QVERIFY(Shelf["resumeLast"].toBool());
        QVERIFY(!Value.panels_[0].tabs_[1].view_.contains("system"));
        QCOMPARE(Value.panels_[1].tabs_[0].view_["system"].toObject()["kind"].toString(), "books.info");
        Space.icon_ = "unknown-next-version";
        QCOMPARE(DecodeSession(EncodeSession(S)).state_.workspaces_.first().icon_, Space.icon_);
    }

    void partialCommonFields() {
        auto S = DefaultSession();
        S.workspaces_.append(DefaultSession().workspaces_.first());
        S.current_ = S.workspaces_.last().id_;
        S.previous_ = S.workspaces_.first().id_;
        S.geometry_ = "geometry";
        S.defaults_ = {{"columns", 3}};
        S.commandHistory_ = {"first", "second"};
        const auto Good = hc::settings::JsonObject(EncodeSession(S));
        const auto Read = [](const QJsonObject& Root) {
            return DecodeSession(QJsonDocument(Root).toJson(QJsonDocument::Compact));
        };
        const auto Check = [&](const QString& Field, const QJsonValue& Bad) {
            auto Root = Good;
            Root[Field] = Bad;
            const auto Loaded = Read(Root);
            QVERIFY(Loaded.writable_ && !Loaded.damaged_ && Loaded.error_.isEmpty() && Loaded.skipped_.isEmpty());
            QCOMPARE(Loaded.dropped_, QStringList{Field});
            auto Expected = S;
            if (Field == "current") Expected.current_ = S.workspaces_.first().id_;
            if (Field == "geometry") Expected.geometry_.clear();
            if (Field == "defaults") Expected.defaults_ = {};
            if (Field == "commandHistory") Expected.commandHistory_.clear();
            QCOMPARE(EncodeSession(Loaded.state_), EncodeSession(Expected));
        };
        Check("geometry", 5);
        Check("geometry", "***");
        Check("geometry", QString(262148, 'A'));
        Check("defaults", QJsonArray{});
        Check("commandHistory", "bad");
        Check("commandHistory", QJsonArray{"first", false, "last"});
        Check("commandHistory", QJsonArray{QString(32769, 'x')});
        QJsonArray Long;
        for (int I = 0; I < 101; ++I) Long.append("command");
        Check("commandHistory", Long);
        Check("current", "gone");
        Check("current", 1);
        auto Root = Good;
        Root.remove("current");
        const auto Missing = Read(Root);
        QCOMPARE(Missing.state_.current_, S.workspaces_.first().id_);
        QVERIFY(Missing.dropped_.isEmpty());
        Root["geometry"] = "@";
        Root["defaults"] = false;
        Root["commandHistory"] = Long;
        QTemporaryDir Dir;
        hc::settings::JsonStore Store(Dir.filePath("test.json"));
        auto Document = Store.Object();
        Document["workspace"] = Root;
        QVERIFY(Store.Replace(Document));
        auto Loaded = LoadSession(Store);
        QCOMPARE(Loaded.dropped_, (QStringList{"geometry", "defaults", "commandHistory"}));
        QVERIFY(Loaded.error_.isEmpty());
        QCOMPARE(Loaded.state_.workspaces_.size(), 2);
        QVERIFY(SaveSession(Store, Loaded, Loaded.state_));
        QVERIFY(Store.Reload());
        const auto Again = LoadSession(Store);
        QVERIFY(Again.dropped_.isEmpty() && Again.error_.isEmpty());
        QCOMPARE(Again.state_.workspaces_.last().id_, S.current_);
        QVERIFY(!QFile::exists(Dir.filePath("workspace.damaged.json")));
        S.commandHistory_.append(QString(32769, 'a'));
        QVERIFY(!SaveSession(Store, Loaded, S));
    }
    void draftLimits() {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath("drafts.dat");
        DraftStore Store(Path, 30);
        const auto Now = QDateTime::currentDateTimeUtc();
        constexpr int MiB = 1024 * 1024;
        // JSON의 열쇠와 날짜, 따옴표까지 포함한 정확한 항목 크기로 경계를 검사한다.
        const auto Sized = [&](int Tab, int Size) {
            Draft D{{"ws", QString::number(Tab), "tag"}, "title", {{"value", ""}}, Now};
            const QJsonObject Empty{{"workspace", D.key_.workspace_}, {"tab", D.key_.tab_}, {"kind", D.key_.kind_},
                                    {"title", D.title_}, {"touched", Now.toString(Qt::ISODateWithMs)}, {"body", D.body_}};
            D.body_["value"] = QString(Size - QJsonDocument(Empty).toJson(QJsonDocument::Compact).size(), 'a');
            return D;
        };
        const auto First = Sized(0, 512);
        const auto Other = Sized(1, 512);
        QVERIFY(Store.Put(First));
        QVERIFY(Store.Put(Other));
        QVERIFY(Store.Flush());
        QVERIFY(!Store.Put(Sized(0, MiB + 1)));
        QVERIFY(!Store.Get(First.key_));
        QVERIFY(Store.Put(Sized(1, MiB)));
        QVERIFY(Store.Flush());
        QCOMPARE(Store.Load(), DraftStore::State::Ready);
        QCOMPARE(Store.Count(), 1);
        QVERIFY(!Store.Get(First.key_));
        QVERIFY(Store.Get(Other.key_));
        for (int I = 2; I <= 15; ++I) QVERIFY(Store.Put(Sized(I, MiB)));
        QVERIFY(Store.Put(First));
        QVERIFY(Store.Flush());
        QCOMPARE(Store.Load(), DraftStore::State::Ready);
        QCOMPARE(Store.All().size(), 16);
        // 기존 열쇠를 바꿀 때는 옛 크기를 먼저 뺀다. 암호화 머리까지 넣어 넘는 경우도 걸러야 한다.
        QVERIFY(Store.Put(Sized(0, MiB - 4096)));
        QVERIFY(!Store.Put(Sized(0, MiB - 80)));
        QVERIFY(!Store.Get(First.key_));
        QVERIFY(Store.Put(First));
        QVERIFY(!Store.Put(Sized(0, MiB)));
        QVERIFY(!Store.Put(Sized(16, MiB)));
        QVERIFY(Store.Flush());
        QVERIFY(QFileInfo(Path).size() <= 16 * MiB);
        QCOMPARE(Store.Load(), DraftStore::State::Ready);
        QCOMPARE(Store.Count(), 15);
        QVERIFY(!Store.Get(First.key_));
        for (int I = 1; I <= 15; ++I) QVERIFY(Store.Get(Sized(I, 512).key_));
    }
    void repositorySettings() {
        QTemporaryDir Dir;
        hc::settings::Repository Store(Dir.path());
        const auto General = hc::settings::Section::General;
        auto Values = Store.Read(General).toObject();
        QCOMPARE(Values["workspaces"].toObject(), hc::defaults::Workspaces());
        Settings Custom;
        Custom.startup_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        Custom.draftDays_ = 90;
        Custom.newWindow_ = Custom.bringHere_ = true;
        Custom.restoreWindows_ = Custom.rememberPosition_ = false;
        Custom.closedLimit_ = 20;
        Custom.sleepMinutes_ = 120;
        WriteSettings(Values, Custom);
        QVERIFY(Store.Put(General, Values));
        QVERIFY(Store.Reload());
        QCOMPARE(ReadSettings(Store.Read(General).toObject()), Custom);
        auto Bad = Values["workspaces"].toObject();
        Bad["draftDays"] = 11;
        Bad["sleepMinutes"] = 27;
        Values["workspaces"] = Bad;
        QVERIFY(!Store.Put(General, Values));
        QVERIFY(Store.Reload());
        QCOMPARE(ReadSettings(Store.Read(General).toObject()), Custom);
    }
    void malformedSession() {
        auto S = DefaultSession();
        auto& W = S.workspaces_.first();
        const auto Good = W.panels_;
        while (W.panels_.size() <= PanelLayout::MaxPanels) W.panels_.append(DefaultSession().workspaces_.first().panels_.first());
        QVERIFY(DecodeSession(EncodeSession(S)).damaged_);
        W.panels_ = Good;
        W.panels_[1].id_ = W.panels_[0].id_;
        QVERIFY(DecodeSession(EncodeSession(S)).damaged_);
        W.panels_ = Good;
        W.startup_ = Startup::Fixed;
        QVERIFY(DecodeSession(EncodeSession(S)).damaged_);
        W.startup_ = Startup::Last;
        auto& T = W.panels_[0].tabs_[0];
        SetViewerSession(T, QString(129, 'i'));
        QVERIFY(DecodeSession(EncodeSession(S)).damaged_);
        SetViewerSession(T, {});
        SetTerminal(T, {"server", "C:/", QString(257, 'p')});
        QVERIFY(DecodeSession(EncodeSession(S)).damaged_);
        SetTerminal(T, {"server", "C:/", "shell"});
        auto Bytes = EncodeSession(S);
        Bytes.replace("\"profile\":\"shell\"", "\"profile\":[]");
        QVERIFY(DecodeSession(Bytes).damaged_);
        QVERIFY(!DecodeSession(R"({"version":"future"})").writable_);
    }
    void commandKeys() {
        using namespace hc::ui;
        const auto CtrlShift = Qt::ControlModifier | Qt::ShiftModifier;
        const auto AllMods = CtrlShift | Qt::AltModifier;
        for (const auto& Preset : hc::defaults::ShortcutPresetIds()) {
            const QJsonObject General{{"shortcutPreset", Preset}};
            const auto Values = EffectiveShortcuts(General, {});
            const auto Host = WorkspaceHostKeys(Values);
            const QKeyCombination Detach(AllMods, Qt::Key_W);
            int Matches = 0;
            for (const auto& Cmd : hc::defaults::Commands()) Matches += Cmd.Default == Detach;
            QCOMPARE(Matches, 1);
            QCOMPARE(CommandId(Values.value(Detach)), "hc.workspace.detach");
            QVERIFY(Host.contains(QKeySequence(Detach)));
            for (const auto* Id : {"hc.workspace.newWindow", "hc.workspace.gather", "hc.workspace.reopenClosed"}) {
                QCOMPARE(FindCommand(Id).Cate, "워크스페이스");
                QVERIFY(CommandKeys(Values, Id).isEmpty());
            }
            const QString Symbols = "~!@#$%^&*(";
            for (int I = 0; I < Symbols.size(); ++I) {
                const auto Id = I ? QString("hc.workspace.go.%1").arg(I) : QString("hc.workspace.switcher");
                const auto Key = I ? Qt::Key(Qt::Key_0 + I) : Qt::Key_QuoteLeft;
                const auto Symbol = Qt::Key(Symbols[I].unicode());
                const auto Name = QString("Ctrl+Shift+") + (I ? QString::number(I) : QString("`"));
                const auto Sequence = QKeySequence::fromString(Name, QKeySequence::PortableText);
                QCOMPARE(Sequence.toString(QKeySequence::PortableText), Name);
                QCOMPARE(CommandKeys(Values, Id), QList<QKeySequence>{Sequence});
                QVERIFY(IsSystemViewGlobalCommand(Id));
                QCOMPARE(FindCommand(Id).Cate, "워크스페이스");
                int Bindings = 0;
                for (const auto& Cmd : hc::defaults::Commands()) Bindings += Cmd.Default == Sequence[0];
                QCOMPARE(Bindings, 1);
                for (const auto Code : {Key, Symbol}) {
                    const QKeyEvent Event(QEvent::KeyPress, Code, CtrlShift, I ? I + 1 : 0x29,
                                          I ? 0x30 + I : VK_OEM_3, 0, Symbols.mid(I, 1));
                    QCOMPARE(ShortcutCommand(Event, Values), Id);
                    QVERIFY(Host.contains(QKeySequence(Event.keyCombination())));
                    const auto Custom = EffectiveShortcuts(General, {{Name, "hc.file.copy"}});
                    QCOMPARE(ShortcutCommand(Event, Custom), "hc.file.copy");
                    QVERIFY(!WorkspaceHostKeys(Custom).contains(QKeySequence(Event.keyCombination())));
                    QVERIFY(ShortcutCommand(Event, EffectiveShortcuts(General, {{Name, QJsonValue::Null}})).isEmpty());
                }
            }
            const QHash<Qt::Key, QString> Targets{{Qt::Key_Left, "hc.panel.focusLeft"}, {Qt::Key_Right, "hc.panel.focusRight"},
                {Qt::Key_Up, "hc.panel.focusUp"}, {Qt::Key_Down, "hc.panel.focusDown"}, {Qt::Key_Slash, "hc.tab.sendTo"}};
            for (auto It = Targets.begin(); It != Targets.end(); ++It) {
                const QKeyCombination Key(AllMods, It.key());
                int Bindings = 0;
                for (const auto& Cmd : hc::defaults::Commands()) Bindings += Cmd.Default == Key;
                QCOMPARE(Bindings, 1);
                QCOMPARE(CommandId(Values.value(Key)), It.value());
                QVERIFY(Host.contains(QKeySequence(Key)));
                QCOMPARE(FindCommand(It.value()).Cate, It.key() == Qt::Key_Slash ? "탭" : "패널");
            }
            const QKeyEvent Slash(QEvent::KeyPress, Qt::Key_Question, AllMods, 0x35, VK_OEM_2, 0, "?");
            QCOMPARE(ShortcutCommand(Slash, Values), "hc.tab.sendTo");
            QVERIFY(Host.contains(QKeySequence(Slash.keyCombination())));
            QCOMPARE(ShortcutCommand(Slash, EffectiveShortcuts(General, {{"Ctrl+Alt+Shift+/", "hc.file.copy"}})), "hc.file.copy");
        }
    }
    void existingWorkspaceMenu() {
        QTemporaryDir Dir;
        hc::settings::Repository Store(Dir.path());
        const auto General = hc::settings::Section::General;
        auto Values = Store.Read(General).toObject();
        Values["menuMigrations"] = QJsonArray{"workspace-1"};
        QVERIFY(Store.Put(General, Values));
        const auto BuiltIn = hc::defaults::MenuBarDefaults();
        const auto Path = Dir.filePath("menu-bar.json");
        const QJsonObject Mine{{"id", "extra"}, {"label", "내 창(&W)"}, {"command", "hc.workspace.gather"}};
        const QJsonObject Group{{"id", "workspaces"}, {"label", "내 메뉴"}, {"items", QJsonArray{Mine}}};
        const QJsonObject Root{{"menus", QJsonArray{Group}}};
        const auto Before = QJsonDocument(Root).toJson();
        QVERIFY(hc::settings::WriteAtomically(Path, Before));
        MigrateMenu(Path, BuiltIn, Store);
        QFile File(Path);
        QVERIFY(File.open(QIODevice::ReadOnly));
        const auto Menu = QJsonDocument::fromJson(File.readAll()).object()["menus"].toArray().first().toObject();
        File.close();
        QCOMPARE(Menu["label"].toString(), "내 메뉴");
        const auto Items = Menu["items"].toArray();
        QCOMPARE(Items.size(), 4);
        QCOMPARE(Items.first().toObject(), Mine);
        QCOMPARE(Items[1].toObject()["label"].toString(), "새 창");
        QCOMPARE(Items[2].toObject()["command"].toString(), "hc.workspace.detach");
        QCOMPARE(Items[3].toObject()["command"].toString(), "hc.workspace.reopenClosed");
        QVERIFY(hc::settings::WriteAtomically(Path, Before));
        MigrateMenu(Path, BuiltIn, Store);
        QVERIFY(File.open(QIODevice::ReadOnly));
        QCOMPARE(File.readAll(), Before);
    }
    void menuMigration() {
        QTemporaryDir Dir;
        hc::settings::Repository Store(Dir.path());
        const auto BuiltIn = hc::defaults::MenuBarDefaults();
        auto Stock = QJsonDocument::fromJson(BuiltIn).object()["menus"].toArray();
        QVERIFY(!UpgradeMenu(Stock, BuiltIn));
        const auto Path = Dir.filePath("menu-bar.json");
        const QJsonObject Custom{{"id", "mine"}, {"label", "내 메뉴(&W)"}, {"command", "hc.file.copy"}};
        const QJsonObject View{{"id", "show"}, {"label", "보기"}, {"items", QJsonArray{Custom}}};
        const QJsonObject Tabs{{"id", "tabs"}, {"label", "탭"}, {"items", QJsonArray{}}};
        const QJsonObject Root{{"schemaVersion", 1}, {"menus", QJsonArray{View, Tabs}}};
        const auto Before = QJsonDocument(Root).toJson();
        QVERIFY(hc::settings::WriteAtomically(Path, Before));
        MigrateMenu(Path, BuiltIn, Store);
        QFile File(Path);
        QVERIFY(File.open(QIODevice::ReadOnly));
        const auto After = QJsonDocument::fromJson(File.readAll()).object()["menus"].toArray();
        File.close();
        const auto Items = After.first().toObject()["items"].toArray();
        QCOMPARE(Items.size(), 3);
        QCOMPARE(Items[0].toObject()["id"].toString(), "workspaces");
        QCOMPARE(Items[0].toObject()["label"].toString(), "워크스페이스");
        QCOMPARE(Items[1].toObject()["id"].toString(), "panel-layout");
        QCOMPARE(Items[2].toObject(), Custom);
        QCOMPARE(After.last().toObject()["items"].toArray().first().toObject()["command"].toString(), "hc.tab.sendTo");
        QVERIFY(Store.Reload());
        QVERIFY(Store.Read(hc::settings::Section::General).toObject()["menuMigrations"].toArray().contains("workspace-1"));
        QVERIFY(hc::settings::WriteAtomically(Path, Before));
        MigrateMenu(Path, BuiltIn, Store);
        QVERIFY(File.open(QIODevice::ReadOnly));
        QCOMPARE(File.readAll(), Before);
    }
    // 버리겠다는 답은 그때의 값에만 듣는다. 캐럿만 옮긴 것은 같은 값이고, 고른 파일이나 글이 다르면 다른 값이다.
    void draftFingerprint() {
        Draft Item;
        Item.body_ = {{"text", "abc"}, {"cursor", 1}, {"selection", QJsonArray{"a.txt"}},
            {"input", QJsonObject{{"fields", QJsonObject{{"title", QJsonObject{{"text", "song"}, {"cursor", 2}}}}}}}};
        const auto First = Item.Fingerprint();
        QVERIFY(!First.isEmpty());
        auto Moved = Item;
        Moved.body_["cursor"] = 3;
        Moved.body_["carets"] = QJsonArray{1, 2};
        Moved.body_["input"] = QJsonObject{{"fields", QJsonObject{{"title", QJsonObject{{"text", "song"}, {"cursor", 4}}}}}};
        QCOMPARE(Moved.Fingerprint(), First);
        auto Typed = Item;
        Typed.body_["text"] = "abcd";
        QVERIFY(Typed.Fingerprint() != First);
        auto Field = Item;
        Field.body_["input"] = QJsonObject{{"fields", QJsonObject{{"title", QJsonObject{{"text", "songs"}, {"cursor", 2}}}}}};
        QVERIFY(Field.Fingerprint() != First);
        auto Other = Item;
        Other.body_["selection"] = QJsonArray{"b.txt"};
        QVERIFY(Other.Fingerprint() != First);
    }

    void draftStorage() {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath("recovery/workspace-drafts.dat");
        const auto Now = QDateTime::currentDateTimeUtc();
        const QString Secret = QStringLiteral("초안\"토큰\\ABC\n1357913579");
        const Draft D{{"work", "tab", "registry"}, "title", {{"draft", Secret}}, Now.addDays(-31)};
        DraftStore Store(Path, 30);
        QCOMPARE(Store.Load(), DraftStore::State::Missing);
        QVERIFY(Store.Put(D));
        QVERIFY(Store.Put(D));
        QCOMPARE(Store.Count(), 1);
        // DPAPI를 사용할 수 없는 시험 계정에서도 평문 파일을 만들지 않는다.
        if (qEnvironmentVariableIsSet("HC_TEST_NO_DPAPI")) {
            QVERIFY(!Store.Flush());
            QCOMPARE(Store.Status(), DraftStore::State::EncryptFailed);
            QVERIFY(!QFile::exists(Path));
            return;
        }
        QVERIFY(Store.Flush());
        QFile File(Path);
        QVERIFY(File.open(QIODevice::ReadOnly));
        auto Bytes = File.readAll();
        File.close();
        QVERIFY(!Bytes.contains(Secret.toUtf8()));
        QVERIFY(!Bytes.contains(QByteArray(reinterpret_cast<const char*>(Secret.utf16()), Secret.size() * 2)));
        QVERIFY(!Bytes.contains(QJsonValue(Secret).toJson(QJsonValue::JsonFormat::Compact)));
        QVERIFY(!Bytes.contains("1357913579"));
        DraftStore Read(Path, 30);
        QCOMPARE(Read.Load(), DraftStore::State::Ready);
        QVERIFY(Read.Get(D.key_));
        QCOMPARE(Read.Get(D.key_)->body_, D.body_);
        QVERIFY(Read.Expire(Now, {"tab"}).isEmpty());
        Read.MoveTab("tab", "target");
        QCOMPARE(Read.Count("target"), 1);
        const auto Expired = Read.Expire(Now, {});
        QCOMPARE(Expired.size(), 1);
        QVERIFY(Expired.first().body_.isEmpty());
        QVERIFY(Read.Put(D));
        Read.Touch(D.key_);
        QVERIFY(Read.Expire(Now, {}).isEmpty());
        Read.RemoveWorkspace("work");
        QCOMPARE(Read.Count(), 0);
        QCOMPARE(Read.Load(), DraftStore::State::Ready);
        Bytes[18] ^= 1;
        QVERIFY(File.open(QIODevice::WriteOnly));
        QCOMPARE(File.write(Bytes), Bytes.size());
        File.close();
        QCOMPARE(Read.Load(), DraftStore::State::Damaged);
        QVERIFY(!Read.Put(D));
        QVERIFY(!Read.Flush());
        Read.Clear();
        QVERIFY(Read.Flush());
        QVERIFY(!File.exists());
        Read.SetDays(0);
        QVERIFY(!Read.Put(D));
        QCOMPARE(Read.Count(), 0);
        QVERIFY(Read.Flush());
        QVERIFY(!File.exists());
        Read.SetDays(-1);
        QVERIFY(Read.Put(D));
        QVERIFY(Read.Expire(Now.addYears(30), {}).isEmpty());
        Read.RemoveTab("tab");
        QCOMPARE(Read.Count(), 0);
        DraftStore Invalid(Dir.path(), 7);
        QVERIFY(Invalid.Put(D));
        QVERIFY(!Invalid.Flush());
        QCOMPARE(Invalid.Status(), DraftStore::State::WriteFailed);
    }
    void windowSettings() {
        const Settings Base;
        QVERIFY(!Base.newWindow_ && !Base.bringHere_ && Base.restoreWindows_ && Base.rememberPosition_);
        QCOMPARE(Base.closedLimit_, 10);
        QJsonObject General{{"workspaces", QJsonObject{{"future", 42}, {"newWindow", 1}, {"bringHere", "true"},
            {"restoreWindows", 0}, {"rememberPosition", "false"}, {"closedLimit", 3}}}};
        QCOMPARE(ReadSettings(General), Base);
        for (int Count : {0, 5, 10, 20, 7}) {
            auto Custom = Base;
            Custom.newWindow_ = Custom.bringHere_ = true;
            Custom.restoreWindows_ = Custom.rememberPosition_ = false;
            Custom.closedLimit_ = Count;
            WriteSettings(General, Custom);
            if (Count == 7) Custom.closedLimit_ = 10;
            QCOMPARE(ReadSettings(General), Custom);
            QCOMPARE(General["workspaces"].toObject()["future"].toInt(), 42);
        }
    }
    void settings() {
        QJsonObject General;
        QCOMPARE(ReadSettings(General), Settings{});
        const Settings Custom{"expanded", false, QUuid::createUuid().toString(QUuid::WithoutBraces), "newTab", 10, -1};
        WriteSettings(General, Custom);
        QCOMPARE(ReadSettings(General), Custom);
        General["workspaces"] = QJsonObject{{"menu", 5}, {"lastTab", "other"}, {"pictures", 0},
                                             {"startup", "bad"}, {"sleepMinutes", 12}, {"draftDays", 15}};
        QCOMPARE(ReadSettings(General), Settings{});
        General["workspaces"] = QJsonObject{{"version", 2}, {"future", true}};
        const auto Original = General;
        WriteSettings(General, Custom);
        QCOMPARE(General, Original);
    }
    void legacy_data() {
        QTest::addColumn<int>("Version");
        QTest::newRow("v1") << 1;
        QTest::newRow("v2") << 2;
    }
    void legacy() {
        QFETCH(int, Version);
        QTemporaryDir Dir;
        hc::settings::JsonStore Store(Dir.filePath("HyperCommander.json"));
        QSplitter Splitter;
        Splitter.addWidget(new QWidget);
        Splitter.addWidget(new QWidget);
        Splitter.resize(1004, 300);
        Splitter.setSizes({300, 700});
        State Old;
        Old.geometry_ = QByteArray("geometry\0test", 13);
        Old.layout_ = Splitter.saveState();
        Old.activePane_ = 1;
        Old.solo_ = {{"active", true}, {"side", 1}, {"detailWidth", 490}};
        Old.commandHistory_ = {"dir", "echo hello"};
        Old.defaults_ = {{"columns", QJsonObject{{"name", 330}}}};
        TabState Tab;
        Tab.id_ = "one";
        Tab.location_ = {hc::storage::LocatorKind::Local, "C:\\data"};
        Tab.focus_ = "focus";
        Tab.provider_ = "registry";
        Tab.nativeRoot_ = "root";
        Tab.name_ = "레지스트리";
        Tab.selection_ = {"a", "b"};
        Tab.color_ = 3;
        Tab.lock_ = {TabLockKind::Closed, Tab.location_, "provider", "native", "item"};
        Tab.view_ = {{"system", QJsonObject{{"kind", "registry"}, {"expanded", QJsonArray{"HKCU"}},
                                            {"selected", "HKCU\\Software"}, {"sort", 2}}}};
        Tab.history_ = {Tab.location_};
        Tab.historyIndex_ = 0;
        Tab.historyConnections_ = {{"1", QJsonObject{{"provider", "p"}, {"nativeRoot", "r"}}}};
        Old.left_.tabs_.append(Tab);
        Tab.id_ = "second";
        Tab.lock_.kind_ = TabLockKind::Open;
        Tab.location_.root_ = "C:\\data\\child";
        Old.left_.tabs_.append(Tab);
        Old.left_.active_ = 1;
        Tab.id_ = "right";
        Old.right_.tabs_.append(Tab);
        if (Version == 2) {
            using hc::storage::LocatorKind;
            const auto Server = QStringLiteral("sftp://46f0d417-e930-46b8-badd-fd26cd0bb3b2/");
            const auto Root = hc::remote::panel::ParsePath(Server + "srv");
            const auto Remote = hc::remote::panel::ParsePath(Server + "srv/logs");
            const auto Nested = hc::remote::panel::ParsePath(Server + "srv/a%21.zip!/b.zip!/%FA/dir");
            QVERIFY(Root && Remote && Nested);
            TabState Sftp;
            Sftp.id_ = "sftp";
            Sftp.location_ = *Remote;
            Sftp.name_ = "서버 로그";
            Sftp.color_ = MaxTabColor;
            Sftp.lock_ = {TabLockKind::Open, *Root, {}, {}, "logs"};
            Sftp.history_ = {*Root, *Remote, *Nested};
            Sftp.historyIndex_ = 1;
            Old.left_.tabs_.append(Sftp);
            TabState Archive;
            Archive.id_ = "remote-archive";
            Archive.location_ = *Nested;
            Old.left_.tabs_.append(Archive);
            Archive.id_ = "archive";
            Archive.location_ = {LocatorKind::Archive, "C:\\data\\outer.zip", {{"zip", "inner.zip"}, {"zip", "docs"}}};
            Archive.provider_ = "zip";
            Archive.lock_ = {TabLockKind::Closed, Archive.location_, Archive.provider_, {}, "notes.txt"};
            Old.right_.tabs_.append(Archive);
            TabState Plugin;
            Plugin.id_ = "plugin";
            Plugin.location_ = {LocatorKind::Plugin, "wfx://files/folder"};
            Plugin.provider_ = "C:\\plugins\\files.wfx";
            Plugin.nativeRoot_ = "\\\\files\\folder";
            Old.right_.tabs_.append(Plugin);
            TabState Smb;
            Smb.id_ = "smb";
            Smb.location_ = {LocatorKind::Smb, "\\\\server\\share\\folder"};
            Old.right_.tabs_.append(Smb);
            Old.right_.active_ = 2;
        }
        auto Root = hc::settings::JsonObject(Encode(Old));
        Root["version"] = Version;
        if (Version == 1) {
            for (auto Key : {"left", "right"}) {
                auto Side = Root[Key].toObject();
                QJsonArray Tabs;
                for (const auto& Item : Side["tabs"].toArray()) {
                    auto Entry = Item.toObject();
                    Entry.remove("id");
                    Entry["path"] = Entry.take("location").toObject()["root"];
                    Tabs.append(Entry);
                }
                Side["tabs"] = Tabs;
                Root[Key] = Side;
            }
        }
        auto Config = Store.Object();
        Config["workspace"] = Root;
        QVERIFY(Store.Replace(Config));
        auto Loaded = LoadSession(Store);
        QVERIFY(Loaded.migrated_ && Loaded.writable_);
        QFile Original(Dir.filePath("workspace.v2.json"));
        QVERIFY(Original.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(Original.readAll()).object(), Root);
        Original.close();
        const auto Before = Loaded.state_;
        QVERIFY(Loaded.skipped_.isEmpty());
        QCOMPARE(Before.workspaces_.size(), 1);
        QCOMPARE(Before.workspaces_.first().panels_.size(), 2);
        QVERIFY(SaveSession(Store, Loaded, Before));
        QVERIFY(Store.Reload());
        const auto Saved = LoadSession(Store);
        QVERIFY(Saved.writable_ && !Saved.migrated_ && !Saved.damaged_);
        QVERIFY(Saved.skipped_.isEmpty() && Saved.dropped_.isEmpty());
        QVERIFY(!Load(Store).writable_);
        QCOMPARE(Saved.state_.geometry_, Old.geometry_);
        QCOMPARE(Saved.state_.defaults_, Old.defaults_);
        QCOMPARE(Saved.state_.commandHistory_, Old.commandHistory_);
        const auto& W = Saved.state_.workspaces_.first();
        QCOMPARE(W.name_, "파일 관리");
        QCOMPARE(W.icon_, "folder");
        QCOMPARE(W.solo_, Old.solo_);
        QCOMPARE(W.panels_[0].columnKey_, "cmpLeftPanel");
        QCOMPARE(W.panels_[1].columnKey_, "cmpRightPanel");
        QCOMPARE(W.activePanel_, W.panels_[1].id_);
        QCOMPARE(W.layout_.Root().ratio_[0], .3);
        QCOMPARE(W.panels_[0].active_, 1);
        for (int I = 0; I < 2; ++I) {
            const auto& Tabs = W.panels_[I].tabs_;
            const auto& Input = I ? Old.right_.tabs_ : Old.left_.tabs_;
            const auto& Migrated = Before.workspaces_[0].panels_[I];
            QCOMPARE(Migrated.active_, I ? Old.right_.active_ : Old.left_.active_);
            QCOMPARE(W.panels_[I].active_, Migrated.active_);
            QCOMPARE(Migrated.tabs_.size(), Input.size());
            QCOMPARE(Tabs.size(), Input.size());
            for (int J = 0; J < Tabs.size(); ++J) {
                auto Expected = Input[J];
                if (Version == 1) Expected.id_ = Before.workspaces_[0].panels_[I].tabs_[J].id_;
                QCOMPARE(EncodeTab(Migrated.tabs_[J]), EncodeTab(Expected));
                QVERIFY(Tabs[J].location_ == Expected.location_);
                QVERIFY(Tabs[J].lock_.location_ == Expected.lock_.location_);
                QCOMPARE(EncodeTab(Tabs[J]), EncodeTab(Expected));
            }
        }
        Root["layout"] = "%%%";
        Config["workspace"] = Root;
        QVERIFY(Store.Replace(Config));
        const auto Fallback = LoadSession(Store);
        QVERIFY(Fallback.migrated_);
        QCOMPARE(Fallback.state_.workspaces_.first().layout_.Root().ratio_.first(), .5);
        // 자리를 바꿨거나 나눴다가 닫은 창은 두 패널의 열 설정 키를 단독 모드 칸에 적어 두었다.
        for (const auto& Keys : {QJsonArray{"panel-1", "cmpLeftPanel"}, QJsonArray{"cmpRightPanel", "cmpRightPanel"}}) {
            auto Solo = Root["solo"].toObject();
            Solo["columnKeys"] = Keys;
            Root["solo"] = Solo;
            Config["workspace"] = Root;
            QVERIFY(Store.Replace(Config));
            const auto Named = LoadSession(Store).state_.workspaces_.first();
            const bool Both = Keys[0] != Keys[1];
            QCOMPARE(Named.panels_[0].columnKey_, Both ? "panel-1" : "cmpLeftPanel");
            QCOMPARE(Named.panels_[1].columnKey_, Both ? "cmpLeftPanel" : "cmpRightPanel");
            QCOMPARE(Named.solo_, Old.solo_);
        }
        QVERIFY(Original.open(QIODevice::ReadOnly));
        QVERIFY(QJsonDocument::fromJson(Original.readAll()).object() != Root);
    }
    void sessionTabs() {
        auto S = DefaultSession();
        auto& W = S.workspaces_.first();
        W.target_ = W.panels_[1].id_;
        W.startup_ = Startup::Fixed;
        W.fixed_ = W.panels_;
        const Terminal Info{"connection", "C:\\data", "pwsh"};
        auto& Shell = W.panels_[0].tabs_.first();
        Shell.name_ = "서버";
        Shell.view_ = {{"password", "SECRET"}, {"command", "SECRET"}, {"output", "SECRET"}};
        SetTerminal(Shell, Info);
        auto& Doc = W.panels_[1].tabs_.first();
        SetViewerSession(Doc, "viewer-id");
        SetDetail(Doc, {{"active", 2}});
        S.workspaces_.append(DefaultSession().workspaces_.first());
        S.previous_ = S.workspaces_.last().id_;
        const auto Bytes = EncodeSession(S);
        QVERIFY(!Bytes.contains("SECRET"));
        const auto Loaded = DecodeSession(Bytes);
        QCOMPARE(Loaded.state_.workspaces_.size(), 2);
        QCOMPARE(Loaded.state_.previous_, S.previous_);
        const auto& First = Loaded.state_.workspaces_.first();
        QCOMPARE(First.startup_, Startup::Fixed);
        QCOMPARE(First.fixed_.size(), 2);
        QVERIFY(!TerminalOf(First.fixed_[0].tabs_.first()));
        QVERIFY(TerminalOf(First.panels_[0].tabs_.first()) == Info);
        QCOMPARE(First.panels_[0].tabs_.first().name_, "서버");
        QCOMPARE(ViewerSessionOf(First.panels_[1].tabs_.first()), "viewer-id");
        QCOMPARE(DetailOf(First.panels_[1].tabs_.first())["active"].toInt(), 2);
        QCOMPARE(EncodeSession(Loaded.state_), Bytes);
    }
    void recovery() {
        QTemporaryDir Dir;
        hc::settings::JsonStore Store(Dir.filePath("HyperCommander.json"));
        auto Root = hc::settings::JsonObject(EncodeSession(DefaultSession()));
        const QJsonObject Bad{{"id", "broken"}, {"preserve", true}};
        const auto Good = Root["workspaces"].toArray().first().toObject();
        Root["workspaces"] = QJsonArray{Bad, Good, Good};
        auto Config = Store.Object();
        Config["workspace"] = Root;
        QVERIFY(Store.Replace(Config));
        auto Loaded = LoadSession(Store);
        QCOMPARE(Loaded.skipped_, (QJsonArray{Bad, Good}));
        QCOMPARE(Loaded.state_.workspaces_.size(), 1);
        QVERIFY(SaveSession(Store, Loaded, Loaded.state_));
        QVERIFY(Store.Reload());
        QCOMPARE(LoadSession(Store).skipped_, (QJsonArray{Bad, Good}));
        Root["workspaces"] = QJsonArray{Bad};
        Config["workspace"] = Root;
        QVERIFY(Store.Replace(Config));
        Loaded = LoadSession(Store);
        QVERIFY(Loaded.damaged_ && Loaded.writable_);
        QFile File(Dir.filePath("workspace.damaged.json"));
        QVERIFY(File.open(QIODevice::ReadOnly));
        QCOMPARE(hc::settings::JsonObject(File.readAll()), Root);
        QVERIFY(SaveSession(Store, Loaded, Loaded.state_));
        QCOMPARE(Loaded.state_.workspaces_.first().name_, "파일 관리");
        Root["workspaces"] = QJsonArray{};
        Config["workspace"] = Root;
        QVERIFY(Store.Replace(Config));
        Loaded = LoadSession(Store);
        QVERIFY(Loaded.damaged_ && Loaded.writable_);
        QCOMPARE(QDir(Dir.path()).entryList({"workspace.damaged*.json"}, QDir::Files).size(), 2);
        Root["version"] = 4;
        Config["workspace"] = Root;
        QVERIFY(Store.Replace(Config));
        Loaded = LoadSession(Store);
        QVERIFY(!SaveSession(Store, Loaded, DefaultSession()));
        QCOMPARE(Store.Object()["workspace"].toObject(), Root);
        QVERIFY(QDir().mkdir(Dir.filePath("workspace.v2.json")));
        const auto S = DefaultSession();
        State Old;
        Old.left_.tabs_ = S.workspaces_[0].panels_[0].tabs_;
        Old.right_.tabs_ = S.workspaces_[0].panels_[1].tabs_;
        Config["workspace"] = hc::settings::JsonObject(Encode(Old));
        QVERIFY(Store.Replace(Config));
        Loaded = LoadSession(Store);
        QCOMPARE(Loaded.error_, "workspace-backup-failed");
        QVERIFY(!SaveSession(Store, Loaded, S));
        QCOMPARE(Store.Object(), Config);
    }
    void limitsAndConflicts() {
        QTemporaryDir Dir;
        hc::settings::JsonStore Store(Dir.filePath("test.json"));
        auto Loaded = LoadSession(Store);
        auto Stale = Loaded;
        auto S = DefaultSession();
        QVERIFY(SaveSession(Store, Loaded, S));
        QVERIFY(!SaveSession(Store, Stale, DefaultSession()));
        QCOMPARE(Stale.error_, "workspace-changed-in-another-window");
        hc::settings::JsonStore Other(Store.FileName());
        auto Second = LoadSession(Other);
        { QLockFile Lock(Store.FileName() + ".lock");
          QVERIFY(Lock.tryLock());
          QVERIFY(!SaveSession(Store, Loaded, DefaultSession())); }
        QVERIFY(SaveSession(Store, Loaded, DefaultSession()));
        QVERIFY(!SaveSession(Other, Second, DefaultSession()));
        QCOMPARE(Second.error_, "workspace-changed-in-another-window");
        S.workspaces_.first().panels_[1].tabs_[0].id_ = S.workspaces_.first().panels_[0].tabs_[0].id_;
        QVERIFY(!SaveSession(Store, Loaded, S));
        S = DefaultSession();
        auto& Tabs = S.workspaces_.first().panels_.first().tabs_;
        while (Tabs.size() < 64) Tabs.append(DefaultSession().workspaces_.first().panels_[0].tabs_[0]);
        QVERIFY(SaveSession(Store, Loaded, S));
        Tabs.append(DefaultSession().workspaces_.first().panels_[0].tabs_[0]);
        QVERIFY(!SaveSession(Store, Loaded, S));
        S = DefaultSession();
        while (S.workspaces_.size() < 32) S.workspaces_.append(DefaultSession().workspaces_.first());
        QVERIFY(SaveSession(Store, Loaded, S));
        S.workspaces_.append(DefaultSession().workspaces_.first());
        QVERIFY(!SaveSession(Store, Loaded, S));
        S = DefaultSession();
        S.defaults_["large"] = QString(4 * 1024 * 1024, 'x');
        QVERIFY(!SaveSession(Store, Loaded, S));
        S = DefaultSession();
        SetDetail(S.workspaces_[0].panels_[0].tabs_[0], {{"large", QString(256 * 1024, 'x')}});
        QVERIFY(!SaveSession(Store, Loaded, S));
    }
    void presets() {
        const QStringList Ids{"a", "b", "c", "d"};
        for (int I = 0; I <= int(Preset::Four); ++I) {
            const auto Kind = Preset(I);
            const auto List = Ids.mid(0, PanelLayout::PresetCount(Kind));
            const auto Layout = PanelLayout::Make(Kind, List);
            QCOMPARE(Layout.Ids(), List);
            QVERIFY(Layout.Matches() == Kind);
            QVERIFY(PanelLayout::Decode(Layout.Encode(), List) == Layout);
        }
        auto Layout = PanelLayout::Make(Preset::OneAndTwo, Ids.mid(0, 3));
        const QRect Area(21, 13, 1800, 900);
        QCOMPARE(Layout.PlaceName("b"), "오른쪽 위 패널");
        QCOMPARE(Layout.Neighbor("a", Edge::Right, Area, {"c"}), "c");
        QCOMPARE(Layout.LongestBorder("b", Area), "c");
        QVERIFY(Layout.Neighbor("a", Edge::Left, Area).isEmpty());
        QVERIFY(!Layout.Split("a", Edge::Top, "c"));
        QVERIFY(!PanelLayout::Decode(Layout.Encode(), {"a", "b", "b"}));
        QVERIFY(Layout.Remove("b"));
        QVERIFY(Layout.Matches() == Preset::SideBySide);
        QVERIFY(Layout.Remove("a"));
        QVERIFY(!Layout.Remove("c"));
        QVERIFY(Layout.PlaceName("c") == "패널");
    }
    void handles() {
        auto Layout = PanelLayout::Make(Preset::SideBySide, {"a", "b"});
        QVERIFY(Layout.Split("b", Edge::Right, "c"));
        const QRect Area(100, 200, 1608, 900);
        const auto Min = [](const QString&) { return QSize(384, 240); };
        auto Placed = Layout.Arrange(Area, 4, Min);
        const auto First = Placed.handles_.first();
        QVERIFY(Layout.MoveHandle(First, 3000, Area, 4, Min));
        Placed = Layout.Arrange(Area, 4, Min);
        QCOMPARE(Placed.panels_["a"].width(), 816);
        QCOMPARE(Placed.panels_["b"].width(), 384);
        QCOMPARE(Placed.panels_["c"].width(), 400);
        QVERIFY(Layout.EqualizeHandle(First));
        QCOMPARE(Layout.Arrange(Area, 4, Min).panels_["a"].width(), 600);
        Layout.Equalize();
        QCOMPARE(Layout.MinimumSize(4, Min), QSize(1160, 240));
        QVERIFY(!Layout.Arrange({0, 0, 1159, 240}, 4, Min).fits_);
        QVERIFY(!Layout.EqualizeHandle({{9}, 0}));
    }
    void constrainedBranches() {
        auto Layout = PanelLayout::Make(Preset::NarrowWide, {"a", "b"});
        QVERIFY(Layout.Split("b", Edge::Bottom, "c"));
        QVERIFY(Layout.Split("c", Edge::Left, "d"));
        const auto Min = [](const QString& Id) {
            return Id == "a" ? QSize(520, 260) : QSize(400, 260);
        };
        const QRect Box(50, 20, 1400, 820);
        const auto Placed = Layout.Arrange(Box, 4, Min);
        QVERIFY(Placed.fits_);
        QCOMPARE(Placed.panels_["a"].width(), 520);
        QCOMPARE(Placed.panels_["b"].width(), 876);
        QCOMPARE(Placed.panels_["d"].width(), 436);
        QCOMPARE(Placed.panels_["c"].width(), 436);
        const auto Horizontal = Placed.handles_.last();
        QCOMPARE(Horizontal.path_, (QVector<int>{1, 1}));
        QVERIFY(Layout.MoveHandle(Horizontal, 9999, Box, 4, Min));
        QCOMPARE(Layout.Arrange(Box, 4, Min).panels_["c"].width(), 400);
        QVERIFY(Layout.Remove("b"));
        QCOMPARE(Layout.Root().children_.size(), 3);
        QCOMPARE(Layout.Ids(), (QStringList{"a", "d", "c"}));
        auto Object = Layout.Encode();
        Object["ratio"] = QJsonArray{1, 2, 3};
        const auto Normal = PanelLayout::Decode(Object, Layout.Ids());
        QVERIFY(Normal);
        QCOMPARE(Normal->Root().ratio_.last(), .5);
        Object["ratio"] = QJsonArray{1, 0, 3};
        QVERIFY(!PanelLayout::Decode(Object, Layout.Ids()));
        Object["ratio"] = QJsonArray{1, 3};
        QVERIFY(!PanelLayout::Decode(Object, Layout.Ids()));
    }
    void randomLayout() {
        std::mt19937 Random(59496);
        auto Layout = PanelLayout::Make(Preset::One, {"1"});
        const auto Min = [](const QString& Id) { return QSize(384 + Id.toInt() % 113, 240 + Id.toInt() % 67); };
        const auto Check = [](auto&& Self, const LayoutNode& N) -> bool {
            if (N.IsLeaf()) return N.children_.isEmpty();
            if (N.ratio_.size() != N.children_.size() || N.ratio_.size() < 2 ||
                !qFuzzyCompare(std::accumulate(N.ratio_.begin(), N.ratio_.end(), 0.), 1.)) return false;
            for (int J = 0; J < N.children_.size(); ++J) {
                const auto& Child = N.children_[J];
                if (N.ratio_[J] <= 0 || (!Child.IsLeaf() && N.orientation_ == Child.orientation_) || !Self(Self, Child)) return false;
            }
            return true;
        };
        for (int I = 2; I < 10002; ++I) {
            const auto Ids = Layout.Ids();
            const auto Pick = [&] { return Ids[Random() % Ids.size()]; };
            switch (Random() % 3) {
            case 0: QCOMPARE(Layout.Split(Pick(), Edge(Random() % 4), QString::number(I)), Ids.size() < 6); break;
            case 1: QCOMPARE(Layout.Remove(Pick()), Ids.size() > 1); break;
            case 2: QVERIFY(Layout.Exchange(Pick(), Pick())); break;
            }
            const int Gap = int(Random() % 10) + 1;
            const QRect Area(QPoint(7, 23), Layout.MinimumSize(Gap, Min) + QSize(Random() % 1000, Random() % 501));
            auto Placed = Layout.Arrange(Area, Gap, Min);
            if (!Placed.handles_.isEmpty()) {
                const auto H = Placed.handles_[Random() % Placed.handles_.size()];
                QVERIFY(Layout.MoveHandle(H, Random() % 2000, Area, Gap, Min));
                Placed = Layout.Arrange(Area, Gap, Min);
            }
            QVERIFY(Check(Check, Layout.Root()));
            QVERIFY(PanelLayout::Decode(Layout.Encode(), Layout.Ids()) == Layout);
            QVERIFY(Placed.fits_);
            QCOMPARE(Placed.panels_.size(), Layout.Count());
            QCOMPARE(Placed.handles_.size(), Layout.Count() - 1);
            QSet<QString> Names;
            auto Rects = Placed.panels_.values();
            for (const auto& H : Placed.handles_) Rects.append(H.area_);
            for (const auto& Id : Layout.Ids()) {
                Names.insert(Layout.PlaceName(Id));
                const auto Size = Placed.panels_[Id].size();
                QCOMPARE(Size.expandedTo(Min(Id)), Size);
            }
            QCOMPARE(Names.size(), Layout.Count());
            int Total = 0;
            while (!Rects.isEmpty()) {
                const auto Box = Rects.takeLast();
                QVERIFY(Area.contains(Box));
                for (const auto& Other : Rects) QVERIFY(!Box.intersects(Other));
                Total += Box.width() * Box.height();
            }
            QCOMPARE(Total, Area.width() * Area.height());
        }
    }
};

QTEST_MAIN(CoreTests)
#include "coreTests.moc"
