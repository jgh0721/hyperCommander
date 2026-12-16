#include "stdafx.h"
#include "tstTagWrite.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/meta/safeTagWriter.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/tagReader.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagPatch.hpp"
#include "pluginHost/pipeChannel.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/meta/metaStore.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <winioctl.h>
#include <winnetwk.h>
#include <QScopeGuard>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcTagWriteTests, "hc.tests.TagWrite")

namespace {
    using namespace hc;
    using namespace hc::meta;
    using namespace hc::operations;
    QByteArray readAll(const QString& Path)
    {
        QFile File(Path);
        return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{};
    }
    bool save(const QString& Name, QByteArray Data)
    {
        QFile File(Name);
        return File.open(QIODevice::WriteOnly) && File.write(Data)==Data.size();
    }
    QByteArray sample(const QString& Ext)
    {
        return readAll(QCoreApplication::applicationDirPath()+"/tag-data/core/sample."+Ext);
    }
    FileKey key(const QString& Name)
    {
        plugins::WinHandle File(CreateFileW(Name.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        return OpenedKey(File.Get(),Name).value_or(FileKey{});
    }
    ChangeSet edit(const QString& Name)
    {
        return {key(Name),{{Name.endsWith(".jpg") ? "tag.comment" : "tag.title",Type::Text,
            {{QString("HC synthetic")}},{{QString("HC rewritten")}}}}};
    }
    QString run(ChangeSet Set, WriteOptions Options, QString* Reason = nullptr)
    {
        FileJobService Jobs(FileJobService::Events(),QDir(Options.config_).filePath("jobs"),false,false,2);
        auto Submitted = SafeTagWriter::Submit(Jobs,std::move(Set),std::move(Options));
        if (!Submitted.HasValue()) return QString::fromStdString(Submitted.Failure().code_);
        const auto Result = Submitted.Value().completion_.get().snapshot_;
        if (Result.state_==JobState::Completed) return {};
        if (Reason && Result.error_) *Reason = QString::fromStdString(Result.error_->userAction_);
        return Result.error_ ? QString::fromStdString(Result.error_->code_) : "unknown";
    }
    QString journal(const QString& Dir) { return QDir(Dir).filePath("meta/journal.db"); }

    QByteArray jpeg()
    {
        // One little-endian EXIF description plus the original compressed scan.
        auto Photo = sample("jpg");
        const auto Rest = 4+qFromBigEndian<quint16>(Photo.constData()+4);
        auto Tiff = QByteArray::fromHex("49492a000800000001000e0102000d0000001a00000000000000");
        Tiff += QByteArray("HC synthetic\0",13);
        QByteArray App = QByteArray::fromHex("ffd8ffe10000457869660000");
        qToBigEndian<quint16>(quint16(Tiff.size()+8),App.data()+4);
        return App+Tiff+Photo.mid(Rest);
    }

    bool padded(const QString& Path)
    {
        auto Movie = sample("mp4");
        for (const auto& Name : {"moov","udta","meta","ilst","\xa9nam"}) {
            const auto At = Movie.lastIndexOf(Name)-4;
            if (At<0) return false;
            qToBigEndian<quint32>(qFromBigEndian<quint32>(Movie.constData()+At)+64, Movie.data()+At);
        }
        Movie += QByteArray::fromHex("0000004066726565")+QByteArray(56,0);
        Movie += QByteArray::fromHex("4000000066726565");
        if (!save(Path,Movie)) return false;
        plugins::WinHandle File(CreateFileW(Path.toStdWString().c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr));
        LARGE_INTEGER At{};
        At.QuadPart = Movie.size()-8+(1LL<<30);
        DWORD Out{};
        return DeviceIoControl(File.Get(),FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&Out,nullptr)
            && SetFilePointerEx(File.Get(),At,nullptr,FILE_BEGIN) && SetEndOfFile(File.Get());
    }
}

void TagWriteTests::admission()
{
    using namespace hc::plugins;
    QCOMPARE(int(WireKind::MetadataQuery),22);
    QVERIFY(!EncodeHeader({{1,0},WireKind::MetadataWrite,1,1}).HasValue());
    QVERIFY(EncodeHeader({{2,0},WireKind::MetadataWrite,1,1}).HasValue());
    auto Options = tag::BuiltinTagOptions();
    QVERIFY(Options);
    auto Host = PluginProcess::Start(Options->executable_,Options->manifestPath_,Options->approval_);
    QVERIFY(Host.HasValue());
    QVERIFY(!Host.Value()->DataCall(WireKind::MetadataWrite,{{"op","tag.writeCopy"}}).HasValue());
    QVERIFY(!Host.Value()->TagWriteCopy(0,"mp3","tag.title","a","b").HasValue());
    QTemporaryDir Dir;
    const auto Path = Dir.filePath("original.mp3");
    QVERIFY(save(Path,sample("mp3")));
    {
        WinHandle Original(CreateFileW(Path.toStdWString().c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr));
        QVERIFY(Original.Valid());
        QVERIFY(!Host.Value()->TagWriteCopy(reinterpret_cast<uintptr_t>(Original.Get()),"mp3","tag.title","HC synthetic","HC rewritten").HasValue());
    }
    QCOMPARE(readAll(Path),sample("mp3"));
    Options->approval_.granted_.erase(Permission::WriteContent);
    QVERIFY(!PluginProcess::Start(Options->executable_,Options->manifestPath_,Options->approval_).HasValue());
}

void TagWriteTests::policy()
{
    WriteOptions O;
    QCOMPARE(O.thresholdGiB_,2);
    for (int T : {1,2,4,8}) {
        O.thresholdGiB_ = T;
        const auto At = qint64(T)<<30;
        O.video_ = VideoPolicy::PreferPadding;
        O.rangeApproved_ = true;
        O.unattended_ = false;
        QCOMPARE(SafeTagWriter::Policy(O,At-1,true),WriteMode::Copy);
        QCOMPARE(SafeTagWriter::Policy(O,At,true),WriteMode::Range);
        QCOMPARE(SafeTagWriter::Policy(O,At,false),WriteMode::Copy);
        O.unattended_ = true;
        QCOMPARE(SafeTagWriter::Policy(O,At,true),WriteMode::Hold);
        O.unattended_ = false;
        O.rangeApproved_ = false;
        QCOMPARE(SafeTagWriter::Policy(O,At,true),WriteMode::Hold);
        O.video_ = VideoPolicy::PaddingOnly;
        QCOMPARE(SafeTagWriter::Policy(O,At,false),WriteMode::Hold);
        O.video_ = VideoPolicy::Copy;
        QCOMPARE(SafeTagWriter::Policy(O,At,true),WriteMode::Copy);
        O.video_ = VideoPolicy::ReadOnly;
        QCOMPARE(SafeTagWriter::Policy(O,At-1,false),WriteMode::Hold);
    }
}

void TagWriteTests::audio()
{
    QTemporaryDir Dir;
    auto Path = Dir.filePath("song.mp3");
    QVERIFY(save(Path,sample("mp3")));
    const auto Set = edit(Path);
    WriteOptions Audio{Dir.path(),"audio"};
    Audio.recoveryDays_=7;
    Audio.backupOriginal_=true;
    QCOMPARE(run(Set,Audio),QString());
    QDir Backup(Dir.filePath("meta/trash"));
    const auto Copies=Backup.entryList({"*-song.mp3"},QDir::Files);
    QCOMPARE(Copies.size(),1);
    QCOMPARE(readAll(Backup.filePath(Copies.first())),sample("mp3"));
    JournalStore History(journal(Dir.path()));
    auto Entries = History.Entries("audio");
    QVERIFY(Entries && Entries->size()==1);
    const auto& E = Entries->first();
    QCOMPARE(E.phase_,Phase::Done);
    QCOMPARE(History.Inspect(E),Evidence::Replacement);
    QCOMPARE(readAll(E.recovery_),sample("mp3"));
    QCOMPARE(readAll(Path),sample("mp3").replace("HC synthetic","HC rewritten"));
    QCOMPARE(key(Path).rev_.mtime_,Set.expected_.rev_.mtime_);
    QVERIFY(key(Path).fileId_!=Set.expected_.fileId_);
    auto Package = tag::BuiltinTagOptions();
    QVERIFY(Package);
    SqliteMetaStore Cache(Dir.filePath("meta/meta.db"),QString::fromStdString(Package->approval_.reviewed_.sha256_));
    auto Hit = Cache.ReadBatch({key(Path)}).first();
    QCOMPARE(Hit.state_,ReadState::Hit);
    QCOMPARE(Hit.fields_.value("tag.title"),Set.changes_.first().values_);
    QVERIFY(History.Expire(E.expires_-1));
    QVERIFY(QFile::exists(E.recovery_));
    QVERIFY(History.Expire(E.expires_));
    QVERIFY(!QFile::exists(E.recovery_));
}

void TagWriteTests::recovery()
{
    for (const auto Attributes : {FILE_ATTRIBUTE_ARCHIVE,FILE_ATTRIBUTE_HIDDEN,FILE_ATTRIBUTE_READONLY,
            FILE_ATTRIBUTE_ARCHIVE|FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_READONLY,FILE_ATTRIBUTE_NORMAL}) {
        for (int Days : {0,7}) {
            QTemporaryDir Dir;
            const auto Path=Dir.filePath("song.mp3");
            QVERIFY(save(Path,sample("mp3")));
            QVERIFY(SetFileAttributesW(Path.toStdWString().c_str(),Attributes));
            const auto Reset=qScopeGuard([&]{ SetFileAttributesW(Path.toStdWString().c_str(),FILE_ATTRIBUTE_NORMAL); });
            const auto Initial=GetFileAttributesW(Path.toStdWString().c_str());
            WriteOptions Options{Dir.path(),"recovery"};
            Options.recoveryDays_=Days;
            QCOMPARE(run(edit(Path),Options),QString());
            QCOMPARE(GetFileAttributesW(Path.toStdWString().c_str()),Initial);
            const auto Files=QDir(Dir.path()).entryList({"*.bak"},QDir::Files|QDir::Hidden);
            QCOMPARE(Files.size(),Days ? 1 : 0);
            JournalStore Db(journal(Dir.path()));
            auto Entries=Db.Entries();
            QVERIFY(Entries && Entries->size()==1);
            const auto E=Entries->first();
            QCOMPARE(E.attributes_,Initial);
            if (!Days) { QVERIFY(E.recovery_.isEmpty()); continue; }
            QVERIFY(GetFileAttributesW(E.recovery_.toStdWString().c_str()) & FILE_ATTRIBUTE_HIDDEN);
            QVERIFY(Db.Undo("recovery",[&](const auto& Item) {
                return SetFileAttributesW(Path.toStdWString().c_str(),FILE_ATTRIBUTE_NORMAL) &&
                    MoveFileExW(Item.recovery_.toStdWString().c_str(),Path.toStdWString().c_str(),MOVEFILE_REPLACE_EXISTING);
            }));
            QCOMPARE(readAll(Path),sample("mp3"));
            QCOMPARE(GetFileAttributesW(Path.toStdWString().c_str()),Initial);
        }
    }
}

void TagWriteTests::loopRecovery()
{
    const auto Share=qEnvironmentVariable("HC_TAG_RECOVERY_SHARE");
    if (Share.isEmpty()) QSKIP("VM loopback recovery fixture required");
    QVERIFY(Share.startsWith("//localhost/hc-recovery-") && Share.endsWith("$/"));
    QVERIFY(readAll(Share+".owner").trimmed()=="hc-recovery-test");
    QTemporaryDir Config;
    for (int Days : {0,7}) {
        const auto Path=Share+QString::number(Days)+".mp3";
        QVERIFY(save(Path,sample("mp3")));
        WriteOptions Options{Config.path(),QString::number(Days)};
        Options.recoveryDays_=Days;
        QCOMPARE(run(edit(Path),Options),QString());
        const auto Files=QDir(Share).entryList({"*.bak"},QDir::Files|QDir::Hidden);
        QCOMPARE(Files.size(),Days ? 1 : 0);
        if (Days) QVERIFY(QFileInfo(Share+Files.first()).isHidden());
        QVERIFY(!QFileInfo(Path).isHidden());
        QVERIFY(QDir(Share).entryList({"*.tmp",".hc-probe-*"},QDir::Files|QDir::Hidden).isEmpty());
    }
}

void TagWriteTests::photo()
{
    QTemporaryDir Dir;
    auto Path = Dir.filePath("photo.jpg");
    QVERIFY(save(Path,jpeg()));
    QCOMPARE(run(edit(Path),{Dir.path(),"photo"}),QString());
    QCOMPARE(readAll(Path),jpeg().replace("HC synthetic","HC rewritten"));
}

void TagWriteTests::video()
{
    QTemporaryDir Dir;
    auto Path = Dir.filePath("video.mp4");
    QVERIFY(padded(Path));
    const auto Before = key(Path);
    WriteOptions O{Dir.path(),"video"};
    O.thresholdGiB_ = 1;
    O.rangeApproved_ = true;
    auto Set = edit(Path);
    Set.changes_.first().values_.first().value_ = QString("HC rewritten title");
    QCOMPARE(run(Set,O),QString());
    QCOMPARE(key(Path).fileId_,Before.fileId_);
    QCOMPARE(key(Path).rev_.size_,Before.rev_.size_);
    JournalStore Db(journal(Dir.path()));
    const auto Rows = Db.Entries();
    QVERIFY(Rows && Rows->size()==1 && Rows->first().ranges_.size()==1);
    QCOMPARE(Db.Inspect(Rows->first()),Evidence::Replacement);
    const auto& E = Rows->first();
    plugins::WinHandle File(CreateFileW(Path.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    QCOMPARE(FileDigest(File.Get(),E.ranges_),E.beforeHash_);
    File.Reset();

    QTemporaryDir Overflow;
    const auto Large = Overflow.filePath("overflow.mp4");
    QVERIFY(padded(Large));
    auto Bigger = edit(Large);
    Bigger.changes_.first().values_.first().value_ = QString(90,'W');
    O.config_ = Overflow.path();
    O.recoveryDays_=7;
    O.video_ = VideoPolicy::PaddingOnly;
    QCOMPARE(run(Bigger,O),QString("tag-write-policy"));
    O.video_ = VideoPolicy::PreferPadding;
    QCOMPARE(run(Bigger,O),QString());
    QVERIFY(key(Large).fileId_!=Bigger.expected_.fileId_);
    JournalStore Backups(journal(Overflow.path()));
    const auto Copies = Backups.Entries();
    QVERIFY(Copies && Copies->size()==1 && Copies->first().ranges_.isEmpty());
    QCOMPARE(key(Copies->first().recovery_).fileId_,Bigger.expected_.fileId_);
}

void TagWriteTests::held()
{
    QTemporaryDir Dir;
    auto Path = Dir.filePath("song.mp3");
    const auto Bytes = sample("mp3");
    QVERIFY(save(Path,Bytes));
    auto Set = edit(Path);
    WriteOptions O{Dir.path(),"test"};
    {
        plugins::WinHandle Locked(CreateFileW(Path.toStdWString().c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr));
        QVERIFY(Locked.Valid());
        QCOMPARE(run(Set,O),QString("tag-write-sharing"));
    }
    const auto Link = Dir.filePath("link.mp3");
    QVERIFY(CreateHardLinkW(Link.toStdWString().c_str(),Path.toStdWString().c_str(),nullptr));
    QCOMPARE(run(Set,O),QString(error::HardLink));
    QVERIFY(QFile::remove(Link));
    QVERIFY(CreateSymbolicLinkW(Link.toStdWString().c_str(),Path.toStdWString().c_str(),0));
    Set.expected_.path_ = Link;
    QCOMPARE(run(Set,O),QString("tag-write-reparse"));
    Set = edit(Path);
    O.available_ = 0;
    QCOMPARE(run(Set,O),QString("tag-write-space"));
    O.available_.reset();
    Set.changes_.first().before_ = {{QString("other")}};
    QCOMPARE(run(Set,O),QString(error::Changed));
    Set = edit(Path);
    std::stop_source Stop;
    O.stop_ = Stop.get_token();
    O.boundary_ = [&](const QString& Name) { if (Name=="Prepared") Stop.request_stop(); };
    QVERIFY(!run(Set,O).isEmpty());
    QCOMPARE(readAll(Path),Bytes);
    std::stop_source Late;
    O.stop_ = Late.get_token();
    O.sequence_ = 3;
    O.boundary_ = [&](const QString& Name) { if (Name=="Candidate") Late.request_stop(); };
    QVERIFY(!run(Set,O).isEmpty());
    QCOMPARE(readAll(Path),Bytes);
    QVERIFY(QDir(Dir.path()).entryList({"*.tmp",".hc-probe-*","*.bak"},QDir::Files|QDir::Hidden).isEmpty());
    O.stop_ = {};
    O.sequence_ = 1;
    O.boundary_ = [&](const QString& Name) {
        if (Name!="BeforeReplace") return;
        const auto Files = QDir(Dir.path()).entryList({"*.tmp"},QDir::Files|QDir::Hidden);
        if (Files.size()==1) {
            const auto Candidate = Dir.filePath(Files.first());
            MoveFileW(Candidate.toStdWString().c_str(),Dir.filePath("discard").toStdWString().c_str());
            save(Candidate,"tampered");
        }
    };
    QCOMPARE(run(Set,O),QString(error::Changed));
    QCOMPARE(readAll(Path),Bytes);
    O.sequence_ = 2;
    auto External = Dir.filePath("other.mp3");
    auto Moved = Dir.filePath("original.mp3");
    QVERIFY(save(External,"external"));
    O.boundary_ = [&](const QString& Name) {
        if (Name=="BeforeReplace" && MoveFileW(Path.toStdWString().c_str(),Moved.toStdWString().c_str()))
            MoveFileW(External.toStdWString().c_str(),Path.toStdWString().c_str());
    };
    QCOMPARE(run(Set,O),QString(error::Changed));
    QCOMPARE(readAll(Path),QByteArray("external"));
    QCOMPARE(readAll(Moved),Bytes);
}

namespace {
    const QString LoopShare = "//localhost/hc8e08034f$/";

    bool ownedLoop(const QString& Root)
    {
        return !Root.isEmpty() && QDir::isAbsolutePath(Root) &&
            readAll(Root+"/.owned").trimmed()=="ctx_8e08034f58e8" &&
            readAll(LoopShare+".owned").trimmed()=="ctx_8e08034f58e8";
    }

    bool waitSignal(const QString& Name)
    {
        QElapsedTimer Timer;
        Timer.start();
        while (!QFile::exists(Name) && Timer.elapsed()<20000) QThread::msleep(50);
        return QFile::exists(Name);
    }
}

void TagWriteTests::network()
{
    const auto Root = qEnvironmentVariable("HC_TAG_LOOPBACK");
    if (Root.isEmpty()) QSKIP("VM loopback fixture required");
    QVERIFY(ownedLoop(Root));
    QCOMPARE(NetworkShare(LoopShare+"file.mp3"),QString("//localhost/hc8e08034f$"));
    QVERIFY(NetworkShare("//host/share/../file.mp3").isEmpty());
    QVERIFY(NetworkShare("//?/UNC/host/share/file.mp3").isEmpty());
    QTemporaryDir Config;
    const auto Path = LoopShare+"probe.mp3";
    const auto Bytes = sample("mp3");
    QVERIFY(save(Path,Bytes));
    auto Set = edit(Path);
    WriteOptions O{Config.path(),"no-replace"};
    O.recoveryDays_=7;
    O.failProbe_ = true;
    QString Reason;
    QCOMPARE(run(Set,O,&Reason),QString(error::Nas));
    QVERIFY(Reason.contains("안전한 교체"));
    QCOMPARE(readAll(Path),Bytes);
    QVERIFY(QDir(Root).entryList({".hc-probe-*"},QDir::Files|QDir::Hidden).isEmpty());
    O.failProbe_ = false;
    int Probes = 0;
    O.boundary_ = [&](const QString& Step) { if (Step=="Probe") ++Probes; };
    for (bool Unstable : {false,true}) {
        O.forcePath_ = Unstable;
        O.run_ = Unstable ? "fallback" : "normal";
        const auto Name = LoopShare+O.run_+".mp3";
        QVERIFY(save(Name,Bytes));
        Set = edit(Name);
        QVERIFY(Set.expected_.IsValid());
        const auto Package = tag::BuiltinTagOptions();
        QVERIFY(Package);
        SqliteMetaStore Cache(Config.filePath("meta/meta.db"),QString::fromStdString(Package->approval_.reviewed_.sha256_));
        ReadResult Old{ReadState::Hit,Set.expected_};
        Old.fields_["tag.title"] = Set.changes_.first().before_;
        QVERIFY(Cache.Put(Old).HasValue());
        QCOMPARE(run(Set,O),QString());
        QCOMPARE(Probes,1);
        QVERIFY(QDir(Root).entryList({".hc-probe-*"},QDir::Files|QDir::Hidden).isEmpty());
        QCOMPARE(readAll(Name),sample("mp3").replace("HC synthetic","HC rewritten"));
        const auto After = key(Name);
        QCOMPARE(After.rev_.mtime_,Set.expected_.rev_.mtime_);
        const auto Result = Cache.ReadBatch({After}).first();
        QCOMPARE(Result.state_,ReadState::Hit);
        QCOMPARE(Result.fields_.value("tag.title"),Set.changes_.first().values_);
        JournalStore Db(journal(Config.path()));
        auto Rows = Db.Entries(O.run_);
        QVERIFY(Rows && Rows->size()==1);
        auto E = Rows->first();
        QCOMPARE(E.phase_,Phase::Done);
        QCOMPARE(Db.Inspect(E),Evidence::Replacement);
        QCOMPARE(readAll(E.recovery_),Bytes);
        const auto Source = E.edit_.expected_.idSource_;
        qInfo() << O.run_ << "id source" << int(Source) << "probes" << Probes;
        if (Unstable) QCOMPARE(Source,IdSource::PathOnly);
        if (Source!=IdSource::PathOnly) QVERIFY(E.edit_.expected_.fileId_!=E.after_.fileId_);
        QVERIFY(Db.Expire(E.expires_));
        QVERIFY(!QFile::exists(E.recovery_));
    }

    // Use an unused, nonpersistent drive letter in the VM logon session only.
    wchar_t Drive[] = L"Z:";
    const auto Drives = GetLogicalDrives();
    QVERIFY(Drives);
    while (Drive[0]>=L'G' && (Drives & (1u<<(Drive[0]-L'A')))) --Drive[0];
    QVERIFY(Drive[0]>=L'G');
    auto Remote = QDir::toNativeSeparators(LoopShare.chopped(1)).toStdWString();
    NETRESOURCEW Resource{};
    Resource.dwType = RESOURCETYPE_DISK;
    Resource.lpLocalName = Drive;
    Resource.lpRemoteName = Remote.data();
    QCOMPARE(WNetAddConnection2W(&Resource,nullptr,nullptr,CONNECT_TEMPORARY),DWORD(NO_ERROR));
    auto Release = qScopeGuard([&] { WNetCancelConnection2W(Drive,0,FALSE); });
    const auto Mapped = QString::fromWCharArray(Drive)+"/mapped.mp3";
    QVERIFY(save(Mapped,Bytes));
    Set = edit(LoopShare+"mapped.mp3");
    Set.expected_.path_ = Mapped;
    O.run_ = "mapped";
    O.forcePath_ = false;
    QCOMPARE(run(Set,O),QString());
    QCOMPARE(Probes,1);
    QCOMPARE(readAll(Mapped),sample("mp3").replace("HC synthetic","HC rewritten"));
    QCOMPARE(WNetCancelConnection2W(Drive,0,FALSE),DWORD(NO_ERROR));
    Release.dismiss();
    JournalStore Db(journal(Config.path()));
    const auto Entries = Db.Entries(O.run_);
    QVERIFY(Entries && Entries->size()==1);
    QCOMPARE(Entries->first().edit_.expected_.path_,LoopShare+"mapped.mp3");
    QCOMPARE(Db.Inspect(Entries->first()),Evidence::Replacement);
}

void TagWriteTests::disconnect_data()
{
    QTest::addColumn<QString>("Point");
    for (auto Name : {"Copying","BeforeReplace","Published"}) QTest::newRow(Name) << QString(Name);
}

void TagWriteTests::disconnect()
{
    QFETCH(QString,Point);
    const auto Root = qEnvironmentVariable("HC_TAG_LOOPBACK");
    if (Root.isEmpty()) QSKIP("VM loopback fixture required");
    QVERIFY(ownedLoop(Root));
    QTemporaryDir Config;
    QVERIFY(save(Config.filePath(".owner"),"hc-tag-network-test"));
    const auto Name = Point+".mp3";
    auto Original = sample("mp3");
    if (Point=="Copying") Original += QByteArray(3<<20,0);
    QVERIFY(save(LoopShare+Name,Original));
    QProcess Child;
    Child.start(QCoreApplication::applicationFilePath(),{"--netdrop",Config.path(),Point});
    const bool Finished = Child.waitForFinished(60000);
    const auto Marker = Root+"/"+Point;
    const auto Offline = QFile::exists(Marker+".down") && !QFile::exists(LoopShare+".owned");
    const auto Actual = readAll(Root+"/"+Name);
    QVERIFY(save(Marker+".connect","ready"));
    QVERIFY(waitSignal(Marker+".up"));
    QVERIFY(Finished);
    const auto Message = Child.readAllStandardError();
    qInfo() << Point << Message;
    QVERIFY2(Child.exitCode()==0,Message.constData());
    QVERIFY(Offline);
    QTRY_VERIFY_WITH_TIMEOUT(ownedLoop(Root),15000);
    const bool Published = Point=="Published";
    QCOMPARE(Actual,Published ? sample("mp3").replace("HC synthetic","HC rewritten") : Original);
    QCOMPARE(readAll(LoopShare+Name),Actual);
    JournalStore Db(journal(Config.path()));
    auto Rows = Db.Entries();
    QVERIFY(Rows && Rows->size()==1);
    auto E = Rows->first();
    QCOMPARE(E.phase_,Phase::Prepared);
    if (Published) QCOMPARE(readAll(E.recovery_),Original);
    else QVERIFY(!QFile::exists(E.recovery_));
    QCOMPARE(Db.Inspect(E),Published ? Evidence::Replacement : Evidence::Original);
    QVERIFY(Db.Reconcile());
    Rows = Db.Entries();
    QVERIFY(Rows && Rows->size()==1);
    QCOMPARE(Rows->first().phase_,Published ? Phase::Replaced : Phase::Failed);
    if (Published) {
        QCOMPARE(E.edit_.expected_.idSource_,IdSource::PathOnly);
        const auto Saved = E.recovery_+".saved";
        QVERIFY(QFile::rename(E.recovery_,Saved));
        QVERIFY(save(E.recovery_,QByteArray(Original.size(),'x')));
        QCOMPARE(Db.Inspect(Rows->first()),Evidence::External);
        QVERIFY(QFile::remove(E.recovery_));
        QVERIFY(QFile::rename(Saved,E.recovery_));
        QCOMPARE(Db.Inspect(Rows->first()),Evidence::Replacement);
        QCOMPARE(readAll(LoopShare+Name),Actual);
    }
    qInfo() << Point << "offline" << Offline << "restart" << int(Rows->first().phase_) << "backup" << Published;
}

void TagWriteTests::crash_data()
{
    QTest::addColumn<QString>("Point");
    for (auto Name : {"Prepared","Candidate","BeforeReplace","Published","Replaced","Verified","Done","Torn","RangePublished"})
        QTest::newRow(Name) << QString(Name);
}

void TagWriteTests::crash()
{
    QFETCH(QString,Point);
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    QVERIFY(save(Dir.filePath(".owner"),"hc-tag-write-test"));
    const bool Range = Point=="Torn" || Point=="RangePublished";
    auto Path = Dir.filePath(Range ? "video.mp4" : "song.mp3");
    QVERIFY(Range ? padded(Path) : save(Path,sample("mp3")));
    QProcess Child;
    Child.start(QCoreApplication::applicationFilePath(),{"--interrupt",Dir.path(),Point});
    QVERIFY(Child.waitForFinished(30000));
    QCOMPARE(Child.exitCode(),71);
    JournalStore Db(journal(Dir.path()));
    QVERIFY(Db.Ready());
    auto Rows = Db.Entries();
    QVERIFY(Rows && Rows->size()==1);
    auto E = Rows->first();
    if (Range) {
        QCOMPARE(E.phase_,Phase::Prepared);
        QVERIFY(E.ranges_.size()==1 && E.recovery_.isEmpty());
        QCOMPARE(Db.Inspect(E),Point=="Torn" ? Evidence::RecoverableRange : Evidence::Replacement);
        QVERIFY(Db.Reconcile());
        auto After = Db.Entries();
        QVERIFY(After && After->size()==1);
        QCOMPARE(After->first().phase_,Point=="Torn" ? Phase::Prepared : Phase::Replaced);
        plugins::WinHandle File(CreateFileW(Path.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        QCOMPARE(FileDigest(File.Get(),E.ranges_),E.beforeHash_);
        qInfo() << Point << int(E.phase_) << int(After->first().phase_) << "ranges" << E.ranges_.size();
        return;
    }
    const auto Swapped = Point=="Published" || Point=="Replaced" || Point=="Verified" || Point=="Done";
    QCOMPARE(Db.Inspect(E),Swapped ? Evidence::Replacement : Evidence::Original);
    QCOMPARE(readAll(Path),Swapped ? sample("mp3").replace("HC synthetic","HC rewritten") : sample("mp3"));
    if (Swapped) {
        QCOMPARE(readAll(E.recovery_),sample("mp3"));
        QVERIFY(QFileInfo(E.recovery_).isHidden());
        QVERIFY(!QFileInfo(Path).isHidden());
    }
    else QVERIFY(!QFile::exists(E.recovery_));
    if (Point=="Done") {
        // Same name and same bytes alone must never authorize removal.
        const auto Aside=Dir.filePath("untouched");
        QVERIFY(QFile::rename(E.recovery_,Aside));
        QVERIFY(save(E.recovery_,sample("mp3")));
        QVERIFY(Db.Reconcile());
        QCOMPARE(readAll(E.recovery_),sample("mp3"));
        QVERIFY(QFile::remove(E.recovery_));
        QVERIFY(QFile::rename(Aside,E.recovery_));
    }
    QCOMPARE(E.phase_,Point=="Done" ? Phase::Done : Point=="Verified" ? Phase::Verified : Point=="Replaced" ? Phase::Replaced : Phase::Prepared);
    QVERIFY(Db.Reconcile());
    auto After = Db.Entries();
    QVERIFY(After && After->size()==1);
    QCOMPARE(After->first().phase_,!Swapped ? Phase::Failed : (Point=="Verified" || Point=="Done") ? Phase::Done : Phase::Replaced);
    QCOMPARE(Db.Inspect(After->first()),Swapped ? Evidence::Replacement : Evidence::Original);
    if (Point=="Verified" || Point=="Done") {
        QVERIFY(!QFile::exists(E.recovery_));
        QVERIFY(After->first().recovery_.isEmpty());
    }
    qInfo() << Point << int(E.phase_) << int(After->first().phase_) << "backup" << QFile::exists(E.recovery_);
}

int main(int Argc, char** Argv)
{
    QCoreApplication App(Argc,Argv);
    QStandardPaths::setTestModeEnabled(true);
    const auto Args = App.arguments();
    if (Args.size()==4 && Args[1]=="--netdrop") {
        const auto Root = qEnvironmentVariable("HC_TAG_LOOPBACK");
        const auto Point = Args[3];
        if (!ownedLoop(Root) || readAll(Args[2]+"/.owner")!="hc-tag-network-test" ||
            !QStringList{"Copying","BeforeReplace","Published"}.contains(Point)) return 2;
        WriteOptions O{Args[2],Point};
        O.forcePath_ = Point=="Published";
        bool Offline = false;
        O.boundary_ = [&](const QString& Step) {
            if (Step!=Point) return;
            const auto Marker = Root+"/"+Point;
            Offline = save(Marker+".drop","ready") && waitSignal(Marker+".down") && !QFile::exists(LoopShare+".owned");
        };
        const auto Code = run(edit(LoopShare+Point+".mp3"),O);
        qInfo() << "offline" << Offline << "result" << Code;
        return Offline && !Code.isEmpty() ? 0 : 3;
    }
    if (Args.size()==4 && Args[1]=="--interrupt") {
        if (readAll(Args[2]+"/.owner")!="hc-tag-write-test") return 2;
        WriteOptions O{Args[2],"interrupted"};
        const bool Range = Args[3]=="Torn" || Args[3]=="RangePublished";
        O.thresholdGiB_ = 1;
        O.rangeApproved_ = true;
        O.tearRange_ = Args[3]=="Torn";
        O.boundary_ = [&](const QString& Step) {
            if (Step==Args[3] || (Args[3]=="RangePublished" && Step=="Published")) TerminateProcess(GetCurrentProcess(),71);
        };
        auto Set = edit(Args[2]+(Range ? "/video.mp4" : "/song.mp3"));
        if (Range) Set.changes_.first().values_.first().value_ = QString("HC rewritten title");
        return run(Set,O).isEmpty() ? 0 : 3;
    }
    TagWriteTests Tests;
    return QTest::qExec(&Tests,Argc,Argv);
}
