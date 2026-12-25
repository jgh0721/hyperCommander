#include "stdafx.h"
#include <commonLibs/remote/admin/approval.hpp>
#include "commonLibs/remote/admin/confirmation.hpp"
#include "commonLibs/remote/admin/enrollment.hpp"
#include "commonLibs/remote/admin/servicePipe.hpp"
#include "../test.hpp"
#include <sddl.h>

/// 플랫폼/프레임워크 헤더파일
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QUuid>
#include <thread>

using namespace hc::remote::admin;
int main(int Argc, char** Argv)
{
    QCoreApplication App(Argc, Argv);
    // Independent Node crypto.sign('sha256', Sig_structure, {dsaEncoding:'ieee-p1363'}) fixture.
    const Signed Vector{QByteArray::fromHex("a10101"), QByteArray::fromHex(
        "e4d2ef3c096fb49aa8fceb81138c3ed67a1d5d5bf02ccac9f8a7131927a975de"
        "fd07c377ade4dac50aa78c75eb41b165ef59379595841eee18988f9c4a9a1985")};
    CHECK(Vector.Verify(QByteArray::fromHex("4543533120000000"
        "c0d5cada566f68c579f5dd9dd5fc4d1f2b9ad58443b382e6c1d3be646f427228"
        "211a1bbf66be0f3d5956ae9ed06433ad8a51c50d6c148573c078d381345a4fea")));
    QTemporaryDir Temp;
    CHECK(Temp.isValid());
    QFile Input(Temp.filePath("policy"));
    CHECK(Input.open(QIODevice::WriteOnly) && Input.write("before") == 6);
    Input.close();
    auto Digest = PolicyDigest("before");
    QStringList Files{Input.fileName(), Digest, Input.fileName(), PolicyDigest("other")};
    CHECK(ReadPolicies(Files).isEmpty());
    Files.last() = Digest;
    auto Verified = ReadPolicies(Files);
    CHECK(Input.open(QIODevice::WriteOnly) && Input.write("after") == 5);
    Input.close();
    CHECK(Verified.size() == 2 && Verified[0] == "before" && ReadPolicies(Files).isEmpty());
    QList<QByteArray> Written;
    auto Rollback = [&](const QByteArray& Id) { Written.removeOne(Id); };
    CHECK(!StorePolicies({{"a", "first"}, {"b", "second"}}, [&](QByteArray Id, QByteArray) {
        if (Id == "b") return false;
        Written << Id;
        return true;
    }, Rollback));
    CHECK(Written.isEmpty());
    Notices Limit;
    CHECK(Limit.Allow("a", 1000) && !Limit.Allow("a", 30999) && Limit.Allow("b", 1100) && Limit.Allow("a", 31000));
    Denials Refusals;
    CHECK(Refusals.Record(1, 100) == 1 && !Refusals.Record(1, 101) && !Refusals.Record(1, 60099));
    CHECK(Refusals.Record(2, 60100) == 1 && Refusals.Record(1, 60100) == 3);
    {
        SECURITY_ATTRIBUTES Attributes{sizeof Attributes};
        CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(PipeSecurity, SDDL_REVISION_1,
            &Attributes.lpSecurityDescriptor, nullptr));
        auto Free = qScopeGuard([&] { LocalFree(Attributes.lpSecurityDescriptor); });
        auto Name = ("\\\\.\\pipe\\hc-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces)).toStdWString();
        HANDLE Server = CreateNamedPipeW(Name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, 512, 512, 0, &Attributes);
        CHECK(Server != INVALID_HANDLE_VALUE);
        auto CloseServer = qScopeGuard([&] { CloseHandle(Server); });
        HANDLE Client = CreateFileW(Name.c_str(), ClientAccess, 0, nullptr, OPEN_EXISTING,
            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION | FILE_FLAG_OVERLAPPED, nullptr);
        CHECK(Client != INVALID_HANDLE_VALUE);
        auto CloseClient = qScopeGuard([&] { CloseHandle(Client); });
        DWORD Own = GetCurrentProcessId(), Session{};
        CHECK(ProcessIdToSessionId(Own, &Session) && ServerMatches(Client, Own, Session));
        CHECK(!ServerMatches(Client, Own + 1, Session) && !ServerMatches(Client, Own, Session + 1));
    }
    SigningKey Key;
    auto Name = QUuid::createUuid().toString();
    CHECK(Key.Open(Name, true));
    auto Cleanup = qScopeGuard([&] { Key.Remove(); });
    Context User{QByteArray(16, 'A'), QByteArray(16, 'B'), QByteArray(16, 'I'), "SID", "logon", Key.Public(), 7};
    Job Request{QByteArray(16, 'j'), QByteArray(16, 'o'), 1, {{{"D:", "문서", "sample"}, {}, "id", "rev"}}};
    const auto File = Temp.filePath("ledger");
    Signed Old, Unused;
    {
        Ledger Store(File);
        CHECK(!Store.Issue(User, Request, 100));
        Store.Register(User);
        auto Challenge = Store.Issue(User, Request, 100);
        CHECK(Challenge);
        CHECK(Matches(*Challenge, Request, User.a_, User.b_, User.generation_, Key.Public()));
        auto Altered = Request;
        Altered.action_ = 2;
        CHECK(!Matches(*Challenge, Altered, User.a_, User.b_, User.generation_, Key.Public()));
        Altered = Request;
        Altered.items_[0].source_.last() = "other";
        CHECK(!Matches(*Challenge, Altered, User.a_, User.b_, User.generation_, Key.Public()));
        Altered = Request;
        Altered.items_[0].sourceRoot_ = 1;
        CHECK(!Matches(*Challenge, Altered, User.a_, User.b_, User.generation_, Key.Public()));
        auto Extended = Request;
        Extended.items_.append(Request.items_.first());
        CHECK(!Matches(*Challenge, Extended, User.a_, User.b_, User.generation_, Key.Public()));
        CHECK(Key.Sign(*Challenge, Extended, User).body_.isEmpty());
        Old = Key.Sign(*Challenge, Request, User);
        CHECK(Old.Verify(User.key_));
        CHECK(hc::remote::admin::Challenge::Parse(Old.body_));
        if (App.arguments().contains("unit")) {
            SigningKey Reopened;
            CHECK(Reopened.Open(Name, false) && Reopened.Public() == User.key_);
            for (int Field = 0; Field < 3; ++Field) {
                auto Bad = Old;
                auto Public = User.key_;
                auto& Data = Field == 0 ? Bad.body_ : Field == 1 ? Bad.signature_ : Public;
                for (int I = 0; I < Data.size(); ++I) {
                    Data[I] ^= 1;
                    CHECK(!Bad.Verify(Public));
                    Data[I] ^= 1;
                }
            }
            auto Altered = *Challenge;
            Altered.job_ = Extended;
            CHECK(Store.Consume(User, Key.Sign(Altered, Extended, User), 101) == Result::Changed);
            for (int I = 0; I < 3; ++I) {
                auto Wrong = User;
                if (!I) Wrong.install_[0] ^= 1;
                if (I == 1) Wrong.logon_[0] ^= 1;
                if (I == 2) ++Wrong.generation_;
                CHECK(Store.Consume(Wrong, Old, 101) == Result::Revoked);
            }
            CHECK(Store.Consume(User, Old, 120100) == Result::Expired);
        } else {
            Result First{}, Second{};
            std::jthread One([&] { First = Store.Consume(User, Old, 120099); });
            std::jthread Two([&] { Second = Store.Consume(User, Old, 120099); });
            One.join();
            Two.join();
            CHECK((First == Result::Accepted) != (Second == Result::Accepted));
            CHECK(Store.Consume(User, Old, 120099) == Result::Unknown);
            auto New = Store.Issue(User, Request, 120100);
            CHECK(New);
            Unused = Key.Sign(*New, Request, User);
            Store.Revoke(User.a_);
            CHECK(Store.Consume(User, Unused, 120101) == Result::Revoked);
            Store.Register(User);
            CHECK(Store.Consume(User, Unused, 120101) == Result::Unknown);
            New = Store.Issue(User, Request, 120102);
            CHECK(New);
            Unused = Key.Sign(*New, Request, User);
        }
    }
    Ledger Restart(File);
    Restart.Register(User);
    CHECK(Restart.Consume(User, Old, 120103) == Result::Unknown);
    if (!Unused.body_.isEmpty()) CHECK(Restart.Consume(User, Unused, 120103) == Result::Unknown);
    CHECK(Key.Remove());
    Cleanup.dismiss();
    SigningKey Gone;
    CHECK(!Gone.Open(Name, false));
    return 0;
}
