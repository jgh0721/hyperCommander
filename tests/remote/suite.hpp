#pragma once
#include "harness.hpp"
#include "transfer.hpp"

/// 고유 라이브러리
#include "UniqueLibs/remote/storageRoute.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/fileOperation.hpp"
#include "commonLibs/Qt/sha256.hpp"
#include "pluginHost/remote/quote.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QFile>
#include <QDir>
#include <future>
#include <thread>

namespace hc::remote::test
{
    using namespace storage;
    using namespace operations;
    using namespace std::chrono_literals;
    struct Skip
    {
        const char *why_;
    };
    inline void require(bool Ok, const char *Why)
    {
        if (!Ok)
            throw std::runtime_error(Why);
    }
    template <class T> T value(storage::Result<T> R)
    {
        if (!R.HasValue())
            throw std::runtime_error(R.Failure().code_);
        return std::move(R.Value());
    }
    struct Suite
    {
        Harness &probe_;
        Endpoint host_, other_;
        QString folder_;
        bool live_;
        LONG *packets_ = nullptr;
        Location root_;
        std::shared_ptr<IWritableStorage> writer_ = MakeWriter(host_);
        std::shared_ptr<IStorageProvider> reader_ = MakeReader(host_);
        JobScheduler scheduler_{std::make_shared<hc::commands::EventHub>(), 4};
        QTemporaryDir local_;
        OperationContext context_;
        bool failed_ = false, posix_ = false;
        QByteArray info_;
        using Clock = std::chrono::steady_clock;
        // Slow servers need longer than the default minute.
        const std::chrono::seconds budget_{qBound(52, qEnvironmentVariableIntValue("HC_SUITE_SECONDS"), 900)};
        Clock::time_point end_ = Clock::now() + budget_;

        template <class F> void run(const char *Name, F Test, bool Cleanup = false)
        {
            QElapsedTimer Time;
            Time.start();
            info_.clear();
            QByteArray Status = "OK";
            try
            {
                if (!Cleanup && Clock::now() >= end_)
                    throw std::runtime_error("time budget");
                Test();
            }
            catch (Skip S)
            {
                Status = "SKIP(" + QByteArray(S.why_) + ")";
            }
            catch (const std::exception &E)
            {
                Status = "FAIL(" + QByteArray(E.what()) + ")";
                failed_ = true;
            }
            printf("%s %s %.3fs %s\n", Name, Status.constData(), Time.nsecsElapsed() / 1e9, info_.constData());
            fflush(stdout);
        }
        Location path(QByteArray Name) const
        {
            return Child(root_, Name).value();
        }
        EntrySnapshot stat(Location At) const
        {
            return value(host_.Stat(At, context_));
        }
        auto list(Location At) const
        {
            auto Cursor = value(reader_->Enumerate(At, context_).get());
            std::vector<EntrySnapshot> Entries;
            for (;;)
            {
                auto Page = value(Cursor->Next(256, context_).get());
                for (auto &E : Page.entries_)
                    Entries.push_back(std::move(E));
                if (Page.end_)
                    return Entries;
            }
        }
        EntrySnapshot listed(Location At)
        {
            for (auto &E : list(root_))
                if (E.locator_ == At)
                    return E;
            throw std::runtime_error("missing in listing");
        }
        static DestinationExpectation expected(const EntrySnapshot &E)
        {
            return {true, E.id_.revision_};
        }
        WriteReceipt write(Location At, QByteArrayView Data, DestinationExpectation Expected = {}, qint64 Time = -1,
                           bool Other = false)
        {
            auto W = value((Other ? MakeWriter(other_) : writer_)->BeginWrite(At, Expected, context_));
            auto Abort = qScopeGuard([&] { W->Abort(); });
            value(W->Append(std::as_bytes(std::span(Data.data(), size_t(Data.size()))), context_));
            if (Time >= 0)
                value(W->SetMetadata({Time}, context_));
            return value(W->Commit(context_));
        }
        void read(ResourceId Id, QByteArrayView Data) const
        {
            auto In = value(reader_->OpenRead(Id, context_).get());
            auto Chunk = value(In->Read(BlockSize, context_).get());
            require(Chunk.eof_ &&
                        QByteArrayView(reinterpret_cast<const char *>(Chunk.bytes_.data()), Chunk.bytes_.size()) == Data,
                    "bytes");
        }
        void removeTree(Location At)
        {
            auto E = stat(At);
            if (E.directory_ && !(E.attributes_ & 0x400))
            {
                for (const auto &Item : list(At))
                {
                    require(Parent(Item.locator_) == At, "outside test folder");
                    if (Item.directory_ && !(Item.attributes_ & 0x400))
                        removeTree(Item.locator_);
                    else
                        value(writer_->Remove(Item, context_));
                }
                E = stat(At);
            }
            value(writer_->Remove(E, context_));
        }
        int mode(Location At)
        {
            return std::stoi(stat(At).hints_.at("posix.mode")) & 0777;
        }
        Location local(QString Name)
        {
            return {LocatorKind::Local, QDir::toNativeSeparators(QDir::cleanPath(local_.filePath(Name))).toStdString()};
        }
        auto request(Location From, Location To, std::string Name)
        {
            Bindings Bind;
            Bind.endpoint_ = [&](QString) { return host_; };
            auto A = value(ResolveStorage(From, Intent::Write, context_, Bind));
            auto B = value(ResolveStorage(To, Intent::Write, context_, Bind));
            FileOperationRequest R;
            R.sources_ = {{value(A.reader_->Resolve(From, context_).get()), A.reader_, A.writer_}};
            R.destination_ = To;
            R.destinationWriter_ = B.writer_;
            R.destinationName_ = Name;
            R.confirmDelete_ = false;
            return R;
        }
        auto job(FileOperationRequest R)
        {
            auto Ticket = value(SubmitFileOperation(scheduler_, std::move(R), context_));
            if (Ticket.completion_.wait_until(end_) != std::future_status::ready)
                scheduler_.Cancel(Ticket.id_);
            auto Result = Ticket.completion_.get();
            if (Result.snapshot_.state_ != JobState::Completed)
                throw std::runtime_error(Result.snapshot_.error_ ? Result.snapshot_.error_->code_
                                                                 : StateName(Result.snapshot_.state_));
            return Result;
        }
        QByteArray command(QByteArray Cmd)
        {
            auto F = probe_.Command(host_.id_, Cmd);
            require(F.kind_ == Kind::Response && F.Fields().value(2).toInteger(-1) == 0, "exec");
            return F.Fields().value(1).toByteArray();
        }
        QByteArray raw(Location At) const
        {
            return QByteArray::fromPercentEncoding(Uri(At).mid(7 + host_.id_.size()).toLatin1());
        }
        void basic()
        {
            auto File = path("read");
            WriteReceipt Receipt;
            run("create", [&] {
                Receipt = write(File, "first");
                info_ = "mode=0" + QByteArray::number(mode(File), 8);
            });
            run("list-read", [&] { read(listed(File).id_, "first"); });
            run("stat-read", [&] { read(stat(File).id_, "first"); });
            run("receipt-read", [&] {
                read({host_.Id(), Receipt.destination_.root_, IdentityScope::Persistent,
                      ResourceRevision{Receipt.destinationIdentity_}},
                     "first");
            });
            auto Script = path("script");
            run("chmod", [&] {
                write(Script, "run");
                value(SetPermissions(host_, stat(Script), 0755, context_));
                info_ = "mode=0" + QByteArray::number(mode(Script), 8);
                if (!posix_ && mode(Script) != 0755)
                    throw Skip{"no POSIX modes"};
                require(mode(Script) == 0755, "mode");
            });
            run("overwrite", [&] {
                auto Before = mode(Script);
                write(Script, "replaced", expected(stat(Script)));
                read(stat(Script).id_, "replaced");
                info_ = "mode=0" + QByteArray::number(mode(Script), 8);
                if (!posix_ && Before != 0755)
                    throw Skip{"overwrite verified, no 0755"};
                require(mode(Script) == 0755, "mode lost");
            });
            run("time", [&] {
                auto At = path("time");
                write(At, "time", {}, 1700000000000);
                require(stat(At).modifiedUtcMs_ == 1700000000000, "mtime");
            });
            run("rename-case", [&] {
                auto At = path("Case");
                write(At, "case");
                value(writer_->Rename(stat(At), path("case"), context_));
                read(listed(path("case")).id_, "case");
            });
            run("rename-replace", [&] {
                auto A = path("from"), B = path("to");
                write(A, "new");
                write(B, "old");
                require(value(writer_->ReplaceByRename(stat(A), B, expected(stat(B)), context_)).supported_, "unsupported");
                read(stat(B).id_, "new");
            });
            run("mkdir", [&] {
                value(writer_->MakeDirectory(path("tree"), context_));
                require(stat(path("tree")).directory_, "directory");
            });
            run("copy-tree", [&] {
                write(Child(path("tree"), "a").value(), "file");
                job(request(path("tree"), root_, "clone"));
                read(stat(Child(path("clone"), "a").value()).id_, "file");
            });
            run("delete", [&] {
                removeTree(path("tree"));
                require(!value(writer_->Inspect(path("tree"), context_)), "exists");
            });
            run("readonly-delete", [&] {
                auto At = path("readonly");
                write(At, "data");
                value(SetPermissions(host_, stat(At), 0444, context_));
                auto Reset = qScopeGuard([&] {
                    auto E = host_.Stat(At, context_);
                    if (E.HasValue())
                        SetPermissions(host_, E.Value(), 0644, context_);
                });
                auto Before = mode(At);
                info_ = "mode=0" + QByteArray::number(Before, 8);
                auto Approved = context_;
                Approved.allowReadOnlyRemoval_ = true;
                value(writer_->Remove(stat(At), Approved));
                require(!value(writer_->Inspect(At, context_)), "exists");
                if (Before & 0222)
                    throw Skip{"server did not set read-only"};
            });
            for (auto [Label, Name] :
                 std::initializer_list<std::pair<const char *, QByteArray>>{{"korean", "한글"},
                                                                            {"space", "a b"},
                                                                            {"quote", "a'b"},
                                                                            {"dash", "-arg"},
                                                                            {"dot", "end."},
                                                                            {"255", QByteArray(255, 'n')},
                                                                            {"newline", "one\ntwo"}})
                run(Label, [&] {
                    if (!posix_ && Name.contains('\n'))
                        throw Skip{"POSIX only"};
                    auto At = path(Name);
                    try
                    {
                        write(At, "name");
                    }
                    catch (const std::runtime_error &E)
                    {
                        if (Name.endsWith('.') && std::string_view(E.what()) == "name.invalid")
                        {
                            require(!value(writer_->Inspect(path("end"), context_)), "silently truncated");
                            info_ = "rejected without alias";
                            return;
                        }
                        throw;
                    }
                    read(listed(At).id_, "name");
                    info_ = QByteArray::number(Name.size()) + " bytes";
                });
        }
        void links()
        {
            auto Target = path("target"), Link = path("link");
            bool Ready = false;
            run("link-list", [&] {
                write(Target, "before");
                if (posix_)
                    command("ln -s -- " + Quote(raw(Target)) + " " + Quote(raw(Link)));
                else if (live_)
                {
                    auto Name = QDir::toNativeSeparators(QString::fromUtf8(raw(Link).mid(1))).toStdWString();
                    if (!CreateSymbolicLinkW(Name.c_str(), L"target", SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE))
                        throw Skip{"symlink unavailable"};
                }
                else
                    throw Skip{"no POSIX ln"};
                Ready = true;
                auto E = listed(Link);
                require((E.attributes_ & 0x400) && !E.hints_.at("linkTarget").empty(), "link metadata");
            });
            run("link-read", [&] {
                if (!Ready)
                    throw Skip{"no link"};
                read(stat(Link).id_, "before");
            });
            run("link-write", [&] {
                if (!Ready)
                    throw Skip{"no link"};
                write(Link, "after", expected(stat(Link)));
                require(stat(Link).attributes_ & 0x400, "link replaced");
                read(stat(Target).id_, "after");
            });
            run("link-delete", [&] {
                if (!Ready)
                    throw Skip{"no link"};
                value(writer_->Remove(stat(Link), context_));
                require(!value(writer_->Inspect(Link, context_)) && stat(Target).size_ > 0, "target");
            });
        }
        void conflict()
        {
            auto At = path("conflict");
            constexpr qint64 When = 1700000000000;
            write(At, "old", {}, When);
            auto Old = stat(At);
            SaveBaseline Original{hc::crypto::Sha256::Hash("old"), 3, QDateTime::currentMSecsSinceEpoch()};

            auto Second = Parse("sftp://" + other_.id_ + Uri(At).mid(7 + host_.id_.size())).value();
            write(Second, "two", expected(value(other_.Stat(Second, context_))), When, true);
            auto Out = value(MakeWriter(host_, Original)->BeginWrite(At, expected(Old), context_));
            auto Abort = qScopeGuard([&] { Out->Abort(); });
            value(Out->Append(std::as_bytes(std::span("new", 3)), context_));
            auto Result = Out->Commit(context_);
            require(!Result.HasValue() && Result.Failure().code_ == "save.changed", "stale save accepted");
            read(stat(At).id_, "two");
        }

        void smallFiles()
        {
            constexpr int Count = 2000;
            Suite Second{probe_, other_, host_, folder_, live_};
            Second.context_ = context_;
            Second.end_ = end_;
            Second.root_ = Parse("sftp://" + other_.id_ + Uri(root_).mid(7 + host_.id_.size())).value();
            auto Name = [&](int I) { return QString("small%1/%2").arg(I % 2).arg(I); };
            std::array<LONG, 256> Before{};
            auto Transfer = [&](bool Upload) {
                if (packets_)
                    std::copy_n(packets_, Before.size(), Before.data());
                auto Part = [&](Suite &Side, int Index) {
                    auto Folder = "small" + QByteArray::number(Index);
                    auto Target = "received" + QByteArray::number(Index);
                    if (Upload)
                        Side.job(Side.request(local(Folder), Side.root_, Folder.toStdString()));
                    else
                        Side.job(Side.request(Side.path(Folder), local("."), Target.toStdString()));
                };
                auto Task = std::async(std::launch::async, [&] { Part(Second, 1); });
                Part(*this, 0);
                Task.get();
            };
            auto Data = [](int I) { return QByteArray::number(I).leftJustified(4096, 'x'); };
            auto Rate = [&](QElapsedTimer &Clock) {
                double Seconds = Clock.nsecsElapsed() / 1e9;
                info_ = "2000 x 4096 " + QByteArray::number(Seconds, 'f', 3) + "s " +
                        QByteArray::number(Count / Seconds, 'f', 2) + "/s";
                if (packets_)
                {
                    int Total = 0;
                    for (int I = 0; I < 256; ++I)
                        if (int N = packets_[I] - Before[I])
                        {
                            Total += N;
                            info_ += " op" + QByteArray::number(I) + "=" + QByteArray::number(N);
                        }
                    info_ += " requests/file=" + QByteArray::number(double(Total) / Count, 'f', 3);
                }
            };
            run("upload", [&] {
                require(QDir(local_.path()).mkdir("small0") && QDir(local_.path()).mkdir("small1"), "local directory");
                for (int I = 0; I < Count; ++I)
                {
                    QFile F(local_.filePath(Name(I)));
                    require(F.open(QIODevice::NewOnly | QIODevice::WriteOnly) && F.write(Data(I)) == 4096, "local file");
                }
                QElapsedTimer Clock;
                Clock.start();
                Transfer(true);
                Rate(Clock);
                require(list(path("small0")).size() + list(path("small1")).size() == Count, "file count");
            });
            run("download", [&] {
                QElapsedTimer Clock;
                Clock.start();
                Transfer(false);
                Rate(Clock);
                for (int I = 0; I < Count; ++I)
                {
                    QFile F(local_.filePath(QString("received%1/%2").arg(I % 2).arg(I)));
                    require(F.open(QIODevice::ReadOnly) && F.readAll() == Data(I), "download mismatch");
                }
            });
        }
        void large()
        {
            auto Big = path("large");
            auto Data = randomBlock();
            hc::crypto::Sha256 Hash;
            run("seed", [&] {
                if (live_)
                {
                    QFile Seed(QString::fromUtf8(raw(Big).mid(1)));
                    require(Seed.open(QIODevice::NewOnly | QIODevice::WriteOnly), "local seed");
                    for (int I = 0; I < 64; ++I)
                    {
                        Data.front() = std::byte(I);
                        QByteArrayView V(reinterpret_cast<const char *>(Data.data()), Data.size());
                        Hash.AddData(V);
                        require(Seed.write(V.data(), V.size()) == V.size(), "seed write");
                    }
                    return;
                }
                auto Out = value(writer_->BeginWrite(Big, {}, context_));
                auto Abort = qScopeGuard([&] { Out->Abort(); });
                for (int I = 0; I < 64; ++I)
                {
                    Data.front() = std::byte(I);
                    value(Out->Append(Data, context_));
                    Hash.AddData(QByteArrayView(reinterpret_cast<const char *>(Data.data()), Data.size()));
                }
                value(Out->Commit(context_));
            });
            run("server-copy", [&] {
                auto Entry = stat(path("read"));
                auto Output = value(writer_->BeginCopy(path("copy"), {}, {}, context_));
                auto Abort = qScopeGuard([&] { Output->Abort(); });
                value(Output->ConfigureCopy(Entry, {}, context_));
                ServerCopyKey Key{};
                Key.protocol_ = ServerCopyKey::Protocol::Sftp;
                Key.server_ = host_.Id().value_;
                if (!value(Output->AppendFromServer(Key, 0, Entry.size_, context_)).supported_)
                    throw Skip{"no copy-data or cp"};
                value(Output->Commit(context_));
                read(stat(path("copy")).id_, "first");
            });
            run("cancel-cp", [&] {
                if (!posix_)
                    throw Skip{"no POSIX exec"};
                auto Ticket = value(SubmitFileOperation(scheduler_, request(Big, root_, "cancelled"), context_));
                auto Needle = raw(Big);
                auto Count = [&] {
                    auto F = probe_.Command(other_.id_, "ps -eo comm=,args= | awk -v name=" + Quote(Needle) +
                                                            " '$1==\"cp\" && index($0,name){n++} END{print n+0}'");
                    bool Ok = false;
                    int N = F.Fields().value(1).toByteArray().trimmed().toInt(&Ok);
                    require(Ok && F.Fields().value(2).toInteger(-1) == 0, "ps unavailable");
                    return N;
                };
                bool Seen = false;
                while (Ticket.completion_.wait_for(1ms) != std::future_status::ready && Clock::now() < end_)
                    if (Count() > 0)
                    {
                        Seen = true;
                        break;
                    }
                scheduler_.Cancel(Ticket.id_);
                Ticket.completion_.wait();
                QThread::msleep(200);
                int Left = Count();
                info_ = "cp=" + QByteArray::number(Left);
                require(Left == 0, "running after cancel");
                if (!Seen)
                    throw Skip{"cp finished before observation"};
            });
            run("list-load", [&] {
                auto Id = stat(Big).id_;
                std::atomic_int Active = 0;
                std::vector<std::future<void>> Tasks;
                for (int I = 0; I < 4; ++I)
                    Tasks.push_back(std::async(std::launch::async, [&, Id] {
                        auto In = value(reader_->OpenRead(Id, context_).get());
                        ++Active;
                        auto Finish = qScopeGuard([&] { --Active; });
                        for (int N = 0; N < 64; ++N)
                        {
                            auto B = value(In->Read(BlockSize, context_).get());
                            require(B.bytes_.size() == BlockSize && B.bytes_.front() == std::byte(N) && B.eof_ == (N == 63),
                                    "load mismatch");
                        }
                    }));
                QList<double> Samples;
                while (Tasks[0].wait_for(10ms) != std::future_status::ready && Clock::now() < end_)
                {
                    if (Active < 4)
                        continue;
                    QElapsedTimer Time;
                    Time.start();
                    list(root_);
                    Samples.push_back(Time.nsecsElapsed() / 1e6);
                }
                for (auto &Task : Tasks)
                    Task.get();
                require(!Samples.empty(), "no concurrent sample");
                std::sort(Samples.begin(), Samples.end());
                info_ = "4x256MiB n=" + QByteArray::number(Samples.size()) + " median=" +
                        QByteArray::number((Samples[(Samples.size() - 1) / 2] + Samples[Samples.size() / 2]) / 2, 'f', 2) +
                        "ms max=" + QByteArray::number(Samples.last(), 'f', 2) + "ms";
            });
            run("resume", [&] {
                command(posix_ ? "hc-test-arm-posix" : "hc-test-arm-disconnect");
                job(request(Big, local("."), "resumed"));
                auto Offset = command("hc-test-resume-offset").toLongLong();
                info_ = "recheck_offset=" + QByteArray::number(Offset);
                require(Offset > 0, "no resume");
                QFile F(local_.filePath("resumed"));
                require(F.open(QIODevice::ReadOnly), "resumed file");
                QCryptographicHash Actual(QCryptographicHash::Sha256);
                require(Actual.addData(&F) && Actual.result() == Hash.Result(), "sha256");
                info_ += " SHA256=match";
            });
        }
        int Run()
        {
            context_.maxReadBytes_ = context_.nativeCopyBufferBytes_ = BlockSize;
            context_.serverSideCopy_ = true;
            context_.deadline_ = end_;
            auto Base = Parse("sftp://" + host_.id_ + folder_);
            if (!Base || !Base->nesting_.empty() || !local_.isValid())
                return 2;
            root_ = Child(*Base, "hc-suite-" + profiles::NewId().toLatin1()).value();
            run("setup", [&] {
                if (!live_)
                {
                    auto F = probe_.Command(host_.id_, "printf '%s' \"$0\"");
                    posix_ = F.kind_ == Kind::Response && PosixShell(F.Fields().value(1).toByteArray());
                }
                value(writer_->MakeDirectory(root_, context_));
            });
            if (failed_)
                return 1;
            basic();
            links();
            run("same-size-conflict", [&] { conflict(); });
            large();
            smallFiles();
            context_.deadline_ = Clock::now() + budget_ / 7;
            run("cleanup", [&] { removeTree(root_); }, true);
            return failed_ ? 1 : 0;
        }
    };
    inline int RunSuite(Harness &H, QString Id, QString Second, QString Folder, bool Local, LONG *Packets = nullptr)
    {
        auto Host = [&](QString Name) {
            Endpoint S{std::shared_ptr<Client>(&H.client_, [](Client *) {}), Name};
            S.answer_ = [&](auto No, const auto &Fields) { return H.AnswerPrompt(No, Fields); };
            return S;
        };
        Suite Test{H, Host(Id), Host(Second), Folder, Local, Packets};
        return Test.Run();
    }
    inline int Live()
    {
        if (!QFileInfo(qEnvironmentVariable("HC_SFTP_SERVER")).isFile())
        {
            printf("SKIP(set HC_SFTP_SERVER to sftp-server.exe)\n");
            return 77;
        }
        QTemporaryDir Temp;
        if (!Temp.isValid())
            return 2;
        QFile Counts(Temp.filePath("counts"));
        if (!Counts.open(QIODevice::ReadWrite | QIODevice::NewOnly) || Counts.write(QByteArray(1024, 0)) != 1024 || !Counts.flush())
            return 2;
        auto Packets = reinterpret_cast<LONG *>(Counts.map(0, 1024));
        if (!Packets)
            return 2;
        Server S;
        S.process_.setWorkingDirectory(Temp.path());
        if (!S.Start("live") || (!S.process_.canReadLine() && !S.process_.waitForReadyRead(3000)))
            return 2;
        struct LocalProbe : Harness
        {
            using Harness::Harness;
            QByteArray pin_, secret_;
            ~LocalProbe()
            {
                Frame::Wipe(secret_);
            }
            Frame AnswerPrompt(quint64 Id, const QCborMap &Fields) override
            {
                auto No = Fields.value(1).toInteger();
                if (Fields.value(2).toString() == "host.unknown")
                    return Respond(Id, {No, Fields.value(6).toString().toLatin1() == pin_ ? Choice::Once : Choice::Reject});
                return Respond(Id, {No, Choice::Once, Remember::Session, secret_});
            }
        };
        auto First = profiles::NewItem("live", "127.0.0.1", "test");
        First["port"] = S.port_;
        First["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
        auto Advanced = First["advanced"].toObject();
        Advanced["allowExec"] = false;
        First["advanced"] = Advanced;
        auto Other = profiles::Clone(First);
        if (!Write(Temp.path(), {First, Other}))
            return 2;
        LocalProbe P(Temp.path());
        P.pin_ = S.pin_;
        P.secret_ = S.process_.readLine().trimmed();
        auto Close = qScopeGuard([&] { P.Shutdown(); });
        return RunSuite(P, First["id"].toString(), Other["id"].toString(), "/" + Temp.path(), true, Packets);
    }
} // namespace hc::remote::test
