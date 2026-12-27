#include "stdafx.h"
#include "pipe.hpp"

/// 공통 라이브러리
#include "identity.hpp"
#include "commonLibs/layout/productLayout.hpp"
#if HC_REMOTE_SIGNED
#include "HyperCommanderUpdater/updateTrust.hpp"
#endif
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QProcess>
#include <QThread>
#include <QUuid>

namespace hc::remote
{
    namespace
    {
        QString role(QString Image, PipeEndpoint Target)
        {
            if (Target == PipeEndpoint::Video)
            {
#if HC_VIDEO_FIXTURE
                if (Image == "hc_video_tests.exe" || Image == "hc_smb_tests.exe") return "hc";
                if (Image == "hc_document_video_tests.exe") return "editor";
#endif
                if (Image == layout::PluginHost) return "broker";
                if (Image == "HyperEditor.exe") return "editor";
                if (Image == "HyperCommander.exe") return "hc";
                if (Image == "HyperSearch.exe") return "search";
                return {};
            }
            static const QMap<QString, QString> Roles = {{"HyperCommander.exe", "hc"},
                                                         {"HyperEditor.exe", "editor"},
                                                         {"HyperCompare.exe", "compare"},
                                                         {"HyperCompareCli.exe", "cli"},
                                                         {"HyperSearch.exe", "search"},
                                                         {layout::PluginHost, "broker"}
#if HC_REMOTE_FIXTURE
                                                         ,
                                                         {"hc_remote_2b_tests.exe", "hc"},
                                                         {"hc_remote_2c_tests.exe", "hc"},
                                                         {"hc_remote_2f_tests.exe", "hc"},
                                                         {"hc_smb_tests.exe", "hc"},
                                                         {"hc_remote_3a_tests.exe", "hc"},
                                                         {"hc_remote_6a_tests.exe", "hc"},
                                                         {"hc_remote_editor_tests.exe", "editor"},
                                                         {"hc_remote_3b_tests.exe", "hc"},
                                                         {"hc_remote_3c_tests.exe", "hc"},
                                                         {"hc_remote_5c_tests.exe", "hc"},
                                                         {"hc_remote_7_tests.exe", "compare"},
                                                         {"hc_remote_9c_tests.exe", "hc"},
                                                         {"hc_remote_10b_tests.exe", "hc"},
                                                         {"hc_remote_10c_tests.exe", "hc"},
                                                         {"hc_remote_probe.exe", "hc"},
                                                         {"hc_remote_test_host.exe", "broker"}
#endif
            };
            return Roles.value(Image);
        }
        QString broker(const Scope &S)
        {
            if (S.endpoint_ == PipeEndpoint::Video) return layout::PluginHost;
#if HC_REMOTE_FIXTURE
            return "hc_remote_test_host.exe";
#else
            return layout::PluginHost;
#endif
        }
        QString generation(HANDLE Process)
        {
            FILETIME Creation, Exit, Kernel, User;
            if (!GetProcessTimes(Process, &Creation, &Exit, &Kernel, &User))
                return {};
            return QString::number(GetProcessId(Process)) + "-" +
                   QString::number(quint64(Creation.dwHighDateTime) << 32 | Creation.dwLowDateTime);
        }
        bool verify(Pipe &P, const Scope &S, bool Server, DWORD Expected = 0)
        {
            auto Pid = Server ? GetNamedPipeServerProcessId : GetNamedPipeClientProcessId;
            ULONG Id = 0, Again = 0;
            if (!Pid(P.file_.value_, &Id) || !Id || (Expected && Expected != Id))
                return false;
            P.process_ = Handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Id));
            if (!P.process_)
                return false;
            auto Identity = ipc::Identity(GetCurrentProcess(), true);
            if (Identity.isEmpty() || Identity != ipc::Identity(P.process_.value_, true))
                return false;
            auto Image = ipc::Image(P.process_.value_);
            auto Leaf = QFileInfo(Image).fileName();
            P.role_ = role(Leaf, S.endpoint_);
            P.instance_ = generation(P.process_.value_);
            return !P.role_.isEmpty() && (Server ? Leaf == broker(S) : (S.endpoint_ == PipeEndpoint::Video || P.role_ != "broker")) && !P.instance_.isEmpty() &&
                   !Image.compare(S.root_ + '/' + Leaf, Qt::CaseInsensitive) && TrustedFile(S.root_, Leaf) &&
                   Pid(P.file_.value_, &Again) && Id == Again && P.Alive();
        }
        struct Security
        {
            SECURITY_ATTRIBUTES attributes_{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
            Security()
            {
                auto Sid = ipc::Identity(GetCurrentProcess()).split(':').first();
                auto Sddl = QString("D:P(A;;GA;;;%1)").arg(QString::fromLatin1(Sid)).toStdWString();
                if (!Sid.isEmpty())
                    ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1,
                                                                         &attributes_.lpSecurityDescriptor, nullptr);
            }
            ~Security() { LocalFree(attributes_.lpSecurityDescriptor); }
        };
        // startDetached outlives the cancelled connection. A reload in the
        // same process must wait for that launch, with the same expected PID.
        // The named startup mutex serializes callers for each scope. Different
        // scopes may access this short-lived index concurrently.
        qint64 pendingVideoStart(const QString &Name, qint64 Started = 0)
        {
            static QMutex Mutex;
            using Starts = QHash<QString, QPair<qint64, QDeadlineTimer>>;
            static Starts Pending;
            QMutexLocker Lock(&Mutex);
            Pending.removeIf([](Starts::iterator It) { return It.value().second.hasExpired(); });
            if (Started)
            {
                Pending.insert(Name, {Started, QDeadlineTimer(8000)});
                return 0;
            }
            const auto Pid = Pending.take(Name).first;
            if (!Pid)
                return 0;
            Handle Process(OpenProcess(SYNCHRONIZE, FALSE, DWORD(Pid)));
            return Process && WaitForSingleObject(Process.value_, 0) == WAIT_TIMEOUT ? Pid : 0;
        }
        bool finish(HANDLE H, OVERLAPPED &Op, QDeadlineTimer Deadline, std::stop_token Stop, DWORD &Count)
        {
            if (GetLastError() != ERROR_IO_PENDING)
                return false;
            std::stop_callback Cancel(Stop, [&] { CancelIoEx(H, &Op); });
            if (WaitForSingleObject(Op.hEvent, DWORD(Deadline.remainingTime())) == WAIT_OBJECT_0)
                return GetOverlappedResult(H, &Op, &Count, FALSE);
            CancelIoEx(H, &Op);
            // Cancellation can lose to a completed connect or transfer. Drain
            // the OVERLAPPED and report the actual result in either case.
            return GetOverlappedResult(H, &Op, &Count, TRUE) != FALSE;
        }
    } // namespace
    bool TrustedFile(const QString &Root, const QString &Relative)
    {
        auto Path = Root + '/' + Relative;
        auto Native = QDir::toNativeSeparators(Path).toStdWString();
        Handle File(CreateFileW(Native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION Info{};
        wchar_t Final[32768];
        if (!File || !GetFileInformationByHandle(File.value_, &Info) ||
            Info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY) || Info.nNumberOfLinks != 1 ||
            (!Info.nFileIndexLow && !Info.nFileIndexHigh))
            return false;
        auto N = GetFinalPathNameByHandleW(File.value_, Final, std::size(Final), 0);
        if (!N || N >= std::size(Final) ||
            QString::fromWCharArray(Final, N).compare("\\\\?\\" + QDir::toNativeSeparators(Path), Qt::CaseInsensitive))
            return false;
#if HC_REMOTE_SIGNED
        try
        {
            update::VerifyProductSignature(Native, Relative.toStdString());
            QFile Inventory(Root + "/product-inventory.json");
            if (!Inventory.open(QIODevice::ReadOnly) || Inventory.size() > 1048576)
                return false;
            QByteArray Expected;
            for (auto V : QJsonDocument::fromJson(Inventory.readAll()).object()["files"].toArray())
            {
                auto O = V.toObject();
                if (O["path"] == Relative || O["path"] == "Libs/RootFiles/" + Relative)
                {
                    if (!Expected.isEmpty())
                        return false;
                    Expected = O["sha256"].toString().toLatin1();
                }
            }
            return Expected.size() == 64 && update::HashFile(Native) == Expected.toStdString();
        }
        catch (...)
        {
            return false;
        }
#else
        return true;
#endif
    }
    std::optional<Scope> Scope::Current(const QString &Config, PipeEndpoint Target)
    {
        auto Image = ipc::Image(GetCurrentProcess());
        auto Root = QFileInfo(Image).absolutePath();
        auto Real = QDir(Config).canonicalPath();
        auto Id = ipc::Identity(GetCurrentProcess(), true);
        auto Role = role(QFileInfo(Image).fileName(), Target);
        if (Config.isEmpty() || Real.isEmpty() || Role.isEmpty() || Id.isEmpty())
            return {};
        return Scope{Root, Real, ipc::Digest({ipc::Canonical(Root), ipc::Canonical(Real), QString::fromLatin1(Id)}), Role, Target};
    }
    QString Scope::Pipe() const
    {
        if (endpoint_ == PipeEndpoint::Video)
            return "\\\\.\\pipe\\HyperCommander.Video.v1." + name_;
        return "\\\\.\\pipe\\HyperCommander.Remote.v1." + name_ + ".broker";
    }
    QString Scope::Gate() const
    {
        return "Local\\HyperCommander.Remote.v1." + name_ + ".stop";
    }
    bool Scope::Ready() const
    {
        return ipc::GateOpen(Gate());
    }
    Handle Listen(const Scope &S, bool First)
    {
        Security A;
        if (!A.attributes_.lpSecurityDescriptor)
            return Handle();
        return Handle(CreateNamedPipeW(
            S.Pipe().toStdWString().c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (First ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 64, HeaderSize + MaxData, HeaderSize + MaxData, 5000, &A.attributes_));
    }
    std::unique_ptr<Pipe> Accept(Handle &Listener, const Scope &S, QDeadlineTimer Deadline, std::stop_token Stop)
    {
        if (!Listener || Stop.stop_requested())
            return {};
        Handle Event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!Event)
        {
            QThread::msleep(10);
            return {};
        }
        OVERLAPPED Op{};
        Op.hEvent = Event.value_;
        DWORD Count = 0;
        if (!ConnectNamedPipe(Listener.value_, &Op) && GetLastError() != ERROR_PIPE_CONNECTED &&
            !finish(Listener.value_, Op, Deadline, Stop, Count))
        {
            // A client can connect and close before ConnectNamedPipe. The
            // instance then returns ERROR_NO_DATA until it is disconnected.
            // An ordinary cancelled wait leaves a listening instance intact.
            const auto Error = GetLastError();
            if (Error != ERROR_OPERATION_ABORTED || (!Deadline.hasExpired() && !Stop.stop_requested()))
            {
                if (!DisconnectNamedPipe(Listener.value_) && GetLastError() != ERROR_PIPE_NOT_CONNECTED)
                    Listener = Listen(S, false);
                QThread::msleep(10);
            }
            return {};
        }
        // Reserve the replacement while the current instance is still open.
        // At the instance limit recycle this one instead of losing the listener.
        auto Next = Listen(S, false);
        if (!Next || Stop.stop_requested())
        {
            DisconnectNamedPipe(Listener.value_);
            if (!Stop.stop_requested())
                QThread::msleep(10);
            return {};
        }
        auto P = std::make_unique<Pipe>();
        P->file_ = std::move(Listener);
        Listener = std::move(Next);
        if (!verify(*P, S, false))
            return {};
        return P;
    }
    std::unique_ptr<Pipe> Connect(const Scope &S, QDeadlineTimer Deadline, std::stop_token Stop, bool* ExistingOnlyAbsent)
    {
        if (ExistingOnlyAbsent) *ExistingOnlyAbsent = false;
        Security A;
        if (!A.attributes_.lpSecurityDescriptor)
            return {};
        Handle Lock(CreateMutexW(&A.attributes_, FALSE, ((S.endpoint_ == PipeEndpoint::Video ? "Local\\HC.Video.Start." : "Local\\HC.Remote.Start.") + S.name_).toStdWString().c_str()));
        if (!Lock)
            return {};
        for (;;)
        {
            if (Stop.stop_requested() || Deadline.hasExpired())
                return {};
            auto Wait = WaitForSingleObject(Lock.value_, 10);
            if (Wait == WAIT_OBJECT_0 || Wait == WAIT_ABANDONED)
                break;
            if (Wait != WAIT_TIMEOUT)
                return {};
        }
        struct Release
        {
            HANDLE lock_;
            ~Release() { ReleaseMutex(lock_); }
        } Guard{Lock.value_};
        qint64 Started = 0;
        while (!Stop.stop_requested() && !Deadline.hasExpired() && S.Ready())
        {
            auto P = std::make_unique<Pipe>();
            P->file_ = Handle(CreateFileW(S.Pipe().toStdWString().c_str(), FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, 0,
                                          nullptr, OPEN_EXISTING,
                                          FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
            if (P->file_)
            {
                if (!verify(*P, S, true, DWORD(Started)))
                    return {};
                return P;
            }
            auto Code = GetLastError();
            if (Code != ERROR_PIPE_BUSY && Code != ERROR_FILE_NOT_FOUND)
                return {};
            if (Code == ERROR_FILE_NOT_FOUND && ExistingOnlyAbsent) {
                *ExistingOnlyAbsent = true;
                return {};
            }
            if (Code == ERROR_FILE_NOT_FOUND && !Started && S.endpoint_ == PipeEndpoint::Video)
                Started = pendingVideoStart(S.name_);
            if (Code == ERROR_FILE_NOT_FOUND && !Started)
            {
                if (!TrustedFile(S.root_, broker(S)))
                    return {};
                QProcess Child;
                Child.setProgram(S.root_ + '/' + broker(S));
                Child.setArguments({S.endpoint_ == PipeEndpoint::Video ? "--video-session" : "--remote-broker", S.config_});
                Child.setWorkingDirectory(S.root_);
                Child.setStandardInputFile(QProcess::nullDevice());
                Child.setStandardOutputFile(QProcess::nullDevice());
                Child.setStandardErrorFile(QProcess::nullDevice());
                Child.setCreateProcessArgumentsModifier([](auto Args) {
                    Args->flags |= CREATE_NO_WINDOW;
                    Args->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
                    Args->startupInfo->wShowWindow = SW_HIDE;
                });
                if (!Child.startDetached(&Started) || !Started)
                    return {};
            }
            QThread::msleep(10);
        }
        if (Started && S.endpoint_ == PipeEndpoint::Video && Stop.stop_requested())
            pendingVideoStart(S.name_, Started);
        return {};
    }
    bool Pipe::Alive() const
    {
        return file_ && process_ && WaitForSingleObject(process_.value_, 0) == WAIT_TIMEOUT;
    }
    Pipe::~Pipe()
    {
        if (reading_)
        {
            DWORD N = 0;
            CancelIoEx(file_.value_, &read_);
            GetOverlappedResult(file_.value_, &read_, &N, TRUE);
        }
        SecureZeroMemory(buffer_.data(), buffer_.size());
    }
    bool VerifyBroker(HANDLE File, const Scope& S, const QString& Instance)
    {
        auto P = std::make_unique<Pipe>();
        return S.Ready() && DuplicateHandle(GetCurrentProcess(), File, GetCurrentProcess(), &P->file_.value_, 0,
            FALSE, DUPLICATE_SAME_ACCESS) && verify(*P, S, true) && P->instance_ == Instance;
    }
    bool Pipe::Transfer(void* Data, DWORD Size, bool Write, QDeadlineTimer Deadline, std::stop_token Stop)
    {
        auto Bytes = static_cast<char*>(Data);
        while (Size) {
            if (!sent_ || !Alive() || Stop.stop_requested() || Deadline.hasExpired()) return false;
            OVERLAPPED Op{};
            Op.hEvent = sent_.value_;
            ResetEvent(Op.hEvent);
            DWORD Count{};
            auto Done = Write ? WriteFile(file_.value_, Bytes, Size, &Count, &Op) : ReadFile(file_.value_, Bytes, Size, &Count, &Op);
            if ((!Done && !finish(file_.value_, Op, Deadline, Stop, Count)) || !Count) return false;
            Size -= Count;
            Bytes += Count;
        }
        return true;
    }
    bool Pipe::arm()
    {
        if (reading_)
            return true;
        if (!ready_)
            return false;
        read_ = {};
        read_.hEvent = ready_.value_;
        ResetEvent(read_.hEvent);
        reading_ = ReadFile(file_.value_, buffer_.data(), DWORD(buffer_.size()), nullptr, &read_) ||
                   GetLastError() == ERROR_IO_PENDING;
        return reading_;
    }
    bool Pipe::collect()
    {
        DWORD N = 0;
        reading_ = false;
        if (!GetOverlappedResult(file_.value_, &read_, &N, FALSE) || !N)
            return false;
        auto First = queue_.size();
        bool Ok = decoder_.Feed(QByteArrayView(buffer_.data(), N), queue_);
        SecureZeroMemory(buffer_.data(), N);
        for (auto I = First; I < queue_.size(); ++I)
            queued_ += queue_[I].body_.size();
        return Ok && queued_ <= TotalWindow && queue_.size() <= 4096;
    }
    bool Pipe::Wait(HANDLE Wake, DWORD Timeout)
    {
        if (!queue_.isEmpty())
            return true;
        if (!arm())
            return false;
        HANDLE Events[]{ready_.value_, Wake, process_.value_};
        auto R = WaitForMultipleObjects(3, Events, FALSE, Timeout);
        if (R == WAIT_OBJECT_0)
            return collect();
        return R == WAIT_TIMEOUT || R == WAIT_OBJECT_0 + 1;
    }
    bool Pipe::Available() const
    {
        return !queue_.isEmpty() || (reading_ && WaitForSingleObject(ready_.value_, 0) == WAIT_OBJECT_0);
    }
    bool Pipe::Send(const Frame &F, std::stop_token Stop)
    {
        auto B = Pack(F);
        auto Clean = qScopeGuard([&] {
            if (F.kind_ == Kind::Answer)
                Frame::Wipe(B);
        });
        if (B.isEmpty() || Stop.stop_requested())
            return false;
        // The pipe owner completes or cancels each write before the next one.
        if (!sent_ || !ResetEvent(sent_.value_))
            return false;
        OVERLAPPED Op{};
        Op.hEvent = sent_.value_;
        DWORD Count = 0;
        if (WriteFile(file_.value_, B.constData(), DWORD(B.size()), &Count, &Op))
            return Count == B.size();
        if (GetLastError() != ERROR_IO_PENDING)
            return false;
        // A peer may also be writing a frame larger than the pipe buffer.
        // Keep draining input even while waiting for this write to finish.
        std::stop_callback Cancel(Stop, [&] { CancelIoEx(file_.value_, &Op); });
        QDeadlineTimer Deadline(5000);
        while (!Stop.stop_requested() && !Deadline.hasExpired() && arm())
        {
            HANDLE Events[]{Op.hEvent, ready_.value_};
            auto R = WaitForMultipleObjects(2, Events, FALSE, DWORD(Deadline.remainingTime()));
            if (R == WAIT_OBJECT_0)
                return GetOverlappedResult(file_.value_, &Op, &Count, FALSE) && Count == B.size();
            if (R != WAIT_OBJECT_0 + 1 || !collect())
                break;
        }
        CancelIoEx(file_.value_, &Op);
        GetOverlappedResult(file_.value_, &Op, &Count, TRUE);
        return false;
    }
    bool Pipe::Receive(Frame &F, QDeadlineTimer Deadline, std::stop_token Stop)
    {
        while (queue_.isEmpty())
        {
            if (Stop.stop_requested() || Deadline.hasExpired() || !arm())
                return false;
            std::stop_callback Cancel(Stop, [&] { CancelIoEx(file_.value_, &read_); });
            if (WaitForSingleObject(ready_.value_, DWORD(Deadline.remainingTime())) != WAIT_OBJECT_0 || !collect())
                return false;
        }
        F = queue_.takeFirst();
        queued_ -= F.body_.size();
        return true;
    }
    Offer Capabilities(QString Role, QString Instance)
    {
        return {
            HC_REMOTE_VERSION,
            Role,
            Instance.isEmpty() ? generation(GetCurrentProcess()) : Instance,
            {"session", "exec", "fs.stat", "fs.list", "fs.read", "fs.unlock", "fs.write", "fs.attrs", "fs.rename", "fs.copy", "fs.hash",
             "fs.watch", "fs.find", "view.lines", "view.tile", "view.pdf", "edit.patch", "job.submit", "job.follow", "job.stage", "index.query", "compare"},
            {"session"}};
    }
} // namespace hc::remote
