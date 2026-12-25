#include "stdafx.h"
#include "HyperCommanderAdmin/service/install/install.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/ipc/identity.hpp"
#include "commonLibs/remote/admin/enrollment.hpp"
#include "commonLibs/remote/admin/servicePipe.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonObject>
#include <QSaveFile>
#include <QScopeGuard>
#include <QUuid>
#include <wincrypt.h>

#ifndef HC_ADMIN_VM_FIXTURE
#error This diagnostic must never be linked to a product target.
#endif

using namespace hc::remote;
using namespace hc::remote::admin;
namespace
{
const QByteArray Peer(16, 'A');
QString root() { return QCoreApplication::applicationDirPath(); }
bool save(const QString& Name, const QByteArray& Bytes)
{
    QSaveFile File(root() + '/' + Name);
    return !Bytes.isEmpty() && File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() && File.commit();
}

QByteArray read(const QString& Name)
{
    QFile File(root() + '/' + Name);
    return File.open(QIODevice::ReadOnly) && File.size() <= MaxBody ? File.readAll() : QByteArray();
}

QByteArray seal(QByteArray Bytes, bool Protect)
{
    DATA_BLOB Input{DWORD(Bytes.size()), reinterpret_cast<PBYTE>(Bytes.data())}, Out{};
    if (!(Protect ? CryptProtectData(&Input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Out)
        : CryptUnprotectData(&Input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Out))) return {};
    const QByteArray Value(reinterpret_cast<const char*>(Out.pbData), Out.cbData);
    LocalFree(Out.pbData);
    return Value;
}

bool inventory(QString Version)
{
    QJsonArray Files;
    for (auto Leaf : {Image, "Qt6Core.dll", "Qt6Network.dll"}) {
        QFile File(root() + '/' + Leaf);
        QCryptographicHash Hash(QCryptographicHash::Sha256);
        if (!File.open(QIODevice::ReadOnly) || !Hash.addData(&File)) return false;
        Files.append(QJsonObject{{"path", Leaf}, {"size", File.size()}, {"version", Version},
            {"sha256", QString::fromLatin1(Hash.result().toHex())}});
    }
    return save("product-inventory.json", QJsonDocument(QJsonObject{{"version", Version}, {"files", Files}}).toJson());
}

struct Response
{
    int code_ = -1;
    QByteArray body_;
};

Response send(Verb Action, const QByteArray& Body = {}, const QByteArray& Signature = {}, QByteArray Id = Peer)
{
    QDeadlineTimer End(4000);
    Handle Pipe;
    do {
        Pipe = Handle(CreateFileW(PipeName, ClientAccess, 0, nullptr,
            OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
        if (Pipe) break;
        Sleep(50);
    } while (!End.hasExpired());
    if (!Pipe) return {};
    if (!ServerMatches(Pipe.value_, 0)) return {};
    auto Bytes = Encode({{1, 1}, {2, qint64(GetCurrentProcessId())}, {3, Id}, {4, int(Action)}, {5, Body}, {6, Signature}});
    DWORD Count{};
    if (!WriteFile(Pipe.value_, Bytes.constData(), DWORD(Bytes.size()), &Count, nullptr) || Count != Bytes.size())
        return {};
    Bytes.resize(MaxBody);
    if (!ReadFile(Pipe.value_, Bytes.data(), MaxBody, &Count, nullptr) || !Count) return {};
    Bytes.resize(Count);
    WriteFile(Pipe.value_, "!", 1, &Count, nullptr);
    auto Reply = Decode(Bytes);
    if (!Reply || Reply->value(3).toByteArray().size() != 16) return {};
    return {int(Reply->value(1).toInteger(-1)), Reply->value(2).toByteArray()};
}

bool finish(Response Accepted, bool Cancel = false, bool Measure = false)
{
    if (Accepted.code_ || Accepted.body_.size() != 16) return false;
    QDeadlineTimer End(55000);
    bool Seen = false;
    do {
        auto Reply = send(Cancel ? Verb::Cancel : Verb::Poll, Accepted.body_);
        auto M = Decode(Reply.body_);
        if (Reply.code_ || !M) return false;
        auto Result = M->value(1).toInteger();
        Seen |= M->value(3).toInteger() > 0;
        if (Result) return Cancel ? Result == -2 : Result == 1 && (!Measure || Seen)
            && M->value(4).toArray() == QCborArray{1};
        Sleep(40);
    } while (!End.hasExpired());
    return false;
}

bool step(const QString& Stage)
{
    const auto Sid = hc::ipc::Identity(GetCurrentProcess()).split(':').first();
    const auto Scope = root() + "/scope";
    SigningKey Key;
    if (Stage == "standard") {
        HANDLE Raw = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Raw)) return false;
        Handle Token(Raw);
        TOKEN_ELEVATION_TYPE Kind{};
        DWORD Size{};
        if (!GetTokenInformation(Token.value_, TokenElevationType, &Kind, sizeof Kind, &Size)
            || Kind != TokenElevationTypeDefault || IsElevated()) return false;
        auto R = send(Verb::Issue);
        return R.code_ == int(Audit::Caller) || R.code_ == int(Audit::Session);
    }
    if (Stage == "prepare") {
        const auto Id = QUuid::createUuid().toString();
        if (IsElevated() || QFile::exists(root() + "/key.id") || !QDir().mkdir(Scope)
            || !save("key.id", Id.toLatin1()) || !Key.Open(Id, true)) return false;
        Policy P{{Peer, QByteArray(16, 'B'), QByteArray(16, 'I'), Sid, {}, Key.Public(), 1},
            root(), Scope, RootId(Scope), 511};
        return save("enroll", P.EncodePolicy()) && inventory("1.0.0.1");
    }
    if (Stage == "install") return !Maintenance({Image, "--admin-enroll", root() + "/enroll", PolicyDigest(read("enroll"))});
    if (Stage == "remove") return !Maintenance({Image, "--admin-remove"});
    if (IsElevated()) return false;
    const auto KeyId = QString::fromLatin1(read("key.id"));
    if (Stage == "cleanup") {
        if (KeyId.isEmpty()) return true;
        return !QUuid(KeyId).isNull() && Key.Open(KeyId, false) && Key.Remove() && QFile::remove(root() + "/key.id");
    }
    if (Stage == "update" || Stage == "rollback") {
        const bool Fail = Stage == "rollback";
        if (!inventory(Fail ? "1.0.0.3" : "1.0.0.2") || (Fail && !save("fail-start.fixture", "1"))) return false;
        return send(Verb::Update).code_ == 0;
    }
    if (Stage == "revoke") return send(Verb::Revoke).code_ == 0
        && send(Verb::Issue).code_ == int(Audit::Registration);
    if (!Key.Open(KeyId, false)) return false;
    if (Stage == "approve") {
        Job J{QUuid::createUuid().toRfc4122(), QUuid::createUuid().toRfc4122(), 4, {{{}, {"approved"}}}};
        auto Reply = send(Verb::Issue, J.EncodeJob());
        auto Value = Challenge::Parse(Reply.body_);
        if (Reply.code_ || !Value || Value->context_.sid_ != Sid || Value->context_.a_ != Peer
            || Value->context_.key_ != Key.Public() || Value->job_.items_.size() != 1) return false;
        J.items_[0].targetId_ = RootId(Scope);
        J.items_[0].targetRevision_ = Value->job_.items_[0].targetRevision_;
        auto Approval = Key.Sign(*Value, J, Value->context_);
        if (!Approval.Verify(Key.Public())) return false;
        return save("approval.dpapi", seal(Encode({{1, Approval.body_}, {2, Approval.signature_}}), true));
    }
    auto Run = [&](int Action, Item Entry, bool Cancel = false, bool Measure = false) {
        Job J{QUuid::createUuid().toRfc4122(), QUuid::createUuid().toRfc4122(), Action, {Entry}};
        auto V = Challenge::Parse(send(Verb::Issue, J.EncodeJob()).body_);
        if (!V || V->job_.items_.size() != 1 || V->context_.sid_ != Sid || V->context_.a_ != Peer) return false;
        const auto& Checked = V->job_.items_.front();
        auto& I = J.items_.front();
        I.sourceId_ = Checked.sourceId_;
        I.targetId_ = Checked.targetId_;
        I.sourceRevision_ = Checked.sourceRevision_;
        I.targetRevision_ = Checked.targetRevision_;
        auto Approval = Key.Sign(*V, J, V->context_);
        return finish(send(Verb::Execute, Approval.body_, Approval.signature_), Cancel, Measure);
    };
    Item Copy{{"input"}, {"approved", "copy"}};
    if (Stage == "copy") return save("scope/input", QByteArray(4 << 20, 'x')) && Run(0, Copy)
        && QFileInfo(Scope + "/approved/copy").size() == (4 << 20);
    if (Stage == "long") {
        Copy.target_ = {"approved", "long-copy"};
        const auto Start = GetTickCount64();
        return Run(0, Copy) && GetTickCount64() - Start > 30000 && QFileInfo(Scope + "/approved/long-copy").size() == (4 << 20);
    }
    if (Stage == "progress") {
        Copy.options_ = Replace;
        return Run(0, Copy, false, true);
    }
    if (Stage == "cancel") {
        Copy.target_ = {"cancelled"};
        return Run(0, Copy, true) && !QFile::exists(Scope + "/cancelled");
    }
    if (Stage == "move") {
        Copy.target_ = {"approved", "moved"};
        Copy.options_ = Move;
        return Run(0, Copy) && !QFile::exists(Scope + "/input");
    }
    if (Stage == "permission") {
        Item I{{"approved", "moved"}};
        I.acl_ = "grant-read:" + Sid;
        if (!Run(6, I)) return false;
        I.acl_ = "restore:" + Sid;
        return Run(7, I);
    }
    if (Stage == "recursive") {
        Item I{{"approved"}};
        I.options_ = Tree;
        return Run(1, I) && !QFile::exists(Scope + "/approved");
    }
    auto Saved = Decode(seal(read("approval.dpapi"), false));
    if (!Saved) return false;
    auto Body = Saved->value(1).toByteArray(), Sig = Saved->value(2).toByteArray();
    if (Stage == "execute")
        return finish(send(Verb::Execute, Body, Sig)) && QFileInfo(Scope + "/approved").isDir();
    if (Stage == "reject") {
        if (send(Verb::Execute, Body, Sig).code_ != int(Audit::Approval)
            || send(Verb::Execute, Body, Sig, QByteArray(16, 'X')).code_ != int(Audit::Registration)) return false;
        Job J{QUuid::createUuid().toRfc4122(), QUuid::createUuid().toRfc4122(), 4, {{{}, {"denied"}}}};
        auto Value = Challenge::Parse(send(Verb::Issue, J.EncodeJob()).body_);
        if (!Value) return false;
        auto Approval = Key.Sign(*Value, Value->job_, Value->context_);
        Approval.signature_[0] ^= 1;
        if (send(Verb::Execute, Approval.body_, Approval.signature_).code_ != int(Audit::Approval)) return false;
        Value->job_.items_[0].target_ = {"changed"};
        auto Changed = Key.Sign(*Value, Value->job_, Value->context_);
        return send(Verb::Execute, Changed.body_, Changed.signature_).code_ == int(Audit::Approval)
            && !QFile::exists(Scope + "/denied") && !QFile::exists(Scope + "/changed");
    }
    return false;
}
}

int main(int Argc, char** Argv)
{
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR)
        || !SetDllDirectoryW(L"")) return 2;
    QCoreApplication App(Argc, Argv);
    QCoreApplication::setLibraryPaths({});
    const auto Args = App.arguments();
    if (Args.size() < 2) return 2;
    if (Args.size() == 3 && Args[1] == "--approved-job") return ApprovedJob(Args[2]);
    if (Args[1] == "--admin-service") return Dispatch();
    if (Args[1] == "--admin-switch") return Maintenance(Args);
    if (!QFile::exists(root() + "/isolated-vm.fixture")) return 2;
    const bool Ok = step(Args[1]);
    const auto Json = QJsonDocument(QJsonObject{{"stage", Args[1]}, {"ok", Ok}}).toJson(QJsonDocument::Compact);
    if (Args.size() == 3 && Args[2] == "--result") save("result.json", Json);
    puts(Json.constData());
    return Ok ? 0 : 1;
}
