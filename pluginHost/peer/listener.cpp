#include "stdafx.h"
#include <winsock2.h>
#include "peer.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <ws2tcpip.h>
#include <QCoreApplication>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QScopeGuard>
#include <thread>
#include <array>
#include <mutex>
#include <list>
#include <QSemaphore>
#include <iphlpapi.h>
#include <netioapi.h>

/// 공통 라이브러리
#include "commonLibs/remote/ipc/identity.hpp"
#include "commonLibs/remote/ipc/pipe.hpp"

namespace hc::remote::peer
{
namespace
{
bool restricted()
{
    BOOL Admin = TRUE;
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof Sid;
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Sid, &Size)
        || !CheckTokenMembership(nullptr, Sid, &Admin) || Admin) return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
    if (!QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &Limits, sizeof Limits, nullptr)
        || !(Limits.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)
        || !(Limits.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_ACTIVE_PROCESS)
        || Limits.BasicLimitInformation.ActiveProcessLimit != 1) return false;
    DWORD Count{};
    LUID Notify{};
    GetTokenInformation(GetCurrentProcessToken(), TokenPrivileges, nullptr, 0, &Count);
    QByteArray Bytes(Count, 0);
    if (!Count || !LookupPrivilegeValueW(nullptr, SE_CHANGE_NOTIFY_NAME, &Notify)
        || !GetTokenInformation(GetCurrentProcessToken(), TokenPrivileges, Bytes.data(), Count, &Count)) return false;
    auto P = reinterpret_cast<TOKEN_PRIVILEGES*>(Bytes.data());
    return P->PrivilegeCount == 0 || (P->PrivilegeCount == 1 && !memcmp(&P->Privileges[0].Luid, &Notify, sizeof Notify));
}

QHostAddress normalized(QHostAddress Address)
{
    bool V4 = false;
    auto Number = Address.toIPv4Address(&V4);
    return V4 && !Address.isNull() && !Address.isLoopback() ? QHostAddress(Number) : Address;
}

bool direct(const QHostAddress& From, int Interface)
{
    SOCKADDR_INET To{}, Best{};
    if (From.protocol() == QAbstractSocket::IPv4Protocol) {
        To.Ipv4.sin_family = AF_INET;
        To.Ipv4.sin_addr.s_addr = htonl(From.toIPv4Address());
    } else {
        To.Ipv6.sin6_family = AF_INET6;
        auto V6 = From.toIPv6Address();
        memcpy(&To.Ipv6.sin6_addr, V6.c, sizeof V6.c);
        To.Ipv6.sin6_scope_id = From.scopeId().toUInt();
    }
    MIB_IPFORWARD_ROW2 Route{};
    if (GetBestRoute2(nullptr, 0, nullptr, &To, 0, &Route, &Best) != NO_ERROR
        || Route.InterfaceIndex != ULONG(Interface) || !Route.DestinationPrefix.PrefixLength) return false;
    return Route.NextHop.si_family == AF_INET ? !Route.NextHop.Ipv4.sin_addr.s_addr
        : IN6_IS_ADDR_UNSPECIFIED(&Route.NextHop.Ipv6.sin6_addr);
}

bool local(QHostAddress Here, QHostAddress From)
{
    Here = normalized(Here);
    From = normalized(From);
    if (Here.protocol() != From.protocol()) return false;
    if (Here.isLoopback()) return From.isLoopback();
    if (From.isLoopback()) return false;
    for (auto Interface : QNetworkInterface::allInterfaces())
        for (auto Item : Interface.addressEntries())
        {
            auto Address = Item.ip();
            if (Here.isLinkLocal() && Here.protocol() == QAbstractSocket::IPv6Protocol) {
                if ((!Here.scopeId().isEmpty() && Here.scopeId().toInt() != Interface.index())
                    || (!From.scopeId().isEmpty() && From.scopeId().toInt() != Interface.index())) continue;
                Address.setScopeId(Here.scopeId());
            }
            if (Address == Here && Item.prefixLength() > 0) {
                if (Item.prefixLength() == (Here.protocol() == QAbstractSocket::IPv4Protocol ? 32 : 128))
                    return direct(From, Interface.index());
                if (Here.protocol() == QAbstractSocket::IPv4Protocol)
                    return sameNetwork(Here.toIPv4Address(), From.toIPv4Address(), Item.prefixLength());
                return From.isInSubnet(Here, Item.prefixLength());
            }
        }
    return false;
}

// Only the pump touches Pipe. Writes also drain overlapped reads when
// the other end is writing a frame larger than the kernel pipe buffer.
struct Mailbox
{
    Handle wake_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::mutex mutex_;
    std::array<QList<QByteArray>, 16> channels_;
    qsizetype bytes_ = 0, count_ = 0;
    bool failed_ = false;
    void Push(int Index, QByteArray Payload)
    {
        std::lock_guard Guard(mutex_);
        if (Index < 0 || Index >= 16 || Payload.isEmpty() || ++count_ > 4096
            || (bytes_ += Payload.size()) > TotalWindow + MaxBody) failed_ = true;
        else channels_[Index].append(std::move(Payload));
        SetEvent(wake_.value_);
    }
    int Take(int Index, char* Out, int Capacity)
    {
        std::lock_guard Guard(mutex_);
        if (failed_) return -1;
        auto& Q = channels_[Index];
        if (Q.isEmpty()) return 0;
        auto B = Q.takeFirst();
        if (B.size() > Capacity) return -1;
        bytes_ -= B.size();
        --count_;
        memcpy(Out, B.constData(), B.size());
        return int(B.size());
    }
};

struct Bridge
{
    struct CallState
    {
        Frame frame_;
        QCborMap result_;
        QSemaphore ready_;
    };
    Pipe pipe_;
    Handle wake_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::mutex mutex_;
    QHash<QByteArray, std::weak_ptr<Mailbox>> sessions_;
    QList<std::shared_ptr<CallState>> queue_;
    quint64 serial_ = 1;
    std::atomic_bool failed_ = false;
    std::jthread pump_;

    ~Bridge()
    {
        pump_.request_stop();
        SetEvent(wake_.value_);
    }
    void Run(std::stop_token Stop)
    {
        QHash<quint64, std::shared_ptr<CallState>> Pending;
        while (!Stop.stop_requested() && pipe_.Wait(wake_.value_, INFINITE)) {
            QList<std::shared_ptr<CallState>> Out;
            {
                std::lock_guard Guard(mutex_);
                Out.swap(queue_);
            }
            for (const auto& C : Out) {
                if (!pipe_.Send(C->frame_, Stop)) return;
                Pending.insert(C->frame_.request_, C);
            }
            for (int N = 0; N < 64 && pipe_.Available(); ++N) {
                Frame F{};
                if (!pipe_.Receive(F, QDeadlineTimer(5000), Stop)) return;
                if (F.kind_ == Kind::Event) {
                    auto M = F.Fields();
                    std::shared_ptr<Mailbox> Box;
                    {
                        std::lock_guard Guard(mutex_);
                        Box = sessions_.value(M.value(1).toByteArray()).lock();
                    }
                    if (Box) Box->Push(int(M.value(2).toInteger(-1)), M.value(3).toByteArray());
                } else {
                    auto C = Pending.take(F.request_);
                    if (!C || F.kind_ != Kind::Response) return;
                    C->result_ = F.Fields();
                    C->ready_.release();
                }
            }
        }
    }
    std::shared_ptr<CallState> Submit(const QCborMap& M)
    {
        auto C = std::make_shared<CallState>();
        auto Body = Encode(M);
        {
            std::lock_guard Guard(mutex_);
            if (failed_ || queue_.size() >= 64) return {};
            C->frame_ = {Kind::Request, serial_ += 2, 0, 0, Body};
            queue_.append(C);
        }
        SetEvent(wake_.value_);
        return C;
    }
    static std::optional<QCborMap> Wait(std::shared_ptr<CallState> C)
    {
        if (!C || !C->ready_.tryAcquire(1, 5000)) return {};
        return C->result_;
    }
};

struct Connection
{
    std::shared_ptr<Mailbox> box_ = std::make_shared<Mailbox>();
    Bridge* bridge_;
    // While HC accepts a data frame the SSH thread may decode the next
    // frame, but may not submit it or grant credit ahead of that reply.
    std::shared_ptr<Bridge::CallState> pending_;
    bool Accepted()
    {
        if (!pending_) return true;
        auto Reply = Bridge::Wait(std::exchange(pending_, {}));
        return Reply && Reply->value(1).toBool() && Reply->value(2).toByteArray().isEmpty();
    }
    QString source_;
    Gate gate_;
    std::array<Decoder, 16> decoders_;
    std::atomic_bool done_ = false;
    bool good_ = false;
    std::jthread thread_;

    int Forward(int Event, int Index, const QByteArray& Id, const QString& Subject,
        QByteArrayView Input, char* Out, int Capacity)
    {
        if (Event == HcWake) {
            if (!box_->wake_ || Capacity < int(sizeof(HANDLE))) return -1;
            memcpy(Out, &box_->wake_.value_, sizeof(HANDLE));
            return sizeof(HANDLE);
        }
        if (Event == HcValidate && !gate_.verified_) return -1;
        if (Index < 0 || Index >= 16 || Id.size() < 32 || Id.size() > 64) return -1;
        if ((Event == HcOpen || Event == HcSubsystem) && !gate_.Check(Event, Index, Subject)) return -1;
        if ((Event == HcBytes || Event == HcTick) && (!gate_.verified_ || !gate_.channels_.contains(Index)
            || gate_.channels_.value(Index) != Subject)) return -1;
        if (Event == HcPull) {
            if (pending_ && pending_->ready_.available() && !Accepted()) return -1;
            return gate_.verified_ ? box_->Take(Index, Out, Capacity) : -1;
        }
        if (Event == HcClosed) {
            std::lock_guard Guard(bridge_->mutex_);
            bridge_->sessions_.remove(Id);
        }
        auto Submit = [&](const QByteArray& Payload) {
            return bridge_->Submit({{1, Event}, {2, Index}, {3, Id}, {4, Subject}, {5, Payload}, {6, source_}});
        };
        if (Event == HcBytes) {
            QList<Frame> Frames;
            if (!decoders_[Index].Feed(Input, Frames) || Frames.size() > 64) return -1;
            int N = 0;
            for (const auto& F : Frames) {
                if (F.body_.size() > MaxBody - 512) return -1;
                if (F.kind_ == Kind::Request) {
                    auto R = Request::Parse(F.Fields());
                    if (!R || !gate_.negotiated_ || !permits(Subject, R->op_) || !gate_.features_.contains(R->op_)
                        || R->generation_ != gate_.generation_) return -1;
                }
                if (!Accepted()) return -1;
                if (F.kind_ == Kind::Data && Subject == Data) {
                    pending_ = Submit(Pack(F));
                    if (!pending_) return -1;
                    continue;
                }
                auto Reply = Bridge::Wait(Submit(Pack(F)));
                if (!Reply || !Reply->value(1).toBool()) return -1;
                if (F.kind_ == Kind::Hello && (Subject == Control || Subject == Address)) {
                    gate_.negotiated_ = true;
                    gate_.features_.clear();
                    for (auto V : Reply->value(3).toArray()) gate_.features_ << V.toString();
                }
                auto Bytes = Reply->value(2).toByteArray();
                if (Bytes.size() > Capacity - N) return -1;
                memcpy(Out + N, Bytes.constData(), Bytes.size());
                N += int(Bytes.size());
            }
            return N;
        }
        if (!Accepted() && Event != HcClosed) return -1;
        auto Reply = Bridge::Wait(Submit(Input.toByteArray()));
        if (!Reply || !Reply->value(1).toBool()) return -1;
        if (Event == HcSigned) {
            std::lock_guard Guard(bridge_->mutex_);
            bridge_->sessions_.insert(Id, box_);
            gate_.verified_ = true;
            for (auto V : Reply->value(3).toArray()) gate_.features_ << V.toString();
            gate_.address_ = Reply->value(4).toBool();
            gate_.generation_ = Reply->value(5).toInteger();
        }
        if (Event == HcSubsystem) gate_.channels_.insert(Index, Subject);
        if (Event != HcPairStart && Event != HcTick) return 1;
        auto Bytes = Reply->value(2).toByteArray();
        if (Bytes.size() > Capacity) return -1;
        memcpy(Out, Bytes.constData(), Bytes.size());
        return int(Bytes.size());
    }
};

int callback(void* Context, int Event, int Index, const char* Id, int Length, const char* Subject,
    const char* Input, int Size, char* Out, int Capacity)
{
    return static_cast<Connection*>(Context)->Forward(Event, Index, QByteArray(Id, Length),
        QString::fromLatin1(Subject), {Input, Size}, Out, Capacity);
}

QHostAddress address(const sockaddr_storage& Addr)
{
    if (Addr.ss_family == AF_INET)
        return QHostAddress(ntohl(reinterpret_cast<const sockaddr_in*>(&Addr)->sin_addr.s_addr));
    auto V6 = reinterpret_cast<const sockaddr_in6*>(&Addr);
    QHostAddress Result(V6->sin6_addr.s6_addr);
    if (V6->sin6_scope_id) Result.setScopeId(QString::number(V6->sin6_scope_id));
    return normalized(Result);
}
}

int ListenPeer(const QString& Argument)
{
    if (!restricted()) return 2;
    Bridge B;
    auto& P = B.pipe_;
    P.file_ = Handle(reinterpret_cast<HANDLE>(Argument.toULongLong()));
    ULONG Pid{};
    if (!P.file_ || GetFileType(P.file_.value_) != FILE_TYPE_PIPE
        || !SetHandleInformation(P.file_.value_, HANDLE_FLAG_INHERIT, 0)
        || !GetNamedPipeServerProcessId(P.file_.value_, &Pid)) return 3;
    P.process_ = Handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid));
#if defined(HC_PEER_BROWSE_FIXTURE)
    const QString Parent = "hc_remote_10b_tests.exe";
#elif defined(HC_PEER_FIXTURE)
    const QString Parent = "hc_remote_9b_tests.exe";
#else
    const QString Parent = "HyperCommander.exe";
#endif
    auto Root = QCoreApplication::applicationDirPath();
    const auto Self = ipc::Identity(GetCurrentProcess(), true);
    if (!P.Alive() || Self.split(':').value(3) != "0" || ipc::Identity(P.process_.value_, true) != Self
        || ipc::Image(P.process_.value_).compare(Root + '/' + Parent, Qt::CaseInsensitive)
        || !TrustedFile(Root, Parent)) return 4;
    const auto Api = Engine();
    if (!Api) return 5;
    WSADATA Wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &Wsa)) return 5;
    auto Release = qScopeGuard([] { WSACleanup(); });
    Frame Init{}, Key{};
    if (!P.Send({Kind::Hello, 0, 0, 0, Encode(Capabilities("listener", {}).Fields())})
        || !P.Receive(Init, QDeadlineTimer(5000)) || Init.kind_ != Kind::Welcome
        || !P.Receive(Key, QDeadlineTimer(5000)) || Key.kind_ != Kind::Data || Key.body_.contains('\0')) return 6;
    auto Wipe = qScopeGuard([&] { Frame::Wipe(Key.body_); });
    auto Config = Init.Fields();
    auto Bind = QHostAddress(Config.value(1).toString());
    bool Internet = Config.value(3).toBool();
    sockaddr_storage Addr{};
    int Size = sizeof Addr;
    auto Port = htons(quint16(Config.value(2).toInteger()));
    if (Bind.protocol() == QAbstractSocket::IPv4Protocol) {
        auto& V = reinterpret_cast<sockaddr_in&>(Addr);
        V.sin_family = AF_INET;
        V.sin_port = Port;
        V.sin_addr.s_addr = htonl(Bind.toIPv4Address());
    } else if (Bind.protocol() == QAbstractSocket::IPv6Protocol) {
        auto& V = reinterpret_cast<sockaddr_in6&>(Addr);
        V.sin6_family = AF_INET6;
        V.sin6_port = Port;
        V.sin6_scope_id = Bind.scopeId().toUInt();
        auto Ip = Bind.toIPv6Address();
        memcpy(V.sin6_addr.s6_addr, Ip.c, 16);
    } else return 7;
    SOCKET Listener = socket(Addr.ss_family, SOCK_STREAM, IPPROTO_TCP);
    auto Close = qScopeGuard([&] { closesocket(Listener); });
    DWORD Dual = 0;
    if (Bind == QHostAddress::AnyIPv6 && setsockopt(Listener, IPPROTO_IPV6, IPV6_V6ONLY,
        reinterpret_cast<char*>(&Dual), sizeof Dual)) return 8;
    BOOL Exclusive = TRUE;
    if (Listener == INVALID_SOCKET || setsockopt(Listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
            reinterpret_cast<char*>(&Exclusive), sizeof Exclusive)
        || bind(Listener, reinterpret_cast<sockaddr*>(&Addr), Size) || listen(Listener, 16)
        || getsockname(Listener, reinterpret_cast<sockaddr*>(&Addr), &Size)) return 8;
    auto Actual = ntohs(reinterpret_cast<sockaddr_in*>(&Addr)->sin_port);
    if (!P.Send({Kind::Response, 1, 0, 0, Encode({{1, Actual}})})) return 9;

    B.pump_ = std::jthread([&](std::stop_token Stop) { B.Run(Stop); B.failed_ = true; });
    struct Rate { int failures_ = 0; ULONGLONG until_ = 0; };
    QHash<QString, Rate> Rates;
    std::list<Connection> Active;
    while (P.Alive() && !B.failed_) {
        WSAPOLLFD Poll{Listener, POLLRDNORM, 0};
        if (WSAPoll(&Poll, 1, 500) < 0) break;
        auto Now = GetTickCount64();
        Active.remove_if([&](Connection& C) {
            if (!C.done_) return false;
            if (!C.good_) {
                auto& R = Rates[C.source_];
                if (Now >= R.until_) R = {0, Now + 60000};
                ++R.failures_;
            }
            return true;
        });
        if (!(Poll.revents & POLLRDNORM)) continue;
        Size = sizeof Addr;
        SOCKET Socket = accept(Listener, reinterpret_cast<sockaddr*>(&Addr), &Size);
        if (Socket == INVALID_SOCKET) continue;
        auto Remote = address(Addr);
        auto Source = Remote.toString();
        Size = sizeof Addr;
        Rates.removeIf([&](auto I) { return I.value().until_ <= Now; });
        const auto Same = std::count_if(Active.begin(), Active.end(), [&](const auto& C) { return C.source_ == Source; });
        if (!admit(Active.size(), Same, Rates.value(Source).failures_, Rates.size())
            || getsockname(Socket, reinterpret_cast<sockaddr*>(&Addr), &Size)) {
            closesocket(Socket);
            continue;
        }
        if (!Internet && !local(address(Addr), Remote)) {
            // Pre-auth diagnostic only. Do not start SSH or disclose identity.
            constexpr char LocalOnly[] = "HC-LOCAL-ONLY\r\n";
            send(Socket, LocalOnly, sizeof LocalOnly - 1, 0);
            shutdown(Socket, SD_SEND);
            closesocket(Socket);
            continue;
        }
        auto& C = Active.emplace_back();
        C.bridge_ = &B;
        C.source_ = Source;
        C.thread_ = std::jthread([&C, Api, Socket, &Key] {
            C.good_ = Api->serve(Socket, Key.body_.constData(), callback, &C);
            C.done_ = true;
        });
    }
    return 0;
}
}
