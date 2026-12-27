#include "stdafx.h"
#include "videoWire.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLoggingCategory>
#include <QSet>
#include <QThread>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    using namespace hc::remote;
    namespace
    {
        constexpr qint64 Version = 1;
        constexpr qint64 MaxPixels = 4096LL * 8192;
        constexpr qint64 MaxQueued = MaxPixels * 4 + MaxBody * 4;
        Q_LOGGING_CATEGORY(ChannelLog, "hc.video.channel")
        const char *readPacket(Pipe &P, quint64 Seq, Packet &Out, bool Server, std::stop_token Stop, qint64 &Size)
        {
            Frame F{};
            if (!P.Receive(F, QDeadlineTimer(5000), Stop))
                return "receive-header";
            Size = F.body_.size();
            if (!ReadHeader(F, Seq, Out, !Server))
                return "invalid-header";
            for (qsizetype Offset = 0; Offset < Out.image_.sizeInBytes();)
            {
                if (!P.Receive(F, QDeadlineTimer(5000), Stop))
                    return "receive-image";
                Size = F.body_.size();
                if (F.kind_ != Kind::Data || F.request_ != Seq || F.stream_ != 1 || F.seq_ != quint64(Offset) ||
                    F.body_.isEmpty() || F.body_.size() > Out.image_.sizeInBytes() - Offset)
                    return "invalid-image";
                memcpy(Out.image_.bits() + Offset, F.body_.constData(), F.body_.size());
                Offset += F.body_.size();
            }
            return nullptr;
        }
    } // namespace
    void WarnChannel(bool Server, const char *Reason, const QJsonObject &Message, qint64 Size, DWORD Error)
    {
        // Only emit known protocol names. Payloads and unknown operations may contain user data.
        static const QSet<QString> Operations = {
            "ack",         "cmd",         "control",  "drop",     "ping",           "policy",
            "release",     "replace",     "send",     "settings", "stepLast",       "take",
            "activity",    "away",        "ended",    "failure",  "info",           "notice",
            "pip",         "pong",        "position", "released", "scene",          "shutdown",
            "state",       "stepSession", "surface",  "taken",    "targets",        "thumb",
            "unavailable", "step",        "return",   "last",     "refreshSurface", "replaceRejected"};
        const auto Op = Message.value("op").toString();
        const auto ActionId = Message.value("data").toObject().value("action").toInt(-1);
        if (Size < 0)
            Size = Message.isEmpty() ? 0 : QJsonDocument(Message).toJson(QJsonDocument::Compact).size();
        const auto Line =
            QStringLiteral("%1 %2 op=%3 action=%4 size=%5 win32=%6")
                .arg(Server ? "host" : "client", Reason, Operations.contains(Op) ? Op : QStringLiteral("unknown"))
                .arg(ActionId)
                .arg(Size)
                .arg(Error);
        qCWarning(ChannelLog).noquote() << Line;
        if (qEnvironmentVariableIsSet("HC_VIDEO_CHANNEL_LOG") || qEnvironmentVariableIsSet("HC_DOCUMENT_TRACE"))
        {
            static std::mutex LogMutex;
            std::lock_guard Lock(LogMutex);
            QFile File(QDir::temp().filePath(
                QStringLiteral("hc-video-channel-%1.log").arg(QCoreApplication::applicationPid())));
            if (File.open(QIODevice::WriteOnly | QIODevice::Append) && File.size() < 256 * 1024)
                File.write(Line.toUtf8() + "\r\n");
        }
    }
    bool ValidPipSettings(const QJsonValue &Value)
    {
        if (!Value.isObject())
            return false;
        const auto Settings = Value.toObject();
        if (QJsonDocument(Settings).toJson(QJsonDocument::Compact).size() > 65536)
            return false;
        const auto Keys = Settings.value("keys");
        if (Keys.isUndefined())
            return true;
        if (!Keys.isObject())
            return false;
        for (auto Key : Keys.toObject())
            if (!Key.isString())
                return false;
        return true;
    }
    bool ReadHeader(const Frame &F, quint64 Expected, Packet &Out, bool AllowImage)
    {
        if (F.kind_ != Kind::Event || F.seq_ != Expected || F.request_ != 1 || F.stream_ || F.body_.size() > MaxBody)
            return false;
        auto Fields = Decode(F.body_);
        if (!Fields || Fields->size() != 4 || Fields->value(1).toInteger() != Version)
            return false;
        auto W = Fields->value(3).toInteger(-1), H = Fields->value(4).toInteger(-1);
        if (W < 0 || H < 0 || W > 16384 || H > 16384 || (!W) != (!H) || W * H > MaxPixels || (!AllowImage && W))
            return false;
        Out = {};
        Out.json_ = QJsonDocument::fromJson(Fields->value(2).toByteArray()).object();
        if (!Out.json_.value("op").isString() || Out.json_.value("op").toString().size() > 32)
            return false;
        if (W)
        {
            if (Out.json_["op"] != "scene" && Out.json_["op"] != "thumb")
                return false;
            Out.image_ = QImage(int(W), int(H), QImage::Format_ARGB32);
            if (Out.image_.isNull())
                return false;
        }
        return true;
    }
    bool WritePacket(Pipe &P, Packet Data, quint64 Seq, std::stop_token Stop)
    {
        auto &I = Data.image_;
        if (I.width() > 16384 || I.height() > 16384 || qint64(I.width()) * I.height() > MaxPixels)
            I = {};
        if (!I.isNull())
        {
            I = I.convertToFormat(QImage::Format_ARGB32);
            if (I.bytesPerLine() != I.width() * 4)
                I = I.copy();
        }
        auto Body = Encode({{1, Version},
                            {2, QJsonDocument(Data.json_).toJson(QJsonDocument::Compact)},
                            {3, I.width()},
                            {4, I.height()}});
        if (!P.Send({Kind::Event, 1, 0, Seq, Body}, Stop))
            return false;
        for (qsizetype Offset = 0; Offset < I.sizeInBytes(); Offset += MaxData)
        {
            auto Chunk = QByteArray::fromRawData(reinterpret_cast<const char *>(I.constBits() + Offset),
                                                 qMin<qsizetype>(MaxData, I.sizeInBytes() - Offset));
            if (!P.Send({Kind::Data, Seq, 1, quint64(Offset), Chunk}, Stop))
                return false;
        }
        return true;
    }
    Channel::Channel(QObject *Parent) : QObject(Parent) {}
    Channel::~Channel()
    {
        Stop();
        if (thread_.joinable())
            thread_.join();
    }
    void Channel::Stop()
    {
        thread_.request_stop();
        SetEvent(wake_.value_);
    }
    void Channel::Post(Packet Data)
    {
        std::lock_guard Lock(mutex_);
        bytes_ += Data.image_.sizeInBytes() + QJsonDocument(Data.json_).toJson(QJsonDocument::Compact).size();
        if (bytes_ > MaxQueued || queue_.size() >= 512)
        {
            if (!thread_.get_stop_token().stop_requested())
                WarnChannel(server_, bytes_ > MaxQueued ? "post-bytes" : "post-count", Data.json_,
                            bytes_ > MaxQueued ? bytes_ : queue_.size());
            Stop();
            return;
        }
        queue_.append(std::move(Data));
        SetEvent(wake_.value_);
    }
    void Channel::Connect(const QString &Config, bool Launch, bool Child)
    {
        thread_ = std::jthread([this, Config, Launch, Child](std::stop_token Stop) {
            auto S = Scope::Current(Config, PipeEndpoint::Video);
            bool Missing = false;
            QDeadlineTimer Deadline(8000);
            auto P = S ? remote::Connect(*S, Deadline, Stop, Launch && !Child ? nullptr : &Missing) : nullptr;
            if (Launch && Child && Missing)
            {
                // A viewer's kill-on-close Job also owns its detached children.
                // Only request the fixed, verified host in Main's own scope.
                Handle Request(OpenEventW(EVENT_MODIFY_STATE, FALSE, VideoStartRequestName(*S).toStdWString().c_str()));
                if (Request && SetEvent(Request.value_))
                {
                    // Bound the wait if Main is quitting or unresponsive. The
                    // shared startup mutex still serializes any fallback.
                    QDeadlineTimer Grace(1500);
                    while (!Stop.stop_requested() && !Grace.hasExpired() && !Deadline.hasExpired())
                    {
                        QThread::msleep(10);
                        P = remote::Connect(*S, Deadline, Stop, &Missing);
                        if (!Missing)
                            break;
                    }
                }
                if (Missing && !Stop.stop_requested() && !Deadline.hasExpired())
                    P = remote::Connect(*S, Deadline, Stop);
            }
            if (!Launch && Missing)
            {
                emit Absent();
                return;
            }
            if (!P && !Stop.stop_requested())
                WarnChannel(false, !S                      ? "scope"
                                   : Deadline.hasExpired() ? "connect-timeout"
                                   : Launch                ? "connect"
                                                           : "probe");
            else if (P)
                run(std::move(P), false, Stop);
            emit Disconnected();
        });
    }
    void Channel::Accept(std::unique_ptr<Pipe> Pipe)
    {
        server_ = true;
        thread_ = std::jthread([this, P = std::move(Pipe)](std::stop_token Stop) mutable {
            run(std::move(P), true, Stop);
            emit Disconnected();
        });
    }
    void Channel::run(std::unique_ptr<Pipe> P, bool Server, std::stop_token Stop)
    {
        auto Fail = [&](const char *Reason, const QJsonObject &J = {}, qint64 Size = -1, DWORD Error = GetLastError()) {
            if (!Stop.stop_requested())
                WarnChannel(Server, Reason, J, Size, Error);
        };
        if (!P || !wake_)
            return Fail(!P ? "connect" : "wake-event");
        auto Pid = GetProcessId(P->process_.value_);
        emit Connected(Pid);
        quint64 Sent = 0, ReceivedCount = 0;
        // Keep a single owner for each in-transit handle. If we can push to the
        // verified peer, it borrows that handle only long enough to make its own
        // local copy. ACK and disconnect both retire the loan on this thread.
        // Otherwise it pulls from our retained original, as before. Never grant
        // PROCESS_DUP_HANDLE on an elevated player to a restricted viewer.
        Handle Target;
        QHash<qint64, Surface> Leases;
        auto InFlight = std::make_shared<std::atomic<qint64>>(0);
        while (!Stop.stop_requested())
        {
            if (!P->Wait(wake_.value_, INFINITE))
            {
                const auto Error = GetLastError();
                if (Error != ERROR_BROKEN_PIPE && Error != ERROR_NO_DATA && Error != ERROR_PIPE_NOT_CONNECTED &&
                    P->Alive())
                    Fail("wait", {}, 0, Error);
                return;
            }
            if (P->Available())
            {
                Packet Data;
                qint64 Size = 0;
                if (auto Reason = readPacket(*P, ++ReceivedCount, Data, Server, Stop, Size))
                    return Fail(Reason, Data.json_, Size);
                // Older clients only understand a source-process handle. Only
                // lend a receiver-local handle after an explicit capability.
                if (Server && Data.json_.value("op") == "policy" && Data.json_.value("pushSurface").toBool())
                {
                    Data.json_.remove("pushSurface");
                    if (ReceivedCount == 1)
                        Target = Handle(OpenProcess(PROCESS_DUP_HANDLE, FALSE, Pid));
                }
                if (Server && Data.json_["op"] == "ack")
                {
                    if (!Leases.remove(Data.json_["seq"].toInteger()))
                        return Fail("ack-sequence", Data.json_, Leases.size());
                }
                else
                {
                    if (!Server && Data.json_.contains("handle"))
                    {
                        auto Value = Data.json_["handle"].toInteger();
                        if (Value <= 0)
                            return Fail("surface-handle", Data.json_, Size);
                        if (Data.json_.value("op") != "surface" ||
                            (Data.json_.contains("pushed") && !Data.json_.value("pushed").isBool()))
                            return Fail("surface-message", Data.json_, Size);
                        const bool Pushed = Data.json_.value("pushed").toBool();
                        Handle Host;
                        if (!Pushed)
                        {
                            Host = Handle(OpenProcess(PROCESS_DUP_HANDLE, FALSE, Pid));
                            if (!Host)
                                return Fail("surface-open-process", Data.json_, Size);
                        }
                        if (!P->Alive())
                            return Fail("surface-host-exited", Data.json_, Size);
                        HANDLE Copy = nullptr;
                        if (!DuplicateHandle(Pushed ? GetCurrentProcess() : Host.value_,
                                             reinterpret_cast<HANDLE>(Value), GetCurrentProcess(), &Copy, 0, FALSE,
                                             DUPLICATE_SAME_ACCESS))
                            return Fail("surface-duplicate", Data.json_, Size);
                        // Only this private copy reaches the GUI. RAII also covers
                        // failed ACKs and closed sessions or stale generations.
                        Data.surface_ = Surface(Copy, CloseHandle);
                        const Packet Ack{{{"op", "ack"}, {"seq", qint64(ReceivedCount)}}};
                        if (!WritePacket(*P, Ack, ++Sent, Stop))
                            return Fail("send-ack", Ack.json_);
                    }
                    auto Cost = Data.image_.sizeInBytes() +
                                QJsonDocument(Data.json_).toJson(QJsonDocument::Compact).size() + MaxData;
                    const auto Total = InFlight->fetch_add(Cost) + Cost;
                    if (Total > MaxQueued)
                        return Fail("inflight-bytes", Data.json_, Total);
                    QMetaObject::invokeMethod(
                        this,
                        [this, InFlight, Cost, Data = std::move(Data)] {
                            emit Received(Data);
                            InFlight->fetch_sub(Cost);
                        },
                        Qt::QueuedConnection);
                }
            }
            QList<Packet> Batch;
            {
                std::lock_guard Lock(mutex_);
                Batch.swap(queue_);
                bytes_ = 0;
            }
            for (auto &Data : Batch)
            {
                if (Data.surface_)
                {
                    if (!Server || Leases.size() >= 128)
                        return Fail(!Server ? "client-surface" : "lease-limit", Data.json_, Leases.size());
                    auto Lease = Data.surface_;
                    if (Target)
                    {
                        if (!P->Alive())
                            return Fail("surface-peer-exited", Data.json_);
                        HANDLE Loan = nullptr;
                        if (!DuplicateHandle(GetCurrentProcess(), Lease.get(), Target.value_, &Loan, 0, FALSE,
                                             DUPLICATE_SAME_ACCESS))
                            return Fail("surface-push", Data.json_);
                        Lease = Surface(Loan, [Peer = Target.value_](HANDLE Borrowed) {
                            // Only values returned by our own DuplicateHandle can
                            // reach this deleter, never a value provided by a peer.
                            DuplicateHandle(Peer, Borrowed, nullptr, nullptr, 0, FALSE, DUPLICATE_CLOSE_SOURCE);
                        });
                        Data.json_["pushed"] = true;
                    }
                    Data.json_["handle"] = reinterpret_cast<qint64>(Lease.get());
                    Leases.insert(Sent + 1, std::move(Lease));
                }
                if (!WritePacket(*P, Data, ++Sent, Stop))
                    return Fail("send", Data.json_);
            }
        }
    }
} // namespace hc::video
