#include "stdafx.h"
#include "tstTagRoundtrip.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/rawFields.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/meta/safeTagWriter.hpp"
#include "componentFixture.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/tagReader.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagEdits.hpp"
#include "UniqueLibs/meta/mediaPayload.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "pluginHost/pipeChannel.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QProcess>
#include <QCryptographicHash>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcRoundtrip, "hc.tests.TagRoundtrip")

namespace {
    using namespace hc;
    using namespace hc::meta;
    using namespace hc::operations;

    QString root() { return qEnvironmentVariable("HC_TAG_TEST_ROOT"); }
    QString exif() { return root()+"/exiftool-13.68_64/exiftool.exe"; }
    QString probe() { return root()+"/ffprobe.exe"; }
    QByteArray digest(const QString& Name)
    {
        QCryptographicHash Hash(QCryptographicHash::Sha256);
        QFile F(Name);
        return F.open(QIODevice::ReadOnly) && Hash.addData(&F) ? Hash.result().toHex() : QByteArray();
    }
    QByteArray call(const QString& Tool, QStringList Args)
    {
        QProcess P;
        if (Tool==exif()) Args=QStringList{"-config",""}+Args;
        P.start(Tool,Args);
        if (!P.waitForFinished(30000) || P.exitStatus()!=QProcess::NormalExit || P.exitCode()) {
            qWarning() << Args << P.readAllStandardError();
            return {};
        }
        return P.readAllStandardOutput().trimmed();
    }
    QString copy(const QTemporaryDir& Dir, const QString& Ext)
    {
        const auto Dest=Dir.filePath("sample."+Ext);
        for (const auto& Folder : {"core","extra"})
            if (QFile::copy(QCoreApplication::applicationDirPath()+"/tag-data/"+Folder+"/sample."+Ext,Dest)) return Dest;
        return {};
    }
    FileKey key(const QString& Name)
    {
        plugins::WinHandle File(CreateFileW(Name.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        return OpenedKey(File.Get(),Name).value_or(FileKey{});
    }
    tag::FieldMap fields(const QString& Name)
    {
        const auto Opt=tag::BuiltinTagOptions(true);
        if (!Opt) return {};
        plugins::WinHandle File(CreateFileW(Name.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        auto Read=tag::ReadHandles(*Opt,{{{reinterpret_cast<uintptr_t>(File.Get()),QFileInfo(Name).suffix()},key(Name)}},{},{});
        return Read.results_.value(0).fields_;
    }

    QString submit(const QString& Path, const QList<Change>& Changes, WriteOptions Options={})
    {
        Options.config_=QFileInfo(Path).absolutePath();
        FileJobService Jobs(FileJobService::Events(),Options.config_+"/jobs",false,false,2);
        auto Key=key(Path);
        const auto Side=Path.left(Path.lastIndexOf('.'))+".xmp";
        if (QFileInfo::exists(Side)) Key.sidecarRev_=key(Side).rev_;
        auto Submitted=SafeTagWriter::Submit(Jobs,{Key,Changes},std::move(Options));
        if (!Submitted.HasValue()) return QString::fromStdString(Submitted.Failure().code_);
        const auto Result=Submitted.Value().completion_.get().snapshot_;
        if (Result.state_==JobState::Completed) return {};
        return Result.error_ ? QString::fromStdString(Result.error_->code_) : "unknown";
    }

    QString run(const QString& Name, const QString& Field, const QString& Before, const QString& After, WriteOptions Options={})
    {
        Options.config_=QFileInfo(Name).absolutePath();
        FileJobService Jobs(FileJobService::Events(),Options.config_+"/jobs",false,false,2);
        Change C{Field,Type::Text};
        if (!Before.isEmpty()) C.before_.append(TagValue{Before});
        if (!After.isEmpty()) C.values_.append(TagValue{After});
        auto Submitted=SafeTagWriter::Submit(Jobs,{key(Name),{C}},std::move(Options));
        if (!Submitted.HasValue()) return QString::fromStdString(Submitted.Failure().code_);
        const auto Result=Submitted.Value().completion_.get().snapshot_;
        if (Result.state_==JobState::Completed) return {};
        return Result.error_ ? QString::fromStdString(Result.error_->code_) : "unknown";
    }
    QByteArray packets(const QString& Path)
    {
        const auto Json=call(probe(),{"-v","error","-show_packets","-show_data_hash","sha256",
            "-show_entries","packet=stream_index,data_hash","-of","json",Path});
        QByteArray Data;
        for (const auto Packet : QJsonDocument::fromJson(Json).object()["packets"].toArray()) {
            const auto P=Packet.toObject();
            Data+=QByteArray::number(P["stream_index"].toInt())+':'+P["data_hash"].toString().toLatin1()+'\n';
        }
        return Data;
    }
    QByteArray payload(const QString& Path, const QString& Ext)
    {
        plugins::WinHandle File(CreateFileW(Path.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        return MediaPayload(File.Get(),QFileInfo(Path).size(),{}).Digest(Ext).toHex();
    }
    void baselineTiff(const QString& Path)
    {
        // WIC supports baseline uncompressed grayscale, unlike the YCbCr fixture.
        QFile F(Path);
        QVERIFY(F.open(QIODevice::WriteOnly));
        const auto Tiff=QByteArray::fromHex("49492a00080000000900"
            "000104000100000001000000010104000100000001000000020103000100000008000000"
            "03010300010000000100000006010300010000000100000011010400010000007a000000"
            "150103000100000001000000160104000100000001000000170104000100000001000000000000007f");
        QCOMPARE(F.write(Tiff),Tiff.size());
    }
    QByteArray preserved(const QString& Path)
    {
        return call(exif(),{"-n","-G1","-a","-s","-Artist","-UserDefinedText","-Orientation",
            "-DateTimeOriginal","-ICC_Profile","-Picture","-CameraModelName","-Model","-Track",Path});
    }
}

void TagRoundtripTests::initTestCase()
{
    QVERIFY(!root().isEmpty() && QFileInfo::exists(root()+"/.owner"));
    QCOMPARE(digest(exif()),QByteArray("c5ac48ba25ab62f4af0523356fe874c20d9baf66e0d42c0f1e33eb28345c6ef1"));
    QCOMPARE(digest(probe()),QByteArray("9df3b0b5275e830961df6d94e1f7a71121a7abd5ff708e9fec8a0b6084a55015"));
}

void TagRoundtripTests::raw_data()
{
    QTest::addColumn<QString>("Ext");
    for (const auto* E : {"mp3","flac","ogg","opus","m4a","ape","wv","wma","wav","aiff","dsf","dff","mp4","mov","m4v","mkv","png","jpg","tiff","webp","heic","avif"})
        QTest::newRow(E) << QString(E);
}

void TagRoundtripTests::raw()
{
    QFETCH(QString,Ext);
    QTemporaryDir Dir;
    const auto Path=copy(Dir,Ext);
    QVERIFY(!Path.isEmpty());
    if (Ext=="tiff") baselineTiff(Path);
    const auto Scheme=tag::RawScheme(Ext);
    const auto Raw=tag::UserKey(Scheme,Scheme=="exif" ? "Image.Make" : Scheme=="xmp" ? "dc:title" :
        Scheme=="png" ? "Title" : Scheme=="asf" ? "WM/Mood" : "MOOD");
    const auto Key=tag::RawId(Raw);
    const auto Body=payload(Path,Ext);
    QVERIFY(!Body.isEmpty());
    WriteOptions Options;
    components::ComponentManager Tool(components::Id::ExifTool,Dir.filePath("Libs"));
    if (Scheme=="exif" || Scheme=="xmp") {
        Tool.InjectFixture(tests::manifest(root()+"/exiftool-13.68_64.zip"));
        QCOMPARE(Tool.Install(true),QString());
        Options.exif_=&Tool;
    }
    const auto Original=digest(Path);
    const auto Bad=tag::RawId({"mediainfo",{},"Title"});
    QVERIFY(!submit(Path,{{Bad,Type::Text,{},{{QString("Invalid")}},tag::ParseRawId(Bad)}}).isEmpty());
    if (Scheme=="vorbis") {
        const auto Alias=tag::RawId({"vorbis",{},"ARTIST"});
        QCOMPARE(submit(Path,{{Alias,Type::Text,{},{{QString("Raw")}},tag::ParseRawId(Alias)},
            {"tag.artist",Type::Text,{},{{QString("Common")}}}}),QString("tag-write-conflict"));
    }
    QCOMPARE(digest(Path),Original);
    for (const auto& Marker : {QString("HCbrisk"),QString("HCcalm"),QString()}) {
        const auto Old=fields(Path).value(Key);
        const tag::Values New=Marker.isEmpty() ? tag::Values{} : tag::Values{{Marker}};
        QCOMPARE(submit(Path,{{Key,Type::Text,Old,New,Raw}},Options),QString());
        QCOMPARE(fields(Path).value(Key),New);
        QCOMPARE(payload(Path,Ext),Body);
        QFile In(Path);
        QVERIFY(In.open(QIODevice::ReadOnly));
        const auto Bytes=In.readAll();
        // Fast WIC removal unlinks an IFD entry. Old padding can still contain
        // its bytes. Check reachable values with ExifTool in those containers.
        if (Scheme!="exif") for (const auto& Needle : {QString("HCbrisk"),QString("HCcalm")}) {
            const QByteArray Wide(reinterpret_cast<const char*>(Needle.utf16()),Needle.size()*2);
            QCOMPARE(Bytes.contains(Needle.toUtf8()) || Bytes.contains(Wide),Marker==Needle);
        }
        if (Scheme=="exif" || Scheme=="xmp")
            QCOMPARE(call(exif(),{"-s3",Scheme=="exif" ? "-Make" : "-XMP:Title",Path}),Marker.toUtf8());
        else {
            auto External=call(probe(),{"-v","error","-show_entries","format_tags:stream_tags","-of","json",Path});
            if (Marker.isEmpty() || !External.contains(Marker.toUtf8()))
                External+=call(exif(),{"-s","-a","-u","-G1",Path});
            if (Ext=="dff") {
                // ffprobe reads DIIN but not the separate ID3 chunk in DSDIFF.
                for (const auto& Needle : {QByteArray("HCbrisk"),QByteArray("HCcalm")})
                    QCOMPARE(Bytes.contains(QByteArray("MOOD\0",5)+Needle),Marker.toUtf8()==Needle);
            } else {
                QVERIFY(!External.isEmpty());
                for (const auto& Needle : {QByteArray("HCbrisk"),QByteArray("HCcalm")})
                    QCOMPARE(External.contains(Needle),Marker.toUtf8()==Needle);
            }
        }
    }
}

void TagRoundtripTests::rewrite_data()
{
    QTest::addColumn<QString>("Ext");
    for (const auto* E : {"mp3","flac","ogg","opus","m4a","wma","wav","aiff","dsf","dff","wv","mp4","mov","m4v","mkv","png","jpg","tiff"})
        QTest::newRow(E) << QString(E);
}

void TagRoundtripTests::rewrite()
{
    QFETCH(QString,Ext);
    QTemporaryDir Dir;
    const auto Path=copy(Dir,Ext);
    QVERIFY(!Path.isEmpty());
    const bool Photo=Ext=="jpg" || Ext=="tiff", Png=Ext=="png";
    QString Old="HC synthetic";
    if (Ext=="tiff") baselineTiff(Path);
    if (Photo) {
        Old=QString(64,'P');
        QVERIFY(!call(exif(),{"-overwrite_original","-IFD0:ImageDescription="+Old,"-Orientation#=6","-DateTimeOriginal=2024:01:02 03:04:05",Path}).isEmpty());
    }
    QByteArray Icc;
    if (Ext=="jpg") {
        QFile F(Path);
        QVERIFY(F.open(QIODevice::ReadOnly));
        auto Bytes=F.readAll();
        F.close();
        Icc=QByteArray("ICC_PROFILE\0\1\1",14)+QByteArray(132,0);
        qToBigEndian<quint32>(132,Icc.data()+14);
        Icc.replace(50,4,"acsp");
        Bytes.insert(2,QByteArray::fromHex("ffe20094")+Icc);
        QVERIFY(F.open(QIODevice::WriteOnly));
        QCOMPARE(F.write(Bytes),Bytes.size());
    }
    const auto Data=packets(Path), Metadata=preserved(Path), Body=payload(Path,Ext);
    QVERIFY(!Body.isEmpty());
    const auto Next=Png ? QString("한글 제목") : QString("HC revised longer");
    QCOMPARE(run(Path,Photo ? "tag.comment" : "tag.title",Old,Next),QString());
    const auto Titles=call(exif(),{"-s3","-a",Photo ? "-ImageDescription" : "-Title",Path});
    const auto Tags=call(probe(),{"-v","error","-show_entries","format_tags=title","-of","default=nw=1:nk=1",Path});
    qInfo() << Ext << Titles << Tags << Body;
    QCOMPARE(payload(Path,Ext),Body);
    if (!Icc.isEmpty()) {
        QFile F(Path);
        QVERIFY(F.open(QIODevice::ReadOnly));
        QVERIFY(F.readAll().contains(Icc));
    }
    QVERIFY(Titles==Next.toUtf8() || Tags==Next.toUtf8());
    if (!Tags.isEmpty()) QCOMPARE(Tags,Next.toUtf8());
    QCOMPARE(preserved(Path),Metadata);
    if (!Photo && !Png) {
        QVERIFY(Data.contains("SHA256:"));
        QCOMPARE(packets(Path),Data);
    }
    if (Png) QCOMPARE(run(Path,"tag.title",Next,"Latin"),QString());
}

void TagRoundtripTests::multiple_data()
{
    QTest::addColumn<QString>("Ext");
    for (const auto* E : {"mp3","flac","ogg","opus","m4a","wma","wav","aiff","dsf","dff","wv","ape","mp4","mov","m4v","mkv","png"})
        QTest::newRow(E) << QString(E);
}

void TagRoundtripTests::multiple()
{
    QFETCH(QString,Ext);
    QTemporaryDir Dir;
    const auto Path=copy(Dir,Ext);
    QVERIFY(!Path.isEmpty());
    const auto Content=payload(Path,Ext);
    QVERIFY(!Content.isEmpty());
    const auto Old=fields(Path);
    QVERIFY(!Old.isEmpty());
    const bool Video=QStringList{"mp4","mov","m4v","mkv"}.contains(Ext);
    const tag::Values Pair{{QString("First value")},{QString("Second value")}};
    tag::FieldMap New{{"tag.title",{{QString("NewTitle")}}},{"tag.comment",{{QString("Comment42")}}},
        {"tag.copyright",{{QString("Copyright42")}}}};
    if (Ext!="png") {
        New["tag.genre"]=Pair;
        New["tag.keywords"]=Pair;
        New["tag.rating"]={{qint64(4)}};
        New["tag.year"]={{qint64(2020)}};
        if (Video) {
            New["tag.video.show"]={{QString("Sea")}};
            New["tag.video.season"]={{qint64(2)}};
            New["tag.video.episode"]={{qint64(8)}};
            New["tag.video.tmdbId"]={{QString("777")}};
            New["tag.video.imdbId"]={{QString("tt12345")}};
        } else {
            New["tag.artist"]=Ext=="wma" ? tag::Values{{QString("A; B")}} : Pair;
            New["tag.album"]={{QString("Album42")}};
            New["tag.albumArtist"]={{QString("Test Artist")}};
            New["tag.track"]={{qint64(4)}};
            New["tag.trackTotal"]={{qint64(11)}};
            New["tag.disc"]={{qint64(2)}};
            New["tag.discTotal"]={{qint64(3)}};
            New["tag.composer"]={{QString("Composer42")}};
            New["tag.lyrics"]={{QString("One verse")}};
            New["tag.bpm"]={{120.0}};
            New["tag.mb.trackId"]={{QString("5ce15262-2a7d-4ff2-8ad5-410583cc5fca")}};
            New["tag.mb.releaseId"]={{QString("0ce8df8e-6c04-4fa9-990c-6bff65178534")}};
            New["tag.replayGain.trackGain"]={{-2.25}};
            New["tag.replayGain.albumGain"]={{-3.25}};
            New["tag.replayGain.trackPeak"]={{0.75}};
            New["tag.replayGain.albumPeak"]={{0.875}};
        }
    }
    QList<Change> Changes;
    for (auto It=New.cbegin();It!=New.cend();++It)
        Changes.append({It.key(),tag::Definition(It.key())->type_,Old.value(It.key()),It.value()});
    const auto Hash=digest(Path);
    WriteOptions Options;
    Options.run_=QUuid::createUuid().toString(QUuid::Id128);
    const auto Code=submit(Path,Changes,Options);
    if (!Code.isEmpty()) QCOMPARE(digest(Path),Hash);
    QCOMPARE(Code,QString());
    QCOMPARE(payload(Path,Ext),Content);
    const auto Current=fields(Path);
    for (const auto& C : Changes) QVERIFY2(Current.value(C.key_)==C.values_,qPrintable(C.key_));
    {
        JournalStore Journal(Dir.filePath("meta/journal.db"));
        const auto Items=Journal.Entries(Options.run_);
        QVERIFY(Items && Items->size()==1);
        QCOMPARE(Items->front().edit_.changes_.size(),Changes.size());
        QCOMPARE(Items->front().phase_,Phase::Done);
    }
    const auto Tags=call(exif(),{"-s","-a","-G1",Path})+call(probe(),{"-v","error","-show_entries","format_tags","-of","json",Path});
    QVERIFY(Tags.contains("NewTitle"));
    if (Ext!="png" && !Video && Ext!="wma") {
        if (Ext=="dff") {
            // ffprobe reads DIIN only. Inspect the ID3v2.4 UTF-8 artist list separately.
            QFile F(Path);
            QVERIFY(F.open(QIODevice::ReadOnly));
            const auto Bytes=F.readAll();
            const auto Frame=Bytes.indexOf("TPE1");
            QVERIFY(Frame>=0);
            QCOMPARE(Bytes.mid(Frame+10,25),QByteArray("\x03" "First value\0Second value",25));
        } else QVERIFY(Tags.contains("First value") && Tags.contains("Second value"));
        QCOMPARE(submit(Path,{{"tag.track",Type::Integer,New["tag.track"],{{qint64(5)}}}}),QString());
        QVERIFY(fields(Path)["tag.trackTotal"]==New["tag.trackTotal"]);
    }
    QCOMPARE(submit(Path,{{"tag.comment",Type::Text,New["tag.comment"],{}}}),QString());
    QVERIFY(!fields(Path).contains("tag.comment"));
    // Update and remove every field in the same compound transaction. Include
    // the derived date only through year so the two keys cannot disagree.
    for (int Round=0;Round<2;++Round) {
        const auto Previous=fields(Path);
        QList<Change> Batch;
        for (const auto& C : Changes) {
            const auto OldValues=Previous.value(C.key_);
            auto Next=Round ? tag::Values{} : C.values_;
            for (auto& Part : Next) {
                if (auto* Text=std::get_if<QString>(&Part.value_)) {
                    if (C.key_.startsWith("tag.mb.")) (*Text)[0]='9';
                    else Text->append("2");
                } else if (auto* Number=std::get_if<qint64>(&Part.value_)) *Number+=1;
                else if (auto* Real=std::get_if<double>(&Part.value_)) *Real+=1;
            }
            if (Next!=OldValues) Batch.append({C.key_,C.type_,OldValues,Next});
        }
        const auto Before=digest(Path);
        const auto Result=submit(Path,Batch);
        if (!Result.isEmpty()) QCOMPARE(digest(Path),Before);
        QCOMPARE(Result,QString());
        const auto Checked=fields(Path);
        for (const auto& C : Batch) QVERIFY2(Checked.value(C.key_)==C.values_,qPrintable(C.key_));
        const auto Probe=call(exif(),{"-s","-a","-G1",Path})+call(probe(),{"-v","error","-show_entries","format_tags","-of","json",Path});
        QCOMPARE(Probe.contains("NewTitle2"),!Round);
    }
    QCOMPARE(payload(Path,Ext),Content);
}

void TagRoundtripTests::photo_data()
{
    QTest::addColumn<QString>("Ext");
    for (auto E : {"jpg","tiff","webp","heic","avif","png","dng"}) QTest::newRow(E)<<QString(E);
}

void TagRoundtripTests::photo()
{
    QFETCH(QString,Ext);
    QTemporaryDir Dir;
    const auto Path=copy(Dir,Ext);
    QVERIFY(!Path.isEmpty());
    const auto Raw=Ext=="dng";
    const auto Target=Raw ? Dir.filePath("sample.xmp") : Path;
    const auto Content=Raw ? digest(Path) : payload(Path,Ext);
    QVERIFY(!Content.isEmpty());
    auto Old=Raw ? tag::FieldMap{} : fields(Path);
    const auto Libs=Dir.filePath("Libs");
    components::ComponentManager Tool(components::Id::ExifTool,Libs),Xmp(components::Id::XmpToolkit,Libs);
    WriteOptions Options;
    if (Raw || Ext=="png") {
        Xmp.InjectFixture(tests::manifest(root()+"/xmp-test.zip","XMPToolkit"));
        QCOMPARE(Xmp.Install(true),QString());
        Options.xmp_=&Xmp;
    } else {
        const auto Manifest=tests::manifest(root()+"/exiftool-13.68_64.zip");
        QCOMPARE(Manifest["archive"].toString(),QString("5a8826d52ecbf52147ad97326b00b35e00168b83fa068931f11be3984295b7bf"));
        Tool.InjectFixture(Manifest);
        QCOMPARE(Tool.Install(true),QString());
        Options.exif_=&Tool;
    }
    for (int I=0;I<3;++I) {
        const auto S=QString::number(11+I);
        const tag::Values List{{QString("Alpha")+S},{QString("Bravo")+S}};
        const tag::FieldMap New{{"tag.title",{{QString("Picture")+S}}},{"tag.comment",{{QString("Body")+S}}},
            {"tag.artist",List},{"tag.keywords",List},{"tag.rating",{{qint64(I+3)}}},
            {"tag.copyright",{{QString("Author")+S}}},{"tag.photo.camera",{{QString("Camera")+S}}},
            {"tag.photo.lens",{{QString("Lens")+S}}},{"tag.photo.iso",{{qint64(200+I)}}},
            {"tag.photo.exposure",{{I==0 ? 0.125 : 0.25}}},{"tag.photo.focal",{{50.0+I}}},
            {"tag.photo.orientation",{{qint64(I+1)}}},{"tag.photo.gps",{{QString("37.25,-122.")+S}}},
            {"tag.photo.taken",{{QDateTime(QDate(2022,10,11+I),QTime(9,20))}}}};
        QList<Change> Changes;
        for (auto It=New.cbegin();It!=New.cend();++It)
            Changes.append({It.key(),tag::Definition(It.key())->type_,Old.value(It.key()),I==2 ? tag::Values{} : It.value()});
        const auto Original=digest(Target);
        const auto Error=submit(Path,Changes,Options);
        if (!Error.isEmpty()) QCOMPARE(digest(Target),Original);
        QCOMPARE(Error,QString());
        QCOMPARE(Raw ? digest(Path) : payload(Path,Ext),Content);
        Old=fields(Target);
        for (const auto& C : Changes) QVERIFY2(Old.value(C.key_)==C.values_,qPrintable(C.key_));
        const auto Tags=call(exif(),{"-s","-G1","-a","-n",Target});
        QVERIFY(!Tags.isEmpty());
        for (const auto* Prefix : {"Picture","Body","Camera","Lens","Alpha","Bravo","Author"})
            QCOMPARE(Tags.contains(QByteArray(Prefix)+(I==2 ? QByteArray("12") : S.toUtf8())),I!=2);
    }
}

void TagRoundtripTests::artwork_data()
{
    QTest::addColumn<QString>("Ext");
    for (const auto* E : {"mp3","flac","ogg","opus","m4a","wma","wav","aiff","dsf","dff","wv","ape","mp4","mov","m4v","mkv"})
        QTest::newRow(E) << QString(E);
}

void TagRoundtripTests::artwork()
{
    QFETCH(QString,Ext);
    QTemporaryDir Dir;
    const auto Path=copy(Dir,Ext);
    QVERIFY(!Path.isEmpty());
    const auto Old=fields(Path);
    const auto Read=[&](QString Extension) {
        QFile Image(copy(Dir,Extension));
        return Image.open(QIODevice::ReadOnly) ? Image.readAll() : QByteArray();
    };
    const auto Jpeg=Read("jpg"),Png=Read("png");
    QVERIFY(!Jpeg.isEmpty() && !Png.isEmpty());
    const auto Kind=QStringList{"m4a","mp4","mov","m4v","mkv"}.contains(Ext) ? QString("Picture") : QString("Front Cover");
    auto Current=SafeTagWriter::Artwork(key(Path));
    QVERIFY(Current && Current->isEmpty());
    for (const auto& Data : {Jpeg,Png,QByteArray()}) {
        WriteOptions Options;
        tag::Values New;
        const auto Hash=QCryptographicHash::hash(Data,QCryptographicHash::Sha256);
        if (!Data.isEmpty()) {
            New.append(TagValue{BinaryRef{Kind,Data==Jpeg ? "image/jpeg" : "image/png",Data.size(),Hash}});
            Options.artwork_[Hash]=Data;
        }
        const auto Before=digest(Path);
        const auto Error=submit(Path,{{"tag.artwork",Type::Binary,*Current,New}},Options);
        if (!Error.isEmpty()) QCOMPARE(digest(Path),Before);
        QCOMPARE(Error,QString());
        QHash<QByteArray,QByteArray> Actual;
        Current=SafeTagWriter::Artwork(key(Path),&Actual);
        QVERIFY(Current && *Current==New);
        if (!Data.isEmpty()) QCOMPARE(Actual.value(Hash),Data);
        QCOMPARE(fields(Path).value("tag.title"),Old.value("tag.title"));
        QFile Media(Path);
        QVERIFY(Media.open(QIODevice::ReadOnly));
        const auto Raw=Media.readAll();
        if (Ext!="ogg" && Ext!="opus") {
            QCOMPARE(Raw.contains(Jpeg),Data==Jpeg);
            QCOMPARE(Raw.contains(Png),Data==Png);
        } else if (!Data.isEmpty()) {
            QVERIFY(Raw.contains("METADATA_BLOCK_PICTURE="));
        }
    }
}

void TagRoundtripTests::rejectInvalid()
{
    QTemporaryDir Dir;
    const auto Path=copy(Dir,"wma");
    const auto Hash=digest(Path);
    Change A{"tag.artist",Type::Text,{},{{QString("A")},{QString("B")}}};
    QCOMPARE(submit(Path,{A}),QString("tag-write-wma-artist"));
    for (const auto* Ext : {"ape","wv"}) {
        const auto Audio=copy(Dir,Ext);
        QFile Image(Dir.filePath("sample.jpg"));
        if (!Image.exists()) QVERIFY(!copy(Dir,"jpg").isEmpty());
        QVERIFY(Image.open(QIODevice::ReadOnly));
        const auto Bytes=Image.readAll();
        const auto Digest=QCryptographicHash::hash(Bytes,QCryptographicHash::Sha256);
        WriteOptions Options;
        Options.artwork_[Digest]=Bytes;
        const TagValue Front{BinaryRef{"Front Cover","image/jpeg",Bytes.size(),Digest}};
        const TagValue Back{BinaryRef{"Back Cover","image/jpeg",Bytes.size(),Digest}};
        const auto Before=digest(Audio);
        QCOMPARE(submit(Audio,{{"tag.artwork",Type::Binary,{},{Front,Front}}},Options),QString("tag-write-cover-side"));
        QCOMPARE(digest(Audio),Before);
        QCOMPARE(submit(Audio,{{"tag.artwork",Type::Binary,{},{Front,Back}}},Options),QString());
        QCOMPARE(submit(Audio,{{"tag.artwork",Type::Binary,{Front,Back},{Back}}},Options),QString());
        const auto Pics=SafeTagWriter::Artwork(key(Audio));
        QVERIFY(Pics && *Pics==tag::Values{Back});
    }
    Change B{"tag.title",Type::Text,{{QString("HC synthetic")}},{{QString("changed")}}};
    QCOMPARE(submit(Path,{B,B}),QString("tag-write-field"));
    QCOMPARE(submit(Path,{B,{"tag.rating",Type::Integer,{},{{qint64(6)}}}}),QString("tag-write-field"));
    QCOMPARE(submit(Path,{B,{"tag.album",Type::Text,{{QString("stale")}},{} }}),QString("tag-write-changed"));
    QCOMPARE(digest(Path),Hash);
}

void TagRoundtripTests::id3Consent()
{
    QTemporaryDir Dir;
    const auto Path=copy(Dir,"mp3");
    auto Loss=SafeTagWriter::CompareId3(key(Path),3,false);
    QVERIFY(Loss && !Loss->details_.isEmpty());
    WriteOptions Options;
    Options.id3_=*Loss;
    const auto Before=digest(Path);
    QCOMPARE(run(Path,"tag.title","HC synthetic","revised",Options),QString("tag-write-consent"));
    QCOMPARE(digest(Path),Before);
    Options.id3_->versionApproved_=true;
    QCOMPARE(run(Path,"tag.title","HC synthetic","revised",Options),QString());
    QFile F(Path);
    QVERIFY(F.open(QIODevice::ReadOnly));
    QCOMPARE(F.read(4),QByteArray("ID3\x03",4));
}

void TagRoundtripTests::keepFrames()
{
    QTemporaryDir Dir;
    const auto Path=copy(Dir,"mp3");
    QFile F(Path),Cover(copy(Dir,"jpg"));
    QVERIFY(F.open(QIODevice::ReadOnly) && Cover.open(QIODevice::ReadOnly));
    auto Bytes=F.readAll();
    F.close();
    const auto Image=Cover.readAll();
    const auto Size=[](int N) {
        QByteArray Result(4,0);
        for (int I=3; I>=0; --I,N>>=7) Result[I]=char(N&127);
        return Result;
    };
    const auto Art=QByteArray("\0image/jpeg\0\x03\0",14)+Image;
    const auto Unknown=QByteArray("XHCT")+Size(6)+QByteArray(2,0)+"opaque";
    const auto Frames=Unknown+"APIC"+Size(int(Art.size()))+QByteArray(2,0)+Art;
    const int Original=uchar(Bytes[9]);
    QVERIFY(Original<128 && Bytes.mid(6,3)==QByteArray(3,0));
    Bytes.insert(10+Original,Frames);
    Bytes.replace(6,4,Size(Original+int(Frames.size())));
    Bytes+="TAG"+QByteArray("HC synthetic").leftJustified(125,0);
    QVERIFY(F.open(QIODevice::WriteOnly));
    QCOMPARE(F.write(Bytes),Bytes.size());
    F.close();
    const auto Metadata=preserved(Path);
    QVERIFY(Metadata.contains("First/Second") && Metadata.contains("Picture"));
    QCOMPARE(run(Path,"tag.title","HC synthetic","new title"),QString());
    QVERIFY(F.open(QIODevice::ReadOnly));
    Bytes=F.readAll();
    F.close();
    QVERIFY(Bytes.contains(Unknown) && Bytes.contains(Image));
    QVERIFY(Bytes.right(128).startsWith("TAGnew title"));
    QCOMPARE(preserved(Path),Metadata);
    qInfo() << "opaque+picture+artist" << QCryptographicHash::hash(Unknown+Image+Metadata,QCryptographicHash::Sha256).toHex();
}

void TagRoundtripTests::apeConsent()
{
    QTemporaryDir Dir;
    const auto Path=copy(Dir,"mp3");
    QFile F(Path),Ape(copy(Dir,"ape"));
    QVERIFY(F.open(QIODevice::Append) && Ape.open(QIODevice::ReadOnly));
    const auto Tag=Ape.readAll().mid(88);
    QCOMPARE(F.write(Tag),Tag.size());
    F.close();
    WriteOptions Options;
    Options.id3_=SafeTagWriter::CompareId3(key(Path),0,true);
    QVERIFY(Options.id3_ && !Options.id3_->details_.isEmpty());
    const auto Before=digest(Path);
    Options.id3_->versionApproved_=true;
    QCOMPARE(run(Path,"tag.title","HC synthetic","changed",Options),QString("tag-write-consent"));
    QCOMPARE(digest(Path),Before);
    Options.id3_->apeApproved_=true;
    QCOMPARE(run(Path,"tag.title","HC synthetic","changed",Options),QString());
    QVERIFY(F.open(QIODevice::ReadOnly));
    QVERIFY(!F.readAll().contains("APETAGEX"));
}

void TagRoundtripTests::readOnly()
{
    for (const auto* Ext : {"webm","ts","avi","wmv"}) {
        QTemporaryDir Dir;
        const auto Path=copy(Dir,Ext);
        const auto Hash=digest(Path);
        QCOMPARE(run(Path,"tag.title","HC synthetic","revised"),QString("tag-write-read-only"));
        QCOMPARE(digest(Path),Hash);
    }
}

QTEST_GUILESS_MAIN(TagRoundtripTests)
