#pragma once

/// 모듈
#include "../peer.hpp"
/// 공통 라이브러리
#include "commonLibs/index/indexProtocol.hpp"
#include "commonLibs/remote/ipc/pipe.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QScopeGuard>
#include <QUuid>
#include <list>
#include <thread>

namespace hc::remote::peer
{
class IndexListener
{
public:
    IndexListener(Scope Local, QString Pc, QString Instance, std::shared_ptr<Link> Owner)
        : scope_(std::move(Local)), pc_(std::move(Pc)), owner_(std::move(Owner))
    {
        scope_.name_ += ".index." + pc_ + "." + Instance;
        auto First = Listen(scope_, true);
        if (!First) return;
        name_ = scope_.Pipe().mid(9);
        loop_ = std::jthread([this, Listener = std::move(First)](std::stop_token Stop) mutable {
            struct Worker {
                std::shared_ptr<std::atomic_bool> done_;
                std::jthread thread_;
            };
            std::list<Worker> Workers;
            while (Listener && !Stop.stop_requested()) {
                auto P = Accept(Listener, scope_, QDeadlineTimer(1000), Stop);
                Workers.remove_if([](const Worker& W) { return W.done_->load(); });
                if (!P || Workers.size() >= 16 || (P->role_ != "search" && P->role_ != "hc")) continue;
                auto Done = std::make_shared<std::atomic_bool>(false);
                Workers.push_back({Done, std::jthread([this, Client = std::move(P), Done](std::stop_token End) {
                    serve(*Client, End);
                    *Done = true;
                })});
            }
            for (auto& W : Workers) W.thread_.request_stop();
        });
    }
    QString Name() const { return name_; }
private:
    Scope scope_;
    QString pc_, name_;
    std::shared_ptr<Link> owner_;
    std::jthread loop_;

    std::shared_ptr<Work> post(const QByteArray& Token, index::Message Type, quint32 Id, const QByteArray& Body)
    {
        const auto Op = Type == index::Message::Snippet ? "index.snippet"
            : Type == index::Message::PropsQuery || Type == index::Message::PropsPage ? "index.tags" : "index.query";
        auto W = std::make_shared<Work>();
        W->number_ = Id;
        W->request_ = {Op, pc_, 0, 30000, {{1, Token}, {2, int(Type)}, {3, qint64(Id)}, {4, Body}}};
        W->deadline_ = QDeadlineTimer(30000);
        W->wake_ = [Weak = std::weak_ptr<Work>(W)] { if (auto Call = Weak.lock()) Call->answered_.wakeAll(); };
        owner_->Post(W);
        return W;
    }

    void serve(Pipe& P, std::stop_token Stop)
    {
        using index::Message;
        const auto Token = QUuid::createUuid().toRfc4122();
        quint32 Cursor = 0;
        auto Release = qScopeGuard([&] {
            if (Cursor && !Stop.stop_requested())
                post(Token, Message::Close, Cursor, QByteArray(reinterpret_cast<char*>(&Cursor), sizeof(Cursor)));
        });
        for (;;) {
            index::FrameHeader Header{};
            if (!P.Transfer(&Header, sizeof Header, false, QDeadlineTimer(300000), Stop)
                || !index::ValidRequest(Header) || Header.length_ > MaxBody - 1024) return;
            QByteArray Body(Header.length_, Qt::Uninitialized);
            if (!P.Transfer(Body.data(), Header.length_, false, QDeadlineTimer(5000), Stop)) return;
            auto W = post(Token, Header.type_, Header.requestId_, Body);
            if (Header.type_ == Message::Query || (Header.type_ == Message::PropsPage && !Cursor))
                Cursor = Header.requestId_;
            auto Cancel = qScopeGuard([&] { W->cancel_.request_stop(); });
            for (;;) {
                DWORD Available{};
                if (Stop.stop_requested() || W->Cancelled() ||
                    !PeekNamedPipe(P.file_.value_, nullptr, 0, nullptr, &Available, nullptr)) return;
                // Native callers cancel by closing their pipe. Also interrupt
                // a pending request when an explicit matching Cancel arrives.
                if (Available >= sizeof(Header) + 4) {
                    char Data[sizeof(Header) + 4];
                    DWORD Got{};
                    if (!PeekNamedPipe(P.file_.value_, Data, sizeof Data, &Got, nullptr, nullptr)) return;
                    if (Got == sizeof Data) {
                        index::FrameHeader Next{};
                        quint32 Target{};
                        memcpy(&Next, Data, sizeof Next);
                        memcpy(&Target, Data + sizeof Next, sizeof Target);
                        if (index::ValidRequest(Next) && Next.type_ == Message::Cancel && Next.length_ == 4 && Target == Header.requestId_) {
                            W->cancel_.request_stop();
                            Header.flags_ = index::Final | index::Cancelled;
                            Body.clear();
                            break;
                        }
                    }
                }
                QMutexLocker Guard(&W->mutex_);
                if (W->replies_.empty()) {
                    W->answered_.wait(&W->mutex_, 25);
                    continue;
                }
                auto Reply = W->replies_.takeFirst();
                const auto Fields = Reply.Fields();
                Header.flags_ = index::Final;
                if (Reply.kind_ != Kind::Response || !Fields.value(1).isByteArray() || Fields.value(2).toBool())
                    Header.flags_ |= index::Error;
                Body = Fields.value(1).toByteArray();
                if (Header.type_ == Message::Close && Header.flags_ == index::Final) Cursor = 0;
                break;
            }
            Header.length_ = quint32(Body.size());
            QByteArray Out(reinterpret_cast<char*>(&Header), sizeof Header);
            Out += Body;
            if (!P.Transfer(Out.data(), DWORD(Out.size()), true, QDeadlineTimer(5000), Stop)) return;
        }
    }
};
}
