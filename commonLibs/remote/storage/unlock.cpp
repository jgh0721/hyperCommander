#include "stdafx.h"
#include "unlock.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QScopeGuard>
#include <QThread>
#include <QUuid>
#include <map>
#include <mutex>

namespace hc::remote
{
    using namespace storage;
    namespace
    {
        using Clock = std::chrono::steady_clock;
        struct Door
        {
            std::timed_mutex mutex_;
            Clock::time_point opened_{}, refused_{};
        };
        std::shared_ptr<Door> door(const QString &Archive)
        {
            static std::mutex Lock;
            static std::map<QString, std::shared_ptr<Door>> Doors;
            std::lock_guard Guard(Lock);
            if (Doors.size() >= 256) std::erase_if(Doors, [](const auto &Item) { return Item.second.use_count() == 1; });
            auto &Found = Doors[Archive.toCaseFolded()];
            if (!Found) Found = std::make_shared<Door>();
            return Found;
        }
        // 작업은 작업 창에서, 나머지는 비밀번호 창에서 묻는다. 플러그인 호스트가 묻는 순서와 같다.
        Result<Password> ask(const Endpoint &Server, const std::string &Archive, unsigned Attempt, OperationContext Context)
        {
            Context.passwordLeaves_ = true;
            const auto Accept = [&](Result<ProviderInteractionReply> Reply) -> Result<Password> {
                if (!Reply.HasValue()) return Reply.Failure();
                if (!Reply.Value().accepted_) return Server.Fail("archive-password-cancelled", ErrorCategory::Cancelled);
                return std::move(Reply.Value().value_);
            };
            ProviderInteractionRequest Query{ProviderInteractionKind::Password,
                QUuid::createUuid().toString(QUuid::Id128).toStdString(), Archive, Attempt};
            Query.leaves_ = true;
            if (Context.interactionStart_)
            {
                auto Pending = Context.interactionStart_(Query, Context);
                while (Pending.wait_for(std::chrono::milliseconds(25)) != std::future_status::ready)
                    if (auto Stop = Context.Check(Server.Id())) return *Stop;
                return Accept(Pending.get());
            }
            if (Context.interactionPrompt_) return Accept(Context.interactionPrompt_(Query, Context));
            const auto &Prompt = Context.passwordPrompt_ ? Context.passwordPrompt_ : Server.password_;
            if (!Prompt) return Server.Fail("archive-password-required", ErrorCategory::AccessDenied);
            return Prompt(Archive, Attempt, Context);
        }
    } // namespace

    QString LockedArchive(const QString &Uri, bool Top)
    {
        auto At = Parse(Uri);
        if (!At || !Uri.startsWith("hc://")) return {};
        if (At->kind_ != LocatorKind::Archive) return Top ? Uri : QString();
        if (Top || At->nesting_.size() != 1) return {};
        At->nesting_.clear();
        At->kind_ = LocatorKind::Plugin;
        return remote::Uri(*At);
    }

    std::optional<storage::Error> Unlock(const Endpoint &Server, const QString &Archive, const OperationContext &Context,
        Clock::time_point Started, const std::function<bool()> &Again)
    {
        const auto Required = Server.Fail("archive-password-required", ErrorCategory::AccessDenied);
        if (Archive.isEmpty() || Context.workload_.IsAutomatic()
            || (!Server.password_ && !Context.passwordPrompt_ && !Context.interactionPrompt_ && !Context.interactionStart_)) return Required;
        if (Context.progressClock_) Context.progressClock_->Pause();
        const auto Resume = qScopeGuard([&] { if (Context.progressClock_) Context.progressClock_->Resume(); });
        const auto Door = door(Archive);
        std::unique_lock Lock(Door->mutex_, std::defer_lock);
        // 창은 화면 스레드에 뜬다. 화면 스레드가 다른 창의 답을 기다리면 둘 다 멈춘다.
        const auto *Program = QCoreApplication::instance();
        const bool Screen = Program && QThread::currentThread() == Program->thread();
        while (!Lock.try_lock_for(std::chrono::milliseconds(50)))
        {
            if (Screen) return Required;
            if (auto Stop = Context.Check(Server.Id())) return Stop;
        }
        if (Door->refused_ > Started) return Server.Fail("archive-password-cancelled", ErrorCategory::Cancelled);
        if (Door->opened_ > Started && Again()) return {};
        for (unsigned Attempt = 1;; ++Attempt)
        {
            auto Answer = ask(Server, Archive.toStdString(), Attempt, Context);
            if (!Answer.HasValue())
            {
                if (Answer.Failure().category_ == ErrorCategory::Cancelled && !Context.Check(Server.Id())) Door->refused_ = Clock::now();
                return Answer.Failure();
            }
            auto Bytes = QByteArray::fromStdString(Answer.Value().Value());
            const auto Sent = Server.Call("fs.unlock", {{1, Archive}, {2, Bytes}}, Context);
            Bytes.fill('\0');
            if (!Sent.HasValue()) return Sent.Failure();
            if (!Again()) continue;
            Door->opened_ = Clock::now();
            return {};
        }
    }
} // namespace hc::remote
