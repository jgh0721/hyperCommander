#include "sessionClient.hpp"
#include "archiveCodec.hpp"
#include <QJsonDocument>
#include <QFileInfo>
#include <QScopeGuard>

namespace hc::plugins
{
    using namespace storage;
    Result<WireFrame> CallSession(HANDLE Pipe, HANDLE Process, const QString& Epoch, std::uint64_t Sequence,
        WireKind Kind, QJsonObject Request, QByteArray Binary, OperationContext Context,
        std::uint32_t ResponseMs, std::uint32_t NoProgressMs, std::uint32_t CancelMs, std::function<void(bool)> Waiting, const std::string& WfxPlugin)
    {
        const auto Io = [&] { OperationContext Value; Value.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(ResponseMs); return Value; };
        const auto Send = [&](WireKind Type, const QByteArray& Data) { return WriteFrame(Pipe, Process, Type, Sequence, Data, Io(), {2, 0}); };
        if (const auto Stop = Context.Check({"plugin-host"})) return *Stop;
        const bool CanPause = Context.pauseRequested_ && CanPauseCommand(Kind, Request.value("indices").isArray() && Request.value("output").isString());
        const bool Download = !WfxPlugin.empty() && Kind == WireKind::StorageGet;
        const bool Transfer = Download || (!WfxPlugin.empty() && Kind == WireKind::StorageMutate && (Request.value("action") == "put" || Request.value("action") == "copy"));
        const auto Local = Request.value("local").toString();
        const auto Total = Download ? Request.value("info").toObject().value("size").toString().toULongLong()
            : Transfer && !Local.isEmpty() ? quint64(QFileInfo(Local).size()) : 0;
        quint64 Received = 0, Reported = 0;
        bool Silent = false;
        bool ClockPaused = false;
        auto ResumeClock = qScopeGuard([&] { if (ClockPaused) Context.progressClock_->Resume(); });
        bool Paused = false;
        try { Paused = CanPause && Context.pauseRequested_(); } catch (...) { return HostError("session-pause-query"); }
        if (Paused) Request["initialPause"] = true;
        const auto Payload = EncodeSessionPayload({{"session", Epoch}, {"kind", int(Kind)}, {"request", Request}, {"context", EncodeContextV2(Context)}}, Binary);
        auto Sent = Send(WireKind::SessionInvoke, Payload); if (!Sent.HasValue()) return Sent.Failure();
        auto LastProgress = std::chrono::steady_clock::now(); auto CancelAt = LastProgress;
        auto NextSample = LastProgress;
        std::uint64_t Completed = 0;
        std::optional<Error> Cancel;
        std::optional<Error> PromptFailure;
        std::optional<Task<ProviderInteractionReply>> Pending;
        QString PromptId;
        for (;;)
        {
            const auto Now = std::chrono::steady_clock::now();
            if (!Cancel)
            {
                if (Transfer && Context.progressClock_) Context.progressClock_->Advance();
                Cancel = Context.Check({"plugin-host"});
                bool RequestedPause = false;
                try { RequestedPause = CanPause && Context.pauseRequested_(); } catch (...) { return HostError("session-pause-query"); }
                if (!Cancel && RequestedPause != Paused) {
                    Sent = Send(WireKind::SessionPause, QByteArray(1, RequestedPause ? '\1' : '\0')); if (!Sent.HasValue()) return Sent.Failure();
                    Paused = RequestedPause; LastProgress = Now;
                }
                // Explicit deadlines and host liveness remain bounded during a
                // user pause; only the work-progress watchdog is suspended.
                if (Paused || Pending) LastProgress = Now;
                if (Download && !Cancel && Now >= NextSample) {
                    NextSample = Now + std::chrono::milliseconds(250);
                    const auto Size = quint64(std::max<qint64>(0, QFileInfo(Local).size()));
                    if (Size > Received) {
                        Received = Size; LastProgress = Now; Silent = false;
                        if (Size > Reported && Context.reportProgress_) {
                            OperationContext::Progress Report; Report.bytesDone_ = Size; Report.bytesTotal_ = Total;
                            try { Context.reportProgress_(Report); Reported = Size; } catch (...) { return HostError("session-progress-callback"); }
                        }
                    }
                }
                if (!Cancel && !Pending && NoProgressMs && Now - LastProgress > std::chrono::milliseconds(NoProgressMs)) {
                    if (!Transfer) Cancel = HostError("session-no-progress");
                    else if (!Silent && Context.reportProgress_) {
                        Silent = true;
                        OperationContext::Progress Report; Report.currentItem_ = "wfx-no-progress";
                        Report.bytesDone_ = std::max(Received, Reported); Report.bytesTotal_ = Total;
                        try { Context.reportProgress_(Report); } catch (...) { return HostError("session-progress-callback"); }
                    }
                }
                if (Cancel) { CancelAt = Now; Sent = Send(WireKind::SessionCancel, {}); if (!Sent.HasValue()) return Sent.Failure(); }
            }
            if (Cancel && Now - CancelAt > std::chrono::milliseconds(CancelMs)) return *Cancel;
            if (Pending && !Cancel && Pending->wait_for(std::chrono::milliseconds(0)) == std::future_status::ready)
            {
                Result<ProviderInteractionReply> Answer = HostError("interaction-callback-failed");
                try { Answer = Pending->get(); } catch (...) {}
                Pending.reset(); LastProgress = std::chrono::steady_clock::now(); Waiting(false);
                if (ClockPaused) { Context.progressClock_->Resume(); ClockPaused = false; }
                if (!Answer.HasValue()) PromptFailure = Answer.Failure();
                const bool Accepted = Answer.HasValue() && Answer.Value().accepted_ && !Cancel;
                const bool Status = !WfxPlugin.empty() && Answer.HasValue() && !Accepted &&
                    (Answer.Value().value_.Value() == "2" || Answer.Value().value_.Value() == "3" ||
                     Answer.Value().value_.Value() == "4" || Answer.Value().value_.Value() == "6");
                auto Secret = Accepted || Status ? QString::fromStdString(Answer.Value().value_.Value()) : QString{};
                if (Secret.size() > 4096 || Secret.contains(QChar::Null)) { Secret.fill(QChar::Null); return HostError("interaction-value-size"); }
                auto Bytes = QJsonDocument(QJsonObject{{"id", PromptId}, {"accepted", Accepted}, {"value", Secret}}).toJson(QJsonDocument::Compact); Secret.fill(QChar::Null);
                Sent = Send(WireKind::InteractionReply, Bytes); Bytes.fill(0); if (!Sent.HasValue()) return Sent.Failure(); PromptId.clear();
            }
            auto Frame = ReadFrame(Pipe, Process, Io()); if (!Frame.HasValue()) return Frame.Failure();
            if (Frame.Value().header_.version_ != ProtocolVersion{2, 0} || Frame.Value().header_.sequence_ != Sequence) return HostError("session-response-envelope");
            const auto Type = Frame.Value().header_.kind_;
            if (Type == WireKind::Response || Type == WireKind::Failure || Type == WireKind::StreamData)
            {
                // A completed mutation wins a late cancel: never claim that an
                // acknowledged write did not happen. Graceful cancellation is
                // reported by the handler, not fabricated from the stop token.
                if (Type == WireKind::Failure && PromptFailure) {
                    const auto& Failure = *PromptFailure;
                    Frame.Value().payload_ = QJsonDocument(QJsonObject{{"code", QString::fromStdString(Failure.code_)}, {"category", int(Failure.category_)},
                        {"provider", QString::fromStdString(Failure.provider_.value_)}, {"retryable", Failure.retryable_}, {"userAction", QString::fromStdString(Failure.userAction_)}}).toJson(QJsonDocument::Compact);
                }
                return std::move(Frame.Value());
            }
            QJsonParseError Parse; const auto Doc = QJsonDocument::fromJson(Frame.Value().payload_, &Parse);
            if (Parse.error != QJsonParseError::NoError || !Doc.isObject()) return HostError("session-event-json");
            const auto Object = Doc.object();
            if (Type == WireKind::SessionProgress)
            {
                auto Value = WireUnsigned(Object["completed"]);
                if (Object.size() != (Object.contains("detail") ? 3 : 2) || !Value.HasValue() || !Object["waiting"].isBool() || Value.Value() < Completed) return HostError("session-progress-envelope");
                if (Transfer && Value.Value() > Completed) { LastProgress = Now; Silent = false; }
                if (Object.contains("detail")) {
                    if (!Object["detail"].isObject()) return HostError("session-progress-detail");
                    const auto Detail = Object["detail"].toObject();
                    auto Bytes = WireUnsigned(Detail["bytes"]), Items = WireUnsigned(Detail["items"]), Count = WireUnsigned(Detail["count"]);
                    if (Detail.size() != (Detail.contains("total") ? 6 : 5) || !Detail["verifying"].isBool() || !Bytes.HasValue() || !Items.HasValue() || !Count.HasValue()
                        || Items.Value() > Count.Value() || !Detail["current"].isString() || Detail["current"].toString().size() > 32768
                        || Detail["current"].toString().contains(QChar::Null)) return HostError("session-progress-detail");
                    OperationContext::Progress Report; Report.bytesDone_ = Bytes.Value(); Report.itemsDone_ = Items.Value(); Report.itemsTotal_ = Count.Value();
                    Report.currentItem_ = Detail["current"].toString().toStdString();
                    Report.verifying_ = Detail["verifying"].toBool();
                    if (Detail.contains("total")) { auto Total = WireUnsigned(Detail["total"]); if (!Total.HasValue()) return HostError("session-progress-detail"); Report.bytesTotal_ = Total.Value(); }
                    if (Transfer && Report.bytesTotal_ == 100u) {
                        Report.bytesDone_ = quint64(double(Total) * (std::min<std::uint64_t>(Report.bytesDone_, 100) / 100.0));
                        Report.bytesTotal_ = Total;
                        if (Report.bytesDone_ < Reported && Download) Report.bytesDone_ = Reported;
                        Reported = Report.bytesDone_;
                    }
                    if (Context.reportProgress_ && !Silent) { try { Context.reportProgress_(Report); } catch (...) { return HostError("session-progress-callback"); } }
                }
                if (Value.Value() > Completed) {
                    Completed = Value.Value(); LastProgress = Now;
                    if (Context.progress_) { try { Context.progress_(Completed); } catch (...) { return HostError("session-progress-callback"); } }
                }
                if (Pending) LastProgress = Now;
                continue;
            }
            const int Number = Object["kind"].toInt(-1);
            const bool Wfx = Number == int(ProviderInteractionKind::WfxRequest) || Number == int(ProviderInteractionKind::WfxCrypt);
            if (Wfx == WfxPlugin.empty()) return HostError("session-interaction-format");
            if (Type != WireKind::InteractionRequest || Pending || !PromptId.isEmpty() || Object.size() != (Wfx ? 9 : 4)
                || !Object["id"].isString() || Object["id"].toString().isEmpty() || Object["id"].toString().size() > 32
                || !Object["subject"].isString() || Object["subject"].toString().size() > 32768
                || Number < 0 || (!Wfx && Number > int(ProviderInteractionKind::Conflict)) || Object["subject"].toString().contains(QChar::Null)
                || Object["id"].toString().contains(QChar::Null)
                || Object["attempt"].toInt() < 1 || Object["attempt"].toInt() > 104) return HostError("session-interaction-envelope");
            PromptId = Object["id"].toString();
            Waiting(true);
            if (Context.progressClock_) { Context.progressClock_->Pause(); ClockPaused = true; }
            ProviderInteractionRequest Query{ProviderInteractionKind(Object["kind"].toInt()), PromptId.toStdString(), Object["subject"].toString().toStdString(), unsigned(Object["attempt"].toInt())};
            try
            {
                if (Wfx) {
                    const bool Crypt = Query.kind_ == ProviderInteractionKind::WfxCrypt;
                    const auto Capacity = Object["capacity"].toInt(-1);
                    Query.type_ = Object["type"].toInt(-1);
                    if (Query.type_ < int(Crypt) || Query.type_ > (Crypt ? 6 : 10)
                        || Capacity < 0 || Capacity > 4096 || (Crypt && Query.subject_.empty()))
                        return HostError("session-wfx-envelope");
                    for (auto Key : {"title", "text", "initial"})
                        if (!Object[Key].isString() || Object[Key].toString().size() > 4096 || Object[Key].toString().contains(QChar::Null))
                            return HostError("session-wfx-string");
                    if ((!Crypt && Query.type_ < 8 && Object["initial"].toString().size() > Capacity)
                        || (!Crypt && Query.type_ >= 8 && (Capacity || !Object["initial"].toString().isEmpty()))
                        || (Crypt && (Query.subject_.size() > 16384 || !Object["title"].toString().isEmpty()
                            || !Object["text"].toString().isEmpty()
                            || ((Query.type_ == 2 || Query.type_ == 3 || Query.type_ == 6) && !Object["initial"].toString().isEmpty()))))
                        return HostError("session-wfx-fields");
                    Query.plugin_ = WfxPlugin;
                    Query.capacity_ = unsigned(Capacity);
                    Query.title_ = Object["title"].toString().toStdString();
                    Query.text_ = Object["text"].toString().toStdString();
                    Query.initial_ = Object["initial"].toString().toStdString();
                }
                if (Wfx && Context.workload_.IsAutomatic() && Query.kind_ == ProviderInteractionKind::WfxRequest)
                    Pending.emplace(Ready<ProviderInteractionReply>(Error{ErrorCategory::AccessDenied, "wfx-interaction-required"}));
                else if (Context.interactionStart_) Pending.emplace(Context.interactionStart_(Query, Context));
                else if (Context.interactionPrompt_) Pending.emplace(Ready<ProviderInteractionReply>(Context.interactionPrompt_(Query, Context)));
                else if (Query.kind_ == ProviderInteractionKind::Password && Context.passwordPrompt_)
                {
                    auto Answer = Context.passwordPrompt_(Query.subject_, Query.attempt_, Context);
                    Pending.emplace(Answer.HasValue() ? Ready<ProviderInteractionReply>(ProviderInteractionReply{true, std::move(Answer.Value())}) : Ready<ProviderInteractionReply>(Answer.Failure()));
                }
                else Pending.emplace(Ready<ProviderInteractionReply>(Error{ErrorCategory::AccessDenied, Query.kind_ == ProviderInteractionKind::Password ? "archive-password-required" : "interaction-required"}));
            }
            catch (...) { Pending.emplace(Ready<ProviderInteractionReply>(HostError("interaction-callback-failed"))); }
            if (!Pending->valid()) return HostError("interaction-future-invalid");
        }
    }
}
