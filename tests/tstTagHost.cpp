#include "stdafx.h"
#include "tstTagHost.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/tagReader.hpp"
#include "pluginHost/pipeChannel.hpp"
#include "commonLibs/meta/metaStore.hpp"
/// 외부 라이브러리
#include <QTest>
#include <QTemporaryDir>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagHostTests, "hc.tests.TagHost")

namespace {
    using namespace hc;
    using namespace plugins;
    QString path(const QString& Name) { return QCoreApplication::applicationDirPath()+"/tag-data/"+Name; }
    WinHandle openFile(const QString& Name)
    {
        return WinHandle(CreateFileW(Name.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    }
    QByteArray bytes(const QString& Name)
    {
        QFile F(Name);
        return F.open(QIODevice::ReadOnly) ? F.readAll() : QByteArray();
    }
    bool save(QString Name, QByteArray Data)
    {
        QFile F(Name);
        return F.open(QIODevice::WriteOnly) && F.write(Data)==Data.size();
    }
    auto start(HostLimits Limits = {})
    {
        const auto Options = tag::BuiltinTagOptions();
        Q_ASSERT(Options);
        return PluginProcess::Start(Options->executable_,Options->manifestPath_,Options->approval_,Limits);
    }
    QByteArray syncSafe(int Size)
    {
        QByteArray Bytes;
        for (int Shift : {21,14,7,0}) Bytes += char((Size>>Shift)&127);
        return Bytes;
    }
    QByteArray frame(QByteArray Id, QByteArray Data)
    {
        return Id + syncSafe(int(Data.size())) + QByteArray(2,0) + Data;
    }
    QByteArray mp3(QByteArray Body)
    {
        auto Sample = bytes(path("core/sample.mp3"));
        return QByteArray("ID3\x04\0\0",6)+syncSafe(int(Body.size()))+Body+Sample.mid(10+uchar(Sample[9]));
    }
    QByteArray large()
    {
        QByteArray Body;
        for (int I=0; I<300; ++I) Body += frame("TXXX",'\3'+QByteArray::number(I)+'\0'+QByteArray(4097,'x'));
        return mp3(Body);
    }
    uintptr_t raw(const WinHandle& H) { return reinterpret_cast<uintptr_t>(H.Get()); }
    tag::ReadItem item(const WinHandle& H,const QString& Name)
    {
        meta::FileKey K;
        K.path_ = Name;
        K.rev_.size_ = QFileInfo(Name).size();
        return {{raw(H),QFileInfo(Name).suffix()},K};
    }
}

void TagHostTests::initTestCase()
{
    // A stale package hash makes every host start invalid. Stop the fixture
    // before any case dereferences the absent options in a release build.
    QVERIFY(tag::BuiltinTagOptions());
}

void TagHostTests::admission()
{
    HostLimits Old;
    Old.enableSessionV2_ = false;
    QVERIFY(!start(Old).HasValue());
    auto Host = start();
    QVERIFY2(Host.HasValue(),Host.HasValue() ? "" : Host.Failure().code_.c_str());
    QVERIFY(!GetModuleHandleW(L"hc_tag_core.dll"));
    auto Probe = Host.Value()->Probe();
    QVERIFY(Probe.HasValue());
    QCOMPARE(Probe.Value()["providers"].toArray().size(),7);
    for (auto Op : {"tag.writeCopy","tag.read","tag.readArt","tag.canWrite","arbitrary"})
        QVERIFY(!Host.Value()->DataCall(WireKind::MetadataQuery,{{"op",Op},{"protocol",1},{"path","C:/x"}}).HasValue());
    QVERIFY(!Host.Value()->DataCall(WireKind::MetadataQuery,{{"op","tag.hello"},{"protocol",999}}).HasValue());
    const auto F = openFile(path("core/sample.mp3"));
    QVERIFY(F.Valid());
    auto Can = Host.Value()->TagBatch({{raw(F),"mp3"}},{},{"tag.title","tag.video.width"});
    QVERIFY(Can.HasValue());
    const auto Fields = Can.Value()["items"].toArray().at(0)["writable"].toObject();
    QCOMPARE(Fields["tag.title"].toString(),"TagLib");
    QCOMPARE(Fields["tag.video.width"].toBool(true),false);
    QVERIFY(!Host.Value()->TagBatch(QList<TagInput>(33,{raw(F),"mp3"})).HasValue());
    std::stop_source Stop;
    Stop.request_stop();
    storage::OperationContext Cancel;
    Cancel.stopToken_ = Stop.get_token();
    QVERIFY(!Host.Value()->TagRead(raw(F),"mp3",Cancel).HasValue());
}

void TagHostTests::batch()
{
    QTemporaryDir Dir;
    const auto Name = Dir.filePath("large.mp3");
    QVERIFY(save(Name,large()));
    const auto Large = openFile(Name);
    const auto Mp3 = openFile(path("core/sample.mp3"));
    const auto Jpg = openFile(path("core/sample.jpg"));
    const auto Png = openFile(path("broken/pixels.png"));
    const auto Dng = openFile(path("extra/sample.dng"));
    const auto Xmp = openFile(path("extra/sample.xmp"));
    const auto Heif = openFile(path("extra/sample.heic"));
    auto Host = start();
    QVERIFY(Host.HasValue());
    QList<quint64> Events;
    storage::OperationContext C;
    C.progress_ = [&](quint64 V) { Events.append(V); };
    auto Answer = Host.Value()->TagBatch({{raw(Mp3),"mp3"},{raw(Jpg),"jpg"},{raw(Png),"png"},
        {raw(Mp3),"jpg"},{0,"mp3"},{raw(Mp3),"unknown"},{raw(Heif),"heic"},{raw(Dng),"dng",0,raw(Xmp)}},C);
    QVERIFY2(Answer.HasValue(),Answer.HasValue() ? "" : Answer.Failure().code_.c_str());
    const auto Rows = Answer.Value()["items"].toArray();
    QCOMPARE(Rows.size(),8);
    QCOMPARE(Rows.at(0)["state"].toString(),"ok");
    QCOMPARE(Rows.at(1)["state"].toString(),"ok");
    QCOMPARE(Rows.at(2)["error"].toString(),"tag-invalid");
    QCOMPARE(Rows.at(3)["state"].toString(),"ok");
    QCOMPARE(Rows.at(3)["fields"].toObject()["tag.raw.hc.Format"].toArray().first().toObject()["value"].toString(),"mp3");
    QCOMPARE(Rows.at(4)["state"].toString(),"error");
    QCOMPARE(Rows.at(5)["state"].toString(),"unsupported");
    QCOMPARE(Rows.at(6)["state"].toString(),"ok");
    QCOMPARE(Rows.at(7)["fields"]["tag.rating"].toArray().at(0)["value"].toString(),"0");
    QCOMPARE(Answer.Value()["comInit"],Answer.Value()["comRelease"]);
    QCOMPARE(Events.size(),16);
    for (int I=0; I<Events.size(); ++I) QCOMPARE(Events[I],quint64(I+1));
    auto Page = Host.Value()->TagBatch({{raw(Large),"mp3"},{raw(Large),"mp3"}});
    QVERIFY(Page.HasValue());
    QVERIFY(QJsonDocument(Page.Value()).toJson(QJsonDocument::Compact).size()<=meta::limits::ResponseBytes);
    QCOMPARE(Page.Value()["next"].toInt(),1);
    const int Next = Page.Value()["items"].toArray().at(0)["next"].toInt();
    QVERIFY(Next>0 && Next<300);
    auto NextPage = Host.Value()->TagBatch({{raw(Large),"mp3",Next}});
    QVERIFY(NextPage.HasValue());
    QCOMPARE(NextPage.Value()["items"].toArray().at(0)["next"].toInt(),-1);
    const auto Pid = Host.Value()->Snapshot().processId_;
    WinHandle Process(OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,Pid));
    DWORD Before = 0, After = 0;
    QVERIFY(Process.Valid() && GetProcessHandleCount(Process.Get(),&Before));
    auto Tab = [&] {
        for (int I=0; I<4; ++I) {
            auto R = Host.Value()->TagBatch(QList<TagInput>(32,{raw(Mp3),"mp3"}));
            if (!R.HasValue() || R.Value()["items"].toArray().size()!=32) return false;
        }
        return true;
    };
    auto Other = std::async(std::launch::async,Tab);
    QVERIFY(Tab());
    QVERIFY(Other.get());
    QVERIFY(GetProcessHandleCount(Process.Get(),&After));
    qInfo() << "handles" << Before << After;
    QVERIFY(After<=Before+2);
    bool Modified = false;
    C.progress_ = [&](quint64 V) {
        if (V!=1) return;
        QFile F(Name);
        Modified = F.open(QIODevice::Append) && F.write("!",1)==1;
    };
    auto Changed = Host.Value()->TagRead(raw(Large),"mp3",C);
    QVERIFY(Modified && Changed.HasValue());
    QCOMPARE(Changed.Value()["state"].toString(),"pending");
    QVERIFY(!Changed.Value().contains("fields"));

    std::stop_source Stop;
    C.stopToken_ = Stop.get_token();
    C.progress_ = [&](quint64 V) { if (V==1) Stop.request_stop(); };
    QElapsedTimer Timer;
    Timer.start();
    auto Partial = Host.Value()->TagBatch(QList<TagInput>(32,{raw(Large),"mp3"}),C);
    QVERIFY(Stop.stop_requested());
    QVERIFY(Timer.elapsed()<2500);
    if (Partial.HasValue()) {
        const auto Done = Partial.Value()["items"].toArray().size();
        QVERIFY(Done<32);
        QCOMPARE(Partial.Value()["next"].toInt(),Done);
    }
    const auto RandomName = Dir.filePath("random.mp3");
    QVERIFY(save(RandomName,QByteArray(4096,'?')));
    const auto Random = openFile(RandomName);
    auto OtherHost = start();
    QVERIFY(OtherHost.HasValue());
    auto Invalid = OtherHost.Value()->TagRead(raw(Random),"mp3");
    QVERIFY(Invalid.HasValue());
    QCOMPARE(Invalid.Value()["state"].toString(),"unsupported");
}

void TagHostTests::art()
{
    QTemporaryDir Dir;
    const auto Name = Dir.filePath("art.mp3");
    const auto Data = bytes(path("core/sample.jpg"))+QByteArray(300000,42);
    QVERIFY(save(Name,mp3(frame("APIC",QByteArray("\0image/jpeg\0\3\0",14)+Data))));
    const auto F = openFile(Name);
    auto Host = start();
    QVERIFY(Host.HasValue());
    auto Result = Host.Value()->TagBatch({{raw(F),"mp3"}},{},{},true);
    QVERIFY(Result.HasValue());
    const auto Items = Result.Value()["items"].toArray().at(0)["art"].toArray();
    QCOMPARE(Items.size(),1);
    auto Ref = Items.at(0).toObject();
    auto Bad = Ref;
    Bad["sha256"] = QString(64,'a');
    QVERIFY(!Host.Value()->TagArt(Bad).HasValue());
    Bad = Ref;
    Bad["size"] = "1";
    QVERIFY(!Host.Value()->TagArt(Bad).HasValue());
    auto Read = Host.Value()->TagArt(Ref);
    QVERIFY(Read.HasValue());
    QCOMPARE(Read.Value(),Data);
    QVERIFY(Host.Value()->TagArt(Ref).HasValue());
    Host.Value().reset();
    auto New = start();
    QVERIFY(New.HasValue());
    QVERIFY(!New.Value()->TagArt(Ref).HasValue());
}

void TagHostTests::fault()
{
    QTemporaryDir Dir;
    const auto Name = Dir.filePath("fault.mp3");
    QVERIFY(save(Name,large()));
    const auto F = openFile(Name), G = openFile(path("core/sample.jpg"));
    const auto Bad = item(F,Name), Good = item(G,path("core/sample.jpg"));
    const auto Package = tag::BuiltinTagOptions();
    QVERIFY(Package);
    const auto Db = Dir.filePath("meta.db");
    storage::OperationContext C;
    int Starts = 0;
    WinHandle Process;
    const auto Started = [&](quint32 Pid) {
        ++Starts;
        Process.Reset(OpenProcess(PROCESS_TERMINATE,FALSE,Pid));
    };
    for (int Attempt=0; Attempt<2; ++Attempt) {
        bool Killed = false;
        C.progress_ = [&](quint64 N) {
            if (!Killed && N==1 && Process.Valid()) Killed = TerminateProcess(Process.Get(),123);
        };
        auto R = tag::ReadHandles(*Package,{Bad,Good},C,Db,Started);
        QVERIFY(Killed);
        QCOMPARE(R.results_.size(),2);
        QCOMPARE(R.results_[0].state_,meta::ReadState::Error);
        QCOMPARE(R.results_[1].state_,meta::ReadState::Hit);
        C.progress_ = {};
    }
    QCOMPARE(Starts,4);
    auto Held = tag::ReadHandles(*Package,{Bad},C,Db,Started);
    QCOMPARE(Held.results_[0].errorCode_,"tag-host-crash");
    QCOMPARE(Starts,4);
    auto Changed = Bad;
    ++Changed.key_.rev_.mtime_;
    auto Again = tag::ReadHandles(*Package,{Changed},C,Db,Started);
    QCOMPARE(Again.results_[0].state_,meta::ReadState::Hit);
    // Count the paginated TXXX fields independently of the audio properties.
    auto Fields = Again.results_[0].fields_;
    for (const auto* Id : {"tag.duration","tag.bitrate"}) {
        const auto Property = Fields.take(Id);
        QCOMPARE(Property.size(),1);
        QVERIFY(std::get<qint64>(Property.first().value_)>0);
    }
    QCOMPARE(Fields.take("tag.raw.hc.SampleRate").size(),1);
    QCOMPARE(Fields.take("tag.raw.hc.TagFormat").size(),1);
    QCOMPARE(Fields.size(),300);
    for (auto It=Fields.cbegin(); It!=Fields.cend(); ++It) QVERIFY(It.key().startsWith("tag.raw."));
    QCOMPARE(Starts,5);
    // Four deaths in one minute permit at most three replacement processes.
    for (int I=0; I<2; ++I) {
        ++Changed.key_.rev_.mtime_;
        bool Killed = false;
        C.progress_ = [&](quint64 N) {
            if (!Killed && N==1 && Process.Valid()) Killed = TerminateProcess(Process.Get(),123);
        };
        const auto Crash = tag::ReadHandles(*Package,{Changed},C,Db,Started);
        QVERIFY(Killed);
        QCOMPARE(Crash.results_.first().state_,meta::ReadState::Error);
        C.progress_ = {};
    }
    QCOMPARE(Starts,7);
    const auto Blocked = tag::ReadHandles(*Package,{Good},C,Db,Started);
    QCOMPARE(Blocked.results_.first().state_,meta::ReadState::Error);
    QCOMPARE(Starts,7);
}

QTEST_GUILESS_MAIN(TagHostTests)
