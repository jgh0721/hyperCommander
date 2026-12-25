#include "stdafx.h"
#include "test.hpp"
#include "client/client.hpp"
#include "ipc/identity.hpp"
#include "ipc/pipe.hpp"
#include <QTemporaryDir>
#include <QProcess>
#include <QFile>
#include <QThread>
using namespace hc::remote;
// Reference byte layout from the pre-extraction HyperCompare endpoint.
namespace
{
    QByteArray securityIdentity(HANDLE Process)
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(Process, TOKEN_QUERY, &token))
            return {};
        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        std::vector<std::byte> user(size);
        TOKEN_STATISTICS stats{};
        TOKEN_ELEVATION elevation{};
        DWORD session = 0;
        const bool ok = size && GetTokenInformation(token, TokenUser, user.data(), size, &size) &&
                        GetTokenInformation(token, TokenStatistics, &stats, sizeof(stats), &size) &&
                        GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) &&
                        GetTokenInformation(token, TokenSessionId, &session, sizeof(session), &size);
        CloseHandle(token);
        if (!ok)
            return {};
        wchar_t *sid = nullptr;
        if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(user.data())->User.Sid, &sid))
            return {};
        auto result = QString::fromWCharArray(sid).toUtf8();
        LocalFree(sid);
        return result + ':' + QByteArray::number(stats.AuthenticationId.HighPart) + ':' +
               QByteArray::number(stats.AuthenticationId.LowPart) + ':' + QByteArray::number(elevation.TokenIsElevated) +
               ':' + QByteArray::number(session);
    }

} // namespace
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    if (argc == 3 && App.arguments()[1] == "probe")
    {
        Handle ClientPipe(CreateFileW(App.arguments()[2].toStdWString().c_str(),
                                      FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, 0, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
        CHECK(ClientPipe);
        QThread::msleep(350);
        return 0;
    }
    QTemporaryDir Temp;
    CHECK(Temp.isValid());
    auto S = Scope::Current(Temp.path());
    CHECK(S && S->name_.size() == 64 && S->Pipe().startsWith("\\\\.\\pipe\\HyperCommander.Remote.v1."));
    if (App.arguments().last() == "unit")
    {
        CHECK(!hc::ipc::Identity(GetCurrentProcess(), true).isEmpty() &&
              hc::ipc::Identity(INVALID_HANDLE_VALUE, true) == hc::ipc::Identity(GetCurrentProcess(), true));
        CHECK(hc::ipc::Identity(nullptr).isEmpty());
        CHECK(securityIdentity(GetCurrentProcess()) == hc::ipc::Identity(GetCurrentProcess()));
        auto Original = [](const QString &Path) {
            QFileInfo Info(Path);
            const auto Resolved = Info.canonicalFilePath();
            return QDir::cleanPath(Resolved.isEmpty() ? Info.absoluteFilePath() : Resolved).toCaseFolded();
        };
        const auto Root = App.applicationDirPath(), Config = Temp.filePath("경로/../Future");
        const QJsonArray Legacy{Original(Root), Original(Config), "user", 42};
        const auto Digest = hc::crypto::Sha256::Hash(QJsonDocument(Legacy).toJson(QJsonDocument::Compact)).toHex();
        CHECK(hc::ipc::Digest({hc::ipc::Canonical(Root), hc::ipc::Canonical(Config), "user", 42}).toLatin1() == Digest);
        CHECK(!Scope::Current(""));
        Window W{0, 0, 16};
        CHECK(W.Receive(0, 16) && !W.Receive(16, 1) && W.Consume(8, 8) && !W.Consume(8, 8) && W.Receive(16, 8));
        CHECK(!Request::Parse({{1, "bad"}}));
        return 0;
    }
    {
        Pipe A, B;
        A.file_ = Listen(*S, true);
        B.file_ = Handle(CreateFileW(S->Pipe().toStdWString().c_str(), FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, 0,
                                     nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
        CHECK(A.file_ && B.file_);
        auto Exchange = [](Pipe &P, char Out, char In) {
            for (quint64 I = 0; I < 256; ++I)
            {
                Frame F{};
                if (!P.Send({Kind::Data, 1, 1, I * MaxData, QByteArray(MaxData, Out)}) ||
                    !P.Receive(F, QDeadlineTimer(5000)) || F.body_ != QByteArray(MaxData, In) || F.seq_ != I * MaxData)
                    return false;
            }
            return true;
        };
        auto Peer = std::async(std::launch::async, [&] { return Exchange(A, 'a', 'b'); });
        CHECK(Exchange(B, 'b', 'a') && Peer.get());
    }
    std::atomic_int Owners{}, Ready{};
    std::vector<std::jthread> Threads;
    for (int I = 0; I < 16; ++I)
        Threads.emplace_back([&] {
            ++Ready;
            while (Ready < 16)
                QThread::msleep(1);
            auto Listener = Listen(*S, true);
            if (Listener)
            {
                ++Owners;
                QThread::msleep(500);
            }
        });
    Threads.clear();
    CHECK(Owners == 1);
    QTemporaryDir Other;
    CHECK(Other.isValid());
    CHECK(QFile::copy(App.applicationDirPath() + "/Qt6Core.dll", Other.filePath("Qt6Core.dll")));
    for (QString Leaf : {"other.exe", "hc_remote_2b_tests.exe"})
    {
        CHECK(QFile::copy(App.applicationFilePath(), Other.filePath(Leaf)));
        auto Target = *S;
        if (Leaf == "other.exe")
            Target.root_ = Other.path();
        auto Server = Listen(Target, true);
        CHECK(Server);
        QProcess Wrong;
        Wrong.start(Other.filePath(Leaf), {"probe", Target.Pipe()});
        CHECK(!Accept(Server, Target, QDeadlineTimer(5000)));
        CHECK(Wrong.waitForFinished(5000) && Wrong.exitCode() == 0);
    }
    // A different executable with a matching scope cannot stand in for the broker.
    auto Listener = Listen(*S, true);
    CHECK(Listener);
    std::jthread Peer([&] { auto P = Accept(Listener, *S, QDeadlineTimer(5000)); });
    Client C(Temp.path());
    auto T = C.Submit({"open"});
    C.Cancel(T.id_);
    CHECK(C.Wait(T).kind_ == Kind::Error && !C.Pending());
    return 0;
}
