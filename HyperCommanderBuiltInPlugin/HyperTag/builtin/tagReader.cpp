#include "stdafx.h"
#include "tagReader.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/meta/metaJson.hpp"
#include "commonLibs/meta/metaStore.hpp"
#include "../core/tagSchema.hpp"
#include "UniqueLibs/meta/tagHostPool.hpp"
/// 외부 라이브러리
#include <QMutex>
#include <chrono>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    namespace {
        using namespace meta;
        bool decode(const QJsonObject& Page, ReadResult& R)
        {
            const auto State = Page["state"].toString();
            R.errorCode_ = Page["error"].toString();
            if (State != "ok") {
                R.fields_.clear();
                R.state_ = State == "pending" || State == "skipped" ? ReadState::Miss :
                    State == "unsupported" ? ReadState::Unsupported : State == "denied" ? ReadState::Denied : ReadState::Error;
                return false;
            }
            if (!Page["fields"].isObject()) return false;
            const auto Fields = Page["fields"].toObject();
            for (auto It=Fields.begin(); It!=Fields.end(); ++It) {
                const auto Id = It.key().toUtf8();
                const auto SchemaField = std::find_if(std::begin(Schema),std::end(Schema),[&](const Field& F) {
                    return F.id_ == std::string_view(Id.constData(),Id.size());
                });
                const auto Values = It.value().toArray();
                if (Values.isEmpty() || R.fields_.contains(It.key()) || R.fields_.size()>=limits::Fields) return false;
                if (SchemaField == std::end(Schema)) {
                    if (!ParseRawId(It.key())) return false;
                } else if (!SchemaField->multiple_ && Values.size()!=1) return false;
                for (const auto& V : Values) {
                    const auto Parsed = ParseValue(V.toObject());
                    if (!Parsed || (SchemaField != std::end(Schema) && int(Parsed->value_.index())!=int(SchemaField->type_))) return false;
                    if (const auto* Text = std::get_if<QString>(&Parsed->value_); Text && Text->toUtf8().size()>limits::PreviewBytes) return false;
                    R.fields_[It.key()].append(*Parsed);
                }
            }
            R.truncated_ |= Page["truncated"].toBool();
            return true;
        }
    }

    ReadBatch ReadHandles(const Options& Package, const QList<ReadItem>& Items, storage::OperationContext Context,
        const QString& Database, const std::function<void(quint32)>& Started)
    {
        static TagHostPool Pool;
        TagHostPool::Lane Worker;
        return Pool.Read(Worker,Package,Items,Context,Database,Started,false);
    }
}

namespace hc::meta
{
    using namespace hc::tag;
    ReadBatch TagHostPool::Read(Lane& Worker, const Options& Package, const QList<ReadItem>& Items,
        storage::OperationContext Context, const QString& Database, const std::function<void(quint32)>& Started, bool Checked)
    {
        ReadBatch Batch;
        QList<int> Work;
        const auto Engine = QString::fromStdString(Package.approval_.reviewed_.sha256_);
        SqliteMetaStore Store(Database,Engine,options_);
        for (int I=0; I<Items.size(); ++I) {
            const auto& Key = Items[I].key_;
            Batch.results_.append(ReadResult{ReadState::Error,Key,0,{},error::Crash});
            if (Items.size()>limits::Files || !Key.IsValid()) { Batch.results_.last().errorCode_ = error::Limit; continue; }
            if (!Allowed(Key)) continue;
            if (!Checked && !Database.isEmpty()) {
                const auto Cached = Store.ReadBatch({Key}).first();
                if (Cached.state_==ReadState::Error && Cached.errorCode_==error::Crash) continue;
            }
            Work.append(I);
        }
        const auto Run = [&](auto&& Self, QList<int> Remaining) -> void {
            if (Remaining.isEmpty() || Context.Check({"tag"}) || !Allowed(Items[Remaining.first()].key_)) return;
            auto& Host = Worker.host_;
            if (!Host) {
                plugins::HostLimits Limits;
                Limits.memoryBytes_ = limits::HostBytes;
                Limits.cancelGraceMs_ = limits::CancelMs;
                auto Process = plugins::PluginProcess::Start(Package.executable_,Package.manifestPath_,Package.approval_,Limits,Context);
                if (!Process.HasValue()) {
                    if (!Context.Check({"tag"})) RecordDeath();
                    for (auto I : Remaining) Batch.results_[I].errorCode_ = QString::fromStdString(Process.Failure().code_);
                    return;
                }
                Host = std::move(Process.Value());
                Worker.calls_ = Worker.initialized_ = Worker.released_ = 0;
                if (Started) Started(Host->Snapshot().processId_);
                const auto Hello = Host->DataCall(plugins::WireKind::MetadataQuery,{{"op","tag.hello"},{"protocol",Protocol}},Context);
                if (!Hello.HasValue() || Hello.Value()["protocol"].toInt()!=Protocol) {
                    if (!Context.Check({"tag"})) RecordDeath();
                    for (auto I : Remaining) Batch.results_[I].errorCode_ = Hello.HasValue() ?
                        QString(error::Version) : QString::fromStdString(Hello.Failure().code_);
                    Host.reset();
                    return;
                }
            }
            QList<plugins::TagInput> Inputs;
            for (const auto I : Remaining) Inputs.append(Items[I].input_);
            auto Call = Context;
            quint64 Last = 0;
            Call.progress_ = [&](quint64 N) { Last = N; if (Context.progress_) Context.progress_(N); };
            while (!Remaining.isEmpty() && !Context.Check({"tag"})) {
                Last = 0;
                ++Batch.ipc_;
                const auto Page = Host->TagBatch(Inputs,Call);
                if (!Page.HasValue()) {
                    Host.reset();
                    if (Context.Check({"tag"})) return;
                    RecordDeath();
                    if ((Last&1) && Last/2 < quint64(Remaining.size())) {
                        const auto Bad = Remaining.takeAt(Last/2);
                        auto& R = Batch.results_[Bad];
                        R = {ReadState::Error,Items[Bad].key_,0,{},error::Crash};
                        if (!Allowed(R.key_,true) && !Database.isEmpty()) Store.Put(R);
                    } else if (Remaining.size()==1) {
                        auto& R = Batch.results_[Remaining.first()];
                        if (!Allowed(R.key_,true) && !Database.isEmpty()) Store.Put(R);
                        return;
                    }
                    // Retry only the other inputs. Never replay a parser that died in this call.
                    for (const auto I : Remaining) Batch.results_[I].fields_.clear();
                    const auto Mid = (Remaining.size()+1)/2;
                    Self(Self,Remaining.first(Mid));
                    Self(Self,Remaining.sliced(Mid));
                    return;
                }
                const auto& Json = Page.Value();
                Batch.calls_ += Json["calls"].toInt() - Worker.calls_;
                Worker.calls_ = Json["calls"].toInt();
                Batch.initialized_ += Json["comInit"].toInt() - Worker.initialized_;
                Worker.initialized_ = Json["comInit"].toInt();
                Batch.released_ += Json["comRelease"].toInt() - Worker.released_;
                Worker.released_ = Json["comRelease"].toInt();
                const auto Results = Json["items"].toArray();
                if (Results.isEmpty() || Results.size()>Remaining.size()) return;
                int At = 0; // Pages still needing fields are retained at the front.
                for (const auto& Entry : Results) {
                    const auto Object = Entry.toObject();
                    auto& R = Batch.results_[Remaining[At]];
                    const auto Next = Object["next"].toInt(-2);
                    if (decode(Object,R)) {
                        if (Next > Inputs[At].cursor_ && Next < limits::Fields) {
                            Inputs[At++].cursor_ = Next;
                            continue;
                        }
                        if (Next == -1) R.state_ = ReadState::Hit;
                        else R.errorCode_ = error::Invalid;
                    }
                    if (R.state_!=ReadState::Hit) {
                        R.fields_.clear();
                        if (R.errorCode_.isEmpty()) R.errorCode_ = error::Invalid;
                    }
                    Remaining.removeAt(At);
                    Inputs.removeAt(At);
                }
            }
        };
        Run(Run,Work);
        if (Context.stopToken_.stop_requested()) for (auto& R : Batch.results_)
            if (R.state_!=ReadState::Hit) R = {ReadState::Miss,R.key_,0,{},error::Cancelled};
        return Batch;
    }
}
