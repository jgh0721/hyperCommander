#include "HyperIndexer/stdafx.h"
#include "UniqueLibs/indexStartup.hpp"
#include "HyperIndexer/segment/segmentFile.hpp"
#include "HyperIndexer/segment/nameIndex.hpp"
#include "HyperIndexer/collect/mftCollector.hpp"
#include "HyperIndexer/collect/mftRecord.hpp"
#include "HyperIndexer/journal/changeJournal.hpp"
#include "HyperIndexer/indexConfig.hpp"
#include "HyperIndexer/indexDataStorage.hpp"
#include "commonLibs/index/compatibilityNames.hpp"
#include "HyperIndexer/service/serviceAccess.hpp"
#include "HyperIndexer/service/connectionQuota.hpp"
#include "HyperIndexer/service/bridgeRegistry.hpp"
#include "commonLibs/index/serviceProtection.hpp"
#include "HyperIndexer/query/searchExpression.hpp"
#include "HyperIndexer/content/contentIndex.hpp"
#include "HyperIndexer/content/hangulTokenizer.hpp"
#include "commonLibs/document/epub/epubArchive.hpp"
#include "UniqueLibs/document/sqlite/sqliteRuntime.hpp"
#include <QElapsedTimer>
#include "UniqueLibs/indexSearchWire.hpp"
#include <QProcess>
#include <QTest>
#include <QTemporaryDir>
#include <QUuid>
#include <future>
#include <sddl.h>

namespace
{
    // 서비스 파이프에 일반 클라이언트로 한 프레임을 보내고 응답 머리글과 본문을 받는다.
    std::optional<std::pair<hc::index::FrameHeader, QByteArray>> ServiceExchange(const QByteArray& Request, int TimeoutMs)
    {
        const auto Pipe = CreateFileW(LR"(\\.\pipe\HyperCommander.Index)", GENERIC_READ | FILE_WRITE_DATA, 0, nullptr, OPEN_EXISTING,
            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (Pipe == INVALID_HANDLE_VALUE) return std::nullopt;
        const auto Close = qScopeGuard([&] { CloseHandle(Pipe); });
        DWORD Done = 0;
        if (!WriteFile(Pipe, Request.constData(), DWORD(Request.size()), &Done, nullptr) || Done != DWORD(Request.size())) return std::nullopt;
        QByteArray Reply;
        QDeadlineTimer Until(TimeoutMs);
        for (;;) {
            DWORD Available = 0;
            if (!PeekNamedPipe(Pipe, nullptr, 0, nullptr, &Available, nullptr)) return std::nullopt;
            if (Available) {
                QByteArray Chunk(Available, Qt::Uninitialized);
                if (!ReadFile(Pipe, Chunk.data(), Available, &Done, nullptr)) return std::nullopt;
                Reply += Chunk.first(Done);
            }
            hc::index::FrameHeader Header{};
            if (Reply.size() >= qsizetype(sizeof(Header))) {
                std::memcpy(&Header, Reply.constData(), sizeof(Header));
                if (Reply.size() >= qsizetype(sizeof(Header) + Header.length_)) return std::pair{Header, Reply.sliced(sizeof(Header), Header.length_)};
            }
            if (Until.hasExpired()) return std::nullopt;
            Sleep(20);
        }
    }
}

class IndexTest final : public QObject
{
    Q_OBJECT
private slots:
    void delayedSearchPage()
    {
        using namespace hc::index;
        QLocalServer Server;
        const auto Pipe = "hc-delayed-page-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(Server.listen(Pipe));
        std::stop_source Stop;
        auto Reply = std::async(std::launch::async, [&] {
            IndexClient::Connection Connection;
            return IndexClient(Pipe).Request(Connection, Message::Query,
                wire::Encode(SearchRequest{"ㅂㄱㅅ", "korean:contains", {}, 0, 1000}), 3000, Stop.get_token());
        });
        QVERIFY(Server.waitForNewConnection(2000));
        auto* Peer = Server.nextPendingConnection();
        QVERIFY(Peer);
        QVERIFY(Peer->bytesAvailable() || Peer->waitForReadyRead(2000));
        Peer->readAll();
        const auto Body = wire::Encode(SearchPage{1, {SearchRow{"C:/보고서.txt", 123, 0, 0}}, 1});
        const auto Bytes = Frame(Message::Query, 1, Final, Body);
        // A cold index can take several cancellation polls both before and during a page.
        QTest::qSleep(150);
        constexpr qsizetype Split = sizeof(FrameHeader) + 1;
        QCOMPARE(Peer->write(Bytes.first(Split)), Split);
        Peer->flush();
        QTest::qSleep(150);
        QCOMPARE(Peer->write(Bytes.sliced(Split)), Bytes.size() - Split);
        Peer->flush();
        const auto Result = Reply.get();
        QVERIFY(Result);
        QCOMPARE(*Result, Body);
    }

    void ntfsRecordBounds()
    {
        using namespace hc::index::ntfs;
        QByteArray Record(1024, char(0));
        std::memcpy(Record.data(), "FILE", 4);
        const auto Put = [&](qsizetype At, auto Value) { std::memcpy(Record.data() + At, &Value, sizeof(Value)); };
        Put(4, quint16(48)); Put(6, quint16(3)); Put(20, quint16(56)); Put(24, quint32(92));
        Put(48, quint16(0xabcd)); Put(50, quint16(1)); Put(52, quint16(2));
        Put(510, quint16(0xabcd)); Put(1022, quint16(0xabcd));
        Put(56, quint32(0x80)); Put(60, quint32(32)); Put(72, quint32(3)); Put(76, quint16(24));
        std::memcpy(Record.data() + 80, "abc", 3); Put(88, UINT32_MAX);
        auto Torn = Record; Torn[1022] = 0;
        QVERIFY(!Fixup(Torn));
        QVERIFY(Fixup(Record));
        QCOMPARE(Field<quint16>(Record, 510), quint16(1));
        QCOMPARE(Field<quint16>(Record, 1022), quint16(2));
        int Seen = 0;
        QVERIFY(Attributes(Record, [&](const Attribute& A) {
            ++Seen;
            return A.type_ == 0x80 && A.resident_ && A.value_ == "abc";
        }));
        QCOMPARE(Seen, 1);
        Put(72, UINT32_MAX);
        QVERIFY(!Attributes(Record, [](const Attribute&) { return true; }));
    }

    void ntfsVolumeFixture()
    {
        using namespace hc::index;
        const auto Root = qEnvironmentVariable("HC_INDEX_NTFS_FIXTURE");
        if (Root.isEmpty()) QSKIP("Requires the managed NTFS test volume");
        QVERIFY(QFileInfo::exists(QDir(Root).filePath("HCIndexFixture/primary.txt")));
        CollectedTree Tree;
        const std::atomic_bool Stop = false;
        QVERIFY(CollectNtfs(Root, ScopeRules({}, false, 1), Tree, Stop));
        QSet<QByteArray> Names;
        QSet<FileKey> Ids;
        for (size_t I = 0; I < Tree.Count(); ++I) {
            const auto Row = Tree.Row(I);
            if (Row.parent_ == VolumeRoot) continue;
            QVERIFY(Row.parent_ < Tree.Count());
            if (Tree.Name(Row.parent_) != "HCIndexFixture") continue;
            Names.insert(Tree.Name(I).toByteArray());
            Ids.insert(Row.id_);
            QCOMPARE(Row.size_, quint64(137));
        }
        QVERIFY(Names.contains("primary.txt"));
        QVERIFY(Names.contains("last-link-31.txt"));
        QCOMPARE(Names.size(), 33);
        QCOMPARE(Ids.size(), 1);
    }

    void serviceQueryFixture()
    {
        using namespace hc::index;
        if (qEnvironmentVariable("HC_INDEX_SERVICE_FIXTURE") != "1") QSKIP("Requires the managed index service");
        IndexClient Client("HyperCommander.Index");
        const auto Query = [&] {
            SearchRequest Request{"hc-access-fixture", "starts", {}};
            const auto Bytes = Client.Request(Message::Query, wire::Encode(Request), 10000);
            return Bytes ? wire::DecodePage(*Bytes) : std::nullopt;
        };
        const auto Expected = qEnvironmentVariable("HC_INDEX_SERVICE_FIXTURE_ADMIN") == "1" ? 2 : 1;
        std::optional<SearchPage> Page;
        QTRY_VERIFY_WITH_TIMEOUT((Page = Query()) && Page->total_ == Expected, 10000);
        QCOMPARE(Page->rows_.size(), Expected);
        IndexClient::Connection Session;
        SearchRequest Request{"hc-access-fixture", "starts", {}, 0, 1};
        const auto Initial = Client.Request(Session, Message::Query, wire::Encode(Request), 5000);
        QVERIFY(Initial);
        const auto Snapshot = wire::DecodePage(*Initial);
        QVERIFY(Snapshot);
        Request.offset_ = 1;
        Request.revision_ = Snapshot->revision_;
        const auto Following = Client.Request(Session, Message::Page, wire::Encode(Request), 5000);
        QVERIFY(Following);
        const auto Tail = wire::DecodePage(*Following);
        QVERIFY(Tail);
        QCOMPARE(Tail->rows_.size(), Expected - 1);
        QStringList Names;
        for (const auto& Row : Page->rows_) Names.append(QFileInfo(Row.path_).fileName());
        QVERIFY(Names.contains("hc-access-fixture-visible.txt"));
        QCOMPARE(Names.contains("hc-access-fixture-hidden.txt"), Expected == 2);
        const auto Root = Page->rows_.front().path_.left(3);
        const auto Private = Client.Request(Message::Folder, (Root + "hc-private").toUtf8(), 5000);
        QCOMPARE(Private.has_value(), Expected == 2);
        if (Private) {
            QByteArrayView Data(*Private);
            quint64 Size;
            QVERIFY(wire::Take(Data, Size) && Data.empty());
            QCOMPARE(Size, quint64(6));
        }
        IndexConfig Config(QDir(QCoreApplication::applicationDirPath()).filePath("HyperIndexer.json"));
        QVERIFY(Config.Load());
        const auto Submit = [&](const QJsonObject& Before) {
            return Client.Request(Message::SetConfig, QJsonDocument(QJsonObject{{"expected", Before}, {"config", Config.Value()}})
                .toJson(QJsonDocument::Compact), 3000).has_value();
        };
        QVERIFY(!Submit({}));
        QCOMPARE(Submit(Config.Value()), Expected == 2);
        if (Expected == 1) QVERIFY(!Client.Request(Message::RebuildVolume, Root.toUtf8(), 1000));
    }

    void accountConnectionQuota()
    {
        hc::index::service::ConnectionQuota Quota;
        const auto Name = (QStringLiteral("\\\\.\\pipe\\hc-quota-") + QUuid::createUuid().toString(QUuid::WithoutBraces)).toStdWString();
        const auto Pipe = CreateNamedPipeW(Name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 512, 512, 0, nullptr);
        QVERIFY(Pipe != INVALID_HANDLE_VALUE);
        const auto Close = qScopeGuard([&] { CloseHandle(Pipe); });
        const auto Peer = CreateFileW(Name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(Peer != INVALID_HANDLE_VALUE);
        const auto ClosePeer = qScopeGuard([&] { CloseHandle(Peer); });
        QVERIFY(ConnectNamedPipe(Pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED);
        const auto Account = Quota.Acquire(Pipe, 1);
        QVERIFY(!Account.isEmpty());
        QVERIFY(Quota.Acquire(Pipe, 1).isEmpty());
        Quota.Release(Account);
        QCOMPARE(Quota.Acquire(Pipe, 1), Account);
        Quota.Release(Account);
    }

    void serviceInstallationBoundary()
    {
        QString Path;
        QCOMPARE(hc::index::service::InstallationFailure("relative", &Path), QStringLiteral("index-service-path"));
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        const auto Reason = hc::index::service::InstallationFailure(Folder.path(), &Path);
        QVERIFY(!Reason.isEmpty());
        QVERIFY(!Path.isEmpty());
    }

    // 위험 동의로 넘길 수 있는 것은 권한·소유자 사유뿐이다. 경로 이름으로 사유를 정하는 대역 검사기를 쓴다.
    void serviceWritableOverride()
    {
        using namespace hc::index::service;
        const Inspector Fake = [](const std::filesystem::path& Path, Check) -> const char* {
            const auto Name = Path.filename().wstring();
            if (Name.find(L"writable") != std::wstring::npos) return "index-service-permissions";
            if (Name.find(L"linked") != std::wstring::npos) return "index-service-reparse";
            if (Name.find(L"foreign") != std::wstring::npos) return "index-service-owner";
            if (Name.find(L"opaque") != std::wstring::npos) return "index-service-dacl";
            return nullptr;
        };
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        const auto Install = [&](const QString& Relative, const QStringList& Files, const QStringList& Folders = {}) {
            const auto Root = Temp.filePath(Relative);
            if (!QDir().mkpath(Root)) return std::filesystem::path{};
            auto Names = Files;
            Names.append("hc-indexd.exe");
            for (const auto& Name : std::as_const(Names))
                if (QFile File(QDir(Root).filePath(Name)); !File.open(QIODevice::WriteOnly)) return std::filesystem::path{};
            for (const auto& Name : Folders) QDir().mkpath(QDir(Root).filePath(Name));
            return NativeInstallRoot(Root);
        };
        QVERIFY(Overridable("index-service-permissions") && Overridable("index-service-owner"));
        QVERIFY(!Overridable("index-service-reparse") && !Overridable("index-service-dacl") && !Overridable("index-service-image")
            && !Overridable(nullptr));

        const auto Clean = Install("clean/install", {"Qt6Core.dll"});
        QVERIFY(!ReportInstallation(Clean, Fake).reason_);

        // A writable DLL: the strict check refuses, the report allows the override and names the file.
        const auto Writable = Install("a/install", {"writable.dll"});
        std::filesystem::path Failed;
        QCOMPARE(QByteArray(InspectInstallation(Writable, Failed, nullptr, Fake)), QByteArray("index-service-permissions"));
        QVERIFY(Failed.filename().wstring() == L"writable.dll");
        auto Report = ReportInstallation(Writable, Fake);
        QVERIFY(Report.reason_ && Report.overridable_);
        QVERIFY(Report.failed_.filename().wstring() == L"writable.dll");

        // A writable ancestor is the same risk and the same override.
        const auto Ancestor = Install("writable-parent/install", {});
        Report = ReportInstallation(Ancestor, Fake);
        QVERIFY(Report.reason_ && Report.overridable_);
        QVERIFY(Report.failed_.filename().wstring() == L"writable-parent");

        // A file a standard user owns (for example one HC or a non-elevated update wrote) is the same risk.
        Report = ReportInstallation(Install("f/install", {"foreign.dll"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-owner"));
        QVERIFY(Report.overridable_);
        QVERIFY(Report.failed_.filename().wstring() == L"foreign.dll");
        Report = ReportInstallation(Install("c/install", {"1-writable.dll", "2-foreign.dll"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-permissions"));
        QVERIFY(Report.overridable_);

        // A hard reason after an overridable one still refuses: reparse and DACL are never overridable.
        const auto Linked = Install("b/install", {"1-writable.dll"}, {"2-linked"});
        OverridableFinding Found;
        QCOMPARE(QByteArray(InspectInstallation(Linked, Failed, &Found, Fake)), QByteArray("index-service-reparse"));
        QVERIFY(Found.path_.filename().wstring() == L"1-writable.dll");
        QCOMPARE(QByteArray(Found.reason_), QByteArray("index-service-permissions"));
        Report = ReportInstallation(Linked, Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-reparse"));
        QVERIFY(!Report.overridable_);
        Report = ReportInstallation(Install("g/install", {"1-foreign.dll"}, {"2-linked"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-reparse"));
        QVERIFY(!Report.overridable_);
        Report = ReportInstallation(Install("h/install", {"1-foreign.dll", "2-opaque.dll"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-dacl"));
        QVERIFY(!Report.overridable_);
        Report = ReportInstallation(Install("d/install", {"opaque.dll"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-dacl"));
        QVERIFY(!Report.overridable_);
        // Without the image there is nothing to register.
        const auto Missing = NativeInstallRoot(Temp.filePath("e"));
        QVERIFY(QDir().mkpath(Temp.filePath("e")));
        QCOMPARE(QByteArray(ReportInstallation(Missing, Fake).reason_), QByteArray("index-service-image"));
    }

    // 실제 파일: 해석할 수 없는 DACL 항목은 관리자가 아닌 소유자보다 먼저 알려 위험 동의로 숨지 않는다.
    void serviceOwnerDaclPrecedence()
    {
        using namespace hc::index::service;
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        // A file this account created: owned by it (or by Administrators when elevated) and writable by it.
        const auto Plain = Temp.filePath("plain.dll");
        { QFile File(Plain); QVERIFY(File.open(QIODevice::WriteOnly)); }
        const auto PlainReason = FailureAt(NativeInstallRoot(Plain), Check::Product);
        QVERIFY2(Overridable(PlainReason), PlainReason ? PlainReason : "protected");
        // A conditional (callback) entry cannot be evaluated here: index-service-dacl even for a foreign owner.
        const auto Opaque = Temp.filePath("opaque.dll");
        { QFile File(Opaque); QVERIFY(File.open(QIODevice::WriteOnly)); }
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;OW)(XA;;FA;;;WD;(Member_of {SID(BA)}))",
            SDDL_REVISION_1, &Descriptor, nullptr));
        const auto Free = qScopeGuard([&] { LocalFree(Descriptor); });
        BOOL Present = FALSE, Defaulted = FALSE;
        PACL Dacl = nullptr;
        QVERIFY(GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted) && Present);
        auto Native = NativeInstallRoot(Opaque).wstring();
        QCOMPARE(SetNamedSecurityInfoW(Native.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, Dacl, nullptr), DWORD(ERROR_SUCCESS));
        QCOMPARE(QByteArray(FailureAt(Native, Check::Product)), QByteArray("index-service-dacl"));
    }

    // 동의는 관리자 전용 키의 이 설치 경로 값일 때만 인정한다.
    void serviceAcceptanceRecord()
    {
        using namespace hc::index::service;
        const auto Descriptor = [](const wchar_t* Sddl) {
            PSECURITY_DESCRIPTOR Value = nullptr;
            ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Value, nullptr);
            return std::unique_ptr<void, decltype(&LocalFree)>(Value, LocalFree);
        };
        QVERIFY(AdminOnlyDescriptor(Descriptor(L"O:BAG:SYD:P(A;;KA;;;SY)(A;;KA;;;BA)(A;;KR;;;BU)").get()));
        QVERIFY(AdminOnlyDescriptor(Descriptor(L"O:SYG:SYD:P(A;;KA;;;SY)(A;CIIO;KA;;;CO)(A;;KR;;;AC)").get()));
        QVERIFY(!AdminOnlyDescriptor(Descriptor(L"O:BUG:SYD:P(A;;KA;;;SY)(A;;KA;;;BA)").get()));
        QVERIFY(!AdminOnlyDescriptor(Descriptor(L"O:BAG:SYD:P(A;;KA;;;SY)(A;;0x2;;;BU)").get()));
        QVERIFY(!AdminOnlyDescriptor(Descriptor(L"O:BAG:SYD:P(A;;KA;;;SY)(A;;WD;;;AU)").get()));
        QVERIFY(!AdminOnlyDescriptor(Descriptor(L"O:BAG:SY").get()));

        const std::filesystem::path Root = L"C:\\Program Files\\HC Acceptance Test";
        QVERIFY(InstallRootText(L"C:\\Program Files\\HC Acceptance Test\\") == Root.wstring());
        QVERIFY(SameInstallRoot(Root.wstring(), InstallRootText(L"c:\\program files\\hc acceptance test")));
        QVERIFY(!SameInstallRoot(Root.wstring(), InstallRootText(L"C:\\Program Files\\HC Acceptance Test2")));

        // A key the user controls holds the value but never counts as an acceptance.
        const auto Leaf = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdWString();
        const auto User = L"Software\\HyperCommanderTest\\" + Leaf;
        const auto RemoveUser = qScopeGuard([&] {
            RegDeleteTreeW(HKEY_CURRENT_USER, User.c_str());
            RegDeleteKeyW(HKEY_CURRENT_USER, User.c_str());
            RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\HyperCommanderTest");
        });
        QCOMPARE(RecordWritableInstall(Root, HKEY_CURRENT_USER, User.c_str()), DWORD(ERROR_SUCCESS));
        HKEY Key = nullptr;
        QCOMPARE(RegOpenKeyExW(HKEY_CURRENT_USER, User.c_str(), 0, KEY_QUERY_VALUE | KEY_SET_VALUE | READ_CONTROL, &Key), LSTATUS(ERROR_SUCCESS));
        const auto CloseKey = qScopeGuard([&] { RegCloseKey(Key); });
        QVERIFY(ReadAcceptedRoot(Key).value_or(std::wstring{}) == Root.wstring());
        QVERIFY(!AdminOnlyKey(Key));
        QVERIFY(!WritableInstallAccepted(Root, HKEY_CURRENT_USER, User.c_str()));
        const DWORD Number = 1;
        QCOMPARE(RegSetValueExW(Key, AcceptedWritableValue, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&Number), sizeof(Number)), LSTATUS(ERROR_SUCCESS));
        QVERIFY(!ReadAcceptedRoot(Key));
        QCOMPARE(ClearWritableInstall(HKEY_CURRENT_USER, User.c_str()), DWORD(ERROR_SUCCESS));
        QCOMPARE(ClearWritableInstall(HKEY_CURRENT_USER, User.c_str()), DWORD(ERROR_SUCCESS));
        QVERIFY(!ReadAcceptedRoot(Key));

        if (qEnvironmentVariable("HC_INDEX_ADMIN_FIXTURE") != "1") return;
        // Administrators: an HKLM key created by an administrator is admin-only, like the service key.
        const auto Machine = L"SOFTWARE\\HyperCommanderTest-" + Leaf;
        const auto RemoveMachine = qScopeGuard([&] { RegDeleteTreeW(HKEY_LOCAL_MACHINE, Machine.c_str()); RegDeleteKeyW(HKEY_LOCAL_MACHINE, Machine.c_str()); });
        QCOMPARE(RecordWritableInstall(Root, HKEY_LOCAL_MACHINE, Machine.c_str()), DWORD(ERROR_SUCCESS));
        QVERIFY(WritableInstallAccepted(Root, HKEY_LOCAL_MACHINE, Machine.c_str()));
        QVERIFY(WritableInstallAccepted(L"c:\\PROGRAM FILES\\hc acceptance test\\", HKEY_LOCAL_MACHINE, Machine.c_str()));
        QVERIFY(!WritableInstallAccepted(L"C:\\Program Files\\Other", HKEY_LOCAL_MACHINE, Machine.c_str()));
        QCOMPARE(ClearWritableInstall(HKEY_LOCAL_MACHINE, Machine.c_str()), DWORD(ERROR_SUCCESS));
        QVERIFY(!WritableInstallAccepted(Root, HKEY_LOCAL_MACHINE, Machine.c_str()));
    }

    // RelaySdk2는 서비스가 띄운 브리지(PID·세션·이미지)만 받는다.
    void bridgeRelayGate()
    {
        using namespace hc::index;
        const auto Exe = QCoreApplication::applicationDirPath() + "/hc-indexd.exe";
        const QString Pipe = "hc-bridge-gate-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QTemporaryDir Data;
        QVERIFY(Data.isValid());
        QProcess Child;
        Child.start(Exe, {"user", "--pipe", Pipe, "--data", Data.filePath("index"), "--root", Data.path()});
        QVERIFY(Child.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(IndexClient(Pipe).Request(Message::Ping).has_value(), 5000);
        const auto Pid = DWORD(Child.processId());
        DWORD Session = 0, Own = 0;
        QVERIFY(ProcessIdToSessionId(Pid, &Session) && ProcessIdToSessionId(GetCurrentProcessId(), &Own));

        service::BridgeRegistry Registry(Exe);
        QVERIFY(!Registry.Allows(Pid, Session));
        const auto Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid);
        QVERIFY(Process);
        Registry.Track(Session, Process);
        QVERIFY(Registry.Allows(Pid, Session));
        // A client that is not the tracked bridge, or claims another session, is refused.
        QVERIFY(!Registry.Allows(GetCurrentProcessId(), Own));
        QVERIFY(!Registry.Allows(Pid, Session + 1));
        QVERIFY(!Registry.Allows(0, Session));
        // A tracked process with another image (this test program) is refused as well.
        service::BridgeRegistry Foreign(Exe);
        Foreign.Track(Own, OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, GetCurrentProcessId()));
        QVERIFY(!Foreign.Allows(GetCurrentProcessId(), Own));
        // After the bridge exits its PID is no longer accepted.
        QVERIFY(IndexClient(Pipe).Request(Message::Shutdown).has_value());
        QVERIFY(Child.state() == QProcess::NotRunning || Child.waitForFinished(5000));
        QVERIFY(!Registry.Allows(Pid, Session));
        Registry.Forget(Session);
        QVERIFY(!Registry.Process(Session));
    }

    // 관리되는 서비스에서: 브리지가 아닌 네이티브 클라이언트의 RelaySdk2는 거절되고 연결 상태는 그대로다.
    void serviceRelayRefused()
    {
        using namespace hc::index;
        if (qEnvironmentVariable("HC_INDEX_SERVICE_FIXTURE") != "1") QSKIP("Requires the managed index service");
        QVERIFY(IndexClient("HyperCommander.Index").Request(Message::Ping, {}, 5000).has_value());
        // The bytes an SDK2 client sends for EVERYTHING_IPC_QUERY2W "hc-access-fixture".
        QByteArray Payload;
        wire::Append(Payload, quint32(18));
        const DWORD Query[7]{0, 0, 0, 0, 100, 3, 1};
        Payload.append(reinterpret_cast<const char*>(Query), sizeof(Query));
        const auto Text = QStringLiteral("hc-access-fixture");
        Payload.append(reinterpret_cast<const char*>(Text.utf16()), (Text.size() + 1) * 2);
        const auto Reply = ServiceExchange(Frame(Message::RelaySdk2, 7, 0, Payload), 10000);
        QVERIFY(Reply.has_value());
        QVERIFY(Reply->first.type_ == Message::RelaySdk2);
        QCOMPARE(Reply->first.flags_, std::uint16_t(Final | Error));
        QCOMPARE(Reply->second, QByteArray("access"));
        QVERIFY(!IndexClient("HyperCommander.Index").RequestStream(Message::RelaySdk2, Payload, 5000, 32 << 20).has_value());
        QVERIFY(IndexClient("HyperCommander.Index").Request(Message::Ping, {}, 5000).has_value());
    }

    void structuredQuery()
    {
        using namespace hc::index;
        const SearchRow File{"C:/sample/보고서.txt", 2000, 0, FILE_ATTRIBUTE_ARCHIVE};
        const auto Name = QFileInfo(File.path_).fileName();
        QVERIFY(SearchExpression("ext:txt size:>1KB !folder:").Matches(Name, File));
        QVERIFY(SearchExpression("case:NOT | parent:C:/sample startwith:ㅂㄱ").Matches(Name, File));
        QVERIFY(!SearchExpression("ext:txt !path:sample").Matches(Name, File));
        QVERIFY(SearchExpression("ww:ㅂㄱㅅ").Matches(Name, File));
        QVERIFY(!SearchExpression("ext:txt |").Valid());
        const auto SdkRegex = hc::quickfind::KoreanSearchPattern("ㅂㄱ", "starts");
        QVERIFY(SearchExpression(SdkRegex, true, "C:/", 8).Matches(Name, File));
        QVERIFY(SearchExpression(R"(<"D:\"|"C:\"> <보고서|readme> !ext:md)", true, "C:/").Matches(Name, File));
        QVERIFY(!SearchExpression("<보고서|readme> !<file:|ext:md>", true).Matches(Name, File));
    }

    void segmentRoundTrip()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        const auto Path = Temp.filePath("vol-test-g1.hcix");
        const QByteArray Names("one\0two\0", 8);
        const QByteArray Ids(9001, 'x');
        QVERIFY(SegmentFile::Write(Path, {{"names.u8", Names}, {"ids.bin", Ids}, {"empty", {}}}));
        {
            SegmentFile Segment;
            QVERIFY(Segment.Open(Path));
            QCOMPARE(Segment.Section("names.u8"), QByteArrayView(Names));
            QCOMPARE(Segment.Section("ids.bin"), QByteArrayView(Ids));
            QVERIFY(Segment.Contains("empty"));
            QVERIFY(!Segment.Contains("absent"));
        }
        QFile Damaged(Path);
        QVERIFY(Damaged.open(QIODevice::ReadWrite));
        QVERIFY(Damaged.seek(64 + 24));
        QCOMPARE(Damaged.write(QByteArray(8, char(0xff))), 8);
        Damaged.close();
        SegmentFile Segment;
        QVERIFY(!Segment.Open(Path));
        QVERIFY(!Segment.Contains("names.u8"));
    }

    void subtreeAndCompaction()
    {
        using namespace hc::index;
        QTemporaryDir Source, Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const QDir Root(Source.path());
        QVERIFY(Root.mkpath("folder1/nested"));
        QVERIFY(Root.mkpath("folder01"));
        QVERIFY(Root.mkpath("folder10"));
        for (const auto* Path : {"folder1/keep.txt", "folder1/nested/old.txt", "folder01/peer.txt", "folder10/peer.txt"}) {
            QFile File(Root.filePath(Path));
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write("x"), 1);
        }
        std::atomic_bool Stop{false};
        const auto BaseFile = Data.filePath("base.hcix");
        QVERIFY(NameIndex::Build(Source.path(), BaseFile, ScopeRules({}, true, 1), Stop));
        NameIndex Base;
        QVERIFY(Base.Open(BaseFile, Source.path()));
        const auto Folder = Base.Locate(Root.filePath("folder1"));
        QVERIFY(Folder);
        const auto Rows = Base.Subtree(*Folder, 4, Stop);
        QVERIFY(Rows);
        QCOMPARE(Rows->size(), size_t(4));
        QSet<QString> Paths;
        for (const auto I : *Rows) Paths.insert(Root.relativeFilePath(Base.PathOf(I)));
        QCOMPARE(Paths, (QSet<QString>{"folder1", "folder1/keep.txt", "folder1/nested", "folder1/nested/old.txt"}));
        QVERIFY(!Base.Subtree(*Folder, 3, Stop));

        const auto Removed = Base.Locate(Root.filePath("folder1/nested/old.txt"));
        QVERIFY(Removed);
        const auto NewFolder = Root.filePath("folder1/nested/new");
        const auto NewFile = NewFolder + "/new.txt";
        const QHash<FileKey, std::optional<SearchRow>> Changes{
            {Base.FileId(*Removed), {}},
            {{1, 1}, SearchRow{NewFolder, 0, 0, FILE_ATTRIBUTE_DIRECTORY}},
            {{2, 1}, SearchRow{NewFile, 7, 0, FILE_ATTRIBUTE_ARCHIVE}}
        };
        const auto CompactFile = Data.filePath("compact.hcix");
        QVERIFY(Base.Compact(CompactFile, QSet<quint32>{*Removed}, Changes, Stop));
        NameIndex Compacted;
        QVERIFY(Compacted.Open(CompactFile, Source.path()));
        QVERIFY(!Compacted.Locate(Root.filePath("folder1/nested/old.txt")));
        QVERIFY(Compacted.Locate(NewFile));
        QCOMPARE(Compacted.FolderSize(Root.filePath("folder1")), std::optional<quint64>(8));
        QCOMPARE(Compacted.FolderSize(Root.filePath("folder01")), std::optional<quint64>(1));
    }

    void dataFolderMove()
    {
        using namespace hc::index;
        QTemporaryDir Fixture, Target(QDir::current().filePath("hc-index-move-XXXXXX"));
        QVERIFY(Fixture.isValid() && Target.isValid());
        const QDir Root(Fixture.path());
        QVERIFY(Root.mkdir("old index"));
        const QDir Source(Root.filePath("old index"));
        const auto Destination = Target.path();
        const QStringList Moved{
            "vol-{00000000-0000-0000-0000-000000000000}-0123456789abcdef-g1.hcix",
            "vol-{00000000-0000-0000-0000-000000000000}-0123456789abcdef.hcj",
            "content.db", "content.db-wal", "hc-indexd.log.1"
        };
        for (const auto& Name : Moved + QStringList{"user.txt"}) {
            QFile File(Source.filePath(Name));
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write(Name.toUtf8()), Name.toUtf8().size());
        }
        const auto Rejected = MoveIndexData(Source.path(), Destination, [](const QString&) { return ERROR_WRITE_FAULT; });
        QCOMPARE(Rejected.error_, quint32(ERROR_WRITE_FAULT));
        QVERIFY(QDir(Destination).isEmpty());
        for (const auto& Name : Moved) QVERIFY(QFileInfo::exists(Source.filePath(Name)));

        QString Recorded;
        const auto Result = MoveIndexData(Source.path(), Destination, [&](const QString& Path) {
            Recorded = Path;
            return ERROR_SUCCESS;
        });
        QCOMPARE(Result.error_, 0u);
        QCOMPARE(Result.path_, Recorded);
        QCOMPARE(Result.remainingFiles_, 0);
        QCOMPARE(QFileInfo(Result.path_).path(), Destination);
        for (const auto& Name : Moved) {
            QFile File(QDir(Result.path_).filePath(Name));
            QVERIFY(File.open(QIODevice::ReadOnly));
            QCOMPARE(File.readAll(), Name.toUtf8());
            QVERIFY(!QFileInfo::exists(Source.filePath(Name)));
        }
        QVERIFY(QFileInfo::exists(Source.filePath("user.txt")));
        QVERIFY(!QFileInfo::exists(QDir(Result.path_).filePath("user.txt")));
    }

    void configRoundTrip()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        const auto Path = Temp.filePath("HyperIndexer.json");
        IndexConfig Config(Path);
        QVERIFY(Config.Load());
        auto Values = Config.Value();
        Values["threads"] = 3;
        QVERIFY(Config.Save(QJsonDocument(Values).toJson()));
        IndexConfig Restored(Path);
        QVERIFY(Restored.Load());
        QCOMPARE(Restored.Value(), Values);
        Values["threads"] = -1;
        QVERIFY(!Restored.Save(QJsonDocument(Values).toJson()));
        QVERIFY(Restored.Load());
        QCOMPARE(Restored.Value()["threads"].toInt(), 3);
    }

    void concurrentConfigEdits()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        IndexConfig Config(Temp.filePath("HyperIndexer.json"));
        const auto Base = Config.Value();
        QCOMPARE(Base["compatibility"].toObject()["instance"].toString(), QString("1.5a"));
        auto First = Base, Second = Base;
        First["threads"] = 3;
        Second["tracking"] = QJsonObject{{"ntfsWait", false}, {"refsActiveMs", 350}, {"refsIdleMs", 2000}};
        QVERIFY(Config.ApplyEdits(Base, First).isEmpty());
        QVERIFY(Config.ApplyEdits(Base, Second).isEmpty());
        QCOMPARE(Config.Value()["threads"].toInt(), 3);
        QCOMPARE(Config.Value()["tracking"].toObject()["refsActiveMs"].toInt(), 350);
        Second["threads"] = 4;
        QCOMPARE(Config.ApplyEdits(Base, Second), QString("conflict:threads"));
        QCOMPARE(Config.Value()["threads"].toInt(), 3);
    }

    void offlineAndRunningConfig()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        const auto Install = Temp.filePath("app"), Tree = Temp.filePath("tree");
        QVERIFY(QDir().mkpath(Install) && QDir().mkpath(Tree));
        const auto Exe = QDir(Install).filePath("hc-indexd.exe");
        const auto Runtime = QCoreApplication::applicationDirPath();
        QVERIFY(QFile::copy(QDir(Runtime).filePath("hc-indexd.exe"), Exe));
        IndexConfig Disk(QDir(Install).filePath("HyperIndexer.json"));
        const auto Before = Disk.Value();
        auto Offline = Before;
        Offline["threads"] = 2;
        QVERIFY(Disk.ApplyEdits(Before, Offline).isEmpty());
        for (int I = 0; I < 1200; ++I) {
            const auto Folder = QDir(Tree).filePath(QString::number(I));
            QVERIFY(QDir().mkpath(Folder));
            QFile File(QDir(Folder).filePath("document.txt"));
            QVERIFY(File.open(QIODevice::WriteOnly));
        }
        const auto Pipe = "hc-reload-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QProcess Child;
        auto Env = QProcessEnvironment::systemEnvironment();
        Env.insert("PATH", QDir::toNativeSeparators(Runtime) + ';' + Env.value("PATH"));
        Child.setProcessEnvironment(Env);
        Child.start(Exe, {"user", "--pipe", Pipe, "--data", Temp.filePath("data"), "--root", Tree});
        QVERIFY(Child.waitForStarted(5000));
        IndexClient Client(Pipe);
        const auto Current = [&] {
            const auto Reply = Client.Request(Message::GetConfig, {}, 200);
            return Reply ? QJsonDocument::fromJson(*Reply).object() : QJsonObject{};
        };
        QJsonArray Volumes;
        QElapsedTimer Timer;
        Timer.start();
        while (Volumes.isEmpty() && Timer.elapsed() < 10000) {
            const auto Reply = Client.Request(Message::Stats, {}, 200);
            if (Reply) Volumes = QJsonDocument::fromJson(*Reply).object()["volumes"].toArray();
            if (Volumes.isEmpty()) QTest::qWait(1);
        }
        QVERIFY(!Volumes.isEmpty());
        QCOMPARE(Volumes.first().toObject()["state"].toString(), QString("building"));
        auto Draft = Before;
        Draft["log"] = QJsonObject{{"level", "off"}};
        QVERIFY(Disk.ApplyEdits(Before, Draft).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(Current()["log"].toObject()["level"].toString(), QString("off"), 10000);
        QCOMPARE(Current()["threads"].toInt(), 2);
        // The shutdown client verifies that its own installation owns the pipe.
        QProcess Stopper;
        Stopper.setProcessEnvironment(Env);
        Stopper.start(Exe, {"stop", "--pipe", Pipe});
        QVERIFY(Stopper.waitForFinished(10000));
        QCOMPARE(Stopper.exitCode(), 0);
        QVERIFY(Child.state() == QProcess::NotRunning || Child.waitForFinished(5000));
    }

    void compatibilityOwners()
    {
        using namespace hc::index;
        const auto Instance = "hc-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto Native = UserPipeName();
        QVERIFY(!compat::WindowOwner(Instance).present_);
        QVERIFY(!compat::PipeOwner(Instance).present_);
        const auto Class = compat::WindowClass(Instance);
        WNDCLASSW Wc{};
        Wc.lpszClassName = Class.c_str(); Wc.hInstance = GetModuleHandleW(nullptr); Wc.lpfnWndProc = DefWindowProcW;
        QVERIFY(RegisterClassW(&Wc));
        const auto Release = qScopeGuard([&] { UnregisterClassW(Class.c_str(), Wc.hInstance); });
        const auto Window = CreateWindowExW(0, Class.c_str(), L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, Wc.hInstance, nullptr);
        QVERIFY(Window);
        const auto CloseWindow = qScopeGuard([&] { DestroyWindow(Window); });
        const auto Path = compat::PipePath(Instance).toStdWString();
        const auto Pipe = CreateNamedPipeW(Path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 512, 512, 0, nullptr);
        QVERIFY(Pipe != INVALID_HANDLE_VALUE);
        const auto ClosePipe = qScopeGuard([&] { CloseHandle(Pipe); });
        QCOMPARE(compat::WindowOwner(Instance).pid_, GetCurrentProcessId());
        QCOMPARE(compat::PipeOwner(Instance).pid_, GetCurrentProcessId());
        QVERIFY(SameExecutable(compat::OwnerImage(GetCurrentProcessId()), QCoreApplication::applicationFilePath()));
        QCOMPARE(UserPipeName(), Native);
    }

    void contentSearch()
    {
        using namespace hc::index;
        QTemporaryDir Source(QDir::current().filePath("hc-content-XXXXXX")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QFile Text(Source.filePath("report.txt"));
        QVERIFY(Text.open(QIODevice::WriteOnly));
        Text.write(QStringLiteral("일일 보고서 작성").toUtf8());
        Text.close();
        auto Options = DefaultIndexerConfig()["content"].toObject();
        Options["roots"] = QJsonArray{Source.path()};
        Options["exclude"] = QJsonArray{};
        Options["office"] = true;
        // A ZIP containing word/document.xml with one paragraph of text.
        QFile Office(Source.filePath("valid.docx"));
        QVERIFY(Office.open(QIODevice::WriteOnly));
        Office.write(QByteArray::fromBase64("UEsDBBQAAAAIAG1IiF2NZuB5TQAAAFoAAAARAAAAd29yZC9kb2N1bWVudC54bWyyKbdKyU8uzU3NK1GoyM3JK7Yqt1UqLcqzKkktLlGysym3KgARRSCixO5tT8/reQ0Kb6ZveDu1xUYfJAQii8BkAZiEmWYHAAAA//8DAFBLAQIUABQAAAAIAG1IiF2NZuB5TQAAAFoAAAARAAAAAAAAAAAAAAAAAAAAAAB3b3JkL2RvY3VtZW50LnhtbFBLBQYAAAAAAQABAD8AAAB8AAAAAAA=")); Office.close();
        QFile BadZip(Source.filePath("damaged.docx"));
        QVERIFY(BadZip.open(QIODevice::WriteOnly)); BadZip.write("PK truncated"); BadZip.close();
        QByteArray Pdf("%PDF-1.4\n");
        QList<int> Offsets;
        const auto Object = [&](QByteArray Data) {
            Offsets.append(int(Pdf.size()));
            Pdf += QByteArray::number(Offsets.size()) + " 0 obj\n" + Data + "\nendobj\n";
        };
        Object("<< /Type /Catalog /Pages 2 0 R >>");
        Object("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
        Object("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>");
        Object("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
        const QByteArray Stream("BT /F1 12 Tf 10 50 Td (pencilcase) Tj ET");
        Object("<< /Length " + QByteArray::number(Stream.size()) + " >>\nstream\n" + Stream + "\nendstream");
        const auto Xref = Pdf.size();
        Pdf += "xref\n0 6\n0000000000 65535 f \n";
        for (const auto Offset : Offsets) Pdf += QByteArray::number(Offset).rightJustified(10, '0') + " 00000 n \n";
        Pdf += "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n" + QByteArray::number(Xref) + "\n%%EOF\n";
        QFile GoodPdf(Source.filePath("valid.pdf"));
        QVERIFY(GoodPdf.open(QIODevice::WriteOnly)); QCOMPARE(GoodPdf.write(Pdf), Pdf.size()); GoodPdf.close();
        QFile Broken(Source.filePath("damaged.pdf"));
        QVERIFY(Broken.open(QIODevice::WriteOnly)); Broken.write("%PDF-1.4 invalid"); Broken.close();
        hc::document::epub::detail::StoredZipWriter Book({});
        Book.Add("mimetype", "application/epub+zip");
        Book.Add("META-INF/container.xml", "<container xmlns='urn:oasis:names:tc:opendocument:xmlns:container' version='1.0'>"
            "<rootfiles><rootfile full-path='book.opf' media-type='application/oebps-package+xml'/></rootfiles></container>");
        Book.Add("book.opf", "<package xmlns='http://www.idpf.org/2007/opf' version='3.0' unique-identifier='id'>"
            "<metadata xmlns:dc='http://purl.org/dc/elements/1.1/'><dc:identifier id='id'>urn:uuid:fixture</dc:identifier>"
            "<dc:title>Book fixture</dc:title><dc:language>ko</dc:language><meta property='dcterms:modified'>2026-12-10T00:00:00Z</meta></metadata>"
            "<manifest><item id='nav' href='nav.xhtml' media-type='application/xhtml+xml' properties='nav'/>"
            "<item id='chapter' href='chapter.xhtml' media-type='application/xhtml+xml'/></manifest>"
            "<spine><itemref idref='chapter'/></spine></package>");
        Book.Add("nav.xhtml", "<html xmlns='http://www.w3.org/1999/xhtml' xmlns:epub='http://www.idpf.org/2007/ops'>"
            "<head><title>Contents</title></head><body><nav epub:type='toc'><ol><li><a href='chapter.xhtml'>tocmarker</a></li></ol></nav></body></html>");
        Book.Add("chapter.xhtml", QStringLiteral("<html xmlns='http://www.w3.org/1999/xhtml'><head><title>headmarker</title></head>"
            "<body><h1>푸른별 <em>여행기</em></h1><p>첫 장</p></body></html>").toUtf8());
        const auto BookBytes = Book.Finish();
        QFile Epub(Source.filePath("valid.epub"));
        QVERIFY(Epub.open(QIODevice::WriteOnly)); QCOMPARE(Epub.write(BookBytes), BookBytes.size()); Epub.close();
        QFile Fb2(Source.filePath("valid.fb2"));
        QVERIFY(Fb2.open(QIODevice::WriteOnly));
        Fb2.write(QStringLiteral("<?xml version='1.0' encoding='utf-8'?><FictionBook xmlns='http://www.gribuser.ru/xml/fictionbook/2.0'>"
            "<description><title-info><book-title>descriptiveonly</book-title></title-info></description>"
            "<body><section><p>달빛 <emphasis>이야기</emphasis></p><p>stellar 🌓 orbit</p></section></body>"
            "<binary id='payload'>attachmentonly</binary></FictionBook>").toUtf8());
        Fb2.close();
        QFile BrokenBook(Source.filePath("broken.fb2"));
        QVERIFY(BrokenBook.open(QIODevice::WriteOnly));
        BrokenBook.write("<!DOCTYPE FictionBook [<!ENTITY bad 'forbiddenmarker'>]><FictionBook><body><p>&bad;</p></body></FictionBook>");
        BrokenBook.close();
        ContentIndex Index(Data.path(), Options);
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["state"].toString(), QString("ready"), 10000);
        const std::atomic_bool Cancel{false};
        const auto Count = [&](const QString& Term) {
            auto Page = Index.Search({Term, "content", Source.path(), 0, 10}, Cancel);
            return Page ? qint64(Page->total_) : -1;
        };
        QCOMPARE(Count("연필"), 1);
        QCOMPARE(Count("pencilcase"), 1);
        QCOMPARE(Count("푸른별 여행기"), 1);
        QCOMPARE(Count("tocmarker"), 0);
        QCOMPARE(Count("headmarker"), 0);
        QCOMPARE(Count("달빛 이야기"), 1);
        QCOMPARE(Count("🌓 orbit"), 1);
        QCOMPARE(Count("attachmentonly"), 0);
        QCOMPARE(Count("descriptiveonly"), 0);
        QCOMPARE(Count("forbiddenmarker"), 0);
        QCOMPARE(Count("startwith:ㅂㄱ"), 1);
        QCOMPARE(Count("endwith:ㄱㅅ"), 1);
        QCOMPARE(Count("endwith:ㅂㄱ"), 0);
        QCOMPARE(Count("보고"), 1);
        QCOMPARE(Count("ㅂㄱㅅ"), 1);
        QCOMPARE(Count("보ㄱ서"), 1);
        QCOMPARE(Count("비ㄱ서"), 0);
        const auto SourceName = Text.fileName();
        const auto DestinationName = Source.filePath("renamed.txt");
        const auto FileTime = [](const QString& Path) {
            return quint64(QFileInfo(Path).lastModified().toMSecsSinceEpoch() + 11644473600000LL) * 10000;
        };
        const auto SourceTime = FileTime(SourceName);
        QVERIFY(Text.rename(DestinationName));
        Index.Changed({}, {{SourceName, DestinationName, quint64(Text.size()), SourceTime, FileTime(DestinationName)}});
        const SearchRequest Renamed{"보고", "content", Source.path(), 0, 10};
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const auto Page = Index.Search(Renamed, Cancel);
            return Page && Page->rows_.size() == 1 && Page->rows_.front().path_ == DestinationName;
        }(), 10000);
        const QFileInfo BeforeEdit(Text.fileName());
        const auto OriginalSize = BeforeEdit.size();
        const auto OriginalModified = BeforeEdit.lastModified();
        QVERIFY(Text.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(Text.write(QStringLiteral("신규 문서를 작성").toUtf8()), OriginalSize);
        QVERIFY(Text.flush());
        QVERIFY(Text.setFileTime(OriginalModified, QFileDevice::FileModificationTime));
        Text.close();
        QCOMPARE(FileTime(Text.fileName()), quint64(OriginalModified.toMSecsSinceEpoch() + 11644473600000LL) * 10000);
        QCOMPARE(Text.size(), OriginalSize);
        Index.Changed({Text.fileName()});
        QTRY_COMPARE_WITH_TIMEOUT(Count("문서"), 1, 10000);
        QCOMPARE(Count("보고"), 0);
        QVERIFY(Text.remove());
        Index.Changed({Text.fileName()});
        QTRY_COMPARE_WITH_TIMEOUT(Count("문서"), 0, 10000);
    }

    void contentRebuildAndSchemaUpgrade()
    {
        using namespace hc::index;
        QTemporaryDir Source(QDir::current().filePath("hc-content-rebuild-XXXXXX")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const auto Path = Data.filePath("content.db");
        QVERIFY(hc::sqlite::Runtime::Load());
        sqlite3* Legacy = nullptr;
        QCOMPARE(sqlite3_open_v2(Path.toUtf8(), &Legacy, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr), SQLITE_OK);
        QVERIFY(RegisterHangulTokenizer(Legacy));
        QCOMPARE(sqlite3_exec(Legacy, "CREATE TABLE docs(id INTEGER PRIMARY KEY,path TEXT NOT NULL UNIQUE,mtime INTEGER NOT NULL,size INTEGER NOT NULL);"
            "CREATE VIRTUAL TABLE terms USING fts5(body,tokenize='hcko1');", nullptr, nullptr, nullptr), SQLITE_OK);
        QCOMPARE(sqlite3_close_v2(Legacy), SQLITE_OK);
        QFile Text(Source.filePath("report.txt"));
        QVERIFY(Text.open(QIODevice::WriteOnly)); Text.write("retained exact phrase"); Text.close();

        auto Options = DefaultIndexerConfig()["content"].toObject();
        Options["roots"] = QJsonArray{Source.path()};
        ContentIndex Index(Data.path(), Options);
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["state"].toString(), QString("ready"), 10000);
        QVERIFY(!QFileInfo::exists(Path + ".build"));
        const auto HasDocSize = [&](int Expected) {
            sqlite3* Db = nullptr;
            QCOMPARE(sqlite3_open_v2(Path.toUtf8(), &Db, SQLITE_OPEN_READONLY, nullptr), SQLITE_OK);
            const auto Close = qScopeGuard([&] { sqlite3_close_v2(Db); });
            sqlite3_stmt* Schema = nullptr;
            QCOMPARE(sqlite3_prepare_v2(Db, "SELECT count(*) FROM sqlite_schema WHERE name='terms_docsize'", -1, &Schema, nullptr), SQLITE_OK);
            const auto Finish = qScopeGuard([&] { sqlite3_finalize(Schema); });
            QCOMPARE(sqlite3_step(Schema), SQLITE_ROW);
            QCOMPARE(sqlite3_column_int(Schema, 0), Expected);
        };
        HasDocSize(1);
        const std::atomic_bool Cancel{false};
        const SearchRequest Query{"exact phrase", "content", Source.path(), 0, 10};
        auto Original = Index.Search(Query, Cancel);
        QVERIFY(Original && Original->total_ == 1);
        Index.Refresh(true);
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const auto Page = Index.Search(Query, Cancel);
            return Page && Page->total_ == 1 && Page->revision_ != Original->revision_;
        }(), 10000);
        HasDocSize(0);
        QVERIFY(!QFileInfo::exists(Path + ".build"));
        QVERIFY(Text.remove());
        Index.Refresh();
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const auto Page = Index.Search(Query, Cancel);
            return Page && Page->total_ == 0;
        }(), 10000);
    }

    void contentScope()
    {
        using namespace hc::index;
        // The CTest build directory itself may be named _build, one of the defaults under test.
        auto FixtureParent = QDir::currentPath();
        const auto Build = (FixtureParent + '/').indexOf("/_build/", Qt::CaseInsensitive);
        if (Build >= 0) FixtureParent.truncate(Build);
        QTemporaryDir Source(QDir(FixtureParent).filePath("hc-content-scope-XXXXXX")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        auto Options = DefaultIndexerConfig()["content"].toObject();
        auto Exclusions = Options["exclude"].toArray();
        Exclusions.append("LocalIgnore");
        Options["exclude"] = Exclusions;
        const QDir Root(Source.path());
        for (const auto* Folder : {"Selected/Inside", "Sibling", "Selected/tEmP", "Sibling/$RECYCLE.BIN",
            "System Volume Information", "Selected/LocalIgnore", "Selected/.git", "Sibling/_build", "node_modules"}) {
            QVERIFY(Root.mkpath(Folder));
            QFile File(Root.filePath(QString(Folder) + "/report.txt"));
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write("scope marker"), 12);
        }
        const QStringList IndexedRoots{Source.path()};
        const std::atomic_bool Cancel{false};
        const SearchRequest Search{"marker", "content", {}, 0, 10};
        {
            ContentIndex Index(Data.path(), Options, IndexedRoots);
            Index.Refresh();
            QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["state"].toString(), QString("ready"), 10000);
            const auto Page = Index.Search(Search, Cancel);
            QVERIFY(Page);
            QCOMPARE(Page->total_, 2ull);
        }
        Options["roots"] = QJsonArray{Root.filePath("Selected")};
        ContentIndex Index(Data.path(), Options, IndexedRoots);
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["state"].toString(), QString("ready"), 10000);
        const auto Page = Index.Search(Search, Cancel);
        QVERIFY(Page);
        QCOMPARE(Page->total_, 1ull);
        QCOMPARE(Page->rows_.front().path_, Root.filePath("Selected/Inside/report.txt"));
    }

    void contentLockingModes()
    {
        QVERIFY(hc::sqlite::Runtime::Load());
        QTemporaryDir Data;
        for (bool Exclusive : {false, true}) {
            const auto Path = Data.filePath(Exclusive ? "exclusive.db" : "normal.db").toUtf8();
            sqlite3* Writer = nullptr;
            QCOMPARE(sqlite3_open(Path.constData(), &Writer), SQLITE_OK);
            const auto Close = qScopeGuard([&] { sqlite3_close(Writer); });
            const auto Run = [&](const char* Sql) { return sqlite3_exec(Writer, Sql, nullptr, nullptr, nullptr); };
            QCOMPARE(Run(Exclusive ? "PRAGMA locking_mode=EXCLUSIVE" : "PRAGMA locking_mode=NORMAL"), SQLITE_OK);
            QCOMPARE(Run("PRAGMA journal_mode=WAL;CREATE VIRTUAL TABLE terms USING fts5(body);INSERT INTO terms VALUES('needle');BEGIN IMMEDIATE;INSERT INTO terms VALUES('other');"), SQLITE_OK);
            sqlite3* Readers[4]{};
            const auto Release = qScopeGuard([&] { for (auto Db : Readers) if (Db) sqlite3_close(Db); });
            QElapsedTimer Elapsed;
            Elapsed.start();
            int Success = 0;
            for (auto& Db : Readers) {
                QCOMPARE(sqlite3_open_v2(Path.constData(), &Db, SQLITE_OPEN_READONLY, nullptr), SQLITE_OK);
                sqlite3_busy_timeout(Db, 25);
                const int Rc = sqlite3_exec(Db, "SELECT count(*) FROM terms WHERE terms MATCH 'needle'", nullptr, nullptr, nullptr);
                if (Rc == SQLITE_OK) ++Success;
                else QCOMPARE(Rc, SQLITE_BUSY);
            }
            qInfo() << "WAL" << (Exclusive ? "exclusive" : "normal") << "readers" << Success << "elapsed-us" << Elapsed.nsecsElapsed() / 1000;
            QCOMPARE(Success, Exclusive ? 0 : 4);
            QCOMPARE(Run("ROLLBACK"), SQLITE_OK);
        }
    }

    void deltaRecovery()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        const auto Path = Temp.filePath("changes.hcj");
        DeltaFile Log(Path);
        Checkpoint Cursor{};
        QList<DeltaRecord> Changes;
        QVERIFY(!Log.Load(Cursor, Changes));
        QVERIFY(!QFileInfo::exists(Path));
        QVERIFY(Log.Reset({3, {77, 0, 10}}));
        QVERIFY(Log.Append(23, {{{4, 2}, SearchRow{"C:/sample.txt", 7, 1, 0}}, {{9, 0}, std::nullopt}}));
        QFile File(Path);
        const auto GoodSize = File.size();
        QVERIFY(File.open(QIODevice::Append));
        QCOMPARE(File.write("xx"), 2);
        File.close();
        QVERIFY(Log.Load(Cursor, Changes));
        QCOMPARE(File.size(), GoodSize);
        QCOMPARE(Cursor.generation_, quint64(3));
        QCOMPARE(Cursor.cursor_.next_, qint64(23));
        QCOMPARE(Changes.size(), 2);
        QCOMPARE(Changes[0].row_->path_, "C:/sample.txt");
        QVERIFY(!Changes[1].row_);
        QVERIFY(File.open(QIODevice::ReadWrite));
        QVERIFY(File.seek(GoodSize - 1));
        const auto Tail = File.read(1);
        QVERIFY(File.seek(GoodSize - 1));
        QVERIFY(File.putChar(char(Tail.front() ^ 1)));
        File.close();
        Changes.clear();
        QVERIFY(!Log.Load(Cursor, Changes));
    }

    void frameLimits()
    {
        using namespace hc::index;
        FrameHeader Header{MaxPayload, Message::Hello, 0, 1};
        QVERIFY(ValidRequest(Header));
        ++Header.length_;
        QVERIFY(!ValidRequest(Header));
        Header = {0, Message::Ping, 0, 0};
        QVERIFY(!ValidRequest(Header));
        Header = {0, Message::Ping, Final, 1};
        QVERIFY(!ValidRequest(Header));
        Header = {0, static_cast<Message>(UINT16_MAX), 0, 1};
        QVERIFY(!ValidRequest(Header));
    }

    void logonEntryTracksInstallLocation()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        QSettings Run(Temp.filePath("run.ini"), QSettings::IniFormat);
        Run.setValue("anotherApp", "other");
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, "C:/first folder/hc-indexd.exe"));
        QCOMPARE(Run.value("HyperCommanderIndex").toString(), QStringLiteral("\"C:\\first folder\\hc-indexd.exe\" user"));
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, "D:/new/hc-indexd.exe"));
        QCOMPARE(Run.value("HyperCommanderIndex").toString(), QStringLiteral("\"D:\\new\\hc-indexd.exe\" user"));
        QVERIFY(UpdateRunEntry(Run, StartupMode::Service, {}));
        QVERIFY(!Run.contains("HyperCommanderIndex"));
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, "D:/new/hc-indexd.exe"));
        QVERIFY(UpdateRunEntry(Run, StartupMode::OnDemand, {}));
        QVERIFY(!Run.contains("HyperCommanderIndex"));
        QCOMPARE(Run.value("anotherApp").toString(), "other");
    }

    void logonEntryKeepsLiveInstallation()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        QVERIFY(QDir(Temp.path()).mkpath("installed") && QDir(Temp.path()).mkpath("unpacked"));
        const auto Installed = Temp.filePath("installed/hc-indexd.exe");
        const auto Unpacked = Temp.filePath("unpacked/hc-indexd.exe");
        for (const auto& Path : {Installed, Unpacked}) { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); }
        QSettings Run(Temp.filePath("run.ini"), QSettings::IniFormat);
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, Installed, RunEntryPolicy::KeepLiveOther));
        QVERIFY(OwnsRunEntry(Run, Installed));

        // An unpacked copy started once neither captures nor removes the entry of a live installation.
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, Unpacked, RunEntryPolicy::KeepLiveOther));
        QVERIFY(OwnsRunEntry(Run, Installed) && !OwnsRunEntry(Run, Unpacked));
        QVERIFY(UpdateRunEntry(Run, StartupMode::OnDemand, Unpacked, RunEntryPolicy::KeepLiveOther));
        QVERIFY(OwnsRunEntry(Run, Installed));

        // Choosing logon start in the copy's settings moves the entry there.
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, Unpacked, RunEntryPolicy::TakeOver));
        QVERIFY(OwnsRunEntry(Run, Unpacked));

        // When the recorded installation is gone, the next automatic sync takes the entry over.
        QVERIFY(QFile::remove(Unpacked));
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, Installed, RunEntryPolicy::KeepLiveOther));
        QVERIFY(OwnsRunEntry(Run, Installed));
        QCOMPARE(RunEntryExecutable("not quoted user"), QString());

        // Only another configuration folder isolates the start. The updater relaunches HC with --config-dir and the
        // default folder (restart.json), and that start must sync the entry and launch the indexer again.
        const QString Default = "C:/Program Files/HC Test";
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "C:/profile"}, Default));
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir=C:/profile"}, Default));
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "C:/Program Files/HC Test2"}, Default));
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir"}, Default));
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "--left"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "C:/Program Files/HC Test"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "c:\\PROGRAM FILES\\hc test\\"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--config-dir=C:/Program Files/HC Test/."}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--", "--config-dir"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--left", "D:/"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe"}, Default));
    }

    void onDemandFollowsLastClient()
    {
        using namespace hc::index;
        const QString Pipe = "hc-idle-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QTemporaryDir Data;
        QProcess Server;
        {
            ClientLifetime First(Pipe);
            {
                ClientLifetime Second(Pipe);
                Server.start(QCoreApplication::applicationDirPath() + "/hc-indexd.exe",
                    {"user", "--on-demand", "--idle-ms", "150", "--pipe", Pipe, "--data", Data.path(), "--root", Data.path()});
                QVERIFY(Server.waitForStarted(3000));
                QTRY_VERIFY_WITH_TIMEOUT(IndexClient(Pipe).Request(Message::Ping).has_value(), 3000);
            }
            QTest::qWait(350);
            QVERIFY(IndexClient(Pipe).Request(Message::Ping).has_value());
        }
        QVERIFY(Server.state() == QProcess::NotRunning || Server.waitForFinished(3000));
        QCOMPARE(Server.exitCode(), 0);
    }

    void directoryDeltaAndRestart()
    {
        using namespace hc::index;
        QTemporaryDir Source, Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QVERIFY(QDir(Source.path()).mkdir("old"));
        QFile Item(Source.filePath("old/fixture.txt"));
        QVERIFY(Item.open(QIODevice::WriteOnly));
        QCOMPARE(Item.write("abcd"), 4);
        Item.close();

        const auto Pipe = "hc-index-delta-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        IndexClient Client(Pipe);
        QProcess Server;
        const auto Exe = QCoreApplication::applicationDirPath() + "/hc-indexd.exe";
        const QStringList Args{"user", "--pipe", Pipe, "--data", Data.path(), "--root", Source.path()};
        const auto Volume = [&] {
            const auto Reply = Client.Request(Message::Stats, {}, 2000);
            return Reply ? QJsonDocument::fromJson(*Reply).object()["volumes"].toArray().at(0).toObject() : QJsonObject{};
        };
        const auto Bytes = [&](const QString& Path) -> std::optional<quint64> {
            const auto Reply = Client.Request(Message::Folder, Path.toUtf8(), 2000);
            if (!Reply) return {};
            QByteArrayView Input(*Reply);
            quint64 Size = 0;
            if (!wire::Take(Input, Size) || !Input.empty()) return {};
            return Size;
        };
        const auto Find = [&] {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{"fixture.txt", "contains", Source.path()}), 2000);
            return Reply ? wire::DecodePage(*Reply).value_or(SearchPage{}) : SearchPage{};
        };

        Server.start(Exe, Args);
        QVERIFY(Server.waitForStarted());
        QTRY_COMPARE_WITH_TIMEOUT(Volume()["state"].toString(), QString("ready"), 10000);
        const auto Initial = Volume();
        const auto Original = Source.filePath("old");
        const auto Renamed = Source.filePath("new");
        QVERIFY(Bytes(Original) == 4);
        QVERIFY(QDir(Source.path()).rename("old", "new"));
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 4, 10000);
        QVERIFY(!Bytes(Original));
        QCOMPARE(Find().total_, 1ull);
        QCOMPARE(Find().rows_.front().path_, Renamed + "/fixture.txt");
        if (Initial["tracking"] == "usn") QCOMPARE(Volume()["generation"], Initial["generation"]);

        Item.setFileName(Renamed + "/fixture.txt");
        QVERIFY(Item.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(Item.write("abcdef"), 6);
        Item.close();
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 6, 10000);
        QVERIFY(Bytes(Source.path()) == 6);
        QVERIFY(Client.Request(Message::Shutdown));
        QVERIFY(Server.waitForFinished());
        Server.start(Exe, Args);
        QVERIFY(Server.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 6, 10000);
        QCOMPARE(Find().rows_.front().path_, Renamed + "/fixture.txt");
        if (Initial["tracking"] == "usn") QCOMPARE(Volume()["generation"], Initial["generation"]);
        QVERIFY(Client.Request(Message::Shutdown));
        QVERIFY(Server.waitForFinished());
    }

    void contentSnapshotPages()
    {
        using namespace hc::index;
        QTemporaryDir Source(QDir::current().filePath("hc-content-pages-XXXXXX")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        for (const auto& Leaf : {QStringLiteral("보고서.txt"), QStringLiteral("z.txt")}) {
            QFile Text(Source.filePath(Leaf));
            QVERIFY(Text.open(QIODevice::WriteOnly));
            QCOMPARE(Text.write("shared needle text"), 18);
        }
        auto Options = DefaultIndexerConfig()["content"].toObject();
        Options["roots"] = QJsonArray{Source.path()};
        Options["exclude"] = QJsonArray{};
        ContentIndex Index(Data.path(), Options);
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["state"].toString(), QString("ready"), 10000);
        const std::atomic_bool Cancel{false};
        SearchRequest Request{"needle", "content", Source.path(), 0, 1};
        const auto Snapshot = Index.Snapshot(Request, Cancel);
        QVERIFY(Snapshot);
        const auto First = Snapshot->Page(0, 1);
        const auto Second = Snapshot->Page(1, 1);
        QCOMPARE(First.total_, 2ull);
        QCOMPARE(Second.total_, First.total_);
        QCOMPARE(First.rows_.size(), 1);
        QCOMPARE(Second.rows_.size(), 1);
        QCOMPARE(First.rows_.front().path_, Source.filePath("z.txt"));
        QCOMPARE(Second.rows_.front().path_, Source.filePath(QStringLiteral("보고서.txt")));
        QCOMPARE(Second.rows_.front().size_, 18ull);
        QVERIFY(Snapshot->Page(2, 1).rows_.empty());
        QVERIFY(QFile::remove(First.rows_.front().path_));
        Index.Changed({First.rows_.front().path_});
        QTRY_COMPARE_WITH_TIMEOUT(Index.Search(Request, Cancel).value_or(SearchPage{}).total_, 1ull, 10000);
        QCOMPARE(Snapshot->Page(0, 1).rows_.front().path_, First.rows_.front().path_);
    }

    void sortedPagesAcrossRoots()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        const auto A = Temp.filePath("root1"), B = Temp.filePath("root2");
        QVERIFY(QDir().mkdir(A) && QDir().mkdir(B));
        const QStringList Paths{A + "/item3", A + "/item4", B + "/item1", B + "/item2"};
        const int Sizes[] = {4, 1, 3, 2};
        for (qsizetype I = 0; I < Paths.size(); ++I) {
            QFile File(Paths[I]);
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write(QByteArray(Sizes[I], 'x')), Sizes[I]);
            QVERIFY(File.setFileTime(QDateTime::fromSecsSinceEpoch(1700000000 + I), QFileDevice::FileModificationTime));
        }
        const auto Pipe = "hc-index-sort-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QProcess Server;
        Server.start(QCoreApplication::applicationDirPath() + "/hc-indexd.exe",
            {"user", "--pipe", Pipe, "--data", Temp.filePath("index"), "--root", A, "--root", B});
        QVERIFY(Server.waitForStarted());
        IndexClient Client(Pipe);
        const auto Middle = [&](SortColumn Column, bool Reverse) {
            SearchRequest Request{"item", "starts", {}, 1, 2};
            Request.sort_ = Column;
            Request.descending_ = Reverse;
            const auto Reply = Client.Request(Message::Query, wire::Encode(Request));
            const auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
            QStringList Result;
            if (Page && Page->total_ == 4)
                for (const auto& Row : Page->rows_) Result.append(QFileInfo(Row.path_).fileName());
            return Result;
        };
        QTRY_COMPARE_WITH_TIMEOUT(Middle(SortColumn::Name, false), (QStringList{"item2","item3"}), 10000);
        QCOMPARE(Middle(SortColumn::Path, false), (QStringList{"item4","item1"}));
        QCOMPARE(Middle(SortColumn::Size, true), (QStringList{"item1","item2"}));
        QCOMPARE(Middle(SortColumn::Modified, true), (QStringList{"item1","item4"}));
        IndexClient::Connection Connection;
        SearchRequest Request{"item", "starts", A, 0, 1};
        const auto Initial = Client.Request(Connection, Message::Query, wire::Encode(Request), 2000);
        QVERIFY(Initial);
        auto Page = wire::DecodePage(*Initial);
        QVERIFY(Page);
        QCOMPARE(Page->total_, 2ull);
        Request.revision_ = Page->revision_;
        Request.offset_ = 1;
        QFile Added(B + "/item0");
        QVERIFY(Added.open(QIODevice::WriteOnly));
        Added.close();
        const auto Published = [&] {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{"item0", "starts", B}), 2000);
            return Reply && wire::DecodePage(*Reply).value_or(SearchPage{}).total_ == 1;
        };
        QTRY_VERIFY_WITH_TIMEOUT(Published(), 10000);
        const auto Next = Client.Request(Connection, Message::Page, wire::Encode(Request), 2000);
        QVERIFY(Next);
        Page = wire::DecodePage(*Next);
        QVERIFY(Page);
        QCOMPARE(Page->total_, 2ull);
        QCOMPARE(Page->rows_.size(), 1);
        QCOMPARE(Page->rows_.front().path_, A + "/item4");
        Connection.Reset();
        QVERIFY(Client.Request(Message::Shutdown));
        QVERIFY(Server.waitForFinished());
    }

    void userServer()
    {
        using namespace hc::index;
        const QString Pipe = "hc-index-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto Exe = QCoreApplication::applicationDirPath() + "/hc-indexd.exe";
        QTemporaryDir Data;
        QVERIFY(Data.isValid());
        QTemporaryDir Source;
        QVERIFY(Source.isValid());
        const QStringList Arguments{"user", "--pipe", Pipe, "--data", Data.path(), "--root", Source.path()};
        const QStringList SortedPaths{"part2/item2", "part2/sub/item2", "part10/item2", "part2/item10"};
        QVERIFY(QDir().mkpath(Source.filePath("part5")));
        for (const auto& Relative : SortedPaths) {
            const auto Path = Source.filePath(Relative);
            QVERIFY(QDir().mkpath(QFileInfo(Path).path()));
            QFile Item(Path);
            QVERIFY(Item.open(QIODevice::WriteOnly));
        }
        for (int I = 0; I < 140; ++I) {
            const auto Dir = Source.filePath("group" + QString::number(I));
            QVERIFY(QDir().mkdir(Dir));
            QFile Duplicate(QDir(Dir).filePath("shared.zzz"));
            QVERIFY(Duplicate.open(QIODevice::WriteOnly));
        }
        for (const auto& Leaf : {QStringLiteral("a\u0301.zzz"), QStringLiteral("한a.zzz"),
                QStringLiteral("HOST.zzz"), QStringLiteral("ho\u017ft.zzz")}) {
            QFile NonAscii(Source.filePath("part2/sub/" + Leaf));
            QVERIFY(NonAscii.open(QIODevice::WriteOnly));
        }
        QFile Sample(Source.filePath(QStringLiteral("보고서.txt")));
        QVERIFY(Sample.open(QIODevice::WriteOnly));
        QCOMPARE(Sample.write("index fixture"), 13);
        Sample.close();
        QProcess Server;
        Server.start(Exe, Arguments);
        QVERIFY(Server.waitForStarted(5000));
        IndexClient Client(Pipe);
        QTRY_VERIFY_WITH_TIMEOUT(Client.Request(Message::Ping).has_value(), 5000);
        const auto Results = [&] {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{"ㅂㄱㅅ", "korean:starts", Source.path(), 0, 10}), 2000);
            return Reply ? wire::DecodePage(*Reply) : std::optional<SearchPage>{};
        };
        QTRY_VERIFY_WITH_TIMEOUT(Results().value_or(SearchPage{}).total_ == 1, 5000);
        for (const auto& Match : QStringList{"contains", "korean:contains", "korean:starts", "korean:endstem", "korean:contains:0"}) {
            for (const auto& Text : QStringList{"ost", "ㅂㄱㅅ", "보", "shared", "á"}) {
                for (const auto Column : {SortColumn::Name, SortColumn::Path, SortColumn::Size, SortColumn::Modified}) {
                    SearchRequest Request{Text, Match, {}, 0, 1000};
                    Request.sort_ = Column;
                    const auto Grouped = Client.Request(Message::Query, wire::Encode(Request), 2000);
                    Request.scope_ = Source.path(); // Scoped queries match individual rows.
                    const auto Scoped = Client.Request(Message::Query, wire::Encode(Request), 2000);
                    QVERIFY(Grouped && Scoped);
                    QCOMPARE(*Grouped, *Scoped);
                    if (Text == "ost" && Match.contains("contains")) {
                        const auto Page = wire::DecodePage(*Grouped);
                        QVERIFY(Page);
                        QCOMPARE(Page->total_, 2ull); // HOST and hoſt must both survive the posting filter.
                    }
                }
            }
        }
        const auto RegexCount = [&](const QString& Pattern) -> qint64 {
            const SearchRequest Request{QStringLiteral("\"regex:%1\"").arg(Pattern), "everything", Source.path(), 0, 10};
            const auto Reply = Client.Request(Message::Query, wire::Encode(Request), 2000);
            const auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
            return Page ? qint64(Page->total_) : -1;
        };
        QCOMPARE(RegexCount(hc::quickfind::KoreanSearchPattern("ㅂㄱ", "starts")), 1);
        QCOMPARE(RegexCount(hc::quickfind::KoreanSearchPattern("ㅂㄱㅅ", "contains")), 1);
        QCOMPARE(RegexCount(QStringLiteral(R"(^보고서\.txt$)")), 1);
        QCOMPARE(RegexCount(QStringLiteral(R"((never|보고서)\.txt$)")), 1);
        // An explicit scope uses the row matcher. Both plans must produce the same ordered page.
        for (const auto& Text : QStringList{"file:", "folder:", "a", "ITEM", "folder:part", "ext:txt", "wfn:item2",
                "file: !ext:txt", "<item2|ext:txt>", "startwith:part", "endwith:item2", "sh*zzz", "wfn:shared.zzz",
                QStringLiteral("\"%1/part2/\" ext:zzz").arg(Source.path()), QStringLiteral("보고서")}) {
            for (const bool Reverse : {false, true}) {
                SearchRequest Request{Text, "everything", {}, 0, 50};
                Request.descending_ = Reverse;
                const auto Fast = Client.Request(Message::Query, wire::Encode(Request));
                Request.scope_ = Source.path();
                const auto Reference = Client.Request(Message::Query, wire::Encode(Request));
                QVERIFY2(Fast && Reference, qPrintable(Text));
                QCOMPARE(*Fast, *Reference);
            }
        }
        const auto OrderedPaths = [&](quint32 Offset, quint32 Limit) {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{"item", "starts", Source.path(), Offset, Limit}), 2000);
            QStringList Paths;
            if (Reply) {
                if (const auto Page = wire::DecodePage(*Reply))
                    for (const auto& Hit : Page->rows_) Paths.append(QDir(Source.path()).relativeFilePath(Hit.path_));
            }
            return Paths;
        };
        QCOMPARE(OrderedPaths(0, 10), SortedPaths);
        IndexClient::Connection Connection;
        SearchRequest Cursor{"item", "starts", Source.path(), 0, 2};
        const auto FirstReply = Client.Request(Connection, Message::Query, wire::Encode(Cursor), 2000);
        QVERIFY(FirstReply);
        const auto FirstPage = wire::DecodePage(*FirstReply);
        QVERIFY(FirstPage);
        QCOMPARE(FirstPage->total_, quint64(SortedPaths.size()));
        Cursor.offset_ = quint32(FirstPage->rows_.size());
        Cursor.revision_ = FirstPage->revision_;
        QCOMPARE(Cursor.offset_, 2u);
        // This name sorts between two base rows with the same leaf.
        QFile Added(Source.filePath("part5/item2"));
        QVERIFY(Added.open(QIODevice::WriteOnly));
        Added.close();
        auto NewOrder = SortedPaths;
        NewOrder.insert(2, "part5/item2");
        QTRY_COMPARE_WITH_TIMEOUT(OrderedPaths(0, 10), NewOrder, 10000);
        QVERIFY(!Client.Request(Message::Page, wire::Encode(Cursor), 2000));
        const auto NextReply = Client.Request(Connection, Message::Page, wire::Encode(Cursor), 2000);
        QVERIFY(NextReply);
        const auto SecondPage = wire::DecodePage(*NextReply);
        QVERIFY(SecondPage);
        QCOMPARE(SecondPage->total_, FirstPage->total_);
        QStringList Remaining;
        for (const auto& Hit : SecondPage->rows_) Remaining.append(QDir(Source.path()).relativeFilePath(Hit.path_));
        QCOMPARE(Remaining, SortedPaths.mid(2));
        QByteArray Close;
        wire::Append(Close, quint32(Cursor.revision_));
        QVERIFY(Client.Request(Connection, Message::Close, Close, 2000));
        QVERIFY(!Client.Request(Connection, Message::Page, wire::Encode(Cursor), 2000));
        QCOMPARE(OrderedPaths(1, 3), NewOrder.mid(1, 3));
        const auto Row = Results()->rows_.front();
        QCOMPARE(Row.path_, Sample.fileName());
        QCOMPARE(Row.size_, quint64(13));
        const auto Total = [&] {
            const auto Page = Results();
            return Page ? qint64(Page->total_) : qint64(-1);
        };
        const auto NewPath = Source.filePath(QStringLiteral("보고서-변경.txt"));
        QVERIFY(Sample.rename(NewPath));
        const auto Renamed = [&] {
            const auto Page = Results();
            return Page && Page->rows_.size() == 1 && Page->rows_.front().path_ == NewPath;
        };
        QTRY_VERIFY_WITH_TIMEOUT(Renamed(), 10000);
        QVERIFY(Client.Request(Message::Shutdown).has_value());
        QVERIFY(Server.state() == QProcess::NotRunning || Server.waitForFinished(5000));
        Server.start(Exe, Arguments);
        QVERIFY(Server.waitForStarted(5000));
        QTRY_COMPARE_WITH_TIMEOUT(Total(), qint64(1), 10000);
        QVERIFY(Sample.remove());
        QTRY_COMPARE_WITH_TIMEOUT(Total(), qint64(0), 10000);
        QVERIFY(Sample.open(QIODevice::WriteOnly));
        QCOMPARE(Sample.write("again"), 5);
        Sample.close();
        QTRY_COMPARE_WITH_TIMEOUT(Total(), qint64(1), 10000);
        const auto Hello = Client.Request(Message::Hello, R"({"version":1})");
        QVERIFY(Hello.has_value());
        QCOMPARE(QJsonDocument::fromJson(*Hello).object().value("mode").toString(), "user");
        QVERIFY(!Client.Request(Message::Hello, R"({"version":0})").has_value());
        const auto Stats = Client.Request(Message::Stats);
        QVERIFY(Stats.has_value());
        QVERIFY(QJsonDocument::fromJson(*Stats).object().value("connections").toInt() >= 1);
        // Split a header across writes, then pipeline the next request on this connection.
        QLocalSocket Stream;
        Stream.connectToServer(Pipe);
        QVERIFY(Stream.state() == QLocalSocket::ConnectedState || Stream.waitForConnected(2000));
        const auto First = Frame(Message::Ping, 23, 0, {});
        const auto Second = Frame(Message::Ping, 24, 0, {});
        QCOMPARE(Stream.write(First.first(5)), 5);
        Stream.flush();
        QCOMPARE(Stream.write(First.sliced(5) + Second), First.size() - 5 + Second.size());
        Stream.flush();
        QDeadlineTimer Until(2000);
        while (Stream.bytesAvailable() < 2 * qint64(sizeof(FrameHeader))) {
            QVERIFY(!Until.hasExpired() && Stream.waitForReadyRead(int(Until.remainingTime())));
        }
        QCOMPARE(Stream.readAll(), Frame(Message::Ping, 23, Final, {}) + Frame(Message::Ping, 24, Final, {}));
        // A bad length closes only its connection, before allocating the advertised payload.
        const FrameHeader Bad{MaxPayload + 1, Message::Ping, 0, 25};
        QCOMPARE(Stream.write(reinterpret_cast<const char*>(&Bad), sizeof(Bad)), qint64(sizeof(Bad)));
        Stream.flush();
        QTRY_COMPARE_WITH_TIMEOUT(Stream.state(), QLocalSocket::UnconnectedState, 2000);
        QVERIFY(!Client.Request(Message::Shutdown, "unexpected").has_value());
        QCOMPARE(QProcess::execute(Exe, Arguments), 3);
        QVERIFY(Client.Request(Message::Shutdown).has_value());
        QVERIFY(Server.state() == QProcess::NotRunning || Server.waitForFinished(5000));
        QCOMPARE(Server.exitCode(), 0);
    }
};

QTEST_GUILESS_MAIN(IndexTest)
#include "tstIndex.moc"
