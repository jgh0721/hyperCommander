#pragma once
#include <atomic>
#include <ws2tcpip.h>

namespace
{
    struct Signal
    {
        HANDLE event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~Signal()
        {
            if (event_)
                CloseHandle(event_);
        }
    };
    struct Socket : Signal
    {
        SOCKET fd_ = INVALID_SOCKET;
        ~Socket()
        {
            if (fd_ != INVALID_SOCKET)
                closesocket(fd_);
        }
        bool watch() { return event_ && !WSAEventSelect(fd_, event_, FD_READ | FD_WRITE | FD_CLOSE); }
    };
    // The completion routine can outlive cancellation. Own all resolver output
    // independently from the session until both parties have released it.
    struct Resolution : OVERLAPPED
    {
        std::atomic_int refs_{2};
        Signal done_;
        PADDRINFOEXW list_ = nullptr;
        ADDRINFOEXW hints_{};
        std::wstring host_, port_;
        DWORD result_ = 0;
        Resolution() : OVERLAPPED{} {}
        ~Resolution()
        {
            if (list_)
                FreeAddrInfoExW(list_);
        }
        void drop()
        {
            if (!--refs_)
                delete this;
        }
        static void CALLBACK complete(DWORD Error, DWORD, OVERLAPPED *O)
        {
            auto R = static_cast<Resolution *>(O);
            R->result_ = Error;
            SetEvent(R->done_.event_);
            R->drop();
        }
    };
    DWORD budget(const HcSshCallbacks *C, ULONGLONG End)
    {
        auto Now = GetTickCount64();
        return DWORD(
            std::min<ULONGLONG>(End > Now ? End - Now : 0, C->remaining ? std::max(0, C->remaining(C->context)) : INFINITE));
    }
    // Found tells a wrong name from a server that does not answer.
    bool dial(Socket &Out, const std::string &Host, unsigned Port, std::string &Address, const HcSshCallbacks *C,
              bool *Found = nullptr)
    {
        auto End = GetTickCount64() + 15000;
        std::unique_ptr<Resolution, void (*)(Resolution *)> R(new Resolution, [](Resolution *P) { P->drop(); });
        R->host_.resize(Host.size());
        int N = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Host.data(), int(Host.size()), R->host_.data(),
                                    int(Host.size()));
        if (!N || !R->done_.event_)
        {
            R->drop();
            return false;
        }
        R->host_.resize(N);
        R->port_ = std::to_wstring(Port);
        R->hints_.ai_socktype = SOCK_STREAM;
        R->hints_.ai_protocol = IPPROTO_TCP;
        HANDLE Cancel = nullptr;
        auto Code = GetAddrInfoExW(R->host_.c_str(), R->port_.c_str(), NS_DNS, nullptr, &R->hints_, &R->list_, nullptr,
                                   R.get(), Resolution::complete, &Cancel);
        if (Code == WSA_IO_PENDING)
        {
            HANDLE H[]{R->done_.event_, C->wake};
            if (WaitForMultipleObjects(C->wake ? 2 : 1, H, FALSE, budget(C, End)) != WAIT_OBJECT_0)
            {
                if (Cancel)
                    GetAddrInfoExCancel(&Cancel);
                return false;
            }
            if (R->result_)
                return false;
        }
        else
        {
            R->drop();
            if (Code)
                return false;
        }
        std::vector<PADDRINFOEXW> V[2];
        for (auto I = R->list_; I; I = I->ai_next)
            if (I->ai_family == AF_INET || I->ai_family == AF_INET6)
                V[I->ai_family == AF_INET].push_back(I);
        if (Found)
            *Found = !V[0].empty() || !V[1].empty();
        struct Attempt : Socket
        {
            PADDRINFOEXW info_;
        };
        std::vector<std::unique_ptr<Attempt>> Active;
        auto select = [&](Attempt &A) {
            char Ip[NI_MAXHOST]{};
            if (getnameinfo(A.info_->ai_addr, int(A.info_->ai_addrlen), Ip, sizeof Ip, nullptr, 0, NI_NUMERICHOST))
                return false;
            Address = Ip;
            Out.fd_ = std::exchange(A.fd_, INVALID_SOCKET);
            BOOL On = TRUE;
            setsockopt(Out.fd_, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char *>(&On), sizeof On);
            return !WSAEventSelect(Out.fd_, nullptr, 0);
        };
        int Family = 0;
        ULONGLONG Next = 0;
        while (!C->cancelled(C->context) && budget(C, End))
        {
            bool More = !V[0].empty() || !V[1].empty();
            auto Now = GetTickCount64();
            if (More && (Active.empty() || Now >= Next) && Active.size() < 62)
            {
                if (V[Family].empty())
                    Family ^= 1;
                auto &List = V[Family];
                Family ^= 1;
                auto I = List.front();
                List.erase(List.begin());
                auto A = std::make_unique<Attempt>();
                A->info_ = I;
                A->fd_ = socket(I->ai_family, SOCK_STREAM, IPPROTO_TCP);
                if (A->fd_ == INVALID_SOCKET || WSAEventSelect(A->fd_, A->event_, FD_CONNECT | FD_CLOSE))
                    continue;
                if (!::connect(A->fd_, I->ai_addr, int(I->ai_addrlen)))
                    return select(*A);
                if (WSAGetLastError() != WSAEWOULDBLOCK)
                    continue;
                Active.push_back(std::move(A));
                Next = Now + 250;
                continue;
            }
            if (Active.empty())
                return false;
            HANDLE Wait[64];
            DWORD Count = 0;
            for (auto &A : Active)
                Wait[Count++] = A->event_;
            if (C->wake)
                Wait[Count++] = C->wake;
            auto W = WaitForMultipleObjects(Count, Wait, FALSE,
                                            budget(C, More && Active.size() < 62 ? std::min(Next, End) : End));
            if (W == WAIT_TIMEOUT)
                continue;
            if (W >= Active.size())
                return false;
            auto &A = *Active[W];
            WSANETWORKEVENTS Events{};
            if (!WSAEnumNetworkEvents(A.fd_, A.event_, &Events) && (Events.lNetworkEvents & FD_CONNECT) &&
                !Events.iErrorCode[FD_CONNECT_BIT])
                return select(A);
            Active.erase(Active.begin() + W);
        }
        return false;
    }
} // namespace
