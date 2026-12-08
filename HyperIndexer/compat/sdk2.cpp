#include "stdafx.h"
#include "sdk2.hpp"
#include "UniqueLibs/indexStartup.hpp"
#include <QScopeGuard>

namespace hc::index::compat
{
    namespace
    {
        constexpr DWORD MaxReply = 32u << 20;
        struct Request {
            HWND reply_;
            DWORD message_, flags_, start_, count_, fields_, sort_;
            bool list2_;
            QString text_;
        };
        using Handle = std::shared_ptr<void>;

        std::wstring WindowClass(const QString& Instance)
        {
            return (Instance.isEmpty() ? QStringLiteral("EVERYTHING_TASKBAR_NOTIFICATION") :
                QStringLiteral("EVERYTHING_TASKBAR_NOTIFICATION_(%1)").arg(Instance)).toStdWString();
        }

        // EVERYTHING_IPC_QUERYW(dwData 2) 또는 EVERYTHING_IPC_QUERY2W(dwData 18). 사용자 모드 창과
        // 서비스의 RelaySdk2가 같은 검사를 거친다.
        std::optional<Request> Parse(quint32 Kind, const void* Data, DWORD Size)
        {
            const bool V2 = Kind == 18;
            if (!V2 && Kind != 2) return std::nullopt;
            const DWORD Header = V2 ? 28 : 20;
            if (!Data || Size < Header + 2 || Size > Header + 8194 || Size % 2) return std::nullopt;
            DWORD D[7]{};
            memcpy(D, Data, Header);
            auto Term = QString::fromUtf16(reinterpret_cast<const char16_t*>(static_cast<const char*>(Data) + Header), (Size - Header) / 2);
            if (!Term.endsWith(QChar::Null)) return std::nullopt;
            Term.chop(1);
            if (Term.contains(QChar::Null)) return std::nullopt;
            return Request{reinterpret_cast<HWND>(quintptr(D[0])), D[1], D[2], D[3], D[4], D[5], V2 ? D[6] : 1, V2, std::move(Term)};
        }

        bool Logon(HANDLE Process, TOKEN_STATISTICS& Stats, bool CheckRecipient)
        {
            HANDLE Raw = nullptr;
            if (!OpenProcessToken(Process, TOKEN_QUERY, &Raw)) return false;
            Handle Token(Raw, CloseHandle);
            DWORD Size = 0, Container = 0;
            if (CheckRecipient) {
                if (IsTokenRestricted(Raw) || !GetTokenInformation(Raw, TokenIsAppContainer, &Container, sizeof(Container), &Size) || Container) return false;
                alignas(void*) BYTE Label[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE]{};
                if (!GetTokenInformation(Raw, TokenIntegrityLevel, Label, sizeof(Label), &Size)) return false;
                const auto Sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(Label)->Label.Sid;
                if (!IsValidSid(Sid) || !*GetSidSubAuthorityCount(Sid) ||
                    *GetSidSubAuthority(Sid, *GetSidSubAuthorityCount(Sid) - 1) < SECURITY_MANDATORY_MEDIUM_RID) return false;
            }
            return GetTokenInformation(Raw, TokenStatistics, &Stats, sizeof(Stats), &Size);
        }
        // 사용자 모드 색인은 그 사용자의 것이라 같은 로그온 세션에만 답한다(SameLogon). 서비스 중계는
        // 실제 Everything처럼 그 데스크톱의 다른 계정·승격 프로세스에도 답한다. 어느 쪽이든 낮은 무결성·
        // AppContainer·제한 토큰 프로세스의 응답 창에는 보내지 않는다.
        Handle Recipient(HWND W, bool SameLogon)
        {
            DWORD Pid = 0;
            if (!GetWindowThreadProcessId(W, &Pid) || !Pid) return {};
            const auto Raw = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid);
            if (!Raw) return {};
            Handle Process(Raw, CloseHandle);
            TOKEN_STATISTICS Own{}, Peer{};
            if (!Logon(Raw, Peer, true)) return {};
            if (SameLogon && (!Logon(GetCurrentProcess(), Own, false)
                || Own.AuthenticationId.LowPart != Peer.AuthenticationId.LowPart || Own.AuthenticationId.HighPart != Peer.AuthenticationId.HighPart)) return {};
            return Process;
        }
        void Text(QByteArray& Bytes, QStringView Value, bool WithLength)
        {
            if (WithLength) wire::Append(Bytes, quint32(Value.size()));
            Bytes.append(reinterpret_cast<const char*>(Value.utf16()), Value.size() * 2);
            wire::Append(Bytes, quint16(0));
        }
        QByteArray Reply(IndexCatalog& Catalog, const Request& Q, const std::atomic_bool& Stop)
        {
            Sort S;
            quint32 Applied = 1;
            constexpr int Keys[]{0, 1, 2, 3, -1, -1, 5, 8};
            if (Q.sort_ >= 1 && Q.sort_ <= 16 && Keys[(Q.sort_ - 1) / 2] >= 0) {
                S.property_ = Keys[(Q.sort_ - 1) / 2];
                S.descending_ = !(Q.sort_ % 2);
                S.foldersFirst_ = !S.descending_;
                Applied = Q.sort_;
            }
            ResultSnapshot Snapshot;
            if (!Snapshot.Build(Catalog, Q.text_, Q.flags_, S, Stop, {})) Snapshot = {};
            const quint32 Total = quint32(Snapshot.Total());
            const auto Count = std::min<quint32>(Q.count_, Total - std::min<quint32>(Q.start_, Total));
            const auto Fields = Q.fields_ & 0x15f;
            const qsizetype Header = Q.list2_ ? 20 : 28, Stride = Q.list2_ ? 8 : 12;
            if (Count > (MaxReply - Header) / Stride) return {};
            if (Count && !Snapshot.PreparePage(quint64(Q.start_) + Count, Stop)) return {};
            QByteArray Out(Header + Count * Stride, 0);
            DWORD Folders = 0;
            for (quint32 I = 0; I < Count; ++I) {
                if (Stop) return {};
                const auto R = Snapshot.Row(Q.start_ + I);
                DWORD Item[]{DWORD(bool(R.attributes_ & FILE_ATTRIBUTE_DIRECTORY)), DWORD(Out.size()), 0};
                Folders += Item[0];
                const auto Name = order::Leaf(R.path_);
                const auto Parent = QDir::toNativeSeparators(order::Directory(R.path_).toString());
                if (!Q.list2_ || (Fields & 1)) Text(Out, Name, Q.list2_);
                Item[2] = DWORD(Out.size());
                if (!Q.list2_ || (Fields & 2)) Text(Out, Parent, Q.list2_);
                if (Q.list2_) {
                    if (Fields & 4) Text(Out, QDir::toNativeSeparators(R.path_), true);
                    if (Fields & 8) Text(Out, ResultSnapshot::Extension(R), true);
                    if (Fields & 16) wire::Append(Out, R.size_);
                    if (Fields & 64) wire::Append(Out, R.modified_);
                    if (Fields & 256) wire::Append(Out, R.attributes_);
                }
                if (Out.size() > MaxReply) return {};
                memcpy(Out.data() + Header + I * Stride, Item, Stride);
            }
            if (Q.list2_) {
                const DWORD H[]{Total, Count, Q.start_, Fields, Applied};
                memcpy(Out.data(), H, sizeof(H));
            } else {
                const auto AllFolders = DWORD(Snapshot.Folders());
                const DWORD H[]{AllFolders, Total - AllFolders, Total, Folders, Count - Folders, Count, Q.start_};
                memcpy(Out.data(), H, sizeof(H));
            }
            return Out;
        }
    }

    QByteArray AnswerSdk2Relay(IndexCatalog& Catalog, QByteArrayView Payload, const std::atomic_bool& Stop)
    {
        quint32 Kind = 0;
        if (!wire::Take(Payload, Kind)) return {};
        const auto Q = Parse(Kind, Payload.data(), DWORD(Payload.size()));
        if (!Q) return {};
        return Reply(Catalog, *Q, Stop);
    }

    bool Sdk2::enqueue(const COPYDATASTRUCT& Data)
    {
        if (pending_ >= 32 || Data.dwData > UINT32_MAX) return false;
        const auto Kind = quint32(Data.dwData);
        auto Q = Parse(Kind, Data.lpData, Data.cbData);
        if (!Q) return false;
        const auto Process = Recipient(Q->reply_, catalog_ != nullptr);
        if (!Process) return false;
        // The relay forwards the validated bytes unchanged; the service parses them again.
        QByteArray Raw;
        if (relay_) Raw = QByteArray(static_cast<const char*>(Data.lpData), qsizetype(Data.cbData));
        ++pending_;
        pool_.start([this, Process, Kind, Q = std::move(*Q), Raw = std::move(Raw)] {
            const auto Finish = qScopeGuard([this] { --pending_; });
            auto Bytes = relay_ ? relay_(Kind, Raw) : Reply(*catalog_, Q, stop_);
            DWORD Pid = 0;
            if (Bytes.isEmpty() || stop_ || WaitForSingleObject(Process.get(), 0) != WAIT_TIMEOUT ||
                !GetWindowThreadProcessId(Q.reply_, &Pid) || Pid != GetProcessId(Process.get())) return;
            COPYDATASTRUCT Data{Q.message_, DWORD(Bytes.size()), Bytes.data()};
            SendMessageTimeoutW(Q.reply_, WM_COPYDATA, reinterpret_cast<WPARAM>(window_), reinterpret_cast<LPARAM>(&Data),
                SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 3000, nullptr);
        });
        return true;
    }
    LRESULT CALLBACK Sdk2::WindowProc(HWND Window, UINT Message, WPARAM Word, LPARAM Param)
    {
        if (Message == WM_NCCREATE) SetWindowLongPtrW(Window, GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(Param)->lpCreateParams));
        auto* Self = reinterpret_cast<Sdk2*>(GetWindowLongPtrW(Window, GWLP_USERDATA));
        if (Self && Message == WM_COPYDATA && Param) return Self->enqueue(*reinterpret_cast<const COPYDATASTRUCT*>(Param));
        if (Message == WM_CLOSE) return 0;
        if (Message == WM_USER) {
            switch (Word) {
            case 0: case 2: case 401: return 1;
            case 1: return 4;
            case 3: return 1026;
            case 5: return 2;
            case 410: return Param == 1;
            case 411: return Param == 1 || Param == 2 || Param == 4 || Param == 6;
            default: return 0;
            }
        }
        return DefWindowProcW(Window, Message, Word, Param);
    }
    bool Sdk2::Start(const QString& Instance)
    {
        // 승격된 프로세스는 사용자 색인을 열지 않는다. 중계 창은 색인을 읽지 않으므로 이 제한이 없다.
        if (catalog_ && !UserCanLaunch()) return false;
        class_ = WindowClass(Instance);
        if (FindWindowW(class_.c_str(), nullptr)) return false;
        WNDCLASSW Class{};
        Class.hInstance = GetModuleHandleW(nullptr); Class.lpfnWndProc = WindowProc; Class.lpszClassName = class_.c_str();
        if (!RegisterClassW(&Class)) return false;
        window_ = CreateWindowExW(0, class_.c_str(), L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, Class.hInstance, this);
        if (!window_) UnregisterClassW(class_.c_str(), Class.hInstance);
        return window_ != nullptr;
    }
    Sdk2::~Sdk2()
    {
        stop_ = true;
        pool_.clear();
        pool_.waitForDone();
        if (window_) {
            DestroyWindow(window_);
            UnregisterClassW(class_.c_str(), GetModuleHandleW(nullptr));
        }
    }

    int RunBridge(const QString& Instance)
    {
        // 서비스가 이 세션 사용자의 토큰으로 띄운다. 색인 파일은 읽지 않고, 질의를 서비스의 네이티브 파이프로
        // 넘긴다. 서비스는 자신이 띄운 프로세스(PID·이미지·세션)인지 확인한 뒤에만 답한다.
        if (FindWindowW(WindowClass(Instance).c_str(), nullptr)) return BridgeNameInUse;
        Sdk2 Window([](quint32 Kind, const QByteArray& Request) {
            QByteArray Payload;
            wire::Append(Payload, Kind);
            Payload += Request;
            return IndexClient(QStringLiteral("HyperCommander.Index"))
                .RequestStream(Message::RelaySdk2, Payload, 30000, qsizetype(MaxReply)).value_or(QByteArray{});
        });
        if (!Window.Start(Instance)) return BridgeNameInUse;
        return QCoreApplication::exec();
    }
}
