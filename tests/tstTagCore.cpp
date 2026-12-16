#include "stdafx.h"
#include "tstTagCore.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/byteSource.hpp"
#include "commonLibs/meta/metaJson.hpp"
/// 외부 라이브러리
#include <QTest>
#include <QRandomGenerator>
#include <QtEndian>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagCoreTests, "hc.tests.TagCore")

namespace {
    using namespace hc;
    HMODULE Core, Heif;
    const HcTagApi* Api;
    QString root() { return QCoreApplication::applicationDirPath() + "/"; }
    QByteArray bytes(QString Path)
    {
        QFile F(root() + "tag-data/" + Path);
        return F.open(QIODevice::ReadOnly) ? F.readAll() : QByteArray{};
    }
    QJsonArray rows() { return QJsonDocument::fromJson(bytes("expected.json")).object()["files"].toArray(); }
    struct File {
        QByteArray data_;
        qint64 total_ = 0, max_ = 65536, virtualSize_ = 0;
        int reads_ = 0;
        bool stop_ = false;
        QJsonObject result_;
        QFile* disk_ = nullptr;
        qint64 highest_ = 0;
        int Run(QString Type)
        {
            HcTagMediaSource Source{{sizeof(HcTagMediaSource),1,this,
                [](void* P) -> int64_t { const auto& F = *static_cast<File*>(P); return qMax(F.virtualSize_,qint64(F.data_.size())); },
                [](void* P,int64_t Offset,char* Dest,int64_t Count) -> int64_t {
                    auto& F = *static_cast<File*>(P);
                    ++F.reads_;
                    if (Offset < 0 || Count < 0 || Count > 65536 || F.max_ < 0) return -1;
                    const auto Size = qMax(F.virtualSize_,qint64(F.data_.size()));
                    if (Offset >= Size) return 0;
                    const auto N = std::min({Count,F.max_,Size-Offset});
                    if (F.disk_) {
                        F.highest_ = qMax(F.highest_,Offset);
                        if (!F.disk_->seek(Offset)) return -1;
                        const auto Read = F.disk_->read(Dest,N);
                        if (Read > 0) F.total_ += Read;
                        return Read;
                    }
                    memset(Dest,0,N);
                    if (Offset < F.data_.size()) memcpy(Dest,F.data_.constData()+Offset,qMin(N,F.data_.size()-Offset));
                    F.total_ += N;
                    return N;
                }, [](void*) { return 0; }, [](void* P) { return int(static_cast<File*>(P)->stop_); }},
                reinterpret_cast<uintptr_t>(Heif), nullptr};
            const auto Args = QJsonDocument(QJsonObject{{"protocol",1},{"format",Type}}).toJson();
            HcTagBuffer Output{};
            const int Code = Api->read(&Source.source,{Args.data(),uint64_t(Args.size())},&Output);
            result_ = QJsonDocument::fromJson(QByteArray(Output.data,Output.size)).object();
            Api->free(Output);
            return Code;
        }
    };
}

void TagCoreTests::initTestCase()
{
    QVERIFY(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)));
    Heif = LoadLibraryExW((root()+"Libs/libheif/libheif.dll").toStdWString().c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    Core = LoadLibraryW((root()+"Addons/WDX/HyperTag/hc_tag_core.dll").toStdWString().c_str());
    QVERIFY(Heif && Core);
    const auto Get = reinterpret_cast<decltype(&HcTagGetApi)>(GetProcAddress(Core,"HcTagGetApi"));
    QVERIFY(Get && !Get(2) && tag::Compatible(Api = Get(1)));
    HcTagBuffer B{};
    QCOMPARE(Api->describe(&B),0);
    const auto Info = QJsonDocument::fromJson(QByteArray(B.data,B.size)).object();
    Api->free(B);
    QCOMPARE(Info["providers"].toArray().size(),7);
}

void TagCoreTests::fixtures_data()
{
    QTest::addColumn<QJsonObject>("Row");
    QCOMPARE(rows().size(),32);
    for (const auto& Item : rows()) QTest::newRow(qPrintable(Item.toObject()["path"].toString())) << Item.toObject();
}

void TagCoreTests::fixtures()
{
    QFETCH(QJsonObject,Row);
    const auto Path = Row["path"].toString();
    const auto Ext = QFileInfo(Path).suffix();
    File F{bytes(Path)};
    QCOMPARE(F.data_.size(), Row["bytes"].toInt());
    QElapsedTimer Timer;
    Timer.start();
    const auto Code = F.Run(Ext);
    const auto Fields = F.result_["fields"].toObject();
    qInfo().noquote() << "METRIC" << Path << Fields.size() << F.total_ << F.reads_ << Timer.nsecsElapsed()/1000 << Code;
    const auto Error = Row["error"].toString();
    QCOMPARE(Code, Error.isEmpty() ? HC_TAG_OK : Error == "tag-limit" ? HC_TAG_LIMIT : HC_TAG_ERROR);
    const auto Expected = Row["fields"].toObject();
    for (auto It = Expected.begin(); It != Expected.end(); ++It) {
        const auto Values = Fields[It.key()].toArray();
        const auto Want = It.value().isArray() ? It.value().toArray() : QJsonArray{It.value()};
        QVERIFY2(Values.size() == Want.size(),qPrintable(It.key()+QString::fromUtf8(QJsonDocument(Fields).toJson())));
        for (int I = 0; I < Want.size(); ++I) {
            const auto Value = meta::ParseValue(Values[I].toObject());
            QVERIFY(Value && !Value->truncated_);
            if (Want[I].isDouble()) QCOMPARE(std::get<qint64>(Value->value_),Want[I].toInt());
            else if (It.key() == "tag.photo.taken") QCOMPARE(std::get<QDateTime>(Value->value_).toString(Qt::ISODate),Want[I].toString());
            else QCOMPARE(std::get<QString>(Value->value_),Want[I].toString());
        }
    }
    if (Path == "core/sample.jpg") {
        QVERIFY(!Fields.contains("tag.photo.gps"));
        QVERIFY(!Fields.contains("tag.photo.focal"));
    }
    if (Path == "core/sample.mp4") {
        const auto Ms = Fields["tag.video.duration"].toArray().at(0)["value"].toString().toInt();
        QVERIFY(Ms >= 30 && Ms <= 1000);
    }
    QVERIFY(F.total_ <= 512*1024 && F.reads_ <= 4096);
}

void TagCoreTests::dngPrimary()
{
    // Append a preview directory pointing back to the original Bayer IFD
    // (copied to make room for a DefaultCropSize entry).
    auto Bytes = bytes("extra/sample.dng");
    const auto Count = qFromLittleEndian<quint16>(Bytes.constData()+8);
    const auto Primary = Bytes.size();
    const auto Word = [&](quint16 V) { V=qToLittleEndian(V); Bytes.append(reinterpret_cast<const char*>(&V),2); };
    const auto Long = [&](quint32 V) { V=qToLittleEndian(V); Bytes.append(reinterpret_cast<const char*>(&V),4); };
    const auto Entry = [&](int Id,int Type,int N,quint32 V) { Word(Id); Word(Type); Long(N); Long(V); };
    Word(Count+1);
    const auto Table = Bytes.mid(10,Count*12);
    Bytes.append(Table);
    const auto Crop = Bytes.size();
    Entry(50720,3,2,(48<<16)|60);
    Long(0);
    const auto Preview = Bytes.size();
    Word(5);
    Entry(254,4,1,1);
    Entry(256,4,1,12);
    Entry(257,4,1,8);
    Entry(330,4,1,quint32(Primary));
    Entry(50706,1,4,0x0401);
    Long(0);
    qToLittleEndian<quint32>(quint32(Preview),Bytes.data()+4);
    for (const auto Expected : {60,64,0}) {
        File F{Bytes};
        QCOMPARE(F.Run("dng"),HC_TAG_OK);
        const auto Fields = F.result_["fields"].toObject();
        if (!Expected) {
            QVERIFY(!Fields.contains("tag.photo.width"));
            QVERIFY(!Fields.contains("tag.photo.height"));
        } else {
            QCOMPARE(Fields["tag.photo.width"].toArray().first().toObject()["value"].toString().toInt(),Expected);
            QCOMPARE(Fields["tag.photo.height"].toArray().first().toObject()["value"].toString().toInt(),Expected==60 ? 48 : 64);
        }
        if (Expected==60) qToLittleEndian<quint16>(65000,Bytes.data()+Crop);
        else qToLittleEndian<quint32>(1,Bytes.data()+Primary+10);
    }
}

void TagCoreTests::boundaries()
{
    File F{bytes("core/sample.jpg")};
    File Canvas{QByteArray::fromHex("524946461600000057454250565038580a000000000000000f27000f2700")};
    QCOMPARE(Canvas.Run("webp"),HC_TAG_OK);
    QCOMPARE(Canvas.result_["fields"].toObject()["tag.photo.width"].toArray().first().toObject()["value"].toString(),"10000");
    File Movie{bytes("core/sample.mp4")};
    const auto At = Movie.data_.indexOf("moov")-4;
    QVERIFY(At>=0);
    const auto Size = qFromBigEndian<quint32>(Movie.data_.constData()+At);
    constexpr quint32 Padding = 9*1024*1024;
    QByteArray Free(Padding,0);
    qToBigEndian(Padding,Free.data());
    Free.replace(4,4,"free");
    Movie.data_.insert(At+Size,Free);
    qToBigEndian<quint32>(Size+Padding,Movie.data_.data()+At);
    QCOMPARE(Movie.Run("mp4"),HC_TAG_OK);
    QVERIFY(Movie.total_<=512*1024);
    const auto Fields = Movie.result_["fields"].toObject();
    for (const auto* Key : {"tag.title","tag.video.width","tag.video.height","tag.video.duration","tag.video.codec"})
        QVERIFY2(Fields.contains(Key),Key);

    for (const auto& Pair : QList<QPair<QString,QString>>{{"mp4","mkv"},{"mkv","mp4"},{"avi","mp4"},{"flac","mp3"}}) {
        File Other{bytes((Pair.first=="avi" ? "extra/sample." : "core/sample.")+Pair.first)};
        QCOMPARE(Other.Run(Pair.second),HC_TAG_OK);
        QCOMPARE(Other.result_["fields"].toObject()["tag.raw.hc.Format"].toArray().first().toObject()["value"].toString(),Pair.first);
    }
    QByteArray Frame(417,0);
    Frame.replace(0,4,QByteArray::fromHex("fffb9000"));
    File Noise{QByteArray(59000,0)+"noise"+Frame+Frame};
    QCOMPARE(Noise.Run("mp3"),HC_TAG_OK);
    Noise.data_.chop(417);
    QCOMPARE(Noise.Run("mp3"),HC_TAG_UNSUPPORTED);
    File V1{QByteArray(512,0)+"TAG"+"Footer"+QByteArray(119,0)};
    QCOMPARE(V1.Run("mp3"),HC_TAG_OK);
    QCOMPARE(V1.result_["fields"].toObject()["tag.title"].toArray().first().toObject()["value"].toString(),"Footer");
    File Ape{QByteArray(512,0)+QByteArray::fromHex("06000000000000005469746c6500")+"Footer"+"APETAGEX"
        +QByteArray::fromHex("d00700003400000001000000000000000000000000000000")};
    QCOMPARE(Ape.Run("wv"),HC_TAG_UNSUPPORTED);
    Ape.data_.prepend(QByteArray(9*1024*1024,0));
    QCOMPARE(Ape.Run("mp3"),HC_TAG_OK);
    QVERIFY(Ape.total_<=256*1024);
    QCOMPARE(Ape.result_["fields"].toObject()["tag.title"].toArray().first().toObject()["value"].toString(),"Footer");
    File Text{QByteArray("export const test = 1;")};
    QCOMPARE(Text.Run("ts"),HC_TAG_UNSUPPORTED);
    File Sidecar{QByteArray::fromHex("0005160700020000")};
    QCOMPARE(Sidecar.Run("mov"),HC_TAG_UNSUPPORTED);
    F.max_ = 3;
    QCOMPARE(F.Run("jpg"),0);
    QVERIFY(!F.result_["fields"].toObject().contains("tag.rating"));
    QCOMPARE(F.total_,F.data_.size()); // forced short reads populate the first block once
    File Cached{bytes("core/sample.mp3")};
    QCOMPARE(Cached.Run("mp3"),HC_TAG_OK);
    QCOMPARE(Cached.reads_,1);
    QCOMPARE(Cached.total_,Cached.data_.size());
    F.stop_ = true;
    QCOMPARE(F.Run("jpg"),HC_TAG_CANCELLED);
    F.stop_ = false;
    F.max_ = -1;
    QCOMPARE(F.Run("jpg"),HC_TAG_ERROR);
    F = File{bytes("extra/sample.xmp")};
    F.data_.replace("xmp:Rating=\"0\"", "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" dc:title=\"" + QByteArray(5000,'x') + "\"");
    QCOMPARE(F.Run("xmp"),0);
    const auto Title = F.result_["fields"].toObject()["tag.title"].toArray().at(0);
    QVERIFY(Title["truncated"].toBool());
    QCOMPARE(Title["value"].toString().size(),4096);
    F = File{bytes("core/sample.jpg")};
    F.data_.replace(QByteArray::fromHex("100102000600000026000000"),QByteArray::fromHex("120103000100000006000000"));
    QCOMPARE(F.Run("jpg"),0);
    QCOMPARE(F.result_["fields"].toObject()["tag.photo.orientation"].toArray().at(0)["value"].toString(),"6");
    for (const auto& Item : rows()) {
        const auto Path = Item.toObject()["path"].toString();
        if (!Item.toObject()["error"].toString().isEmpty()) continue;
        File Large{bytes(Path)};
        Large.virtualSize_ = 5LL << 30;
        const auto Ext = QFileInfo(Path).suffix();
        const int Code = Large.Run(Ext);
        const bool Image = QStringList{"jpg","png","webp","tiff","heic","avif","xmp"}.contains(Ext);
        QVERIFY2(Large.total_ <= (Image ? 1024*1024 : meta::limits::IndexReadBytes)
            && Large.reads_ <= (Image ? 4096 : 32768),qPrintable(Path));
        qInfo() << "LARGE" << Ext << Code << Large.total_ << Large.reads_;
        // Zero extension leaves bytes after IEND/FRM8, and no next EBML element
        // after the declared Segment. LibRaw rejects the size before parsing.
        if (Ext == "png" || Ext == "dff") QCOMPARE(Code,HC_TAG_ERROR);
        if (Ext == "dng") QCOMPARE(Code,HC_TAG_OK);
        if (Ext == "xmp") QCOMPARE(Code,HC_TAG_LIMIT);
        if (Ext == "mkv" || Ext == "webm") {
            QCOMPARE(Code,HC_TAG_OK);
            QVERIFY(Large.result_["fields"].toObject().contains("tag.video.width"));
        }
    }
}

void TagCoreTests::mutations()
{
    QRandomGenerator Rng(20261215);
    for (const auto& Item : rows()) {
        const auto Path = Item.toObject()["path"].toString();
        for (int I = 0; I < 8; ++I) {
            File F{bytes(Path)};
            if (I < 4) F.data_.truncate(F.data_.size()*I/4);
            else for (int J = 0; J < I; ++J) F.data_[Rng.bounded(int(F.data_.size()))] = char(Rng.generate());
            const int Code = F.Run(QFileInfo(Path).suffix());
            QVERIFY(Code == 0 || Code == HC_TAG_UNSUPPORTED || Code == HC_TAG_ERROR || Code == HC_TAG_LIMIT);
            QVERIFY(F.total_ <= meta::limits::IndexReadBytes && F.reads_ <= 32768);
        }
    }
}

// tests/data/tags/large.py supplies a single verified file at a time.
void TagCoreTests::largeFile()
{
    const auto Path = qEnvironmentVariable("HC_TAG_LARGE_FILE");
    if (Path.isEmpty()) QSKIP("Set HC_TAG_LARGE_FILE via large.py for the multi-GiB fixtures");
    QFile Media(Path);
    QVERIFY(Media.open(QIODevice::ReadOnly | QIODevice::Unbuffered));
    File F;
    F.disk_ = &Media;
    F.virtualSize_ = Media.size();
    QVERIFY(F.virtualSize_ >= (5LL << 29));
    const auto Ext = QFileInfo(Path).suffix();
    QElapsedTimer Timer;
    Timer.start();
    const auto Code = F.Run(Ext);
    const auto Micros = Timer.nsecsElapsed()/1000;
    const auto Fields = F.result_["fields"].toObject();
    qInfo().noquote() << "DISK" << QFileInfo(Path).fileName() << F.virtualSize_ << Code
        << Fields.size() << F.total_ << F.reads_ << Micros << F.highest_
        << QJsonDocument(Fields).toJson(QJsonDocument::Compact);
    QCOMPARE(Code,HC_TAG_OK);
    QVERIFY(F.total_ <= meta::limits::IndexReadBytes && F.reads_ <= 32768);
    const auto Value = [&](const QString& Key) { return Fields[Key].toArray().first().toObject()["value"].toString(); };
    if (Ext != "ts") QCOMPARE(Value("tag.title"),"HC synthetic");
    if (Ext == "dsf" || Ext == "dff") {
        QVERIFY(F.highest_ > INT32_MAX);
        QCOMPARE(Fields["tag.artist"].toArray().size(),2);
    }
    if (Ext == "dsf" || Ext == "dff" || Ext == "flac") return;
    QCOMPARE(Value("tag.video.width"),"640");
    QCOMPARE(Value("tag.video.height"),"360");
    QVERIFY(!Value("tag.video.codec").isEmpty());
    QVERIFY(Value("tag.video.duration").toLongLong() > 0);
    if (Ext != "ts") QCOMPARE(Value("tag.comment"),"HC tail");
    const bool Matroska = Ext == "mkv" || Ext == "webm";
    QCOMPARE(Fields["tag.video.audioTracks"].toArray().size(),Matroska ? 2 : 1);
    if (Matroska) {
        QVERIFY(F.highest_ > INT32_MAX);
        QVERIFY(F.reads_ <= 4096); // Don't traverse the full CuePoint list.
        QCOMPARE(Fields["tag.video.subtitles"].toArray().size(),1);
    }
}

void TagCoreTests::cleanupTestCase()
{
    if (Core) FreeLibrary(Core);
    if (Heif) FreeLibrary(Heif);
    CoUninitialize();
}

QTEST_GUILESS_MAIN(TagCoreTests)
