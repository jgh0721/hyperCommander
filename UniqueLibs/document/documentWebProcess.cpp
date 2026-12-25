#define WIN32_LEAN_AND_MEAN
#include "UniqueLibs/nativeFilePath.hpp"
#define NOMINMAX
#include "hwpStartupTrace.hpp"
#include "hwpRuntimeSha256.hpp"
#include <Windows.h>
#include <Psapi.h>
#include <Sddl.h>
#include "documentWebProcess.hpp"
#include <QElapsedTimer>
#include "epubProductPolicy.hpp"
#include "commonLibs/document/documentHostProtocol.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "commonLibs/win/restrictedEnvironment.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSet>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace hc::document
{
    namespace
    {
        struct Handle
        {
            HANDLE value_ = nullptr;
            ~Handle() { if(Valid()) CloseHandle(value_); }
            bool Valid() const { return value_ && value_ != INVALID_HANDLE_VALUE; }
            Handle() = default;
            Handle(const Handle&) = delete;
            Handle& operator=(const Handle&) = delete;
        };
        struct VerifiedRuntime
        {
            QString root_;
            QMap<QString, QByteArray> inventory_;
            std::vector<std::unique_ptr<Handle>> handles_;
            std::shared_ptr<packages::FileLease> startupLease_;
        };

        // A live helper already pins the approved files and their directories.
        // Share those handles with other EPUB owners. An idle application does
        // not keep the installation locked after the last helper has retired.
        std::mutex RuntimeMutex;
        std::weak_ptr<const VerifiedRuntime> LiveEpubRuntime, LiveHwpRuntime;

        // What a file was when this process hashed it under a lease. The next start opens a new lease
        // and reads the file again only when it is no longer the same unchanged file.
        struct FileStamp
        {
            QByteArray sha256_;
            FILE_ID_INFO id_{};
            LONGLONG size_ = 0, written_ = 0, changed_ = 0;
            bool operator==(const FileStamp& Other) const
            {
                return sha256_ == Other.sha256_ && size_ == Other.size_ && written_ == Other.written_ && changed_ == Other.changed_
                    && std::memcmp(&id_, &Other.id_, sizeof(id_)) == 0;
            }
        };
        std::map<QString, FileStamp> VerifiedStamps; // Guarded by RuntimeMutex.
        std::optional<FileStamp> Stamp(HANDLE File, const QByteArray& Sha256, LONGLONG Size)
        {
            FileStamp Out; FILE_BASIC_INFO Basic{};
            if(!GetFileInformationByHandleEx(File,FileIdInfo,&Out.id_,sizeof(Out.id_))
                || !GetFileInformationByHandleEx(File,FileBasicInfo,&Basic,sizeof(Basic))) return {};
            Out.sha256_=Sha256; Out.size_=Size; Out.written_=Basic.LastWriteTime.QuadPart; Out.changed_=Basic.ChangeTime.QuadPart;
            return Out;
        }

        struct HashJob { HANDLE file_ = nullptr; qint64 bytes_ = 0; QByteArray sha256_; };
        // Hashes leased files on a few threads and returns the first failure, or null when every file matches.
        // Only the calling thread asks Cancelled.
        const char* HashAll(const std::vector<HashJob>& Jobs, bool Measure, const std::function<bool()>& Cancelled,
            RuntimeHashMetrics& Metrics, bool& Cng)
        {
            constexpr size_t MaxThreads=4;
            // The largest file decides the total time: start with it.
            std::vector<const HashJob*> Order; for(const auto& Job:Jobs) Order.push_back(&Job);
            std::ranges::stable_sort(Order,std::greater{},&HashJob::bytes_);
            std::mutex Mutex; std::condition_variable Finished; const char* Failure=nullptr; bool AllCng=true;
            std::atomic<size_t> Next=0, Matched=0; std::atomic<bool> Stop=false; size_t Running=0;
            const auto Work=[&](const std::function<bool()>& Stopped) {
                HwpRuntimeSha256 Hash(RuntimeHashBackend::PreferCng,RuntimeSha256Api::System(),Measure);
                const bool UsesCng=Hash.UsesCng(); const char* Code=nullptr;
                for(size_t At; !Code && !Stop.load() && (At=Next.fetch_add(1))<Order.size();) {
                    QByteArray Digest; const auto& Job=*Order[At];
                    const auto Result=Hash.Read(Job.file_,Job.bytes_,Digest,Stopped);
                    if(Result==RuntimeHashResult::ReadFailed) Code="web-owner-runtime-read";
                    else if(Result==RuntimeHashResult::LengthMismatch) Code="web-owner-runtime-size";
                    else if(Result==RuntimeHashResult::Cancelled) Code="web-owner-runtime-cancelled";
                    else if(Result!=RuntimeHashResult::Success || Digest!=Job.sha256_) Code="web-owner-runtime-hash";
                    else ++Matched;
                }
                if(!Hash.Close() && !Code) Code="web-owner-runtime-hash";
                const auto Part=Hash.Metrics();
                std::lock_guard Lock(Mutex);
                Metrics.readMs_+=Part.readMs_; Metrics.updateMs_+=Part.updateMs_; AllCng=AllCng && UsesCng;
                // A thread stopped by another failure reports a cancellation: keep the cause.
                if(Code && !Failure) { Failure=Code; Stop=true; }
            };
            std::vector<std::jthread> Threads;
            const auto Count=std::min({Order.size(),MaxThreads,size_t(std::max(1u,std::thread::hardware_concurrency()))});
            for(size_t I=1;I<Count;++I) {
                { std::lock_guard Lock(Mutex); ++Running; }
                const auto Run=[&] {
                    try { Work([&] { return Stop.load(); }); }
                    catch(const std::bad_alloc&) { std::lock_guard Lock(Mutex); if(!Failure) Failure="web-owner-runtime-hash"; Stop=true; }
                    std::lock_guard Lock(Mutex); --Running; Finished.notify_one();
                };
                try { Threads.emplace_back(Run); }
                catch(const std::system_error&) { std::lock_guard Lock(Mutex); --Running; break; } // Fewer threads do the same work.
            }
            // The other threads use the locals above: they end before anything leaves this function.
            const auto Join=qScopeGuard([&] { Stop=true; Threads.clear(); });
            Work([&] { return Stop.load() || (Cancelled && Cancelled()); });
            std::unique_lock Lock(Mutex);
            while(Running && !Stop.load()) {
                Finished.wait_for(Lock,std::chrono::milliseconds(10));
                Lock.unlock(); const bool Abandoned=Cancelled && Cancelled(); Lock.lock();
                if(Abandoned && !Failure) { Failure="web-owner-runtime-cancelled"; Stop=true; }
            }
            Lock.unlock(); Threads.clear(); // Joined: every part of the result is written.
            if(!Failure && Matched!=Order.size()) Failure="web-owner-runtime-hash";
            Cng=AllCng; return Failure;
        }
        std::wstring Quote(const QString& Value)
        {
            std::wstring Out=L"\""; unsigned Slashes=0;
            for(auto Ch:Value.toStdWString())
            {
                if(Ch==L'\\') { ++Slashes; continue; }
                Out.append(Ch==L'"'?Slashes*2+1:Slashes,L'\\'); Slashes=0; Out+=Ch;
            }
            Out.append(Slashes*2,L'\\'); return Out+L'"';
        }
        bool ReadApprovedInventory(WebProcessRuntime& Runtime, QString& Error)
        {
            const bool ProductEpub = Runtime.kind_ == WebProcessKind::EpubReadOnly;
            const bool Epub = ProductEpub || Runtime.kind_ == WebProcessKind::EpubPrototype;
            const auto InventoryName = ProductEpub ? QStringLiteral("Libs/epub-runtime-inventory.json")
                : Epub ? QStringLiteral("poc-runtime.json") : QStringLiteral("runtime-inventory.json");
            const auto Fail = [&](const char* Code) {
                Error = QString::fromLatin1(Code);
                if(Epub) Error.replace(0, 4, "epub");
                return false;
            };
            const auto Pin = *Runtime.approvedInventorySha256_;
            if (!Runtime.sha256_.isEmpty()) return Fail("rhwp-runtime-mixed-authority");
            if (Pin.size() != 64 || QByteArray::fromHex(Pin).toHex() != Pin)
                return Fail("rhwp-runtime-policy-unavailable");
            if (!QFileInfo(Runtime.root_).isAbsolute()) return Fail("rhwp-runtime-root");
            QFile Manifest(QDir(Runtime.root_).filePath(InventoryName));
            if (!Manifest.open(QIODevice::ReadOnly)) return Fail("rhwp-runtime-inventory-missing");
            const auto Bytes = Manifest.read(256 * 1024 + 1);
            if (Manifest.error() != QFileDevice::NoError || !Manifest.atEnd() || Bytes.size() > 256 * 1024)
                return Fail("rhwp-runtime-inventory-budget");
            if (hc::crypto::Sha256::Hash(Bytes).toHex() != Pin)
                return Fail("rhwp-runtime-inventory-hash");
            QJsonParseError Parse;
            const auto Document = QJsonDocument::fromJson(Bytes, &Parse);
            if (Parse.error != QJsonParseError::NoError || !Document.isObject())
                return Fail("rhwp-runtime-inventory-json");
            const auto Object = Document.object();
            if(ProductEpub) {
                if(Object.value("schemaVersion") != QJsonValue(4)
                    || Object.value("profile") != QJsonValue("epub-passive-read-only")
                    || Object.value("protocolVersion") != QJsonValue(1)
                    || Object.value("diagnosticOnly") != QJsonValue(false)
                    || Object.value("releaseEligible") != QJsonValue(true)
                    || Object.value("readOnly") != QJsonValue(true)
                    || Object.value("readerEngine") != QJsonValue("epubjs")
                    || Object.value("readerVersion") != QJsonValue("0.3.93")
                    || Object.value("helper") != QJsonValue("HyperEpubWeb.exe"))
                    return Fail("rhwp-runtime-not-approved");
            } else if(Epub) {
                // Development-only authority, separate from the RHWP release policy.
                // The caller supplies this pin independently; adjacent manifests never grant trust.
                if(Object.value("schemaVersion") != QJsonValue(2)
                    || Object.value("profile") != QJsonValue("epub-passive-read-only-poc")
                    || Object.value("protocolVersion") != QJsonValue(1)
                    || Object.value("diagnosticOnly") != QJsonValue(true)
                    || Object.value("releaseEligible") != QJsonValue(false)
                    || Object.value("helper") != QJsonValue("hc_epub_render_poc.exe"))
                    return Fail("rhwp-runtime-not-approved");
            } else if (Object.value("schemaVersion") != QJsonValue(1)
                || (Object.value("profile") != QJsonValue("native-read-only") && Object.value("profile") != QJsonValue("native-editor"))
                || Object.value("sourceCommit") != QJsonValue("d29161a12171a8dab4982089752b25414fd2bd4f")
                || Object.value("releaseEligible") != QJsonValue(true))
                return Fail("rhwp-runtime-not-approved");
            const auto EpubBundle = ProductEpub ? QStringLiteral("Libs/epub-bundle/") : QStringLiteral("bundle/");
            const auto BundlePin = Object.value(Epub ? "bundleManifestSha256" : "assetManifestSha256").toString().toLatin1();
            if (BundlePin.size() != 64 || QByteArray::fromHex(BundlePin).toHex() != BundlePin)
                return Fail("rhwp-runtime-bundle-pin");
            if (!Object.value("files").isArray()) return Fail("rhwp-runtime-files");
            const auto Files = Object.value("files").toArray();
            if (Files.isEmpty() || Files.size() > 511) return Fail("rhwp-runtime-files");
            QMap<QString, QByteArray> Pins; QSet<QString> Seen;
            for (const auto& Value : Files) {
                if (!Value.isObject()) return Fail("rhwp-runtime-entry");
                const auto Entry = Value.toObject();
                if (!Entry.value("path").isString() || !Entry.value("sha256").isString())
                    return Fail("rhwp-runtime-entry");
                const auto Path = Entry.value("path").toString();
                const auto Sha = Entry.value("sha256").toString().toLatin1();
                const auto Parts = Path.split('/');
                if (Path.isEmpty() || Path.contains('\\') || Path.contains(':') || QDir::isAbsolutePath(Path)
                    || Parts.size() > 32 || Parts.contains("") || Parts.contains(".") || Parts.contains("..")
                    || Seen.contains(Path.toCaseFolded()) || Path.compare(InventoryName, Qt::CaseInsensitive) == 0
                    || Sha.size() != 64 || QByteArray::fromHex(Sha).toHex() != Sha)
                    return Fail("rhwp-runtime-entry");
                for (const auto& Part : Parts) {
                    // Reject Win32 aliases and control characters before filesystem access.
                    if (Part.endsWith('.') || Part.endsWith(' ') || Part.contains(QChar(0)))
                        return Fail("rhwp-runtime-entry");
                    for (const auto Ch : Part)
                        if (Ch.unicode() < 32 || QStringLiteral("<>\"|?*").contains(Ch))
                            return Fail("rhwp-runtime-entry");
                }
                Seen.insert(Path.toCaseFolded()); Pins.insert(Path, Sha);
            }
            if (!Pins.contains(ProductEpub ? "HyperEpubWeb.exe" : Epub ? "hc_epub_render_poc.exe" : "HyperEditorWeb.exe") || !Pins.contains("QtWebEngineProcess.exe")
                || Pins.value(Epub ? EpubBundle + "bundle.json" : QString(hc::layout::RhwpBundle) + "/asset-manifest.json") != BundlePin
                || (Epub && !Pins.contains(EpubBundle + "reader.js"))
                || (ProductEpub && !Pins.contains(EpubBundle + "THIRD-PARTY-NOTICES.txt")))
                return Fail("rhwp-runtime-required-files");
            // Pin the inventory itself as well: the existing native acquisition
            // locks and rehashes ALL files before CreateProcess, closing the
            // manifest-read/launch replacement race. Helper independently admits
            // its bundle against the pin compiled into HyperEditorWeb.
            Pins.insert(InventoryName, Pin);
            Runtime.sha256_ = std::move(Pins);
            return true;
        }
        bool WaitIo(HANDLE Pipe, HANDLE Process, OVERLAPPED& Overlap, DWORD Timeout, DWORD& Count)
        {
            HANDLE Events[]{Overlap.hEvent,Process};
            if(WaitForMultipleObjects(2,Events,FALSE,Timeout)!=WAIT_OBJECT_0)
            {
                CancelIoEx(Pipe,&Overlap);
                GetOverlappedResult(Pipe,&Overlap,&Count,TRUE);
                return false;
            }
            return GetOverlappedResult(Pipe,&Overlap,&Count,FALSE)!=FALSE;
        }
        bool Transfer(HANDLE Pipe, HANDLE Process, void* Bytes, DWORD Size, bool Write, ULONGLONG Deadline)
        {
            Handle Event; Event.value_=CreateEventW(nullptr,TRUE,FALSE,nullptr);
            if(!Event.Valid()) return false;
            DWORD Offset=0;
            while(Offset<Size)
            {
                const auto Now=GetTickCount64(); if(Now>=Deadline) return false;
                ResetEvent(Event.value_); OVERLAPPED Overlap{}; Overlap.hEvent=Event.value_; DWORD Count=0;
                const bool Done=(Write?WriteFile(Pipe,static_cast<char*>(Bytes)+Offset,Size-Offset,&Count,&Overlap)
                    :ReadFile(Pipe,static_cast<char*>(Bytes)+Offset,Size-Offset,&Count,&Overlap))!=FALSE;
                if(!Done && (GetLastError()!=ERROR_IO_PENDING || !WaitIo(Pipe,Process,Overlap,DWORD(Deadline-Now),Count))) return false;
                if(!Count) return false; Offset+=Count;
            }
            return true;
        }
    }
    struct DocumentWebProcess::State
    {
        mutable std::mutex mutex_;
        Handle job_, process_, pipe_;
        std::vector<std::unique_ptr<Handle>> leases_;
        std::shared_ptr<const VerifiedRuntime> runtimeLease_;
        std::array<unsigned char,16> connection_{};
        DWORD pid_=0;
        std::uintptr_t childWindow_=0;
        std::uint64_t sequence_=0;
        bool authenticated_=false, closed_=false, retired_=false;
        bool epub_=false, epubShared_=false;
        QJsonObject startupMetrics_;
        bool close(std::uint32_t TimeoutMs=5000)
        {
            if(retired_) return true;
            authenticated_=false; closed_=true;
            // Retain the Job handle and leases on timeout/query failure. Closing
            // the handle here would destroy the only proof of descendant exit.
            if(job_.Valid()) TerminateJobObject(job_.value_,0);
            // Also covers a suspended process whose Job assignment failed.
            if(process_.Valid()) TerminateProcess(process_.value_,0);
            const auto Deadline=GetTickCount64()+std::min(TimeoutMs,30000U);
            for(;;)
            {
                JOBOBJECT_BASIC_ACCOUNTING_INFORMATION Accounting{};
                if(job_.Valid() && !QueryInformationJobObject(job_.value_,JobObjectBasicAccountingInformation,
                    &Accounting,sizeof(Accounting),nullptr)) return false;
                const bool ProcessDone=!process_.Valid() || WaitForSingleObject(process_.value_,0)==WAIT_OBJECT_0;
                if(!Accounting.ActiveProcesses && ProcessDone) break;
                const auto Now=GetTickCount64();
                if(Now>=Deadline) return false;
                // Descendants leave the Job shortly after the helper itself has ended.
                if(ProcessDone) Sleep(2);
                else WaitForSingleObject(process_.value_,DWORD(Deadline-Now));
            }
            if(job_.Valid()) { CloseHandle(job_.value_); job_.value_=nullptr; }
            if(pipe_.Valid()) { CloseHandle(pipe_.value_); pipe_.value_=nullptr; }
            leases_.clear(); runtimeLease_.reset(); retired_=true; return true;
        }
        ~State()
        {
            // Worker-only RAII fallback must not release runtime leases or the
            // last Job handle while termination remains unconfirmed. Callers
            // needing bounded progress retain the owner and retry Close instead.
            while(!close(100)) Sleep(100);
        }
    };
    DocumentWebProcess::DocumentWebProcess(std::unique_ptr<State> Value):state_(std::move(Value)) {}
    DocumentWebProcess::~DocumentWebProcess() = default;
    WebProcessRuntime MakeProductEpubRuntime(const QString& ApplicationDirectory, const QByteArray& ApprovedInventorySha256)
    {
        WebProcessRuntime Runtime;
        Runtime.root_ = QDir::cleanPath(ApplicationDirectory);
        Runtime.kind_ = WebProcessKind::EpubReadOnly;
        Runtime.approvedInventorySha256_ = ApprovedInventorySha256;
        return Runtime;
    }
    WebProcessRuntime MakeProductEpubRuntime(const QString& ApplicationDirectory)
    {
        return MakeProductEpubRuntime(ApplicationDirectory, QByteArray(HC_EPUB_APPROVED_INVENTORY_SHA256));
    }

    QList<packages::VerificationRequest> ProductWebVerificationRequests(const QString& ApplicationDirectory)
    {
        QList<packages::VerificationRequest> Requests;
        const WebProcessRuntime Hwp{QDir::cleanPath(QDir(ApplicationDirectory).filePath(hc::layout::RhwpRuntime)),
            {}, QByteArray(HC_PACKAGE_RHWP_INVENTORY_SHA256)};
        for (auto Runtime : {Hwp, MakeProductEpubRuntime(ApplicationDirectory)}) {
            if (!Runtime.approvedInventorySha256_ || Runtime.approvedInventorySha256_->isEmpty()) continue;
            QString Error;
            if (!ReadApprovedInventory(Runtime, Error)) continue;
            const auto Root = QFileInfo(Runtime.root_).canonicalFilePath();
            if (!Root.isEmpty()) Requests.append({Root, std::move(Runtime.sha256_)});
        }
        return Requests;
    }
    std::unique_ptr<DocumentWebProcess> DocumentWebProcess::Start(const WebProcessRuntime& RequestedRuntime,
        WebProcessLimits Limits,std::uintptr_t ParentWindow,WebProcessError& Error,
        std::unique_ptr<DocumentWebProcess>* PendingRetirement, const std::function<bool()>& Cancelled)
    {
        QElapsedTimer StartupClock;StartupClock.start();
        startup::Scope StartupSpan("editor.nativeBackendStart");
        Error={};
        auto Runtime = RequestedRuntime;
        const auto Executable = Runtime.kind_ == WebProcessKind::Rhwp ? QStringLiteral("HyperEditorWeb.exe")
            : Runtime.kind_ == WebProcessKind::EpubPrototype ? QStringLiteral("hc_epub_render_poc.exe")
            : Runtime.kind_ == WebProcessKind::EpubReadOnly ? QStringLiteral("HyperEpubWeb.exe") : QString();
        if(Executable.isEmpty()) {
            Error.code_ = "web-owner-runtime-policy"; return {};
        }
        if(Runtime.kind_ == WebProcessKind::EpubReadOnly && !Runtime.approvedInventorySha256_) {
            Error.code_ = "epub-runtime-policy-unavailable"; return {};
        }
        { startup::Scope Inventory("runtime.inventory");
          if (Runtime.approvedInventorySha256_ && !ReadApprovedInventory(Runtime, Error.code_)) return {}; }
        auto S=std::make_unique<State>();S->startupMetrics_["inventoryMs"]=StartupClock.elapsed();
        S->epub_=Runtime.kind_==WebProcessKind::EpubReadOnly || Runtime.kind_==WebProcessKind::EpubPrototype;
        auto Fail=[&](const char* Code) -> std::unique_ptr<DocumentWebProcess> {
            Error={QString::fromLatin1(Code),GetLastError()};
            DWORD Exit = STILL_ACTIVE;
            if (S->process_.Valid() && GetExitCodeProcess(S->process_.value_, &Exit) && Exit != STILL_ACTIVE)
                Error.childExitCode_ = Exit;
            if(!S->close() && PendingRetirement && !*PendingRetirement)
                *PendingRetirement=std::unique_ptr<DocumentWebProcess>(new DocumentWebProcess(std::move(S)));
            return {};
        };
        if((Limits.processes_&&(Limits.processes_<2 || Limits.processes_>64))
            || (Limits.memoryBytes_&&(Limits.memoryBytes_<256ULL*1024*1024||Limits.memoryBytes_>8ULL*1024*1024*1024))
            || !Limits.startupMs_ || Limits.startupMs_>30000) return Fail("web-owner-limits");
        BOOL InJob=FALSE;
        if(!IsProcessInJob(GetCurrentProcess(),nullptr,&InJob)) return Fail("web-owner-job-query");
        if(InJob)
        {
            JOBOBJECT_BASIC_UI_RESTRICTIONS Ui{};
            if(!QueryInformationJobObject(nullptr,JobObjectBasicUIRestrictions,&Ui,sizeof(Ui),nullptr)) return Fail("web-owner-ui-query");
            if(Ui.UIRestrictionsClass) return Fail("web-owner-ui-restricted-caller");
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION ParentLimits{};
            if(!QueryInformationJobObject(nullptr,JobObjectExtendedLimitInformation,&ParentLimits,sizeof(ParentLimits),nullptr))
                return Fail("web-owner-parent-limits-query");
            if(ParentLimits.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_ACTIVE_PROCESS) {
                JOBOBJECT_BASIC_ACCOUNTING_INFORMATION Accounting{};
                if(!QueryInformationJobObject(nullptr,JobObjectBasicAccountingInformation,&Accounting,sizeof(Accounting),nullptr))
                    return Fail("web-owner-parent-accounting-query");
                // In particular, the legacy SDK host's one-process Job cannot
                // contain a WebEngine helper. Do not relax or escape that Job.
                if(Accounting.ActiveProcesses >= ParentLimits.BasicLimitInformation.ActiveProcessLimit)
                    return Fail("web-owner-parent-process-limit");
            }
        }
        if(ParentWindow)
        {
            DWORD Owner=0; GetWindowThreadProcessId(reinterpret_cast<HWND>(ParentWindow),&Owner);
            if(Owner!=GetCurrentProcessId()) return Fail("web-owner-parent-authority");
        }
        const auto Root=QFileInfo(Runtime.root_).canonicalFilePath();
        if(Root.isEmpty() || !QFileInfo(Root).isDir() || Runtime.sha256_.isEmpty() || Runtime.sha256_.size()>512
            || !Runtime.sha256_.contains(Executable)) return Fail("web-owner-runtime");
        const auto VerificationStart=StartupClock.elapsed();
        const bool StartupCache = Runtime.approvedInventorySha256_ && !qEnvironmentVariableIsSet(packages::VerifyEachOpen)
            && qEnvironmentVariableIsSet(packages::VerificationEndpoint);
        // A live lease denies writing to the same verified files, so it stands for another check of them.
        const bool ShareRuntime = !qEnvironmentVariableIsSet(packages::VerifyEachOpen) && Runtime.approvedInventorySha256_
            && (Runtime.kind_ == WebProcessKind::EpubReadOnly || Runtime.kind_ == WebProcessKind::Rhwp);
        auto& LiveRuntime = Runtime.kind_ == WebProcessKind::Rhwp ? LiveHwpRuntime : LiveEpubRuntime;
        if (ShareRuntime) {
            std::lock_guard Lock(RuntimeMutex);
            const auto Live = LiveRuntime.lock();
            if (Live && Live->root_ == Root && Live->inventory_ == Runtime.sha256_)
                S->runtimeLease_ = Live;
        }
        S->startupMetrics_["reusedRuntime"] = bool(S->runtimeLease_);
        if (!S->runtimeLease_ && StartupCache) {
            auto Lease = packages::FileLease::Acquire({Root, Runtime.sha256_});
            if (Lease && Lease->HasStartupVerification()) {
                auto Verified = std::make_shared<VerifiedRuntime>();
                Verified->root_ = Root;
                Verified->inventory_ = Runtime.sha256_;
                Verified->startupLease_ = std::move(Lease);
                S->runtimeLease_ = std::move(Verified);
                S->startupMetrics_["reusedStartupVerification"] = true;
            }
        }
        if (!S->runtimeLease_) {
            auto Verified = std::make_shared<VerifiedRuntime>();
            Verified->root_ = Root;
            Verified->inventory_ = Runtime.sha256_;
            startup::Scope LeasesAndHash("runtime.leasesAndHash");
            std::vector<HashJob> Jobs;
            QSet<QString> Seen, LockedDirectories;
            std::map<QString, FileStamp> Stamps;
            if(ShareRuntime) { std::lock_guard Lock(RuntimeMutex); Stamps = VerifiedStamps; }
            for(auto At=Runtime.sha256_.cbegin();At!=Runtime.sha256_.cend();++At)
            {
                const auto Relative=At.key(); const auto Parts=Relative.split('/');
                if(Relative.isEmpty() || Relative.contains('\\') || Relative.contains(':') || QDir::isAbsolutePath(Relative)
                    || Parts.size()>32 || Parts.contains("..") || Parts.contains(".") || Parts.contains("") || Seen.contains(Relative.toCaseFolded())
                    || At.value().size()!=64 || QByteArray::fromHex(At.value()).toHex()!=At.value()) return Fail("web-owner-runtime-entry");
                Seen.insert(Relative.toCaseFolded());
                // Do not follow junctions/symlinks supplied as runtime children. Keep
                // each directory open against rename while acquiring descendant leases.
                auto Current=Root;
                for(int I=-1;I<Parts.size();++I)
                {
                    if(I>=0) Current+='/'+Parts[I];
                    const bool Directory=I<Parts.size()-1;
                    if (Directory && LockedDirectories.contains(Current)) continue;
                    const auto Attributes=GetFileAttributesW(reinterpret_cast<LPCWSTR>(hc::storage::native::FilePath(Current).utf16()));
                    if(Attributes==INVALID_FILE_ATTRIBUTES) return Fail("web-owner-runtime-attributes");
                    if(Attributes&FILE_ATTRIBUTE_REPARSE_POINT) return Fail("web-owner-runtime-reparse");
                    auto Lease=std::make_unique<Handle>();
                    if(bool(Attributes&FILE_ATTRIBUTE_DIRECTORY)!=Directory) return Fail("web-owner-runtime-kind");
                    Lease->value_=CreateFileW(reinterpret_cast<LPCWSTR>(hc::storage::native::FilePath(Current).utf16()),Directory?FILE_READ_ATTRIBUTES:GENERIC_READ,
                        Directory?(FILE_SHARE_READ|FILE_SHARE_WRITE):FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                        (Directory?FILE_FLAG_BACKUP_SEMANTICS:FILE_FLAG_SEQUENTIAL_SCAN)|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
                    if(!Lease->Valid()) return Fail("web-owner-runtime-lease");
                    BY_HANDLE_FILE_INFORMATION Info{};
                    if(!GetFileInformationByHandle(Lease->value_,&Info)) return Fail("web-owner-runtime-info");
                    if(Info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) return Fail("web-owner-runtime-reparse");
                    if(((Info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0)!=Directory) return Fail("web-owner-runtime-kind");
                    if(!Directory)
                    {
                        LARGE_INTEGER Size{};
                        if(!GetFileSizeEx(Lease->value_,&Size) || Size.QuadPart<0 || Size.QuadPart>512LL*1024*1024) return Fail("web-owner-runtime-size");
                        const auto Known = ShareRuntime ? Stamp(Lease->value_,At.value(),Size.QuadPart) : std::nullopt;
                        const auto Before = Known ? Stamps.find(Current) : Stamps.end();
                        if(Before != Stamps.end() && Before->second == *Known) { Verified->handles_.push_back(std::move(Lease)); continue; }
                        Jobs.push_back({Lease->value_,Size.QuadPart,At.value()});
                        if(Known) Stamps[Current] = *Known; // Published only when every file has matched.
                    }
                    Verified->handles_.push_back(std::move(Lease));
                    if (Directory) LockedDirectories.insert(Current);
                }
            }
            // Every file is leased by now, so its bytes cannot change while the hashes run side by side.
            const auto HashStart=startup::Data().Now(); RuntimeHashMetrics HashMetrics; bool CngBackend=false;
            if(const auto Code=HashAll(Jobs,S->epub_,Cancelled,HashMetrics,CngBackend)) return Fail(Code);
            if(Cancelled && Cancelled()) return Fail("web-owner-runtime-cancelled");
            const qint64 HashFiles=qint64(Jobs.size()); qint64 HashBytes=0; for(const auto& Job:Jobs) HashBytes+=Job.bytes_;
            startup::Data().SetRuntimeHashBackend(CngBackend);
            LeasesAndHash.End(HashBytes,HashFiles);
            startup::Data().Aggregate("runtime.hashReadAndSha256",startup::Data().Now()-HashStart,HashBytes,HashFiles);
            S->startupMetrics_["hashMs"]=HashMetrics.readMs_+HashMetrics.updateMs_;S->startupMetrics_["readMs"]=HashMetrics.readMs_;S->startupMetrics_["shaMs"]=HashMetrics.updateMs_;S->startupMetrics_["cng"]=CngBackend;S->startupMetrics_["hashBytes"]=HashBytes;S->startupMetrics_["hashFiles"]=HashFiles;
            S->runtimeLease_ = std::move(Verified);
            if(ShareRuntime) { std::lock_guard Lock(RuntimeMutex); for(auto& [Path, Value] : Stamps) VerifiedStamps[Path] = std::move(Value); }
        }
        if (ShareRuntime) {
            std::lock_guard Lock(RuntimeMutex);
            LiveRuntime = S->runtimeLease_;
        }
        if (Cancelled && Cancelled()) return Fail("web-owner-runtime-cancelled");
        S->startupMetrics_["verificationMs"] = StartupClock.elapsed() - VerificationStart;
        const auto SetupStart=StartupClock.elapsed();
        startup::Scope Setup("helper.spawnSetup");
        Handle Original, Token;
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY|TOKEN_DUPLICATE|TOKEN_ASSIGN_PRIMARY|TOKEN_ADJUST_DEFAULT,&Original.value_)) return Fail("web-owner-token");
        BYTE Admin[SECURITY_MAX_SID_SIZE]; DWORD SidSize=sizeof(Admin);
        if(!CreateWellKnownSid(WinBuiltinAdministratorsSid,nullptr,Admin,&SidSize)) return Fail("web-owner-admin-sid");
        SID_AND_ATTRIBUTES Denied{Admin,0};
        if(!CreateRestrictedToken(Original.value_,DISABLE_MAX_PRIVILEGE,1,&Denied,0,nullptr,0,nullptr,&Token.value_)) return Fail("web-owner-token-filter");
        DWORD UserSize=0; GetTokenInformation(Original.value_,TokenUser,nullptr,0,&UserSize); std::vector<unsigned char> User(UserSize);
        if(!GetTokenInformation(Original.value_,TokenUser,User.data(),UserSize,&UserSize)) return Fail("web-owner-user");
        LPWSTR Sid=nullptr;
        if(!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(User.data())->User.Sid,&Sid)) return Fail("web-owner-user-sid");
        const auto Sddl=L"D:P(A;;GA;;;"+std::wstring(Sid)+L")"; LocalFree(Sid);
        PSECURITY_DESCRIPTOR Descriptor=nullptr;
        if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(),SDDL_REVISION_1,&Descriptor,nullptr)) return Fail("web-owner-pipe-acl");
        SECURITY_ATTRIBUTES Security{sizeof(Security),Descriptor,FALSE};
        const auto PipeName=QStringLiteral("\\\\.\\pipe\\hc-web-owner-")+QUuid::createUuid().toString(QUuid::Id128);
        S->pipe_.value_=CreateNamedPipeW(reinterpret_cast<LPCWSTR>(PipeName.utf16()),PIPE_ACCESS_DUPLEX|FILE_FLAG_OVERLAPPED|FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,1,HostPayloadLimit,HostPayloadLimit,0,&Security);
        // An elevated parent's default DACL may allow only Administrators/SYSTEM.
        // Administrators is deny-only in the helper: Chromium must still open its
        // own process/token to create its more restricted renderer sandbox.
        // Match the plugin host's user-owned process/default-DACL policy; retain
        // the denied group, removed privileges and nested Job restrictions.
        const auto FreeDescriptor = qScopeGuard([&] { LocalFree(Descriptor); });
        if(!S->pipe_.Valid()) return Fail("web-owner-pipe");
        BOOL DaclPresent=FALSE, DaclDefaulted=FALSE; PACL DefaultAcl=nullptr;
        if(!GetSecurityDescriptorDacl(Descriptor,&DaclPresent,&DefaultAcl,&DaclDefaulted) || !DaclPresent)
            return Fail("web-owner-token-default-acl");
        TOKEN_DEFAULT_DACL DefaultDacl{DefaultAcl};
        if(!SetTokenInformation(Token.value_,TokenDefaultDacl,&DefaultDacl,sizeof(DefaultDacl)))
            return Fail("web-owner-token-default-acl");
        const auto Nonce=QUuid::createUuid().toRfc4122(); std::memcpy(S->connection_.data(),Nonce.constData(),16);
        S->job_.value_=CreateJobObjectW(nullptr,nullptr);if(!S->job_.Valid()) return Fail("web-owner-job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION Job{};
        Job.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        if(Limits.processes_)Job.BasicLimitInformation.LimitFlags|=JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        if(Limits.memoryBytes_)Job.BasicLimitInformation.LimitFlags|=JOB_OBJECT_LIMIT_PROCESS_MEMORY|JOB_OBJECT_LIMIT_JOB_MEMORY;
        Job.BasicLimitInformation.ActiveProcessLimit=Limits.processes_;
        Job.ProcessMemoryLimit=Job.JobMemoryLimit=SIZE_T(Limits.memoryBytes_);
        if(!SetInformationJobObject(S->job_.value_,JobObjectExtendedLimitInformation,&Job,sizeof(Job))) return Fail("web-owner-job-limits");
        // No UI restrictions and no breakaway flags: Chromium can nest its own
        // sandbox Job while this owner retains termination and resource limits.
        const auto Program=Root+"/"+Executable;
        auto Command=Quote(Program)+L" --web-owner --pipe "+Quote(PipeName)+L" --connection "+QString::fromLatin1(Nonce.toHex()).toStdWString()
            +L" --parent-process "+std::to_wstring(GetCurrentProcessId())+L" --parent "+std::to_wstring(ParentWindow);
        if(Runtime.kind_ == WebProcessKind::Rhwp && !Runtime.engine_.isEmpty()) Command+=L" --engine "+Quote(Runtime.engine_);
        auto Environment=hc::win::RestrictedEnvironment(Root+";"+qEnvironmentVariable("SystemRoot")+"/System32");
        if(startup::Enabled()) {
            // No trace path or browser flags enter the restricted child environment.
            Environment.append("HC_RHWP_STARTUP_TRACE_CHILD=1");
            Environment.append("HC_RHWP_STARTUP_TRACE_ID="+qEnvironmentVariable("HC_RHWP_STARTUP_TRACE_ID"));
        }
        // The EPUB helper records its own GUI thread stalls under its TEMP (documentStallTrace.hpp)
        // while the editor records; only the request crosses, never the editor's trace path.
        if(Runtime.kind_ != WebProcessKind::Rhwp && !qEnvironmentVariableIsEmpty("HC_UI_STALL_TRACE"))
            Environment.append("HC_UI_STALL_TRACE_CHILD=1");
        Environment.sort(Qt::CaseInsensitive); std::wstring Block;
        for(const auto& Item:Environment) { Block+=Item.toStdWString(); Block.push_back(0); } Block.push_back(0);
        STARTUPINFOW Startup{}; Startup.cb=sizeof(Startup); Startup.dwFlags=STARTF_USESHOWWINDOW; Startup.wShowWindow=SW_HIDE;
        PROCESS_INFORMATION Process{};
        // GPU drivers write logs (e.g. "NVIDIA Corporation/umdlogs") into the working directory.
        // Start in a per-user cache folder so the shared product ROOT stays clean.
#ifdef HC_TEST_DOCUMENT_CACHE
        const auto Cache=QDir::tempPath()+"/hc-test-viewer";
#else
        const auto Cache=QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
#endif
        const auto WorkingDirectory=!Cache.isEmpty() && QDir().mkpath(Cache+"/rhwp-web") ? QDir::toNativeSeparators(Cache+"/rhwp-web") : Root;
        if(!CreateProcessAsUserW(Token.value_,reinterpret_cast<LPCWSTR>(Program.utf16()),Command.data(),&Security,&Security,FALSE,
            CREATE_SUSPENDED|CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,Block.data(),reinterpret_cast<LPCWSTR>(WorkingDirectory.utf16()),&Startup,&Process)) return Fail("web-owner-create");
        S->process_.value_=Process.hProcess; S->pid_=Process.dwProcessId; Handle Thread; Thread.value_=Process.hThread;
        if(!AssignProcessToJobObject(S->job_.value_,S->process_.value_)) { const auto Code=GetLastError(); TerminateProcess(S->process_.value_,1); SetLastError(Code); return Fail("web-owner-assign"); }
        Setup.End();S->startupMetrics_["spawnSetupMs"]=StartupClock.elapsed()-SetupStart;
        const auto LaunchStart=StartupClock.elapsed();
        startup::Scope Handshake("helper.launchAndHandshake");
        if(ResumeThread(Thread.value_)==DWORD(-1)) return Fail("web-owner-resume");
        const auto Deadline=GetTickCount64()+Limits.startupMs_;
        Handle Event; Event.value_=CreateEventW(nullptr,TRUE,FALSE,nullptr); if(!Event.Valid()) return Fail("web-owner-event");
        OVERLAPPED Overlap{}; Overlap.hEvent=Event.value_; DWORD Count=0;
        const bool Connected=ConnectNamedPipe(S->pipe_.value_,&Overlap)!=FALSE;
        if(!Connected)
        {
            const auto Code=GetLastError();
            if(Code!=ERROR_PIPE_CONNECTED && (Code!=ERROR_IO_PENDING || !WaitIo(S->pipe_.value_,S->process_.value_,Overlap,Limits.startupMs_,Count))) return Fail("web-owner-connect");
        }
        ULONG Peer=0;
        if(!GetNamedPipeClientProcessId(S->pipe_.value_,&Peer) || Peer!=S->pid_) return Fail("web-owner-peer");
        HostFrame Ready;
        if(!Transfer(S->pipe_.value_,S->process_.value_,&Ready,sizeof(Ready),false,Deadline)
            || !ValidFrame(Ready,S->connection_) || Ready.type_!=0 || Ready.length_ || Ready.requestId_) return Fail("web-owner-ready");
        if(ParentWindow)
        {
            DWORD Owner=0; const auto Window=reinterpret_cast<HWND>(Ready.window_);
            GetWindowThreadProcessId(Window,&Owner);
            if(Owner!=Peer || !IsChild(reinterpret_cast<HWND>(ParentWindow),Window)) return Fail("web-owner-child-window");
        }
        else if(Ready.window_) return Fail("web-owner-unexpected-window");
        S->childWindow_=static_cast<std::uintptr_t>(Ready.window_);
        S->authenticated_=true;S->startupMetrics_["launchHandshakeMs"]=StartupClock.elapsed()-LaunchStart;S->startupMetrics_["totalMs"]=StartupClock.elapsed();
        return std::unique_ptr<DocumentWebProcess>(new DocumentWebProcess(std::move(S)));
    }
    namespace
    {
        // Writes Bytes to a new section and duplicates a read-only handle into Process. The child's
        // handle keeps the section alive; the owner's closes on return, so nothing accumulates here.
        QString shareSection(HANDLE Process,const QByteArray& Bytes,WebProcessError& Error)
        {
            Handle Mapping;
            const auto Size=quint64(Bytes.size());
            Mapping.value_=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,DWORD(Size>>32),DWORD(Size),nullptr);
            if(!Mapping.Valid()) { Error={"web-payload-create",GetLastError()}; return {}; }
            auto* View=MapViewOfFile(Mapping.value_,FILE_MAP_WRITE,0,0,SIZE_T(Size));
            if(!View) { Error={"web-payload-view",GetLastError()}; return {}; }
            memcpy(View,Bytes.constData(),size_t(Size)); UnmapViewOfFile(View);
            HANDLE Remote=nullptr;
            if(!DuplicateHandle(GetCurrentProcess(),Mapping.value_,Process,&Remote,FILE_MAP_READ,FALSE,0)) { Error={"web-payload-duplicate",GetLastError()}; return {}; }
            return QString::number(quintptr(Remote));
        }
    }
    bool DocumentWebProcess::Exchange(const QByteArray& Request,QByteArray& Reply,std::uint32_t TimeoutMs,WebProcessError& Error,const WebProcessIdentity* Identity)
    {
        auto& S=*state_; std::lock_guard Lock(S.mutex_); Error={}; Reply.clear();
        if(!S.authenticated_ || S.closed_) { Error.code_="web-owner-closed"; return false; }
        const auto Refuse=[&](const char* Code) { Error.code_=QString::fromLatin1(Code); Error.kept_=true; return false; };
        if(!TimeoutMs || TimeoutMs>30000) return Refuse("web-owner-request-budget");
        if(S.sequence_==UINT64_MAX) { S.close(); Error.code_="web-owner-sequence-exhausted"; return false; }
        // A chapter of an editing preview can exceed one frame. It goes through a section for this
        // request alone: the envelope names the request id, document and digest the helper checks.
        // Requests without an identity (the chunked input transfer) keep the inline frame.
        QByteArray Envelope;
        if(Request.size()>HostInlineLimit && Identity) {
            if(!S.epub_ || Identity->documentId_.isEmpty() || quint64(Request.size())>HostEnvelopeLimit) return Refuse("web-owner-request-budget");
            const auto Remote=shareSection(S.process_.value_,Request,Error);
            if(Remote.isEmpty()) { Error.kept_=true; return false; }
            Envelope=QJsonDocument(QJsonObject{{"protocolVersion",1},{"kind","payload"},{"requestId",qint64(S.sequence_+1)},
                {"documentId",Identity->documentId_},{"generation",Identity->generation_},{"byteLength",Request.size()},
                {"sha256",QString::fromLatin1(hc::crypto::Sha256::Hash(Request).toHex())},{"handle",Remote}}).toJson(QJsonDocument::Compact);
        }
        const auto& Payload=Envelope.isEmpty()?Request:Envelope;
        if(Payload.size()>HostPayloadLimit) return Refuse("web-owner-request-budget");
        HostFrame Frame; Frame.connection_=S.connection_; Frame.requestId_=++S.sequence_; Frame.length_=std::uint32_t(Payload.size());
        const auto Deadline=GetTickCount64()+TimeoutMs; HostFrame Response;
        bool Ok=Transfer(S.pipe_.value_,S.process_.value_,&Frame,sizeof(Frame),true,Deadline)
            && Transfer(S.pipe_.value_,S.process_.value_,const_cast<char*>(Payload.constData()),Frame.length_,true,Deadline)
            && Transfer(S.pipe_.value_,S.process_.value_,&Response,sizeof(Response),false,Deadline)
            && ValidFrame(Response,S.connection_) && Response.type_==2 && Response.requestId_==Frame.requestId_ && !Response.window_;
        if(Ok) { Reply.resize(Response.length_); Ok=Transfer(S.pipe_.value_,S.process_.value_,Reply.data(),Response.length_,false,Deadline); }
        if(!Ok) { Error={"web-owner-exchange",GetLastError()}; Reply.clear(); S.close(); }
        return Ok;
    }
    QString DocumentWebProcess::ShareEpubInput(const QByteArray& Bytes, WebProcessError& Error)
    {
        std::lock_guard Lock(state_->mutex_); Error={};
        if(!state_->authenticated_ || state_->closed_ || !state_->epub_ || state_->epubShared_
            || Bytes.isEmpty() || Bytes.size()>64*1024*1024) { Error.code_="epub-mapping-admission"; return {}; }
        auto Mapping=std::make_unique<Handle>();
        Mapping->value_=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,DWORD(Bytes.size()),nullptr);
        if(!Mapping->Valid()) { Error={"epub-mapping-create",GetLastError()}; return {}; }
        auto* View=MapViewOfFile(Mapping->value_,FILE_MAP_WRITE,0,0,SIZE_T(Bytes.size()));
        if(!View) { Error={"epub-mapping-view",GetLastError()}; return {}; }
        memcpy(View,Bytes.constData(),size_t(Bytes.size())); UnmapViewOfFile(View);
        // Allocate owner storage before duplication, so no allocation failure
        // can leave an untracked remote handle in the authenticated child.
        state_->leases_.push_back(std::move(Mapping));
        HANDLE Remote=nullptr;
        if(!DuplicateHandle(GetCurrentProcess(),state_->leases_.back()->value_,state_->process_.value_,&Remote,FILE_MAP_READ,FALSE,0)) {
            Error={"epub-mapping-duplicate",GetLastError()}; state_->leases_.pop_back(); return {};
        }
        state_->epubShared_=true;
        return QString::number(quintptr(Remote));
    }
    QString DocumentWebProcess::SharePayload(const QByteArray& Bytes, WebProcessError& Error)
    {
        std::lock_guard Lock(state_->mutex_); Error={};
        if(!state_->authenticated_ || state_->closed_ || !state_->epub_ || Bytes.isEmpty() || quint64(Bytes.size())>HostEnvelopeLimit) { Error.code_="web-payload-admission"; return {}; }
        return shareSection(state_->process_.value_,Bytes,Error);
    }

    WebProcessSnapshot DocumentWebProcess::Snapshot() const
    {
        auto& S=*state_; std::lock_guard Lock(S.mutex_); WebProcessSnapshot Out; Out.processId_=S.pid_;
        Out.childWindow_=S.authenticated_?S.childWindow_:0;Out.startupMetrics_=S.startupMetrics_;
        Out.authenticated_=S.authenticated_; Out.running_=S.process_.Valid() && WaitForSingleObject(S.process_.value_,0)==WAIT_TIMEOUT;
        if(S.job_.Valid())
        {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION Accounting{}; JOBOBJECT_EXTENDED_LIMIT_INFORMATION Usage{};
            if(QueryInformationJobObject(S.job_.value_,JobObjectBasicAccountingInformation,&Accounting,sizeof(Accounting),nullptr)) Out.activeProcesses_=Accounting.ActiveProcesses;
            if(QueryInformationJobObject(S.job_.value_,JobObjectExtendedLimitInformation,&Usage,sizeof(Usage),nullptr)) Out.peakJobBytes_=Usage.PeakJobMemoryUsed;
        }
        return Out;
    }
    std::uint64_t DocumentWebProcess::PrivateBytes() const
    {
        auto& S=*state_; std::lock_guard Lock(S.mutex_);
        struct { JOBOBJECT_BASIC_PROCESS_ID_LIST list_; ULONG_PTR more_[63]; } Processes{};
        if(!S.job_.Valid() || !QueryInformationJobObject(S.job_.value_,JobObjectBasicProcessIdList,&Processes,sizeof(Processes),nullptr)) return 0;
        std::uint64_t Total=0;
        for(DWORD Index=0;Index<Processes.list_.NumberOfProcessIdsInList;++Index) {
            Handle Process; Process.value_=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,DWORD(Processes.list_.ProcessIdList[Index]));
            PROCESS_MEMORY_COUNTERS_EX Memory{}; Memory.cb=sizeof(Memory);
            if(Process.Valid() && GetProcessMemoryInfo(Process.value_,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Memory),sizeof(Memory))) Total+=Memory.PrivateUsage;
        }
        return Total;
    }
    bool DocumentWebProcess::Close(std::uint32_t TimeoutMs) { auto& S=*state_; std::lock_guard Lock(S.mutex_); return S.close(TimeoutMs); }
}
