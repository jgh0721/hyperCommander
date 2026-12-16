#include "stdafx.h"
#include "tagMetrics.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <ShlObj.h>
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/builtinTag.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/providerRegistry.hpp"
#include "commonLibs/meta/metaTypes.hpp"
#include "pluginHost/pluginProcess.hpp"
#include "pluginHost/pipeChannel.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QLoggingCategory>
#include <psapi.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagMetrics, "hc.TagMetrics")

namespace hc::index::content
{
    namespace {
        struct Totals {
            qint64 bytes_ = 0, seeks_ = 0, us_ = 0;
            int count_ = 0;
            qint64 resident_ = 0, logical_ = 0;
            QJsonArray Json() const { return {count_,bytes_,seeks_,us_}; }
        };
        struct Stratum {
            qint64 population_ = 0, eligible_ = 0, size_ = 0, openUs_ = 0, maxBytes_ = 0;
            int overBudget_ = 0, truncated_ = 0;
            QStringList sample_;
            Totals io_;
            int unsupported_ = 0;
            QMap<QString,int> causes_, present_, detected_;
            QMap<QString,Totals> failures_;
            int ok_ = 0, limited_ = 0, failed_ = 0, unavailable_ = 0;
        };
        qint64 peak(HANDLE Process)
        {
            PROCESS_MEMORY_COUNTERS Counters{sizeof Counters};
            return GetProcessMemoryInfo(Process,&Counters,sizeof Counters) ? qint64(Counters.PeakWorkingSetSize) : 0;
        }
    }

    int RunTagMetrics(const QString& Root, const QString& Config, int Samples, const QString& Strata)
    {
        // No settings, index, database or output file is opened. Only aggregate
        // counters cross stdout. Keep the approved host and its read-only handle boundary.
        const QString PathRoot = QDir::fromNativeSeparators(Root);
        const bool Share = PathRoot.startsWith("//") && PathRoot.count('/')==3 &&
            !PathRoot.mid(2).split('/').contains(QString()) && !PathRoot.contains('?') && !PathRoot.startsWith("//./");
        if ((!Share && (PathRoot.size()!=3 || PathRoot.mid(1)!=":/" || !PathRoot[0].isLetter()))
            || !QDir::isAbsolutePath(Config) || !QDir(Config).exists() || !QDir(Config).isEmpty()
            || Samples<1 || Samples>256) return 2;
        const auto Options = tag::BuiltinTagOptions();
        if (!Options) return 3;
        QSet<QString> Formats;
        for (const auto Info : {tag::Audio,tag::Video,tag::Heif,tag::Tiny,tag::Wic,tag::Raw,tag::XmpReader})
            for (const auto& Ext : QString::fromLatin1(Info.extensions_).split(' ')) Formats.insert(Ext);
        QRandomGenerator Random(0x153104);
        QMap<QString,Stratum> Groups;
        QMap<QString,Totals> Providers;
        qint64 Skipped = 0, Links = 0, Dirs = 0;
        QList<qint64> ReadTimes, OpenTimes;
        QElapsedTimer Clock;
        Clock.start();
        QStringList Pending{Share ? QStringLiteral("\\\\?\\UNC\\")+QDir::toNativeSeparators(PathRoot.mid(2))+'\\'
            : QStringLiteral("\\\\?\\")+QDir::toNativeSeparators(PathRoot)};
        while (!Pending.isEmpty() && (!Share || Clock.elapsed()<1800000)) {
            const auto Folder = Pending.takeLast();
            WIN32_FIND_DATAW Data{};
            const auto Handle = FindFirstFileExW((Folder+"*").toStdWString().c_str(),FindExInfoBasic,&Data,
                FindExSearchNameMatch,nullptr,FIND_FIRST_EX_LARGE_FETCH);
            if (Handle==INVALID_HANDLE_VALUE) {
                if (!Dirs && GetLastError()!=ERROR_FILE_NOT_FOUND) return 7;
                if (GetLastError()!=ERROR_FILE_NOT_FOUND) ++Skipped;
                continue;
            }
            const auto Close = qScopeGuard([&] { FindClose(Handle); });
            ++Dirs;
            do {
                const auto Name = QString::fromWCharArray(Data.cFileName);
                if (Name=="." || Name=="..") continue;
                const auto Attr = Data.dwFileAttributes;
                const bool Skip = Attr & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|0x40000|0x400000);
                if (Attr & FILE_ATTRIBUTE_DIRECTORY) {
                    if (Skip) ++Links;
                    else Pending.append(Folder+Name+'\\');
                    continue;
                }
                const auto Dot = Name.lastIndexOf('.');
                if (Dot<0) continue;
                const auto Ext = Name.mid(Dot+1).toLower();
                if (!Formats.contains(Ext)) continue;
                const qint64 Size = (qint64(Data.nFileSizeHigh)<<32) | Data.nFileSizeLow;
                const int Bin = Size < (1LL<<20) ? 0 : Size < (100LL<<20) ? 1 : Size < (1LL<<30) ? 2 : 3;
                auto& Group = Groups[Ext+"-"+QString::number(Bin)];
                ++Group.population_;
                Group.size_ += Size;
                if (Skip) continue;
                ++Group.eligible_;
                if (Group.sample_.size()<Samples) Group.sample_.append(Folder+Name);
                else if (const auto Slot = Random.bounded(quint64(Group.eligible_)); Slot<quint64(Samples))
                    Group.sample_[Slot] = Folder+Name;
            } while (FindNextFileW(Handle,&Data));
            if (GetLastError()!=ERROR_NO_MORE_FILES) ++Skipped;
        }
        // Keep the global reservoir sampling sequence intact for a partial rerun.
        if (!Strata.isEmpty()) {
            const auto Selected = Strata.split(',');
            Groups.removeIf([&](auto It) { return !Selected.contains(It.key()); });
        }
        const auto Walk = Clock.restart();
        plugins::HostLimits Limits;
        Limits.memoryBytes_ = 192ULL<<20;
        Limits.purpose_ = plugins::HostPurpose::TagInspection;
        std::unique_ptr<plugins::PluginProcess> Host;
        plugins::WinHandle Process;
        qint64 Peak = 0;
        int Deaths = 0, Calls = 0;
        const auto Deadline = std::chrono::steady_clock::now()+std::chrono::minutes(29);
        for (int Pass=0; Pass<Samples && std::chrono::steady_clock::now()<Deadline; ++Pass) {
            for (auto It=Groups.begin(); It!=Groups.end() && std::chrono::steady_clock::now()<Deadline; ++It) {
                auto& G = It.value();
                if (Pass>=G.sample_.size() || Deaths>3) continue;
                const auto& Path = G.sample_[Pass];
                const auto Format = It.key().section('-',0,0);
                QElapsedTimer Open;
                Open.start();
                plugins::WinHandle File(CreateFileW(Path.toStdWString().c_str(),GENERIC_READ,
                    FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_OPEN_NO_RECALL,nullptr));
                FILE_BASIC_INFO Basic{};
                if (!File.Valid() || !GetFileInformationByHandleEx(File.Get(),FileBasicInfo,&Basic,sizeof Basic)
                    || Basic.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|0x40000|0x400000)) {
                    G.openUs_ += Open.nsecsElapsed()/1000;
                    ++G.unavailable_;
                    continue;
                }
                OpenTimes.append(Open.nsecsElapsed()/1000);
                G.openUs_ += OpenTimes.last();
                if (!Host) {
                    auto Start = plugins::PluginProcess::Start(Options->executable_,Options->manifestPath_,Options->approval_,Limits);
                    if (!Start.HasValue()) return 4;
                    Host = std::move(Start.Value());
                    Process.Reset(OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ,FALSE,Host->Snapshot().processId_));
                    if (!Host->DataCall(plugins::WireKind::MetadataQuery,{{"op","tag.hello"},{"protocol",meta::Protocol},{"measure",true}}).HasValue()) return 5;
                }
                QElapsedTimer Item;
                Item.start();
                const auto Before = G.io_.bytes_;
                ++G.io_.count_;
                plugins::TagInput Input{reinterpret_cast<uintptr_t>(File.Get()),Format};
                QSet<QString> Present;
                storage::OperationContext Context;
                Context.deadline_ = std::min(Deadline,std::chrono::steady_clock::now()+std::chrono::seconds(6));
                for (;;) {
                    ++Calls;
                    const auto Call = Host->TagBatch({Input},Context);
                    Peak = qMax(Peak,peak(Process.Get()));
                    if (!Call.HasValue()) { ++Deaths; ++G.failed_; Host.reset(); break; }
                    const auto R = Call.Value().value("items").toArray().at(0).toObject();
                    const auto M = R["metrics"].toObject();
                    if (M.isEmpty() && R["state"]=="ok") return 8;
                    G.io_.bytes_ += M["bytes"].toInteger();
                    G.io_.seeks_ += M["reads"].toInt();
                    const bool Failure = R["state"]!="ok";
                    QString Problem;
                    for (auto P=M.begin(); P!=M.end(); ++P) {
                        if (!P.value().isArray()) continue;
                        const auto A = P.value().toArray();
                        auto& Total = Providers[P.key()];
                        ++Total.count_;
                        Total.bytes_ += A.at(0).toInteger();
                        Total.logical_ += A.at(1).toInteger();
                        G.io_.logical_ += A.at(1).toInteger();
                        Total.seeks_ += A.size()>5 ? A.at(5).toInteger() : A.at(1).toInteger();
                        if (Failure) {
                            auto& Failed = G.failures_[P.key()];
                            ++Failed.count_;
                            Failed.bytes_ += A.at(0).toInteger();
                            Failed.seeks_ += A.at(1).toInteger();
                            Failed.us_ += A.at(2).toInteger();
                            if (A.size()>6 && !A.at(6).toString().isEmpty())
                                Problem = P.key()+"."+A.at(6).toString();
                        }
                        Total.us_ += A.at(2).toInteger();
                        Total.resident_ = qMax(Total.resident_,A.at(3).toInteger());
                        Peak = qMax(Peak,A.at(4).toInteger());
                    }
                    if (Failure) {
                        if (Problem.isEmpty()) Problem = M.contains("signature") && !M.contains("audioTagLib") && !M.contains("videoMediaInfo")
                            && R["state"]=="unsupported" ? "signature" : "parser";
                        ++G.causes_[R["error"].toString()+"."+Problem];
                    }
                    if (R["state"]=="unsupported") { ++G.unsupported_; break; }
                    if (R["error"]==meta::error::Limit) { ++G.limited_; break; }
                    if (R["truncated"].toBool()) { ++G.truncated_; break; }
                    if (R["state"]!="ok") { ++G.failed_; break; }
                    // Only count fixed schema keys. Raw names and values may
                    // both be identifying and must never enter the aggregates.
                    const auto Fields = R["fields"].toObject();
                    const auto Actual = Fields["tag.raw.hc.Format"].toArray();
                    if (!Actual.isEmpty()) {
                        const auto Id = Actual.first()["value"].toString();
                        if (Formats.contains(Id)) ++G.detected_[Id];
                    }
                    for (const auto* Key : {"tag.video.width","tag.video.height","tag.video.duration","tag.video.codec",
                        "tag.video.audioTracks","tag.video.subtitles","tag.title","tag.comment","tag.photo.width","tag.photo.height"})
                        if (Fields.contains(Key)) Present.insert(Key);
                    const auto Next = R["next"].toInt(-1);
                    if (Next==-1) {
                        ++G.ok_;
                        for (const auto& Key : Present) ++G.present_[Key];
                        break;
                    }
                    if (Next<=Input.cursor_ || Next>=meta::limits::Fields) { ++G.failed_; break; }
                    Input.cursor_ = Next;
                }
                ReadTimes.append(Item.nsecsElapsed()/1000);
                G.io_.us_ += ReadTimes.last();
                G.maxBytes_ = qMax(G.maxBytes_,G.io_.bytes_-Before);
                if (G.io_.bytes_-Before>meta::limits::IndexReadBytes) ++G.overBudget_;
            }
        }
        QJsonObject Rows, Engines;
        for (auto It=Groups.cbegin(); It!=Groups.cend(); ++It) {
            const auto& G = It.value();
            QJsonObject Causes, Failed, Present, Detected;
            for (auto K=G.detected_.cbegin(); K!=G.detected_.cend(); ++K) Detected[K.key()] = K.value();
            for (auto K=G.present_.cbegin(); K!=G.present_.cend(); ++K) Present[K.key()] = K.value();
            for (auto C=G.causes_.cbegin(); C!=G.causes_.cend(); ++C) Causes[C.key()] = C.value();
            for (auto P=G.failures_.cbegin(); P!=G.failures_.cend(); ++P) Failed[P.key()] = P->Json();
            Rows[It.key()] = QJsonArray{G.population_,G.size_,G.eligible_,G.ok_,G.failed_,G.limited_,G.unavailable_,G.io_.Json(),G.openUs_,G.maxBytes_,G.overBudget_,G.truncated_,G.unsupported_,G.io_.logical_,Causes,Failed,Present,Detected};
        }
        for (auto It=Providers.cbegin(); It!=Providers.cend(); ++It) {
            auto Row = It->Json();
            Row.append(It->resident_);
            Row.append(It->logical_);
            Engines[It.key()] = Row;
        }
        const auto Percentiles = [](QList<qint64>& Values) {
            if (Values.isEmpty()) return QJsonArray{};
            std::sort(Values.begin(),Values.end());
            return QJsonArray{Values[(Values.size()-1)/2],Values[(95*Values.size()-1)/100]};
        };
        const auto Result = QJsonDocument(QJsonObject{{"openUs",Percentiles(OpenTimes)},{"readUs",Percentiles(ReadTimes)},{"unfinishedDirs",qint64(Pending.size())},{"walkMs",Walk},{"readMs",Clock.elapsed()},{"directories",Dirs},
            {"skipped",Skipped},{"links",Links},{"groups",Rows},{"providers",Engines},{"ipc",Calls},
            {"workerPeak",Peak},{"parentPeak",peak(GetCurrentProcess())},{"deaths",Deaths}}).toJson(QJsonDocument::Compact);
        return std::fwrite(Result.constData(),1,Result.size(),stdout)==size_t(Result.size()) ? 0 : 6;
    }
}
