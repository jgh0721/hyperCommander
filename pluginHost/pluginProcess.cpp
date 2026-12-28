#include "stdafx.h"
#include "pluginProcess.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagPatch.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/backend/heifModule.hpp"
#include "UniqueLibs/packageVerification.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "commonLibs/document/documentHostProtocol.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "commonLibs/meta/metaTypes.hpp"
#include "commonLibs/win/restrictedEnvironment.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "restrictedProcess.hpp"
#include "sessionClient.hpp"
#include "viewerRuntimeClient.hpp"
#include "viewerHostRuntime.hpp"
#include "archiveCodec.hpp"
#include <cstring>
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#include <QScopeGuard>
#include <QJsonArray>
#include <sddl.h>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QUuid>
#include <thread>
#include <QTemporaryDir>
#include <QXmlStreamWriter>
#include <QScopeGuard>
#include <condition_variable>

namespace hc::plugins
{
    using namespace storage;
    namespace
    {
        OperationContext Bound(OperationContext Context, std::uint32_t Milliseconds)
        { Context.deadline_ = std::min(Context.deadline_, std::chrono::steady_clock::now() + std::chrono::milliseconds(Milliseconds)); return Context; }
        std::wstring Quote(const QString& Value)
        {
            std::wstring Out = L"\""; unsigned Slashes = 0;
            for (auto Ch : Value.toStdWString())
            {
                if (Ch == L'\\') { ++Slashes; continue; }
                Out.append(Ch == L'"' ? Slashes * 2 + 1 : Slashes, L'\\'); Slashes = 0; Out += Ch;
            }
            Out.append(Slashes * 2, L'\\'); return Out + L'"';
        }
        Result<WinHandle> ServerPipe(const QString& Name)
        {
            HANDLE Raw = nullptr; if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Raw)) return HostError("host-token-open", GetLastError());
            WinHandle Token(Raw); DWORD Size = 0; GetTokenInformation(Token.Get(), TokenUser, nullptr, 0, &Size);
            std::vector<std::byte> Data(Size); if (!GetTokenInformation(Token.Get(), TokenUser, Data.data(), Size, &Size)) return HostError("host-token-user", GetLastError());
            LPWSTR Sid = nullptr;
            if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(Data.data())->User.Sid, &Sid)) return HostError("host-token-sid", GetLastError());
            const auto Sddl = L"D:P(A;;GA;;;" + std::wstring(Sid) + L")"; LocalFree(Sid);
            PSECURITY_DESCRIPTOR Descriptor = nullptr;
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1, &Descriptor, nullptr)) return HostError("host-pipe-acl", GetLastError());
            SECURITY_ATTRIBUTES Security{sizeof(Security), Descriptor, FALSE};
            Raw = CreateNamedPipeW(reinterpret_cast<LPCWSTR>(Name.utf16()), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, &Security);
            const auto Error = GetLastError(); LocalFree(Descriptor); WinHandle Pipe(Raw);
            if (!Pipe.Valid()) return HostError("host-pipe-create", Error); return std::move(Pipe);
        }
    }
    struct PluginProcess::State
    {
        mutable std::timed_mutex mutex_;
        mutable std::mutex snapshotMutex_;
        mutable HostSnapshot lastSnapshot_;
        WinHandle pipe_, control_, job_, process_;
        std::unique_ptr<ViewerRuntimeClient> runtime_;
        HostLimits limits_;
        std::unique_ptr<QTemporaryDir> helperConfig_;
        bool helpers_ = false;
        QString helperPath_;
        DWORD pid_ = 0;
        bool viewer_ = false, dopusViewer_ = false;
        HWND viewerParent_ = nullptr, viewerRoot_ = nullptr;
        // Only the exact grants that predated the last detached replacement.
        std::optional<std::pair<HWND, HWND>> detachedOpenGrants_;
        bool documentViewer_ = false;
        std::uint64_t sequence_ = 0;
        std::optional<Error> failure_;
        bool closed_ = false;
        bool ready_ = false, forcedTermination_ = false;
        unsigned archiveOptionsVersion_ = 0;
        std::chrono::steady_clock::time_point lastCall_ = std::chrono::steady_clock::now();
        std::jthread heartbeat_;
        std::mutex sleepMutex_;
        std::condition_variable_any sleep_;
        std::string wfxPlugin_;
        // A second channel references the same Job and process. Its independent
        // sequence, mutex and session handle control a single transfer worker.
        std::unique_ptr<State> transfers_;
        int wfxFlags_ = 0;
        std::atomic_bool backgroundConsent_{false};
        bool tag_ = false, tagWrite_ = false;
        QString epoch_;
        std::atomic<ProviderSessionState> sessionState_{ProviderSessionState::Closed};
        ReadChunk streamReply_;
        // 순서를 기다리는 보통 호출의 수, 지금 채널을 쓰는 보조 호출을 멈추는 손잡이.
        std::atomic_int waiting_ = 0;
        std::mutex auxiliaryMutex_;
        std::optional<std::stop_source> auxiliary_;
        bool preempt()
        {
            std::lock_guard Lock(auxiliaryMutex_);
            if (!auxiliary_) return false;
            auxiliary_->request_stop();
            return true;
        }
        Result<std::unique_lock<std::timed_mutex>> acquire(const OperationContext& Caller, Turn Order = Turn::Request)
        {
            // A queued call must honour its own cancellation/deadline even while
            // another long archive call owns the pipe. A plain mutex ignores both.
            const bool Limited = !runtime_ && Order == Turn::Request;
            auto Context = Limited ? Bound(Caller, limits_.requestMs_) : Caller;
            if (Order != Turn::Auxiliary) ++waiting_;
            const auto Leave = qScopeGuard([&] { if (Order != Turn::Auxiliary) --waiting_; });
            std::unique_lock Lock(mutex_, std::defer_lock);
            for (;;) {
                // 화면을 꾸미는 호출 때문에 목록이나 전송이 '응답 없음'으로 끝나지 않게 한다.
                if (Order != Turn::Auxiliary && preempt() && Limited) Context = Bound(Caller, limits_.requestMs_);
                if (const auto Stop = Context.Check({"plugin-host"})) return *Stop;
                if (Order == Turn::Auxiliary && waiting_ > 0) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
                if (Lock.try_lock_for(std::chrono::milliseconds(20))) break;
            }
            if (const auto Stop = Context.Check({"plugin-host"})) return *Stop;
            return std::move(Lock);
        }
        void fail(Error Error)
        {
            if (!failure_) failure_ = std::move(Error);
            sessionState_ = ProviderSessionState::Faulted;
            // Preserve an OS crash exit code when the broken pipe wins the race
            // with process termination. Hung/live jobs still get bounded teardown.
            if (job_.Valid() && (helpers_ || !process_.Valid() || WaitForSingleObject(process_.Get(), 100) == WAIT_TIMEOUT))
            { forcedTermination_ = true; TerminateJobObject(job_.Get(), 0xe0000001); }
        }
        Result<QJsonObject> call(WireKind Kind, const QByteArray& Payload, OperationContext Context, const QByteArray& Binary = {}, std::uint32_t CancelGraceMs = 0)
        {
            if (failure_) return *failure_;
            if (closed_) return HostError("host-closed");
            // Nothing was sent yet, so a cancelled caller must not end the host for the others.
            if (const auto Stop = Context.Check({"plugin-host"})) return *Stop;
            if (runtime_) return runtime_->Call(Kind, ++sequence_, Payload, Context);
            // In-process WCX writers also stream and verify multi-GiB images.
            // The write budget is independent of permission to spawn helpers.
            const auto RequestBudget = Context.passwordPrompt_ ? std::max(limits_.requestMs_, 180000u) : limits_.requestMs_;
            const bool Session = !epoch_.isEmpty() && (IsArchiveCommand(Kind) || IsDataCommand(Kind) || IsSessionCommand(Kind));
            if (!Session && Kind != WireKind::PluginConfigure) Context = Bound(Context, Kind == WireKind::Hello ? limits_.startupMs_ : (Kind == WireKind::ArchiveUpdateApply ? limits_.archiveWriteMs_ : RequestBudget));
            const auto Sequence = ++sequence_;
            Result<Unit> Sent = Unit{};
            Result<WireFrame> Reply = HostError("host-no-response");
            if (Session)
            {
                sessionState_ = ProviderSessionState::Busy;
                Reply = CallSession(pipe_.Get(), process_.Get(), epoch_, Sequence, Kind, QJsonDocument::fromJson(Payload).object(), Binary, Context,
                    limits_.requestMs_, limits_.noProgressMs_, std::max(limits_.cancelGraceMs_, CancelGraceMs),
                    [this](bool Waiting) { sessionState_ = Waiting ? ProviderSessionState::AwaitingInteraction : ProviderSessionState::Busy; }, wfxPlugin_);
                sessionState_ = ProviderSessionState::Ready;
            }
            else
            {
                Sent = WriteFrame(pipe_.Get(), process_.Get(), Kind, Sequence, Payload, Context);
                if (!Sent.HasValue()) { fail(Sent.Failure()); return *failure_; }
                Reply = ReadFrame(pipe_.Get(), process_.Get(), Context);
            }
            unsigned Prompts = 0;
            while (Reply.HasValue() && Reply.Value().header_.kind_ == WireKind::ArchivePassword)
            {
                if (!IsArchiveCommand(Kind) || Reply.Value().header_.sequence_ != Sequence
                    || ++Prompts > (Kind == WireKind::ArchiveNext ? 13312u : Kind == WireKind::ArchiveUpdateApply ? 208u : 104u))
                { fail(HostError("host-password-envelope")); return *failure_; }
                const auto Query = QJsonDocument::fromJson(Reply.Value().payload_).object();
                if (Query.size() != 2 || !Query["archive"].isString() || Query["archive"].toString().size() > 32768
                    || Query["archive"].toString().contains(QChar::Null) || Query["attempt"].toInt() < 1 || Query["attempt"].toInt() > 104)
                { fail(HostError("host-password-payload")); return *failure_; }
                Result<Password> Answer = Error{ErrorCategory::AccessDenied, "archive-password-required", {"wcx"}, {}, true};
                if (Context.passwordPrompt_) {
                    try { Answer = Context.passwordPrompt_(Query["archive"].toString().toStdString(), unsigned(Query["attempt"].toInt()), Context); }
                    catch (...) { Answer = Error{ErrorCategory::Internal, "archive-password-callback-failed", {"wcx"}}; }
                }
                if (!Answer.HasValue()) { fail(Answer.Failure()); return *failure_; }
                auto Text = QString::fromStdString(Answer.Value().Value());
                if (Text.size() > 4096 || Text.contains(QChar::Null)) { Text.fill(QChar::Null); fail(HostError("host-password-size")); return *failure_; }
                auto Bytes = QJsonDocument(QJsonObject{{"accepted", true}, {"password", Text}}).toJson(QJsonDocument::Compact); Text.fill(QChar::Null);
                Sent = WriteFrame(pipe_.Get(), process_.Get(), WireKind::ArchivePassword, Sequence, Bytes, Context); Bytes.fill(0);
                if (!Sent.HasValue()) { fail(Sent.Failure()); return *failure_; }
                Reply = ReadFrame(pipe_.Get(), process_.Get(), Context);
            }
            if (!Reply.HasValue()) { fail(Reply.Failure()); return *failure_; }
            if (tag_ && Reply.Value().payload_.size() > meta::limits::ResponseBytes) {
                fail(HostError("tag-response-limit")); return *failure_;
            }
            if (Session && Reply.Value().header_.kind_ == WireKind::StreamData)
            {
                if (Kind != WireKind::StreamRead || Reply.Value().payload_.isEmpty() || (Reply.Value().payload_[0] != 0 && Reply.Value().payload_[0] != 1))
                { fail(HostError("host-stream-response")); return *failure_; }
                streamReply_.eof_ = Reply.Value().payload_[0] == 1;
                streamReply_.bytes_.resize(Reply.Value().payload_.size() - 1);
                std::memcpy(streamReply_.bytes_.data(), Reply.Value().payload_.constData() + 1, streamReply_.bytes_.size());
                lastCall_ = std::chrono::steady_clock::now(); return QJsonObject{};
            }
            if (Reply.Value().header_.sequence_ != Sequence || (Reply.Value().header_.kind_ != WireKind::Response && Reply.Value().header_.kind_ != WireKind::Failure))
            { fail(HostError("host-response-mismatch")); return *failure_; }
            QJsonParseError Parse; const auto Document = QJsonDocument::fromJson(Reply.Value().payload_, &Parse);
            if (Parse.error != QJsonParseError::NoError || !Document.isObject()) { fail(HostError("host-response-json")); return *failure_; }
            if (Kind == WireKind::ArchiveUpdateApply && helpers_)
            {
                // A WCX return alone is insufficient for a plugin that delegates
                // updates. Keep staging inputs alive until every helper exits.
                auto HelperProgressAt = std::chrono::steady_clock::now();
                std::map<DWORD, std::uint64_t> HelperTicks;
                for (;;)
                {
                    if (const auto Stop = Context.Check({"plugin-host"})) { fail(*Stop); return *failure_; }
                    if (Session && limits_.noProgressMs_ && std::chrono::steady_clock::now() - HelperProgressAt > std::chrono::milliseconds(limits_.noProgressMs_))
                    { fail(HostError("host-helper-no-progress")); return *failure_; }
                    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION Accounting{};
                    if (!QueryInformationJobObject(job_.Get(), JobObjectBasicAccountingInformation, &Accounting, sizeof(Accounting), nullptr))
                    { fail(HostError("host-helper-accounting", GetLastError())); return *failure_; }
                    if (Accounting.ActiveProcesses <= 1) break;
                    alignas(JOBOBJECT_BASIC_PROCESS_ID_LIST) std::byte Buffer[sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + sizeof(ULONG_PTR) * 4]{};
                    auto* Processes = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(Buffer);
                    if (!QueryInformationJobObject(job_.Get(), JobObjectBasicProcessIdList, Processes, sizeof(Buffer), nullptr))
                    { fail(HostError("host-helper-process-list", GetLastError())); return *failure_; }
                    bool Busy = false;
                    wchar_t System[MAX_PATH]{}; GetSystemDirectoryW(System, MAX_PATH);
                    const auto Console = QDir::cleanPath(QString::fromWCharArray(System) + "/conhost.exe");
                    for (DWORD Index = 0; Index < Processes->NumberOfProcessIdsInList; ++Index)
                    {
                        const auto Pid = DWORD(Processes->ProcessIdList[Index]); if (Pid == pid_) continue;
                        WinHandle Child(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid));
                        if (!Child.Valid()) { if (GetLastError() == ERROR_INVALID_PARAMETER) continue; fail(HostError("host-helper-process-open", GetLastError())); return *failure_; }
                        if (WaitForSingleObject(Child.Get(), 0) == WAIT_OBJECT_0) continue;
                        wchar_t Path[32768]{}; DWORD Size = DWORD(std::size(Path));
                        if (!QueryFullProcessImageNameW(Child.Get(), 0, Path, &Size))
                        { fail(HostError("host-helper-process-path", GetLastError())); return *failure_; }
                        const auto Image = QDir::fromNativeSeparators(QString::fromWCharArray(Path, Size));
                        // Total7zip allocates a hidden console that lasts until
                        // host shutdown. It is infrastructure, not a write task.
                        if (Image.compare(Console, Qt::CaseInsensitive) == 0) continue;
                        if (Image.compare(helperPath_, Qt::CaseInsensitive) != 0)
                        { fail(HostError("host-unexpected-child")); return *failure_; }
                        FILETIME Created{}, Exited{}, Kernel{}, User{};
                        if (GetProcessTimes(Child.Get(), &Created, &Exited, &Kernel, &User)) {
                            const auto Ticks = ((std::uint64_t(Kernel.dwHighDateTime) << 32) | Kernel.dwLowDateTime)
                                + ((std::uint64_t(User.dwHighDateTime) << 32) | User.dwLowDateTime);
                            if (!HelperTicks.contains(Pid) || Ticks > HelperTicks[Pid]) HelperProgressAt = std::chrono::steady_clock::now();
                            HelperTicks[Pid] = Ticks;
                        }
                        Busy = true;
                    }
                    if (!Busy) break;
                    // The WCX call has returned, so the host can answer pings.
                    // Keep its idle pipe deadline alive during a long helper
                    // wait and still detect a host that stops responding.
                    if (std::chrono::steady_clock::now() - lastCall_ >= std::chrono::milliseconds(limits_.heartbeatMs_))
                    {
                        auto Alive = call(WireKind::Ping, {}, Bound(Context, limits_.heartbeatMs_));
                        if (!Alive.HasValue()) return Alive;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
            }
            lastCall_ = std::chrono::steady_clock::now();
            if (Reply.Value().header_.kind_ == WireKind::Failure)
            {
                const auto Code = Document.object()["code"].toString();
                if (Code.isEmpty() || Code.size() > 256) { fail(HostError("host-error-envelope")); return *failure_; }
                auto Failure = HostError(Code.toUtf8().constData());
                const auto Category = Document.object()["category"].toInt(-1);
                if (Category < 0 || Category > static_cast<int>(ErrorCategory::Internal)) { fail(HostError("host-error-category")); return *failure_; }
                Failure.category_ = static_cast<ErrorCategory>(Category); Failure.provider_.value_ = Document.object()["provider"].toString().toStdString();
                Failure.retryable_ = Document.object()["retryable"].toBool(); Failure.userAction_ = Document.object()["userAction"].toString().toStdString();
                return Failure;
            }
            return Document.object();
        }
    };
    PluginProcess::PluginProcess(std::unique_ptr<State> Value) : state_(std::move(Value)) {}
    PluginProcess::~PluginProcess() { Close(); }
    Result<std::unique_ptr<PluginProcess>> PluginProcess::Start(const QString& Executable, const QString& ManifestPath,
        const PluginApproval& Approval, HostLimits Limits, OperationContext Context, const QString& DefaultIniPath, const QJsonObject& ImageArchiveEndpoint,
        const std::optional<QString>& ConfiguredArchiveBinary, HANDLE StateEvent)
    {
        if (Limits.startupMs_ < 100 || Limits.startupMs_ > 60000 || Limits.requestMs_ < 100 || Limits.requestMs_ > 60000
            || Limits.archiveWriteMs_ < 100 || Limits.archiveWriteMs_ > 3600000
            || Limits.cancelGraceMs_ < 100 || Limits.cancelGraceMs_ > 60000
            || Limits.heartbeatMs_ < 100 || Limits.heartbeatMs_ > 60000)
            return HostError("host-invalid-limits");
        const auto CallerContext = Context;
        Context = Bound(Context, Limits.startupMs_);
        const auto ApprovedFormat = Approval.reviewed_.format_;
        const bool Viewer = ApprovedFormat == PluginFormat::Wlx || ApprovedFormat == PluginFormat::DopusViewer;
        auto Inspected = InspectManifestFile(ManifestPath, Context,
            Viewer ? ManifestInspection::Paths : ManifestInspection::Complete);
        if (!Inspected.HasValue()) return Inspected.Failure();
        if (ConfiguredArchiveBinary) {
            const auto Expected = QFileInfo(*ConfiguredArchiveBinary).canonicalFilePath();
            if (Expected.isEmpty() || Expected.compare(Inspected.Value().binaryPath_, Qt::CaseInsensitive) != 0)
                return Error{ErrorCategory::InvalidRequest, "plugin-configured-binary-mismatch", {"wcx"}};
        }
        const auto Format = Inspected.Value().manifest_.format_;
        const bool ArchiveHost = Format == PluginFormat::Wcx || Format == PluginFormat::SevenZip
            || Format == PluginFormat::UnEgg || Format == PluginFormat::DopusVfs;
        if (!ArchiveHost && Limits.memoryBytes_ < 64ULL * 1024 * 1024) return HostError("host-invalid-limits");
        HostProfile Profile; Profile.formats_ = {PluginFormat::Wcx, PluginFormat::Wlx, PluginFormat::Wfx, PluginFormat::Wdx, PluginFormat::DopusVfs, PluginFormat::DopusViewer, PluginFormat::SevenZip, PluginFormat::UnEgg, PluginFormat::Tag};
        Profile.extensions_ = {Extension::ArchiveRead, Extension::ArchiveWrite, Extension::Viewer, Extension::StorageRead, Extension::StorageWrite, Extension::Metadata, Extension::ContentConvert}; Profile.supportsIsolation_ = true;
        auto Admission = Admit(Inspected.Value().manifest_, Approval, Profile); if (!Admission.HasValue()) return Admission.Failure();
        if (Limits.purpose_ == HostPurpose::Configuration && !Admission.Value().permissions_.contains(Permission::UserInterface))
            return HostError("host-configuration-ui-not-approved");
        const auto HostPath = QFileInfo(Executable).canonicalFilePath();
        if (HostPath.isEmpty() || !QFileInfo(HostPath).isFile()) return HostError("host-executable-missing");
        auto Token = RestrictedToken(); if (!Token.HasValue()) return Token.Failure();
        const auto PipeName = "\\\\.\\pipe\\hyperCommander-" + QUuid::createUuid().toString(QUuid::Id128);
        auto Pipe = ServerPipe(PipeName); if (!Pipe.HasValue()) return Pipe.Failure();
        auto Owner = std::unique_ptr<PluginProcess>(new PluginProcess(std::make_unique<State>())); auto& S = *Owner->state_;
        WinHandle TransferPipe;
        if (Format == PluginFormat::Wfx) {
            if (Limits.enableSessionV2_ && Limits.purpose_ == HostPurpose::General) {
                auto Optional = ServerPipe(PipeName + "-wfx");
                if (Optional.HasValue()) TransferPipe = std::move(Optional.Value());
            }
            S.wfxPlugin_ = Approval.reviewed_.id_ + ":" + Approval.reviewed_.sha256_;
            Limits.cancelGraceMs_ = 10000;
        }
        S.tag_ = Format == PluginFormat::Tag;
        S.tagWrite_ = S.tag_ && Limits.purpose_ == HostPurpose::General
            && Admission.Value().permissions_.contains(Permission::WriteContent);
        if (S.tag_) {
            if (!Limits.enableSessionV2_) return HostError("tag-v2-required");
            Limits.memoryBytes_ = std::min<std::uint64_t>(Limits.memoryBytes_,meta::limits::HostBytes);
            Limits.noProgressMs_ = meta::limits::FileMs;
            Limits.cancelGraceMs_ = meta::limits::CancelMs;
        }
        S.documentViewer_ = Inspected.Value().manifest_.id_ == "builtin.hyperviewer" && Inspected.Value().manifest_.compatibility_ == "hyperviewer-v1"
            && QFileInfo(Inspected.Value().binaryPath_).canonicalFilePath().compare(
                QFileInfo(QCoreApplication::applicationDirPath() + '/' + hc::layout::HyperViewerPackage + "/HyperViewer.dll").canonicalFilePath(), Qt::CaseInsensitive) == 0;
        S.helpers_ = !Inspected.Value().manifest_.helpers_.empty() || S.documentViewer_;
        if (!Inspected.Value().helperPaths_.empty()) S.helperPath_ = Inspected.Value().helperPaths_.front();
        // The reviewed built-in viewer lets Qt and the OS decide whether image
        // allocations fit. Third-party plugins retain their fixed Job quota.
        if (Inspected.Value().manifest_.id_ == "builtin.hyperviewer" && Inspected.Value().manifest_.compatibility_ == "hyperviewer-v1")
            {
            const HostLimits Default;
            if (Limits.requestMs_ == Default.requestMs_) Limits.requestMs_ = document::HostExchangeTimeoutMs + 5000;
            if (Limits.startupMs_ == Default.startupMs_) Limits.startupMs_ = 15000;
        }
        S.limits_ = Limits; S.pipe_ = std::move(Pipe.Value()); S.job_.Reset(CreateJobObjectW(nullptr, nullptr));
        S.viewer_ = Inspected.Value().manifest_.format_ == PluginFormat::Wlx || Inspected.Value().manifest_.format_ == PluginFormat::DopusViewer;
        S.dopusViewer_ = Inspected.Value().manifest_.format_ == PluginFormat::DopusViewer;
        const bool UiRuntime = S.viewer_ || Limits.purpose_ == HostPurpose::Configuration;
        QString ControlName, RuntimeEpoch, RuntimeNonce;
        if (UiRuntime) {
            ControlName = "\\\\.\\pipe\\hyperCommander-" + QUuid::createUuid().toString(QUuid::Id128);
            RuntimeEpoch = QUuid::createUuid().toString(QUuid::Id128); RuntimeNonce = QUuid::createUuid().toString(QUuid::Id128);
            auto Control = ServerPipe(ControlName); if (!Control.HasValue()) return Control.Failure(); S.control_ = std::move(Control.Value());
        }
        if (!S.job_.Valid()) return HostError("host-job-create", GetLastError());
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION Job{};
        Job.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        // The built-in workspace lets Windows manage its process capacity.
        // Third-party hosts retain their reviewed process quota.
        if(S.documentViewer_)Job.BasicLimitInformation.LimitFlags&=~JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        else Job.BasicLimitInformation.ActiveProcessLimit=S.helpers_?3:1;
        if (!S.documentViewer_ && !ArchiveHost) {
            Job.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_PROCESS_MEMORY;
            Job.ProcessMemoryLimit = static_cast<SIZE_T>(Limits.memoryBytes_);
            if (S.helpers_) { Job.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY; Job.JobMemoryLimit = static_cast<SIZE_T>(Limits.memoryBytes_); }
        }
        if (!SetInformationJobObject(S.job_.Get(), JobObjectExtendedLimitInformation, &Job, sizeof(Job))) return HostError("host-job-limits", GetLastError());
        JOBOBJECT_BASIC_UI_RESTRICTIONS Ui{JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD
            | JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | JOB_OBJECT_UILIMIT_GLOBALATOMS | JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_EXITWINDOWS};
        if (Limits.purpose_ == HostPurpose::Configuration) Ui.UIRestrictionsClass &= ~JOB_OBJECT_UILIMIT_HANDLES;
        // Markdown and RST also use sandboxed WebEngine, even without EPUB or
        // RHWP. DESKTOP blocks Chromium's alternate desktop CHECK. Remaining
        // UI limits prevent it from launching the renderer in its own Job.
        // Only the admitted built-in viewer at the canonical package path needs
        // this exception. Keep its restricted token and kill-on-close Job.
        if (S.documentViewer_) Ui.UIRestrictionsClass = 0;
        if (!SetInformationJobObject(S.job_.Get(), JobObjectBasicUIRestrictions, &Ui, sizeof(Ui))) return HostError("host-job-ui", GetLastError());
        // An unprivileged host cannot OpenProcess on an elevated parent. Give
        // it only a lifetime/identity handle, through an explicit inheritance
        // list; never grant access to the parent's memory or termination rights.
        HANDLE ParentRaw = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &ParentRaw,
            SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0)) return HostError("host-parent-handle", GetLastError());
        WinHandle ParentMonitor(ParentRaw);
        auto Command = Quote(HostPath) + L" " + Quote(PipeName) + L" " + std::to_wstring(GetCurrentProcessId())
            + L" " + std::to_wstring(reinterpret_cast<std::uintptr_t>(ParentMonitor.Get()));
        // Native nonvisual host receives no application secrets or Qt/plugin path
        // overrides. Its DLL search policy is configured before loading a plugin.
        // Children such as the HyperViewer workspace inherit this block.
        auto Variables = hc::win::RestrictedEnvironment(qEnvironmentVariable("SystemRoot") + "/System32");
        if (S.viewer_) {
            const auto Endpoint = qEnvironmentVariable(hc::packages::VerificationEndpoint);
            if (!Endpoint.isEmpty() && !qEnvironmentVariableIsSet(hc::packages::VerifyEachOpen))
                Variables << QString::fromLatin1(hc::packages::VerificationEndpoint) + '=' + Endpoint;
            if (qEnvironmentVariableIsSet(hc::packages::VerifyEachOpen))
                Variables << QString::fromLatin1(hc::packages::VerifyEachOpen) + "=1";
        }
        if (S.helpers_ && Inspected.Value().manifest_.compatibility_ == "hyperviewer-v1")
            Variables << "HC_DOCUMENT_CONFIG_DIR=" + hc::settings::DocumentPaths().directory_;
        if(S.documentViewer_ && Inspected.Value().manifest_.id_=="builtin.hyperviewer") {
            // 휴대용 설정 자체가 공유 폴더여도 보관본은 이 PC에서만 읽고 쓴다. 설정별로 폴더를 나눈다.
            const auto Config = hc::settings::DocumentPaths().directory_;
            if (native::NetworkLocation({LocatorKind::Local, Config.toStdString()})) {
                const auto Local = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
                if (Local.isEmpty() || native::NetworkLocation({LocatorKind::Local, Local.toStdString()}))
                    return HostError("document-local-recovery-unavailable");
                const auto Key = hc::crypto::Sha256::Hash(QDir::cleanPath(Config).toCaseFolded().toUtf8()).toHex();
                Variables << "HC_VIEWER_LOCAL_RECOVERY=" + Local + "/HyperCommander/viewer/" + QString::fromLatin1(Key) + "/recovery";
            }
#ifdef HC_TEST_VIEWER_SCALE
            const auto Scale = qEnvironmentVariable("QT_SCALE_FACTOR").toDouble();
            if (Scale >= 0.5 && Scale <= 4.0)
                Variables << "QT_SCALE_FACTOR=" + QString::number(Scale);
#endif
            // Opt-in stage timing must cross the isolated built-in viewer boundary.
            // Keep the restricted environment unchanged for third-party plugins.
            for(const auto* Name:{"HC_DOCUMENT_TRACE","HC_IMAGE_TRACE"}) {
                const auto Trace=qEnvironmentVariable(Name);
                if(!Trace.isEmpty() && QDir::isAbsolutePath(Trace) && !Trace.contains(QChar::Null))
                    Variables << QString::fromLatin1(Name)+'='+Trace;
            }
        }
        if(!ImageArchiveEndpoint.isEmpty()){
            if(!S.documentViewer_)return HostError("image-archive-viewer-required");
            Variables << "HC_IMAGE_ARCHIVE_BROKER="+QString::fromLatin1(QJsonDocument(ImageArchiveEndpoint).toJson(QJsonDocument::Compact).toBase64());
        }
        QString HelperIni;
        if (S.helpers_ && Inspected.Value().manifest_.compatibility_ == "total7zip")
        {
            QString Directory;
            const bool Persistent = !DefaultIniPath.isEmpty();
            if (Persistent) {
                if (!QDir::isAbsolutePath(DefaultIniPath) || DefaultIniPath.contains(QChar::Null)) return HostError("host-helper-config-path");
                HelperIni = DefaultIniPath; Directory = QFileInfo(HelperIni).absolutePath();
                if (!QDir().mkpath(Directory)) return HostError("host-helper-config-directory");
            } else {
                S.helperConfig_ = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/hc-total7zip-XXXXXX");
                if (!S.helperConfig_->isValid()) return HostError("host-helper-config-directory");
                Directory = S.helperConfig_->path(); HelperIni = hc::defaults::PluginHelperIniFile(S.helperConfig_->path());
            }
            if (!QFileInfo::exists(HelperIni)) {
                QFile Ini(HelperIni); if (!Ini.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return HostError("host-helper-config-write");
                if (Ini.write("[Configuration]\r\nUseIniInProgramDir=0\r\n") < 0) return HostError("host-helper-config-write");
            }
            const auto ConfigPath = QDir(Directory).filePath("Total7zip.xml");
            const auto ExistingConfig = QDir(QFileInfo(Inspected.Value().binaryPath_).absolutePath()).filePath("Total7zip.xml");
            // An existing plugin configuration is opaque. Copy it once without
            // interpreting it; subsequent configuration dialogs own this file.
            if (Persistent && !QFileInfo::exists(ConfigPath) && QFileInfo::exists(ExistingConfig)
                && !QFile::copy(ExistingConfig, ConfigPath)) return HostError("host-helper-config-copy");
            if (!QFileInfo::exists(ConfigPath)) {
            QFile Config(ConfigPath);
            if (!Config.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return HostError("host-helper-config-write");
            QXmlStreamWriter Xml(&Config); Xml.writeStartDocument(); Xml.writeStartElement("settings");
            Xml.writeEmptyElement("path64bit");
            Xml.writeAttribute("path_7zG_exe", QDir::toNativeSeparators(Inspected.Value().helperPaths_.front()));
            Xml.writeAttribute("path_7z_dll", QDir::toNativeSeparators(QDir(QFileInfo(ManifestPath).absolutePath()).filePath("64/7z.dll")));
            Xml.writeEmptyElement("compression"); Xml.writeAttribute("save", Persistent ? "1" : "0"); Xml.writeAttribute("alwaysWait7zip", "1");
            Xml.writeAttribute("deleteToRecycleBin", "0"); Xml.writeAttribute("askByContent", "0");
            Xml.writeEmptyElement("passwords"); Xml.writeAttribute("save", "0");
            Xml.writeEndElement(); Xml.writeEndDocument();
            if (Xml.hasError() || !Config.flush()) return HostError("host-helper-config-write");
            }
            Variables << "COMMANDER_INI=" + QDir::toNativeSeparators(HelperIni)
                << "COMMANDER_PATH=" + QDir::toNativeSeparators(Directory);
        }
        Variables.sort(Qt::CaseInsensitive); std::wstring Environment;
        for (const auto& Variable : Variables) { Environment += Variable.toStdWString(); Environment += L'\0'; } Environment += L'\0';
        STARTUPINFOEXW Startup{}; Startup.StartupInfo.cb = sizeof(Startup);
        Startup.StartupInfo.dwFlags = STARTF_USESHOWWINDOW; Startup.StartupInfo.wShowWindow = SW_HIDE;
        SIZE_T AttributeBytes = 0; InitializeProcThreadAttributeList(nullptr, 1, 0, &AttributeBytes);
        std::vector<std::byte> AttributeStorage(AttributeBytes);
        Startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(AttributeStorage.data());
        if (!InitializeProcThreadAttributeList(Startup.lpAttributeList, 1, 0, &AttributeBytes)) return HostError("host-startup-attributes", GetLastError());
        const auto DeleteAttributes = qScopeGuard([&] { DeleteProcThreadAttributeList(Startup.lpAttributeList); });
        if (!UpdateProcThreadAttribute(Startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &ParentRaw, sizeof(ParentRaw), nullptr, nullptr))
            return HostError("host-inherit-parent", GetLastError());
        // Windows applies STARTF_USESHOWWINDOW to the first native dialog too.
        // A WLX can display a password prompt before ListLoadW returns. Let
        // approved interactive hosts show that first dialog without activation.
        const bool ShowsFirstDialog = Format == PluginFormat::Wcx || Limits.purpose_ == HostPurpose::Configuration
            || (Format == PluginFormat::Wlx && Limits.purpose_ == HostPurpose::InteractiveViewer);
        if (ShowsFirstDialog && Inspected.Value().manifest_.permissions_.contains(Permission::UserInterface))
            Startup.StartupInfo.wShowWindow = SW_SHOWNOACTIVATE;
        PROCESS_INFORMATION Process{};
        SECURITY_ATTRIBUTES ProcessSecurity{};
        auto Security = restrictedSecurity(Token.Value().Get(), ProcessSecurity);
        if (!Security.HasValue()) return Security.Failure();
        const auto FreeDescriptor = qScopeGuard([&] { LocalFree(ProcessSecurity.lpSecurityDescriptor); });
        if (!CreateProcessAsUserW(Token.Value().Get(), reinterpret_cast<LPCWSTR>(HostPath.utf16()), Command.data(), &ProcessSecurity, &ProcessSecurity, TRUE,
            CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, Environment.data(), reinterpret_cast<LPCWSTR>(QFileInfo(HostPath).absolutePath().utf16()), &Startup.StartupInfo, &Process))
            return HostError("host-process-create", GetLastError());
        S.process_.Reset(Process.hProcess); S.pid_ = Process.dwProcessId; WinHandle Thread(Process.hThread);
        if (!AssignProcessToJobObject(S.job_.Get(), S.process_.Get())) { const auto Error = GetLastError(); TerminateProcess(S.process_.Get(), 0xe0000002); return HostError("host-job-assign", Error); }
        if (ResumeThread(Thread.Get()) == DWORD(-1)) return HostError("host-process-resume", GetLastError());
        WinHandle Event(CreateEventW(nullptr, TRUE, FALSE, nullptr)); if (!Event.Valid()) return HostError("host-pipe-event", GetLastError());
        OVERLAPPED Pending{}; Pending.hEvent = Event.Get();
        if (!ConnectNamedPipe(S.pipe_.Get(), &Pending))
        {
            const auto Error = GetLastError();
            if (Error == ERROR_IO_PENDING) { auto Wait = WaitPipe(S.pipe_.Get(), Pending, S.process_.Get(), Context); if (!Wait.HasValue()) return Wait.Failure(); }
            else if (Error != ERROR_PIPE_CONNECTED) return HostError("host-pipe-connect", Error);
        }
        ULONG Peer = 0; if (!GetNamedPipeClientProcessId(S.pipe_.Get(), &Peer) || Peer != S.pid_) return HostError("host-pipe-peer");
        if (UiRuntime) {
            QJsonObject Declaration{{"profile", "viewer-ui/1"}, {"control", ControlName}, {"epoch", RuntimeEpoch},
                {"nonce", RuntimeNonce}, {"heartbeatMs", int(Limits.heartbeatMs_)}};
            // The helper can only signal it. Without it the session falls back to its slow poll.
            HANDLE Remote = nullptr;
            if (StateEvent && S.documentViewer_ && DuplicateHandle(GetCurrentProcess(), StateEvent, S.process_.Get(), &Remote,
                EVENT_MODIFY_STATE, FALSE, 0)) Declaration["stateEvent"] = QString::number(quintptr(Remote), 16);
            const auto Hello = RuntimeJson(Declaration);
            auto Sent = WriteFrame(S.pipe_.Get(), S.process_.Get(), WireKind::RuntimeHello, 1, Hello, Context);
            if (!Sent.HasValue()) return HostError("host-runtime-unsupported");
            ResetEvent(Event.Get()); OVERLAPPED Connect{}; Connect.hEvent = Event.Get();
            if (!ConnectNamedPipe(S.control_.Get(), &Connect)) {
                const auto Code = GetLastError();
                if (Code == ERROR_IO_PENDING) {
                    auto Wait = WaitPipe(S.control_.Get(), Connect, S.process_.Get(), Context);
                    if (!Wait.HasValue()) {
                        if (Context.stopToken_.stop_requested()) return *Context.Check({"plugin-host"});
                        return HostError(WaitForSingleObject(S.process_.Get(), 0) == WAIT_OBJECT_0 ? "host-runtime-unsupported" : "host-runtime-handshake-timeout");
                    }
                } else if (Code != ERROR_PIPE_CONNECTED) return HostError("host-control-connect", Code);
            }
            if (!GetNamedPipeClientProcessId(S.control_.Get(), &Peer) || Peer != S.pid_) return HostError("host-control-peer");
            auto ControlHello = ReadFrame(S.control_.Get(), S.process_.Get(), Context, false, ViewerControlLimit, 1000);
            if (!ControlHello.HasValue()) return ControlHello.Failure();
            auto Answer = RuntimeObject(ControlHello.Value().payload_);
            if (!Answer.HasValue() || ControlHello.Value().header_.kind_ != WireKind::ControlHello || ControlHello.Value().header_.sequence_ != 1
                || ControlHello.Value().header_.version_ != ProtocolVersion{1, 0} || Answer.Value().size() != 4
                || Answer.Value()["epoch"] != RuntimeEpoch || Answer.Value()["nonce"] != RuntimeNonce
                || Answer.Value()["profile"] != "viewer-ui/1" || Answer.Value()["processId"].toInteger() != S.pid_) return HostError("host-control-hello");
            Sent = WriteFrame(S.control_.Get(), S.process_.Get(), WireKind::Response, 1, RuntimeJson({{"epoch", RuntimeEpoch}}), Context);
            if (!Sent.HasValue()) return Sent.Failure();
            auto Reply = ReadFrame(S.pipe_.Get(), S.process_.Get(), Context, false, ViewerControlLimit, 1000);
            if (!Reply.HasValue()) return HostError("host-runtime-unsupported");
            if (Reply.Value().header_.kind_ != WireKind::Response || Reply.Value().header_.sequence_ != 1 || Reply.Value().header_.version_ != ProtocolVersion{1, 0}
                || Reply.Value().payload_ != RuntimeJson({{"profile", "viewer-ui/1"}, {"epoch", RuntimeEpoch}})) return HostError("host-runtime-hello");
            S.sequence_ = 1;
            try { S.runtime_ = std::make_unique<ViewerRuntimeClient>(S.pipe_.Get(), S.control_.Get(), S.process_.Get(), S.job_.Get(), RuntimeEpoch, Limits); }
            catch (const std::system_error&) { return HostError("host-runtime-worker-start"); }
        }
        QJsonObject Declaration{{"manifestPath", QFileInfo(ManifestPath).absoluteFilePath()},
            {"manifest", QJsonDocument::fromJson(EncodeManifest(Inspected.Value().manifest_)).object()}};
        if (Limits.purpose_ == HostPurpose::Configuration) Declaration["configuration"] = true;
        if (Format == PluginFormat::Tag) {
            // Index measurements must use the pinned decoder without consulting HKCU.
            if (Limits.purpose_ != HostPurpose::TagInspection) {
                const auto Approval = hc::tag::HeifApproval::Current();
                if (!Approval.path_.isEmpty()) Declaration.insert("heifApproval", Approval.Encode());
            }
        } else {
            const auto Ini = !HelperIni.isEmpty() ? HelperIni : DefaultIniPath.isEmpty()
                ? hc::defaults::LegacyPluginIniFile(S.viewer_, Inspected.Value().manifest_.format_ == PluginFormat::Wcx) : DefaultIniPath;
            if (!QDir::isAbsolutePath(Ini) || Ini.contains(QChar::Null)) return HostError("host-wlx-config-path");
            Declaration.insert("defaultIni", QDir::cleanPath(Ini));
        }
        const auto Hello = QJsonDocument(Declaration).toJson(QJsonDocument::Compact);
        auto Ready = S.call(WireKind::Hello, Hello, UiRuntime ? CallerContext : Context);
        if (!Ready.HasValue()) {
            if (UiRuntime && Ready.Failure().code_ == "host-caller-detached") {
                // Initialization has not received an input document yet. Keep
                // its package/INI/runtime owner until the SDK returns or the
                // independent watchdog reaps it, even if Start's caller left.
                auto Pending = std::shared_ptr<PluginProcess>(std::move(Owner));
                try { std::thread([Pending] { Pending->AwaitPending(); Pending->Close(); }).detach(); }
                catch (const std::system_error&) { Pending->AwaitPending(); Pending->Close(); }
            }
            return Ready.Failure();
        }
        if (!Ready.Value()["inJob"].toBool() || !Ready.Value()["adminDenied"].toBool() || !Ready.Value()["privilegesRemoved"].toBool()) return HostError("host-restriction-verification");
        S.ready_ = true;
        S.archiveOptionsVersion_ = unsigned(Ready.Value()["archiveOptionsVersion"].toInt(0));
        if (Limits.enableSessionV2_ && !S.viewer_ && Ready.Value()["sessionProtocol"].toInt() == 2)
        {
            S.epoch_ = Ready.Value()["sessionEpoch"].toString();
            if (S.epoch_.size() != 32) return HostError("host-session-negotiation");
            S.sessionState_ = ProviderSessionState::Ready;
        }
        if (!S.epoch_.isEmpty() && TransferPipe.Valid() && Ready.Value().contains("wfxEpoch")) {
            const auto Flags = Ready.Value()["wfxFlags"].toInt();
            const auto Epoch = Ready.Value()["wfxEpoch"].toString();
            ULONG Peer = 0;
            // The host opens this pipe before sending its hello reply.
            if (Flags < 1 || Flags > 7 || !(Flags & 3) || Epoch.size() != 32 || Epoch == S.epoch_ ||
                !GetNamedPipeClientProcessId(TransferPipe.Get(), &Peer) || Peer != S.pid_) return HostError("host-wfx-channel");
            auto Lane = std::make_unique<State>();
            const auto Duplicate = [](HANDLE Source, WinHandle& Target) {
                HANDLE Copy = nullptr;
                if (!DuplicateHandle(GetCurrentProcess(), Source, GetCurrentProcess(), &Copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
                    return false;
                Target.Reset(Copy);
                return true;
            };
            if (!Duplicate(S.process_.Get(), Lane->process_) || !Duplicate(S.job_.Get(), Lane->job_))
                return HostError("host-wfx-handles");
            Lane->pipe_ = std::move(TransferPipe);
            Lane->epoch_ = Epoch;
            Lane->limits_ = S.limits_;
            Lane->sessionState_ = ProviderSessionState::Ready;
            Lane->wfxPlugin_ = S.wfxPlugin_;
            S.wfxFlags_ = Flags;
            S.transfers_ = std::move(Lane);
        }
        if (S.tag_ && S.epoch_.isEmpty()) return HostError("tag-v2-required");
        Owner->Snapshot(); // Seed observations before monitoring can own the channel.
        if (!S.runtime_) S.heartbeat_ = std::jthread([State = &S](std::stop_token Stop) {
            while (!Stop.stop_requested())
            {
                { std::unique_lock SleepLock(State->sleepMutex_); State->sleep_.wait_for(SleepLock, Stop, std::chrono::milliseconds(State->limits_.heartbeatMs_), [] { return false; }); }
                if (Stop.stop_requested()) break;
                std::unique_lock Lock(State->mutex_, std::try_to_lock); if (!Lock.owns_lock()) continue;
                if (State->closed_ || State->failure_) break;
                if (std::chrono::steady_clock::now() - State->lastCall_ < std::chrono::milliseconds(State->limits_.heartbeatMs_)) continue;
                // A normal Close lets a small in-flight ping complete so it can
                // subsequently deliver Close and run DLL detach. Cancelling its
                // partially read frame would instead require killing the host.
                auto Reply = State->call(WireKind::Ping, {}, Bound({}, std::min(State->limits_.heartbeatMs_, 500u)));
                if (!Reply.HasValue()) { State->fail(Reply.Failure()); break; }
            }
        });
        return Owner;
    }
    Result<QJsonObject> PluginProcess::Probe(OperationContext Context)
    { auto Lock = state_->acquire(Context); if (!Lock.HasValue()) return Lock.Failure(); return state_->call(WireKind::Probe, {}, Context); }
    Result<QJsonObject> PluginProcess::Ping(OperationContext Context)
    { auto Lock = state_->acquire(Context); if (!Lock.HasValue()) return Lock.Failure(); return state_->call(WireKind::Ping, {}, Context); }
    Result<QJsonObject> PluginProcess::AwaitPending(OperationContext Context)
    {
        auto& S = *state_; auto Lock = S.acquire(Context); if (!Lock.HasValue()) return Lock.Failure();
        if (!S.runtime_) return Error{ErrorCategory::Unsupported, "host-runtime-required"};
        WireKind Kind = WireKind::Hello; auto Result = S.runtime_->AwaitPending(Context, &Kind);
        if (Kind == WireKind::ViewerOpen && !Result.HasValue() && Result.Failure().code_ != "host-caller-detached") {
            const bool UntouchedReplacement = Result.Failure().code_ == "host-cancelled-before-start" && S.detachedOpenGrants_
                && S.detachedOpenGrants_->first == S.viewerParent_ && S.detachedOpenGrants_->second == S.viewerRoot_;
            if (!UntouchedReplacement) {
                if (S.viewerRoot_) UserHandleGrantAccess(S.viewerRoot_, S.job_.Get(), FALSE);
                if (S.viewerParent_) UserHandleGrantAccess(S.viewerParent_, S.job_.Get(), FALSE);
                S.viewerRoot_ = S.viewerParent_ = nullptr;
            }
        }
        if (Kind == WireKind::ViewerOpen && (Result.HasValue() || Result.Failure().code_ != "host-caller-detached")) S.detachedOpenGrants_.reset();
        return Result;
    }
    Result<QJsonObject> PluginProcess::ArchiveCall(WireKind Kind, QJsonObject Request, OperationContext Context)
    {
        if (!IsArchiveCommand(Kind)) return HostError("host-archive-command");
        auto Lock = state_->acquire(Context); if (!Lock.HasValue()) return Lock.Failure(); return state_->call(Kind, QJsonDocument(Request).toJson(QJsonDocument::Compact), Context);
    }
    Result<QJsonObject> PluginProcess::ViewerCall(WireKind Kind, QJsonObject Request, OperationContext Context)
    {
        if (!IsViewerCommand(Kind)) return HostError("host-viewer-command");
        auto Lock = state_->acquire(Context); if (!Lock.HasValue()) return Lock.Failure(); auto& S = *state_;
        if (!S.viewer_ || S.closed_ || S.failure_) return HostError("host-viewer-unavailable");
        std::optional<std::pair<HWND, HWND>> ExistingReplacementGrants;
        if (Kind == WireKind::ViewerOpen)
        {
            bool Parsed = false; const auto Value = Request["parent"].toString().toULongLong(&Parsed, 16);
            const auto Parent = reinterpret_cast<HWND>(static_cast<quintptr>(Value)); DWORD Owner = 0;
            if (!Parsed || !Parent || !GetWindowThreadProcessId(Parent, &Owner) || Owner != GetCurrentProcessId()) return HostError("host-viewer-parent");
            const bool Replacing = S.viewerParent_ && S.runtime_ && S.dopusViewer_ && Parent == S.viewerParent_;
            if (S.viewerParent_ && !Replacing) return HostError("host-viewer-already-open");
            if (Replacing) ExistingReplacementGrants = std::make_pair(S.viewerParent_, S.viewerRoot_);
            JOBOBJECT_BASIC_UI_RESTRICTIONS Ui{};
            if(!QueryInformationJobObject(S.job_.Get(),JobObjectBasicUIRestrictions,&Ui,sizeof(Ui),nullptr))return HostError("host-viewer-ui-policy",GetLastError());
            const bool Restricted=(Ui.UIRestrictionsClass&JOB_OBJECT_UILIMIT_HANDLES)!=0;
            // A grant is valid only for a Job with HANDLES restrictions. The
            // built-in workspace has native desktop UI access.
            if(Restricted && !Replacing){
                if(!UserHandleGrantAccess(Parent,S.job_.Get(),TRUE))return HostError("host-viewer-parent-grant",GetLastError());
                S.viewerParent_=Parent;
            }
            if (Restricted && !Replacing && S.documentViewer_) {
                // The embedded Qt window needs its native activation root. The
                // user-authorized exception grants only this caller-owned root;
                // every other desktop window remains behind HANDLES restrictions.
                const auto Root = GetAncestor(Parent, GA_ROOT); DWORD RootOwner = 0;
                if (Root && Root != Parent && GetWindowThreadProcessId(Root, &RootOwner) && RootOwner == GetCurrentProcessId()) {
                    if (!UserHandleGrantAccess(Root, S.job_.Get(), TRUE)) {
                        const auto Failure = HostError("host-viewer-root-grant", GetLastError());
                        UserHandleGrantAccess(Parent, S.job_.Get(), FALSE); S.viewerParent_ = nullptr; return Failure;
                    }
                    S.viewerRoot_ = Root;
                }
            }
        }
        auto Result = S.call(Kind, QJsonDocument(Request).toJson(QJsonDocument::Compact), Context);
        if (Kind == WireKind::ViewerOpen && !Result.HasValue() && Result.Failure().code_ == "host-caller-detached") S.detachedOpenGrants_ = ExistingReplacementGrants;
        // A queued cancellation never ran prepare_, so its pre-existing viewer
        // and exact grants remain live. Every initial or after-prepare failure
        // still retires the grants; this does not grant another parent/root.
        const bool UntouchedReplacement = Kind == WireKind::ViewerOpen && !Result.HasValue() && Result.Failure().code_ == "host-cancelled-before-start"
            && ExistingReplacementGrants && ExistingReplacementGrants->first == S.viewerParent_ && ExistingReplacementGrants->second == S.viewerRoot_;
        if ((Kind == WireKind::ViewerOpen && !Result.HasValue() && Result.Failure().code_ != "host-caller-detached" && !UntouchedReplacement) || (Kind == WireKind::ViewerClose && Result.HasValue()))
        {
            if (S.viewerRoot_) UserHandleGrantAccess(S.viewerRoot_, S.job_.Get(), FALSE);
            S.viewerRoot_ = nullptr;
            if (S.viewerParent_) UserHandleGrantAccess(S.viewerParent_, S.job_.Get(), FALSE);
            S.viewerParent_ = nullptr;
            S.detachedOpenGrants_.reset();
        }
        return Result;
    }
    namespace {
        std::optional<meta::Revision> revision(uintptr_t File)
        {
            const auto Handle = reinterpret_cast<HANDLE>(File);
            FILE_BASIC_INFO Basic{};
            LARGE_INTEGER Length{};
            if (!Handle || GetFileType(Handle) != FILE_TYPE_DISK || !GetFileSizeEx(Handle,&Length)
                || !GetFileInformationByHandleEx(Handle,FileBasicInfo,&Basic,sizeof Basic)) return {};
            return meta::Revision{Length.QuadPart,Basic.LastWriteTime.QuadPart,Basic.ChangeTime.QuadPart};
        }
    }

    Result<QJsonObject> PluginProcess::TagWriteCopy(uintptr_t Copy, const QString& Format, const QString& Key,
        const QString& Before, const QString& After, OperationContext Context, const QJsonObject& Id3, const QByteArray& Pictures)
    {
        if (!state_->tagWrite_ || state_->epoch_.isEmpty() || !Copy || !hc::tag::writableCopy(reinterpret_cast<HANDLE>(Copy)) || Format.size() > 16 || Key.size() > 200
            || Before.toUtf8().size()>4096 || After.toUtf8().size()>4096) return HostError("tag-write-denied");
        auto Lock = state_->acquire(Context);
        if (!Lock.HasValue()) return Lock.Failure();
        if (state_->failure_) return *state_->failure_;
        HANDLE Remote = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(),reinterpret_cast<HANDLE>(Copy),state_->process_.Get(),
            &Remote,GENERIC_READ | GENERIC_WRITE,FALSE,0)) return HostError("tag-write-duplicate");
        QJsonObject Request{{"op","tag.writeCopy"},{"protocol",meta::Protocol},{"handle",QString::number(reinterpret_cast<uintptr_t>(Remote))},
            {"format",Format},{"key",Key},{"before",Before},{"after",After}};
        auto Options=Id3;
        if (Options.contains("pictureHandle") || Pictures.size()>meta::limits::IndexReadBytes)
            return HostError("tag-write-picture");
        if (!Pictures.isEmpty()) {
            // The host receives a read-only section, never a path to the artwork.
            WinHandle Section(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,DWORD(Pictures.size()),nullptr));
            auto* View=MapViewOfFile(Section.Get(),FILE_MAP_WRITE,0,0,Pictures.size());
            if (!View) return HostError("tag-write-picture");
            std::memcpy(View,Pictures.constData(),Pictures.size());
            UnmapViewOfFile(View);
            HANDLE Mapping=nullptr;
            if (!DuplicateHandle(GetCurrentProcess(),Section.Get(),state_->process_.Get(),&Mapping,FILE_MAP_READ,FALSE,0))
                return HostError("tag-write-duplicate");
            Options["pictureHandle"]=QString::number(reinterpret_cast<uintptr_t>(Mapping));
            Options["pictureSize"]=int(Pictures.size());
        }
        if (!Options.isEmpty()) Request["options"]=Options;
        auto Result = state_->call(WireKind::MetadataWrite,QJsonDocument(Request).toJson(QJsonDocument::Compact),Context);
        if (!Result.HasValue()) state_->fail(Result.Failure());
        return Result;
    }

    Result<QJsonObject> PluginProcess::TagBatch(const QList<TagInput>& Files, OperationContext Context,
        const QStringList& WriteFields, bool Artwork)
    {
        if (!state_->tag_ || state_->epoch_.isEmpty() || Files.isEmpty() || Files.size() > meta::limits::Files
            || WriteFields.size() > meta::limits::Fields || (!WriteFields.isEmpty() && Files.size() != 1)) return HostError("tag-request");
        for (const auto& Id : WriteFields)
            if (!Id.startsWith("tag.") || Id.toUtf8().size()>meta::limits::DictionaryKeyBytes) return HostError("tag-field");
        for (const auto& F : Files)
            if (F.format_.isEmpty() || F.format_.size()>16 || F.cursor_<0 || F.cursor_>=meta::limits::Fields) return HostError("tag-format");
        auto Lock = state_->acquire(Context);
        if (!Lock.HasValue()) return Lock.Failure();
        if (state_->failure_) return *state_->failure_;
        QJsonArray Items;
        QList<std::optional<meta::Revision>> Before, Sidecars;
        QList<HANDLE> Copies;
        const auto Duplicate = [&](uintptr_t Input) {
            HANDLE Copy = nullptr;
            if (Input && DuplicateHandle(GetCurrentProcess(),reinterpret_cast<HANDLE>(Input),state_->process_.Get(),
                    &Copy,GENERIC_READ,FALSE,0)) Copies.append(Copy);
            return QString::number(reinterpret_cast<uintptr_t>(Copy));
        };
        for (const auto& F : Files) {
            Before.append(revision(F.file_));
            Sidecars.append(revision(F.sidecar_));
            Items.append(QJsonObject{{"handle",Before.last() ? Duplicate(F.file_) : "0"},{"format",F.format_.toLower()},
                {"cursor",F.cursor_},{"sidecar",F.sidecar_ ? (Sidecars.last() ? Duplicate(F.sidecar_) : "0") : ""}});
        }
        const QJsonObject Request{{"op",WriteFields.isEmpty() ? "tag.read" : "tag.canWrite"},{"protocol",meta::Protocol},
            {"items",Items},{"ids",QJsonArray::fromStringList(WriteFields)},{"art",Artwork}};
        auto Answer = state_->call(WireKind::MetadataQuery,QJsonDocument(Request).toJson(QJsonDocument::Compact),Context);
        if (!Answer.HasValue()) {
            // Delivery can be ambiguous on a cancelled pipe. Reap the Job rather than
            // closing remote handle numbers which could already have been reused.
            if (!Copies.isEmpty()) state_->fail(Answer.Failure());
            return Answer.Failure();
        }
        auto Results = Answer.Value()["items"].toArray();
        if (Answer.Value()["protocol"].toInt() != meta::Protocol || Results.size() > Files.size()
            || Answer.Value()["next"].toInt(-2) != (Results.size() == Files.size() ? -1 : int(Results.size())))
            return HostError("tag-result");
        for (int I=0; I<Results.size(); ++I) {
            const auto& F = Files[I];
            if (Before[I] && (revision(F.file_) != Before[I] || revision(F.sidecar_) != Sidecars[I]))
                Results[I] = QJsonObject{{"state","pending"},{"error","tag-changed"},{"next",-1}};
        }
        Answer.Value()["items"] = Results;
        return Answer;
    }

    Result<QJsonObject> PluginProcess::TagRead(uintptr_t File, const QString& Format, OperationContext Context)
    {
        auto R = TagBatch({{File,Format}},Context);
        if (!R.HasValue()) return R.Failure();
        const auto Items = R.Value()["items"].toArray();
        if (Items.size()!=1) return HostError("tag-cancelled");
        auto Item = Items.at(0).toObject();
        for (auto Name : {"calls","comInit","comRelease","protocol"}) Item[Name] = R.Value().value(Name);
        return Item;
    }

    Result<QByteArray> PluginProcess::TagArt(const QJsonObject& Reference, OperationContext Context)
    {
        const auto Size = Reference["size"].toString().toLongLong();
        const auto Hash = Reference["sha256"].toString().toLatin1();
        if (!state_->tag_ || state_->epoch_.isEmpty() || Size<=0 || Size>meta::limits::IndexReadBytes ||
            Hash.size()!=64 || Reference["artId"].toString().size()!=64) return HostError("tag-art");
        auto Lock = state_->acquire(Context);
        if (!Lock.HasValue()) return Lock.Failure();
        const auto Call = [&](WireKind Kind,const QJsonObject& Data,OperationContext Ctx) {
            return state_->call(Kind,QJsonDocument(Data).toJson(QJsonDocument::Compact),Ctx);
        };
        auto Opened = Call(WireKind::MetadataQuery,{{"op","tag.readArt"},{"protocol",meta::Protocol},
            {"artId",Reference["artId"]},{"size",Reference["size"]},{"sha256",Reference["sha256"]}},Context);
        if (!Opened.HasValue()) return Opened.Failure();
        const auto Token = Opened.Value()["stream"].toString();
        if (Token.size()!=32) return HostError("tag-art-stream");
        const auto Close = qScopeGuard([&] {
            auto Closed = Call(WireKind::StreamClose,{{"stream",Token}},Bound({},meta::limits::CancelMs));
            if (!Closed.HasValue()) state_->fail(Closed.Failure());
        });
        QByteArray Data;
        while (Data.size()<Size) {
            auto Part = Call(WireKind::StreamRead,{{"stream",Token},{"count","262144"}},Context);
            if (!Part.HasValue()) return Part.Failure();
            const auto Chunk = std::exchange(state_->streamReply_,{});
            if (Chunk.bytes_.empty() || Chunk.bytes_.size()>262144 || Data.size()+qint64(Chunk.bytes_.size())>Size)
                return HostError("tag-art-size");
            Data.append(reinterpret_cast<const char*>(Chunk.bytes_.data()),Chunk.bytes_.size());
            if (Chunk.eof_ != (Data.size()==Size)) return HostError("tag-art-eof");
        }
        if (crypto::Sha256::Hash(Data).toHex()!=Hash) return HostError("tag-art-hash");
        return Data;
    }
    std::string PluginProcess::WfxIdentity() const { return state_->wfxPlugin_; }
    void PluginProcess::SetWfxBackgroundConsent(bool Allowed) { state_->backgroundConsent_ = Allowed; }
    int PluginProcess::WfxBackgroundFlags() const { return state_->wfxFlags_; }
    Result<QJsonObject> PluginProcess::DataCall(WireKind Kind, QJsonObject Request, OperationContext Context, Turn Order)
    {
        if (!state_->wfxPlugin_.empty() && wfxInteraction_) {
            auto Job = Context.providerInteractions_ ? Context.interactionStart_ : InteractionStart{};
            Context.interactionStart_ = [Job, Ui = wfxInteraction_](const ProviderInteractionRequest& Query, const OperationContext& Operation) {
                return Job && Query.kind_ == ProviderInteractionKind::WfxRequest ? Job(Query, Operation) : Ui(Query, Operation);
            };
        }
        if (!IsDataCommand(Kind) || Kind == WireKind::MetadataWrite) return HostError("host-data-command");
        if (state_->tag_ && (Kind != WireKind::MetadataQuery || Request["op"] != "tag.hello"))
            return HostError("tag-use-read-handle");
        if (const auto Stop = Context.Check({"hosted-data"})) return *Stop;
        const auto Bytes = QJsonDocument(Request).toJson(QJsonDocument::Compact);
        const auto Direction = Kind == WireKind::StorageGet ? 1 :
            Kind == WireKind::StorageMutate && Request["action"] == "put" ? 2 : 0;
        std::unique_lock<std::timed_mutex> TransferLock;
        if (auto Lane = state_->transfers_.get(); Lane && (Direction || Kind == WireKind::StorageMutate ||
            (Kind == WireKind::MetadataQuery && Request["action"] == "disconnect"))) {
            auto Lock = Lane->acquire(Context, Order);
            if (!Lock.HasValue()) return Lock.Failure();
            TransferLock = std::move(Lock.Value());
            if ((Direction & state_->wfxFlags_) && (!(state_->wfxFlags_ & 4) || state_->backgroundConsent_))
                return Lane->call(Kind, Bytes, Context);
        }
        auto Lock = state_->acquire(Context, Order); if (!Lock.HasValue()) return Lock.Failure();
        if (Order != Turn::Auxiliary) return state_->call(Kind, Bytes, Context);
        std::stop_source Stop;
        const std::stop_callback Chain(Context.stopToken_, [&Stop] { Stop.request_stop(); });
        Context.stopToken_ = Stop.get_token();
        { std::lock_guard Guard(state_->auxiliaryMutex_); state_->auxiliary_ = Stop; }
        const auto Release = qScopeGuard([&] { std::lock_guard Guard(state_->auxiliaryMutex_); state_->auxiliary_.reset(); });
        // 멈추라는 말을 늦게 듣는 플러그인을 바로 끝내면 전송과 목록까지 끊긴다. 가장 오래 기다린다.
        return state_->call(Kind, Bytes, Context, {}, 60000);
    }
    Result<QJsonObject> PluginProcess::Configure(std::uint64_t Owner, OperationContext Context)
    {
        if (state_->limits_.purpose_ != HostPurpose::Configuration) return HostError("host-configuration-session-required");
        auto Lock = state_->acquire(Context); if (!Lock.HasValue()) return Lock.Failure();
        return state_->call(WireKind::PluginConfigure, QJsonDocument(QJsonObject{{"owner", QString::number(Owner)}}).toJson(QJsonDocument::Compact), Context);
    }
    unsigned PluginProcess::ArchiveOptionsVersion() const { return state_->archiveOptionsVersion_; }
    HostSnapshot PluginProcess::Snapshot() const
    {
        if (state_->runtime_) return state_->runtime_->Snapshot();
        std::unique_lock Lock(state_->mutex_, std::try_to_lock);
        if (!Lock.owns_lock()) {
            // Status observation must never wait for a stalled plugin request.
            std::lock_guard Observation(state_->snapshotMutex_);
            auto Snapshot = state_->lastSnapshot_; Snapshot.busy_ = true; return Snapshot;
        }
        HostSnapshot Snapshot; Snapshot.processId_ = state_->pid_; Snapshot.failure_ = state_->failure_; Snapshot.forcedTermination_ = state_->forcedTermination_;
        if (auto Lane = state_->transfers_.get()) {
            std::unique_lock TransferLock(Lane->mutex_, std::try_to_lock);
            if (!TransferLock.owns_lock()) Snapshot.busy_ = true;
            else if (Lane->failure_) {
                Snapshot.failure_ = Lane->failure_;
                Snapshot.forcedTermination_ |= Lane->forcedTermination_;
            }
        }
        if (state_->process_.Valid()) { DWORD Exit = 0; if (GetExitCodeProcess(state_->process_.Get(), &Exit)) { Snapshot.running_ = WaitForSingleObject(state_->process_.Get(), 0) == WAIT_TIMEOUT; if (!Snapshot.running_) Snapshot.exitCode_ = Exit; } }
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION Accounting{};
        if (state_->job_.Valid() && QueryInformationJobObject(state_->job_.Get(), JobObjectBasicAccountingInformation, &Accounting, sizeof(Accounting), nullptr))
        { Snapshot.activeProcesses_ = Accounting.ActiveProcesses; Snapshot.totalProcesses_ = Accounting.TotalProcesses; }
        { std::lock_guard Observation(state_->snapshotMutex_); state_->lastSnapshot_ = Snapshot; }
        return Snapshot;
    }
    std::function<HostSnapshot()> PluginProcess::Observe() const
    { return state_->runtime_ ? state_->runtime_->Observe() : std::function<HostSnapshot()>{}; }
    std::function<void()> PluginProcess::ForceStopSource() const
    { return state_->runtime_ ? state_->runtime_->ForceStopSource() : std::function<void()>{}; }
    void PluginProcess::Close()
    {
        auto& S = *state_;
        if (S.runtime_) {
            S.runtime_->Close();
            std::lock_guard Lock(S.mutex_); if (S.closed_) return;
            if (S.viewerRoot_) UserHandleGrantAccess(S.viewerRoot_, S.job_.Get(), FALSE);
            if (S.viewerParent_) UserHandleGrantAccess(S.viewerParent_, S.job_.Get(), FALSE);
            S.viewerRoot_ = S.viewerParent_ = nullptr;
            S.closed_ = true; S.sessionState_ = ProviderSessionState::Closed; S.pipe_.Reset(); S.control_.Reset();
            return;
        }
        if (auto Lane = S.transfers_.get()) {
            std::lock_guard TransferLock(Lane->mutex_);
            Lane->closed_ = true;
            Lane->sessionState_ = ProviderSessionState::Closed;
            Lane->pipe_.Reset();
            Lane->job_.Reset();
            Lane->process_.Reset();
        }
        S.heartbeat_.request_stop(); if (S.heartbeat_.joinable()) S.heartbeat_.join();
        std::lock_guard Lock(S.mutex_); if (S.closed_) return;
        if (S.ready_ && !S.failure_ && S.process_.Valid() && WaitForSingleObject(S.process_.Get(), 0) == WAIT_TIMEOUT)
        {
            // Let DllMain/thread cleanup run, but never wait indefinitely in an
            // uncooperative plugin's detach handler.
            S.call(WireKind::Close, {}, Bound({}, 200));
            WaitForSingleObject(S.process_.Get(), 500);
        }
        // Job closure is the final authority, including suspended startup failures.
        if (S.job_.Valid() && S.process_.Valid() && WaitForSingleObject(S.process_.Get(), 0) == WAIT_TIMEOUT)
        { S.forcedTermination_ = true; TerminateJobObject(S.job_.Get(), 0); }
        if (S.process_.Valid()) WaitForSingleObject(S.process_.Get(), 2000);
        if (S.helpers_ && S.job_.Valid())
        {
            TerminateJobObject(S.job_.Get(), 0);
            const auto Until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            for (;;)
            {
                JOBOBJECT_BASIC_ACCOUNTING_INFORMATION Accounting{};
                if (!QueryInformationJobObject(S.job_.Get(), JobObjectBasicAccountingInformation, &Accounting, sizeof(Accounting), nullptr)
                    || !Accounting.ActiveProcesses || std::chrono::steady_clock::now() >= Until) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
        if (S.viewerRoot_) UserHandleGrantAccess(S.viewerRoot_, S.job_.Get(), FALSE);
        S.viewerRoot_ = nullptr;
        if (S.viewerParent_) UserHandleGrantAccess(S.viewerParent_, S.job_.Get(), FALSE);
        S.viewerParent_ = nullptr;
        S.closed_ = true; S.sessionState_ = ProviderSessionState::Closed; S.pipe_.Reset(); S.job_.Reset();
    }
    ProviderSessionSnapshot PluginProcess::Session() const
    {
        auto Status = state_->sessionState_.load();
        if (auto Lane = state_->transfers_.get()) {
            const auto Other = Lane->sessionState_.load();
            if (Status == ProviderSessionState::Ready || Other == ProviderSessionState::Faulted ||
                (Other == ProviderSessionState::AwaitingInteraction && Status == ProviderSessionState::Busy)) Status = Other;
        }
        return {state_->epoch_.toStdString(), Status};
    }
    Result<QJsonObject> PluginProcess::SessionCall(WireKind Kind, QJsonObject Request, OperationContext Context, QByteArray Binary)
    {
        if (Kind != WireKind::StreamOpen && Kind != WireKind::StreamSeek && Kind != WireKind::StreamClose && Kind != WireKind::ArchiveUpdateBinary)
            return HostError("host-session-command");
        auto Lock = state_->acquire(Context); if (!Lock.HasValue()) return Lock.Failure();
        if (state_->epoch_.isEmpty()) return Error{ErrorCategory::Unsupported, "session-v2-required"};
        return state_->call(Kind, QJsonDocument(Request).toJson(QJsonDocument::Compact), Context, Binary);
    }
    Result<ReadChunk> PluginProcess::ReadStream(const QString& Token, std::size_t Count, OperationContext Context)
    {
        if (!Count || !Context.maxReadBytes_) return HostError("host-stream-read-size");
        auto Lock = state_->acquire(Context); if (!Lock.HasValue()) return Lock.Failure();
        if (state_->epoch_.isEmpty()) return Error{ErrorCategory::Unsupported, "session-v2-required"};
        const auto Wanted = std::min({Count, Context.maxReadBytes_, std::size_t(WirePayloadLimit / 2)});
        auto Read = state_->call(WireKind::StreamRead, QJsonDocument(QJsonObject{{"stream", Token}, {"count", QString::number(Wanted)}}).toJson(QJsonDocument::Compact), Context);
        if (!Read.HasValue()) return Read.Failure();
        if (state_->streamReply_.bytes_.size() > Wanted) { state_->fail(HostError("host-stream-read-size")); return *state_->failure_; }
        return std::exchange(state_->streamReply_, {});
    }
    Result<ReadChunk> PluginProcess::ReadArchiveStream(std::uint64_t Stream, std::uint32_t Ordinal, std::size_t Count, OperationContext Context)
    {
        if (!Count || !Context.maxReadBytes_) return HostError("host-stream-read-size");
        auto Lock = state_->acquire(Context); if (!Lock.HasValue()) return Lock.Failure();
        if (state_->epoch_.isEmpty()) return Error{ErrorCategory::Unsupported,"session-v2-required"};
        const auto Wanted=std::min({Count,Context.maxReadBytes_,std::size_t(WirePayloadLimit-1)});
        auto Read=state_->call(WireKind::StreamRead,QJsonDocument(QJsonObject{{"archiveStream",QString::number(Stream)},
            {"ordinal",QString::number(Ordinal)},{"count",QString::number(Wanted)}}).toJson(QJsonDocument::Compact),Context);
        if (!Read.HasValue()) return Read.Failure();
        if (state_->streamReply_.bytes_.size()>Wanted || (state_->streamReply_.bytes_.empty() && !state_->streamReply_.eof_)) {
            state_->fail(HostError("host-stream-read-size")); return *state_->failure_;
        }
        return std::exchange(state_->streamReply_,{});
    }
    Result<QJsonObject> PluginProcess::ArchiveData(QJsonObject Request, const QByteArray& Bytes, OperationContext Context)
    {
        if (!Session().epoch_.empty()) return SessionCall(WireKind::ArchiveUpdateBinary, std::move(Request), Context, Bytes);
        Request["data"] = QString::fromLatin1(Bytes.toBase64()); Request["context"] = EncodeContext(Context);
        return ArchiveCall(WireKind::ArchiveUpdateData, std::move(Request), Context);
    }
}
