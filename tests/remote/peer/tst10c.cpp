#include "stdafx.h"
#include "../test.hpp"

/// 모듈
#include "UniqueLibs/remote/peer/jobs/jobs.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

using namespace hc::remote;
using namespace hc::remote::peer;
using namespace hc::operations;

int main(int Argc, char** Argv)
{
    QCoreApplication App(Argc, Argv);
    QTemporaryDir T;
    CHECK(T.isValid());
    auto Dir = T.filePath("shared");
    CHECK(QDir().mkdir(Dir) && QDir().mkdir(Dir + "/out"));
    QFile F(Dir + "/input");
    CHECK(F.open(QIODevice::WriteOnly) && F.write("contents") == 8);
    F.close();
    pair::Registry Registry(T.filePath("registry"));
    Principal A{QByteArray(16, 'A'), "key", QByteArray(32, 'Y'), 7};
    pair::Pending P{{A.peer_, "Client", "host", A.key_, "notify", "admin"}, {7, {Dir}, true, false}, QByteArray(32, 'X'), 60000};
    CHECK(Registry.Stage(P, 0) && Registry.Authenticate(A.peer_, A.key_, A.session_, true, 1));
    auto Auth = std::make_shared<policy::Authority>(Registry);
    CHECK(Auth->Install({A.peer_, A.key_, 7, {*policy::Root::Capture(Dir)}, true, true}));
    JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
    Jobs Service(Scheduler, Registry, T.filePath("history"), [Auth](const Principal&) { return Auth; });
    auto Uuid = [] { return QUuid::createUuid().toString(QUuid::WithoutBraces); };
    auto Id = Uuid();
    QCborMap Spec{{1, 1}, {2, Id}, {3, "copy"}, {4, QCborArray{Path{0, {"input"}}.Fields()}}, {5, Path{0, {"out"}}.Fields()}};
    auto Submit = [&] { return Service.Call(A, Request{"job.submit", {}, 7, 30000, {{1, Encode(Spec)}}, Id}); };
    CHECK(policy::FileError(ERROR_DISK_FULL).code_ == "file.full");
    CHECK(policy::FileError(ERROR_ACCESS_DENIED).code_ == "admin.required");
    CHECK(policy::FileError(ERROR_WRITE_PROTECT).code_ == "file.readonly");
    CHECK(policy::FileError(ERROR_SHARING_VIOLATION).code_ == "file.locked");
    CHECK(policy::FileError(ERROR_FILE_EXISTS).code_ == "file.exists");
    CHECK(policy::FileError(0).code_ == "peer.scope");
    auto First = Submit();
    CHECK(First && Submit() && Scheduler.Handles().size() == 1);
    auto Job = First->value(1).toString();
    auto Snapshot = Scheduler.Snapshot(Job.toStdString());
    CHECK(Snapshot.HasValue() && Snapshot.Value().metadata_.requestedBy_ == "Client"
        && Snapshot.Value().metadata_.label_.find("input") != std::string::npos);
    auto Follow = [&](const Principal& Who, QString What = "get") {
        return Service.Call(Who, Request{"job.follow", {}, 7, 30000, {{1, Job}, {2, What}}});
    };
    auto Other = A;
    Other.peer_[0] = 'B';
    CHECK(!Follow(Other));
    Spec.insert(3, "move");
    CHECK(!Submit());
    CHECK(Scheduler.Handles().front().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    CHECK(Follow(A)->value(3).toInteger() == int(JobState::Completed));
    QFile Copy(Dir + "/out/input");
    CHECK(Copy.open(QIODevice::ReadOnly) && Copy.readAll() == "contents");
    Copy.close();
    {
        Jobs Reopened(Scheduler, Registry, T.filePath("history"), [Auth](const Principal&) { return Auth; });
        auto Saved = Reopened.Call(A, Request{"job.follow", {}, 7, 30000, {{1, Job}, {2, "get"}}});
        CHECK(Saved && Saved->value(3).toInteger() == int(JobState::Completed));
        Reopened.Reconcile({Scheduler.Handles().front().completion_.get()});
        CHECK(Reopened.Call(A, Request{"job.follow", {}, 7, 30000, {{1, Job}, {2, "ack"}, {3, Saved->value(2)}}}));
    }
    if (App.arguments().contains("unit")) return 0;
    auto Run = [&](QString Op, QStringList Source, QStringList Destination = {}) -> std::optional<QCborMap> {
        Id = Uuid();
        QCborMap Body{{1, 1}, {2, Id}, {3, Op}};
        if (!Source.isEmpty()) Body.insert(4, QCborArray{Path{0, Source}.Fields()});
        if (!Destination.isEmpty()) Body.insert(5, Path{0, Destination}.Fields());
        auto Result = Service.Call(A, Request{"job.submit", {}, 7, 30000, {{1, Encode(Body)}}, Id});
        if (!Result) return {};
        Job = Result->value(1).toString();
        for (int I = 0; I < 250; ++I) {
            Result = Follow(A);
            if (!Result || Result->value(3).toInteger() >= int(JobState::Completed)) break;
            Sleep(20);
        }
        if (!Result || Result->value(3).toInteger() != int(JobState::Completed)) return {};
        return Result;
    };
    auto Hash = Run("hash", {"input"});
    CHECK(Hash && Hash->value(16).toArray().first().toArray().at(1).toByteArray()
        == QCryptographicHash::hash("contents", QCryptographicHash::Sha256).toHex());
    auto Size = Run("size", {"out"});
    CHECK(Size && Size->value(5).toInteger() == 8);
    CHECK(Run("mkdir", {}, {"moved"}));
    CHECK(Run("rename", {"out", "input"}, {"out", "other"}));
    CHECK(Run("move", {"out", "other"}, {"moved"}));
    CHECK(Run("delete", {"moved", "other"}));
    CHECK(!QFileInfo::exists(Dir + "/moved/other"));
    CHECK(F.copy(Dir + "/out/input"));
    {
        auto Name = (Dir + "/pending").toStdWString();
        Handle File(CreateFileW(Name.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        FILE_DISPOSITION_INFO Delete{TRUE};
        CHECK(File && SetFileInformationByHandle(File.value_, FileDispositionInfo, &Delete, sizeof Delete));
        DWORD Code{};
        CHECK(!Auth->Resolve(A, Path{0, {"pending"}}, policy::Intent::Inspect, &Code));
        CHECK(policy::FileError(Code).code_ == "file.missing");
    }
    QString ReadOnly = Dir + "/readonly";
    CHECK(F.copy(ReadOnly) && SetFileAttributesW(ReadOnly.toStdWString().c_str(), FILE_ATTRIBUTE_READONLY));
    auto Removal = Uuid();
    auto DeleteBody = Encode({{1, 1}, {2, Removal}, {3, "delete"}, {4, QCborArray{Path{0, {"readonly"}}.Fields()}}});
    auto DeleteJob = Service.Call(A, Request{"job.submit", {}, 7, 30000, {{1, DeleteBody}}, Removal});
    CHECK(DeleteJob);
    Job = DeleteJob->value(1).toString();
    QCborMap ReadOnlyPrompt;
    for (int I = 0; I < 200 && ReadOnlyPrompt.isEmpty(); ++I) {
        Sleep(20);
        auto State = Follow(A);
        CHECK(State);
        ReadOnlyPrompt = State->value(10).toMap();
    }
    CHECK(ReadOnlyPrompt.value(2).toInteger(-1) == int(InteractionKind::ReadOnlyRemoval) && !ReadOnlyPrompt.contains(7));
    CHECK(Follow(A, "cancel"));
    CHECK(SetFileAttributesW(ReadOnly.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL));
    Spec.insert(3, "copy");
    Spec.insert(2, Id = Uuid());
    First = Submit();
    CHECK(First);
    Job = First->value(1).toString();
    auto Reconnected = A;
    Reconnected.session_ = QByteArray(32, 'r');
    QCborMap Question;
    for (int I = 0; I < 200 && Question.isEmpty(); ++I) {
        Sleep(20);
        auto Status = Follow(Reconnected);
        CHECK(Status);
        Question = Status->value(10).toMap();
    }
    CHECK(!Question.isEmpty());
    auto Prompt = Question.value(1).toString();
    Request Reply{"job.follow", {}, 7, 30000, {{1, Job}, {2, "reply"}, {3, Prompt}, {4, int(InteractionChoice::Skip)}}};
    CHECK(Service.Call(Reconnected, Reply));
    CHECK(!Scheduler.Reply(Job.toStdString(), {Prompt.toStdString(), InteractionChoice::Skip}).HasValue());
    CHECK(!Service.Call(A, Reply));
    Spec.insert(2, Id = Uuid());
    First = Submit();
    CHECK(First);
    Job = First->value(1).toString();
    CHECK(Follow(A, "cancel"));
    CHECK(Registry.Revoke(A.peer_) && !Follow(A));
    return 0;
}
