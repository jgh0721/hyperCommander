#include "stdafx.h"
#include "tstRecycleBin.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/recycle/recycleProvider.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <aclapi.h>
#include <sddl.h>

DECLARE_CMNLIBSV2_NAMESPACE

using namespace hc::operations;
using namespace hc::recycle;
using namespace hc::storage;

namespace
{
    using Op = hc::operations::FileOperation;
    constexpr qint64 Deleted = 1798160400000;   // 2026-12-25 01:00:00 UTC
    bool put(const QString& Path, const QByteArray& Bytes)
    {
        QFile File(Path);
        return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
    }
    QByteArray get(const QString& Path)
    {
        QFile File(Path);
        return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray("<없음>");
    }
    std::wstring wide(const QString& Path) { return QDir::toNativeSeparators(Path).toStdWString(); }

    // 볼륨을 탑재한 폴더처럼 꾸민 임시 휴지통. 실제 휴지통은 읽지도 쓰지도 않는다.
    class Bin
    {
    public:
        // Existing: 다른 프로세스가 만든 시험 폴더를 이어서 쓴다.
        explicit Bin(const QString& Existing = {}) : root_(Existing)
        {
            if (!root_.isEmpty()) { folder_ = OwnFolder(Root()); return; }
            folder_ = OwnFolder(Root()); QDir().mkpath(folder_);
            // 임시 폴더의 권한은 '상속됨' 표시 없이 내려간다. 셸이 휴지통에 넣을 때처럼 표시가 있는 상속으로 바꾼다.
            auto Path = folder_.toStdWString(); ACL Empty{}; InitializeAcl(&Empty, sizeof(Empty), ACL_REVISION);
            SetNamedSecurityInfoW(Path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, &Empty, nullptr);
        }
        QString Root() const { return root_.isEmpty() ? QDir::toNativeSeparators(dir_.path()) + u'\\' : root_; }
        QString Path(const QString& Name) const { return Root() + QDir::toNativeSeparators(Name); }
        const QString& Folder() const { return folder_; }
        QString Content(const QString& Tag) const { return folder_ + QStringLiteral("\\$R") + Tag; }
        QString Info(const QString& Tag) const { return folder_ + QStringLiteral("\\$I") + Tag; }
        // 지운 파일 하나를 만든다. 원래 위치는 임시 폴더 아래의 상대 경로다.
        bool Drop(const QString& Tag, const QString& Original, const QByteArray& Bytes, qint64 At = Deleted, int Version = 2) const
        {
            return put(Content(Tag), Bytes) && put(Info(Tag), EncodeInfo({Version, quint64(Bytes.size()), At, Path(Original)}));
        }
        bool DropFolder(const QString& Tag, const QString& Original, quint64 Size) const
        {
            return QDir().mkpath(Content(Tag)) && put(Info(Tag), EncodeInfo({2, Size, Deleted, Path(Original)}));
        }
        std::vector<EntrySnapshot> List(OperationContext Context = {}) const
        {
            auto Cursor = ViewProvider()->Enumerate(At(), Context).get();
            if (!Cursor.HasValue()) { qWarning() << Cursor.Failure().code_.c_str(); return {}; }
            std::vector<EntrySnapshot> Entries;
            for (;;) {
                auto Page = Cursor.Value()->Next(100, Context).get();
                if (!Page.HasValue()) return {};
                for (auto& Entry : Page.Value().entries_) Entries.push_back(std::move(Entry));
                if (Page.Value().end_) return Entries;
            }
        }
        Locator At() const { return {LocatorKind::Local, (Root() + QStringLiteral("$Recycle.Bin")).toStdString()}; }
        // 디스크에 남은 휴지통 파일 이름.
        QStringList Left() const { return QDir(folder_).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name); }
    private:
        QTemporaryDir dir_;
        QString root_, folder_;
    };

    using Answer = std::function<InteractionAnswer(const InteractionRequest&)>;
    JobResult run(FileOperationRequest Request, const Answer& Reply = {})
    {
        auto Prepared = PrepareFileOperation(std::move(Request));
        if (!Prepared.HasValue()) { qWarning() << Prepared.Failure().code_.c_str(); return {}; }
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Started = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_));
        if (!Started.HasValue()) { qWarning() << Started.Failure().code_.c_str(); return {}; }
        const auto Limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (Started.Value().completion_.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready) {
            if (std::chrono::steady_clock::now() > Limit) { qWarning() << "시간 초과"; return {}; }
            const auto State = Scheduler.Snapshot(Started.Value().id_);
            if (!State.HasValue() || State.Value().state_ != JobState::WaitingForUser || !State.Value().interaction_) continue;
            if (!Reply) { qWarning() << "뜻밖의 질문" << State.Value().interaction_->reason_.c_str(); (void)Scheduler.Cancel(Started.Value().id_); continue; }
            auto Value = Reply(*State.Value().interaction_); Value.requestId_ = State.Value().interaction_->id_;
            (void)Scheduler.Reply(Started.Value().id_, std::move(Value));
        }
        auto Result = Started.Value().completion_.get();
        if (Result.snapshot_.error_) qWarning() << Result.snapshot_.error_->code_.c_str();
        for (const auto& Item : Result.items_) if (Item.error_) qWarning() << Item.error_->code_.c_str();
        return Result;
    }
    FileOperationRequest takeRequest(Op Operation, const std::vector<EntrySnapshot>& Entries, const QString& To)
    {
        FileOperationRequest Request; Request.operation_ = Operation;
        const auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        for (const auto& Entry : Entries) Request.sources_.push_back({Entry, Reader, MakeNativeWritableStorage(LocatorKind::Local, Reader)});
        Request.destination_ = {LocatorKind::Local, QDir::toNativeSeparators(To).toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local));
        return Request;
    }
    QStringList names(const std::vector<EntrySnapshot>& Entries)
    {
        QStringList Names;
        for (const auto& Entry : Entries) Names.append(QString::fromStdString(Entry.name_));
        Names.sort();
        return Names;
    }
    // "상속 여부 · SID · 권한" 의 정렬한 목록.
    QStringList permissionsOf(const QString& Path)
    {
        PACL List = nullptr; PSECURITY_DESCRIPTOR Descriptor = nullptr; QStringList Lines;
        if (GetNamedSecurityInfoW(wide(Path).c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &List, nullptr, &Descriptor) || !List) return Lines;
        for (DWORD Index = 0; Index < List->AceCount; ++Index) {
            ACE_HEADER* Header = nullptr; if (!GetAce(List, Index, reinterpret_cast<void**>(&Header))) continue;
            auto* Ace = reinterpret_cast<ACCESS_ALLOWED_ACE*>(Header); LPWSTR Sid = nullptr;
            if (!ConvertSidToStringSidW(&Ace->SidStart, &Sid)) continue;
            Lines.append(QStringLiteral("%1 %2 %3 %4").arg(Header->AceFlags & INHERITED_ACE ? 1 : 0).arg(Header->AceType).arg(QString::fromWCharArray(Sid)).arg(Ace->Mask, 0, 16));
            LocalFree(Sid);
        }
        LocalFree(Descriptor);
        Lines.sort();
        return Lines;
    }
}

void RecycleBinTests::info()
{
    for (const int Version : {1, 2}) {
        const InfoRecord Record{Version, 1234567890123, Deleted, "C:\\폴더\\이름 😀.txt"};
        const auto Bytes = EncodeInfo(Record);
        QCOMPARE(Bytes.size(), Version == 1 ? 544 : 28 + 2 * (Record.originalPath_.size() + 1));
        const auto Read = ParseInfo(Bytes);
        QVERIFY(Read);
        QCOMPARE(Read->version_, Version); QCOMPARE(Read->size_, Record.size_);
        QCOMPARE(Read->deletedUtcMs_, Record.deletedUtcMs_); QCOMPARE(Read->originalPath_, Record.originalPath_);
        // 잘린 기록 · 모르는 버전 · 상대 경로는 원래 이름으로 쓰지 않는다.
        for (const int Size : {0, 8, 23, 27, 28}) QVERIFY(!ParseInfo(Bytes.left(Size)));
        auto Other = Bytes; Other[0] = 3; QVERIFY(!ParseInfo(Other));
    }
    auto Short = EncodeInfo({2, 1, Deleted, "C:\\a\\b.txt"}); Short.chop(2);
    QVERIFY(!ParseInfo(Short));
    QVERIFY(!ParseInfo(EncodeInfo({2, 1, Deleted, "b.txt"})));
    QVERIFY(!ParseInfo(EncodeInfo({2, 1, Deleted, "C:\\"})));
    QVERIFY(!ParseInfo(EncodeInfo({2, 1, Deleted, "C:\\a\\.."})));
    QCOMPARE(InfoPath("C:\\$Recycle.Bin\\S-1-5-21\\$RABC123.txt"), QString("C:\\$Recycle.Bin\\S-1-5-21\\$IABC123.txt"));
    QVERIFY(InfoPath("C:\\$Recycle.Bin\\S-1-5-21\\보통.txt").isEmpty());
}

void RecycleBinTests::locate()
{
    using Kind = Place::Kind;
    const auto Sid = CurrentSid();
    QVERIFY(Sid.startsWith("S-1-"));
    QCOMPARE(Locate("C:\\Users").kind_, Kind::None);
    QCOMPARE(Locate("C:\\$Recycle.Bin").kind_, Kind::Root);
    QVERIFY(Locate("C:/$RECYCLE.BIN/").IsView());
    QVERIFY(Locate("C:\\$Recycle.Bin\\" + Sid).IsView());
    const auto Other = Locate("C:\\$Recycle.Bin\\S-1-5-18");
    QCOMPARE(Other.kind_, Kind::User); QVERIFY(!Other.IsView());
    const auto Item = Locate("C:\\$Recycle.Bin\\" + Sid + "\\$RABC");
    QCOMPARE(Item.kind_, Kind::Item); QCOMPARE(Item.item_, "C:\\$Recycle.Bin\\" + Sid + "\\$RABC"); QCOMPARE(Item.RootPath(), QString("C:\\$Recycle.Bin"));
    const auto Inside = Locate(Item.item_ + "\\a\\b.txt");
    QCOMPARE(Inside.kind_, Kind::Inside); QCOMPARE(Inside.inner_, QString("a\\b.txt")); QCOMPARE(Inside.item_, Item.item_);
    // 이름만 같은 일반 폴더는 휴지통이 아니다.
    QTemporaryDir Dir; QVERIFY(QDir(Dir.path()).mkdir("$Recycle.Bin"));
    QCOMPARE(Locate(Dir.filePath("$Recycle.Bin")).kind_, Kind::None);
    QCOMPARE(Locate("\\\\server\\share\\$Recycle.Bin").kind_, Kind::None);
    QCOMPARE(ParentFolder("C:\\a.txt"), QString("C:\\")); QCOMPARE(ParentFolder("C:\\a\\b.txt"), QString("C:\\a"));
}

void RecycleBinTests::unique()
{
    std::vector<OutputName> Names{{"", "a.txt"}, {"", "A.TXT"}, {"", "a (2).txt"}, {"x", "a.txt"}, {"", "폴더.v1", true}, {"", "폴더.v1", true}, {"", "a.txt"}};
    MakeUnique(Names);
    QStringList Result; for (const auto& Name : Names) Result.append(Name.name_);
    QCOMPARE(Result, (QStringList{"a.txt", "A (3).TXT", "a (2).txt", "a.txt", "폴더.v1", "폴더.v1 (2)", "a (4).txt"}));
}

void RecycleBinTests::listing()
{
    Bin Test;
    QVERIFY(Test.Drop("AAA.txt", "문서\\회의록.txt", "내용"));
    QVERIFY(Test.Drop("BBB.txt", "메모\\회의록.txt", "다른 내용", Deleted - 86400000, 1));
    QVERIFY(Test.DropFolder("CCC", "작업\\배포 이전", 318400));
    QVERIFY(put(Test.Content("CCC") + "\\안.txt", "x"));
    QVERIFY(put(Test.Content("DDD.txt"), "기록 없음"));
    QVERIFY(put(Test.Content("EEE.txt"), "기록 손상") && put(Test.Info("EEE.txt"), "엉터리"));
    QVERIFY(put(Test.Info("ZZZ.txt"), EncodeInfo({2, 1, Deleted, Test.Path("사라짐.txt")})));
    QVERIFY(put(Test.Folder() + "\\desktop.ini", "[.ShellClassInfo]"));
    QVERIFY(SetFileAttributesW(wide(Test.Content("AAA.txt")).c_str(), FILE_ATTRIBUTE_HIDDEN));
    const auto Entries = Test.List();
    QCOMPARE(names(Entries), (QStringList{"$RDDD.txt", "$REEE.txt", "배포 이전", "회의록.txt", "회의록.txt"}));
    const auto Summary = LastSummary(Test.At());
    QCOMPARE(Summary.items_, 5); QCOMPARE(Summary.unknown_, 2); QCOMPARE(Summary.folders_, QStringList{Test.Folder()});
    for (const auto& Entry : Entries) {
        QCOMPARE(Entry.hints_.at("filesystemPath"), Entry.locator_.root_);
        QVERIFY(!(Entry.attributes_ & FILE_ATTRIBUTE_HIDDEN));
        const auto Path = QString::fromStdString(Entry.locator_.root_);
        if (Path.endsWith("AAA.txt")) {
            QCOMPARE(OriginalPath(Entry), Test.Path("문서\\회의록.txt")); QCOMPARE(DeletedUtcMs(Entry), std::optional<qint64>(Deleted));
            // 다시 읽을 때도 원래 이름이다.
            const auto Fresh = ViewProvider()->Resolve(Entry.locator_, {}).get();
            QVERIFY(Fresh.HasValue()); QCOMPARE(Fresh.Value().name_, Entry.name_); QCOMPARE(OriginalPath(Fresh.Value()), OriginalPath(Entry));
            QCOMPARE(DisplayPath(Path), QString("휴지통\\회의록.txt"));
        }
        if (Path.endsWith("BBB.txt")) QCOMPARE(DeletedUtcMs(Entry), std::optional<qint64>(Deleted - 86400000));
        if (Path.endsWith("CCC")) {
            QVERIFY(Entry.directory_); QCOMPARE(RecordedSize(Entry), std::optional<quint64>(318400));
            QCOMPARE(DisplayPath(Path + "\\안.txt"), QString("휴지통\\배포 이전\\안.txt"));
        }
        if (Path.endsWith("DDD.txt") || Path.endsWith("EEE.txt")) { QVERIFY(OriginalPath(Entry).isEmpty()); QVERIFY(!DeletedUtcMs(Entry)); }
    }
    // 지운 폴더 안은 디스크 그대로다.
    OperationContext Context;
    auto Inside = ViewProvider()->Enumerate({LocatorKind::Local, Test.Content("CCC").toStdString()}, Context).get();
    QVERIFY(Inside.HasValue()); QCOMPARE(Inside.Value()->Next(10, Context).get().Value().entries_.at(0).name_, std::string("안.txt"));
    // 아직 아무것도 지우지 않은 드라이브는 오류가 아니라 빈 목록이다.
    QVERIFY(QDir(Test.Folder()).removeRecursively());
    auto Reader = MakeNativeReadProvider(LocatorKind::Local);
    const auto Empty = ReadFolder(*Reader, Test.Folder(), Context);
    QVERIFY(Empty.HasValue()); QVERIFY(Empty.Value().items_.empty()); QVERIFY(!Empty.Value().exists_);
}

void RecycleBinTests::restore()
{
    Bin Test;
    QVERIFY(Test.Drop("AAA.txt", "문서\\회의록.txt", "첫째"));
    QVERIFY(Test.Drop("BBB.txt", "메모\\깊은\\회의록.txt", "둘째"));
    QVERIFY(Test.DropFolder("CCC", "작업\\배포 이전", 1)); QVERIFY(put(Test.Content("CCC") + "\\안.txt", "x"));
    QVERIFY(put(Test.Content("DDD.txt"), "기록 없음"));
    QVERIFY(QDir().mkpath(Test.Path("문서")));
    const QDateTime Written(QDate(2020, 1, 2), QTime(3, 4, 5));
    { QFile File(Test.Content("AAA.txt")); QVERIFY(File.open(QIODevice::ReadWrite)); QVERIFY(File.setFileTime(Written, QFileDevice::FileModificationTime)); }
    auto Plan = PlanRestore(Test.List(), ConflictPolicy::Ask);
    QVERIFY(Plan.HasValue());
    QCOMPARE(Plan.Value().requests_.size(), 1u); QCOMPARE(Plan.Value().skipped_.size(), 1u); QCOMPARE(Plan.Value().missingFolders_, 2);
    const auto Result = run(std::move(Plan.Value().requests_.front()));
    QCOMPARE(Result.snapshot_.state_, JobState::Completed);
    QCOMPARE(get(Test.Path("문서\\회의록.txt")), QByteArray("첫째")); QCOMPARE(QFileInfo(Test.Path("문서\\회의록.txt")).lastModified(), Written);
    QCOMPARE(get(Test.Path("메모\\깊은\\회의록.txt")), QByteArray("둘째"));
    QCOMPARE(get(Test.Path("작업\\배포 이전\\안.txt")), QByteArray("x"));
    // 되돌린 항목은 기록까지 사라지고, 이름을 모르는 항목은 그대로 남는다.
    QCOMPARE(Test.Left(), QStringList{"$RDDD.txt"});
}

void RecycleBinTests::permissions()
{
    Bin Test;
    QVERIFY(QDir().mkpath(Test.Path("문서")));
    // 원래 폴더에만 있는 상속 권한. 되돌린 파일이 이 권한을 다시 받아야 한다.
    PSECURITY_DESCRIPTOR Descriptor = nullptr; PACL List = nullptr; BOOL Present = FALSE, Default = FALSE;
    const auto Text = QStringLiteral("D:P(A;OICI;FA;;;%1)(A;OICI;FR;;;WD)").arg(CurrentSid());
    QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(reinterpret_cast<LPCWSTR>(Text.utf16()), SDDL_REVISION_1, &Descriptor, nullptr));
    QVERIFY(GetSecurityDescriptorDacl(Descriptor, &Present, &List, &Default));
    auto Folder = wide(Test.Path("문서"));
    QCOMPARE(SetNamedSecurityInfoW(Folder.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, List, nullptr), DWORD(ERROR_SUCCESS));
    LocalFree(Descriptor);
    QVERIFY(put(Test.Path("문서\\기준.txt"), "x"));
    QVERIFY(Test.Drop("AAA.txt", "문서\\회의록.txt", "첫째"));
    QVERIFY(Test.DropFolder("CCC", "문서\\폴더", 1)); QVERIFY(put(Test.Content("CCC") + "\\안.txt", "x"));
    const auto Expected = permissionsOf(Test.Path("문서\\기준.txt"));
    QCOMPARE(Expected.size(), 2);
    QVERIFY(permissionsOf(Test.Content("AAA.txt")) != Expected);
    auto Plan = PlanRestore(Test.List(), ConflictPolicy::Ask); QVERIFY(Plan.HasValue());
    QCOMPARE(run(std::move(Plan.Value().requests_.front())).snapshot_.state_, JobState::Completed);
    QCOMPARE(permissionsOf(Test.Path("문서\\회의록.txt")), Expected);
    QCOMPARE(permissionsOf(Test.Path("문서\\폴더\\안.txt")), Expected);
    QVERIFY(Test.Left().isEmpty());
}

// 직접 준 권한은 되돌린 뒤에도 남는다.
void RecycleBinTests::ownPermissions()
{
    Bin Test;
    QVERIFY(QDir().mkpath(Test.Path("문서"))); QVERIFY(Test.Drop("AAA.txt", "문서\\회의록.txt", "첫째"));
    PSECURITY_DESCRIPTOR Descriptor = nullptr; PACL Old = nullptr, List = nullptr; auto Path = wide(Test.Content("AAA.txt"));
    QCOMPARE(GetNamedSecurityInfoW(Path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &Old, nullptr, &Descriptor), DWORD(ERROR_SUCCESS));
    SID_IDENTIFIER_AUTHORITY World = SECURITY_WORLD_SID_AUTHORITY; PSID Everyone = nullptr; QVERIFY(AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone));
    EXPLICIT_ACCESSW Access{}; Access.grfAccessPermissions = FILE_GENERIC_READ; Access.grfAccessMode = GRANT_ACCESS; Access.Trustee.TrusteeForm = TRUSTEE_IS_SID; Access.Trustee.ptstrName = static_cast<LPWSTR>(Everyone);
    QCOMPARE(SetEntriesInAclW(1, &Access, Old, &List), DWORD(ERROR_SUCCESS)); QCOMPARE(SetNamedSecurityInfoW(Path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, List, nullptr), DWORD(ERROR_SUCCESS));
    LocalFree(List); LocalFree(Descriptor); FreeSid(Everyone);
    const auto Own = permissionsOf(Test.Content("AAA.txt")).filter(QRegularExpression("^0 ")); QCOMPARE(Own.size(), 1);
    auto Plan = PlanRestore(Test.List(), ConflictPolicy::Ask); QVERIFY(Plan.HasValue());
    QCOMPARE(run(std::move(Plan.Value().requests_.front())).snapshot_.state_, JobState::Completed);
    QCOMPARE(permissionsOf(Test.Path("문서\\회의록.txt")).filter(QRegularExpression("^0 ")), Own);
}

// 복원하는 도중에 프로그램을 강제로 끝내도 모든 파일은 휴지통이나 원래 위치에 온전히 있고, 이어서 복원하면 끝난다.
void RecycleBinTests::killed_data()
{
    QTest::addColumn<int>("after");
    for (const int After : {1, 60, 200}) QTest::addRow("after%d", After) << After;
}
void RecycleBinTests::killed()
{
    if (const auto Child = qEnvironmentVariable("HC_RECYCLE_CHILD"); !Child.isEmpty()) {
        Bin Test(Child); auto Plan = PlanRestore(Test.List(), ConflictPolicy::Ask); QVERIFY(Plan.HasValue());
        run(std::move(Plan.Value().requests_.front())); return;
    }
    QFETCH(int, after);
    constexpr int Count = 400; Bin Test;
    const auto Text = [](int Index) { return QByteArray(3000 + Index, char('a' + Index % 26)); };
    for (int Index = 0; Index < Count; ++Index) QVERIFY(Test.Drop(QStringLiteral("K%1.txt").arg(Index, 5, 10, QChar(u'0')), QStringLiteral("문서\\항목 %1.txt").arg(Index), Text(Index)));
    QProcess Child; auto Environment = QProcessEnvironment::systemEnvironment(); Environment.insert("HC_RECYCLE_CHILD", Test.Root()); Child.setProcessEnvironment(Environment);
    Child.start(QCoreApplication::applicationFilePath(), {"killed:after1", "-o", QDir(Test.Root()).filePath("child.txt") + ",txt"}); QVERIFY(Child.waitForStarted());
    const auto Restored = [&] { return int(QDir(Test.Path("문서")).entryList(QDir::Files).size()); };
    const auto Limit = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (Restored() < after && Child.state() == QProcess::Running && std::chrono::steady_clock::now() < Limit) { Child.waitForFinished(1); }
    Child.kill(); QVERIFY(Child.waitForFinished(10000));
    const int Reached = Restored(); qInfo().noquote() << "멈춘 때 복원된 수" << Reached << "/" << Count; QVERIFY(Reached >= after);
    for (int Index = 0; Index < Count; ++Index) {
        const auto Home = Test.Path(QStringLiteral("문서\\항목 %1.txt").arg(Index)), Stored = Test.Content(QStringLiteral("K%1.txt").arg(Index, 5, 10, QChar(u'0')));
        QVERIFY2(QFile::exists(Home) != QFile::exists(Stored), qPrintable(Home)); QCOMPARE(get(QFile::exists(Home) ? Home : Stored), Text(Index));
        QVERIFY2(QFile::exists(Home) || QFile::exists(Test.Info(QStringLiteral("K%1.txt").arg(Index, 5, 10, QChar(u'0')))), qPrintable(Stored));   // 남은 항목은 원래 이름도 남아 있다
    }
    if (Reached < Count) {
        auto Plan = PlanRestore(Test.List(), ConflictPolicy::Ask); QVERIFY(Plan.HasValue()); QCOMPARE(run(std::move(Plan.Value().requests_.front())).snapshot_.state_, JobState::Completed);
    }
    QCOMPARE(Restored(), Count);
    auto Clean = PlanEmpty({Test.Root()}, {}); QVERIFY(Clean.HasValue());   // 짝을 잃은 기록은 비울 때 함께 지운다
    if (!Clean.Value().sources_.empty()) run(std::move(Clean.Value()));
    QVERIFY(Test.Left().isEmpty()); QCOMPARE(Restored(), Count);
}

void RecycleBinTests::conflict_data()
{
    QTest::addColumn<int>("policy"); QTest::addColumn<QByteArray>("kept"); QTest::addColumn<QByteArray>("second"); QTest::addColumn<int>("left");
    QTest::newRow("둘 다 남기기") << int(ConflictPolicy::KeepBoth) << QByteArray("있던 것") << QByteArray("지운 것") << 0;
    QTest::newRow("덮어쓰기") << int(ConflictPolicy::Replace) << QByteArray("지운 것") << QByteArray("<없음>") << 0;
    QTest::newRow("건너뛰기") << int(ConflictPolicy::Skip) << QByteArray("있던 것") << QByteArray("<없음>") << 2;
}

void RecycleBinTests::conflict()
{
    QFETCH(int, policy); QFETCH(QByteArray, kept); QFETCH(QByteArray, second); QFETCH(int, left);
    Bin Test;
    QVERIFY(Test.Drop("AAA.txt", "문서\\계획.v1.txt", "지운 것"));
    QVERIFY(QDir().mkpath(Test.Path("문서"))); QVERIFY(put(Test.Path("문서\\계획.v1.txt"), "있던 것"));
    auto Plan = PlanRestore(Test.List(), ConflictPolicy(policy)); QVERIFY(Plan.HasValue());
    run(std::move(Plan.Value().requests_.front()));
    QCOMPARE(get(Test.Path("문서\\계획.v1.txt")), kept); QCOMPARE(get(Test.Path("문서\\계획.v1 (2).txt")), second);
    QCOMPARE(Test.Left().size(), left);
}

void RecycleBinTests::ask()
{
    Bin Test;
    QVERIFY(QDir().mkpath(Test.Path("문서")));
    for (const QString Name : {"가", "나", "다"}) {
        QVERIFY(Test.Drop(Name + ".txt", "문서\\" + Name + ".txt", "지운 것")); QVERIFY(put(Test.Path("문서\\" + Name + ".txt"), "있던 것"));
    }
    auto Plan = PlanRestore(Test.List(), ConflictPolicy::Ask); QVERIFY(Plan.HasValue());
    int Questions = 0; bool Offered = false;
    const auto Result = run(std::move(Plan.Value().requests_.front()), [&](const InteractionRequest& Request) {
        ++Questions;
        const auto Has = [&](InteractionChoice Choice) { return std::ranges::count(Request.choices_, Choice) == 1; };
        Offered = Has(InteractionChoice::RenameIncoming) && Has(InteractionChoice::RenameIncomingAll) && Has(InteractionChoice::Replace) && Has(InteractionChoice::Skip) && Has(InteractionChoice::Rename);
        return InteractionAnswer{{}, InteractionChoice::RenameIncomingAll};
    });
    QCOMPARE(Result.snapshot_.state_, JobState::Completed);
    QVERIFY(Offered); QCOMPARE(Questions, 1);
    for (const QString Name : {"가", "나", "다"}) {
        QCOMPARE(get(Test.Path("문서\\" + Name + ".txt")), QByteArray("있던 것")); QCOMPARE(get(Test.Path("문서\\" + Name + " (2).txt")), QByteArray("지운 것"));
    }
    QVERIFY(Test.Left().isEmpty());
}

void RecycleBinTests::take_data()
{
    QTest::addColumn<bool>("move");
    QTest::newRow("복사") << false; QTest::newRow("이동") << true;
}

void RecycleBinTests::take()
{
    QFETCH(bool, move);
    Bin Test;
    QVERIFY(Test.Drop("AAA.txt", "하나\\회의록.txt", "첫째")); QVERIFY(Test.Drop("BBB.txt", "둘\\회의록.txt", "둘째"));
    QVERIFY(Test.DropFolder("CCC", "작업\\배포 이전", 1)); QVERIFY(put(Test.Content("CCC") + "\\안.txt", "x"));
    QVERIFY(QDir().mkpath(Test.Path("대상")));
    auto Request = takeRequest(move ? Op::Move : Op::Copy, Test.List(), Test.Path("대상"));
    // '모두 덮어쓰기' 여도 함께 꺼낸 항목끼리는 덮지 않는다.
    Request.conflict_ = ConflictPolicy::Replace;
    QVERIFY(Adapt(Request, Transfer::Take).HasValue()); QVERIFY(bool(Request.finished_));
    QCOMPARE(run(std::move(Request)).snapshot_.state_, JobState::Completed);
    QCOMPARE(QDir(Test.Path("대상")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name), (QStringList{"배포 이전", "회의록 (2).txt", "회의록.txt"}));
    QCOMPARE((QSet<QByteArray>{get(Test.Path("대상\\회의록.txt")), get(Test.Path("대상\\회의록 (2).txt"))}), (QSet<QByteArray>{"첫째", "둘째"}));
    QCOMPARE(get(Test.Path("대상\\배포 이전\\안.txt")), QByteArray("x"));
    QCOMPARE(Test.Left().size(), move ? 0 : 6);
}

void RecycleBinTests::otherDrive()
{
    const auto Target = qEnvironmentVariable("HC_RECYCLE_OTHER_DRIVE");
    if (Target.isEmpty()) QSKIP("HC_RECYCLE_OTHER_DRIVE: 다른 볼륨의 쓸 수 있는 폴더");
    QTemporaryDir To(Target + "/hc-recycle-XXXXXX"); QVERIFY(To.isValid());
    Bin Test;
    QVERIFY(Test.Drop("AAA.txt", "하나\\회의록.txt", "첫째")); QVERIFY(Test.Drop("BBB.txt", "둘\\회의록.txt", "둘째"));
    QVERIFY(Test.DropFolder("CCC", "작업\\배포 이전", 1)); QVERIFY(put(Test.Content("CCC") + "\\안.txt", "x"));
    QVERIFY(put(To.filePath("회의록.txt"), "있던 것"));
    auto Request = takeRequest(Op::Move, Test.List(), To.path()); Request.conflict_ = ConflictPolicy::KeepBoth;
    QVERIFY(Adapt(Request, Transfer::Take).HasValue());
    QCOMPARE(run(std::move(Request)).snapshot_.state_, JobState::Completed);
    const auto Files = QDir(To.path()).entryList(QDir::Files, QDir::Name);
    QCOMPARE(Files.size(), 3); QCOMPARE(get(To.filePath("회의록.txt")), QByteArray("있던 것"));
    QCOMPARE(get(To.filePath("배포 이전/안.txt")), QByteArray("x"));
    QVERIFY(Test.Left().isEmpty());
}

void RecycleBinTests::purge()
{
    Bin Test;
    QVERIFY(Test.Drop("AAA.txt", "문서\\가.txt", "x")); QVERIFY(Test.Drop("BBB.txt", "문서\\나.txt", "x"));
    QVERIFY(Test.DropFolder("CCC", "문서\\폴더", 1)); QVERIFY(put(Test.Content("CCC") + "\\안.txt", "x"));
    QVERIFY(SetFileAttributesW(wide(Test.Content("AAA.txt")).c_str(), FILE_ATTRIBUTE_READONLY));
    auto Entries = Test.List();
    std::erase_if(Entries, [](const EntrySnapshot& Entry) { return Entry.name_ == "나.txt"; });
    auto Request = takeRequest(Op::Delete, Entries, {}); Request.destination_ = {}; Request.destinationWriter_ = {};
    Request.deleteMode_ = DeleteMode::Permanent; Request.confirmDelete_ = false; Request.readOnly_ = ReadOnlyPolicy::Allow;
    QVERIFY(Adapt(Request, Transfer::Purge).HasValue());
    QCOMPARE(run(std::move(Request)).snapshot_.state_, JobState::Completed);
    QCOMPARE(Test.Left(), (QStringList{"$IBBB.txt", "$RBBB.txt"}));
}

void RecycleBinTests::empty()
{
    Bin Test;
    QVERIFY(Test.Drop("AAA.txt", "문서\\가.txt", "x")); QVERIFY(put(Test.Content("DDD.txt"), "기록 없음"));
    QVERIFY(put(Test.Info("ZZZ.txt"), EncodeInfo({2, 1, Deleted, Test.Path("사라짐.txt")})));
    QVERIFY(put(Test.Folder() + "\\desktop.ini", "x"));
    const auto Other = Test.Root() + "$Recycle.Bin\\S-1-5-21-1-2-3-1001";
    QVERIFY(QDir().mkpath(Other)); QVERIFY(put(Other + "\\$RAAA.txt", "남의 것"));
    auto Request = PlanEmpty({Test.Root()}, {}); QVERIFY(Request.HasValue());
    QCOMPARE(Request.Value().sources_.size(), 2u); QCOMPARE(Request.Value().presentation_, std::optional(JobKind::RecycleEmpty));
    QCOMPARE(run(std::move(Request.Value())).snapshot_.state_, JobState::Completed);
    QCOMPARE(Test.Left(), QStringList{"desktop.ini"});
    QCOMPARE(get(Other + "\\$RAAA.txt"), QByteArray("남의 것"));
    // 지울 항목 없이 짝 잃은 기록만 남은 경우.
    QVERIFY(put(Test.Info("ZZZ.txt"), "x"));
    auto Again = PlanEmpty({Test.Root()}, {}); QVERIFY(Again.HasValue()); QVERIFY(Again.Value().sources_.empty());
    QCOMPARE(Test.Left(), QStringList{"desktop.ini"});
}

void RecycleBinTests::chosen()
{
    Bin Test;
    QVERIFY(Test.Drop("AAA.txt", "문서\\가.txt", "12345")); QVERIFY(Test.Drop("BBB.txt", "문서\\나.txt", "123")); QVERIFY(Test.DropFolder("CCC", "문서\\폴더", 7));
    QVERIFY(put(Test.Content("CCC") + "\\안.txt", "x")); QVERIFY(put(Test.Content("CCC") + "\\밖.txt", "x"));
    const auto Totals = CountOwn({Test.Root()}); QVERIFY(Totals); QCOMPARE(Totals->items_, 3); QCOMPARE(Totals->bytes_, quint64(15));
    QVERIFY(CountOwn({Test.Root() + "없는 폴더\\"}).value_or(BinTotals{}).items_ == 0);
    // 고른 항목만 지운다. 짝 기록도 함께 없어진다.
    auto Entries = Test.List(); std::erase_if(Entries, [](const EntrySnapshot& Entry) { return Entry.name_ != "가.txt"; }); QCOMPARE(Entries.size(), 1u);
    auto Request = PlanPurge(std::move(Entries), {}); QVERIFY(Request.HasValue()); QCOMPARE(run(std::move(Request.Value())).snapshot_.state_, JobState::Completed);
    QCOMPARE(Test.Left(), (QStringList{"$IBBB.txt", "$ICCC", "$RBBB.txt", "$RCCC"}));
    // 지운 폴더 안의 파일 하나만 지운다. 폴더와 기록은 남는다.
    const auto Reader = MakeNativeReadProvider(LocatorKind::Local);
    auto Inner = Reader->Resolve({LocatorKind::Local, (Test.Content("CCC") + "\\안.txt").toStdString()}, {}).get(); QVERIFY(Inner.HasValue());
    auto Within = PlanPurge({Inner.Value()}, {}); QVERIFY(Within.HasValue()); QCOMPARE(run(std::move(Within.Value())).snapshot_.state_, JobState::Completed);
    QVERIFY(!QFile::exists(Test.Content("CCC") + "\\안.txt")); QCOMPARE(get(Test.Content("CCC") + "\\밖.txt"), QByteArray("x")); QVERIFY(QFile::exists(Test.Info("CCC")));
}

// 권한이 없는 드라이브: 실제 FAT32 · exFAT 볼륨이 있을 때만 확인한다( VM 의 임시 VHDX ).
void RecycleBinTests::shared()
{
    const auto At = Locate("Z:\\$RECYCLE.BIN\\$RAAA.txt"); QCOMPARE(At.kind_, Place::Kind::Item); QVERIFY(At.Own()); QVERIFY(At.sid_.isEmpty()); QCOMPARE(At.item_, QString("Z:\\$RECYCLE.BIN\\$RAAA.txt"));
    const auto Within = Locate("Z:\\$RECYCLE.BIN\\$RCCC\\안\\파일.txt"); QCOMPARE(Within.kind_, Place::Kind::Inside); QCOMPARE(Within.item_, QString("Z:\\$RECYCLE.BIN\\$RCCC")); QCOMPARE(Within.inner_, QStringLiteral("안\\파일.txt"));
    QCOMPARE(Locate("Z:\\$RECYCLE.BIN\\다른 폴더").kind_, Place::Kind::None);
    const auto Volumes = qEnvironmentVariable("HC_RECYCLE_SHARED").split(u';', Qt::SkipEmptyParts);
    if (Volumes.isEmpty()) QSKIP("HC_RECYCLE_SHARED: 권한이 없는 볼륨의 루트( ; 로 구분 )");
    for (const auto& Volume : Volumes) {
        const auto Folder = OwnFolder(Volume); QCOMPARE(Folder, BinRoot(Volume)); QVERIFY(QDir().mkpath(Folder)); QVERIFY(QDir().mkpath(Volume + "문서"));
        QVERIFY(put(Folder + "\\$RHC1.txt", "되살림") && put(Folder + "\\$IHC1.txt", EncodeInfo({2, 9, Deleted, Volume + "문서\\돌아온 파일.txt"})));
        const auto Totals = CountOwn({Volume}); QVERIFY(Totals && Totals->items_ >= 1);
        auto Cursor = ViewProvider()->Enumerate({LocatorKind::Local, Folder.toStdString()}, {}).get(); QVERIFY(Cursor.HasValue());
        auto Page = Cursor.Value()->Next(100, {}).get(); QVERIFY(Page.HasValue()); std::vector<EntrySnapshot> Mine;
        for (const auto& Entry : Page.Value().entries_) { QVERIFY(!QString::fromStdString(Entry.name_).startsWith("$I")); if (Entry.name_ == "돌아온 파일.txt") Mine.push_back(Entry); }
        QCOMPARE(Mine.size(), 1u);
        auto Plan = PlanRestore(Mine, ConflictPolicy::Skip); QVERIFY(Plan.HasValue()); QCOMPARE(Plan.Value().requests_.size(), 1u);
        QCOMPARE(run(std::move(Plan.Value().requests_.front())).snapshot_.state_, JobState::Completed);
        QCOMPARE(get(Volume + "문서\\돌아온 파일.txt"), QByteArray("되살림")); QVERIFY(!QFile::exists(Folder + "\\$IHC1.txt") && !QFile::exists(Folder + "\\$RHC1.txt"));
        QFile::remove(Volume + "문서\\돌아온 파일.txt");
    }
}

void RecycleBinTests::handedOver()
{
    Bin Test;
    QVERIFY(Test.Drop("AAA.txt", "하나\\같음.txt", "1")); QVERIFY(Test.Drop("BBB.txt", "둘\\같음.txt", "2"));
    const auto Bytes = FileNameMap({Test.Content("AAA.txt"), Test.Content("BBB.txt")});
    QCOMPARE(QString::fromUtf16(reinterpret_cast<const char16_t*>(Bytes.constData()), Bytes.size() / 2), QStringLiteral("같음.txt") + QChar::Null + QStringLiteral("같음 (2).txt") + QChar::Null + QChar::Null);
    QVERIFY(FileNameMap({Test.Path("일반.txt")}).isEmpty());
    // 다른 프로그램이 가져간 항목의 기록만 지운다.
    QVERIFY(QFile::rename(Test.Content("AAA.txt"), Test.Path("가져감.txt")));
    QVERIFY(ForgetTaken({Test.Content("AAA.txt"), Test.Content("BBB.txt")})); QCOMPARE(Test.Left(), (QStringList{"$IBBB.txt", "$RBBB.txt"}));
    QVERIFY(!ForgetTaken({Test.Content("BBB.txt")}));
}

void RecycleBinTests::scale()
{
    const auto Count = qEnvironmentVariableIntValue("HC_RECYCLE_SCALE");
    if (!Count) QSKIP("HC_RECYCLE_SCALE: 항목 수");
    Bin Test;
    for (int Index = 0; Index < Count; ++Index) QVERIFY(Test.Drop(QStringLiteral("%1.txt").arg(Index, 6, 10, QChar(u'0')), QStringLiteral("문서\\항목 %1.txt").arg(Index), "x"));
    for (const auto* Name : {"처음", "다시"}) {
        QElapsedTimer Time; Time.start();
        QCOMPARE(Test.List().size(), std::size_t(Count));
        qInfo().noquote() << Name << Count << "개" << Time.elapsed() << "ms";
    }
}

QTEST_GUILESS_MAIN(RecycleBinTests)
