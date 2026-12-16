#include "stdafx.h"
#include "tstMetaContract.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "HyperCommanderBuiltInPlugin/HyperTag/core/byteSource.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagSchema.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/meta/metaJson.hpp"
#include "commonLibs/meta/metaStore.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcMetaContractTests, "hc.tests.MetaContract")

using namespace hc::meta;
using namespace hc::tag;

namespace
{
    QByteArray Serialize(const QJsonObject& Object)
    {
        return QJsonDocument(Object).toJson(QJsonDocument::Compact);
    }
    int Outstanding = 0;
}

void MetaContractTests::roundTrip()
{
    for (auto Source : {IdSource::Ntfs128, IdSource::Refs128, IdSource::Index64, IdSource::PathOnly}) {
        ReadResult Input;
        auto& Key = Input.key_;
        Key.path_ = QStringLiteral("\\\\server\\share\\이름");
        Key.idSource_ = Source;
        Key.fileId_ = QByteArray(Source == IdSource::PathOnly ? 0 : Source == IdSource::Index64 ? 8 : 16, '\xff');
        Key.volumeGuid_ = QUuid::createUuid();
        Key.volumeSerial_ = UINT64_MAX;
        Key.rev_ = {INT64_MAX, 9007199254740993LL, 123};
        Key.sidecarRev_ = Revision{100, 101, 102};
        Input.generation_ = UINT64_MAX;
        Input.state_ = ReadState::Hit;
        Input.fields_["tag.artist"] = {{QString("B")}, {QString("A")}, {QString("B")}};
        Input.fields_["tag.rating"] = {{qint64(0)}};
        Input.fields_["tag.raw.test.values"] = {{qint64(INT64_MIN)}, {1.25},
            {BinaryRef{"42", "image/png", INT64_MAX, QByteArray(32, '\0')}}};
        const auto Taken = QDateTime::fromString("2024-01-02T12:34:56.123+09:00", Qt::ISODateWithMs);
        Input.fields_["tag.photo.taken"] = {{Taken}};
        const auto Result = ParseResult(Serialize(ResultJson(Input)));
        QVERIFY(Result && *Result == Input);
        QVERIFY(!Result->fields_.contains("tag.title"));
        QCOMPARE(std::get<QDateTime>(Result->fields_["tag.photo.taken"].first().value_).offsetFromUtc(), 32400);
        Key.fileId_ += 'x';
        QVERIFY(!Key.IsValid());
    }
}

void MetaContractTests::invalid()
{
    ReadResult Result;
    Result.key_.path_ = "C:/sample";
    Result.truncated_ = true;
    Result.fields_["tag.title"] = {Preview(QString(4095, 'a') + QStringLiteral("음"))};
    const auto& Short = Result.fields_["tag.title"].first();
    QVERIFY(Short.truncated_);
    QCOMPARE(std::get<QString>(Short.value_).size(), 4095);
    for (int State = 0; State <= int(ReadState::Error); ++State) {
        Result.state_ = ReadState(State);
        Result.errorCode_ = State == int(ReadState::Error) ? "tag-future-error" : "";
        QVERIFY(ParseResult(Serialize(ResultJson(Result))) == Result);
    }
    auto Json = ResultJson(Result);
    QVERIFY(!ParseResult(Serialize(Json).chopped(1)));
    QVERIFY(!ParseResult(Serialize(Json) + QByteArray(limits::ResponseBytes, ' ')));
    Json["protocol"] = Protocol + 1;
    QVERIFY(!ParseResult(Serialize(Json)));
    Json["protocol"] = Protocol;
    Json["state"] = 99;
    QVERIFY(!ParseResult(Serialize(Json)));
    Json["state"] = 0;
    Json["generation"] = 1.0;
    QVERIFY(!ParseResult(Serialize(Json)));
    Json["generation"] = "18446744073709551616";
    QVERIFY(!ParseResult(Serialize(Json)));
    Json = ResultJson(Result);
    QJsonObject Fields;
    for (int N = 0; N <= limits::Fields; ++N)
        Fields.insert("tag.raw.test." + QString::number(N), QJsonArray{ValueJson({qint64(0)})});
    Json["fields"] = Fields;
    QVERIFY(!ParseResult(Serialize(Json)));
    QVERIFY(!ParseValue({{"type", 99}, {"truncated", false}, {"value", "x"}}));
}

void MetaContractTests::raw()
{
    QCOMPARE(RawId({"id3v2", {}, "TXXX:MOOD"}), "tag.raw.id3v2.TXXX_3AMOOD");
    QCOMPARE(RawId({"mp4", {}, QStringLiteral("©ART")}), "tag.raw.mp4._C2_A9ART");
    QCOMPARE(RawId({"exif", "Photo", "ExposureTime"}), "tag.raw.exif.Photo.ExposureTime");
    QCOMPARE(RawId({"mkv", {}, "PART_NUMBER", 30}), "tag.raw.mkv.30.PART_5FNUMBER");
    const RawKey Key{"vorbis", {}, QStringLiteral("_.한글-")};
    QVERIFY(ParseRawId(RawId(Key)) == Key);
    for (auto Bad : {"a_", "_FF", "_2e", "_41", ".", "_00", ""}) QVERIFY(!DecodeSegment(Bad));
    QVERIFY(!ParseRawId("tag.raw.exif.Make"));
    QVERIFY(!ParseRawId("tag.raw.mp4.a.b"));
    const QString Long = "tag.raw.test." + QString(187, 'x');
    QVERIFY(CanRegister(Long, 19999));
    QVERIFY(!CanRegister(Long, 20000));
    QVERIFY(!CanRegister(Long + "x", 1));
    QVERIFY(ParseRawId(Long + "x"));
    QSet<QByteArray> Ids;
    for (const auto& Field : Schema) {
        const QByteArray Id(Field.id_.data(), Field.id_.size());
        QVERIFY(!Ids.contains(Id));
        Ids.insert(Id);
    }
    for (const auto& Map : CommonKeys)
        QVERIFY(Ids.contains(QByteArray(Map.field_.data(), Map.field_.size())));
}

extern "C" const HcTagApi* HcTagGetApi(int Version)
{
    static const auto Read = +[](const HcTagSource*, HcTagInput, HcTagBuffer*) { return HC_TAG_OK; };
    static const HcTagApi Table{sizeof(HcTagApi), HC_TAG_ABI_VERSION, Read, Read,
        [](uintptr_t, HcTagInput, HcTagBuffer* Out) {
            *Out = {new char[2]{'[', ']'}, 2};
            ++Outstanding;
            return HC_TAG_ERROR;
        },
        [](HcTagBuffer* Out) {
            *Out = {new char[2]{'{', '}'}, 2};
            ++Outstanding;
            return HC_TAG_OK;
        },
        [](HcTagBuffer Buffer) { delete[] Buffer.data; --Outstanding; }};
    return Version == HC_TAG_ABI_VERSION ? &Table : nullptr;
}

void MetaContractTests::abi()
{
    static_assert(sizeof(HcTagApi) == 48 && sizeof(HcTagSource) == 48 && sizeof(HcTagBuffer) == 16);
    QVERIFY(!Compatible(HcTagGetApi(0)));
    const auto* Api = HcTagGetApi(1);
    QVERIFY(Compatible(Api));
    auto Short = *Api;
    --Short.size;
    QVERIFY(!Compatible(&Short));
    HcTagSource Source{sizeof(HcTagSource), 1, nullptr, [](void*) -> int64_t { return 0; },
        [](void*, int64_t, char*, int64_t) -> int64_t { return 0; },
        [](void*) { return 0; }, [](void*) { return 0; }};
    QVERIFY(Compatible(&Source));
    ++Source.version;
    QVERIFY(!Compatible(&Source));
    HcTagBuffer Buffer{};
    QCOMPARE(Api->describe(&Buffer), HC_TAG_OK);
    QCOMPARE(QByteArray(Buffer.data, Buffer.size), "{}");
    Api->free(Buffer);
    QCOMPARE(Outstanding, 0);
    Buffer = {};
    QCOMPARE(Api->writeCopy(0, {}, &Buffer), HC_TAG_ERROR);
    QCOMPARE(Outstanding, 1);
    Api->free(Buffer);
    QCOMPARE(Outstanding, 0);
}

QTEST_APPLESS_MAIN(MetaContractTests)
