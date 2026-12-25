#pragma once
#include "loopback.hpp"
#include "storage/write.hpp"
#include "pluginHost/remote/loader/loader.hpp"
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <cstdio>

namespace hc::remote::test
{
    constexpr int BlockSize = 4 * 1024 * 1024;
    inline void rate(const char *Mode, int MiB, QElapsedTimer &Timer)
    {
        fprintf(stderr, "%s %d MiB %.2f MiB/s\n", Mode, MiB, MiB * 1e9 / Timer.nsecsElapsed());
        fflush(stderr);
    }
    inline std::vector<std::byte> randomBlock()
    {
        std::vector<std::byte> Bytes(BlockSize);
        QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(Bytes.data()), Bytes.size() / 4);
        return Bytes;
    }
    inline int Transfer(Harness &H, QString Id, QString Directory, int MiB)
    {
        auto Base = Parse("sftp://" + Id + Directory);
        if (!Base)
            return 2;
        auto Target = Child(*Base, "hc-probe-" + profiles::NewId().toLatin1());
        if (!Target)
            return 2;
        Endpoint S{std::shared_ptr<Client>(&H.client_, [](Client *) {}), Id};
        S.answer_ = [&](auto Id, const auto &M) { return H.AnswerPrompt(Id, M); };
        auto Writer = MakeWriter(S);
        auto Reader = MakeReader(S);
        storage::OperationContext C;
        C.maxReadBytes_ = BlockSize;
        auto Data = randomBlock();
        QElapsedTimer Clock;
        Clock.start();
        auto Output = Writer->BeginWrite(*Target, {}, C);
        if (!Output.HasValue())
            return 3;
        auto Abort = qScopeGuard([&] { Output.Value()->Abort(); });
        for (int I = 0; I < MiB; I += 4)
        {
            Data.front() = std::byte(I / 4);
            if (!Output.Value()->Append(Data, C).HasValue())
                return 4;
        }
        auto Receipt = Output.Value()->Commit(C);
        if (!Receipt.HasValue())
            return 5;
        rate("broker upload", MiB, Clock);
        auto Entry = Reader->Resolve(*Target, C).get();
        if (!Entry.HasValue() || Entry.Value().id_.revision_->token_ != Receipt.Value().destinationIdentity_)
            return 6;
        auto Cleanup = qScopeGuard([&] {
            if (!Writer->Remove(Entry.Value(), C).HasValue())
                fprintf(stderr, "probe cleanup failed\n");
        });
        Clock.restart();
        auto Input = Reader->OpenRead(Entry.Value().id_, C).get();
        if (!Input.HasValue())
            return 7;
        for (int I = 0; I < MiB; I += 4)
        {
            auto Chunk = Input.Value()->Read(BlockSize, C).get();
            Data.front() = std::byte(I / 4);
            if (!Chunk.HasValue())
            {
                fprintf(stderr, "read failed at %d MiB: %s\n", I, Chunk.Failure().code_.c_str());
                return 8;
            }
            if (Chunk.Value().bytes_ != Data || Chunk.Value().eof_ != (I + 4 == MiB))
            {
                fprintf(stderr, "read differs at %d MiB: %zu bytes, end %d\n", I, Chunk.Value().bytes_.size(),
                        int(Chunk.Value().eof_));
                return 8;
            }
        }
        rate("broker download verified", MiB, Clock);
        return 0;
    }
    inline int Direct(int MiB)
    {
        Server Fixture;
        if (!Fixture.Start("sftp"))
            return 10;
        auto Api = LoadEngine();
        if (!Api)
            return 11;
        auto E = Api->create();
        if (!E)
            return 12;
        auto Free = qScopeGuard([&] { Api->release(E); });
        struct Info
        {
            const HcSshApi *api_;
            QByteArray pin_;
        } Context{Api, Fixture.pin_};
        HcSshCallbacks C{sizeof C, &Context, [](void *) { return 0; },
                         [](void *P, uint32_t, HcSshBytes, HcSshBytes, HcSshBytes Pin) -> int {
                             return static_cast<Info *>(P)->pin_ == QByteArrayView(Pin.data, Pin.size);
                         },
                         [](void *P, uint32_t, void *Engine) -> int {
                             return static_cast<Info *>(P)->api_->auth(Engine, HC_SSH_PASSWORD, {},
                                                                       {"fixture-password", 16}) == HC_SSH_OK;
                         }};
        HcSshHop Hop{{"127.0.0.1", 9}, {"test", 4}, uint32_t(Fixture.port_)};
        if (Api->connect(E, &Hop, 1, &C))
            return 13;
        auto Data = randomBlock();
        std::vector<std::byte> Read(BlockSize);
        HcSftpRequest Q{};
        Q.op = HC_SFTP_CREATE;
        Q.path = {"/direct", 7};
        auto run = [&] { return Api->file(E, &Q, &C); };
        QElapsedTimer Clock;
        Clock.start();
        if (run())
            return 14;
        Q.op = HC_SFTP_WRITE;
        Q.data = {reinterpret_cast<char *>(Data.data()), BlockSize};
        for (int I = 0; I < MiB; I += 4)
        {
            Data.front() = std::byte(I / 4);
            Q.offset = uint64_t(I) * 1048576;
            if (run())
                return 15;
        }
        Q.op = HC_SFTP_SYNC;
        if (run())
            return 16;
        rate("direct upload", MiB, Clock);
        Q.op = HC_SFTP_READ;
        Q.data = {reinterpret_cast<char *>(Read.data()), BlockSize};
        Q.count = BlockSize;
        Q.accept = [](void *, const HcSftpEntry *) { return 1; };
        Clock.restart();
        for (int I = 0; I < MiB; I += 4)
        {
            Data.front() = std::byte(I / 4);
            Q.offset = uint64_t(I) * 1048576;
            if (run() || Data != Read)
                return 17;
        }
        rate("direct download verified", MiB, Clock);
        return 0;
    }
    inline int LoopBench(int MiB)
    {
        if (MiB < 4 || MiB > 1024 || MiB % 4)
            return 2;
        if (int R = Direct(MiB))
            return R;
        Server Fixture;
        QTemporaryDir D;
        if (!D.isValid() || !Fixture.Start("sftp"))
            return 18;
        auto Item = profiles::NewItem("loop", "127.0.0.1", "test");
        Item["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
        Item["port"] = Fixture.port_;
        if (!Write(D.path(), {Item}))
            return 19;
        Harness H(D.path());
        auto Id = Item["id"].toString();
        auto Close = qScopeGuard([&] { H.Shutdown(); });
        if (H.Run({"open", Id}).kind_ != Kind::Response)
            return 20;
        return Transfer(H, Id, "/", MiB);
    }
} // namespace hc::remote::test
