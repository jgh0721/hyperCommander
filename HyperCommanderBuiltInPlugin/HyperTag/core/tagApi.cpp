#include "stdafx.h"
#include "api.h"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "providers/providers.hpp"
#include "tagPatch.hpp"
#include "providers/copyWriter.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace {
    using namespace hc;
    int reply(HcTagBuffer* Output, const QJsonObject& Value)
    {
        if (!Output || Output->data || Output->size) return HC_TAG_ERROR;
        const auto Bytes = QJsonDocument(Value).toJson(QJsonDocument::Compact);
        if (Bytes.size() > meta::limits::ResponseBytes) return HC_TAG_LIMIT;
        Output->data = new char[Bytes.size()];
        Output->size = Bytes.size();
        std::memcpy(Output->data, Bytes.constData(), Bytes.size());
        return HC_TAG_OK;
    }

    int describe(HcTagBuffer* Output) try
    {
        return reply(Output, {{"protocol", meta::Protocol}, {"providers", tag::Descriptors()}});
    } catch (...) { return HC_TAG_ERROR; }

    int run(const HcTagSource* Source, HcTagInput Input, HcTagBuffer* Output, bool Probe) try
    {
        if (!tag::Compatible(Source)) return HC_TAG_BAD_VERSION;
        if (!Input.data || !Input.size || Input.size > 256) return HC_TAG_ERROR;
        const auto Options = QJsonDocument::fromJson(QByteArray::fromRawData(Input.data, qsizetype(Input.size))).object();
        const auto Type = Options["format"].toString().toLower();
        const auto Cursor = Options["cursor"].toInt(0);
        if (Options.size() != 2 + Options.contains("cursor") || Options["protocol"].toInt() != meta::Protocol
            || Type.isEmpty() || Cursor < 0) return HC_TAG_BAD_VERSION;
        if (tag::Descriptors(Type).isEmpty()) return HC_TAG_UNSUPPORTED;
        tag::Input File(*Source,Type=="png");
        QString Actual;
#ifdef HC_TAG_METRICS
        File.Measure("signature",[&] { Actual = tag::Detect(File,Type); return !Actual.isEmpty(); });
#else
        Actual = tag::Detect(File,Type);
#endif
        if (Actual.isEmpty()) return File.Status() ? File.LastError() : HC_TAG_UNSUPPORTED;
        const auto Providers = tag::Descriptors(Actual);
        if (Probe) return reply(Output, {{"protocol", meta::Protocol}, {"providers", Providers}});
        tag::Fields Fields;
        if (Actual!=Type) Fields.Raw("hc","Format",Actual);
        if (!tag::Collect(File, Actual, Fields) || File.Status()) return File.Status() ? File.LastError() : HC_TAG_ERROR;
        QJsonArray Names;
        for (const auto& P : Providers) Names.append(P.toObject()["id"]);
        QJsonObject Page;
        int Next = Cursor;
        qsizetype Bytes = 0;
        for (auto It = Fields.values_.cbegin() + qMin<qsizetype>(Cursor,Fields.values_.size()); It != Fields.values_.cend(); ++It) {
            const auto Size = QJsonDocument(QJsonObject{{It.key(),It.value()}}).toJson(QJsonDocument::Compact).size();
            if (Bytes + Size > 800*1024) {
                if (!Page.isEmpty()) break;
                Fields.truncated_ = true;
            } else {
                Page[It.key()] = It.value();
                Bytes += Size;
            }
            ++Next;
        }
        return reply(Output, {{"protocol", meta::Protocol}, {"fields", Page}, {"providers", Names}, {"truncated", Fields.truncated_},
            {"next", Next < Fields.values_.size() ? Next : -1}});
    } catch (...) { return HC_TAG_ERROR; }

    int probe(const HcTagSource* Source, HcTagInput Input, HcTagBuffer* Output) { return run(Source, Input, Output, true); }
    int readTags(const HcTagSource* Source, HcTagInput Input, HcTagBuffer* Output) { return run(Source, Input, Output, false); }

    int writeCopy(uintptr_t Copy, HcTagInput Input, HcTagBuffer* Output) try
    {
        if (!Copy || !Output || Output->data || Output->size || !Input.data || !Input.size || Input.size>meta::limits::ResponseBytes) return HC_TAG_ERROR;
        auto Edit = QJsonDocument::fromJson(QByteArray::fromRawData(Input.data,qsizetype(Input.size))).object();
        if ((Edit.size()!=6 && !(Edit.size()==7 && Edit["options"].isObject())) || Edit["protocol"].toInt()!=meta::Protocol || Edit["op"]!="tag.writeCopy") return HC_TAG_ERROR;
        auto File = reinterpret_cast<HANDLE>(Copy);
        const auto Patch = Edit.contains("options") ? std::nullopt : tag::tagPatch(File,Edit["format"].toString(),Edit["key"].toString(),
            Edit["before"].toString().toUtf8(),Edit["after"].toString().toUtf8());
        if (!Patch) {
            if (!tag::WriteMetadata(File,Edit) || !FlushFileBuffers(File)) return HC_TAG_UNSUPPORTED;
            return reply(Output, {{"protocol",meta::Protocol},{"written",true}});
        }
        LARGE_INTEGER Position{};
        Position.QuadPart = Patch->offset_;
        DWORD Written{};
        if (!SetFilePointerEx(File,Position,nullptr,FILE_BEGIN)
            || !WriteFile(File,Patch->after_.constData(),DWORD(Patch->after_.size()),&Written,nullptr)
            || Written != Patch->after_.size() || !FlushFileBuffers(File)) return HC_TAG_ERROR;
        return reply(Output, {{"protocol",meta::Protocol},{"written",true}});
    } catch (...) { return HC_TAG_ERROR; }
    void release(HcTagBuffer Buffer) { delete[] Buffer.data; }
}

extern "C" const HcTagApi* HcTagGetApi(int RequestedVersion)
{
    static const HcTagApi Api{sizeof(HcTagApi), HC_TAG_ABI_VERSION, probe, readTags, writeCopy, describe, release};
    return RequestedVersion == HC_TAG_ABI_VERSION ? &Api : nullptr;
}
