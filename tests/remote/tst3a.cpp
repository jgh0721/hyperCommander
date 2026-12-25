#include "stdafx.h"
#include "test.hpp"
#include "listBenchmark.hpp"
#include "loopback.hpp"
#include "harness.hpp"
#include "storage/read.hpp"
#include "commonLibs/remote/view/ranges.hpp"
#include "commonLibs/storage/materializedContent.hpp"
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QScopeGuard>
using namespace hc::remote;
using namespace hc::remote::test;
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    QTemporaryDir D;
    Server S;
    CHECK(D.isValid());
    bool Unit = App.arguments().last() == "unit";
    if (!Unit)
        CHECK(S.Start("sftp-twice"));
    auto Item = profiles::NewItem("loop", "127.0.0.1", "test");
    Item["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
    if (!Unit)
        Item["port"] = S.port_;
    auto Id = Item["id"].toString();
    auto Root = *Parse("sftp://" + Id + "/");
    Endpoint Host{nullptr, Id};
    if (Unit)
    {
        auto L = Child(Root, QByteArray("B\xff", 2));
        CHECK(L && Uri(*L).endsWith("B%FF"));
        auto E = Host.Snapshot(*L, {{2, 0},
                                    {3, 0},
                                    {4, 3},
                                    {5, 0120777},
                                    {6, 20},
                                    {7, 30},
                                    {9, QByteArray("target")},
                                    {10, 15},
                                    {11, QByteArray(64, 'a')}});
        CHECK(E.HasValue() && E.Value().hints_.at("owner") == "20" && E.Value().hints_.at("linkTarget") == "target" &&
              E.Value().hints_.at("timePrecision") == "s");
        CHECK(E.Value().hints_.contains("nameUnrepresentable"));
        CHECK(!hc::storage::FilesystemPath(E.Value()));
        return 0;
    }
    CHECK(Write(D.path(), {Item}));
    Harness H(D.path());
    auto Close = qScopeGuard([&] { H.Shutdown(); });
    Host.client_ = std::shared_ptr<Client>(&H.client_, [](Client *) {});
    Host.answer_ = [&](auto Id, const auto &M) { return H.AnswerPrompt(Id, M); };
    if (App.arguments().contains("benchmark"))
        return listBenchmark(Host, *Child(Root, "benchmark"), *Child(Root, "file0"));
    auto Reader = MakeReader(Host);
    auto Files = Reader->Enumerate(Root, {}).get();
    CHECK(Files.HasValue());
    auto A = Files.Value()->Next(1000, {}).get();
    if (!A.HasValue())
        qWarning() << A.Failure().code_;
    CHECK(A.HasValue() && A.Value().entries_.size() == 256 && !A.Value().end_);
    auto B = Files.Value()->Next(256, {}).get();
    CHECK(B.HasValue() && B.Value().entries_.size() == 1 && B.Value().end_);
    CHECK(B.Value().entries_[0].hints_.at("linkTarget") == "file0");
    auto &Entry = A.Value().entries_[0];
    CHECK(Entry.hints_.at("owner") == "owner" && Entry.hints_.at("group") == "staff");
    QElapsedTimer Timer;
    Timer.start();
    auto Log = Reader->Resolve(*Child(Root, "app.log"), {}).get();
    CHECK(Log.HasValue() && Log.Value().size_ == (3ULL << 30));
    auto Source = std::make_shared<hc::storage::ProviderContentSource>(Reader, Log.Value());
    auto Read = [Source](qint64 At, int Count, hc::storage::OperationContext Context) {
        return ReadRange(*Source, At, Count, Context);
    };
    ViewRanges Ranges(Log.Value().size_, Read);
    auto First = Ranges.Read(0, 4096, {});
    CHECK(First.HasValue() && First.Value().count('\n') == 64);
    auto FirstMs = Timer.restart();
    auto LastPage = Ranges.Read((3LL << 30) - 4096, 4096, {});
    CHECK(LastPage.HasValue() && LastPage.Value() == First.Value());
    qInfo() << "3 GiB first data ms" << FirstMs << "end ms" << Timer.elapsed() << "bytes" << Ranges.Received();
    CHECK(Ranges.Received() == 2 * ViewRanges::Block);
    CHECK(Ranges.Read(0, 4096, {}).HasValue() && Ranges.Received() == 2 * ViewRanges::Block);
    CHECK(!Ranges.Read(3LL << 30, 1, {}).HasValue());
    // Drop the real SSH connection only after a successful cached read.
    CHECK(H.Command(Id, "hc-test-arm-disconnect").kind_ == Kind::Response);
    auto Lost = Ranges.Read(8388608, 4096, {});
    CHECK(!Lost.HasValue());
    CHECK(Ranges.Read(0, 4096, {}).HasValue() && Ranges.Received() == 2 * ViewRanges::Block);
    auto Reopened = Ranges.Read(8388608, 4096, {});
    if (!Reopened.HasValue()) qWarning() << Reopened.Failure().code_;
    CHECK(Reopened.HasValue() && Reopened.Value() == First.Value() && Ranges.Received() == 3 * ViewRanges::Block);
    CHECK(H.Command(Id, "hc-test-resume-offset").Fields().value(1).toByteArray().toLongLong() == 8388608);
    int Attempts = 0;
    ViewRanges Retry(Log.Value().size_, [&](qint64 At, int N, hc::storage::OperationContext C) {
        if (++Attempts == 2)
            return hc::storage::Result<QByteArray>(hc::storage::Error{hc::storage::ErrorCategory::Unavailable, "link.failed"});
        return Read(At, N, C);
    });
    CHECK(!Retry.Read(0, ViewRanges::Block + 1, {}).HasValue());
    CHECK(Retry.Read(0, ViewRanges::Block + 1, {}).HasValue() && Attempts == 3);
    std::stop_source Cancel;
    Cancel.request_stop();
    hc::storage::OperationContext Interrupted;
    Interrupted.stopToken_ = Cancel.get_token();
    CHECK(!Retry.Read(0, 1, Interrupted).HasValue() && Attempts == 3);
    auto Stream = Reader->OpenRead(Entry.id_, {}).get();
    if (!Stream.HasValue())
        qWarning() << Stream.Failure().code_;
    CHECK(Stream.HasValue());
    auto F = Stream.Value();
    uint64_t Offset = (1ULL << 32) + 513;
    CHECK(F->Seek(Offset, {}).get().HasValue());
    auto Bytes = F->Read(1048576, {}).get();
    if (!Bytes.HasValue())
        qWarning() << Bytes.Failure().code_;
    CHECK(Bytes.HasValue() && Bytes.Value().bytes_.size() == 1048576);
    for (uint64_t I = 0; I < 1048576; ++I)
        CHECK(Bytes.Value().bytes_[I] == std::byte((Offset + I) % 251));
    std::vector<std::shared_ptr<hc::storage::IReadStream>> Streams;
    std::vector<hc::storage::Task<hc::storage::ReadChunk>> Reads;
    for (int I = 0; I < 4; ++I)
    {
        auto File = Reader->OpenRead(A.Value().entries_[I].id_, {}).get();
        CHECK(File.HasValue());
        Streams.push_back(File.Value());
    }
    for (auto &File : Streams)
        Reads.push_back(File->Read(256 * 1024, {}));
    CHECK(Reader->Resolve(Entry.locator_, {}).get().HasValue());
    for (auto &Read : Reads)
        CHECK(Read.get().HasValue());
    CHECK(S.Count("authenticated") == 2);
    auto Stale = Host.Call("fs.read",
                           {{1, Uri(Entry.locator_)}, {2, profiles::NewId()}, {3, 0}, {4, 1}, {5, QByteArray(64, 'a')}}, {});
    CHECK(!Stale.HasValue() && Stale.Failure().code_ == "stream.stale");
    std::stop_source Stop;
    Stop.request_stop();
    hc::storage::OperationContext C;
    C.stopToken_ = Stop.get_token();
    CHECK(!F->Read(1, C).get().HasValue());
    CHECK(F->Seek(Entry.size_ - 1, {}).get().HasValue());
    auto Last = F->Read(500, {}).get();
    CHECK(Last.HasValue() && Last.Value().bytes_.size() == 1 && Last.Value().eof_);
    return 0;
}
