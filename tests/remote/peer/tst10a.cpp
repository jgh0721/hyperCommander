#include "stdafx.h"
#include "../test.hpp"

/// 고유 라이브러리
#include "UniqueLibs/remote/peer/policy/policy.hpp"
#include "UniqueLibs/nativeLinks.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QTemporaryDir>
#include <QUuid>
#include <QFile>

using namespace hc::remote;
using namespace hc::remote::peer;
using namespace hc::remote::peer::policy;

namespace
{
const QByteArray Id(16, 'A'), Key("user"), Session(32, 'Z');
const auto Token = QUuid::createUuid().toString(QUuid::WithoutBraces);
QCborMap header(QString Op)
{
    return {{1, 1}, {2, Token}, {3, Op}};
}
QCborMap spec(QString Op, Path From = {0, {"name"}}, Path To = {0, {"destination"}})
{
    auto M = header(Op);
    if (Op != "mkdir") M.insert(4, QCborArray{From.Fields()});
    if (Op == "copy" || Op == "move" || Op == "createArchive" || Op == "extract" || Op == "mkdir" || Op == "rename")
        M.insert(5, To.Fields());
    if (Op == "createArchive") M.insert(10, "zip");
    return M;
}
int unit()
{
    for (auto Op : {"copy", "move", "delete", "recycle", "rename", "mkdir", "createArchive", "extract", "hash", "size"}) {
        auto M = spec(Op);
        CHECK(JobSpec::Parse(Encode(M)));
        M.insert(14, Id);
        CHECK(!JobSpec::Parse(Encode(M)));
        M.remove(14);
        M.insert(3, "exec");
        CHECK(!JobSpec::Parse(Encode(M)));
    }
    for (auto M : {spec("hash"), spec("size"), spec("mkdir"), spec("rename")}) {
        M.insert(8, true);
        CHECK(!JobSpec::Parse(Encode(M)));
    }
    auto M = spec("copy");
    for (auto V : {QCborValue(1), QCborValue("overwrite"), QCborValue(false)}) {
        M.insert(6, V);
        CHECK(!JobSpec::Parse(Encode(M)));
    }
    M = spec("delete");
    M.insert(7, "recycle");
    CHECK(!JobSpec::Parse(Encode(M)));
    M = spec("createArchive");
    M.insert(10, "C:/plugin.dll");
    CHECK(!JobSpec::Parse(Encode(M)));
    CHECK(!JobSpec::Parse(Encode(spec("createArchive", {0, {"x"}}, {0, {}}))));
    M = spec("move");
    M.insert(13, "../*");
    CHECK(!JobSpec::Parse(Encode(M)));
    M = spec("rename");
    M.insert(4, QCborArray{Path{0, {"x"}}.Fields(), Path{0, {"y"}}.Fields()});
    CHECK(!JobSpec::Parse(Encode(M)));
    // 압축 파일에 추가: 그 PC의 원본이나 먼저 보낸 임시 폴더 중 하나만 받는다. 압축 안의 폴더도 고를 수 있다.
    const auto Adding = [&](QCborArray From, QCborMap More) {
        auto V = header("addArchive");
        if (!From.isEmpty()) V.insert(4, From);
        V.insert(5, Path{0, {"a.zip"}, {"sub"}}.Fields());
        for (auto I = More.cbegin(); I != More.cend(); ++I) V.insert(I.key(), QCborValue(I.value()));
        return JobSpec::Parse(Encode(V)).has_value();
    };
    const QCborArray One{Path{0, {"x"}}.Fields()};
    CHECK(Adding(One, {}) && Adding(One, {{18, true}}) && Adding({}, {{17, Token}}) && Adding(One, {{6, "skip"}}));
    CHECK(!Adding({}, {}) && !Adding(One, {{17, Token}}) && !Adding({}, {{17, Token}, {18, true}}) && !Adding({}, {{18, true}}));
    CHECK(!Adding({}, {{17, "../x"}}) && !Adding({}, {{17, 1}}) && !Adding(One, {{18, 1}}) && !Adding(One, {{10, "zip"}}));
    for (auto Op : {"copy", "extract", "delete"}) {
        M = spec(Op);
        M.insert(18, true);
        CHECK(!JobSpec::Parse(Encode(M)));
        M.remove(18);
        M.remove(4);
        M.insert(17, Token);
        CHECK(!JobSpec::Parse(Encode(M)));
    }
    // 복사하면서 바꿀 이름은 항목이 하나일 때 폴더를 벗어나지 않는 이름만 받는다.
    for (auto Op : {"copy", "move"}) {
        M = spec(Op);
        M.insert(15, QStringLiteral("새 이름.txt"));
        CHECK(JobSpec::Parse(Encode(M)));
        for (auto S : {"", ".", "..", "a/b", "a\\b", "D:", "x:y", "a ", "NUL\t"}) {
            M.insert(15, S);
            CHECK(!JobSpec::Parse(Encode(M)));
        }
        M.insert(15, 1);
        CHECK(!JobSpec::Parse(Encode(M)));
        M.insert(15, "x");
        M.insert(4, QCborArray{Path{0, {"x"}}.Fields(), Path{0, {"y"}}.Fields()});
        CHECK(!JobSpec::Parse(Encode(M)));
    }
    for (auto Op : {"extract", "delete", "createArchive", "rename"}) {
        M = spec(Op);
        M.insert(15, "x");
        CHECK(!JobSpec::Parse(Encode(M)));
    }
    for (auto S : {".", "..", "D:", "x:y", "\\\\host", "a/b", "foo.", "a ", "\\\\?\\D:"})
        CHECK(!JobSpec::Parse(Encode(spec("hash", {0, {S}}))));
    CHECK(!JobSpec::Parse(Encode(spec("copy", {64, {"x"}}))));
    CHECK(!JobSpec::Parse(Encode(spec("copy", {0, {"x"}, {"../link"}}))));
    CHECK(!JobSpec::Parse(Encode(spec("rename", {0, {"x"}, {"link"}}))));
    CHECK(!JobSpec::Parse(Encode(spec("hash", {0, {QString(256, 'x')}}))));
    CHECK(!JobSpec::Parse(Encode(spec("hash", {0, QStringList(129, "x")}))));
    CHECK(!JobSpec::Parse(Encode(spec("hash", {0, {"a"}, QStringList(9, "x")}))));
    QCborArray Entries;
    for (int I = 0; I < 600; ++I) Entries.append(Path{0, {QString::number(I)}}.Fields());
    auto Page = Encode({{1, Entries}});
    auto Header = Encode(header("size"));
    auto Hash = QCryptographicHash::hash(Page + Page, QCryptographicHash::Sha256);
    Batches Good, Bad, Missing, Gap, Overflow;
    CHECK(Good.Append(0, Page) && Good.Append(1, Page));
    auto Result = Good.Finish(Header, 1200, Hash);
    CHECK(Result && Result->Valid() && Result->sources_.size() == 1200);
    CHECK(!Good.Finish(Header, 1200, Hash) && !Good.Append(2, Page));
    CHECK(!Gap.Append(1, Page) && !Gap.Append(0, Page));
    CHECK(Missing.Append(0, Page) && !Missing.Finish(Header, 1200, Hash));
    CHECK(Bad.Append(0, Page) && Bad.Append(1, Page));
    Hash[2] ^= 1;
    CHECK(!Bad.Finish(Header, 1200, Hash));
    for (int I = 0; I < 27; ++I) CHECK(Overflow.Append(I, Page));
    CHECK(!Overflow.Append(27, Page));
    return 0;
}

int loop()
{
    QTemporaryDir Temp;
    CHECK(Temp.isValid());
    auto Inside = Temp.filePath("inside"), Outside = Temp.filePath("outside");
    CHECK(QDir().mkdir(Inside) && QDir().mkdir(Outside));
    QString Name = "Long mixed Case file.bin";
    QFile File(Inside + '/' + Name), Victim(Outside + "/victim");
    CHECK(File.open(QIODevice::WriteOnly) && File.write("inside") == 6);
    File.close();
    CHECK(Victim.open(QIODevice::WriteOnly) && Victim.write("outside") == 7);
    Victim.close();
    auto Root = Root::Capture(Inside);
    CHECK(Root && !Root::Capture(Outside + "/../inside") && !Root::Capture("//host/share"));
    pair::Registry Store(Temp.filePath("records"));
    pair::Pending P{{Id, "A", "host", Key, "notify", "admin"}, {7, {Inside}, true, true}, QByteArray(32, 'X'), 60000};
    CHECK(Store.Stage(P, 0) && Store.Authenticate(Id, Key, Session, true, 1));
    Authority Policy(Store);
    Principal User{Id, Key, Session, 7};
    Grant G{Id, Key, 7, {*Root}, true, false, false, false, {"zip"}};
    auto Bad = G;
    Bad.roots_[0].id_[0] ^= 1;
    CHECK(!Policy.Install(Bad));
    CHECK(Policy.Install(G));
    CHECK(Policy.Allows(User, Right::Read) && Policy.Allows(User, Right::Manage));
    CHECK(!Policy.Allows(User, Right::Terminal) && !Policy.Allows(User, Right::Permanent) && !Policy.Allows(User, Right::Password));
    Authority Expanded(Store);
    auto Extra = G;
    Extra.password_ = Extra.permanent_ = Extra.terminal_ = true;
    CHECK(Expanded.Install(Extra) && Expanded.Allows(User, Right::Permanent)
        && Expanded.Allows(User, Right::Password) && Expanded.Allows(User, Right::Terminal));
    CHECK(!Policy.Resolve(User, {0, {Name}}, Intent::Remove));
    auto Request = [&](QString Op) { return *JobSpec::Parse(Encode(spec(Op, {0, {Name}}, {0, {}}))); };
    auto Hash = Request("hash");
    auto Dynamic = G;
    Dynamic.allDrives_ = true;
    Dynamic.roots_.clear();
    CHECK(!Policy.Install(Dynamic));
    pair::Registry All(Temp.filePath("all"));
    auto Any = P;
    Any.local_.roots_ = {"*"};
    Authority AllPolicy(All);
    CHECK(All.Stage(Any, 0) && All.Authenticate(Id, Key, Session, true, 1) && AllPolicy.Install(Dynamic));
    const int Drive = Inside[0].toUpper().unicode() - 'A';
    CHECK(AllPolicy.Locations(User).contains(Drive));
    CHECK(AllPolicy.Resolve(User, {Drive, Inside.mid(3).split('/')}, Intent::List));
    auto Impostor = User;
    Impostor.peer_[0] ^= 1;
    CHECK(!Policy.Check(Impostor, Hash));
    Impostor = User;
    Impostor.key_ = QByteArray("unregistered");
    CHECK(!Policy.Check(Impostor, Hash));
    Impostor = User;
    ++Impostor.generation_;
    CHECK(!Policy.Check(Impostor, Hash));
    Impostor = User;
    Impostor.address_ = true;
    CHECK(!Policy.Check(Impostor, Hash));
    CHECK(!Policy.Check(User, Request("delete")));
    CHECK(!Policy.Check(User, *JobSpec::Parse(Encode(spec("copy", {0, {Name}}, {1, {}})))));
    CHECK(!Policy.Check(User, *JobSpec::Parse(Encode(spec("hash", {1, {"victim"}})))));
    CHECK(!Policy.Check(User, *JobSpec::Parse(Encode(spec("copy", {0, {Name}}, {0, {Name}})))));
    CHECK(Expanded.Check(User, Request("delete")));
    CHECK(Policy.Check(User, *JobSpec::Parse(Encode(spec("createArchive", {0, {Name}}, {0, {"x.zip"}})))));
    auto UnknownFormat = spec("createArchive", {0, {Name}}, {0, {"x.rar"}});
    UnknownFormat.insert(10, "rar");
    CHECK(!Policy.Check(User, *JobSpec::Parse(Encode(UnknownFormat))));
    CHECK(Policy.Resolve(User, {0, {}}, Intent::List));
    CHECK(Policy.Check(User, Request("recycle")));
    CHECK(Policy.Check(User, Request("copy")));
    CHECK(Policy.Resolve(User, {0, {Name.toLower()}}, Intent::Read));
    CHECK(!Policy.Resolve(User, {0, {Name}}, Intent::Create));
    CHECK(!Policy.Resolve(User, {0, {Name.toLower()}}, Intent::Create));
    auto Read = Policy.Resolve(User, {0, {Name}}, Intent::Read);
    char Bytes[6];
    DWORD Count{};
    CHECK(Read && ReadFile(Read->object_, Bytes, sizeof Bytes, &Count, nullptr) && Count == 6 && !memcmp(Bytes, "inside", 6));
    CHECK(Policy.Resolve(User, {0, {Name}, {}, Read->Expected()}, Intent::Read));
    Read.reset();
    CHECK(!Policy.Resolve(User, {0, {Name}, {}, "stale"}, Intent::Read));
    CHECK(!Policy.Resolve(User, {0, {Name}, {"NUL.txt"}}, Intent::Inspect));
    CHECK(!Policy.Resolve(User, {0, {Name}, {"inner/CON"}}, Intent::Inspect));
    CHECK(!Policy.Resolve(User, {0, {Name}, {"prefix/alias~1.ext"}}, Intent::Inspect));
    CHECK(!Policy.Resolve(User, {0, {"longmi~1.bin"}}, Intent::Create));
    CHECK(!Policy.Resolve(User, {1, {"victim"}}, Intent::Read));
    CHECK(!Policy.Resolve(User, {0, {"..", "outside", "victim"}}, Intent::Read));
    CHECK(CreateHardLinkW((Inside + "/alias").toStdWString().c_str(), Victim.fileName().toStdWString().c_str(), nullptr));
    CHECK(!Policy.Resolve(User, {0, {"alias"}}, Intent::Write));
    CHECK(Policy.Check(User, *JobSpec::Parse(Encode(spec("hash", {0, {"alias"}})))));
    CHECK(QFile::remove(Inside + "/alias"));
    auto Inner = Inside + "/inner";
    CHECK(QDir().mkdir(Inner));
    auto Bound = Policy.Resolve(User, {0, {"inner", "file"}}, Intent::Create);
    CHECK(Bound && Bound->parent_ && !Bound->object_);
    CHECK(!RemoveDirectoryW(Inner.toStdWString().c_str()));
    Bound.reset();
    CHECK(RemoveDirectoryW(Inner.toStdWString().c_str()));
    CHECK(!hc::links::Create(Outside, Inner, hc::links::Kind::Junction));
    CHECK(!Policy.Resolve(User, {0, {"inner"}}, Intent::Create));
    CHECK(!Policy.Resolve(User, {0, {"inner", "victim"}}, Intent::Write));
    CHECK(!Policy.Resolve(User, {0, {"inner", "new"}}, Intent::Create));
    CHECK(RemoveDirectoryW(Inner.toStdWString().c_str()));
    CHECK(QDir().mkdir(Inside + "/folder"));
    CHECK(!hc::links::Create(Inside + "/folder", Inner, hc::links::Kind::Junction));
    auto Followed = Policy.Resolve(User, {0, {"inner"}}, Intent::List);
    CHECK(Followed && Followed->leaf_ == "folder");
    Followed.reset();
    CHECK(RemoveDirectoryW(Inner.toStdWString().c_str()));
    auto Held = Policy.Check(User, Hash);
    CHECK(Held && Held->sources_[0].object_ && !Held->stop_.stop_requested());
    CHECK(ReadFile(Held->sources_[0].object_, Bytes, sizeof Bytes, &Count, nullptr) && Count == 6 && !memcmp(Bytes, "inside", 6));
    CHECK(MoveFileW(File.fileName().toStdWString().c_str(), (Inside + "/new").toStdWString().c_str()));
    CHECK(MoveFileW((Inside + "/new").toStdWString().c_str(), File.fileName().toStdWString().c_str()));
    CHECK(Store.Restrict(Id, {8, {Inside}, false, false}));
    CHECK(Held->stop_.stop_requested() && !Policy.Allows(User, Right::Manage));
    G.generation_ = 8;
    User.generation_ = 8;
    CHECK(!Policy.Install(G));
    G.manage_ = false;
    CHECK(Policy.Install(G));
    CHECK(!Policy.Check(User, Request("copy")));
    CHECK(!Policy.Check(User, Request("recycle")));
    auto Before = Policy.Check(User, Hash);
    auto Changed = P;
    Changed.peer_.user_ = "new user";
    Changed.local_ = {8, {Inside}, false, false};
    CHECK(Before && Store.Stage(Changed, 2) && !Before->stop_.stop_requested());
    CHECK(Store.Authenticate(Id, Changed.peer_.user_, QByteArray(32, 'N'), true, 3));
    CHECK(Before->stop_.stop_requested() && !Policy.Check(User, Hash));
    User.key_ = G.key_ = Changed.peer_.user_;
    User.session_ = QByteArray(32, 'N');
    CHECK(Policy.Install(G));
    auto Reading = Policy.Check(User, Hash);
    CHECK(Reading && Store.Revoke(Id));
    CHECK(Reading->stop_.stop_requested() && !Policy.Check(User, Hash));
    CHECK(Victim.open(QIODevice::ReadOnly) && Victim.readAll() == "outside");
    return 0;
}
}

int main(int Argc, char** Argv)
{
    QCoreApplication App(Argc, Argv);
    return App.arguments().contains("unit") ? unit() : loop();
}
