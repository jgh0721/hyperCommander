#include "scriptExecution.hpp"
#include <condition_variable>

namespace hc::script {
struct ScriptExecution::Mailbox final : IScriptHostApi {
    ReaderFactory factory_;
    RuleCall reads_;
    std::stop_source stop_;
    ScriptMode mode_ = ScriptMode::Manual;
    ScriptMode Mode() const override { return mode_; }
    std::mutex mutex_;
    std::condition_variable changed_;
    std::string method_;
    std::optional<ScriptValue> arguments_;
    std::optional<Result<ScriptValue>> reply_, outcome_;
    bool closed_ = false;
    Result<ScriptValue> Call(std::string_view Method, const ScriptValue& Arguments) override {
        std::unique_lock Lock(mutex_);
        if (closed_) return Error{ErrorCategory::Cancelled, "script-session-closed"};
        if (factory_ && RuleMethod(Method,ScriptMode::Manual)) {
            // The factory captures an immutable root and plugin snapshot. Never
            // block the UI mailbox on a metadata read or recursive enumeration.
            Lock.unlock();
            if (!reads_) reads_=factory_(stop_.get_token());
            const auto* Object=std::get_if<ScriptValue::Object>(&Arguments.data_);
            if (!Object || !reads_) return Error{ErrorCategory::InvalidRequest,"script-arguments-object"};
            auto Result=reads_(Method,*Object);
            if (Method!="fs.companions" || Result.HasValue() || Result.Failure().code_!="script-stale-handle") return Result;
            Lock.lock();
            if (closed_) return Error{ErrorCategory::Cancelled,"script-session-closed"};
        }
        method_ = Method; arguments_ = Arguments; reply_.reset();
        changed_.wait(Lock, [this] { return closed_ || reply_.has_value(); });
        if (closed_) return Error{ErrorCategory::Cancelled, "script-session-closed"};
        auto Reply = std::move(*reply_); reply_.reset(); return Reply;
    }
    void Close() override {
        stop_.request_stop();
        { std::lock_guard Lock(mutex_); closed_ = true; arguments_.reset(); }
        changed_.notify_all();
    }
};
ScriptExecution::ScriptExecution(std::shared_ptr<IScriptHostApi> Api, std::string Source, RuntimeLimits Limits)
    : mailbox_(std::make_shared<Mailbox>()), api_(std::move(Api)), runtime_(MakeLuaRuntime()),
      deadline_(std::chrono::steady_clock::now() + Limits.wallTime_) {
    if (!api_ || api_->ApiVersion() != 1) {
        mailbox_->outcome_ = Error{ErrorCategory::InvalidRequest, "api-version"};
        closed_ = true; if (api_) api_->Close(); return;
    }
    mailbox_->mode_ = api_->Mode();
    mailbox_->factory_ = api_->Readers();
    worker_ = std::jthread([this, Source = std::move(Source), Limits] {
        Result<ScriptValue> Outcome = Error{ErrorCategory::Internal, "runtime-worker"};
        try {
            auto Loaded = runtime_->Load(mailbox_, Limits);
            { std::lock_guard Lock(mailbox_->mutex_); if (mailbox_->closed_) runtime_->RequestInterrupt(); }
            Outcome = Loaded.HasValue() ? runtime_->Evaluate(Source) : Result<ScriptValue>(Loaded.Failure());
        } catch (...) { Outcome = Error{ErrorCategory::Internal, "runtime-worker"}; }
        runtime_->Unload();
        std::lock_guard Lock(mailbox_->mutex_); mailbox_->outcome_ = std::move(Outcome);
    });
}
ScriptExecution::~ScriptExecution() {
    Cancel();
    if (worker_.joinable()) worker_.join();
}
bool ScriptExecution::IsRunning() const { std::lock_guard Lock(mailbox_->mutex_); return !mailbox_->outcome_; }
std::optional<Result<ScriptValue>> ScriptExecution::Outcome() const { std::lock_guard Lock(mailbox_->mutex_); return mailbox_->outcome_; }
void ScriptExecution::Cancel() {
    runtime_->RequestInterrupt(); mailbox_->Close();
    if (!closed_) { closed_ = true; if (api_) api_->Close(); }
}
void ScriptExecution::Tick() {
    if (!IsRunning()) { if (!closed_) { closed_ = true; if (api_) api_->Close(); } return; }
    if (closed_) return;
    if (std::chrono::steady_clock::now() >= deadline_) { Cancel(); return; }
    std::optional<ScriptValue> Arguments; std::string Method;
    {
        std::lock_guard Lock(mailbox_->mutex_);
        if (!mailbox_->arguments_) return;
        Arguments = std::move(mailbox_->arguments_); mailbox_->arguments_.reset(); Method = mailbox_->method_;
    }
    Result<ScriptValue> Reply = Error{ErrorCategory::Cancelled, "script-host-unavailable"};
    try { if (api_) Reply = api_->Call(Method, *Arguments); }
    catch (...) { Reply = Error{ErrorCategory::Internal, "script-host-exception"}; }
    {
        std::lock_guard Lock(mailbox_->mutex_);
        if (!mailbox_->closed_) mailbox_->reply_ = std::move(Reply);
    }
    mailbox_->changed_.notify_all();
}
}
