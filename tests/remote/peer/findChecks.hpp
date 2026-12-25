#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/client/find.hpp"
#include "commonLibs/remote/storage/read.hpp"
#include "UniqueLibs/nativeLinks.hpp"
#include "UniqueLibs/remote/peer/policy/policy.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>

namespace hc::remote::test
{
// 찾기 요청 하나의 답. 사건에 나누어 온 줄을 이어 붙인다.
struct Found
{
    QCborArray rows_;
    QString error_;
    qint64 reason_ = -1, checked_ = 0, skipped_ = 0;
    int progress_ = 0;
    QStringList Names() const
    {
        QStringList Result;
        for (const auto& Row : rows_) Result << Row.toArray().at(0).toString();
        Result.sort();
        return Result;
    }
};

inline Found findOnce(const std::shared_ptr<Client>& Connection, const QString& B, const QCborMap& Args)
{
    Found Result;
    auto T = Connection->Submit({"fs.find", B, 0, 20000, Args});
    while (T.WaitEvent()) if (auto F = T.Take()) {
        auto M = F->Fields();
        if (M.value(1) == "fs.progress") ++Result.progress_;
        if (M.value(1) == "fs.find") for (const auto& Row : M.value(2).toArray()) Result.rows_.append(Row);
    }
    auto F = T.result_.result();
    if (F.kind_ != Kind::Response) {
        auto E = Error::Parse(F.Fields());
        Result.error_ = E ? E->code_ : "protocol";
        return Result;
    }
    Result.reason_ = F.Fields().value(1).toInteger(-1);
    Result.checked_ = F.Fields().value(2).toInteger();
    Result.skipped_ = F.Fields().value(3).toInteger();
    return Result;
}

// Dir 은 허용한 폴더이고, Outside 는 그 바로 위의 허용하지 않은 폴더다.
inline int findChecks(const std::shared_ptr<Client>& Connection, const QString& B, const QString& Dir, const QString& Outside,
    const std::shared_ptr<peer::policy::Authority>& Auth, bool Old)
{
    const auto Root = Uri(*Parse("hc://" + B + "/" + Dir));
    auto Ask = [&](QCborMap Args) { return findOnce(Connection, B, Args); };
    if (Old) {
        // 이 요청을 모르는 버전. 연결은 살아 있고 부른 쪽이 예전 방식으로 돌아갈 수 있는 답을 준다.
        CHECK(Ask({{1, Root}, {2, "names"}, {3, "a"}}).error_ == "permission.unsupported");
        CHECK(Connection->Wait(Connection->Submit({"fs.stat", B, 0, 5000, {{1, Root}}})).kind_ == Kind::Response);
        return 0;
    }
    auto Write = [&](const QString& Name, const QByteArray& Bytes) {
        QDir().mkpath(QFileInfo(Name).path());
        QFile File(Name);
        return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
    };
    const auto Folder = Dir + QStringLiteral("/프로젝트/납품 1호 #50%");
    CHECK(Write(Folder + QStringLiteral("/변경 이력.md"), QStringLiteral("첫 줄\r\n둘째 줄 납품 기록 TODO\r\n").toUtf8()));
    CHECK(Write(Folder + "/Main.cpp", "int main() { return 0; } // todo\n"));
    CHECK(Write(Folder + "/binary.cpp", QByteArray("todo\0todo", 9)));
    CHECK(Write(Folder + "/node_modules/main.js", "todo"));
    CHECK(Write(Folder + "/hidden/main.txt", "todo"));
    CHECK(SetFileAttributesW(reinterpret_cast<LPCWSTR>((Folder + "/hidden").utf16()), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_DIRECTORY));
    CHECK(Write(Outside + "/elsewhere/secret main.txt", "todo"));
    const auto Link = Dir + "/offsite";
    CHECK(!links::Create(Outside + "/elsewhere", Link, links::Kind::Junction));
    auto RemoveLink = qScopeGuard([&] { RemoveDirectoryW(reinterpret_cast<LPCWSTR>(Link.utf16())); });

    // 이름: 대소문자를 가리지 않고, 뺄 이름과 숨김 항목과 바로 가기 안쪽은 보지 않는다.
    auto Names = Ask({{1, Root}, {2, "names"}, {3, "MAIN"}, {4, 0}, {5, QCborArray{"node_modules"}}});
    CHECK(Names.error_.isEmpty() && Names.reason_ == find::Whole);
    CHECK(Names.Names() == QStringList{QStringLiteral("프로젝트/납품 1호 #50%/Main.cpp")});
    CHECK(Names.rows_.first().toArray().at(1).toInteger() == 1 && Names.rows_.first().toArray().at(2).toInteger() == 33);
    CHECK(Ask({{1, Root}, {2, "names"}, {3, "main*"}, {4, int(find::ShowHidden)}, {5, QCborArray{"node_modules"}}}).rows_.size() == 3);
    CHECK(Ask({{1, Root}, {2, "names"}, {3, "*.md"}}).Names() == QStringList{QStringLiteral("프로젝트/납품 1호 #50%/변경 이력.md")});
    CHECK(Ask({{1, Root}, {2, "names"}, {3, QStringLiteral("납품")}}).rows_.first().toArray().at(1).toInteger() == 2);
    const auto Inside = Uri(*Child(*Child(*Parse(Root), QStringLiteral("프로젝트").toUtf8()), QStringLiteral("납품 1호 #50%").toUtf8()));
    CHECK(Ask({{1, Inside}, {2, "names"}, {3, "main.cpp"}}).Names() == QStringList{"Main.cpp"});

    // 글자: 줄 번호와 앞뒤 글자를 주고, 이진 파일은 건너뛴다.
    auto Text = Ask({{1, Root}, {2, "text"}, {3, "todo"}, {4, int(find::Recursive)}, {7, "node_modules;hidden"}});
    CHECK(Text.error_.isEmpty() && Text.rows_.size() == 2);
    for (const auto& Value : Text.rows_) {
        const auto Row = Value.toArray();
        if (!Row.at(0).toString().endsWith(".md")) continue;
        CHECK(Row.at(1).toInteger() == 2 && Row.at(4).toString() == "TODO" && Row.at(3).toString().endsWith(QStringLiteral("납품 기록 ")));
    }
    CHECK(Ask({{1, Root}, {2, "text"}, {3, "todo"}, {4, int(find::Recursive | find::CaseSensitive)}, {6, "*.md"}}).rows_.isEmpty());
    CHECK(Ask({{1, Root}, {2, "text"}, {3, "TODO"}, {4, int(find::Recursive | find::CaseSensitive)}, {6, "*.md"}}).rows_.size() == 1);
    CHECK(Ask({{1, Root}, {2, "text"}, {3, "todo"}, {4, 0}}).rows_.isEmpty());
    CHECK(Ask({{1, Root}, {2, "text"}, {3, "r[a-z]+n 0"}, {4, int(find::Recursive | find::RegularExpression)}}).rows_.size() == 1);
    CHECK(Ask({{1, Root}, {2, "text"}, {3, "("}, {4, int(find::RegularExpression)}}).error_ == "file.range");

    // 상위 작업 공간: 허용한 폴더까지만 올라간다.
    CHECK(Write(Folder + "/.multiroot/hypereditor.json", R"({"savedAt":"2026-12-24T10:20:30Z","documents":[{},{}]})"));
    CHECK(Write(Dir + "/.multiroot/workspace.json", R"({"schema":1,"documents":[{}]})"));
    CHECK(Write(Outside + "/.multiroot/workspace.json", R"({"schema":1,"documents":[{}]})"));
    CHECK(QDir().mkpath(Folder + "/a/b"));
    auto Above = Ask({{1, Inside + "/a/b"}, {2, "above"}});
    CHECK(Above.error_.isEmpty() && Above.rows_.size() == 2);
    CHECK(Above.rows_.at(0).toArray().at(0).toInteger() == 2 && Above.rows_.at(0).toArray().at(1).toInteger() == find::Editor
        && Above.rows_.at(0).toArray().at(3).toInteger() == 2);
    CHECK(Above.rows_.at(1).toArray().at(0).toInteger() == 4 && Above.rows_.at(1).toArray().at(1).toInteger() == find::MultiRoot);

    // 허용 폴더 밖은 어떤 표기로도 찾지 못한다. 바로 가기를 거쳐도 마찬가지다.
    for (const auto& Kind : {"names", "text", "above"}) {
        CHECK(!Ask({{1, "hc://" + B + "/" + Outside}, {2, Kind}, {3, "secret"}}).error_.isEmpty());
        CHECK(!Ask({{1, Root + "/.."}, {2, Kind}, {3, "secret"}}).error_.isEmpty());
        CHECK(!Ask({{1, Root + "/offsite"}, {2, Kind}, {3, "secret"}}).error_.isEmpty());
        CHECK(!Ask({{1, "hc://" + B + "/"}, {2, Kind}, {3, "secret"}}).error_.isEmpty());
    }
    CHECK(!Ask({{1, Root}, {2, "other"}, {3, "a"}}).error_.isEmpty());
    CHECK(!Ask({{1, Root}, {2, "names"}, {3, "  "}}).error_.isEmpty());

    // 상한: 1,000개에서 멈추고 까닭을 알린다. 요청이 더 큰 수를 적어도 마찬가지다.
    const auto Many = Dir + "/many";
    CHECK(QDir().mkpath(Many));
    for (int I = 0; I < 1500; ++I) {
        QFile File(Many + QStringLiteral("/bulk-%1.txt").arg(I));
        CHECK(File.open(QIODevice::WriteOnly) && File.write(QByteArray("needle\n").repeated(20)) == 140);
    }
    auto Capped = Ask({{1, Root}, {2, "names"}, {3, "bulk"}, {8, 1000000}});
    CHECK(Capped.rows_.size() == find::NameLimit && Capped.reason_ == find::Count);
    auto Rows = Ask({{1, Root}, {2, "text"}, {3, "needle"}, {4, int(find::Recursive)}});
    CHECK(Rows.rows_.size() == find::LineLimit && Rows.reason_ == find::Count);

    // 취소: 오래 걸리는 찾기를 그만두면 곧 끝나고, 세션마다 둘인 자리가 다시 빈다.
    for (int I = 0; I < 6; ++I) {
        auto T = Connection->Submit({"fs.find", B, 0, 20000, {{1, Root}, {2, "text"}, {3, "(n|e|d)+x"}, {4, int(find::Recursive | find::RegularExpression)}}});
        QElapsedTimer Clock;
        Clock.start();
        Sleep(20);
        Connection->Cancel(T.id_);
        CHECK(T.result_.result().kind_ == Kind::Error && Clock.elapsed() < 3000);
    }
    CHECK(Ask({{1, Inside}, {2, "names"}, {3, "main"}}).error_.isEmpty());

    // 접속 허용을 거두면 찾기도 거절된다.
    Auth->Revoke();
    CHECK(!Ask({{1, Root}, {2, "names"}, {3, "main"}}).error_.isEmpty());
    return 0;
}
}
