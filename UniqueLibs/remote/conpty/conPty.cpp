#include "stdafx.h"
#include "conPty.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <UserEnv.h>
#include <QDir>
#include <QFileInfo>
#include <QQueue>
#include <QScopeGuard>
#include <condition_variable>
#include <limits>
#include <vector>

namespace hc::conpty
{
using namespace std::chrono_literals;

bool OutputWindow::Append(QByteArrayView Bytes)
{
    if (Bytes.size() > Available() || quint64(Bytes.size()) > std::numeric_limits<quint64>::max() - end_) return false;
    if (Bytes.isEmpty()) return true;
    if (ring_.isEmpty()) ring_.resizeForOverwrite(Capacity);
    const auto Index = qsizetype(end_ % Capacity);
    const auto First = qMin(Capacity - Index, Bytes.size());
    memcpy(ring_.data() + Index, Bytes.data(), First);
    memcpy(ring_.data(), Bytes.data() + First, Bytes.size() - First);
    end_ += Bytes.size();
    return true;
}

Chunk OutputWindow::Take(qsizetype Limit)
{
    Chunk Result{sent_, {}};
    if (!Connected() || Limit <= 0 || sent_ == end_) return Result;
    const auto Index = qsizetype(sent_ % Capacity);
    const auto Count = qMin(Limit, qsizetype(end_ - sent_));
    const auto First = qMin(Capacity - Index, Count);
    Result.bytes.reserve(Count);
    Result.bytes.append(ring_.constData() + Index, First);
    Result.bytes.append(ring_.constData(), Count - First);
    sent_ += Count;
    return Result;
}

bool OutputWindow::Ack(quint64 Next)
{
    if (!Connected() || Next < ack_ || Next > sent_) return false;
    ack_ = Next;
    return true;
}

void OutputWindow::Detach(Clock::time_point Now)
{
    if (!since_) since_ = Now;
}

bool OutputWindow::Expired(Clock::time_point Now) const
{
    return since_ && Now - *since_ >= Lifetime;
}

bool OutputWindow::Attach(quint64 Applied, Clock::time_point Now)
{
    if (!since_ || Expired(Now) || Applied < ack_ || Applied > sent_) return false;
    since_.reset();
    ack_ = sent_ = Applied;
    return true;
}

namespace
{
struct CloseHandleDeleter
{
    void operator()(HANDLE Value) const { CloseHandle(Value); }
};
using Handle = std::unique_ptr<void, CloseHandleDeleter>;

bool pipe(Handle& Read, Handle& Write)
{
    HANDLE R{}, W{};
    if (!CreatePipe(&R, &W, nullptr, 0)) return false;
    Read.reset(R);
    Write.reset(W);
    return true;
}

Handle userToken()
{
    HANDLE Raw{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Raw)) return {};
    Handle Result(Raw);
    DWORD Length{}, SessionId{};
    TOKEN_ELEVATION Elevation{};
    if (!GetTokenInformation(Raw, TokenElevation, &Elevation, sizeof Elevation, &Length) || Elevation.TokenIsElevated
        || !GetTokenInformation(Raw, TokenSessionId, &SessionId, sizeof SessionId, &Length) || !SessionId)
        return {};
    GetTokenInformation(Raw, TokenGroups, nullptr, 0, &Length);
    QByteArray Groups(Length, Qt::Uninitialized);
    if (!GetTokenInformation(Raw, TokenGroups, Groups.data(), Length, &Length)) return {};
    auto* List = reinterpret_cast<TOKEN_GROUPS*>(Groups.data());
    bool Interactive = false;
    for (DWORD I = 0; I < List->GroupCount; ++I) {
        const auto& Entry = List->Groups[I];
        if (!(Entry.Attributes & SE_GROUP_ENABLED)) continue;
        if (IsWellKnownSid(Entry.Sid, WinBuiltinAdministratorsSid)) return {};
        if (IsWellKnownSid(Entry.Sid, WinInteractiveSid)) Interactive = true;
    }
    if (!Interactive) return {};
    return Result;
}

bool validSize(QSize Size)
{
    return !Size.isEmpty() && Size.width() <= 1024 && Size.height() <= 512;
}

COORD dimensions(QSize Size)
{
    return {SHORT(Size.width()), SHORT(Size.height())};
}

// CommandLineToArgvW / MS CRT quoting. No shell parses the working directory or executable.
QString quote(const QString& Text)
{
    QString Out = "\"";
    int Slashes = 0;
    for (const auto C : Text) {
        if (C == '\\') {
            ++Slashes;
            continue;
        }
        Out += QString(C == '"' ? 2 * Slashes + 1 : Slashes, '\\');
        Out += C;
        Slashes = 0;
    }
    return Out + QString(2 * Slashes, '\\') + '"';
}

std::wstring environment(HANDLE Token, const Command& Profile)
{
    void* Raw{};
    if (!CreateEnvironmentBlock(&Raw, Token, FALSE)) return {};
    auto Cleanup = qScopeGuard([Raw] { DestroyEnvironmentBlock(Raw); });
    // Start with the login user's environment, not private variables of the HC process.
    QMap<QString, QString> Values;
    for (auto* P = static_cast<const wchar_t*>(Raw); *P; P += wcslen(P) + 1) {
        auto Item = QString::fromWCharArray(P);
        auto Index = Item.indexOf('=', 1);
        if (Index > 0) Values.insert(Item.left(Index).toUpper(), Item);
    }
    for (auto It = Profile.environment.cbegin(); It != Profile.environment.cend(); ++It) {
        if (It.key().isEmpty() || It.key().contains('=') || It.key().contains(QChar::Null) || It.value().contains(QChar::Null))
            return {};
        Values.insert(It.key().toUpper(), It.key() + "=" + It.value());
    }
    Values.insert("TERM", "TERM=xterm-256color");
    QString Block;
    for (const auto& Item : std::as_const(Values))
        Block += Item + QChar::Null;
    return (Block + QChar::Null).toStdWString();
}
}

Commands Builtins()
{
    wchar_t Directory[MAX_PATH];
    const auto Size = GetSystemDirectoryW(Directory, MAX_PATH);
    if (!Size || Size >= MAX_PATH) return {};
    const auto Root = QString::fromWCharArray(Directory);
    return {{"cmd", {Root + "\\cmd.exe", {}}},
        {"powershell", {Root + "\\WindowsPowerShell\\v1.0\\powershell.exe", {"-NoLogo"}}}};
}

bool Session::OrdinaryUser() { return bool(userToken()); }

struct Session::State
{
    Commands allowed;
    Now time;
    std::function<void()> notify;
    std::mutex lock;
    std::condition_variable changed;
    Handle input, output, process, job, wake;
    HPCON console{};
    std::thread reader, writer, supervisor;
    QQueue<QByteArray> writes;
    qsizetype queued = 0;
    QSize size;
    OutputWindow window;
    std::optional<quint32> exit;
    bool stopping = false, finished = false, writerDone = false, readerDone = false;

    bool expired()
    {
        if (!window.Expired(time())) return false;
        stopping = true;
        changed.notify_all();
        return true;
    }

    void readOutput()
    {
        char Data[65536];
        for (;;) {
            std::unique_lock Guard(lock);
            // The supervisor owns the disconnect deadline and wakes us on expiry.
            changed.wait(Guard, [this] { return stopping || window.Available(); });
            // Keep draining during ClosePseudoConsole, even if the receiver never ACKs.
            DWORD Limit = stopping ? sizeof Data : DWORD(qMin<qsizetype>(sizeof Data, window.Available()));
            Guard.unlock();
            DWORD Count{};
            if (!ReadFile(output.get(), Data, Limit, &Count, nullptr) || !Count) break;
            Guard.lock();
            if (!stopping && !window.Append(QByteArrayView(Data, Count))) {
                stopping = true;
                SetEvent(wake.get());
                changed.notify_all();
            }
            Guard.unlock();
            if (notify) notify();
        }
        std::lock_guard Guard(lock);
        readerDone = true;
        changed.notify_all();
    }

    void writeInput()
    {
        std::unique_lock Guard(lock);
        while (!stopping && !exit) {
            changed.wait(Guard, [this] { return stopping || exit || !writes.isEmpty() || size.isValid(); });
            if (stopping || exit) break;
            const auto Next = std::exchange(size, QSize());
            QByteArray Data;
            if (!writes.isEmpty()) {
                Data = writes.dequeue();
                queued -= Data.size();
            }
            Guard.unlock();
            bool Ok = !Next.isValid() || !console || SUCCEEDED(ResizePseudoConsole(console, dimensions(Next)));
            DWORD Offset = 0;
            while (Ok && Offset < Data.size()) {
                DWORD Count{};
                Ok = WriteFile(input.get(), Data.constData() + Offset, DWORD(Data.size() - Offset), &Count, nullptr) && Count;
                Offset += Count;
            }
            Guard.lock();
            if (!Ok) {
                stopping = true;
                SetEvent(wake.get());
            }
        }
        writerDone = true;
        changed.notify_all();
    }

    void supervise()
    {
        HANDLE Events[] = {process.get(), wake.get()};
        for (;;) {
            DWORD Wait = INFINITE;
            {
                std::lock_guard Guard(lock);
                if (stopping || expired()) break;
                if (auto End = window.Deadline())
                    Wait = DWORD(qMax<qint64>(0, std::chrono::ceil<std::chrono::milliseconds>(*End - time()).count()));
            }
            const auto Status = WaitForMultipleObjects(2, Events, FALSE, Wait);
            if (Status != WAIT_OBJECT_0 + 1 && Status != WAIT_TIMEOUT) break;
        }
        // Closing the root also ends grandchildren that might still own a console handle.
        TerminateJobObject(job.get(), ERROR_CANCELLED);
        WaitForSingleObject(process.get(), 2000);
        DWORD Code = ERROR_CANCELLED;
        GetExitCodeProcess(process.get(), &Code);
        {
            std::unique_lock Guard(lock);
            exit = Code;
            changed.notify_all();
            // Cancellation can race the writer entering WriteFile. Repeat until it has left the loop.
            while (!writerDone) {
                CancelSynchronousIo(writer.native_handle());
                changed.wait_for(Guard, 20ms);
            }
        }
        writer.join();
        input.reset();
        if (console) ClosePseudoConsole(std::exchange(console, nullptr));
        else {
            // Another child of this process can hold a copy of the pipe. Every writer that matters has ended.
            std::unique_lock Guard(lock);
            while (!readerDone) {
                DWORD Left{};
                if (PeekNamedPipe(output.get(), nullptr, 0, nullptr, &Left, nullptr) && !Left)
                    CancelSynchronousIo(reader.native_handle());
                changed.wait_for(Guard, 20ms);
            }
        }
        reader.join();
        output.reset();
        job.reset();
        process.reset();
        {
            std::lock_guard Guard(lock);
            finished = true;
        }
        if (notify) notify();
    }

    ~State()
    {
        if (console) ClosePseudoConsole(console);
    }
};

Session::Session(Commands Allowed, Now Time) : state_(std::make_unique<State>())
{
    state_->allowed = std::move(Allowed);
    state_->time = std::move(Time);
}

Session::~Session() { Close(); }

void Session::Notify(std::function<void()> Changed) { state_->notify = std::move(Changed); }

bool Session::Start(const QString& Id, const QString& Folder, QSize Grid)
{
    auto& S = *state_;
    const auto It = S.allowed.constFind(Id);
    if (S.supervisor.joinable() || S.stopping || S.console || !validSize(Grid) || It == S.allowed.cend()
        || !QDir::isAbsolutePath(Folder) || Folder.contains(QChar::Null) || !QFileInfo(Folder).isDir())
        return false;
    const auto Exe = QDir::toNativeSeparators(It->executable);
    if (!QDir::isAbsolutePath(Exe) || Exe.contains('"') || Exe.contains(QChar::Null) || !QFileInfo(Exe).isFile())
        return false;
    auto Token = userToken();
    if (!Token) return false;
    auto Env = environment(Token.get(), *It);
    if (Env.empty()) return false;
    QString Line = quote(Exe);
    for (auto& Arg : It->arguments) {
        if (Arg.contains(QChar::Null)) return false;
        Line += " " + quote(Arg);
    }
    if (Line.size() >= 32767) return false;

    S.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!S.wake) return false;
    S.job.reset(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!S.job || !SetInformationJobObject(S.job.get(), JobObjectExtendedLimitInformation, &Limits, sizeof Limits))
        return false;
    Handle In, Out;
    if (!pipe(In, S.input) || !pipe(S.output, Out)) return false;
    HANDLE Inherited[] = {In.get(), Out.get()};
    if (It->plain) {
        // The tool reads the end of its input at once instead of waiting for keys.
        S.input.reset();
        for (auto One : Inherited)
            if (!SetHandleInformation(One, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) return false;
    } else {
        if (FAILED(CreatePseudoConsole(dimensions(Grid), In.get(), Out.get(), 0, &S.console))) return false;
        In.reset();
        Out.reset();
    }

    SIZE_T Bytes{};
    InitializeProcThreadAttributeList(nullptr, 2, 0, &Bytes);
    std::vector<std::byte> Storage(Bytes);
    STARTUPINFOEXW Start{};
    Start.StartupInfo.cb = sizeof Start;
    // Keep redirected parent handles out of ConPTY even under CTest (microsoft/terminal #15814).
    Start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    if (It->plain) {
        Start.StartupInfo.hStdInput = In.get();
        Start.StartupInfo.hStdOutput = Start.StartupInfo.hStdError = Out.get();
    }
    Start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Storage.data());
    if (!InitializeProcThreadAttributeList(Start.lpAttributeList, 2, 0, &Bytes)) return false;
    auto Cleanup = qScopeGuard([&] { DeleteProcThreadAttributeList(Start.lpAttributeList); });
    HANDLE Job = S.job.get();
    if (!(It->plain ? UpdateProcThreadAttribute(Start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                Inherited, sizeof Inherited, nullptr, nullptr)
            : UpdateProcThreadAttribute(Start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                S.console, sizeof S.console, nullptr, nullptr))
        || !UpdateProcThreadAttribute(Start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
            &Job, sizeof Job, nullptr, nullptr)) return false;
    auto Cmd = Line.toStdWString();
    PROCESS_INFORMATION Child{};
    if (!CreateProcessW(Exe.toStdWString().c_str(), Cmd.data(), nullptr, nullptr, It->plain,
            EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | (It->plain ? CREATE_NO_WINDOW : 0), Env.data(),
            QDir::toNativeSeparators(Folder).toStdWString().c_str(), &Start.StartupInfo, &Child))
        return false;
    // The reader sees the end of the output only when no copy is left here.
    In.reset();
    Out.reset();
    S.process.reset(Child.hProcess);
    Handle Main(Child.hThread);
    try {
        S.reader = std::thread(&State::readOutput, &S);
        S.writer = std::thread(&State::writeInput, &S);
        S.supervisor = std::thread(&State::supervise, &S);
    } catch (const std::system_error&) {
        Stop();
        TerminateJobObject(Job, ERROR_CANCELLED);
        if (S.writer.joinable()) S.writer.join();
        if (S.console) ClosePseudoConsole(std::exchange(S.console, nullptr));
        if (S.reader.joinable()) S.reader.join();
        return false;
    }
    if (ResumeThread(Main.get()) == DWORD(-1)) {
        Close();
        return false;
    }
    return true;
}

bool Session::Send(QByteArray Bytes)
{
    auto& S = *state_;
    std::lock_guard Guard(S.lock);
    if (Bytes.isEmpty() || Bytes.size() > (1 << 20) - S.queued || S.stopping || S.exit || !S.window.Connected()
        || !S.supervisor.joinable() || !S.input) return false;
    S.queued += Bytes.size();
    S.writes.enqueue(std::move(Bytes));
    S.changed.notify_all();
    return true;
}

bool Session::Resize(QSize Grid)
{
    auto& S = *state_;
    std::lock_guard Guard(S.lock);
    if (!validSize(Grid) || S.stopping || S.exit || !S.window.Connected() || !S.supervisor.joinable()) return false;
    S.size = Grid;
    S.changed.notify_all();
    return true;
}

Chunk Session::Take(qsizetype Limit)
{
    auto& S = *state_;
    std::lock_guard Guard(S.lock);
    return S.stopping ? Chunk{} : S.window.Take(Limit);
}

bool Session::Ack(quint64 Applied)
{
    auto& S = *state_;
    std::lock_guard Guard(S.lock);
    if (S.stopping || !S.window.Ack(Applied)) return false;
    S.changed.notify_all();
    return true;
}

void Session::Detach()
{
    auto& S = *state_;
    std::lock_guard Guard(S.lock);
    S.window.Detach(S.time());
    SetEvent(S.wake.get());
    S.changed.notify_all();
}

bool Session::Attach(quint64 Applied)
{
    auto& S = *state_;
    std::lock_guard Guard(S.lock);
    if (S.stopping || !S.window.Attach(Applied, S.time())) return false;
    SetEvent(S.wake.get());
    S.changed.notify_all();
    return true;
}

void Session::Stop()
{
    auto& S = *state_;
    std::lock_guard Guard(S.lock);
    S.stopping = true;
    if (S.wake) SetEvent(S.wake.get());
    S.changed.notify_all();
}

void Session::Close()
{
    Stop();
    if (state_->supervisor.joinable()) state_->supervisor.join();
}

bool Session::Finished() const
{
    std::lock_guard Guard(state_->lock);
    return state_->finished;
}

bool Session::Expired() const
{
    std::lock_guard Guard(state_->lock);
    return state_->window.Expired(state_->time());
}

std::optional<quint32> Session::ExitCode() const
{
    std::lock_guard Guard(state_->lock);
    return state_->exit;
}
}
