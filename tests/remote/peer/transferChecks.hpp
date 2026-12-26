#pragma once

/// 모듈
#include "../loopback.hpp"
#include "../harness.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/fileOperation.hpp"
#include "commonLibs/remote/ipc/pipe.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <winioctl.h>
#include <io.h>

namespace hc::remote::test
{
// Stop the real listener after at least one acknowledged chunk. The same
// registered key and policy are used by a fresh process on the same port.
struct TransferProbe
{
    QSemaphore interrupted_, reply_;
    std::atomic<int> hold_{0};
    std::atomic<bool> armed_{false}, restarted_{false};
    std::atomic<qint64> offset_{-1}, requests_{0}, resumes_{0};
    bool write_ = false;

    void Attach(peer::Options& O)
    {
        O.execute_ = [this, Execute = O.execute_](const peer::Principal& Who, const QString& Channel, const Frame& F,
            std::stop_token Stop, const peer::Options::Publish& Emit) {
            bool Hold = hold_ == 2 && F.kind_ == Kind::End;
            if (F.kind_ == Kind::Request) {
                ++requests_;
                auto R = Request::Parse(F.Fields());
                if (hold_ == 3 && R && R->op_ == "fs.write" && R->args_.value(3) == 3) Hold = true;
                if (R && R->op_ == "fs.write" && R->args_.value(3) == 7) ++resumes_;
                if (R && (write_ ? R->op_ == "fs.write" && R->args_.value(3) == 2
                                  : R->op_ == "fs.read" && R->args_.value(4).toInteger() > 0)) {
                    auto Offset = R->args_.value(write_ ? 5 : 3).toInteger();
                    if (Offset >= 4 * 1024 * 1024 && armed_.exchange(false)) {
                        interrupted_.release();
                        for (int I = 0; I < 800 && !Stop.stop_requested(); ++I) Sleep(10);
                    } else if (restarted_) {
                        qint64 Missing = -1;
                        offset_.compare_exchange_strong(Missing, Offset);
                    }
                }
            }
            auto Answer = Execute(Who, Channel, F, Stop, Emit);
            if (Hold && Answer.kind_ == Kind::Response) {
                interrupted_.release();
                reply_.tryAcquire(1, 12000);
            }
            return Answer;
        };
    }
};

inline QByteArray digest(QString File)
{
    QFile F(File);
    crypto::Sha256 Hash;
    return F.open(QIODevice::ReadOnly) && Hash.AddData(&F) ? Hash.Result() : QByteArray();
}

inline int transferChecks(QString Mode, const Location& Root, const QString& Dir, Endpoint Peer,
    TransferProbe& Probe, operations::JobScheduler& Scheduler, const std::function<bool()>& Restart,
    std::optional<Endpoint> Other, const QString& Volume)
{
    using namespace storage;
    using namespace operations;
    using namespace std::chrono_literals;
    QTemporaryDir Local;
    CHECK(Local.isValid());
    QTemporaryDir Config;
    Server Sftp;
    std::unique_ptr<Harness> H;
    auto Close = qScopeGuard([&] { if (H) H->Shutdown(); });
    Endpoint S;
    Location SftpRoot;
    if (Mode == "relay" || Mode == "small") {
        CHECK(Config.isValid() && Sftp.Start("sftp"));
        auto Item = profiles::NewItem("loop", "127.0.0.1", "test");
        Item["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
        Item["port"] = Sftp.port_;
        CHECK(Write(Config.path(), {Item}));
        H = std::make_unique<Harness>(Config.path());
        S.id_ = Item["id"].toString();
        S.client_ = std::shared_ptr<Client>(&H->client_, [](Client*) {});
        S.answer_ = [&](auto Id, const auto& Fields) { return H->AnswerPrompt(Id, Fields); };
        SftpRoot = *Parse("sftp://" + S.id_ + "/");
    }
    Bindings Bind;
    Bind.endpoint_ = [&](QString Id) { return Id == Peer.id_ ? Peer : Id == S.id_ ? S : Other.value_or(Endpoint{}); };
    auto Route = [&](Location At) { return ResolveStorage(At, hc::remote::Intent::Write, {}, Bind).Value(); };
    auto Native = [](QString Path) {
        return Location{Path.startsWith("//") ? LocatorKind::Smb : LocatorKind::Local, QDir::toNativeSeparators(Path).toStdString()};
    };
    const auto Here = Native(Local.path());
    if (Mode == "sparse") {
        QFile Sparse(Dir + "/sparse.hc-part");
        CHECK(Sparse.open(QIODevice::ReadWrite));
        DWORD Bytes{};
        CHECK(DeviceIoControl(reinterpret_cast<HANDLE>(_get_osfhandle(Sparse.handle())), FSCTL_SET_SPARSE,
            nullptr, 0, nullptr, 0, &Bytes, nullptr));
        constexpr qint64 Offset = (5LL << 30) + 41;
        CHECK(Sparse.seek(Offset) && Sparse.write("tail") == 4);
        Sparse.close();
        auto Reader = MakeReader(Peer);
        auto Entry = Reader->Resolve(*Child(Root, "sparse.hc-part"), {}).get();
        CHECK(Entry.HasValue() && Entry.Value().size_ == Offset + 4);
        auto Stream = Reader->OpenRead(Entry.Value().id_, {}).get();
        CHECK(Stream.HasValue() && Stream.Value()->Seek(Offset, {}).get().HasValue());
        auto Chunk = Stream.Value()->Read(4, {}).get();
        CHECK(Chunk.HasValue() && Chunk.Value().bytes_.size() == 4 && !memcmp(Chunk.Value().bytes_.data(), "tail", 4));
        Stream.Value().reset();
        const auto Name = Uri(*Child(Root, "sparse.hc-part"));
        auto Status = Peer.Call("fs.stat", {{1, Name}}, {});
        CHECK(Status.HasValue());
        auto Open = Peer.Call("fs.write", {{1, Name}, {3, 7}, {5, Status.Value().fields_.value(2).toMap().value(11)}}, {}, true);
        CHECK(Open.HasValue());
        auto Fields = Open.Value().fields_;
        CHECK(Peer.Call("fs.write", {{1, Name}, {2, Fields.value(1)}, {3, 2}, {4, Fields.value(2)},
            {5, Offset}, {6, 4}}, {}, true, "test").HasValue());
        CHECK(Peer.Call("fs.write", {{1, Name}, {2, Fields.value(1)}, {3, 3}, {4, Fields.value(2)}}, {}, true).HasValue());
        CHECK(Sparse.open(QIODevice::ReadOnly) && Sparse.seek(Offset) && Sparse.readAll() == "test");
        qInfo() << "sparse read/write offset" << Offset;
        return 0;
    }
    const bool ChangeLocal = Mode == "break-up" && QCoreApplication::arguments().contains("change-local");
    auto Copy = [&](std::vector<Location> Input, Location To, std::string Name, bool Verify = true) -> int {
        FileOperationRequest R;
        R.operation_ = FileOperation::Copy;
        R.destination_ = To;
        R.destinationWriter_ = Route(To).writer_;
        R.destinationName_ = Name;
        R.copyOptions_.verify_ = Verify;
        R.conflict_ = ConflictPolicy::Replace;
        for (const auto& At : Input) {
            auto From = Route(At);
            auto Item = From.reader_->Resolve(At, {}).get();
            CHECK(Item.HasValue());
            R.sources_.push_back({std::move(Item.Value()), From.reader_, From.writer_});
        }
        auto Submitted = SubmitFileOperation(Scheduler, std::move(R));
        if (!Submitted.HasValue()) qWarning() << "submit" << Submitted.Failure().code_.c_str();
        CHECK(Submitted.HasValue());
        auto& Handle = Submitted.Value();
        if (Mode.startsWith("break") || Mode.startsWith("cancel") || Mode == "source" || Mode.startsWith("corrupt")) {
            CHECK(Probe.interrupted_.tryAcquire(1, 12000));
            if (Mode.startsWith("cancel")) CHECK(Scheduler.Cancel(Handle.id_).HasValue());
            if (Mode == "break-down") {
                const auto Stages = QDir(Local.path()).entryInfoList(QDir::Files | QDir::Hidden | QDir::System);
                CHECK(Stages.size() == 1);
                hc::remote::Handle Attempt(CreateFileW(Stages.first().absoluteFilePath().toStdWString().c_str(), GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
                CHECK(!Attempt && GetLastError() == ERROR_SHARING_VIOLATION);
                qInfo() << "local stage protected against corruption";
            }
            std::atomic_bool Changed = false;
            std::jthread Mutator;
            if (ChangeLocal) Mutator = std::jthread([&](std::stop_token Stop) {
                QFile Source(Local.filePath("data.bin"));
                while (!Stop.stop_requested() && Handle.completion_.wait_for(0s) != std::future_status::ready) {
                    if (Source.open(QIODevice::ReadWrite)) {
                        Changed = Source.resize(Source.size() - 1);
                        Source.close();
                        return;
                    }
                    Sleep(1);
                }
            });
            if (Probe.hold_) Probe.reply_.release();
            else CHECK(Restart());
            if (ChangeLocal) {
                for (int I = 0; I < 1000 && !Changed; ++I) Sleep(2);
                CHECK(Changed);
            }
        }
        CHECK(Handle.completion_.wait_for(Mode == "compare" ? 900s : Mode == "small" ? 120s : 30s) == std::future_status::ready);
        auto Final = Handle.completion_.get().snapshot_;
        for (auto& E : Handle.completion_.get().cleanupErrors_) qWarning() << "cleanup" << E.code_.c_str();
        qInfo() << Mode << "state" << int(Final.state_) << "error" << (Final.error_ ? Final.error_->code_.c_str() : "")
                << "resumes" << Probe.resumes_.load() << "offset" << Probe.offset_.load();
        if (Mode == "source" || ChangeLocal) CHECK(Final.state_ == JobState::Failed);
        else if (Mode.startsWith("cancel")) CHECK(Final.state_ == JobState::Cancelled);
        else CHECK(Final.state_ == JobState::Completed);
        return 0;
    };
    if (Mode == "small") {
        std::vector<Location> Inputs;
        for (int I = 0; I < 2000; ++I) {
            QFile F(Local.filePath(QString::number(I) + ".dat"));
            CHECK(F.open(QIODevice::NewOnly | QIODevice::WriteOnly) && F.write(QByteArray(4096, char(I))) == 4096);
            Inputs.push_back(Native(F.fileName()));
        }
        CHECK(QDir().mkdir(Local.filePath("out")));
        for (auto At : {Native(Local.filePath("out")), Root, SftpRoot}) {
            QElapsedTimer Clock;
            Probe.requests_ = 0;
            Clock.start();
            CHECK(!Copy(Inputs, At, {}, false));
            qInfo() << "2000 files" << (At == Root ? "peer" : At == SftpRoot ? "sftp" : "local")
                    << Clock.elapsed() << "ms requests per file" << Probe.requests_.load()/2000.0;
            if (At == Root) CHECK(Probe.requests_ <= 5 * 2000 + 2);
        }
        return 0;
    }
    auto Remote = *Child(Root, "data.bin");
    auto LocalPath = Local.filePath("data.bin");
    auto OnB = Dir + "/data.bin";
    auto Upload = Mode.endsWith("up") || Mode.startsWith("corrupt") || Mode == "relay" || Mode == "compare" || Mode == "speed";
    QFile F(Upload ? LocalPath : OnB);
    CHECK(F.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    auto Size = Mode == "compare" ? 1024 : Mode == "speed" ? 256 : 12;
    QByteArray Block(1 << 20, Qt::Uninitialized);
    QRandomGenerator::global()->fillRange(reinterpret_cast<quint32*>(Block.data()), Block.size() / 4);
    for (int I = 0; I < Size; ++I) {
        Block[0] = char(I);
        CHECK(F.write(Block) == Block.size());
    }
    F.close();
    if (Mode == "speed") {
        QElapsedTimer Time;
        Time.start();
        CHECK(!Copy({Native(LocalPath)}, Root, "data.bin"));
        auto Up = Time.restart();
        auto Requests = Probe.requests_.exchange(0);
        CHECK(!Copy({Remote}, Here, "read.bin"));
        auto Down = Time.restart();
        auto Digest = digest(LocalPath);
        auto Hash = Time.restart();
        CHECK(Digest.size() == 32 && Digest == digest(Local.filePath("read.bin")));
        qInfo() << Size << "MiB up/down ms" << Up << Down << "requests" << Requests << Probe.requests_.load()
                << "local SHA-256 ms" << Hash;
        return 0;
    }
    if (Mode == "compare") {
        CHECK(!Volume.isEmpty() && QDir(Volume).isAbsolute() && QDir(Volume).exists());
        QDir Share(QDir(Volume).filePath("hc-compare-" + QUuid::createUuid().toString(QUuid::WithoutBraces)));
        CHECK(QDir().mkdir(Share.path()));
        auto Cleanup = qScopeGuard([&] { QDir().rmdir(Share.path()); });
        QMap<QString, QList<qint64>> Timings;
        for (int I = 0; I < 3; ++I) for (auto Target : {Root, Native(Share.path())}) {
            auto Name = QString("sample-%1.bin").arg(I);
            auto Path = (Target == Root ? Dir : Share.path()) + "/" + Name;
            auto Received = QString("read-%1-%2.bin").arg(I).arg(Target == Root);
            QElapsedTimer Time;
            Time.start();
            CHECK(!Copy({Native(LocalPath)}, Target, Name.toStdString()));
            auto Up = Time.restart();
            CHECK(!Copy({Target == Root ? *Child(Root, Name.toUtf8()) : Native(Path)}, Here, Received.toStdString()));
            auto Down = Time.elapsed();
            CHECK(digest(LocalPath) == digest(Local.filePath(Received)));
            auto Type = Target == Root ? QStringLiteral("hc") : QStringLiteral("SMB");
            CHECK(Up > 0 && Down > 0);
            Timings[Type + " upload"] << Up;
            Timings[Type + " download"] << Down;
            qInfo() << Type << "MiB" << Size << "upload ms" << Up << "download ms" << Down;
            if (Target != Root) CHECK(QFile::remove(Path));
            CHECK(QFile::remove(Local.filePath(Received)));
        }
        for (auto I = Timings.begin(); I != Timings.end(); ++I) {
            auto& Times = I.value();
            std::sort(Times.begin(), Times.end());
            qInfo() << I.key() << "bytes" << (qint64(Size) << 20) << "min/median/max ms" << Times
                    << "MiB/s" << Size * 1000.0 / Times.last() << Size * 1000.0 / Times[1] << Size * 1000.0 / Times.first();
        }
        return 0;
    }
    if (Mode == "cancel-up") {
        // Hold the acknowledgement after the receiver wrote the block or closed the file.
        for (int Action : {2, 3}) {
            Probe.hold_ = Action;
            CHECK(!Copy({Native(LocalPath)}, Root, "data.bin", false));
            CHECK(!QFileInfo::exists(OnB));
            CHECK(QDir(Dir).entryList({"*.hc-part"}, QDir::Files | QDir::Hidden).isEmpty());
        }
        Probe.hold_ = 0;
    }
    Probe.armed_ = Mode != "relay";
    CHECK(!Copy({Upload ? Native(LocalPath) : Remote}, Upload ? Root : Here, "data.bin"));
    if (Mode.startsWith("cancel") || Mode == "source" || ChangeLocal) {
        CHECK(!QFileInfo::exists(Upload ? OnB : LocalPath));
        return 0;
    }
    CHECK(digest(OnB).size() == 32 && digest(OnB) == digest(LocalPath));
    if (Mode.startsWith("break")) CHECK(Probe.offset_ > 0 && (!Upload || Probe.resumes_ > 0));
    if (Mode.startsWith("corrupt")) CHECK(Probe.offset_ == 0);
    if (Mode == "relay") {
        CHECK(Other);
        auto Second = *Parse("hc://" + Other->id_ + "/" + Dir);
        CHECK(!Copy({Remote}, Second, "second.bin"));
        CHECK(digest(Dir + "/second.bin") == digest(LocalPath));
        CHECK(!Copy({Remote}, SftpRoot, "bridge.bin"));
        CHECK(!Copy({*Child(SftpRoot, "bridge.bin")}, Root, "return.bin"));
        CHECK(digest(Dir + "/return.bin") == digest(LocalPath));
    }
    return 0;
}
}
