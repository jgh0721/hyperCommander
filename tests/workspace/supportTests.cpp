#include "UniqueLibs/workspace/draftKeeper.hpp"
#include "UniqueLibs/workspace/sessionWriter.hpp"
#include "UniqueLibs/terminal/terminalState.hpp"
#include <QtTest>
#include <QLockFile>
#include <QtEndian>

using namespace hc::workspace;
namespace {
const DraftKey Reg{"one", "tab", "registry"}, Tag{"two", "tag-tab", "tag"};
Draft sample(const DraftKey& Key = Reg) {
    return {Key, "name", {{"value", "private-value"}}, {}};
}
Session largeSession() {
    auto S = DefaultSession();
    while (S.workspaces_.size() < 5) S.workspaces_.append(DefaultSession().workspaces_.first());
    for (auto& W : S.workspaces_) {
        for (auto& P : W.panels_) {
            P.tabs_.clear();
            for (int I = 0; I < 10; ++I) {
                TabState T;
                T.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
                T.location_ = {hc::storage::LocatorKind::Local, "C:\\data"};
                T.name_ = QString::number(I);
                T.selection_ = {"first.txt", "second.txt"};
                P.tabs_.append(T);
            }
        }
    }
    return S;
}
}

class SupportTests : public QObject {
    Q_OBJECT
private slots:
    void terminal() {
        const auto Id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QJsonObject Profile{{"password", "SECRET"}, {"terminal", QJsonObject{{"startCommand", "SECRET"}}}};
        for (const auto& Path : {"sftp://" + Id + "/srv/%FA/%21", "hc://" + Id + "/D%3A/data"}) {
            const auto At = hc::remote::panel::ParsePath(Path);
            QVERIFY2(At, qPrintable(Path));
            auto S = DefaultSession();
            auto& Tab = S.workspaces_.first().panels_.first().tabs_.first();
            Tab.name_ = "custom";
            Tab.view_ = {{"output", "SECRET"}, {"profile", Profile}};
            SetTerminal(Tab, hc::terminal::CaptureTerminal(*At, "server"));
            const auto Bytes = EncodeSession(S);
            QVERIFY(!Bytes.contains("SECRET"));
            const auto Loaded = DecodeSession(Bytes);
            const auto& Saved = Loaded.state_.workspaces_.first().panels_.first().tabs_.first();
            QCOMPARE(Saved.name_, "custom");
            auto Info = TerminalOf(Saved);
            QVERIFY(Info);
            QCOMPARE(Info->profile_, "server");
            QCOMPARE(Info->connection_, Id);
            QVERIFY(hc::terminal::RestoreFolder(*Info, Profile) == At);
            Info->connection_ = "other";
            QVERIFY(!hc::terminal::RestoreFolder(*Info, Profile));
        }
    }
    void writeSession() {
        QTemporaryDir Dir;
        hc::settings::JsonStore Store(Dir.filePath("test.json"));
        auto S = largeSession();
        int Reads = 0;
        SessionWriter Writer(Store.FileName(), LoadSession(Store), [&] { ++Reads; return S; });
        QSignalSpy Writes(&Writer, &SessionWriter::saved);
        QSignalSpy Failures(&Writer, &SessionWriter::failed);
        QElapsedTimer Elapsed;
        Elapsed.start();
        Writer.Changed();
        Writer.Changed(SessionWriter::Change::View);
        QCOMPARE(Reads, 0);
        QTRY_COMPARE_WITH_TIMEOUT(Writes.size(), 1, 1800);
        QVERIFY(Elapsed.elapsed() >= 390);
        qInfo() << "5 workspaces 100 tabs, worker us / bytes" << Writes.first();
        Writer.Changed();
        QVERIFY(Writer.FlushNow());
        QCOMPARE(Reads, 2);
        QCOMPARE(Writes.size(), 1);
        QVERIFY(Store.Reload());
        QCOMPARE(EncodeSession(LoadSession(Store).state_), EncodeSession(S));
        auto Other = LoadSession(Store);
        Other.state_.commandHistory_ = {"other"};
        QVERIFY(SaveSession(Store, Other, Other.state_));
        S.commandHistory_ = {"local"};
        Writer.Changed();
        QVERIFY(!Writer.FlushNow());
        QCOMPARE(Failures.last().first().toString(), "workspace-changed-in-another-window");
        QVERIFY(Store.Reload());
        QCOMPARE(LoadSession(Store).state_.commandHistory_, QStringList{"other"});
    }
    // Windows 가 끝날 때: 정한 시간까지만 기다리고, 그 뒤에 풀리면 다시 쓸 수 있다.
    void exitDeadline() {
        QTemporaryDir Dir;
        hc::settings::JsonStore Store(Dir.filePath("test.json"));
        auto S = largeSession();
        SessionWriter Writer(Store.FileName(), LoadSession(Store), [&] { return S; });
        const auto Drafts = Dir.filePath("drafts.dat");
        DraftKeeper Keeper(Drafts, 30);
        Keeper.Watch(Reg, [] { return std::optional(sample()); });
        QVERIFY(Keeper.FlushNow());
        QLockFile Session(Store.FileName() + ".lock"), Values(Drafts + ".lock");
        QVERIFY(Session.tryLock(0) && Values.tryLock(0));
        Writer.Changed();
        Keeper.Changed(Reg.tab_, Reg.kind_);
        QElapsedTimer Clock;
        Clock.start();
        QVERIFY(!Keeper.FlushNow(QDeadlineTimer(100)));
        QVERIFY(!Writer.FlushNow(QDeadlineTimer(100)));
        QVERIFY2(Clock.elapsed() < 260, qPrintable(QString::number(Clock.elapsed())));
        Session.unlock();
        Values.unlock();
        QVERIFY(Keeper.FlushNow(QDeadlineTimer(1500)));
        QVERIFY(Writer.FlushNow(QDeadlineTimer(1500)));
        QVERIFY(Store.Reload());
        QCOMPARE(EncodeSession(LoadSession(Store).state_), EncodeSession(S));
    }
    // 화면을 열지 않고 저장하지 않은 문서를 센다.
    void heldDocuments() {
        TabState Tab;
        QVERIFY(!HoldsDocument(Tab));
        SetDetail(Tab, {{"type", "document"}});
        QVERIFY(HoldsDocument(Tab));
        SetDetail(Tab, {{"type", "registry"}});
        QVERIFY(!HoldsDocument(Tab));
        Tab.provider_ = "hc.document";
        QVERIFY(!HoldsDocument(Tab));
        SetViewerSession(Tab, "kept");
        QVERIFY(HoldsDocument(Tab));
        Tab.view_["hc.document.dirty"] = false;
        QVERIFY(!HoldsDocument(Tab));
        Tab.view_["hc.document.dirty"] = true;
        SetViewerSession(Tab, {});
        QVERIFY(HoldsDocument(Tab));
    }
    // '정한 탭만' 여는 워크스페이스가 켤 때 쓸 값.
    void fixedTabs() {
        const auto At = [](const QString& Id, const QString& Folder) {
            TabState T;
            T.id_ = Id;
            T.location_ = {hc::storage::LocatorKind::Local, Folder.toStdString()};
            return T;
        };
        const auto Ids = [](const Panel& P) { QStringList R; for (const auto& T : P.tabs_) R.append(T.id_); return R; };
        auto S = DefaultSession();
        auto& W = S.workspaces_[0];
        auto& First = W.panels_[0];
        First.tabs_ = {At("a", "C:\\a"), At("b", "C:\\b")};
        First.active_ = 1;
        const auto Fresh = AtStartup(W);
        QCOMPARE(Ids(Fresh.panels_[0]), Ids(First));
        W.startup_ = Startup::Fixed;
        W.fixed_ = W.panels_;
        // 정한 뒤 패널을 더해 b 를 옮기고, a 에서는 레지스트리를 열어 값을 고쳤다. 원래 패널에는 새 탭도 있다.
        Panel Added = W.panels_[1];
        Added.id_ = "added";
        Added.columnKey_ = "panel-added";
        Added.tabs_ = {First.tabs_[1], At("c", "C:\\c")};
        Added.active_ = 1;
        W.layout_.Split(First.id_, Edge::Right, Added.id_);
        W.panels_.append(Added);
        auto& Now = W.panels_[0];
        Now.tabs_ = {At("a", "registry"), At("d", "C:\\d")};
        Now.tabs_[0].view_["system"] = QJsonObject{{"kind", "registry"}};
        SetDetail(Now.tabs_[0], {{"type", "registry"}, {"panel", "added"}, {"at", "c"}, {"edited", true}});
        auto Next = AtStartup(W);
        QCOMPARE(Ids(Next.panels_[0]), (QStringList{"a", "b"}));
        QCOMPARE(Ids(Next.panels_[2]), QStringList{"c"});
        QCOMPARE(Next.panels_[2].active_, 0);
        QCOMPARE(Next.panels_[0].tabs_[0].view_["system"].toObject()["kind"].toString(), "registry");
        QCOMPARE(DetailOf(Next.panels_[0].tabs_[0])["at"].toString(), "c");
        // 같은 id 가 없어 그대로 저장되고 다시 읽힌다.
        const auto Valid = [&](const Workspace& Value) {
            auto Copy = S;
            Copy.workspaces_[0] = Value;
            const auto Read = DecodeSession(EncodeSession(Copy));
            return Read.writable_ && !Read.damaged_ && Read.skipped_.isEmpty() && Read.dropped_.isEmpty() && Read.state_.workspaces_.size() == 1;
        };
        QVERIFY(Valid(Next));
        auto Twice = W;
        Twice.panels_[0].tabs_ = W.fixed_[0].tabs_;
        QVERIFY(!Valid(Twice));   // 중복을 없애지 않으면 이렇게 거부된다
        // 고치지 않았으면 정한 폴더로 돌아가고, 도구의 상세는 버린다.
        SetDetail(Now.tabs_[0], {{"type", "registry"}, {"at", "c"}, {"edited", false}});
        W.panels_[2].tabs_ = {First.tabs_[0]};
        W.panels_[2].tabs_[0] = W.fixed_[0].tabs_[1];
        W.panels_[2].active_ = 0;
        Next = AtStartup(W);
        QVERIFY(!Next.panels_[0].tabs_[0].view_.contains("system") && DetailOf(Next.panels_[0].tabs_[0]).isEmpty());
        // 옮긴 탭뿐이던 패널은 같은 폴더를 새 탭으로 연다.
        QCOMPARE(Next.panels_[2].tabs_.size(), 1);
        QVERIFY(Next.panels_[2].tabs_[0].id_ != "b");
        QCOMPARE(Next.panels_[2].tabs_[0].location_, W.fixed_[0].tabs_[1].location_);
        QVERIFY(Valid(Next));
        QCOMPARE(EncodeSession({{}, {}, {AtStartup(Next)}}), EncodeSession({{}, {}, {Next}}));
        // 옮긴 것이 문서 · 터미널 · 도구뿐이면 하나 더 만들지 않고 홈 폴더를 연다. 폴더 탭도 있으면 그것만 새로 연다.
        const auto Home = QDir::toNativeSeparators(QDir::homePath()).toStdString();
        for (const int Kind : {0, 1, 2, 3}) {
            auto Only = At("only", "C:\\a\\note.txt");
            if (Kind == 1) SetTerminal(Only, {"pc", "/", "PC"});
            else if (Kind == 2) Only.view_["system"] = QJsonObject{{"kind", "services"}};
            else {
                Only.provider_ = "hc.document";
                SetViewerSession(Only, "kept");
                Only.view_["hc.document.dirty"] = true;
            }
            auto Moved = W;
            Moved.fixed_[0].tabs_ = {Only};
            if (Kind == 3) Moved.fixed_[0].tabs_.append(At("folder", "C:\\b"));
            Moved.fixed_[0].active_ = 0;
            Moved.panels_[2].tabs_ = Moved.fixed_[0].tabs_;
            const auto Opened = AtStartup(Moved);
            QVERIFY(Valid(Opened));
            QCOMPARE(Ids(Opened.panels_[0]), Ids(Moved.fixed_[0]));
            QCOMPARE(ViewerSessionOf(Opened.panels_[0].tabs_[0]), Kind == 0 || Kind == 3 ? "kept" : "");
            const auto& Filled = Opened.panels_[2];
            QCOMPARE(Filled.tabs_.size(), 1);
            QCOMPARE(Filled.tabs_[0].location_.root_, Kind == 3 ? std::string("C:\\b") : Home);
            QVERIFY(!Ids(Moved.fixed_[0]).contains(Filled.tabs_[0].id_));
            QVERIFY(Filled.tabs_[0].provider_.isEmpty() && Filled.tabs_[0].view_.isEmpty() && !HoldsDocument(Filled.tabs_[0]));
        }
        // 고치던 문서 탭은 정하지 않았어도 남고, 저장한 문서 탭은 남지 않는다.
        for (const bool Dirty : {true, false}) {
            auto Paper = At(Dirty ? "paper" : "clean", "C:\\a\\note.txt");
            Paper.provider_ = "hc.document";
            SetViewerSession(Paper, Dirty ? "kept" : "saved");
            Paper.view_["hc.document.dirty"] = Dirty;
            W.panels_[0].tabs_.append(Paper);
        }
        Next = AtStartup(W);
        QCOMPARE(Ids(Next.panels_[0]), (QStringList{"a", "b", "paper"}));
        QVERIFY(Valid(Next));
        // 문서 탭을 정해 두었으면 지금 보관한 것으로 열고, 없으면 파일만 연다.
        W.fixed_[0].tabs_ = {W.panels_[0].tabs_[W.panels_[0].tabs_.size() - 2], W.panels_[0].tabs_.last()};
        W.fixed_[0].active_ = 0;
        SetViewerSession(W.fixed_[0].tabs_[0], "old");
        Next = AtStartup(W);
        QCOMPARE(Ids(Next.panels_[0]), (QStringList{"paper", "clean"}));
        QCOMPARE(ViewerSessionOf(Next.panels_[0].tabs_[0]), "kept");
        QVERIFY(ViewerSessionOf(Next.panels_[0].tabs_[1]).isEmpty() && !HoldsDocument(Next.panels_[0].tabs_[1]));
        // 다른 이름으로 저장한 뒤 다시 고쳤으면 보관본은 새 파일의 것이다. 고치지 않았으면 정한 파일을 연다.
        const auto Pinned = W.fixed_[0].tabs_[0].location_;
        auto& Paper = W.panels_[0].tabs_[W.panels_[0].tabs_.size() - 2];
        Paper.location_ = At({}, "C:\\b\\other.txt").location_;
        SetViewerSession(Paper, "moved");
        Next = AtStartup(W);
        QCOMPARE(Next.panels_[0].tabs_[0].location_, Paper.location_);
        QCOMPARE(ViewerSessionOf(Next.panels_[0].tabs_[0]), "moved");
        QCOMPARE(Next.fixed_[0].tabs_[0].location_, Pinned);
        Paper.view_["hc.document.dirty"] = false;
        Next = AtStartup(W);
        QCOMPARE(Next.panels_[0].tabs_[0].location_, Pinned);
        QVERIFY(ViewerSessionOf(Next.panels_[0].tabs_[0]).isEmpty());
        Paper.view_["hc.document.dirty"] = true;
        // 자리가 모자라도 고치던 문서는 남는다.
        for (int Index = 0; Index < 62; ++Index) W.fixed_[0].tabs_.append(At(QString("more-%1").arg(Index), "C:\\a"));
        auto Another = W.panels_[0].tabs_[W.panels_[0].tabs_.size() - 2];
        Another.id_ = "another";
        W.panels_[0].tabs_.append(Another);
        Next = AtStartup(W);
        QCOMPARE(Next.panels_[0].tabs_.size(), 64);
        QCOMPARE(Next.panels_[0].tabs_.last().id_, "another");
        QVERIFY(Valid(Next));
        // 정한 탭 가운데 고치던 것이 맨 뒤에 있어도 앞의 폴더 탭을 뺀다. 앞에 보던 탭은 그대로다.
        W.fixed_[0].tabs_.move(0, 63);
        W.fixed_[0].active_ = 63;
        Next = AtStartup(W);
        QCOMPARE(Next.panels_[0].tabs_.size(), 64);
        QVERIFY(Ids(Next.panels_[0]).contains("paper") && Ids(Next.panels_[0]).contains("another"));
        QCOMPARE(Next.panels_[0].tabs_[Next.panels_[0].active_].id_, "paper");
        QVERIFY(Valid(Next));
        // 고치던 문서만으로도 한 패널에 다 들어가지 않으면 마지막 배치를 그대로 연다. 정한 문서 둘을 옮기고 원래 패널에 63개를 새로 두었다.
        const auto Edited = [&](const QString& Id) {
            auto Tab = At(Id, "C:\\a\\" + Id + ".txt");
            Tab.provider_ = "hc.document";
            SetViewerSession(Tab, Id);
            Tab.view_["hc.document.dirty"] = true;
            return Tab;
        };
        W.fixed_ = W.panels_;
        W.fixed_[0].tabs_ = {Edited("one"), Edited("two")};
        W.fixed_[0].active_ = 0;
        W.panels_[0].tabs_.clear();
        for (int Index = 0; Index < 63; ++Index) W.panels_[0].tabs_.append(Edited(QString("new-%1").arg(Index)));
        W.panels_[0].active_ = 62;
        W.panels_[1].tabs_ = W.fixed_[0].tabs_;
        W.panels_[1].active_ = 1;
        QVERIFY(Valid(W));
        Next = AtStartup(W);
        QVERIFY(Valid(Next));
        QCOMPARE(EncodeSession({{}, {}, {Next}}), EncodeSession({{}, {}, {W}}));
        // 하나를 닫아 자리가 맞으면 정한 패널로 모은다.
        W.panels_[0].tabs_.removeLast();
        W.panels_[0].active_ = 61;
        Next = AtStartup(W);
        QCOMPARE(Next.panels_[0].tabs_.size(), 64);
        QVERIFY(Ids(Next.panels_[0]).contains("one") && Ids(Next.panels_[0]).contains("two") && Ids(Next.panels_[0]).contains("new-61"));
        QVERIFY(Valid(Next));
    }
    void exitWhileSaving() {
        QTemporaryDir Dir;
        hc::settings::JsonStore Store(Dir.filePath("test.json"));
        auto S = largeSession();
        int Captures = 0;
        SessionWriter Writer(Store.FileName(), LoadSession(Store), [&] {
            auto Snapshot = S;
            if (++Captures == 1) {
                S.commandHistory_ = {"exit"};
                Writer.Changed(SessionWriter::Change::View);
            }
            return Snapshot;
        });
        Writer.Changed();
        QVERIFY(Writer.FlushNow());
        QCOMPARE(Captures, 2);
        QVERIFY(Store.Reload());
        QCOMPARE(LoadSession(Store).state_.commandHistory_, S.commandHistory_);
    }
    void coalesce() {
        QTemporaryDir Dir;
        hc::settings::JsonStore Store(Dir.filePath("test.json"));
        auto S = DefaultSession();
        QElapsedTimer Elapsed;
        QList<qint64> Times;
        SessionWriter Writer(Store.FileName(), LoadSession(Store), [&] {
            Times.append(Elapsed.elapsed());
            return S;
        });
        Elapsed.start();
        Writer.Changed(SessionWriter::Change::View);
        QTRY_COMPARE_WITH_TIMEOUT(Times.size(), 1, 3500);
        QVERIFY(Times.first() >= 1990);
        Elapsed.restart();
        QTimer Burst;
        connect(&Burst, &QTimer::timeout, &Writer, [&] { Writer.Changed(); });
        Writer.Changed();
        Burst.start(100);
        QTRY_COMPARE_WITH_TIMEOUT(Times.size(), 2, 4100);
        Burst.stop();
        QVERIFY(Times.last() >= 2950 && Times.last() < 3900);
        S.commandHistory_ = {"before exit"};
        Writer.Changed();
        QVERIFY(Writer.FlushNow());
        QVERIFY(Store.Reload());
        QCOMPARE(LoadSession(Store).state_.commandHistory_, S.commandHistory_);
    }
    void draftBatch() {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath("recovery/drafts.dat");
        auto Now = QDateTime::currentDateTimeUtc();
        DraftKeeper Keeper(Path, 30, nullptr, [&] { return Now; });
        Keeper.Start();
        QVERIFY(Keeper.FlushNow());
        int Reads = 0;
        std::optional<Draft> Value = sample();
        Keeper.Watch(Reg, [&] { ++Reads; return Value; });
        Keeper.Watch(Tag, [] { return sample(Tag); });
        Keeper.Changed(Reg.tab_, Reg.kind_);
        Now = Now.addMSecs(800);
        Keeper.Changed(Reg.tab_, Reg.kind_);
        Keeper.Changed(Tag.tab_, Tag.kind_);
        Now = Now.addMSecs(999);
        Keeper.CheckTime();
        QCOMPARE(Reads, 0);
        Now = Now.addMSecs(1);
        Keeper.CheckTime();
        QCOMPARE(Reads, 1);
        if (qEnvironmentVariableIsSet("HC_TEST_NO_DPAPI")) {
            QVERIFY(!Keeper.FlushNow());
            QCOMPARE(Keeper.Unkept().size(), 2);
            QVERIFY(!QFile::exists(Path));
            return;
        }
        QVERIFY(Keeper.FlushNow());
        QCOMPARE(Keeper.Get(Reg)->touched_, Now);
        QCOMPARE(Keeper.Get(Tag)->body_, sample(Tag).body_);
        Value->body_["value"] = QString(1024 * 1024, 'z');
        Keeper.Changed(Reg.tab_, Reg.kind_);
        QVERIFY(!Keeper.FlushNow());
        QCOMPARE(Keeper.Unkept(), QList<DraftKey>{Reg});
        QVERIFY(!Keeper.Get(Reg));
        Value = sample();
        Keeper.Changed(Reg.tab_, Reg.kind_);
        QVERIFY(Keeper.FlushNow());
        QVERIFY(Keeper.Unkept().isEmpty());
        Keeper.MoveTab(Reg.tab_, "two");
        QVERIFY(Keeper.FlushNow());
        const DraftKey Moved{"two", Reg.tab_, Reg.kind_};
        QVERIFY(Keeper.Get(Moved) && !Keeper.Get(Reg));
        Value.reset();
        Keeper.Changed(Reg.tab_, Reg.kind_);
        QVERIFY(Keeper.FlushNow());
        QVERIFY(!Keeper.Get(Moved));
        Keeper.SetDays(0);
        QVERIFY(!Keeper.FlushNow());
        QCOMPARE(Keeper.Unkept(), QList<DraftKey>{Tag});
        QVERIFY(!QFile::exists(Path));
        Keeper.SetDays(7);
        QVERIFY(Keeper.FlushNow());
        QVERIFY(Keeper.Get(Tag));
        Keeper.RemoveWorkspace("two");
        QVERIFY(Keeper.FlushNow());
        QVERIFY(!QFile::exists(Path));
    }
    void draftTimerAndClear() {
        QTemporaryDir Dir;
        DraftKeeper Keeper(Dir.filePath("test.dat"), -1);
        QSignalSpy Ready(&Keeper, &DraftKeeper::loaded);
        Keeper.Start();
        QTRY_COMPARE(Ready.size(), 1);
        QElapsedTimer Time;
        Time.start();
        qint64 Captured = -1;
        Keeper.Watch(Reg, [&] { Captured = Time.elapsed(); return sample(); });
        {
            QObject Editor;
            Keeper.Watch(Tag, [] { return sample(Tag); }, &Editor);
            Keeper.Changed(Tag.tab_, Tag.kind_);
        }
        Keeper.Changed(Reg.tab_, Reg.kind_);
        QTRY_VERIFY(Keeper.Get(Reg).has_value());
        QVERIFY(Captured >= 980);
        QVERIFY(!Keeper.Get(Tag));
        Keeper.Clear();
        QVERIFY(!Keeper.FlushNow());
        QVERIFY(!Keeper.Get(Reg));
        QCOMPARE(Keeper.Unkept(), QList<DraftKey>{Reg});
        Keeper.Changed(Reg.tab_, Reg.kind_);
        QVERIFY(Keeper.FlushNow());
        Keeper.Unwatch(Reg.tab_, Reg.kind_);
        Keeper.Clear();
        QVERIFY(Keeper.FlushNow());
        QVERIFY(!Keeper.Get(Reg));
    }
    void retention() {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath("test.dat");
        auto Now = QDateTime::currentDateTimeUtc();
        DraftStore Store(Path, 7);
        for (auto Key : {Reg, Tag}) {
            auto Item = sample(Key);
            Item.touched_ = Now.addDays(-10);
            QVERIFY(Store.Put(Item));
        }
        QVERIFY(Store.Flush());
        DraftKeeper Keeper(Path, 7, nullptr, [&] { return Now; });
        QList<Draft> Expired;
        connect(&Keeper, &DraftKeeper::expired, this, [&](const Draft& Value, int Days) {
            QCOMPARE(Days, 7);
            QVERIFY(Value.body_.isEmpty() && !Value.touched_.isValid());
            Expired.append(Value);
        });
        Keeper.Start({Reg.tab_});
        QVERIFY(Keeper.FlushNow());
        QCOMPARE(Expired.size(), 1);
        QCOMPARE(Expired.first().key_, Tag);
        Keeper.Touch(Reg);
        Keeper.SetOpenTabs({});
        Now = Now.addDays(1);
        Keeper.CheckTime();
        QVERIFY(Keeper.FlushNow());
        QVERIFY(Keeper.Get(Reg));
        Now = Now.addDays(6);
        Keeper.CheckTime();
        QVERIFY(Keeper.FlushNow());
        QCOMPARE(Expired.size(), 2);
        QVERIFY(!QFile::exists(Path));
    }
    void windowsAndRetry() {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath("test.dat");
        DraftKeeper A(Path, 30), B(Path, 30);
        A.Start();
        B.Start();
        QVERIFY(A.FlushNow() && B.FlushNow());
        A.Watch(Reg, [] { return sample(); });
        A.Changed(Reg.tab_, Reg.kind_);
        QLockFile Lock(Path + ".lock");
        QVERIFY(Lock.tryLock());
        QVERIFY(!A.FlushNow());
        QCOMPARE(A.Unkept(), QList<DraftKey>{Reg});
        Lock.unlock();
        QVERIFY(A.FlushNow());
        B.Watch(Tag, [] { return sample(Tag); });
        B.Changed(Tag.tab_, Tag.kind_);
        QSignalSpy Error(&B, &DraftKeeper::failed);
        QVERIFY(!B.FlushNow());
        QCOMPARE(Error.last().first().toString(), "draft-changed-in-another-window");
        QCOMPARE(B.Unkept(), QList<DraftKey>{Tag});
        B.Clear();
        QVERIFY(!B.FlushNow());
        DraftStore Read(Path, 30);
        QCOMPARE(Read.Load(), DraftStore::State::Ready);
        QVERIFY(Read.Get(Reg));
        QVERIFY(!Read.Get(Tag));
        A.RemoveTab(Reg.tab_);
        QVERIFY(A.FlushNow());
        QVERIFY(!QFile::exists(Path));
    }
    void otherProcess() {
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const auto Path = Dir.filePath("other-process.dat");
        DraftKeeper Keeper(Path, 30);
        Keeper.Start();
        QVERIFY(Keeper.FlushNow());
        QProcess Other;
        Other.setWorkingDirectory(Dir.path());
        Other.start(QCoreApplication::applicationFilePath(), {"--other-window"});
        QVERIFY(Other.waitForFinished(30000));
        QCOMPARE(Other.exitStatus(), QProcess::NormalExit);
        QCOMPARE(Other.exitCode(), 0);
        Keeper.RemoveWorkspace("one");
        Keeper.Watch(Tag, [] { return sample(Tag); });
        Keeper.Changed(Tag.tab_, Tag.kind_);
        QVERIFY(!Keeper.FlushNow());
        QCOMPARE(Keeper.Unkept(), QList<DraftKey>{Tag});
        DraftStore Read(Path, 30);
        QCOMPARE(Read.Load(), DraftStore::State::Ready);
        QCOMPARE(Read.Count(), 1);
        QVERIFY(Read.Get(Reg));
    }
    void unreadable() {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath("drafts.dat");
        QByteArray Bytes("HCWD");
        Bytes.resize(12);
        qToLittleEndian<quint32>(1, Bytes.data() + 4);
        qToLittleEndian<quint32>(3, Bytes.data() + 8);
        Bytes += "not-dpapi";
        Bytes += QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256);
        QFile File(Path);
        QVERIFY(File.open(QIODevice::WriteOnly));
        QCOMPARE(File.write(Bytes), Bytes.size());
        File.close();
        DraftKeeper Keeper(Path, 30);
        QSignalSpy Warning(&Keeper, &DraftKeeper::unreadable);
        Keeper.Start();
        QVERIFY(!Keeper.FlushNow());
        QCOMPARE(Warning.size(), 1);
        QCOMPARE(Warning.first().first().toInt(), 3);
        QVERIFY(File.open(QIODevice::ReadOnly));
        QCOMPARE(File.readAll(), Bytes);
        File.close();
        Keeper.Clear();
        QVERIFY(Keeper.FlushNow());
        QVERIFY(!QFile::exists(Path));
    }
};

int main(int Count, char** Arguments) {
    QCoreApplication App(Count, Arguments);
    if (App.arguments().value(1) == "--other-window") {
        const auto Path = QDir::current().filePath("other-process.dat");
        if (QFile::exists(Path)) return 2;
        DraftKeeper Keeper(Path, 30);
        Keeper.Start();
        Keeper.Watch(Reg, [] { return sample(); });
        Keeper.Changed(Reg.tab_, Reg.kind_);
        return Keeper.FlushNow() ? 0 : 1;
    }
    SupportTests Tests;
    return QTest::qExec(&Tests, Count, Arguments);
}
#include "supportTests.moc"
