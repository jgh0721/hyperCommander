#include "stdafx.h"
#include "service.hpp"
#include "commonLibs/remote/admin/servicePipe.hpp"
#include "../install/install.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/ipc/identity.hpp"
#include "HyperCommanderUpdater/updateTrust.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <wtsapi32.h>
#include <sddl.h>

namespace hc::remote::admin
{
QString DataRoot()
{
    PWSTR Base{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &Base))) return {};
    auto Result = QDir::fromNativeSeparators(QString::fromWCharArray(Base)) + Folder;
    CoTaskMemFree(Base);
    return Result;
}

QByteArray Policy::EncodePolicy() const
{
    const auto& C = context_;
    if (C.a_.size() != 16 || C.b_.size() != 16 || C.a_ == C.b_ || C.key_.size() != 72 || C.install_.size() != 16
        || C.generation_ <= 0 || C.sid_.isEmpty() || !QDir::isAbsolutePath(product_) || rootId_.size() != 24
        || actions_ <= 0) return {};
    for (int I = 0; I < 31; ++I)
        if ((actions_ & (1 << I)) && !Allowed(I)) return {};
    if (additional_.size() > 63) return {};
    QCborArray Roots;
    for (const auto& R : additional_) {
        if (R.second.size() != 24 || !QDir::isAbsolutePath(R.first)) return {};
        Roots.append(QCborArray{R.first, R.second});
    }
    return Encode({{1, 2}, {2, C.a_}, {3, C.b_}, {4, C.install_}, {5, C.sid_}, {6, C.key_},
        {7, C.generation_}, {8, product_}, {9, root_}, {10, rootId_}, {11, actions_}, {12, Roots}});
}

std::optional<Policy> Policy::Parse(const QByteArray& Bytes)
{
    auto M = Decode(Bytes);
    if (!M) return {};
    auto Field = [&](int I) { return M->value(I).toByteArray(); };
    Policy P{{Field(2), Field(3), Field(4), Field(5), {}, Field(6), M->value(7).toInteger()},
        M->value(8).toString(), M->value(9).toString(), Field(10), int(M->value(11).toInteger())};
    for (auto Entry : M->value(12).toArray()) {
        const auto A = Entry.toArray();
        if (A.size() != 2) return {};
        P.additional_.append({A[0].toString(), A[1].toByteArray()});
    }
    if (P.EncodePolicy() != Bytes) return {};
    return P;
}

void Report(Audit Reason, const QByteArray& Correlation, int Operation, int Count)
{
    auto Log = RegisterEventSourceW(nullptr, Name);
    if (!Log) return;
    auto Number = QString::fromLatin1(Correlation.left(16).toHex()).toStdWString();
    auto Why = std::to_wstring(int(Reason));
    auto Op = std::to_wstring(Operation), Items = std::to_wstring(Count);
    LPCWSTR Strings[] = {Why.c_str(), Number.c_str(), Op.c_str(), Items.c_str()};
    ReportEventW(Log, Reason == Audit::Ok ? EVENTLOG_INFORMATION_TYPE : EVENTLOG_WARNING_TYPE,
        0, 1000 + DWORD(Reason), nullptr, 4, 0, Strings, nullptr);
    DeregisterEventSource(Log);
}

bool MatchCaller(HANDLE Pipe, HANDLE Process, DWORD Pid, DWORD Session)
{
    ULONG Actual{}, PipeSession{};
    DWORD ProcessSession{};
    return Pid && GetNamedPipeClientProcessId(Pipe, &Actual) && Actual == Pid && GetProcessId(Process) == Pid
        && GetNamedPipeClientSessionId(Pipe, &PipeSession) && PipeSession == Session
        && ProcessIdToSessionId(Pid, &ProcessSession) && ProcessSession == Session
        && WaitForSingleObject(Process, 0) == WAIT_TIMEOUT;
}

namespace
{
Handle Stop;
SERVICE_STATUS_HANDLE Status{};
void status(DWORD State, DWORD Error = 0)
{
    SERVICE_STATUS S{SERVICE_WIN32_OWN_PROCESS, State, State == SERVICE_RUNNING ? DWORD(SERVICE_ACCEPT_STOP) : 0,
        Error, 0, 0, 0};
    SetServiceStatus(Status, &S);
}
void WINAPI control(DWORD Code)
{
    if (Code == SERVICE_CONTROL_STOP) {
        status(SERVICE_STOP_PENDING);
        SetEvent(Stop.value_);
    }
}

template<class T> bool tokenInfo(HANDLE H, TOKEN_INFORMATION_CLASS Kind, T& Value)
{
    DWORD Read{};
    return GetTokenInformation(H, Kind, &Value, sizeof Value, &Read);
}

QByteArray sid(HANDLE H)
{
    BYTE Info[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    if (!tokenInfo(H, TokenUser, Info)) return {};
    LPWSTR Text{};
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(Info)->User.Sid, &Text)) return {};
    const auto Value = QString::fromWCharArray(Text).toLatin1();
    LocalFree(Text);
    return Value;
}

Handle adminToken(HANDLE Process, DWORD Session, const QByteArray& Sid)
{
    LPWSTR State{};
    DWORD Length{};
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, Session, WTSConnectState, &State, &Length))
        return Handle();
    const auto Active = Length == sizeof(WTS_CONNECTSTATE_CLASS) &&
        (*reinterpret_cast<WTS_CONNECTSTATE_CLASS*>(State) == WTSActive
            || *reinterpret_cast<WTS_CONNECTSTATE_CLASS*>(State) == WTSDisconnected);
    WTSFreeMemory(State);
    if (!Active) return Handle();
    Handle Login, Caller;
    TOKEN_STATISTICS A{}, B{};
    TOKEN_ELEVATION_TYPE Elevation{};
    TOKEN_LINKED_TOKEN Full{};
    if (!Session || !OpenProcessToken(Process, TOKEN_QUERY, &Caller.value_)
        || !WTSQueryUserToken(Session, &Login.value_) || !tokenInfo(Login.value_, TokenStatistics, A)
        || !tokenInfo(Caller.value_, TokenStatistics, B)
        || memcmp(&A.AuthenticationId, &B.AuthenticationId, sizeof(LUID))
        || sid(Login.value_) != Sid || sid(Caller.value_) != Sid
        || !tokenInfo(Caller.value_, TokenElevationType, Elevation) || Elevation != TokenElevationTypeLimited
        || !tokenInfo(Login.value_, TokenLinkedToken, Full)) return Handle();
    Handle Elevated(Full.LinkedToken);
    DWORD Actual{};
    if (!tokenInfo(Elevated.value_, TokenSessionId, Actual) || Actual != Session || sid(Elevated.value_) != Sid
        || !tokenInfo(Elevated.value_, TokenElevationType, Elevation) || Elevation != TokenElevationTypeFull) return Handle();
    Handle Token;
    if (!DuplicateTokenEx(Elevated.value_, TOKEN_QUERY | TOKEN_IMPERSONATE | TOKEN_DUPLICATE, nullptr, SecurityImpersonation,
        TokenImpersonation, &Token.value_)) return Handle();
    BYTE Admin[SECURITY_MAX_SID_SIZE]{};
    DWORD Size = sizeof Admin;
    BOOL Member{};
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Admin, &Size)
        || !CheckTokenMembership(Token.value_, Admin, &Member) || !Member) return Handle();
    return Token;
}

bool transfer(HANDLE Pipe, QByteArray& Bytes, bool Send)
{
    Handle Event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!Event) return false;
    OVERLAPPED Op{};
    Op.hEvent = Event.value_;
    if (!Send) Bytes.resize(MaxBody);
    DWORD Count{};
    bool Ok = Send ? WriteFile(Pipe, Bytes.constData(), DWORD(Bytes.size()), &Count, &Op)
                   : ReadFile(Pipe, Bytes.data(), DWORD(Bytes.size()), &Count, &Op);
    if (!Ok && GetLastError() == ERROR_IO_PENDING) {
        HANDLE Events[]{Stop.value_, Event.value_};
        if (WaitForMultipleObjects(2, Events, FALSE, 10000) != WAIT_OBJECT_0 + 1) {
            CancelIoEx(Pipe, &Op);
            GetOverlappedResult(Pipe, &Op, &Count, TRUE);
            return false;
        }
        Ok = GetOverlappedResult(Pipe, &Op, &Count, FALSE);
    }
    if (!Send) Bytes.resize(Count);
    return Ok && Count && Count == Bytes.size();
}

bool trusted(const Policy& P, HANDLE Process, bool Upgrade)
{
    const auto File = P.product_ + '/' + Client;
    if (ipc::Image(Process).compare(File, Qt::CaseInsensitive) || !TrustedFile(P.product_, Client)) return false;
#ifndef HC_ADMIN_VM_FIXTURE
    try {
        const auto Native = QDir::toNativeSeparators(File).toStdWString();
        update::VerifyProductSignature(Native, Client);
        if (!Upgrade) update::VerifyImageVersion(Native, HC_ADMIN_VERSION);
    } catch (...) { return false; }
#endif
    return true;
}

Audit handle(HANDLE Pipe, Ledger& Store, QHash<QByteArray, Context>& Registered, QByteArray& Reply, QByteArray& Upgrade,
    Workers& Pool, const QByteArray& Id, int& Op, int& Count, bool& Poll)
{
    QByteArray Bytes;
    ULONG Pid{}, Session{};
    if (!GetNamedPipeClientProcessId(Pipe, &Pid) || !GetNamedPipeClientSessionId(Pipe, &Session)) return Audit::Caller;
    Handle Process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid));
    if (!Process || !MatchCaller(Pipe, Process.value_, Pid, Session) || !transfer(Pipe, Bytes, false)) return Audit::Caller;
    auto M = Decode(Bytes);
    if (!M || M->size() != 6 || M->value(1) != QCborValue(1) || M->value(2).toInteger() != Pid
        || M->value(3).toByteArray().size() != 16) return Audit::Protocol;
    auto Peer = M->value(3).toByteArray();
    if (M->value(4).toInteger() < 1 || M->value(4).toInteger() > 6
        || !M->value(5).isByteArray() || !M->value(6).isByteArray()) return Audit::Protocol;
    auto Action = Verb(M->value(4).toInteger());
    Poll = Action == Verb::Poll;
    QFile File(DataRoot() + '/' + QString::fromLatin1(Peer.toHex()) + ".policy");
    if (!File.open(QIODevice::ReadOnly) || File.size() > 65536) return Audit::Registration;
    auto P = Policy::Parse(File.readAll());
    File.close();
    if (!P || P->context_.a_ != Peer) return Audit::Registration;
    auto& C = P->context_;
    C.logon_ = ipc::Identity(Process.value_, true);
    if (C.logon_.isEmpty() || C.logon_.split(':').first() != C.sid_ || !trusted(*P, Process.value_, Action == Verb::Update)) return Audit::Caller;
    if (Action == Verb::Revoke) {
        Pool.Revoke(Peer);
        Store.Revoke(Peer);
        Registered.remove(Peer);
        return File.remove() ? Audit::Ok : Audit::Registration;
    }
    auto Token = adminToken(Process.value_, Session, C.sid_);
    if (!Token || !MatchCaller(Pipe, Process.value_, Pid, Session)) return Audit::Session;
    if (Action == Verb::Update) {
        Upgrade = Peer;
        return Audit::Ok;
    }
    if (Registered.value(Peer) != C) {
        Pool.Revoke(Peer);
        Store.Register(C);
        Registered.insert(Peer, C);
    }
    const auto Body = M->value(5).toByteArray();
    if (Action == Verb::Poll || Action == Verb::Cancel) {
        Reply = Pool.Poll(C, Body, Action == Verb::Cancel);
        return Reply.isEmpty() ? Audit::Operation : Audit::Ok;
    }
    const bool Execute = Action == Verb::Execute;
    if (!Execute && Action != Verb::Issue) return Audit::Protocol;
    auto Value = Execute ? Challenge::Parse(Body) : std::nullopt;
    auto Request = Execute ? (Value ? std::optional<Job>(Value->job_) : std::nullopt) : Job::Parse(Body);
    if (!Request || !Allowed(Request->action_)) return Audit::Operation;
    Op = Request->action_;
    Count = int(Request->items_.size());
    if (Execute && Store.Consume(C, {Body, M->value(6).toByteArray()}, GetTickCount64()) != Result::Accepted)
        return Audit::Approval;
    if (WaitForSingleObject(Stop.value_, 0) != WAIT_TIMEOUT) return Audit::Stopped;
    if (Execute && (!Value || GetTickCount64() >= quint64(Value->issued_) + 120000))
        return Audit::Approval;
    if (Execute) {
        if (!Pool.Start(Token.value_, *P, {Body, M->value(6).toByteArray()}, Id)) return Audit::Operation;
        Reply = Id;
        return Audit::Ok;
    }
    if (!SetThreadToken(nullptr, Token.value_)) return Audit::Session;
    {
        auto Revert = qScopeGuard([] { if (!RevertToSelf()) RaiseFailFastException(nullptr, nullptr, 0); });
        if (!Inspect(*P, *Request, false)) return Audit::File;
    }
    if (!Execute) {
        auto Challenge = Store.Issue(C, *Request, GetTickCount64());
        if (!Challenge) return Audit::Approval;
        Reply = Challenge->Body();
    }
    return Audit::Ok;
}

void WINAPI run(DWORD, LPWSTR*)
{
    Stop = Handle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Status = RegisterServiceCtrlHandlerW(Name, control);
    if (!Status) return;
    if (!Stop || DataRoot().isEmpty()) return status(SERVICE_STOPPED, ERROR_INVALID_HANDLE);
    SECURITY_ATTRIBUTES Sa{sizeof Sa};
    // Interactive clients can read/write data, never create additional pipe instances.
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(PipeSecurity,
        SDDL_REVISION_1, &Sa.lpSecurityDescriptor, nullptr)) return status(SERVICE_STOPPED, ERROR_ACCESS_DENIED);
    auto Free = qScopeGuard([&] { LocalFree(Sa.lpSecurityDescriptor); });
    Handle Pipe(CreateNamedPipeW(PipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, MaxBody, MaxBody, 0, &Sa));
    Handle Ready(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!Pipe || !Ready) return status(SERVICE_STOPPED, ERROR_OPEN_FAILED);
    Ledger Store(DataRoot() + "/ledger");
    if (!Store.Ready()) return status(SERVICE_STOPPED, ERROR_OPEN_FAILED);
    QHash<QByteArray, Context> Registered;
    Workers Pool;
    Denials Repeated;
    status(SERVICE_RUNNING);
    while (WaitForSingleObject(Stop.value_, 0) == WAIT_TIMEOUT) {
        OVERLAPPED Op{};
        ResetEvent(Ready.value_);
        Op.hEvent = Ready.value_;
        if (!ConnectNamedPipe(Pipe.value_, &Op)) {
            const auto Error = GetLastError();
            if (Error == ERROR_IO_PENDING) {
                HANDLE Events[]{Stop.value_, Ready.value_};
                DWORD Count{};
                if (WaitForMultipleObjects(2, Events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
                    CancelIoEx(Pipe.value_, &Op);
                    GetOverlappedResult(Pipe.value_, &Op, &Count, TRUE);
                    break;
                }
                if (!GetOverlappedResult(Pipe.value_, &Op, &Count, FALSE)) break;
            } else if (Error != ERROR_PIPE_CONNECTED) break;
        }
        const auto Id = QUuid::createUuid().toRfc4122();
        QByteArray Body, Upgrade;
        int Operation = -1, Count = 0;
        bool Poll = false;
        const auto Reason = handle(Pipe.value_, Store, Registered, Body, Upgrade, Pool, Id, Operation, Count, Poll);
        if (Reason != Audit::Ok) {
            if (auto Total = Repeated.Record(int(Reason), GetTickCount64())) Report(Reason, Id, Operation, Total);
        } else if (!Poll) Report(Reason, Id, Operation, Count);
        QByteArray Reply = Encode({{1, int(Reason)}, {2, Body}, {3, Id}});
        // Wait for a bounded receipt before disconnect so Windows cannot discard the reply.
        const bool Received = transfer(Pipe.value_, Reply, true) && transfer(Pipe.value_, Reply, false);
        DisconnectNamedPipe(Pipe.value_);
        if (Received && !Upgrade.isEmpty() && !StartUpdate(Upgrade)) Report(Audit::UpdateFailed, Id);
    }
    status(SERVICE_STOPPED);
}
}

int Dispatch()
{
    SERVICE_TABLE_ENTRYW Table[]{{const_cast<LPWSTR>(Name), run}, {}};
    return StartServiceCtrlDispatcherW(Table) ? 0 : int(GetLastError());
}
}
