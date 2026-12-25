#include <QtTest>
#include <QScopeGuard>
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "commonLibs/operations/fileOperation.hpp"
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <QJsonArray>
#include <QJsonDocument>
#include "hostedDataProviders.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/qtJobJournal.hpp"
#include "UniqueLibs/fileBatchOperations.hpp"

using namespace hc::plugins;
using namespace hc::storage;
using namespace hc::operations;
class HostedDataTests : public QObject
{
    Q_OBJECT
private:
    Result<std::shared_ptr<PluginProcess>> start(QTemporaryDir& Directory, PluginFormat Format, bool Write = false, bool Approve = true, HostLimits Limits = {}, bool Ansi = false, bool Minimal = false)
    {
        const auto Binary = Directory.filePath("data.dll");
        if (!QFile::copy(QCoreApplication::applicationDirPath() + (Minimal ? "/hc_tc_minimal_fixture.dll" : Ansi ? "/hc_tc_ansi_fixture.dll" : "/hc_tc_data_fixture.dll"), Binary)) return Error{ErrorCategory::Internal, "fixture-copy"};
        QFile File(Binary); if (!File.open(QIODevice::ReadOnly)) return Error{ErrorCategory::Internal, "fixture-open"};
        PluginManifest Manifest; Manifest.id_ = "hc.test.data"; Manifest.version_ = "1.0"; Manifest.binary_ = "data.dll"; Manifest.format_ = Format;
        Manifest.sha256_ = QCryptographicHash::hash(File.readAll(), QCryptographicHash::Sha256).toHex().toStdString();
        Manifest.extensions_ = Format == PluginFormat::Wfx ? std::set{Extension::StorageRead} : std::set{Extension::Metadata};
        Manifest.permissions_ = {Permission::ReadContent}; if (Write) { Manifest.extensions_.insert(Extension::StorageWrite); Manifest.permissions_.insert(Permission::WriteContent); }
        if (Write) Manifest.permissions_.insert(Permission::UserInterface);
        PluginApproval Approval{Manifest, Approve, false, Manifest.permissions_};
        QFile Json(Directory.filePath("plugin.json")); if (!Json.open(QIODevice::WriteOnly)) return Error{ErrorCategory::Internal, "fixture-manifest"}; Json.write(EncodeManifest(Manifest)); Json.close();
        auto Process = PluginProcess::Start(QCoreApplication::applicationDirPath() + "/hc-plugin-host-x64.exe", Json.fileName(), Approval, Limits, {}, Directory.filePath("plugin.ini"));
        if (!Process.HasValue()) return Process.Failure(); return std::shared_ptr<PluginProcess>(std::move(Process.Value()));
    }
    Result<QJsonObject> download(PluginProcess& Process, const QString& Name, const QString& Local, OperationContext Context = {}, int Flags = -1)
    {
        QJsonObject Info{{"size", "14"}, {"modified", "0"}, {"attributes", 0}};
        QJsonObject Request{{"path", "\\" + Name}, {"local", Local}, {"info", Info}};
        if (Flags >= 0) Request["flags"] = Flags;
        return Process.DataCall(WireKind::StorageGet, Request, Context);
    }
  private slots:
    void optionalExports_data()
    {
        QTest::addColumn<bool>("Ansi");
        QTest::addColumn<bool>("LongBool");
        QTest::newRow("unicode") << false << false;
        QTest::newRow("ansi") << true << false;
        QTest::newRow("longbool") << false << true;
        QTest::newRow("longbool-ansi") << true << true;
    }
    void optionalExports()
    {
        QFETCH(bool, Ansi);
        QFETCH(bool, LongBool);
        QTemporaryDir Directory;
        QFile ModeFile(Directory.filePath("plugin.ini.mode"));
        if (LongBool) { // Delphi LongBool
            QVERIFY(ModeFile.open(QIODevice::WriteOnly));
            ModeFile.write("longbool");
            ModeFile.close();
        }
        auto Started = start(Directory, PluginFormat::Wfx, true, true, {}, Ansi);
        QVERIFY(Started.HasValue());
        auto &Process = *Started.Value();
        auto Probe = Process.Probe();
        QVERIFY(Probe.HasValue());
        const auto Exports = Probe.Value()["exports"].toArray();
        for (auto Name : {"FsExecuteFile", "FsDisconnect", "FsStatusInfo", "FsRenMovFile", "FsContentGetValue",
                          "FsContentSetValue", "FsContentStopGetValue", "FsContentGetDefaultView", "FsExtractCustomIcon",
                          "FsGetPreviewBitmap", "FsGetLocalName", "FsSetAttr", "FsSetTime"})
            QVERIFY2(Exports.contains(QString(Name) + (Ansi ? "" : "W")), Name);
        for (auto Name :
             {"FsGetBackgroundFlags", "FsContentGetSupportedField", "FsContentPluginUnloading",
              "FsContentGetSupportedFieldFlags", "FsContentGetDefaultSortOrder", "FsGetDefRootName", "FsLinksToLocalFiles"})
            QVERIFY2(Exports.contains(Name), Name);
        auto Call = [&](QString Action, QJsonObject Args = {}, bool Write = false) {
            Args["action"] = Action;
            return Process.DataCall(Write ? WireKind::StorageMutate : WireKind::MetadataQuery, Args);
        };
        if (Ansi) {
            auto TooLong = Call("mkdir", {{"path", "\\" + QString(300, 'a')}}, true);
            QVERIFY(!TooLong.HasValue());
            QCOMPARE(TooLong.Failure().code_, std::string("host-wfx-ansi-path"));
        }
        auto Open = Process.DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\"}});
        QVERIFY(Open.HasValue());
        const auto Handle = Open.Value()["cursor"].toInt();
        QVERIFY(Handle > 0);
        QVERIFY(Process.DataCall(WireKind::StorageEnumerate, {{"action", "next"}, {"cursor", Handle}, {"count", 16}})
                    .HasValue());
        QVERIFY(Process.DataCall(WireKind::StorageEnumerate, {{"action", "close"}, {"cursor", Handle}}).HasValue());
        const auto Local = Directory.filePath("payload");
        QVERIFY(download(Process, Ansi ? "ansi.txt" : "hello.txt", Local).HasValue());
        QVERIFY(Call("mkdir", {{"path", "\\temporary"}}, true).HasValue());
        QVERIFY(Call("put", {{"path", "\\temporary\\write.txt"}, {"local", Local}, {"replace", false}}, true).HasValue());
        QVERIFY(Call("delete", {{"path", "\\temporary\\write.txt"}}, true).HasValue());
        QVERIFY(Call("rmdir", {{"path", "\\temporary"}}, true).HasValue());
        auto File = QJsonObject{{"path", "\\hello.txt"}};
        auto Field = File;
        Field["field"] = 0;
        Field["unit"] = 0;
        Field["defer"] = false;
        auto Set = Field;
        Set.remove("defer");
        Set["type"] = 8;
        Set["value"] = "edited";
        Set["flags"] = 3;
        auto Icon = File;
        Icon["flags"] = 1;
        auto Preview = File;
        Preview["width"] = 32;
        Preview["height"] = 32;
        auto Copy = File;
        Copy["to"] = "\\dest";
        Copy["replace"] = false;
        auto Attr = File;
        Attr["value"] = 32;
        auto Time = File;
        Time["value"] = "134000000000000000";
        auto Execute = File;
        for (auto Verb : {"open", "properties", "chmod 755", "quote pwd"})
        {
            Execute["verb"] = Verb;
            auto Reply = Call("execute", Execute, true);
            QVERIFY2(Reply.HasValue(), Reply.HasValue() ? "" : Reply.Failure().code_.c_str());
            QCOMPARE(Reply.Value()["code"].toInt(), !strcmp(Verb, "open") ? -2 : 0);
            if (!strcmp(Verb, "open"))
                QCOMPARE(Reply.Value()["target"].toString(), QString("\\folder"));
        }
        auto Verify = [&](QString Action, QJsonObject Args, QString Key, QJsonValue Expected) {
            auto R = Call(Action, Args);
            QVERIFY2(R.HasValue(), R.HasValue() ? "" : R.Failure().code_.c_str());
            QCOMPARE(R.Value().value(Key), Expected);
        };
        Verify("root", {}, "name", "Fixture");
        Verify("links", {}, "local", true);
        Verify("local", File, "path", "C:\\fixture.txt");
        Verify("view", {}, "headers", "Title");
        Verify("value", Field, "value", LongBool ? QJsonValue(true) : QJsonValue("before"));
        auto Fields = Call("fields");
        QVERIFY(Fields.HasValue());
        QCOMPARE(Fields.Value()["flags"].toInt(), 1);
        auto Column = Fields.Value()["fields"].toArray().first().toObject();
        QCOMPARE(Column["flags"].toInt(), 1);
        QVERIFY(Column["descending"].toBool());
        QVERIFY(Call("set", Set, true).HasValue());
        Verify("value", Field, "value", LongBool ? QJsonValue(true) : QJsonValue("edited"));
        QVERIFY(Call("stop", File).HasValue());
        QVERIFY(Call("attributes", Attr, true).HasValue());
        QVERIFY(Call("modified", Time, true).HasValue());
        QVERIFY(Call("copy", Copy, true).HasValue());
        QVERIFY(Call("disconnect", File).HasValue());
        for (int I = 0; I < 8; ++I)
        {
            for (auto Kind : {"icon", "preview"})
            {
                auto R = Call(Kind, QString(Kind) == "icon" ? Icon : Preview);
                QVERIFY2(R.HasValue(), R.HasValue() ? "" : R.Failure().code_.c_str());
                auto V = R.Value();
                QCOMPARE(QByteArray::fromBase64(V["rgba"].toString().toLatin1()).size(),
                         V["width"].toInt() * V["height"].toInt() * 4);
                QVERIFY(V["width"].toInt() > 0);
            }
        }
        QVERIFY(Call("flush", {}, true).HasValue());
        Icon["flags"] = 0;
        QVERIFY(Call("icon", Icon).HasValue());
        for (auto Mode : {"flags", "sort", "mixed"})
        {
            QFile F(Directory.filePath("plugin.ini.mode"));
            QVERIFY(F.open(QIODevice::WriteOnly));
            F.write(Mode);
            F.close();
            auto List = Call("fields");
            QVERIFY(List.HasValue());
            auto Values = List.Value()["fields"].toArray();
            QCOMPARE(Values.size(), 1);
            auto Known = Values.first().toObject();
            QCOMPARE(Known["flags"].toInt(), !strcmp(Mode, "flags") ? 3 : 1);
            QCOMPARE(Known["index"].toInt(), !strcmp(Mode, "mixed") ? 1 : 0);
            QCOMPARE(Known["descending"].toBool(), strcmp(Mode, "sort") != 0);
        }
        for (auto Pair : std::initializer_list<std::pair<QString, QJsonObject>>{{"icon", Icon},
                                                                                {"preview", Preview},
                                                                                {"value", Field},
                                                                                {"local", File},
                                                                                {"stop", File},
                                                                                {"disconnect", File},
                                                                                {"execute", Execute},
                                                                                {"copy", Copy},
                                                                                {"set", Set},
                                                                                {"attributes", Attr},
                                                                                {"modified", Time}})
        {
            Pair.second["path"] = "\\" + QString(1024, 'a');
            auto R = Call(Pair.first, Pair.second,
                          QStringList{"execute", "copy", "set", "attributes", "modified"}.contains(Pair.first));
            QVERIFY2(!R.HasValue() && R.Failure().category_ == ErrorCategory::InvalidRequest, qPrintable(Pair.first));
        }
        auto Huge = Preview;
        Huge["width"] = 385;
        QVERIFY(!Call("preview", Huge).HasValue());
        auto Unknown = Execute;
        Unknown["verb"] = "chmod 899";
        QVERIFY(!Call("execute", Unknown, true).HasValue());
        auto Large = Set;
        Large["value"] = QString(65536, 'a');
        QVERIFY(!Call("set", Large, true).HasValue());
        for (auto Mode : {"fail", "bad"})
        {
            QFile F(Directory.filePath("plugin.ini.mode"));
            QVERIFY(F.open(QIODevice::WriteOnly));
            F.write(Mode);
            F.close();
            for (auto Pair : std::initializer_list<std::pair<QString, QJsonObject>>{{"icon", Icon},
                                                                                    {"preview", Preview},
                                                                                    {"value", Field},
                                                                                    {"view", {}},
                                                                                    {"fields", {}},
                                                                                    {"local", File},
                                                                                    {"disconnect", File},
                                                                                    {"root", {}},
                                                                                    {"links", {}}})
                QCOMPARE(Call(Pair.first, Pair.second).HasValue(), Pair.first == "links" || (Pair.first == "disconnect" && !strcmp(Mode, "bad")));
            for (auto Pair : std::initializer_list<std::pair<QString, QJsonObject>>{
                     {"execute", Execute}, {"copy", Copy}, {"set", Set}, {"attributes", Attr}, {"modified", Time}})
                QCOMPARE(Call(Pair.first, Pair.second, true).HasValue(), (Pair.first == "attributes" || Pair.first == "modified") && !strcmp(Mode, "bad"));
        }
        Process.Close();
        QFile Ledger(Directory.filePath("plugin.ini.calls"));
        QVERIFY(Ledger.open(QIODevice::ReadOnly));
        auto Rows = Ledger.readAll();
        for (const auto &Item : Exports)
        {
            auto Name = Item.toString().toLatin1();
            QVERIFY2(Rows.contains(Name + " "), Name.constData());
        }
        QCOMPARE(Rows.count("FsContentPluginUnloading "), 1);
        QVERIFY(Rows.contains(" -1 0 0 0"));
        QVERIFY(Rows.contains(" -1\r\n"));
        QCOMPARE(Rows.count("FsExecuteFile"), 6);
        QVERIFY(Rows.contains("chmod 755") && Rows.contains("quote pwd"));
    }
    void optionalMissing()
    {
        QTemporaryDir D;
        auto Started = start(D, PluginFormat::Wfx, true, true, {}, true, true);
        QVERIFY(Started.HasValue());
        auto &Process = *Started.Value();
        auto Probe = Process.Probe();
        QVERIFY(Probe.HasValue() && !Probe.Value()["exports"].toArray().contains("FsExecuteFile"));
        for (auto Action : {"root", "links", "local", "disconnect", "view", "fields", "value", "stop", "icon", "preview"})
        {
            QJsonObject Request{{"action", Action}};
            if (QStringList{"local", "disconnect", "stop", "icon", "preview", "value"}.contains(Action))
                Request["path"] = "\\ansi.txt";
            if (QString(Action) == "value")
            {
                Request["field"] = 0;
                Request["unit"] = 0;
                Request["defer"] = false;
            }
            if (QString(Action) == "icon")
                Request["flags"] = 0;
            if (QString(Action) == "preview")
            {
                Request["width"] = 16;
                Request["height"] = 16;
            }
            auto R = Process.DataCall(WireKind::MetadataQuery, Request);
            QVERIFY2(!R.HasValue() && R.Failure().category_ == ErrorCategory::Unsupported, Action);
        }
        for (auto Request : std::initializer_list<QJsonObject>{
                 {{"action", "execute"}, {"verb", "open"}},
                 {{"action", "attributes"}, {"value", 0}},
                 {{"action", "modified"}, {"value", "0"}},
                 {{"action", "copy"}, {"to", "\\new"}, {"replace", false}},
                 {{"action", "set"}, {"field", 0}, {"unit", 0}, {"type", 8}, {"flags", 3}, {"value", "str"}}})
        {
            Request["path"] = "\\ansi.txt";
            auto R = Process.DataCall(WireKind::StorageMutate, Request);
            QVERIFY(!R.HasValue() && R.Failure().category_ == ErrorCategory::Unsupported);
        }
        QVERIFY(download(Process, "ansi.txt", D.filePath("out")).HasValue());
    }
    void background_data()
    {
        QTest::addColumn<int>("Flags");
        QTest::addColumn<bool>("Upload");
        for (int Mask : {0, 1, 2, 3, 7, 8, 15})
            for (bool Put : {false, true})
                QTest::newRow(qPrintable(QString::number(Mask) + (Put ? "-put" : "-get"))) << Mask << Put;
    }
    void background()
    {
        QFETCH(int, Flags);
        QFETCH(bool, Upload);
        QTemporaryDir D;
        QFile Mode(D.filePath("plugin.ini.mode"));
        QVERIFY(Mode.open(QIODevice::WriteOnly));
        Mode.write("bg" + QByteArray::number((Flags == 15 ? 7 : Flags) | 8));
        Mode.close();
        auto Started = start(D, PluginFormat::Wfx, true);
        QVERIFY(Started.HasValue());
        auto &P = *Started.Value();
        const auto Pid = P.Snapshot().processId_;
        if (Flags == 15)
            P.SetWfxBackgroundConsent(true);
        const bool Parallel = (Flags < 4 || Flags == 15) && (Flags & (Upload ? 2 : 1));
        std::stop_source Stop;
        OperationContext Work;
        Work.stopToken_ = Stop.get_token();
        std::atomic_bool Moving = false;
        Work.progress_ = [&](auto) { Moving = true; };
        auto Transfer = std::async(std::launch::async, [&] {
            if (Upload)
                return P.DataCall(WireKind::StorageMutate,
                                  {{"action", "put"}, {"local", Mode.fileName()}, {"replace", false}, {"path", "\\slow"}},
                                  Work);
            return download(P, "slow", D.filePath("out"), Work);
        });
        QTRY_VERIFY_WITH_TIMEOUT(Moving.load(), 1500);
        OperationContext List;
        List.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        bool Asked = false;
        List.interactionPrompt_ = [&](const auto &, const auto &) -> Result<ProviderInteractionReply> {
            Asked = true;
            return ProviderInteractionReply{true, Password("answer")};
        };
        auto Open = P.DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\login"}}, List);
        Stop.request_stop();
        auto Result = Transfer.get();
        QVERIFY(!Result.HasValue());
        QCOMPARE(Result.Failure().category_, ErrorCategory::Cancelled);
        QCOMPARE(Open.HasValue(), Parallel);
        QCOMPARE(Asked, Parallel);
        QCOMPARE(P.Snapshot().processId_, Pid);
        QVERIFY(P.Ping().HasValue());
        P.Close();
        QFile Ledger(D.filePath("plugin.ini.calls"));
        QVERIFY(Ledger.open(QIODevice::ReadOnly));
        const auto Calls = Ledger.readAll();
        auto Op = QByteArray::number(Upload ? (Parallel ? 20 : 4) : (Parallel ? 19 : 2));
        QCOMPARE(Calls.count("\\ 0 " + Op + "\r\n"), 1);
        QCOMPARE(Calls.count("\\ 1 " + Op + "\r\n"), 1);
        if (Parallel)
        {
            QByteArray Worker, Foreground;
            for (auto Row : Calls.split('\n'))
            {
                if (Row.startsWith("FsFindFirst"))
                    Foreground = Row.split(' ')[1];
                if (Row.startsWith(Upload ? "FsPutFile" : "FsGetFile"))
                    Worker = Row.split(' ')[1];
            }
            QVERIFY(!Worker.isEmpty() && !Foreground.isEmpty() && Worker != Foreground);
        }
    }
    void pendingTransferQuestion()
    {
        QTemporaryDir Directory;
        auto Started = start(Directory, PluginFormat::Wfx);
        QVERIFY(Started.HasValue());
        auto &Process = *Started.Value();
        std::promise<Result<ProviderInteractionReply>> Answer;
        std::atomic_bool Asked = false;
        OperationContext Context;
        std::stop_source Cancel;
        Context.stopToken_ = Cancel.get_token();
        Context.interactionStart_ = [&](const auto &, const auto &) {
            Asked = true;
            return Answer.get_future();
        };
        auto Transfer = std::async(std::launch::async,
                                   [&] { return download(Process, "ask-transfer", Directory.filePath("out"), Context); });
        auto Stop = qScopeGuard([&] { Cancel.request_stop(); });
        QTRY_VERIFY_WITH_TIMEOUT(Asked.load(), 2000);
        OperationContext Foreground;
        Foreground.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        auto Opened = Process.DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\folder"}}, Foreground);
        QVERIFY(Opened.HasValue());
        auto Handle = Opened.Value()["cursor"].toInt();
        QVERIFY(Handle > 0);
        QVERIFY(
            Process.DataCall(WireKind::StorageEnumerate, {{"action", "close"}, {"cursor", Handle}}, Foreground).HasValue());
        Cancel.request_stop();
        QVERIFY(Transfer.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        auto Result = Transfer.get();
        QVERIFY(!Result.HasValue());
        QCOMPARE(Result.Failure().category_, ErrorCategory::Cancelled);
        Answer.set_value(ProviderInteractionReply{true, Password("late-answer")});
        QVERIFY(download(Process, "hello.txt", Directory.filePath("next")).HasValue());
    }
    void legacyWfx()
    {
        QTemporaryDir D;
        HostLimits Limits;
        Limits.enableSessionV2_ = false;
        auto Started = start(D, PluginFormat::Wfx, true, true, Limits);
        QVERIFY(Started.HasValue());
        auto &P = *Started.Value();
        QVERIFY(P.Session().epoch_.empty());
        QVERIFY(download(P, "hello.txt", D.filePath("out")).HasValue());
        P.Close();
        QFile Ledger(D.filePath("plugin.ini.calls"));
        QVERIFY(Ledger.open(QIODevice::ReadOnly));
        const auto Calls = Ledger.readAll();
        QVERIFY(Calls.contains("\\ 0 2\r\n"));
        QVERIFY(!Calls.contains("\\ 0 19\r\n"));
    }
    void serverCopy_data()
    {
        QTest::addColumn<QString>("Mode");
        for (auto Mode : {"direct", "fallback", "fail", "cross"})
            QTest::newRow(Mode) << QString(Mode);
    }
    void serverCopy()
    {
        QFETCH(QString, Mode);
        QTemporaryDir Directory, Cache;
        QFile Config(Directory.filePath("plugin.ini.mode"));
        QVERIFY(Config.open(QIODevice::WriteOnly));
        Config.write(Mode.toLatin1());
        Config.close();
        auto Process = start(Directory, PluginFormat::Wfx, true);
        QVERIFY(Process.HasValue());
        auto Store = MakeNativeContentStore(Cache.path().toStdString());
        QVERIFY(Store.HasValue());
        auto Provider = MakeHostedWfxProvider(Process.Value(), {"direct"}, Store.Value(), true);
        QVERIFY(Provider.HasValue());
        const auto &Remote = Provider.Value();
        auto SourcePath = Remote.root_;
        SourcePath.root_ += "folder\\child.txt";
        auto Source = Remote.reader_->Resolve(SourcePath, {}).get();
        QVERIFY(Source.HasValue());
        auto Target = Remote.root_;
        if (Mode != "cross")
            Target.root_ += "folder";
        FileOperationRequest Request;
        Request.operation_ = FileOperation::Copy;
        Request.sources_ = {{Source.Value(), Remote.reader_, Remote.writer_}};
        Request.destination_ = Target;
        Request.destinationName_ = "copy.txt";
        Request.destinationWriter_ = Remote.writer_;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Started = SubmitFileOperation(Scheduler, std::move(Request));
        QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(8)) == std::future_status::ready);
        auto Done = Started.Value().completion_.get();
        if (Mode == "fail")
            QVERIFY(Done.snapshot_.state_ != JobState::Completed);
        else
            QVERIFY2(Done.snapshot_.state_ == JobState::Completed,
                     Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "copy");
        QVERIFY(Remote.reader_->Resolve(SourcePath, {}).get().HasValue());
        Target.root_ += Mode == "cross" ? "copy.txt" : "\\copy.txt";
        auto Dest = Remote.reader_->Resolve(Target, {}).get();
        QCOMPARE(Dest.HasValue(), Mode != "fail");
        if (Dest.HasValue())
            QCOMPARE(Dest.Value().size_, 5u);
        QFile Ledger(Directory.filePath("plugin.ini.calls"));
        QVERIFY(Ledger.open(QIODevice::ReadOnly));
        auto Rows = Ledger.readAll();
        QCOMPARE(Rows.count("FsRenMovFileW "), Mode == "cross" ? 0 : 1);
        if (Mode != "cross")
            QVERIFY(Rows.contains("\\folder\\child.txt \\folder\\copy.txt 0 0"));
        const bool Local = Mode == "cross" || Mode == "fallback";
        QCOMPARE(Rows.count("FsGetFileW "), Local ? 1 : 0);
        QCOMPARE(Rows.count("FsPutFileW "), Local ? 1 : 0);
    }
    void questions()
    {
        QTemporaryDir Directory;
        auto Process = start(Directory, PluginFormat::Wfx);
        QVERIFY(Process.HasValue());
        OperationContext Context;
        int Count = 0;
        Context.interactionPrompt_ = [&](const ProviderInteractionRequest &,
                                         const OperationContext &) -> Result<ProviderInteractionReply> {
            ++Count;
            return ProviderInteractionReply{true, Password("answer")};
        };
        auto Ask = [&] { return Process.Value()->DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\ask"}}, Context); };
        auto Opened = Ask(); QVERIFY(Opened.HasValue()); QCOMPARE(Count, 11);
        auto Events = Opened.Value()["events"].toArray();
        QCOMPARE(Events.size(), 1);
        auto History = Process.Value()->DataCall(WireKind::MetadataQuery, {{"action", "events"}});
        QVERIFY(History.HasValue());
        QCOMPARE(History.Value()["events"].toArray(), Events);
        QCOMPARE(Events.first().toObject()["type"].toInt(), 1);
        QVERIFY(!QJsonDocument(Events).toJson().contains("fixture"));
        Context.workload_.intent_ = WorkloadIntent::Automatic;
        auto Automatic = Ask(); QVERIFY(!Automatic.HasValue()); QCOMPARE(Count, 11);
        QCOMPARE(Automatic.Failure().category_, ErrorCategory::AccessDenied);
    }
    void waitingForInput()
    {
        QTemporaryDir Directory;
        HostLimits Limits; Limits.noProgressMs_ = 500;
        auto Process = start(Directory, PluginFormat::Wfx, false, true, Limits); QVERIFY(Process.HasValue());
        const auto Id = Process.Value()->Snapshot().processId_;
        OperationContext Context; int Asked = 0;
        Context.interactionStart_ = [&](const ProviderInteractionRequest&, const OperationContext&) {
            const bool Wait = Asked++ == 0;
            return std::async(std::launch::async, [Wait]() -> Result<ProviderInteractionReply> {
                if (Wait) QThread::msleep(900);
                return ProviderInteractionReply{true, Password("answer")};
            });
        };
        auto Answer = Process.Value()->DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\ask"}}, Context);
        QVERIFY2(Answer.HasValue(), Answer.HasValue() ? "" : Answer.Failure().code_.c_str());
        QCOMPARE(Asked, 11);
        QCOMPARE(Process.Value()->Snapshot().processId_, Id);
    }
    void silentTransfer()
    {
        QTemporaryDir Directory;
        HostLimits Limits;
        const bool Long = qEnvironmentVariableIsSet("HC_TEST_WFX_LONG");
        QCOMPARE(Limits.noProgressMs_, 600000u);
        if (!Long) Limits.noProgressMs_ = 150;
        auto Process = start(Directory, PluginFormat::Wfx, false, true, Limits); QVERIFY(Process.HasValue());
        OperationContext Context; bool Silent = false;
        Context.reportProgress_ = [&](const OperationContext::Progress& P) { Silent |= P.currentItem_ == "wfx-no-progress"; };
        QElapsedTimer Timer; Timer.start();
        auto Result = download(*Process.Value(), Long ? "tenminutes" : "silent", Directory.filePath("out"), Context);
        qInfo() << "Silent transfer ms" << Timer.elapsed();
        QVERIFY2(Result.HasValue(), Result.HasValue() ? "" : Result.Failure().code_.c_str()); QVERIFY(Silent);
        QCOMPARE(QFileInfo(Directory.filePath("out")).size(), 14);
    }
    void cancelTransfer()
    {
        QTemporaryDir Directory;
        auto Process = start(Directory, PluginFormat::Wfx); QVERIFY(Process.HasValue());
        const auto Pid = Process.Value()->Snapshot().processId_;
        OperationContext Context; std::stop_source Stop; Context.stopToken_ = Stop.get_token();
        Context.progress_ = [&](auto) { Stop.request_stop(); };
        auto Result = download(*Process.Value(), "slow", Directory.filePath("out"), Context);
        QVERIFY(!Result.HasValue()); QCOMPARE(Result.Failure().category_, ErrorCategory::Cancelled);
        QVERIFY(Process.Value()->DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\"}}).HasValue());
        QVERIFY(download(*Process.Value(), "hello.txt", Directory.filePath("out")).HasValue());
        QCOMPARE(Process.Value()->Snapshot().processId_, Pid);
    }
    void ignoreCancel()
    {
        QTemporaryDir Directory;
        auto Process = start(Directory, PluginFormat::Wfx); QVERIFY(Process.HasValue());
        OperationContext Context; Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        QElapsedTimer Timer; Timer.start();
        QVERIFY(!download(*Process.Value(), "hang", Directory.filePath("out"), Context).HasValue());
        QVERIFY(Timer.elapsed() >= 10300 && Timer.elapsed() < 14000);
        QVERIFY(Process.Value()->Snapshot().forcedTermination_);
    }
    void ansiOnly()
    {
        QTemporaryDir Directory, Cache;
        auto Process = start(Directory, PluginFormat::Wfx, false, true, {}, true); QVERIFY(Process.HasValue());
        auto Store = MakeNativeContentStore(Cache.path().toStdString()); QVERIFY(Store.HasValue());
        auto Provider = MakeHostedWfxProvider(Process.Value(), {"ansi"}, Store.Value(), false); QVERIFY(Provider.HasValue());
        auto Path = Provider.Value().root_; Path.root_ += "ansi.txt";
        auto Entry = Provider.Value().reader_->Resolve(Path, {}).get(); QVERIFY(Entry.HasValue());
        QVERIFY(Provider.Value().reader_->OpenRead(Entry.Value().id_, {}).get().HasValue());
        OperationContext Context;
        Context.interactionPrompt_ = [](const ProviderInteractionRequest&, const OperationContext&) -> Result<ProviderInteractionReply> {
            return ProviderInteractionReply{true, Password("answer")};
        };
        auto Reply = Process.Value()->DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\ask"}}, Context);
        QVERIFY(Reply.HasValue());
        auto Long = download(*Process.Value(), QString(259, 'a'), Directory.filePath("out"));
        QVERIFY(!Long.HasValue()); QCOMPARE(Long.Failure().code_, std::string("host-wfx-ansi-path"));
    }
    void transferResults()
    {
        QTemporaryDir Directory;
        auto Process = start(Directory, PluginFormat::Wfx); QVERIFY(Process.HasValue());
        const char* Expected[]{"", "exists", "not-found", "read-error", "write-error", "cancelled", "unsupported", "resume-allowed"};
        for (int Code = 0; Code < 8; ++Code) {
            auto Reply = download(*Process.Value(), "code" + QString::number(Code), Directory.filePath("out"));
            QCOMPARE(Reply.HasValue(), Code == 0);
            if (Code) QCOMPARE(Reply.Failure().code_, std::string("host-wfx-") + Expected[Code]);
        }
        auto Move = download(*Process.Value(), "hello.txt", Directory.filePath("out"), {}, 4);
        QVERIFY(!Move.HasValue()); QCOMPARE(Move.Failure().category_, ErrorCategory::AccessDenied);
    }
    void login()
    {
        QTemporaryDir Directory;
        auto Process = start(Directory, PluginFormat::Wfx); QVERIFY(Process.HasValue());
        OperationContext Context; int Asked = 0;
        std::string Saved;
        Context.interactionPrompt_ = [&](const ProviderInteractionRequest& Query, const OperationContext&) -> Result<ProviderInteractionReply> {
            if (Query.kind_ == ProviderInteractionKind::WfxRequest && Query.type_ == 2) {
                ++Asked; return ProviderInteractionReply{true, Password("answer")};
            }
            if (Query.kind_ == ProviderInteractionKind::WfxCrypt && Query.subject_ == "test" && Query.plugin_.starts_with("hc.test.data:")) {
                if (Query.type_ == 3) return ProviderInteractionReply{!Saved.empty(), Password(Saved)};
                if (Query.type_ == 1) { Saved = Query.initial_; return ProviderInteractionReply{true, Password{}}; }
            }
            return ProviderInteractionReply{false, Password{}};
        };
        for (int I = 0; I < 2; ++I)
            QVERIFY(Process.Value()->DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\login"}}, Context).HasValue());
        QCOMPARE(Asked, 1);
    }
    void moveSafety_data()
    {
        QTest::addColumn<QString>("Stage");
        for (auto Name : {"before", "during", "after", "abort", "killed", "rename", "partial"}) QTest::newRow(Name) << QString(Name);
    }
    void moveSafety()
    {
        QFETCH(QString, Stage);
        QTemporaryDir Directory, Cache, Local;
        auto Process = start(Directory, PluginFormat::Wfx, true); QVERIFY(Process.HasValue());
        auto Store = MakeNativeContentStore(Cache.path().toStdString()); QVERIFY(Store.HasValue());
        auto Provider = MakeHostedWfxProvider(Process.Value(), {"direct"}, Store.Value(), true); QVERIFY(Provider.HasValue());
        const auto& Remote = Provider.Value();
        auto Path = Remote.root_; Path.root_ += (Stage + ".bin").toStdString();
        const std::string Data = "hello from WFX";
        auto Seed = Remote.writer_->BeginWrite(Path, {}, {}); QVERIFY(Seed.HasValue());
        QVERIFY(Seed.Value()->Append(std::as_bytes(std::span(Data)), {}).HasValue());
        QVERIFY(Seed.Value()->Commit({}).HasValue());
        auto Item = Remote.reader_->Resolve(Path, {}).get(); QVERIFY(Item.HasValue());
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        const Locator Target{LocatorKind::Local, Local.filePath("out").toStdString()};
        OperationContext Context; Context.providerMove_ = true; Context.expectedWriteBytes_ = Data.size();
        auto Prepared = Remote.reader_->PrepareContent(Item.Value().id_, Context).get();
        QVERIFY(Prepared.HasValue() && Prepared.Value() && Prepared.Value()->providerMove_);
        Context.producingContent_ = Context.copyToNewStage_ = true;
        Context.copyResumeSource_ = Prepared.Value()->resume_;
        auto Session = Writer->BeginCopy(Target, {}, {}, Context); QVERIFY(Session.HasValue());
        QVERIFY(Session.Value()->ConfigureCopy(Item.Value(), {}, Context).HasValue());
        if (Stage == "killed") Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        auto Produced = Session.Value()->ProduceContent(*Prepared.Value(), Context);
        if (Stage == "rename") {
            QVERIFY(Produced.HasValue());
            QVERIFY(QDir().mkdir(Local.filePath("out")));
            QVERIFY(!Session.Value()->Commit(Context).HasValue());
        } else QVERIFY(!Produced.HasValue());
        auto Cleaned = Session.Value()->Abort();
        if (Stage == "before" || Stage == "during" || Stage == "partial") {
            QVERIFY(Remote.reader_->Resolve(Path, {}).get().HasValue());
            if (Stage != "partial") return;
            Context.interactionPrompt_ = [](const ProviderInteractionRequest& Query, const OperationContext&) -> Result<ProviderInteractionReply> {
                return ProviderInteractionReply{Query.kind_ == ProviderInteractionKind::WfxResume, Password{}};
            };
            auto Next = Writer->BeginCopy(Target, {}, {}, Context); QVERIFY(Next.HasValue());
            QVERIFY(Next.Value()->ConfigureCopy(Item.Value(), {}, Context).HasValue());
            auto Resumed = Next.Value()->ProduceContent(*Prepared.Value(), Context);
            QVERIFY2(Resumed.HasValue(), Resumed.HasValue() ? "" : Resumed.Failure().code_.c_str());
            QVERIFY(Next.Value()->Commit(Context).HasValue());
        } else {
            QVERIFY(!Cleaned.HasValue());
            QCOMPARE(Cleaned.Failure().code_, std::string("wfx-preserved-stage"));
            if (Stage == "killed") QVERIFY(Process.Value()->Snapshot().forcedTermination_);
            else QVERIFY(!Remote.reader_->Resolve(Path, {}).get().HasValue());
        }
        QFile Kept(Stage == "partial" ? Local.filePath("out") : QString::fromStdString(Cleaned.Failure().nativePath_));
        QVERIFY(Kept.open(QIODevice::ReadOnly)); QCOMPARE(Kept.readAll(), QByteArray::fromStdString(Data));
    }
    void sizeProgressAndLateCallback()
    {
        QTemporaryDir Directory;
        HostLimits Limits; Limits.noProgressMs_ = 500;
        auto Process = start(Directory, PluginFormat::Wfx, false, true, Limits); QVERIFY(Process.HasValue());
        OperationContext Context; int Prompts = 0;
        Context.interactionPrompt_ = [&](const ProviderInteractionRequest&, const OperationContext&) -> Result<ProviderInteractionReply> {
            ++Prompts; return ProviderInteractionReply{false, Password{}};
        };
        QVERIFY(Process.Value()->DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\late"}}, Context).HasValue());
        QTest::qWait(180);
        bool Progress = false, Silent = false;
        Context.reportProgress_ = [&](const OperationContext::Progress& Event) {
            Progress |= Event.bytesDone_ > 0 && Event.bytesDone_ < 14;
            Silent |= Event.currentItem_ == "wfx-no-progress";
        };
        QVERIFY(download(*Process.Value(), "growth", Directory.filePath("out"), Context).HasValue());
        QCOMPARE(Prompts, 0); QVERIFY(Progress); QVERIFY(!Silent);
    }
    void directTransfer_data()
    {
        QTest::addColumn<bool>("Upload");
        QTest::addColumn<bool>("Move");
        QTest::addColumn<bool>("Verify");
        for (bool Upload : {false, true}) for (bool Move : {false, true})
            QTest::newRow(Upload ? Move ? "upload-move" : "upload" : Move ? "download-move" : "download") << Upload << Move << false;
        QTest::newRow("verified-upload-move") << true << true << true;
        QTest::newRow("verified-download-move") << false << true << true;
    }
    void directTransfer()
    {
        QFETCH(bool, Upload); QFETCH(bool, Move); QFETCH(bool, Verify);
        QTemporaryDir Directory, Cache, Local;
        auto Process = start(Directory, PluginFormat::Wfx, true); QVERIFY(Process.HasValue());
        auto Store = MakeNativeContentStore(Cache.path().toStdString()); QVERIFY(Store.HasValue());
        auto Provider = MakeHostedWfxProvider(Process.Value(), {"direct"}, Store.Value(), true); QVERIFY(Provider.HasValue());
        const auto& Remote = Provider.Value();
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        const Locator Folder{LocatorKind::Local, Local.path().toStdString()};
        const auto FilePath = Local.filePath(Upload ? "send.txt" : "hello.txt");
        const Locator File{LocatorKind::Local, FilePath.toStdString()};
        auto Path = Remote.root_; Path.root_ += Upload ? "send.txt" : "hello.txt";
        if (Upload) {
            QFile Source(FilePath); QVERIFY(Source.open(QIODevice::WriteOnly)); Source.write("hello from WFX");
        }
        auto SourceReader = Upload ? Reader : Remote.reader_;
        auto Source = SourceReader->Resolve(Upload ? File : Path, {}).get(); QVERIFY(Source.HasValue());
        FileOperationRequest Request;
        Request.copyOptions_.verify_ = Verify;
        Request.operation_ = Move ? FileOperation::Move : FileOperation::Copy;
        Request.sources_ = {{Source.Value(), SourceReader, Upload ? Writer : Remote.writer_}};
        Request.destination_ = Upload ? Remote.root_ : Folder;
        Request.destinationWriter_ = Upload ? Remote.writer_ : Writer;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Started = SubmitFileOperation(Scheduler, std::move(Request)); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(12)) == std::future_status::ready);
        const auto Done = Started.Value().completion_.get();
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "transfer");
        QCOMPARE(QFileInfo::exists(FilePath), !(Upload && Move));
        QCOMPARE(Remote.reader_->Resolve(Path, {}).get().HasValue(), Upload || !Move);
        if (!Upload) {
            QFile Output(FilePath); QVERIFY(Output.open(QIODevice::ReadOnly)); QCOMPARE(Output.readAll(), QByteArray("hello from WFX"));
            if (!Verify) QVERIFY(QDir(Cache.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
        }
    }
    void jobResumeQuestion()
    {
        QTemporaryDir Directory, Cache, Local;
        auto Process = start(Directory, PluginFormat::Wfx, true); QVERIFY(Process.HasValue());
        auto Store = MakeNativeContentStore(Cache.path().toStdString()); QVERIFY(Store.HasValue());
        auto Remote = MakeHostedWfxProvider(Process.Value(), {"direct"}, Store.Value(), true); QVERIFY(Remote.HasValue());
        auto Path = Remote.Value().root_; Path.root_ += "partial.bin";
        auto Seed = Remote.Value().writer_->BeginWrite(Path, {}, {}); QVERIFY(Seed.HasValue());
        const std::string Original = "hello from WFX";
        QVERIFY(Seed.Value()->Append(std::as_bytes(std::span(Original)), {}).HasValue());
        QVERIFY(Seed.Value()->Commit({}).HasValue());
        auto Source = Remote.Value().reader_->Resolve(Path, {}).get(); QVERIFY(Source.HasValue());
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        FileOperationRequest Request;
        Request.operation_ = FileOperation::Copy;
        Request.sources_ = {{Source.Value(), Remote.Value().reader_, Remote.Value().writer_}};
        Request.destination_ = {LocatorKind::Local, Local.path().toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        OperationContext Context; Context.providerInteractions_ = true;
        auto First = SubmitFileOperation(Scheduler, Request, Context); QVERIFY(First.HasValue());
        QVERIFY(First.Value().completion_.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
        auto Interrupted = First.Value().completion_.get();
        QVERIFY(Interrupted.snapshot_.state_ != JobState::Completed);
        QVERIFY(!Interrupted.cleanupErrors_.empty());
        QCOMPARE(Interrupted.cleanupErrors_.front().code_, std::string("wfx-preserved-stage"));
        auto Second = SubmitFileOperation(Scheduler, Request, Context); QVERIFY(Second.HasValue());
        const auto Id = Second.Value().id_;
        QTRY_VERIFY_WITH_TIMEOUT(Scheduler.Snapshot(Id).Value().interaction_.has_value(), 5000);
        auto Prompt = *Scheduler.Snapshot(Id).Value().interaction_;
        QVERIFY(Prompt.provider_ && Prompt.provider_->kind_ == ProviderInteractionKind::WfxResume);
        QVERIFY(Prompt.source_.empty() && Prompt.destination_.empty());
        QVERIFY(Scheduler.Reply(Id, {Prompt.id_, InteractionChoice::Confirm, {}}).HasValue());
        QVERIFY(Second.Value().completion_.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
        const auto Done = Second.Value().completion_.get();
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "resume");
        QFile Output(Local.filePath("partial.bin")); QVERIFY(Output.open(QIODevice::ReadOnly));
        QCOMPARE(Output.readAll(), QByteArray::fromStdString(Original));
    }
    void verifiedMismatchKeepsSource()
    {
        QTemporaryDir Directory, Cache, Local;
        auto Process = start(Directory, PluginFormat::Wfx, true); QVERIFY(Process.HasValue());
        auto Store = MakeNativeContentStore(Cache.path().toStdString()); QVERIFY(Store.HasValue());
        auto Remote = MakeHostedWfxProvider(Process.Value(), {"direct"}, Store.Value(), true); QVERIFY(Remote.HasValue());
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        QFile File(Local.filePath("corrupt.bin")); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("original"); File.close();
        auto Source = Reader->Resolve({LocatorKind::Local, File.fileName().toStdString()}, {}).get(); QVERIFY(Source.HasValue());
        FileOperationRequest Request;
        Request.copyOptions_.verify_ = true;
        Request.operation_ = FileOperation::Move;
        Request.sources_ = {{Source.Value(), Reader, Writer}};
        Request.destination_ = Remote.Value().root_; Request.destinationWriter_ = Remote.Value().writer_;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Started = SubmitFileOperation(Scheduler, std::move(Request)); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(12)) == std::future_status::ready);
        const auto Done = Started.Value().completion_.get();
        QCOMPARE(Done.snapshot_.state_, JobState::Failed);
        QVERIFY(Done.snapshot_.error_);
        QCOMPARE(Done.snapshot_.error_->code_, std::string("copy-verification-mismatch"));
        QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), QByteArray("original"));
    }
    void resumePayload()
    {
        QTemporaryDir Directory, Cache, Local;
        auto Process = start(Directory, PluginFormat::Wfx, true); QVERIFY(Process.HasValue());
        auto Store = MakeNativeContentStore(Cache.path().toStdString()); QVERIFY(Store.HasValue());
        auto Provider = MakeHostedWfxProvider(Process.Value(), {"direct"}, Store.Value(), true); QVERIFY(Provider.HasValue());
        const auto& Remote = Provider.Value();
        auto Path = Remote.root_; Path.root_ += "hello.txt";
        auto Item = Remote.reader_->Resolve(Path, {}).get(); QVERIFY(Item.HasValue());
        auto Prepared = Remote.reader_->PrepareContent(Item.Value().id_, {}).get();
        QVERIFY(Prepared.HasValue() && Prepared.Value() && Prepared.Value()->resume_);
        const auto Name = Local.filePath("part");
        QFile File(Name); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("hello"); File.close();
        OperationContext Context; int Prompts = 0;
        Context.interactionPrompt_ = [&](const ProviderInteractionRequest& Ask, const OperationContext&) -> Result<ProviderInteractionReply> {
            if (Ask.kind_ == ProviderInteractionKind::WfxResume) ++Prompts;
            return ProviderInteractionReply{true, Password{}};
        };
        QVERIFY(Prepared.Value()->produce_(Name.toStdString(), Context).HasValue()); QCOMPARE(Prompts, 1);
        QVERIFY(File.open(QIODevice::ReadOnly));
        QCOMPARE(QCryptographicHash::hash(File.readAll(), QCryptographicHash::Sha256),
            QCryptographicHash::hash("hello from WFX", QCryptographicHash::Sha256));
        auto Count = Remote.root_; Count.root_ += "resume\\bytes";
        auto Sent = Remote.reader_->Resolve(Count, {}).get(); QVERIFY(Sent.HasValue()); QCOMPARE(Sent.Value().size_, 9u);
        auto Child = Remote.root_; Child.root_ += "folder\\child.txt";
        auto Entry = Remote.reader_->Resolve(Child, {}).get(); QVERIFY(Entry.HasValue());
        QCOMPARE(Entry.Value().modifiedUtcMs_, 0); QCOMPARE(Entry.Value().hints_.at("unixMode"), std::string("420"));
    }
    void compatibilityPackage()
    {
        const auto ManifestPath = qEnvironmentVariable("HC_DATA_MANIFEST");
        if (ManifestPath.isEmpty()) QSKIP("Set HC_DATA_MANIFEST for an explicitly selected official SDK sample");
        auto Inspected = InspectManifestFile(ManifestPath); QVERIFY2(Inspected.HasValue(), Inspected.HasValue() ? "" : Inspected.Failure().code_.c_str());
        PluginApproval Approval{Inspected.Value().manifest_, true, false, Inspected.Value().manifest_.permissions_}; QTemporaryDir Directory, Cache;
        auto Started = PluginProcess::Start(QCoreApplication::applicationDirPath() + "/hc-plugin-host-x64.exe", ManifestPath, Approval, {}, {}, Directory.filePath("sample.ini"));
        QVERIFY2(Started.HasValue(), Started.HasValue() ? "" : Started.Failure().code_.c_str());
        auto Process = std::shared_ptr<PluginProcess>(std::move(Started.Value())); auto Probe = Process->Probe(); QVERIFY(Probe.HasValue()); qInfo() << Probe.Value();
        const auto FilePath = Directory.filePath("source.txt"); QFile File(FilePath); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("official SDK sample content"); File.close();
        if (Approval.reviewed_.format_ == PluginFormat::Wfx)
        {
            auto Store = MakeNativeContentStore(Cache.path().toStdString()); QVERIFY(Store.HasValue());
            auto Provider = MakeHostedWfxProvider(Process, {"official"}, Store.Value(), true); QVERIFY(Provider.HasValue());
            if (Approval.reviewed_.id_ == "hc.compat.official-wfx" && Probe.Value().contains("serverCopy")) {
                const auto Get = [&](const char* Action) {
                    return Process->DataCall(WireKind::MetadataQuery, {{"action", Action}});
                };
                auto Root = Get("root"); QVERIFY(Root.HasValue());
                QCOMPARE(Root.Value()["name"].toString(), QString("HC SDK Drives"));
                auto Links = Get("links"); QVERIFY(Links.HasValue() && Links.Value()["local"].toBool());
                auto Fields = Get("fields"); QVERIFY(Fields.HasValue() && !Fields.Value()["fields"].toArray().isEmpty());
                auto View = Get("view"); QVERIFY(View.HasValue() && View.Value()["headers"].toString().contains("fs-size"));
                QCOMPARE(Process->WfxBackgroundFlags(), 0);
            }
            auto RootCursor = Provider.Value().reader_->Enumerate(Provider.Value().root_, {}).get(); QVERIFY(RootCursor.HasValue());
            auto Roots = RootCursor.Value()->Next(256, {}).get(); QVERIFY(Roots.HasValue()); QVERIFY(!Roots.Value().entries_.empty());
            auto At = Provider.Value().root_; At.root_ += QDir::toNativeSeparators(FilePath).toStdString();
            auto Entry = Provider.Value().reader_->Resolve(At, {}).get(); QVERIFY2(Entry.HasValue(), Entry.HasValue() ? "" : Entry.Failure().code_.c_str());
            auto Stream = Provider.Value().reader_->OpenRead(Entry.Value().id_, {}).get(); QVERIFY2(Stream.HasValue(), Stream.HasValue() ? "" : Stream.Failure().code_.c_str());
            auto Read = Stream.Value()->Read(1024, {}).get(); QVERIFY(Read.HasValue()); QCOMPARE(Read.Value().bytes_.size(), 27u);
            auto Target = Provider.Value().root_; Target.root_ += QDir::toNativeSeparators(Directory.filePath("written.txt")).toStdString();
            auto Write = Provider.Value().writer_->BeginWrite(Target, {}, {}); QVERIFY(Write.HasValue());
            const std::string Data = "official WFX write"; QVERIFY(Write.Value()->Append(std::as_bytes(std::span(Data)), {}).HasValue());
            auto Commit = Write.Value()->Commit({}); QVERIFY2(Commit.HasValue(), Commit.HasValue() ? "" : Commit.Failure().code_.c_str());
            QVERIFY(Write.Value()->Abort().HasValue()); QVERIFY(Write.Value()->Abort().HasValue());
            auto Written = Provider.Value().reader_->Resolve(Target, {}).get(); QVERIFY(Written.HasValue()); QCOMPARE(Written.Value().size_, Data.size());
            QVERIFY(Provider.Value().writer_->Remove(Written.Value(), {}).HasValue()); QVERIFY(!QFileInfo::exists(Directory.filePath("written.txt")));
        }
        else
        {
            auto Materializer = MakeNativeMaterializer(Cache.path().toStdString()); QVERIFY(Materializer.HasValue());
            auto Provider = MakeHostedWdxProvider(Process, Materializer.Value()); QVERIFY(Provider.HasValue());
            auto Reader = MakeNativeReadProvider(LocatorKind::Local); auto Entry = Reader->Resolve({LocatorKind::Local, FilePath.toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
            auto Source = std::make_shared<ProviderContentSource>(Reader, Entry.Value());
            auto Fields = Provider.Value()->Fields({}).get(); QVERIFY2(Fields.HasValue(), Fields.HasValue() ? "" : Fields.Failure().code_.c_str()); QVERIFY(!Fields.Value().empty());
            unsigned Values = 0;
            for (const auto& Field : Fields.Value())
            {
                const auto Value = Provider.Value()->Query(Source, {Field.index_, 0, true}, {}).get();
                // The official RAW+JPG field deliberately reports ft_fileerror
                // for a text fixture. Other field errors remain failures.
                if (Field.index_ == 25 && !Value.HasValue())
                { QCOMPARE(Value.Failure().code_, std::string("host-wdx-value--2")); qInfo() << "RAW+JPG: expected ft_fileerror for text"; continue; }
                QVERIFY2(Value.HasValue(), Value.HasValue() ? "" : Value.Failure().code_.c_str());
                if (Value.Value().status_ == MetadataStatus::Value) ++Values;
                if (Field.index_ == 0) QCOMPARE(std::get<std::string>(Value.Value().value_), std::string("source.txt"));
                qInfo() << QString::fromStdString(Field.name_) << "status" << int(Value.Value().status_);
            }
            QVERIFY(Values > 0);
        }
        Process->Close(); QVERIFY(!Process->Snapshot().forcedTermination_);
    }
    void journalRecoveryAndHostFailure()
    {
        QTemporaryDir Directory, History; auto Process = start(Directory, PluginFormat::Wfx); QVERIFY(Process.HasValue());
        auto Journal = MakeFileJobJournal(History.path());
        class FaultTask final : public IJobTask
        {
        public:
            explicit FaultTask(std::shared_ptr<PluginProcess> Process) : process_(std::move(Process)) {}
            JobStep Advance(JobStepContext Context) override
            {
                auto Reply = process_->DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\crash"}}, Context.operation_);
                JobStep Step{JobState::Failed}; Step.error_ = Reply.HasValue() ? Error{ErrorCategory::Internal, "expected-crash"} : Reply.Failure(); return Step;
            }
            std::vector<Error> Finalize(JobState) override { process_->Close(); return {}; }
        private:
            std::shared_ptr<PluginProcess> process_;
        };
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1, 16, Journal);
        auto Submitted = Scheduler.Submit({}, std::make_unique<FaultTask>(Process.Value())); QVERIFY(Submitted.HasValue());
        auto Done = Submitted.Value().completion_.get(); QCOMPARE(Done.snapshot_.state_, JobState::Failed); QVERIFY(!Process.Value()->Snapshot().running_);
        auto Recovered = Journal->Recover(); QVERIFY(Recovered.HasValue()); QCOMPARE(Recovered.Value().size(), 1u);
        QCOMPARE(Recovered.Value()[0].snapshot_.error_->code_, Done.snapshot_.error_->code_);
        JobResult Interrupted; Interrupted.snapshot_.id_ = "hc-job-interrupted"; Interrupted.snapshot_.state_ = JobState::Committing;
        Interrupted.items_.push_back({"destination", ItemOutcome::Status::Completed, {}, true, false});
        QVERIFY(Journal->Checkpoint(Interrupted).HasValue()); Recovered = Journal->Recover(); QVERIFY(Recovered.HasValue());
        auto Found = std::ranges::find_if(Recovered.Value(), [](const auto& Item) { return Item.snapshot_.id_ == "hc-job-interrupted"; }); QVERIFY(Found != Recovered.Value().end());
        QCOMPARE(Found->snapshot_.error_->code_, std::string("job-interrupted")); QVERIFY(Found->items_[0].destinationCommitted_); QVERIFY(!Found->items_[0].sourceRemoved_);
        QVERIFY(Journal->Forget("hc-job-interrupted").HasValue()); QCOMPARE(Journal->Recover().Value().size(), 1u);
        QFile Bad(History.filePath("hc-job-bad.json")); QVERIFY(Bad.open(QIODevice::WriteOnly)); Bad.write("{"); Bad.close(); QVERIFY(!Journal->Recover().HasValue());
    }
    void journalFailurePreventsExecution()
    {
        QTemporaryDir Directory; QFile Block(Directory.filePath("file")); QVERIFY(Block.open(QIODevice::WriteOnly)); Block.close();
        auto Journal = MakeFileJobJournal(Block.fileName()); bool Executed = false;
        class Task final : public IJobTask
        {
        public:
            explicit Task(bool& Executed) : executed_(Executed) {}
            JobStep Advance(JobStepContext) override { executed_ = true; return {JobState::Completed}; }
            std::vector<Error> Finalize(JobState) override { return {}; }
        private:
            bool& executed_;
        };
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1, 16, Journal);
        auto Submitted = Scheduler.Submit({}, std::make_unique<Task>(Executed)); QVERIFY(Submitted.HasValue());
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Failed); QVERIFY(!Executed);
    }
    void dependencyPinning()
    {
        QTemporaryDir Directory; auto Initial = start(Directory, PluginFormat::Wfx); QVERIFY(Initial.HasValue()); Initial.Value()->Close();
        QFile Json(Directory.filePath("plugin.json")); QVERIFY(Json.open(QIODevice::ReadOnly)); auto Parsed = ParseManifest(Json.readAll()); Json.close(); QVERIFY(Parsed.HasValue());
        const auto Dependency = Directory.filePath("helper.dll"); QVERIFY(QFile::copy(Directory.filePath("data.dll"), Dependency));
        QCOMPARE(InspectManifestFile(Json.fileName()).Failure().code_, std::string("plugin-unreviewed-adjacent-dll"));
        Parsed.Value().dependencies_["helper.dll"] = Parsed.Value().sha256_; QVERIFY(Json.open(QIODevice::WriteOnly)); Json.write(EncodeManifest(Parsed.Value())); Json.close();
        PluginApproval Approval{Parsed.Value(), true, false, Parsed.Value().permissions_};
        auto Process = PluginProcess::Start(QCoreApplication::applicationDirPath() + "/hc-plugin-host-x64.exe", Json.fileName(), Approval); QVERIFY2(Process.HasValue(), Process.HasValue() ? "" : Process.Failure().code_.c_str());
        QFile Change(Dependency); QVERIFY(!Change.open(QIODevice::WriteOnly)); Process.Value()->Close();
        QVERIFY(Change.open(QIODevice::Append)); Change.write("changed"); Change.close();
        QCOMPARE(InspectManifestFile(Json.fileName()).Failure().code_, std::string("plugin-binary-hash-mismatch"));
        Parsed.Value().dependencies_["../outside.dll"] = Parsed.Value().sha256_; QVERIFY(!Validate(Parsed.Value()).HasValue());
    }
    void storageReadWrite()
    {
        QTemporaryDir Directory, Cache; auto Process = start(Directory, PluginFormat::Wfx, true); QVERIFY2(Process.HasValue(), Process.HasValue() ? "" : Process.Failure().code_.c_str());
        auto Store = MakeNativeContentStore(Cache.path().toStdString()); QVERIFY(Store.HasValue());
        auto Provider = MakeHostedWfxProvider(Process.Value(), {"fixture"}, Store.Value(), true); QVERIFY(Provider.HasValue());
        const auto Root = Provider.Value().root_; QCOMPARE(ParseLocator(Serialize(Root)).Value(), Root);
        auto Cursor = Provider.Value().reader_->Enumerate(Root, {}).get(); QVERIFY(Cursor.HasValue());
        std::vector<EntrySnapshot> Entries;
        for (;;) { auto Page = Cursor.Value()->Next(1, {}).get(); QVERIFY(Page.HasValue()); QVERIFY(Page.Value().entries_.size() <= 1); for (auto& Item : Page.Value().entries_) Entries.push_back(Item); if (Page.Value().end_) break; }
        QCOMPARE(Entries.size(), 3u);
        auto At = Root; At.root_ += "hello.txt"; auto Entry = Provider.Value().reader_->Resolve(At, {}).get(); QVERIFY(Entry.HasValue());
        auto Stream = Provider.Value().reader_->OpenRead(Entry.Value().id_, {}).get(); QVERIFY2(Stream.HasValue(), Stream.HasValue() ? "" : Stream.Failure().code_.c_str());
        auto Read = Stream.Value()->Read(5, {}).get(); QVERIFY(Read.HasValue()); QCOMPARE(Read.Value().bytes_.size(), 5u); QVERIFY(!Read.Value().eof_);
        QVERIFY(Stream.Value()->Seek(0, {}).get().HasValue()); Read = Stream.Value()->Read(1024, {}).get(); QVERIFY(Read.HasValue()); QVERIFY(Read.Value().eof_);
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(Read.Value().bytes_.data()), Read.Value().bytes_.size()), QByteArray("hello from WFX"));
        auto New = Root; New.root_ += "new.txt"; auto Session = Provider.Value().writer_->BeginWrite(New, {}, {}); QVERIFY(Session.HasValue());
        const std::string Bytes = "written"; QVERIFY(Session.Value()->Append(std::as_bytes(std::span(Bytes)), {}).HasValue()); auto Committed = Session.Value()->Commit({}); QVERIFY2(Committed.HasValue(), Committed.HasValue() ? "" : Committed.Failure().code_.c_str());
        auto Written = Provider.Value().reader_->Resolve(New, {}).get(); QVERIFY(Written.HasValue()); QCOMPARE(Written.Value().size_, 7u);
        auto To = Root; To.root_ += "renamed.txt"; QVERIFY(Provider.Value().writer_->Rename(Written.Value(), To, {}).HasValue());
        auto Renamed = Provider.Value().reader_->Resolve(To, {}).get(); QVERIFY(Renamed.HasValue()); QVERIFY(Provider.Value().writer_->Remove(Renamed.Value(), {}).HasValue());
        QCOMPARE(Provider.Value().reader_->Resolve(To, {}).get().Failure().category_, ErrorCategory::NotFound);
        At.root_ = Root.root_ + "..\\outside"; QVERIFY(!Provider.Value().reader_->Resolve(At, {}).get().HasValue());
        auto Stale = Entry.Value().id_; Stale.revision_ = ResourceRevision{"changed"}; QCOMPARE(Provider.Value().reader_->OpenRead(Stale, {}).get().Failure().category_, ErrorCategory::StaleRevision);
        std::stop_source Stop; Stop.request_stop(); OperationContext Context; Context.stopToken_ = Stop.get_token(); QCOMPARE(Cursor.Value()->Next(1, Context).get().Failure().category_, ErrorCategory::Cancelled);
    }
    void r9CreateThroughHostedWfx()
    {
        QTemporaryDir Directory, Cache, History; auto Process = start(Directory,PluginFormat::Wfx,true); QVERIFY(Process.HasValue());
        auto Store = MakeNativeContentStore(Cache.path().toStdString()); QVERIFY(Store.HasValue());
        auto Provider = MakeHostedWfxProvider(Process.Value(),{"r9-fixture"},Store.Value(),true); QVERIFY(Provider.HasValue());
        auto Journal = MakeFileJobJournal(History.path());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(),1,32,Journal);
        auto Prepared = hc::filetools::PrepareCreate(Provider.Value().writer_,Provider.Value().root_,"새 문서.json",6,true); QVERIFY(Prepared.HasValue());
        auto Started = Scheduler.Submit(std::move(Prepared.Value().request_),std::move(Prepared.Value().task_)); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get(); QVERIFY2(Result.snapshot_.state_==JobState::Completed,Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "missing error");
        auto Target = Provider.Value().root_; Target.root_ += "새 문서.json";
        auto Entry = Provider.Value().reader_->Resolve(Target,{}).get(); QVERIFY(Entry.HasValue());
        auto Stream = Provider.Value().reader_->OpenRead(Entry.Value().id_,{}).get(); QVERIFY(Stream.HasValue()); auto Read = Stream.Value()->Read(1024,{}).get(); QVERIFY(Read.HasValue());
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(Read.Value().bytes_.data()),Read.Value().bytes_.size()),QByteArray::fromHex("efbbbf")+hc::filetools::Templates()[6].text_.toUtf8());
        auto Again = hc::filetools::PrepareCreate(Provider.Value().writer_,Provider.Value().root_,"새 문서.json",0,false); QVERIFY(Again.HasValue());
        Started = Scheduler.Submit(std::move(Again.Value().request_),std::move(Again.Value().task_)); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(10))==std::future_status::ready); QCOMPARE(Started.Value().completion_.get().snapshot_.state_,JobState::Failed);
        auto Recovered = Journal->Recover(); QVERIFY(Recovered.HasValue()); QCOMPARE(Recovered.Value().size(),std::size_t(2));
        QVERIFY(Provider.Value().writer_->Remove(Entry.Value(),{}).HasValue());
    }
    void permissions()
    {
        QTemporaryDir NoWrite;
        auto ReadOnly=start(NoWrite,PluginFormat::Wfx);QVERIFY(ReadOnly.HasValue());
        for(auto Verb:{"open","properties","chmod 755","quote pwd"}){
            auto R=ReadOnly.Value()->DataCall(WireKind::StorageMutate,{{"action","execute"},{"verb",Verb},{"path","\\hello.txt"}});
            QVERIFY(!R.HasValue() && R.Failure().category_==ErrorCategory::AccessDenied);
        }
        QTemporaryDir Denied; QCOMPARE(start(Denied, PluginFormat::Wfx, false, false).Failure().category_, ErrorCategory::AccessDenied);
        QTemporaryDir Directory; auto Process = start(Directory, PluginFormat::Wfx); QVERIFY(Process.HasValue());
        auto Reply = Process.Value()->DataCall(WireKind::StorageMutate, {{"action", "delete"}, {"path", "\\hello.txt"}});
        QVERIFY(!Reply.HasValue()); QCOMPARE(Reply.Failure().category_, ErrorCategory::AccessDenied);
    }
    void metadata_data() { QTest::addColumn<bool>("LongPath"); QTest::newRow("short") << false; QTest::newRow("over-1024") << true; }
    void metadata()
    {
        QFETCH(bool, LongPath);
        QTemporaryDir Directory, Cache; auto Process = start(Directory, PluginFormat::Wdx); QVERIFY2(Process.HasValue(), Process.HasValue() ? "" : Process.Failure().code_.c_str());
        auto Materializer = MakeNativeMaterializer(Cache.path().toStdString()); QVERIFY(Materializer.HasValue());
        auto Provider = MakeHostedWdxProvider(Process.Value(), Materializer.Value()); QVERIFY(Provider.HasValue());
        auto Fields = Provider.Value()->Fields({}).get(); QVERIFY(Fields.HasValue()); QCOMPARE(Fields.Value().size(), 10u);
        QCOMPARE(Fields.Value()[1].units_.size(), 2u); QVERIFY(Fields.Value()[7].units_.empty()); QCOMPARE(Fields.Value()[7].choices_.size(), 2u);
        auto SourceFolder = Directory.path();
        if (LongPath) while (SourceFolder.size() < 1200) SourceFolder += '/' + QString(60, QChar(0xAC00));
        QVERIFY(QDir().mkpath(SourceFolder));
        QFile File(SourceFolder + "/source.txt"); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("metadata"); File.close();
        auto Storage = MakeNativeReadProvider(LocatorKind::Local); auto Entry = Storage->Resolve({LocatorKind::Local, File.fileName().toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
        auto Source = std::make_shared<ProviderContentSource>(Storage, Entry.Value());
        auto Value = Provider.Value()->Query(Source, {0}, {}).get(); QVERIFY2(Value.HasValue(), Value.HasValue() ? "" : Value.Failure().code_.c_str()); QCOMPARE(std::get<std::int64_t>(Value.Value().value_), 9007199254740993LL);
        Value = Provider.Value()->Query(Source, {1, 1}, {}).get(); QVERIFY(Value.HasValue()); QCOMPARE(std::get<double>(Value.Value().value_), 32.5); QCOMPARE(Value.Value().display_, std::string("표시값"));
        Value = Provider.Value()->Query(Source, {8}, {}).get(); QVERIFY(Value.HasValue()); QCOMPARE(Value.Value().status_, MetadataStatus::OnDemand); QCOMPARE(Value.Value().display_, std::string("요청 필요"));
        Value = Provider.Value()->Query(Source, {8, 0, false}, {}).get(); QVERIFY(Value.HasValue()); QCOMPARE(std::get<std::string>(Value.Value().value_), std::string("explicit"));
        Value = Provider.Value()->Query(Source, {3}, {}).get(); QVERIFY(Value.HasValue()); QCOMPARE(std::get<std::string>(Value.Value().value_), std::string("한글 metadata"));
        Value = Provider.Value()->Query(Source, {4}, {}).get(); QVERIFY(Value.HasValue()); QCOMPARE(std::get<std::string>(Value.Value().value_), std::string("2026-09-12"));
        Value = Provider.Value()->Query(Source, {6}, {}).get(); QVERIFY(Value.HasValue()); QCOMPARE(Value.Value().status_, MetadataStatus::Delayed);
        Value = Provider.Value()->Query(Source, {6, 0, false}, {}).get(); QVERIFY(Value.HasValue()); QCOMPARE(std::get<std::string>(Value.Value().value_), std::string("resolved"));
        Value = Provider.Value()->Query(Source, {3, 99}, {}).get(); QVERIFY(!Value.HasValue()); QCOMPARE(Value.Failure().code_, std::string("host-wdx-value-termination"));
        QVERIFY(Process.Value()->Ping().HasValue());
    }
    void faults_data()
    {
        QTest::addColumn<bool>("Wfx"); QTest::addColumn<QString>("Fault");
        for (bool Wfx : {true, false}) for (const auto Fault : {"crash", "hang"}) QTest::newRow((QByteArray(Wfx ? "wfx-" : "wdx-") + Fault).constData()) << Wfx << QString(Fault);
    }
    void faults()
    {
        QFETCH(bool, Wfx); QFETCH(QString, Fault); QTemporaryDir Directory; HostLimits Limits; Limits.requestMs_ = 300; Limits.noProgressMs_ = 300;
        auto Process = start(Directory, Wfx ? PluginFormat::Wfx : PluginFormat::Wdx, false, true, Limits); QVERIFY(Process.HasValue());
        auto Reply = Wfx ? Process.Value()->DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", "\\" + Fault}})
            : Process.Value()->DataCall(WireKind::MetadataQuery, {{"action", "value"}, {"path", Directory.filePath(Fault + ".txt")}, {"field", 0}, {"unit", 0}, {"defer", false}});
        QVERIFY(!Reply.HasValue()); Process.Value()->Close(); QVERIFY(!Process.Value()->Snapshot().running_);
    }
};
QTEST_GUILESS_MAIN(HostedDataTests)
#include "tstHostedData.moc"
