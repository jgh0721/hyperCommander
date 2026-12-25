#pragma once

/// 모듈
#include "model.hpp"
#include "reach.hpp"
#include "../receiver.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/admin/confirmation.hpp"
#include "commonLibs/remote/admin/enrollment.hpp"
#include "commonLibs/remote/admin/servicePipe.hpp"
#include "commonLibs/remote/ipc/identity.hpp"
#include "HyperCommanderAdmin/service/runtime/service.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCborArray>

namespace hc::remote::peer::elevation
{
inline DWORD Running()
{
    auto Manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!Manager) return 0;
    auto Service = OpenServiceW(Manager, admin::Name, SERVICE_QUERY_STATUS);
    CloseServiceHandle(Manager);
    if (!Service) return 0;
    SERVICE_STATUS_PROCESS Info{};
    DWORD Size{};
    bool Ok = QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&Info), sizeof Info, &Size);
    CloseServiceHandle(Service);
    return Ok && Info.dwCurrentState == SERVICE_RUNNING ? Info.dwProcessId : 0;
}

struct Response
{
    int reason_ = -1;
    QByteArray bytes_;
    bool Ok() const { return !reason_; }
};

// Local SCM identity and session are checked before writing the signed body.
// Only the HC owner can construct a maintenance request. Network callers
// are restricted to Issue, Execute, Poll and Cancel below.
inline Response Call(const QByteArray& Id, admin::Verb Mode, QByteArray Body = {}, QByteArray Signature = {})
{
    auto Server = Running();
    if (!Server || Id.size() != 16) return {};
    Handle Pipe;
    QDeadlineTimer Deadline(5000);
    do {
        Pipe = Handle(CreateFileW(admin::PipeName, admin::ClientAccess, 0, nullptr,
            OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION | FILE_FLAG_OVERLAPPED, nullptr));
        if (Pipe || GetLastError() != ERROR_PIPE_BUSY) break;
        WaitNamedPipeW(admin::PipeName, 100);
    } while (!Deadline.hasExpired());
    if (!Pipe || !admin::ServerMatches(Pipe.value_, Server)) return {};
    auto Transfer = [&](QByteArray& Bytes, bool Send) {
        Handle Event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!Event) return false;
        OVERLAPPED Op{};
        Op.hEvent = Event.value_;
        DWORD Count{};
        BOOL Done = Send ? WriteFile(Pipe.value_, Bytes.constData(), DWORD(Bytes.size()), &Count, &Op)
                         : ReadFile(Pipe.value_, Bytes.data(), DWORD(Bytes.size()), &Count, &Op);
        if (!Done) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            if (WaitForSingleObject(Event.value_, DWORD(Deadline.remainingTime())) != WAIT_OBJECT_0) {
                CancelIoEx(Pipe.value_, &Op);
                GetOverlappedResult(Pipe.value_, &Op, &Count, TRUE);
                return false;
            }
            if (!GetOverlappedResult(Pipe.value_, &Op, &Count, FALSE)) return false;
        }
        if (!Send) Bytes.resize(Count);
        return Count && Count == Bytes.size();
    };
    auto Packet = Encode({{1, 1}, {2, qint64(GetCurrentProcessId())}, {3, Id}, {4, int(Mode)}, {5, Body}, {6, Signature}});
    if (!Transfer(Packet, true)) return {};
    Packet.resize(MaxBody);
    if (!Transfer(Packet, false)) return {};
    QByteArray Ack("!");
    if (!Transfer(Ack, true)) return {};
    auto M = Decode(Packet);
    if (!M || M->value(3).toByteArray().size() != 16) return {};
    return {int(M->value(1).toInteger(-1)), M->value(2).toByteArray()};
}

// Only the installed service can authorize a switch. The local inventory
// is a hint to avoid starting its maintenance process on every login.
inline bool NeedsUpdate()
{
    QFile Inventory(QCoreApplication::applicationDirPath() + "/product-inventory.json");
    if (!Inventory.open(QIODevice::ReadOnly) || Inventory.size() > 1048576) return false;
    auto Version = QJsonDocument::fromJson(Inventory.readAll()).object().value("version").toString();
    if (Version.isEmpty()) return false;
    auto Manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!Manager) return false;
    auto Service = OpenServiceW(Manager, admin::Name, SERVICE_QUERY_CONFIG);
    CloseServiceHandle(Manager);
    if (!Service) return false;
    alignas(QUERY_SERVICE_CONFIGW) BYTE Buffer[8192]{};
    DWORD Size{};
    auto* Config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(Buffer);
    auto Ok = QueryServiceConfigW(Service, Config, sizeof Buffer, &Size);
    CloseServiceHandle(Service);
    if (!Ok || !Config->lpBinaryPathName) return false;
    auto Path = QDir::fromNativeSeparators(QString::fromWCharArray(Config->lpBinaryPathName));
    return !Path.endsWith("/" + Version + "/" + admin::Image + "\" --admin-service", Qt::CaseInsensitive);
}

inline QStringList Paths(const Access& Pc)
{
    if (Pc.roots_ != QStringList{"*"}) return Pc.roots_;
    QStringList List;
    auto Mask = GetLogicalDrives();
    for (int I = 0; I < 26; ++I) {
        if (!(Mask & (1u << I))) continue;
        QString Drive = QString(QChar('A' + I)) + ":/";
        if (GetDriveTypeW(QDir::toNativeSeparators(Drive).toStdWString().c_str()) == DRIVE_FIXED) List << Drive;
    }
    return List;
}

inline bool Enroll(const QList<pair::Pending>& Peers, const QByteArray& Local, const QString& Config)
{
    if (Peers.isEmpty() || Peers.size() > 64) return false;
    QTemporaryDir Files(Config + "/admin-XXXXXX");
    if (!Files.isValid()) return false;
    QString Args = "--admin-enroll";
    for (auto& Pc : Peers) {
        auto Extra = QCborValue::fromCbor(Pc.settings_).toMap();
        QStringList Roots;
        for (auto Root : Extra.value(5).toArray()) Roots << Root.toString();
        if (Roots.isEmpty() || Roots.size() > 64 || !Pc.local_.manage_) return false;
        admin::Policy Policy;
        Policy.product_ = QCoreApplication::applicationDirPath();
        Policy.context_ = {Pc.peer_.id_, Local, QByteArray(16, 0), ipc::Identity(GetCurrentProcess()).split(':').first(),
            {}, Pc.peer_.admin_, Pc.local_.generation_};
        Policy.actions_ = Extra.value(1).toBool() ? 511 : (511 & ~(1 << 1));
        for (auto& Path : Roots) {
            auto Id = admin::RootId(Path);
            if (Id.size() != 24) return false;
            if (Policy.root_.isEmpty()) { Policy.root_ = Path; Policy.rootId_ = Id; }
            else Policy.additional_.append({Path, Id});
        }
        auto Bytes = Policy.EncodePolicy();
        QSaveFile File(Files.filePath(QString::fromLatin1(Pc.peer_.id_.toHex())));
        if (Bytes.isEmpty() || !File.open(QIODevice::WriteOnly) || File.write(Bytes) != Bytes.size() || !File.commit()) return false;
        Args += " \"" + QDir::toNativeSeparators(File.fileName()) + "\" " + admin::PolicyDigest(Bytes);
    }
    return Args.size() < 30000 && Elevate(Args);
}

inline void Bind(Options& O, pair::Registry& Store, QByteArray Local, Model* Ui, std::shared_ptr<admin::Notices> Notices)
{
    O.features_ << "admin.approve";
    O.execute_ = [Previous = O.execute_, &Store, Local, Ui, Notices](const Principal& Who, const QString& Channel,
        const Frame& F, std::stop_token Stop, const Options::Publish& Emit) {
        auto R = F.kind_ == Kind::Request ? Request::Parse(F.Fields()) : std::nullopt;
        if (!R || R->op_ != "admin.approve") return Previous(Who, Channel, F, Stop, Emit);
        auto Deny = [&](const char* Reason) {
            return Frame{Kind::Error, F.request_, 0, 0, Encode(Error{storage::ErrorCategory::AccessDenied, Reason}.Fields())};
        };
        auto P = Store.Active(Who.peer_);
        if (!P || Who.address_ || Who.key_ != P->peer_.user_ || Who.generation_ != P->local_.generation_
            || !P->local_.manage_ || Stop.stop_requested()) return Deny("admin.denied");
        auto& M = R->args_;
        auto Op = M.value(1).toInteger(-1);
        auto Extra = QCborValue::fromCbor(P->settings_).toMap();
        if (Op == 0 && M.size() == 1) {
            const bool Active = Extra.value(3).toBool() && Running();
            return Frame{Kind::Response, F.request_, 0, 0, Encode({{1, Active}, {2, Extra.value(5).toArray()}})};
        }
        if (Op == 7 && M.size() == 1) {
            if (Notices->Allow(Who.peer_, GetTickCount64())) QMetaObject::invokeMethod(Ui, [Ui, Name = P->peer_.name_] {
                if (Ui->notify_) Ui->notify_(QObject::tr("관리자 작업"), QObject::tr("%1에서 승인을 요청했습니다. 맡긴 작업을 확인하세요.").arg(Name));
            });
            return Frame{Kind::Response, F.request_, 0, 0, Encode({{1, true}})};
        }
        if (!Extra.value(3).toBool()) return Deny("admin.unregistered");
        if ((Op != 1 && Op != 2 && Op != 5 && Op != 6) || M.size() != 3
            || !M.value(2).isByteArray() || !M.value(3).isByteArray()) return Deny("admin.invalid");
        auto Body = M.value(2).toByteArray(), Signature = M.value(3).toByteArray();
        if (Op == 2) {
            auto V = admin::Challenge::Parse(Body);
            if (!V || V->context_.a_ != Who.peer_ || V->context_.b_ != Local
                || V->context_.generation_ != Who.generation_ || V->context_.key_ != P->peer_.admin_
                || !admin::Signed{Body, Signature}.Verify(P->peer_.admin_)) return Deny("admin.changed");
        } else if (!Signature.isEmpty() || (Op == 1 ? !admin::Job::Parse(Body) : Body.size() != 16)) return Deny("admin.invalid");
        auto Reply = Call(Who.peer_, admin::Verb(Op), Body, Signature);
        if (!Reply.Ok()) return Deny(Reply.reason_ == int(admin::Audit::Registration) || Reply.reason_ == -1 ?
            "admin.unregistered" : "admin.denied");
        return Frame{Kind::Response, F.request_, 0, 0, Encode({{1, Reply.bytes_}, {2, Extra.value(5)}})};
    };
}
}
