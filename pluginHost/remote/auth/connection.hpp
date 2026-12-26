#pragma once
#include "../loader/loader.hpp"
#include "../work.hpp"
#include "UniqueLibs/remote/profiles/profiles.hpp"
#include "agent.hpp"
#include "../files.hpp"
#include "commonLibs/remote/client/links.hpp"
#include "../shells.hpp"
#include "store.hpp"
#include <QDateTime>
#include <QElapsedTimer>
#include <QThread>
#include <thread>

namespace hc::remote
{
    // Created, called and released on the session owner thread. Authentication
    // callbacks refer only to the current request. Other clients wait in the queue.
    class Connection
    {
        QList<QJsonObject> chain_;
        Store store_;
        const HcSshApi *api_ = LoadEngine();
        void *engine_ = nullptr;
        Work *work_ = nullptr;
        std::stop_token stop_;
        QString failure_, pin_, address_, banner_;
        Handle wake_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        std::shared_ptr<Secret> pending_;
        Remember mode_ = Remember::Ask;
        bool firstPrompt_ = true;
        static QString notice(HcSshBytes B)
        {
            auto Text = QString::fromUtf8(B.data, std::min<uint32_t>(B.size, 4096));
            return Text.remove(QRegularExpression("[\\p{Cc}\\p{Cf}]"));
        }
        static Remember policy(QJsonObject I, QString Purpose)
        {
            auto P = I["remember"].toObject()[Purpose].toString();
            return P == "windows" ? Remember::Windows : P == "session" ? Remember::Session : Remember::Ask;
        }
        std::shared_ptr<Secret> input(int Index, QString Purpose, QByteArray Binding, QCborMap Extra)
        {
            mode_ = policy(chain_[Index], Purpose);
            auto Value = std::make_shared<Secret>();
            if (!failures_ && memory_.contains(Binding))
                return memory_[Binding];
            if (!failures_ && mode_ == Remember::Windows)
                store_.SecretFile(Binding, *Value, false);
            if (Value->bytes_.isEmpty() && !ask(Index,
                                                Purpose == "passphrase" ? "auth.passphrase"
                                                : failures_             ? "auth.rejected"
                                                                        : "auth.required",
                                                Extra, *Value, mode_))
                return {};
            return Value;
        }
        QMap<QString, QString> once_;
        QMap<QByteArray, std::shared_ptr<Secret>> memory_;
        QElapsedTimer activity_;
        qint64 sequence_ = 0;
        int failures_ = 0;
        QDeadlineTimer retryAt_;
        int retryCount_ = 0;
        // 세 번 모두 실패한 시각. 끊긴 작업의 뒷정리 요청이 저마다 처음부터 다시 연결하지 않게 한다.
        QElapsedTimer exhausted_;
        // Since the last reconnect that no request asked for.
        QElapsedTimer reopened_;
        // The socket could not tell whether the link still stands.
        bool doubt_ = false;
        int keepAliveMs() const { return chain_.last()["advanced"].toObject()["keepAliveSec"].toInt(30) * 1000; }
        int probeMs() const { return doubt_ ? 1000 : keepAliveMs(); }
        void disconnected()
        {
            close();
            // A lost link is noticed at once. A server that drops every idle link must not be called each second.
            const int Delay = reopened_.isValid() && reopened_.elapsed() < keepAliveMs() ? keepAliveMs() : 1000;
            retryAt_ = QDeadlineTimer(Delay);
            retryCount_ = 1;
            health_->Set(LinkState::Retrying, 1, Delay);
        }
        static HcSshBytes view(const QByteArray &B) { return {B.constData(), uint32_t(B.size())}; }
        static QByteArray bytes(HcSshBytes B) { return QByteArray(B.data, B.size); }
        bool cancelled() const { return stop_.stop_requested() || (work_ && work_->Cancelled()); }
        HcSshCallbacks callbacks()
        {
            return {sizeof(HcSshCallbacks),
                    this,
                    [](void *P) -> int { return static_cast<Connection *>(P)->cancelled(); },
                    [](void *P, uint32_t I, HcSshBytes T, HcSshBytes K, HcSshBytes Pin) -> int {
                        return static_cast<Connection *>(P)->host(I, bytes(T), bytes(K), QString::fromLatin1(bytes(Pin)));
                    },
                    [](void *P, uint32_t I, void *) -> int { return static_cast<Connection *>(P)->authenticate(I); },
                    [](void *P, uint32_t I, HcSshBytes Text, HcSshBytes Name, HcSshBytes Instruction, int Echo, int Number,
                       int Count, char *Dest, uint32_t Size) -> int {
                        auto &A = *static_cast<Connection *>(P);
                        auto Prompt = notice(Text);
                        QCborMap Extra{{6, Prompt}, {11, int(Echo != 0)},      {12, Number},
                                       {13, Count}, {15, notice(Instruction)}, {16, notice(Name)}};
                        static const QRegularExpression Password(R"((?:\bpassword\b|비밀번호|암호))",
                                                                 QRegularExpression::CaseInsensitiveOption);
                        auto Value = std::make_shared<Secret>();
                        Remember Mode = Remember::Ask;
                        if (std::exchange(A.firstPrompt_, false) && !Echo && Password.match(Prompt).hasMatch())
                        {
                            auto Binding = Store::Binding(A.chain_[I], "password", {});
                            Value = A.pending_ = A.input(I, "password", Binding, Extra);
                        }
                        else if (!A.ask(I, "auth.otp", Extra, *Value, Mode))
                            return false;
                        if (!Value || Value->bytes_.size() > Size)
                            return false;
                        memcpy(Dest, Value->bytes_.constData(), Value->bytes_.size());
                        return true;
                    },
                    wake_.value_,
                    [](void *P) {
                        auto W = static_cast<Connection *>(P)->work_;
                        return W ? W->Remaining() : 15000;
                    },
                    [](void *P, HcSshBytes Address, HcSshBytes Banner) {
                        auto &A = *static_cast<Connection *>(P);
                        A.address_ = notice(Address);
                        A.banner_ = notice(Banner);
                    }};
        }
        bool ask(int Index, QString KindName, QCborMap Extra, Secret &Input, Remember &Mode)
        {
            if (!work_ || cancelled())
                return false;
            auto &W = *work_;
            auto I = chain_[Index];
            auto Number = ++sequence_;
            Extra.insert(1, Number);
            Extra.insert(2, KindName);
            Extra.insert(3, I["id"].toString());
            Extra.insert(4, I["host"].toString());
            Extra.insert(5, failures_ + 1);
            Extra.insert(8, address_);
            Extra.insert(14, 3 - failures_);
            Extra.insert(9, I["port"].toInt());
            Extra.insert(10, int(Mode));
            {
                QMutexLocker Guard(&W.mutex_);
                W.deadline_ = QDeadlineTimer(120000);
                W.prompt_ = Number;
                W.replies_.append(Frame{Kind::Prompt, W.number_, 0, 0, Encode(Extra)});
                W.wake_();
            }
            while (!cancelled())
            {
                {
                    QMutexLocker Guard(&W.mutex_);
                    if (W.answer_.isEmpty())
                        W.answered_.wait(&W.mutex_, W.deadline_);
                    if (!W.answer_.isEmpty())
                    {
                        auto Clean = qScopeGuard([&] {
                            Frame::Wipe(W.answer_);
                            W.prompt_ = 0;
                            W.deadline_ = QDeadlineTimer(W.request_.timeoutMs_);
                        });
                        auto A = ReadAnswer(W.answer_);
                        if (!A || A->id_ != Number || A->choice_ == Choice::Reject)
                            break;
                        if (KindName == "host.unknown")
                        {
                            if (!A->secret_.isEmpty())
                                break;
                            Mode = A->choice_ == Choice::Save ? Remember::Windows : Remember::Session;
                            return true;
                        }
                        if (A->choice_ != Choice::Once || A->secret_.isEmpty() ||
                            (KindName == "auth.otp" && A->remember_ != Remember::Ask))
                            break;
                        Mode = A->remember_;
                        Input.Set(A->secret_);
                        return true;
                    }
                }
            }
            if (W.Remaining())
                W.cancel_.request_stop();
            failure_ = "cancel";
            return false;
        }
        bool host(int Index, QByteArray Type, QByteArray Key, QString Pin)
        {
            auto I = chain_[Index];
            auto Host = I["host"].toString().toLower().toUtf8();
            int Port = I["port"].toInt();
            if (Port != 22)
                Host = "[" + Host + "]:" + QByteArray::number(Port);
            QString Old;
            int Source = 0;
            auto State = store_.Check(Host, Type, Key, false, Old, &Source);
            if (State == Trust::Revoked)
            {
                failure_ = "host.revoked";
                return false;
            }
            auto Id = I["id"].toString();
            if (State == Trust::Failure)
            {
                failure_ = "save.denied";
                return false;
            }
            if (State == Trust::Changed || (once_.contains(Id) && once_[Id] != Pin))
            {
                failure_ = "host.changed";
                if (work_)
                {
                    work_->Event({{1, failure_},
                                  {2, Old.isEmpty() ? once_.value(Id) : Old},
                                  {3, Pin},
                                  {4, Id},
                                  {5, QString::fromLatin1(Type)},
                                  {6, address_},
                                  {7, Source}});
                }
                return false;
            }
            if (State == Trust::Unknown && !once_.contains(Id))
            {
                Secret Empty;
                Remember Mode = Remember::Ask;
                if (!ask(Index, "host.unknown", {{6, Pin}, {7, QString::fromLatin1(Type)}}, Empty, Mode))
                    return false;
                if (Mode == Remember::Windows && store_.Check(Host, Type, Key, true, Old) != Trust::Known)
                {
                    failure_ = "save.denied";
                    return false;
                }
            }
            once_[Id] = Pin;
            pin_ = Pin;
            return true;
        }
        bool authenticate(int Index)
        {
            auto I = chain_[Index];
            auto Try = [&](int Method, const QByteArray &Path = {}, const QByteArray &Password = {}) {
                return api_->auth(engine_, Method, view(Path), view(Password));
            };
            int Result = Try(HC_SSH_NONE);
            if (Result == HC_SSH_OK)
                return true;
            QMap<int, int> Attempts;
            QSet<int> Completed;
            auto Auth = I["auth"].toArray();
            for (int N = 0; N < Auth.size() && !cancelled(); ++N)
            {
                auto A = Auth.at(N).toObject();
                auto Kind = A["kind"].toString();
                int Method = Kind == "agent"      ? HC_SSH_AGENT
                             : Kind == "key"      ? HC_SSH_KEY
                             : Kind == "password" ? HC_SSH_PASSWORD
                                                  : HC_SSH_INTERACTIVE;
                auto Supported = api_->methods(engine_);
                if (Completed.contains(Method) || (Supported && !(Supported & (1U << Method))))
                    continue;
                auto Path = A["path"].toString().toUtf8();
                auto Purpose = Method == HC_SSH_KEY ? "passphrase" : "password";
                auto KeyId = QString::fromUtf8(Path);
                if (Method == HC_SSH_KEY)
                {
                    if (Path.toLower().endsWith(".ppk"))
                    {
                        failure_ = "permission.unsupported";
                        return false;
                    }
                    QFileInfo Info(KeyId);
                    KeyId +=
                        "/" + QString::number(Info.size()) + "/" + QString::number(Info.lastModified().toMSecsSinceEpoch());
                }
                auto Binding = Store::Binding(I, Purpose, KeyId);
                while ((failures_ = Attempts[Method]) < 3 && !cancelled())
                {
                    pending_.reset();
                    firstPrompt_ = true;
                    if (Method == HC_SSH_AGENT)
                    {
                        int Count = 0;
                        if (AgentCount(work_ ? work_->cancel_.get_token() : stop_, Count) != 1 || !Count)
                            break;
                        if (work_)
                        {
                            work_->Event({{1, "agent.sign"}, {4, I["id"].toString()}});
                            QMutexLocker Lock(&work_->mutex_);
                            work_->deadline_ = QDeadlineTimer(60000);
                        }
                    }
                    if (Method != HC_SSH_PASSWORD)
                        Result = Try(Method, Path);
                    if (Method == HC_SSH_PASSWORD || (Method == HC_SSH_KEY && Result == HC_SSH_NEED_KEY))
                    {
                        pending_ = input(Index, Purpose, Binding, {});
                        if (!pending_)
                            return false;
                        Result = Try(Method, Path, pending_->bytes_);
                    }
                    auto Value = std::exchange(pending_, {});
                    if (Result == HC_SSH_OK || Result == HC_SSH_PARTIAL)
                    {
                        if (Value && mode_ == Remember::Windows && !store_.SecretFile(Binding, *Value, true))
                        {
                            failure_ = "save.denied";
                            return false;
                        }
                        if (Value && mode_ != Remember::Ask)
                            memory_[Binding] = Value;
                        if (Result == HC_SSH_OK)
                            return true;
                        Completed.insert(Method);
                        if (Method == HC_SSH_AGENT || Method == HC_SSH_KEY)
                        {
                            Completed.insert(HC_SSH_AGENT);
                            Completed.insert(HC_SSH_KEY);
                        }
                        N = -1;
                        break;
                    }
                    if (Result == HC_SSH_CANCEL)
                        return false;
                    if (Value)
                        memory_.remove(Binding);
                    ++Attempts[Method];
                    if (Method == HC_SSH_AGENT || (Method == HC_SSH_KEY && Result != HC_SSH_NEED_KEY))
                        break;
                }
            }
            if (failure_.isEmpty())
                failure_ = "auth.rejected";
            return false;
        }
        QString epoch_;
        int depth_ = 0;
        bool lost_ = false;
        QMap<QString, QPair<QByteArray, quint64>> cursors_;
        QMap<QString, QPair<QByteArray, quint64>> stages_;
        ShellTable shells_;
        HcSshCallbacks shellCallbacks()
        {
            auto C = callbacks();
            C.wake = ready_;
            C.remaining = nullptr;
            return C;
        }
        void shellResult(bool Alive)
        {
            if (const auto Trip = shells_.Trip(); Trip >= 0 && shells_.Heard())
            {
                // Output proves the link as well as a probe does.
                activity_.restart();
                if (health_->trip_ < 0)
                    health_->trip_ = Trip;
            }
            if (Alive)
                return;
            // A file request on this thread still uses the engine. It releases the link when it returns.
            if (depth_)
                lost_ = true;
            else
                disconnected();
        }
        void files(Work &W)
        {
            auto Previous = std::exchange(work_, &W);
            ++depth_;
            auto Clear = qScopeGuard([&] {
                work_ = Previous;
                if (!--depth_ && lost_)
                {
                    lost_ = false;
                    disconnected();
                }
            });
            auto Settings = chain_.last()["advanced"].toObject();
            FileRequest F{W,
                          epoch_,
                          cursors_,
                          stages_,
                          Settings["allowExec"].toBool(),
                          Settings["serverHash"].toBool(),
                          banner_.contains("Windows", Qt::CaseInsensitive)};
            auto C = callbacks();
            Handle Interrupted(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            C.wake = Interrupted.value_;
            auto Wake = [&] { SetEvent(Interrupted.value_); };
            std::stop_callback Closing(stop_, Wake), Stopping(W.cancel_.get_token(), Wake);
            F.parallel_ = Settings["parallel"].toInt(1);
            F.shells_ = [this] { ServeShells(); };
            F.yield_ = [&](bool InCommand) {
                ServeShells();
                if (depth_ <= 4 && nextFile_ && !lost_)
                    if (auto Other = nextFile_(depth_ == 4, InCommand))
                    {
                        Other->Queued(false);
                        files(*Other);
                    }
            };
            if (!F.Run(api_, engine_, C))
                lost_ = true;
        }
        void close()
        {
            shells_.Lose();
            doubt_ = false;
            health_->trip_ = -1;
            if (engine_)
            {
                cursors_.clear();
                stages_.clear();
                api_->release(engine_);
                engine_ = nullptr;
            }
        }
        int open()
        {
            QList<QByteArray> Strings;
            std::vector<HcSshHop> Hops;
            for (auto I : chain_)
            {
                QCborMap Rows;
                QByteArray Preferred;
                if (!store_.TrustInfo(Store::Host(I), Rows, false, &Preferred))
                {
                    failure_ = "save.denied";
                    return HC_SSH_HOST;
                }
                auto Options = I["advanced"].toObject();
                Strings << Preferred;
                Strings << I["host"].toString().toUtf8() << I["user"].toString().toUtf8();
                Hops.push_back({view(Strings[Strings.size() - 2]), view(Strings.last()), uint32_t(I["port"].toInt()),
                                view(Strings[Strings.size() - 3]), Options["compress"].toBool(),
                                Options["legacySignatures"].toBool()});
            }
            auto C = callbacks();
            engine_ = api_->create();
            if (!engine_)
                return HC_SSH_LINK;
            epoch_ = profiles::NewId();
            int R = api_->connect(engine_, Hops.data(), uint32_t(Hops.size()), &C);
            if (R != HC_SSH_OK)
                close();
            return R;
        }

      public:
        std::function<std::shared_ptr<Work>(bool, bool)> nextFile_;
        std::function<std::shared_ptr<Work>()> nextShell_;
        // Signalled for every new request of the session.
        HANDLE ready_ = nullptr;
        std::function<void(bool)> authentication_;
        std::shared_ptr<LinkHealth> health_ = std::make_shared<LinkHealth>();
        Connection(QList<QJsonObject> Chain, QString Config, std::stop_token Stop)
            : chain_(Chain), store_(Config), stop_(Stop)
        {
        }
        ~Connection() { close(); }
        unsigned long UntilProbe() const
        {
            if (!engine_)
                return retryCount_ ? static_cast<unsigned long>(retryAt_.remainingTime()) : ULONG_MAX;
            return static_cast<unsigned long>(std::max<qint64>(0, probeMs() - activity_.elapsed()));
        }
        void Tick()
        {
            if (!engine_)
            {
                if (!retryCount_ || !retryAt_.hasExpired() || cancelled())
                    return;
                // No active request can answer prompts here. Reconnect only with
                // existing trust and credentials, never replay a command.
                failures_ = 0;
                failure_.clear();
                health_->Set(LinkState::Retrying, retryCount_);
                int Result = open();
                if (Result == HC_SSH_LINK && retryCount_ < 3)
                {
                    retryAt_ = QDeadlineTimer(1000 << retryCount_);
                    ++retryCount_;
                    health_->Set(LinkState::Retrying, retryCount_, 1000 << (retryCount_ - 1));
                }
                else
                {
                    // 저장한 신뢰와 비밀번호만으로 끝나지 않으면 사용자의 응답이 필요하다.
                    health_->Set(Result == HC_SSH_OK ? LinkState::Ready
                        : Result == HC_SSH_LINK ? LinkState::Failed : LinkState::Locked, retryCount_);
                    retryCount_ = 0;
                    if (Result == HC_SSH_LINK)
                        exhausted_.start();
                }
                if (Result == HC_SSH_OK)
                    reopened_.start();
                activity_.restart();
                return;
            }
            if (activity_.elapsed() < probeMs())
                return;
            auto C = callbacks();
            // An OPEN_CONFIRMATION is evidence of a reply. ssh_send_keepalive alone is
            // not.
            QElapsedTimer Trip;
            Trip.start();
            if (api_->probe(engine_, &C) != HC_SSH_OK)
                disconnected();
            else
                health_->trip_ = int(Trip.elapsed());
            doubt_ = false;
            activity_.restart();
        }
        int Shells() const { return shells_.Count(); }
        void Shell(const std::shared_ptr<Work> &W)
        {
            const bool Open = W->request_.args_.value(2) == "open";
            if (Open && !engine_)
                Execute(*W);
            if (!engine_ || lost_ || W->Cancelled())
            {
                if (!Open || engine_)
                    W->Fail(W->cancel_.stop_requested() ? "cancel" : "link.failed");
                return;
            }
            const auto C = shellCallbacks();
            shellResult(shells_.Handle(W, api_, engine_, C));
        }
        // Runs in front of every wait and between the pieces of a file request.
        void ServeShells()
        {
            while (engine_ && !lost_)
            {
                auto W = nextShell_ ? nextShell_() : nullptr;
                if (!W)
                    break;
                Shell(W);
            }
            if (!engine_ || lost_ || shells_.Empty())
                return;
            const auto C = shellCallbacks();
            shellResult(shells_.Step(api_, engine_, C));
        }
        void Wait()
        {
            if (!engine_ || (doubt_ && shells_.Empty()))
            {
                WaitForSingleObject(ready_, UntilProbe());
                return;
            }
            if (shells_.Again())
                return;
            const auto C = shellCallbacks();
            HcSshShell Q{};
            Q.op = HC_SHELL_WAIT;
            Q.count = uint32_t(std::min<qint64>(UntilProbe(), shells_.Remaining()));
            if (api_->shell(engine_, &Q, &C) == HC_SSH_LINK)
                disconnected();
            else
                doubt_ = Q.state == HC_SHELL_DOUBT;
        }
#if HC_REMOTE_FIXTURE
        bool armed_ = false, dropPosix_ = false;
        qint64 resumed_ = -1;
#endif
        void Execute(Work &W)
        {
            if (!api_)
            {
                W.Fail("permission.unsupported");
                return;
            }
            ResetEvent(wake_.value_);
            auto Signal = [&] {
                SetEvent(wake_.value_);
                QMutexLocker Guard(&W.mutex_);
                W.answered_.wakeAll();
            };
            std::stop_callback Closing(stop_, Signal), Stopping(W.cancel_.get_token(), Signal);
            QElapsedTimer Elapsed;
            Elapsed.start();
            retryCount_ = 0;
            work_ = &W;
            failure_.clear();
            failures_ = 0;
            auto Clear = qScopeGuard([&] {
                work_ = nullptr;
                activity_.restart();
            });
            if (W.request_.op_.startsWith("fs."))
            {
                auto Epoch = W.request_.args_.value(2).toString();
                if (!Epoch.isEmpty() && (!engine_ || Epoch != epoch_))
                {
                    W.Fail("stream.stale", storage::ErrorCategory::StaleRevision);
                    return;
                }
            }
            if (!engine_ && W.request_.op_.startsWith("fs.") && exhausted_.isValid() && exhausted_.elapsed() < 5000)
            {
                W.Fail("link.failed");
                return;
            }
            if (!engine_)
            {
                authentication_(true);
                auto Ready = qScopeGuard([&] { authentication_(false); });
                health_->Set(LinkState::Connecting);
                int R = open(), Attempt = 0;
                for (int Seconds : {1, 2, 4})
                {
                    if (R != HC_SSH_LINK || cancelled())
                        break;
                    health_->Set(LinkState::Retrying, ++Attempt, Seconds * 1000);
                    QDeadlineTimer Wait(Seconds * 1000);
                    while (!Wait.hasExpired() && !cancelled())
                        QThread::msleep(10);
                    if (!cancelled())
                        R = open();
                }
                health_->Set(R == HC_SSH_OK ? LinkState::Ready : cancelled() ? LinkState::Closed : LinkState::Failed, Attempt);
                exhausted_.invalidate();
                if (R == HC_SSH_LINK && !cancelled())
                    exhausted_.start();
                if (R != HC_SSH_OK)
                {
                    if (cancelled())
                        W.Fail("cancel", storage::ErrorCategory::Cancelled);
                    else if (!failure_.isEmpty())
                        W.Fail(failure_, storage::ErrorCategory::AccessDenied);
                    else
                        W.Fail("link.failed");
                    return;
                }
            }
            if (W.request_.op_ == "test")
            {
                auto Connected = Elapsed.elapsed();
                auto C = callbacks();
                QElapsedTimer RoundTrip;
                RoundTrip.start();
                const auto Rtt = api_->probe(engine_, &C) == HC_SSH_OK ? RoundTrip.elapsed() : 0;
                int CanExec = 0;
                if (!cancelled() && chain_.last()["advanced"].toObject()["allowExec"].toBool())
                {
                    HcSshBytes Out{};
                    uint32_t Code = 0;
                    QByteArray Command = "echo hc-probe-ok";
                    CanExec = api_->exec(engine_, view(Command), &C, &Out, &Code) == HC_SSH_OK && Code == 0 &&
                              bytes(Out).trimmed() == "hc-probe-ok";
                }
                HcSftpRequest Info{};
                Info.op = HC_SFTP_INFO;
                Info.path = {"/", 1};
                const auto Version = !cancelled() && !api_->file(engine_, &Info, &C) && Info.count <= 6 ? int(Info.count) : 0;
                auto Exchange = Info.data.data ? notice(Info.data) : QString();
                close();
                if (cancelled())
                    W.Fail("cancel", storage::ErrorCategory::Cancelled);
                else
                    W.Reply({{1, pin_}, {2, address_}, {3, Connected}, {4, banner_},
                             {5, Version}, {6, CanExec}, {7, Exchange}, {8, Rtt}});
                return;
            }
            // The session opens the shell itself once the link is ready.
            if (W.request_.op_ == "shell")
                return;
            if (W.request_.op_ == "open")
            {
                W.Reply({{1, pin_}, {2, profiles::Generation(chain_)}});
                return;
            }
            if (W.request_.op_.startsWith("fs.") || W.request_.op_ == "view.lines")
            {
#if HC_REMOTE_FIXTURE
                if (W.request_.op_ == "fs.read" && W.request_.args_.value(4).toInteger() > 0)
                {
                    auto At = W.request_.args_.value(3).toInteger();
                    if (armed_ && At >= 8388608)
                    {
                        armed_ = false;
                        resumed_ = 0;
                        // Only a non-root shell's own OpenSSH session parent is eligible.
                        // If that identity cannot be established, just close our socket.
                        if (dropPosix_ && chain_.last()["advanced"].toObject()["allowExec"].toBool())
                        {
                            auto C = callbacks();
                            HcSshBytes Out{};
                            uint32_t Code = 0;
                            QByteArray Command = R"CMD(test -n "$SSH_CONNECTION" && test "$(id -u)" != 0 && case "$(ps -o comm= -p "$PPID")" in sshd|sshd-session) kill -TERM "$PPID" ;; esac)CMD";
                            api_->exec(engine_, view(Command), &C, &Out, &Code);
                        }
                        disconnected();
                        W.Fail("link.failed");
                        return;
                    }
                    if (resumed_ == 0)
                        resumed_ = At > 0 ? At : -1;
                }
#endif
                files(W);
                return;
            }
#if HC_REMOTE_FIXTURE
            auto Marker = W.request_.args_.value(1).toByteArray();
            if (Marker == "hc-test-arm-disconnect" || Marker == "hc-test-arm-posix" || Marker == "hc-test-resume-offset")
            {
                dropPosix_ = Marker == "hc-test-arm-posix";
                armed_ = dropPosix_ || Marker == "hc-test-arm-disconnect";
                W.Reply({{1, QByteArray::number(resumed_)}, {2, 0}});
                return;
            }
#endif
            if (!chain_.last()["advanced"].toObject()["allowExec"].toBool())
            {
                W.Fail("shell.denied", storage::ErrorCategory::AccessDenied);
                return;
            }
            auto Command = W.request_.args_.value(1).toByteArray();
            auto C = callbacks();
            HcSshBytes Output{};
            uint32_t Code = 0;
            int R = api_->exec(engine_, view(Command), &C, &Output, &Code);
            if (R != HC_SSH_OK)
            {
                if (R == HC_SSH_LINK)
                    disconnected();
                W.Fail(cancelled() ? "cancel" : "link.failed");
                return;
            }
            W.Reply({{1, bytes(Output)}, {2, qint64(Code)}});
        }
    };
} // namespace hc::remote
