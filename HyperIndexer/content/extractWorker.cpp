#include "stdafx.h"
#include "extractWorker.hpp"
#include "localFile.hpp"
#include "tagRangeSource.hpp"
#include <psapi.h>

/// 공통 라이브러리
#include "commonLibs/win/restrictedEnvironment.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QScopeGuard>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <new>
#include <utility>

namespace hc::index::content
{
    namespace
    {
        // 공유 구역 배치: [머리 4 KB][입력 MaxExtractInput][출력 UTF-16 MaxExtractChars]. 슬롯마다 한 번 만들어 워커가 바뀌어도 재사용한다.
        constexpr quint32 SharedMagic = 0x57584348;     // "HCXW"
        constexpr quint32 SharedVersion = HcxwVersion;
        constexpr qsizetype HeaderBytes = 4096;
        constexpr qsizetype InputOffset = HeaderBytes;
        constexpr qsizetype OutputOffset = InputOffset + qsizetype(MaxExtractInput);
        constexpr qsizetype SectionBytes = OutputOffset + qsizetype(MaxExtractChars) * qsizetype(sizeof(char16_t));
        constexpr int ReasonUnits = 96;
        // 워커가 요청 없이 유휴 시간을 넘겨 스스로 끝날 때의 종료 코드. 감독은 이 코드와 "응답 없음"을 보면 새 워커로 한 번 다시 보낸다.
        constexpr DWORD IdleExitCode = 0x1D1E;

        struct SharedHeader
        {
            // 감독이 만들 때 쓴다.
            quint32 magic_, version_, inputCapacity_, outputCapacity_, idleMs_, reserved_[3];
            // 요청(감독 → 워커)
            quint32 requestId_, format_, inputBytes_, maxChars_;
            // 응답(워커 → 감독). responseId_를 마지막에 쓴다.
            quint32 responseId_, status_, failure_, outputChars_, reasonLength_, reserved2_;
            char16_t reason_[ReasonUnits];
            RangeFrame range_;
        };
        static_assert(sizeof(SharedHeader) <= HeaderBytes);

        struct Handle
        {
            HANDLE value_ = nullptr;
            Handle() = default;
            ~Handle() { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
            Handle(const Handle&) = delete;
        };

        void CloseIf(HANDLE& Value)
        {
            if (Value && Value != INVALID_HANDLE_VALUE) CloseHandle(Value);
            Value = nullptr;
        }

        QString Win32Text(const char* What, DWORD Error = GetLastError())
        {
            return QStringLiteral("%1 %2").arg(QLatin1StringView(What)).arg(Error);
        }

#ifdef HC_EXTRACT_TEST_HOOKS
        // 시험 전용 고장 주입. 제품 프리셋(BUILD_TESTING OFF)에는 컴파일되지 않고, 시험 빌드도 --test-hooks로 띄운 워커만 쓴다.
        bool TestHook(ExtractFormat Format, ExtractOutcome& Result)
        {
            switch (Format) {
            case ExtractFormat::TestCrash:
                // pdfium 충돌(v1 실측)과 같은 종료 코드 0xC0000409.
                __fastfail(FAST_FAIL_FATAL_APP_EXIT);
            case ExtractFormat::TestHang: {
                volatile quint64 Spin = 0;
                for (;;) Spin = Spin + 1;
            }
            case ExtractFormat::TestMemory: {
                std::vector<std::unique_ptr<char[]>> Blocks;
                for (;;) {
                    auto Block = std::make_unique<char[]>(8u << 20);
                    std::memset(Block.get(), 1, 8u << 20);
                    Blocks.push_back(std::move(Block));
                }
            }
            default:
                (void)Result;
                return false;
            }
        }
#endif
    }

    namespace detail
    {
        bool SandboxChild::Running() const
        {
            return process_ && WaitForSingleObject(process_, 0) == WAIT_TIMEOUT;
        }

        void SandboxChild::Terminate()
        {
            if (job_) TerminateJobObject(job_, 1);
            if (process_) WaitForSingleObject(process_, 10000);
        }

        void SandboxChild::Close()
        {
            CloseIf(process_);
            CloseIf(job_);
            CloseIf(port_);
        }

        quint64 SandboxChild::JobCpu100ns() const
        {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION Info{};
            if (!job_ || !QueryInformationJobObject(job_, JobObjectBasicAccountingInformation, &Info, sizeof(Info), nullptr)) return 0;
            return quint64(Info.TotalUserTime.QuadPart + Info.TotalKernelTime.QuadPart);
        }

        quint64 SandboxChild::ProcessCpu100ns() const
        {
            FILETIME Created{}, Exited{}, Kernel{}, User{};
            if (!process_ || !GetProcessTimes(process_, &Created, &Exited, &Kernel, &User)) return 0;
            const auto Value = [](const FILETIME& Time) { return (quint64(Time.dwHighDateTime) << 32) | Time.dwLowDateTime; };
            return Value(Kernel) + Value(User);
        }

        bool SandboxChild::MemoryLimitHit()
        {
            if (!port_) return false;
            bool Hit = false, Exited = false;
            // 통지는 비동기로 쌓인다. 종료 통지를 볼 때까지(길어야 200 ms) 비운다.
            QElapsedTimer Time;
            Time.start();
            while (!Exited) {
                DWORD Message = 0;
                ULONG_PTR Key = 0;
                LPOVERLAPPED Overlapped = nullptr;
                const auto Wait = DWORD(std::max<qint64>(0, 200 - Time.elapsed()));
                if (!GetQueuedCompletionStatus(port_, &Message, &Key, &Overlapped, Wait)) break;
                if (Message == JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT || Message == JOB_OBJECT_MSG_JOB_MEMORY_LIMIT) Hit = true;
                if (Message == JOB_OBJECT_MSG_EXIT_PROCESS || Message == JOB_OBJECT_MSG_ABNORMAL_EXIT_PROCESS) Exited = true;
            }
            return Hit;
        }

        HANDLE CreateSandboxToken(QString& Error)
        {
            // 일반 권한·관리자 권한(상승)·SYSTEM(서비스) 모두 같은 토큰을 만든다: Administrators deny-only, 특권 제거(SeChangeNotify만 남음),
            // 낮은 무결성. restricted SID는 두지 않는다. 상승된 부모에서 Users만 restricted SID로 두던 예전 방식은 접근 검사를 두 번
            // 통과해야 해서 ① 프로세스 초기화 객체(Everyone·RESTRICTED만 허용) ② DLL 초기화(로그온 SID·RESTRICTED) ③ 사용자 프로필 아래
            // 설치의 DLL 파일(Users 없음)에서 막혀 워커가 0xC0000022(·0xC0000142·0xC0000135)로 끝났다. 프로필 아래 설치는 어떤 restricted
            // SID 조합(사용자 SID 제외)으로도 DLL을 읽지 못한다(progress-p6.md 「마감 후속: 관리자 권한 추출」).
            Handle Original;
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Original.value_)) {
                Error = Win32Text("extract-token-open");
                return nullptr;
            }
            BYTE Admin[SECURITY_MAX_SID_SIZE], Low[SECURITY_MAX_SID_SIZE];
            DWORD A = sizeof(Admin), L = sizeof(Low);
            if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Admin, &A) || !CreateWellKnownSid(WinLowLabelSid, nullptr, Low, &L)) {
                Error = Win32Text("extract-sid");
                return nullptr;
            }
            SID_AND_ATTRIBUTES Denied{Admin, 0};
            Handle Token;
            if (!CreateRestrictedToken(Original.value_, DISABLE_MAX_PRIVILEGE, 1, &Denied, 0, nullptr, 0, nullptr, &Token.value_)) {
                Error = Win32Text("extract-token");
                return nullptr;
            }
            TOKEN_MANDATORY_LABEL Label{{Low, SE_GROUP_INTEGRITY}};
            if (!SetTokenInformation(Token.value_, TokenIntegrityLevel, &Label, sizeof(Label) + L)) {
                Error = Win32Text("extract-integrity");
                return nullptr;
            }
            return std::exchange(Token.value_, nullptr);
        }

        bool StartSandboxed(const QString& Arguments, std::span<const HANDLE> Inherit, bool WatchMemory, SandboxChild& Child, QString& Error,
            const QString& Executable)
        {
            Child.Close();
            Handle Token;
            Token.value_ = CreateSandboxToken(Error);
            if (!Token.value_) return false;

            Child.job_ = CreateJobObjectW(nullptr, nullptr);
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
            // DIE_ON_UNHANDLED_EXCEPTION: 충돌한 워커가 오류 보고 창을 기다리며 남지 않게 한다.
            Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY
                | JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
            Limits.BasicLimitInformation.ActiveProcessLimit = 1;
            Limits.ProcessMemoryLimit = 192ull << 20;
            // 워커는 창·클립보드·전역 아톰·데스크톱을 쓰지 않는다. 작업 밖 USER 핸들도 만지지 못하게 한다.
            JOBOBJECT_BASIC_UI_RESTRICTIONS Ui{JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | JOB_OBJECT_UILIMIT_EXITWINDOWS
                | JOB_OBJECT_UILIMIT_GLOBALATOMS | JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD
                | JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_WRITECLIPBOARD};
            if (!Child.job_ || !SetInformationJobObject(Child.job_, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits))
                || !SetInformationJobObject(Child.job_, JobObjectBasicUIRestrictions, &Ui, sizeof(Ui))) {
                Error = Win32Text("extract-job");
                Child.Close();
                return false;
            }
            if (WatchMemory) {
                Child.port_ = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
                JOBOBJECT_ASSOCIATE_COMPLETION_PORT Port{Child.job_, Child.port_};
                if (!Child.port_ || !SetInformationJobObject(Child.job_, JobObjectAssociateCompletionPortInformation, &Port, sizeof(Port))) {
                    Error = Win32Text("extract-job-port");
                    Child.Close();
                    return false;
                }
            }

            SIZE_T Size = 0;
            InitializeProcThreadAttributeList(nullptr, 3, 0, &Size);
            std::vector<char> Storage(Size);
            STARTUPINFOEXW Startup{};
            Startup.StartupInfo.cb = sizeof(Startup);
            Startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Storage.data());
            if (!InitializeProcThreadAttributeList(Startup.lpAttributeList, 3, 0, &Size)) {
                Error = Win32Text("extract-attributes");
                Child.Close();
                return false;
            }
            const auto Release = qScopeGuard([&] { DeleteProcThreadAttributeList(Startup.lpAttributeList); });
            if (!UpdateProcThreadAttribute(Startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, const_cast<HANDLE*>(Inherit.data()),
                    Inherit.size() * sizeof(HANDLE), nullptr, nullptr)) {
                Error = Win32Text("extract-handle-list");
                Child.Close();
                return false;
            }
            // 워커는 자식 프로세스를 만들지 않는다(작업 개체의 프로세스 수 제한과 별도로 프로세스 생성 자체를 막는다).
            // 낮은 무결성 표식이 붙은 이미지(샌드박스가 쓸 수 있는 파일)와 확장 지점 DLL(AppInit·전역 훅·IME 등)은 올리지 않는다.
            DWORD ChildPolicy = PROCESS_CREATION_CHILD_PROCESS_RESTRICTED;
            DWORD64 Mitigation = PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_LOW_LABEL_ALWAYS_ON
                | PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON;
            if (!UpdateProcThreadAttribute(Startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY, &ChildPolicy, sizeof(ChildPolicy),
                    nullptr, nullptr)
                || !UpdateProcThreadAttribute(Startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, &Mitigation, sizeof(Mitigation),
                    nullptr, nullptr)) {
                Error = Win32Text("extract-mitigation");
                Child.Close();
                return false;
            }
            const auto Root = QCoreApplication::applicationDirPath();
            const auto Exe = QDir::toNativeSeparators(Executable.isEmpty() ? Root + "/hc-indexd.exe" : Executable).toStdWString();
            auto Command = (QStringLiteral("\"%1\" ").arg(QString::fromStdWString(Exe)) + Arguments).toStdWString();
            auto Environment = win::RestrictedEnvironment(qEnvironmentVariable("SystemRoot") + "/System32").join(QChar::Null).toStdWString();
            Environment.push_back(0);
            PROCESS_INFORMATION Process{};
            if (!CreateProcessAsUserW(Token.value_, Exe.c_str(), Command.data(), nullptr, nullptr, TRUE,
                    CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
                    Environment.data(), Root.toStdWString().c_str(), &Startup.StartupInfo, &Process)) {
                Error = Win32Text("extract-start");
                Child.Close();
                return false;
            }
            Child.process_ = Process.hProcess;
            const auto CloseThread = qScopeGuard([&] { CloseHandle(Process.hThread); });
            if (!AssignProcessToJobObject(Child.job_, Process.hProcess) || ResumeThread(Process.hThread) == DWORD(-1)) {
                Error = Win32Text("extract-assign");
                TerminateProcess(Process.hProcess, 1);
                WaitForSingleObject(Process.hProcess, INFINITE);
                Child.Close();
                return false;
            }
            return true;
        }
    }

    int RunExtractWorker(quintptr Section, quintptr Request, quintptr Response, bool TestHooks, quint32 Version)
    {
        // 충돌해도 대화 상자를 띄우지 않는다(감독이 종료 코드로 판정한다).
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#ifndef HC_EXTRACT_TEST_HOOKS
        TestHooks = false;
#endif
        if (Version != SharedVersion || !Section || !Request || !Response) return 2;
        auto* View = static_cast<char*>(MapViewOfFile(reinterpret_cast<HANDLE>(Section), FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, SIZE_T(SectionBytes)));
        if (!View) return 3;
        const auto Unmap = qScopeGuard([&] { UnmapViewOfFile(View); });
        auto* Header = reinterpret_cast<SharedHeader*>(View);
        if (Header->magic_ != SharedMagic || Header->version_ != SharedVersion || Header->inputCapacity_ != MaxExtractInput
            || Header->outputCapacity_ != MaxExtractChars) return 2;
        const DWORD Idle = std::clamp<quint32>(Header->idleMs_, 1000, 600000);
        for (;;) {
            const auto Wait = WaitForSingleObject(reinterpret_cast<HANDLE>(Request), Idle);
            if (Wait == WAIT_TIMEOUT) return int(IdleExitCode);
            if (Wait != WAIT_OBJECT_0) return 3;
            // 요청 필드는 한 번만 읽는다.
            const quint32 Id = Header->requestId_, FormatValue = Header->format_, InputBytes = Header->inputBytes_, MaxChars = Header->maxChars_;
            ExtractOutcome Result;
            if (!InputBytes || InputBytes > MaxExtractInput || !MaxChars || MaxChars > MaxExtractChars) {
                Result = ExtractOutcome::Fail(ExtractFailure::Corrupt, QStringLiteral("request"));
            } else {
                const auto Format = ExtractFormat(FormatValue);
                try {
                    bool Hooked = false;
#ifdef HC_EXTRACT_TEST_HOOKS
                    if (TestHooks) Hooked = TestHook(Format, Result);
#endif
                    if (!Hooked) {
                        if (Format == ExtractFormat::None && InputBytes <= 16 && Header->range_.size_ >= 0)
                            Result = ReadWorkerTags(QByteArrayView(View + InputOffset, InputBytes), Id, Header->range_,
                                View + InputOffset, reinterpret_cast<HANDLE>(Request), reinterpret_cast<HANDLE>(Response), TestHooks);
                        else if (quint32(Format) >= quint32(ExtractFormat::TestCrash))
                            Result = ExtractOutcome::Fail(ExtractFailure::Unsupported, QStringLiteral("format"));
                        else
                            Result = ExtractInProcess(QByteArrayView(View + InputOffset, InputBytes), Format, MaxChars);
                    }
                } catch (const std::bad_alloc&) {
                    Result = ExtractOutcome::Fail(ExtractFailure::MemoryLimit, QStringLiteral("bad-alloc"));
                }
            }
            const auto Chars = Result.Ok() ? std::min<qsizetype>(Result.text_.size(), MaxChars) : 0;
            if (Chars) std::memcpy(View + OutputOffset, Result.text_.utf16(), size_t(Chars) * sizeof(char16_t));
            const auto ReasonLength = std::min<qsizetype>(Result.reason_.size(), ReasonUnits);
            std::memcpy(Header->reason_, Result.reason_.utf16(), size_t(ReasonLength) * sizeof(char16_t));
            Header->reasonLength_ = quint32(ReasonLength);
            Header->status_ = quint32(Result.status_);
            Header->failure_ = quint32(Result.failure_);
            Header->outputChars_ = quint32(Chars);
            Header->range_.request_ = 0;
            Header->responseId_ = Id;
            if (!SetEvent(reinterpret_cast<HANDLE>(Response))) return 3;
            // 메모리 한도에 걸린 뒤의 힙은 믿기 어렵다 — 끝내고 감독이 새로 띄우게 한다.
            if (Result.failure_ == ExtractFailure::MemoryLimit) return 0;
        }
    }

    struct ExtractSupervisor::Slot
    {
        HANDLE section_ = nullptr;
        char* view_ = nullptr;
        HANDLE request_ = nullptr, response_ = nullptr;
        detail::SandboxChild child_;
        quint32 served_ = 0, nextId_ = 1;
        bool busy_ = false;

        SharedHeader* Header() const { return reinterpret_cast<SharedHeader*>(view_); }
    };

    ExtractSupervisor::ExtractSupervisor() : ExtractSupervisor(Options()) {}

    ExtractSupervisor::ExtractSupervisor(Options Value) : options_(std::move(Value))
    {
        options_.slots_ = std::clamp(options_.slots_, 1, 16);
        options_.timeoutMs_ = std::max<quint32>(options_.timeoutMs_, 100);
        options_.recycleAfter_ = std::max<quint32>(options_.recycleAfter_, 1);
        for (int I = 0; I < options_.slots_; ++I) slots_.push_back(std::make_unique<Slot>());
    }

    ExtractSupervisor::~ExtractSupervisor()
    {
        Shutdown();
        for (auto& Target : slots_) {
            if (Target->view_) UnmapViewOfFile(Target->view_);
            CloseIf(Target->section_);
        }
    }

    void ExtractSupervisor::Shutdown()
    {
        std::unique_lock Guard(lock_);
        shutdown_ = true;
        free_.wait(Guard, [&] { return std::none_of(slots_.begin(), slots_.end(), [](const auto& Target) { return Target->busy_; }); });
        for (auto& Target : slots_) stop(*Target);
    }

    void ExtractSupervisor::count(quint64 Statistics::* Field)
    {
        std::lock_guard Guard(lock_);
        ++(stats_.*Field);
    }

    ExtractSupervisor::Statistics ExtractSupervisor::Stats() const
    {
        std::lock_guard Guard(lock_);
        return stats_;
    }

    void ExtractSupervisor::stop(Slot& Target)
    {
        if (Target.child_.process_) {
            Target.child_.Terminate();
            Target.child_.Close();
        }
        CloseIf(Target.request_);
        CloseIf(Target.response_);
    }

    bool ExtractSupervisor::start(Slot& Target, QString& Error)
    {
        SECURITY_ATTRIBUTES Inherit{sizeof(Inherit), nullptr, TRUE};
        if (!Target.section_) {
            Target.section_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &Inherit, PAGE_READWRITE, 0, DWORD(SectionBytes), nullptr);
            if (!Target.section_) {
                Error = Win32Text("extract-section");
                return false;
            }
            Target.view_ = static_cast<char*>(MapViewOfFile(Target.section_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, SIZE_T(SectionBytes)));
            if (!Target.view_) {
                Error = Win32Text("extract-view");
                CloseIf(Target.section_);
                return false;
            }
            auto* Header = Target.Header();
            Header->magic_ = SharedMagic;
            Header->version_ = SharedVersion;
            Header->inputCapacity_ = MaxExtractInput;
            Header->outputCapacity_ = MaxExtractChars;
        }
        Target.Header()->idleMs_ = options_.idleExitMs_;
        // 이벤트는 워커마다 새로 만든다: 죽은 워커에 보낸 요청 신호가 새 워커에 남지 않게.
        CloseIf(Target.request_);
        CloseIf(Target.response_);
        Target.request_ = CreateEventW(&Inherit, FALSE, FALSE, nullptr);
        Target.response_ = CreateEventW(&Inherit, FALSE, FALSE, nullptr);
        if (!Target.request_ || !Target.response_) {
            Error = Win32Text("extract-event");
            stop(Target);
            return false;
        }
        const HANDLE Handles[]{Target.section_, Target.request_, Target.response_};
        auto Arguments = QStringLiteral("extract --worker --section %1 --request %2 --response %3")
            .arg(quintptr(Target.section_)).arg(quintptr(Target.request_)).arg(quintptr(Target.response_));
        Arguments += QStringLiteral(" --hcxw %1").arg(options_.testHooks_ && options_.testVersion_ ? options_.testVersion_ : SharedVersion);
        if (options_.testHooks_) Arguments += QStringLiteral(" --test-hooks");
        if (!detail::StartSandboxed(Arguments, Handles, true, Target.child_, Error, options_.executable_)) {
            stop(Target);
            return false;
        }
        Target.served_ = 0;
        count(&Statistics::started_);
        return true;
    }

    ExtractOutcome ExtractSupervisor::run(Slot& Target, QByteArrayView Bytes, ExtractFormat Format, quint32 MaxChars,
        const std::atomic_bool& Cancel, TagRangeSource* Source)
    {
        const auto Fail = [&](ExtractFailure Failure, QString Reason) {
            stop(Target);
            return ExtractOutcome::Fail(Failure, std::move(Reason));
        };
        const QDeadlineTimer Deadline(options_.timeoutMs_);
        for (int Attempt = 0; Attempt < 2; ++Attempt) {
            if (Target.child_.process_ && (!Target.child_.Running() || Target.served_ >= options_.recycleAfter_)) {
                if (Target.child_.Running()) count(&Statistics::recycled_);
                stop(Target);
            }
            if (!Target.child_.process_) {
                QString Error;
                if (!start(Target, Error)) return ExtractOutcome::Fail(ExtractFailure::Unavailable, Error);
            }
            auto* Header = Target.Header();
            std::memcpy(Target.view_ + InputOffset, Bytes.data(), size_t(Bytes.size()));
            if (++Target.nextId_ == 0) Target.nextId_ = 1;
            const auto Id = Target.nextId_;
            Header->format_ = quint32(Format);
            Header->inputBytes_ = quint32(Bytes.size());
            Header->maxChars_ = MaxChars;
            Header->responseId_ = 0;
            Header->range_ = {Source ? Source->Key().rev_.size_ : -1};
            quint32 Sequence = 0;
            Header->requestId_ = Id;
            const auto CpuBefore = Target.child_.ProcessCpu100ns();
            ResetEvent(Target.response_);
            if (!SetEvent(Target.request_)) return Fail(ExtractFailure::Unavailable, Win32Text("extract-signal"));
            const HANDLE Waits[]{Target.response_, Target.child_.process_};
            for (;;) {
                const auto Wait = WaitForMultipleObjects(2, Waits, FALSE, 50);
                if (Cancel || Deadline.hasExpired()) {
                    const bool Stopped = Cancel.load();
                    count(Stopped ? &Statistics::cancelled_ : &Statistics::timeouts_);
                    return Fail(Stopped ? ExtractFailure::Cancelled : ExtractFailure::Timeout, Stopped ? "cancelled" : "timeout");
                }
                if (Wait == WAIT_OBJECT_0) {
                    const auto Range = Header->range_;
                    if (Range.request_) {
                        if (!Source || Range.request_ != Id || Range.sequence_ != ++Sequence || Header->responseId_)
                            return Fail(ExtractFailure::Crash, "range-protocol");
                        DWORD Read{};
                        const auto Error = Source->Read(Range.offset_, Range.length_, Target.view_ + InputOffset, Read, Cancel, Deadline);
                        if (Error != ExtractFailure::None) return Fail(Error, "range-read");
                        Header->range_.returned_ = Read;
                        Header->range_.ack_ = Sequence;
                        if (!SetEvent(Target.request_)) return Fail(ExtractFailure::Unavailable, "range-signal");
                        continue;
                    }
                    // 워커는 신뢰하지 않는다: 필드를 한 번씩만 읽고 범위를 확인한다.
                    const quint32 Response = Header->responseId_, Status = Header->status_, FailureValue = Header->failure_,
                                  Chars = Header->outputChars_, ReasonLength = Header->reasonLength_;
                    const bool Failed = Status == quint32(ExtractStatus::Failed);
                    if (Header->version_ != SharedVersion || Response != Id || Status > quint32(ExtractStatus::Failed) || FailureValue > quint32(ExtractFailure::Unavailable)
                        || Failed != (FailureValue != 0) || Chars > MaxChars || ReasonLength > quint32(ReasonUnits)) {
                        count(&Statistics::crashes_);
                        return Fail(ExtractFailure::Crash, QStringLiteral("protocol"));
                    }
                    ExtractOutcome Result;
                    Result.status_ = ExtractStatus(Status);
                    Result.failure_ = ExtractFailure(FailureValue);
                    char16_t Reason[ReasonUnits];
                    std::memcpy(Reason, Header->reason_, sizeof(Reason));
                    for (quint32 I = 0; I < ReasonLength; ++I)
                        if (Reason[I] >= 0x20 && Reason[I] < 0x7F) Result.reason_.append(QChar(Reason[I]));
                    if (Source) {
                        if (!Source->Unchanged()) return Fail(ExtractFailure::Corrupt, "range-changed");
                        if (Deadline.hasExpired()) return Fail(ExtractFailure::Timeout, "timeout");
                        if (Cancel) return Fail(ExtractFailure::Cancelled, "cancelled");
                        if (!Failed) Result.text_ = QString(reinterpret_cast<const QChar*>(Target.view_ + OutputOffset), Chars);
                        PROCESS_MEMORY_COUNTERS Counters{sizeof(Counters)};
                        GetProcessMemoryInfo(Target.child_.process_, &Counters, sizeof(Counters));
                        std::lock_guard Guard(lock_);
                        stats_.peakWorkerBytes_ = std::max<quint64>(stats_.peakWorkerBytes_, Counters.PeakWorkingSetSize);
                        stats_.workerPid_ = GetProcessId(Target.child_.process_);
                    } else if (!Failed) Result.text_ = SanitizeExtractedText(QStringView(reinterpret_cast<const char16_t*>(Target.view_ + OutputOffset), Chars));
                    Result.cpu100ns_ = Target.child_.ProcessCpu100ns() - CpuBefore;
                    ++Target.served_;
                    if (Result.failure_ == ExtractFailure::MemoryLimit) {
                        count(&Statistics::memoryLimits_);
                        stop(Target);
                    }
                    return Result;
                }
                if (Wait == WAIT_OBJECT_0 + 1) {
                    DWORD Code = 0;
                    GetExitCodeProcess(Target.child_.process_, &Code);
                    const bool Memory = Target.child_.MemoryLimitHit();
                    stop(Target);
                    if (Code == IdleExitCode && !Memory) {
                        // 유휴 종료와 요청이 엇갈렸다: 요청은 읽히지 않았으므로 새 워커로 다시 보낸다.
                        count(&Statistics::idleRestarts_);
                        break;
                    }
                    if (Memory) {
                        count(&Statistics::memoryLimits_);
                        return ExtractOutcome::Fail(ExtractFailure::MemoryLimit, QStringLiteral("job-memory-limit"));
                    }
                    count(&Statistics::crashes_);
                    return ExtractOutcome::Fail(ExtractFailure::Crash, QStringLiteral("exit 0x%1").arg(quint32(Code), 8, 16, QLatin1Char('0')));
                }
                if (Wait == WAIT_FAILED) {
                    count(&Statistics::crashes_);
                    return Fail(ExtractFailure::Crash, Win32Text("extract-wait"));
                }
            }
        }
        count(&Statistics::crashes_);
        return ExtractOutcome::Fail(ExtractFailure::Crash, QStringLiteral("worker-exited"));
    }

    ExtractOutcome ExtractSupervisor::Extract(QByteArrayView Bytes, ExtractFormat Format, quint32 MaxChars, const std::atomic_bool& Cancel,
        QByteArrayView ContentKey)
    {
        if (Bytes.isEmpty()) return ExtractOutcome::Fail(ExtractFailure::Corrupt, QStringLiteral("empty-input"));
        if (Bytes.size() > qsizetype(MaxExtractInput)) return ExtractOutcome::Fail(ExtractFailure::TooLarge, QStringLiteral("input-size"));
        const bool TestFormat = quint32(Format) >= quint32(ExtractFormat::TestCrash);
        if (Format == ExtractFormat::None || (TestFormat && !options_.testHooks_))
            return ExtractOutcome::Fail(ExtractFailure::Unsupported, QStringLiteral("format"));
        MaxChars = std::clamp<quint32>(MaxChars, 1, MaxExtractChars);
        return dispatch(Bytes, Format, MaxChars, Cancel, ContentKey, nullptr);
    }

    ExtractOutcome ExtractSupervisor::ExtractTags(TagRangeSource& Source, QByteArrayView Extension, const std::atomic_bool& Cancel)
    {
        if (!Source.Valid() || Extension.isEmpty() || Extension.size() > 16)
            return ExtractOutcome::Fail(ExtractFailure::Corrupt, "range-source");
        return dispatch(Extension, ExtractFormat::None, meta::limits::ResponseBytes, Cancel, {}, &Source);
    }

    ExtractOutcome ExtractSupervisor::dispatch(QByteArrayView Bytes, ExtractFormat Format, quint32 MaxChars,
        const std::atomic_bool& Cancel, QByteArrayView ContentKey, TagRangeSource* Source)
    {
        QByteArray Key;
        if (!ContentKey.isEmpty()) Key = ContentKey.toByteArray() + char(quint8(Format));
        Slot* Target = nullptr;
        {
            std::unique_lock Guard(lock_);
            if (!Key.isEmpty()) {
                if (const auto It = failures_.constFind(Key); It != failures_.cend()) {
                    ++stats_.cacheHits_;
                    return *It;
                }
            }
            for (;;) {
                if (Cancel) {
                    ++stats_.cancelled_;
                    return ExtractOutcome::Fail(ExtractFailure::Cancelled, QStringLiteral("cancelled"));
                }
                if (shutdown_) return ExtractOutcome::Fail(ExtractFailure::Unavailable, QStringLiteral("shutdown"));
                for (auto& Candidate : slots_) {
                    if (!Candidate->busy_) {
                        Target = Candidate.get();
                        break;
                    }
                }
                if (Target) break;
                free_.wait_for(Guard, std::chrono::milliseconds(50));
            }
            Target->busy_ = true;
        }
        auto Result = run(*Target, Bytes, Format, MaxChars, Cancel, Source);
        {
            std::lock_guard Guard(lock_);
            Target->busy_ = false;
            ++stats_.documents_;
            // 같은 실행 안에서 다시 열 필요가 없는 실패만 남긴다. 취소·워커 기동 실패는 문서 탓이 아니다.
            if (!Key.isEmpty() && !Result.Ok() && Result.failure_ != ExtractFailure::Cancelled && Result.failure_ != ExtractFailure::Unavailable) {
                if (failures_.size() >= qsizetype(options_.failureCache_)) failures_.clear();
                failures_.insert(Key, Result);
            }
        }
        free_.notify_all();
        return Result;
    }

    ExtractOutcome ExtractSupervisor::Extract(const QString& Path, ExtractFormat Format, quint32 MaxChars, const std::atomic_bool& Cancel)
    {
        const auto File = OpenLocalFile(Path, 0);
        if (File == INVALID_HANDLE_VALUE) return ExtractOutcome::Fail(ExtractFailure::Corrupt, QStringLiteral("open"));
        const auto Close = qScopeGuard([&] { CloseHandle(File); });
        LARGE_INTEGER Size{};
        if (!GetFileSizeEx(File, &Size)) return ExtractOutcome::Fail(ExtractFailure::Corrupt, QStringLiteral("size"));
        if (Size.QuadPart > MaxExtractInput) return ExtractOutcome::Fail(ExtractFailure::TooLarge, QStringLiteral("input-size"));
        QByteArray Bytes(Size.QuadPart + 1, Qt::Uninitialized);
        DWORD Done{};
        if (!ReadFile(File, Bytes.data(), DWORD(Bytes.size()), &Done, nullptr) || Done != Size.QuadPart)
            return ExtractOutcome::Fail(ExtractFailure::Corrupt, QStringLiteral("read"));
        Bytes.resize(Done);
        return Extract(QByteArrayView(Bytes), Format, MaxChars, Cancel);
    }
}
