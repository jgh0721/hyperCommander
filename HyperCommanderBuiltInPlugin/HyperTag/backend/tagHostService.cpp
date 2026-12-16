#include "stdafx.h"
#include "tagHostService.hpp"
#include "componentCatalog.hpp"
#include <QCryptographicHash>
#include <QFileInfo>
#include <QDir>
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagPatch.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "../core/byteSource.hpp"
#include "../core/tagEdits.hpp"
#include <QtEndian>
#include "commonLibs/meta/metaTypes.hpp"
#include "commonLibs/Qt/sha256.hpp"
#include "pluginHost/pipeChannel.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScopeGuard>
#include <objbase.h>
#ifdef HC_TAG_METRICS
#include <psapi.h>
#endif

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag {
    using plugins::HostError;
    namespace {
        struct Reader {
            HANDLE handle_;
            storage::OperationContext context_;
            qint64 length_, remaining_ = meta::limits::IndexReadBytes;
            int error_ = 0;
#ifdef HC_TAG_METRICS
            int reads_ = 0;
            QJsonObject providers_;
#endif
            std::function<int(QByteArray,QByteArray)> picture_;
            static int picture(void* Data, HcTagInput Mime, HcTagInput Bytes) try {
                if (!Bytes.size || Bytes.size > meta::limits::IndexReadBytes || Mime.size > 128) return 0;
                return static_cast<Reader*>(Data)->picture_(QByteArray(Mime.data,Mime.size), QByteArray(Bytes.data,Bytes.size));
            } catch (...) { return 0; }
            static int cancelled(void* Data) {
                const auto& Context = static_cast<Reader*>(Data)->context_;
                return Context.stopToken_.stop_requested() || std::chrono::steady_clock::now() >= Context.deadline_;
            }
            static int64_t readAt(void* Data, int64_t Offset, char* Out, int64_t Count) {
                auto& Self = *static_cast<Reader*>(Data);
                if (cancelled(Data) || !Out || Offset < 0 || Count < 0 || Count > INT64_MAX - Offset) {
                    Self.error_ = ERROR_INVALID_PARAMETER;
                    return -1;
                }
                if (Offset >= Self.length_ || !Count) return 0;
                Count = std::min<int64_t>(Self.length_ - Offset, Count);
                if (Count > Self.remaining_) { Self.error_ = ERROR_FILE_TOO_LARGE; return -1; }
                LARGE_INTEGER At{};
                At.QuadPart = Offset;
                DWORD Read = 0;
                if (!SetFilePointerEx(Self.handle_, At, nullptr, FILE_BEGIN) ||
                    !ReadFile(Self.handle_, Out, DWORD(Count), &Read, nullptr)) {
                    Self.error_ = int(GetLastError());
                    return -1;
                }
#ifdef HC_TAG_METRICS
                ++Self.reads_;
#endif
                Self.remaining_ -= Read;
                return Read;
            }
        };
    }

    bool TagHostService::Initialize(HMODULE Module, uintptr_t Heif)
    {
        heif_ = Heif;
        const auto GetApi = reinterpret_cast<decltype(&HcTagGetApi)>(GetProcAddress(Module, "HcTagGetApi"));
        if (!GetApi || !Compatible(api_ = GetApi(HC_TAG_ABI_VERSION))) return false;
        return true;
    }

    storage::Result<QJsonObject> TagHostService::Probe() const
    {
        HcTagBuffer Buffer{};
        const auto Guard = qScopeGuard([&] { if (Buffer.data) api_->free(Buffer); });
        if (api_->describe(&Buffer) != HC_TAG_OK || !Buffer.data || Buffer.size > meta::limits::ResponseBytes)
            return HostError("tag-describe");
        const auto Info = QJsonDocument::fromJson(QByteArray::fromRawData(Buffer.data, qsizetype(Buffer.size))).object();
        if (Info["protocol"].toInt() != meta::Protocol) return HostError("tag-version");
        return Info;
    }

    storage::Result<QByteArray> TagHostService::Stream(const QJsonObject& Request, bool Close)
    {
        if (stream_.isEmpty() || Request["stream"] != stream_) return HostError("tag-art-stream");
        if (Close && Request.size() == 1) {
            stream_.clear();
            current_.clear();
            offset_ = 0;
            return QByteArray("{\"closed\":true}");
        }
        const auto Count = Request["count"].toString().toInt();
        if (Close || Request.size()!=2 || Count < 1 || Count > 262144) return HostError("tag-art-size");
        const auto& Data = pictures_[current_].data_;
        auto Chunk = Data.mid(offset_,Count);
        offset_ += Chunk.size();
        Chunk.prepend(offset_ == Data.size() ? '\1' : '\0');
        return Chunk;
    }

    storage::Result<QJsonObject> TagHostService::WriteCopy(const QJsonObject& Request, storage::OperationContext Context)
    {
        const auto Raw = Request["handle"].toString().toULongLong();
        plugins::WinHandle Copy(reinterpret_cast<HANDLE>(Raw));
        if (!Copy.Valid() || !Raw || !writableCopy(Copy.Get()) || (Request.size()!=7 && !(Request.size()==8 && Request["options"].isObject())) || Request["op"]!="tag.writeCopy"
            || Request["protocol"].toInt()!=meta::Protocol || GetFileType(Copy.Get())!=FILE_TYPE_DISK)
            return HostError("tag-write-command");
        if (auto Stop = Context.Check({"hypertag"})) return *Stop;
        auto Edit = Request;
        const bool Png=Request["format"]=="png";
        if (Request["format"]=="xmp" || (Png && Request["options"]["xmp"].isString())) {
            const auto Policy=Request["options"].toObject();
            const auto Library=Policy["xmp"].toString();
            const auto Fields=DecodeFields(Policy["fields"].toObject());
            if (!Fields) return HostError("tag-xmp-request");
            auto Properties=PhotoProperties(*Fields);
            if (Properties.isEmpty() || !QDir::isAbsolutePath(Library) || !Library.endsWith("/XMPToolkit/hc-xmp.dll"))
                return HostError("tag-xmp-request");
            plugins::WinHandle Locked(CreateFileW(Library.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
                OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            BY_HANDLE_FILE_INFORMATION Info{};
            if (!Locked.Valid() || !GetFileInformationByHandle(Locked.Get(),&Info) || Info.nNumberOfLinks!=1 ||
                Info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT || Info.nFileSizeHigh || Info.nFileSizeLow>(8<<20))
                return HostError("tag-xmp-file");
            const auto Dll=bytesAt(Locked.Get(),0,Info.nFileSizeLow);
            const auto Hash=QCryptographicHash::hash(Dll,QCryptographicHash::Sha256).toHex();
            bool Allowed=false;
            for (const auto& Row : QJsonDocument::fromJson(components::Catalog).array())
                if (Row.toObject()["id"]=="XMPToolkit" &&
                    Row.toObject()["files"].toObject()["hc-xmp.dll"].toString().toLatin1()==Hash) Allowed=true;
#ifdef HC_TAG_XMP_TEST_SHA
            if (Hash==HC_TAG_XMP_TEST_SHA) Allowed=true;
#endif
            if (!Allowed || Dll.isEmpty()) return HostError("tag-xmp-pin");
            auto Module=LoadLibraryExW(QDir::toNativeSeparators(Library).toStdWString().c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!Module) return HostError("tag-xmp-load");
            auto Release=qScopeGuard([&] { FreeLibrary(Module); });
            using Update=int(*)(const char*,unsigned,const char*,const char*,char*,unsigned);
            const auto Write=reinterpret_cast<Update>(GetProcAddress(Module,"HcXmpWriteV1"));
            LARGE_INTEGER Size{};
            if (!Write || !GetFileSizeEx(Copy.Get(),&Size)) return HostError("tag-xmp-abi");
            QByteArray Original;
            if (Png) {
                for (qint64 Offset=8;Offset<=Size.QuadPart-12;) {
                    const auto H=bytesAt(Copy.Get(),Offset,8);
                    if (H.size()!=8) return HostError("tag-xmp-read");
                    const qint64 Length=qFromBigEndian<quint32>(H.constData());
                    if (Length>Size.QuadPart-Offset-12) return HostError("tag-xmp-read");
                    if (H.endsWith("IEND")) break;
                    if (H.endsWith("iTXt") && Length>=22 && bytesAt(Copy.Get(),Offset+8,17)=="XML:com.adobe.xmp") {
                        if (Length>65536 || bytesAt(Copy.Get(),Offset+25,5)!=QByteArray(5,0)) return HostError("tag-xmp-read");
                        Original=bytesAt(Copy.Get(),Offset+30,Length-22);
                        if (Original.size()!=Length-22) return HostError("tag-xmp-read");
                    }
                    Offset+=12+Length;
                }
            } else {
                if (Size.QuadPart>(2<<20)) return HostError("tag-xmp-abi");
                Original=bytesAt(Copy.Get(),0,Size.QuadPart);
                if (Original.size()!=Size.QuadPart) return HostError("tag-xmp-read");
            }
            QByteArray Buffer(2<<20,Qt::Uninitialized);
            for (auto It=Properties.cbegin();It!=Properties.cend();++It) {
                for (const auto& V : It.value()) if (V.contains(QChar(31))) return HostError("tag-xmp-request");
                const auto Text=It.value().join(QChar(31)).toUtf8();
                const auto N=Write(Original.constData(),unsigned(Original.size()),It.key().toLatin1().constData(),
                    Text.constData(),Buffer.data(),unsigned(Buffer.size()));
                if (N<1 || N>Buffer.size()) return HostError("tag-xmp-write");
                Original=Buffer.left(N);
            }
            if (!Png) {
                DWORD Written{};
                if (!SetFilePointerEx(Copy.Get(),{},nullptr,FILE_BEGIN) ||
                    !WriteFile(Copy.Get(),Original.constData(),DWORD(Original.size()),&Written,nullptr) || Written!=DWORD(Original.size()) ||
                    !SetEndOfFile(Copy.Get()) || !FlushFileBuffers(Copy.Get())) return HostError("tag-xmp-write");
                return QJsonObject{{"protocol",meta::Protocol},{"written",true}};
            }
            auto Options=Policy;
            Options["packet"]=QString::fromUtf8(Original);
            Edit["options"]=Options;
        }
        Edit.remove("handle");
        plugins::WinHandle Mapping(reinterpret_cast<HANDLE>(Request["options"]["pictureHandle"].toString().toULongLong()));
        const auto Bytes = QJsonDocument(Edit).toJson(QJsonDocument::Compact);
        HcTagBuffer Output{};
        const auto Guard = qScopeGuard([&] { if (Output.data) api_->free(Output); });
        if (api_->writeCopy(Raw,{Bytes.constData(),uint64_t(Bytes.size())},&Output)!=HC_TAG_OK
            || !Output.data || Output.size>1024) return HostError("tag-write-copy");
        auto Reply = QJsonDocument::fromJson(QByteArray::fromRawData(Output.data,qsizetype(Output.size))).object();
        if (Reply["protocol"].toInt()!=meta::Protocol || !Reply["written"].toBool()) return HostError("tag-write-result");
        return Reply;
    }

    storage::Result<QJsonObject> TagHostService::Handle(const QJsonObject& Request, storage::OperationContext Context)
    {
        if (Request["protocol"].toInt() != meta::Protocol) return HostError("tag-version");
        const auto Op = Request["op"].toString();
#ifdef HC_TAG_METRICS
        if (Request.size()==3 && Op=="tag.hello" && Request["measure"].toBool()) {
            measure_ = true;
            return Probe();
        }
#endif
        if (Request.size() == 2 && Op == "tag.hello") return Probe();
        if (Op == "tag.readArt" && Request.size()==5) {
            const auto Id = Request["artId"].toString();
            const auto It = pictures_.constFind(Id);
            if (!stream_.isEmpty() || It == pictures_.cend() || !Id.startsWith(epoch_) ||
                It->reference_["size"] != Request["size"] || It->reference_["sha256"] != Request["sha256"])
                return HostError("tag-art-reference");
            stream_ = QUuid::createUuid().toString(QUuid::Id128);
            current_ = Id;
            offset_ = 0;
            return QJsonObject{{"stream",stream_}};
        }
        const bool CanWrite = Op == "tag.canWrite";
        const auto Items = Request["items"].toArray(), Ids = Request["ids"].toArray();
        if ((Op != "tag.read" && !CanWrite) || Request.size()!=5 || !Request["art"].isBool()
            || !Request["ids"].isArray() || Items.isEmpty() || Items.size()>meta::limits::Files
            || CanWrite != !Ids.isEmpty() || Ids.size()>meta::limits::Fields || (CanWrite && Items.size()!=1))
            return HostError("tag-request");

        std::vector<plugins::WinHandle> Files;
        QSet<quintptr> Seen;
        for (const auto& Entry : Items) {
            const auto Item = Entry.toObject();
            for (const auto Key : {"handle","sidecar"}) {
                const auto Raw = Item[Key].toString().toULongLong();
                const auto Handle = reinterpret_cast<HANDLE>(Raw);
                if (Raw && !Seen.contains(Raw) && GetFileType(Handle)==FILE_TYPE_DISK) {
                    Seen.insert(Raw);
                    Files.emplace_back(Handle);
                } else Files.emplace_back();
            }
        }
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return HostError("tag-com");
        ++initialized_;
        QJsonArray Results;
        qsizetype Bytes = 1024;
        {
            const auto Uninitialize = qScopeGuard([&] { CoUninitialize(); ++released_; });
            for (int I=0; I<Items.size(); ++I) {
                if (Context.stopToken_.stop_requested()) break;
                const auto Item = Items.at(I).toObject();
                const auto Format = Item["format"].toString();
                const auto Cursor = Item["cursor"].toInt(-1);
                if (Item.size()!=4 || Cursor<0 || Cursor>=meta::limits::Fields || Format.size()>16 || Format.isEmpty())
                    return HostError("tag-item");
                const auto Progress = [&](bool Finished) {
                    if (CanWrite) return;
                    if (Context.reportProgress_) {
                        storage::OperationContext::Progress P;
                        P.itemsDone_ = I+int(Finished);
                        P.itemsTotal_ = Items.size();
                        P.currentItem_ = Finished ? "tag.done" : "tag.start";
                        Context.reportProgress_(P);
                    }
                    if (Context.progress_) Context.progress_(2*I+1+int(Finished));
                };
                Progress(false);
                auto Local = Context;
                Local.deadline_ = std::min(Local.deadline_,std::chrono::steady_clock::now()+std::chrono::milliseconds(meta::limits::FileMs));
                QJsonArray Art;
#ifdef HC_TAG_METRICS
                QJsonObject Metrics;
#endif
                QJsonObject Result{{"state","ok"},{"next",-1},{"truncated",false},{"kind",Format}};
                const auto Read = [&](HANDLE File,const QString& Type,bool Sidecar) -> int {
                    LARGE_INTEGER Length{};
                    if (!File || !GetFileSizeEx(File,&Length)) return HC_TAG_ERROR;
                    Reader Input{File,Local,Length.QuadPart};
                    Input.picture_ = [&](QByteArray Mime,QByteArray Data) {
                        if (held_+Data.size()>32LL*1024*1024 || Art.size()>=8 || pictures_.size()>=128) {
                            Result["truncated"] = true;
                            return 0;
                        }
                        const auto Id = epoch_+QUuid::createUuid().toString(QUuid::Id128);
                        QJsonObject Ref{{"artId",Id},{"size",QString::number(Data.size())},{"mime",QString::fromLatin1(Mime.split(';').value(0))},
                            {"pictureType",QString::fromUtf8(Mime).section(";type=",1)},
                            {"sha256",QString::fromLatin1(crypto::Sha256::Hash(Data).toHex())},{"idx",int(Art.size())}};
                        held_ += Data.size();
                        pictures_.insert(Id,{std::move(Data),Ref});
                        Art.append(Ref);
                        return 1;
                    };
                    HcTagMediaSource Source{{sizeof(HcTagMediaSource),HC_TAG_ABI_VERSION,&Input,
                        [](void* Data) -> int64_t { return static_cast<Reader*>(Data)->length_; },Reader::readAt,
                        [](void* Data) { return static_cast<Reader*>(Data)->error_; },Reader::cancelled},heif_,
                        Request["art"].toBool() && !Sidecar && !Cursor && !CanWrite ? Reader::picture : nullptr};
                    const auto Options = QJsonDocument(QJsonObject{{"format",Type},{"protocol",meta::Protocol},
                        {"cursor",Sidecar ? 0 : Cursor}}).toJson(QJsonDocument::Compact);
                    HcTagBuffer Buffer{};
                    const auto Guard = qScopeGuard([&] { if (Buffer.data) api_->free(Buffer); });
                    ++calls_;
                    const auto* Base = &Source.source;
#ifdef HC_TAG_METRICS
                    HcTagMeasuredSource Measured{Source,[](void* Data,const char* Id,int64_t Bytes,int32_t Reads,int64_t Micros,int32_t Io,const char* Reason) {
                        auto& R = *static_cast<Reader*>(Data);
                        PROCESS_MEMORY_COUNTERS Memory{};
                        GetProcessMemoryInfo(GetCurrentProcess(),&Memory,sizeof Memory);
                        R.providers_.insert(QString::fromLatin1(Id),QJsonArray{qint64(Bytes),Reads,qint64(Micros),
                            qint64(Memory.WorkingSetSize),qint64(Memory.PeakWorkingSetSize),Io,QString::fromLatin1(Reason)});
                    }};
                    Measured.media.source.size = sizeof Measured;
                    if (measure_) Base = &Measured.media.source;
                    const auto Capture = qScopeGuard([&] {
                        if (!measure_) return;
                        Metrics["bytes"] = Metrics["bytes"].toInteger()+meta::limits::IndexReadBytes-Input.remaining_;
                        Metrics["reads"] = Metrics["reads"].toInt()+Input.reads_;
                        for (auto It=Input.providers_.cbegin(); It!=Input.providers_.cend(); ++It) Metrics[It.key()] = It.value();
                    });
#endif
                    const auto Code = (CanWrite ? api_->probe : api_->read)(Base,
                        {Options.constData(),uint64_t(Options.size())},&Buffer);
                    if (Code != HC_TAG_OK) return Code;
                    if (!Buffer.data || Buffer.size>meta::limits::ResponseBytes) return HC_TAG_LIMIT;
                    const auto Value = QJsonDocument::fromJson(QByteArray::fromRawData(Buffer.data,qsizetype(Buffer.size))).object();
                    if (Value["protocol"].toInt()!=meta::Protocol) return HC_TAG_ERROR;
                    if (CanWrite) {
                        QJsonObject Support;
                        for (const auto& Id : Ids) Support[Id.toString()] = false;
                        for (const auto& Entry : Value["providers"].toArray()) {
                            const auto Provider = Entry.toObject();
                            for (const auto& Key : Provider["fields"].toArray()) {
                                const auto Field = Key.toObject();
                                const auto Id = Field["id"].toString();
                                if (Field["writable"].toBool() && Support.contains(Id)) Support[Id] = Provider["engine"];
                            }
                        }
                        Result["writable"] = Support;
                    } else {
                        const auto Keys = Value["fields"].toObject();
                        auto All = Result.value("fields").toObject();
                        for (auto It=Keys.begin(); It!=Keys.end(); ++It) All[It.key()] = It.value();
                        if (All.size()>meta::limits::Fields) return HC_TAG_LIMIT;
                        Result["fields"] = All;
                        auto Names = Result.value("providers").toArray();
                        for (const auto& Id : Value["providers"].toArray()) Names.append(Id);
                        Result["providers"] = Names;
                        if (!Sidecar) Result["next"] = Value["next"];
                        if (Value["truncated"].toBool()) Result["truncated"] = true;
                    }
                    return HC_TAG_OK;
                };
                int Code = Read(Files[2*I].Get(),Format,false);
                if (!Code && !CanWrite && !Item["sidecar"].toString().isEmpty()) {
                    if (!QStringList{"dng","cr3","arw","nef"}.contains(Format)) return HostError("tag-sidecar");
                    Code = Read(Files[2*I+1].Get(),"xmp",true);
                }
                if (Code) {
                    Result = {{"state",Code==HC_TAG_UNSUPPORTED ? "unsupported" : Code==HC_TAG_CANCELLED ? "skipped" : "error"},
                        {"error",Code==HC_TAG_LIMIT ? meta::error::Limit : Code==HC_TAG_CANCELLED ? meta::error::Cancelled :
                            Code==HC_TAG_UNSUPPORTED ? "tag-format" : meta::error::Invalid},{"next",-1}};
                } else if (!Art.isEmpty()) Result["art"] = Art;
#ifdef HC_TAG_METRICS
                if (measure_) Result["metrics"] = Metrics;
#endif
                Progress(true);
                const auto N = QJsonDocument(Result).toJson(QJsonDocument::Compact).size()+1;
                const bool Full = Bytes+N>meta::limits::ResponseBytes;
                if (Full || Code) {
                    for (const auto& Ref : Art) held_ -= pictures_.take(Ref.toObject()["artId"].toString()).data_.size();
                }
                if (Full) {
                    if (Results.isEmpty()) Results.append(QJsonObject{{"state","error"},{"error",meta::error::Limit},{"next",-1},{"truncated",true}});
                    break;
                }
                Bytes += N;
                Results.append(Result);
            }
        }
        const bool More = Results.size()<Items.size();
        return QJsonObject{{"protocol",meta::Protocol},{"items",Results},{"next",More ? int(Results.size()) : -1},
            {"truncated",More},{"calls",calls_},{"comInit",initialized_},{"comRelease",released_}};
    }
}
