#include "stdafx.h"
#include "service.hpp"
#include "../install/install.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/ipc/identity.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <thread>
#include <userenv.h>

namespace hc::remote::admin
{
namespace
{
std::wstring endpoint(const QString& Id)
{
    return (QString::fromWCharArray(PipeName) + ".job." + Id).toStdWString();
}

bool exchange(HANDLE Pipe, QByteArray& Data, bool Send, std::stop_token Stop = {}, HANDLE Child = nullptr)
{
    Handle Done(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!Done) return false;
    OVERLAPPED Op{};
    Op.hEvent = Done.value_;
    DWORD Size{};
    if (!Send) Data.resize(MaxBody);
    BOOL Ok = Send ? WriteFile(Pipe, Data.constData(), DWORD(Data.size()), &Size, &Op)
        : ReadFile(Pipe, Data.data(), DWORD(Data.size()), &Size, &Op);
    if (!Ok && GetLastError() == ERROR_IO_PENDING) {
        std::stop_callback Cancel(Stop, [&] { CancelIoEx(Pipe, &Op); });
        HANDLE Events[]{Done.value_, Child};
        // stop_callback completes the overlapped operation on cancellation.
        if (WaitForMultipleObjects(Child ? 2 : 1, Events, FALSE, Child ? INFINITE : 30000) != WAIT_OBJECT_0)
            CancelIoEx(Pipe, &Op);
        Ok = GetOverlappedResult(Pipe, &Op, &Size, TRUE);
    }
    if (!Send) Data.resize(Size);
    return Ok && Size && Size == Data.size();
}

bool servicePid(ULONG Pid)
{
    auto Manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!Manager) return false;
    auto Service = OpenServiceW(Manager, Name, SERVICE_QUERY_STATUS);
    CloseServiceHandle(Manager);
    if (!Service) return false;
    SERVICE_STATUS_PROCESS Info{};
    DWORD Bytes{};
    auto Ok = QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&Info), sizeof Info, &Bytes);
    CloseServiceHandle(Service);
    return Ok && Info.dwCurrentState == SERVICE_RUNNING && Pid && Info.dwProcessId == Pid;
}
}

int ApprovedJob(const QString& Id)
{
    if (!IsElevated() || QUuid(Id).isNull()
        || !QCoreApplication::applicationDirPath().startsWith(ProgramRoot() + '/', Qt::CaseInsensitive)) return 1;
    Handle Pipe(CreateFileW(endpoint(Id).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
    ULONG Pid{};
    DWORD Mode = PIPE_READMODE_MESSAGE;
    QByteArray Packet;
    if (!Pipe || !GetNamedPipeServerProcessId(Pipe.value_, &Pid) || !servicePid(Pid)
        || !SetNamedPipeHandleState(Pipe.value_, &Mode, nullptr, nullptr) || !exchange(Pipe.value_, Packet, false)) return 2;
    auto M = Decode(Packet);
    if (!M || M->value(1).toString() != Id || M->value(2).toByteArray() != ipc::Identity(GetCurrentProcess(), true)) return 3;
    auto P = Policy::Parse(M->value(3).toByteArray());
    Signed Approval{M->value(4).toByteArray(), M->value(5).toByteArray()};
    auto Value = Challenge::Parse(Approval.body_);
    if (!P || !Value || !Approval.Verify(P->context_.key_) || P->context_.sid_ != M->value(2).toByteArray().split(':').first()
        || GetTickCount64() - quint64(Value->issued_) >= 120000) return 4;
    P->context_.logon_ = M->value(6).toByteArray();
    if (P->context_ != Value->context_) return 5;
    ULONGLONG Last = 0;
    std::mutex Channel;
    std::atomic_bool Cancelled = false;
    auto Progress = [&](int Index, qint64 Bytes, int Result, const QByteArray&) {
        std::lock_guard Guard(Channel);
        if (Cancelled) return false;
        if (!Result && Last && GetTickCount64() - Last < 100) return true;
        Last = GetTickCount64();
        auto Frame = Encode({{1, Index}, {2, Bytes}, {3, Result}});
        return exchange(Pipe.value_, Frame, true) && exchange(Pipe.value_, Frame, false) && Frame == "1";
    };
    Handle Finished(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!Finished) return 5;
    std::jthread Heartbeat([&](std::stop_token Stop) {
        while (WaitForSingleObject(Finished.value_, 5000) == WAIT_TIMEOUT) {
            std::lock_guard Guard(Channel);
            auto Pulse = Encode({{1, -2}, {2, 0}, {3, 0}});
            if (!exchange(Pipe.value_, Pulse, true, Stop) || !exchange(Pipe.value_, Pulse, false, Stop) || Pulse != "1") {
                Cancelled = true;
                break;
            }
        }
    });
    auto End = qScopeGuard([&] { SetEvent(Finished.value_); });
#ifdef HC_ADMIN_VM_FIXTURE
    // Simulate one blocking file-system call with no progress callbacks.
    if (Value->job_.items_.size() == 1 && Value->job_.items_.front().target_ == QStringList{"approved", "long-copy"})
        Sleep(33000);
    if (Value->job_.items_.size() == 1 && Value->job_.items_.front().target_ == QStringList{"cancelled"})
        Sleep(800);
#endif
    const bool Ok = Inspect(*P, Value->job_, true, Progress);
    SetEvent(Finished.value_);
    Heartbeat.join();
    Progress(-1, 0, Ok ? 1 : -1, {});
    return Ok ? 0 : 6;
}

struct Workers::State
{
    Context context_;
    QByteArray id_;
    std::mutex mutex_;
    std::atomic_bool cancel_ = false, done_ = false;
    int index_ = 0, result_ = 0;
    qint64 bytes_ = 0;
    QCborArray items_;
    std::jthread thread_;

    bool Run(HANDLE Token, const Policy& P, const Signed& Approval, std::stop_token Stop)
    {
        Handle Primary, Job(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
        Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        Limits.BasicLimitInformation.ActiveProcessLimit = 1;
        SECURITY_ATTRIBUTES Sa{sizeof Sa};
        if (!Job || !SetInformationJobObject(Job.value_, JobObjectExtendedLimitInformation, &Limits, sizeof Limits)
            || !DuplicateTokenEx(Token, TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, &Primary.value_)
            || !ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GRGW;;;BA)",
                SDDL_REVISION_1, &Sa.lpSecurityDescriptor, nullptr)) return false;
        auto Free = qScopeGuard([&] { LocalFree(Sa.lpSecurityDescriptor); });
        const auto Id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        Handle Pipe(CreateNamedPipeW(endpoint(Id).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, MaxBody, 4096, 0, &Sa));
        Handle Ready(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!Pipe || !Ready) return false;
        const auto File = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
        const auto Dir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath()).toStdWString();
        auto Command = L"\"" + File + L"\" --approved-job " + Id.toStdWString();
        STARTUPINFOW Info{sizeof Info};
        wchar_t Desktop[] = L"winsta0\\default";
        Info.lpDesktop = Desktop;
        void* Environment = nullptr;
        if (!CreateEnvironmentBlock(&Environment, Primary.value_, FALSE)) return false;
        auto Release = qScopeGuard([&] { DestroyEnvironmentBlock(Environment); });
        Info.dwFlags = STARTF_USESHOWWINDOW;
        Info.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION Child{};
        // Session zero cannot inherit handles into the interactive session.
        if (!CreateProcessAsUserW(Primary.value_, File.c_str(), Command.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, Environment, Dir.c_str(), &Info, &Child)) return false;
        Handle Process(Child.hProcess), Thread(Child.hThread);
        if (!AssignProcessToJobObject(Job.value_, Process.value_)) {
            TerminateProcess(Process.value_, ERROR_ACCESS_DENIED);
            return false;
        }
        auto Identity = ipc::Identity(Process.value_, true);
        if (Identity.isEmpty() || ResumeThread(Thread.value_) == DWORD(-1)) return false;
        OVERLAPPED Op{};
        Op.hEvent = Ready.value_;
        if (!ConnectNamedPipe(Pipe.value_, &Op)) {
            const auto Error = GetLastError();
            if (Error == ERROR_IO_PENDING) {
                DWORD Size{};
                if (WaitForSingleObject(Ready.value_, 5000) != WAIT_OBJECT_0) CancelIoEx(Pipe.value_, &Op);
                if (!GetOverlappedResult(Pipe.value_, &Op, &Size, TRUE)) return false;
            } else if (Error != ERROR_PIPE_CONNECTED) return false;
        }
        ULONG Pid{};
        if (!GetNamedPipeClientProcessId(Pipe.value_, &Pid) || Pid != Child.dwProcessId
            || WaitForSingleObject(Process.value_, 0) != WAIT_TIMEOUT || Identity != ipc::Identity(Process.value_, true)) return false;
        auto Packet = Encode({{1, Id}, {2, Identity}, {3, P.EncodePolicy()}, {4, Approval.body_},
            {5, Approval.signature_}, {6, P.context_.logon_}});
        if (cancel_ || !exchange(Pipe.value_, Packet, true, Stop)) return false;
        while (!Stop.stop_requested() && exchange(Pipe.value_, Packet, false, Stop, Process.value_)) {
            auto M = Decode(Packet);
            if (!M) break;
            int Index = int(M->value(1).toInteger(-2)), Result = int(M->value(3).toInteger());
            if (Index >= 0) {
                std::lock_guard Guard(mutex_);
                index_ = Index;
                bytes_ = M->value(2).toInteger();
                if (Result) items_.append(Result);
            }
            Packet = cancel_ ? "0" : "1";
            if (!exchange(Pipe.value_, Packet, true, Stop)) return false;
            if (Index == -1) {
                DWORD Code{};
                return WaitForSingleObject(Process.value_, 3000) == WAIT_OBJECT_0
                    && GetExitCodeProcess(Process.value_, &Code) && !Code && Result == 1;
            }
        }
        return false;
    }
};

Workers::~Workers() = default;
void Workers::Revoke(const QByteArray& Peer)
{
    if (auto S = running_.value(Peer)) {
        S->cancel_ = true;
        S->thread_.request_stop();
    }
}

bool Workers::Start(HANDLE Token, const Policy& P, const Signed& Approval, const QByteArray& Id)
{
    int Active = 0;
    for (const auto& S : std::as_const(running_)) {
        if (S->done_) continue;
        if (S->context_.a_ == P.context_.a_ || ++Active >= 4) return false;
    }
    Handle Copy;
    if (!DuplicateHandle(GetCurrentProcess(), Token, GetCurrentProcess(), &Copy.value_, 0, FALSE, DUPLICATE_SAME_ACCESS)) return false;
    auto Entry = std::make_shared<State>();
    Entry->context_ = P.context_;
    Entry->id_ = Id;
    Entry->thread_ = std::jthread([S = Entry.get(), T = std::move(Copy), P, Approval](std::stop_token Stop) {
        bool Ok = S->Run(T.value_, P, Approval, Stop);
        auto V = Challenge::Parse(Approval.body_);
        Report(Ok ? Audit::Ok : S->cancel_ ? Audit::Stopped : Audit::File, S->id_,
            V->job_.action_, int(V->job_.items_.size()));
        std::lock_guard Guard(S->mutex_);
        S->result_ = Ok ? 1 : S->cancel_ ? -2 : -1;
        S->done_ = true;
    });
    running_.insert(P.context_.a_, Entry);
    return true;
}

QByteArray Workers::Poll(const Context& C, const QByteArray& Id, bool Cancel)
{
    auto S = running_.value(C.a_);
    if (!S || S->id_ != Id || C != S->context_) return {};
    if (Cancel) {
        S->cancel_ = true;
        S->thread_.request_stop();
    }
    std::lock_guard Guard(S->mutex_);
    return Encode({{1, S->result_}, {2, S->index_}, {3, S->bytes_}, {4, S->items_}});
}
}
