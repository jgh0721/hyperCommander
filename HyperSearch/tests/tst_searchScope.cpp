#include "stdafx.h"
#include "searchFixture.hpp"

/// 모듈
#include "core/searchHistory.hpp"
#include "core/searchScope.hpp"

using namespace hc::search;

void SearchTests::scopes()
{
    const QString A = "11111111-1111-4111-8111-111111111111", B = "22222222-2222-4222-8222-222222222222";
    // 지금까지 저장한 범위는 뜻도 글자도 그대로여야 한다.
    for (const QString Old : {"","D:/문서","//server/share/자료"}) {
        const auto Scope = SearchScope::Parse(Old);
        QVERIFY(Scope.LocalOnly());
        QCOMPARE(Scope.places_.first().folder_,Old);
        QCOMPARE(Scope.Text(),Old);
    }
    QCOMPARE(PeerUri(A,"D:/프로젝트/a b|c.txt"),QString{});
    const auto Folder = PeerUri(A,"D:/프로젝트/납품 100%");
    QVERIFY(Folder.startsWith("hc://"+A+"/D:/") && !Folder.contains(' ') && !Folder.contains("프로젝트"));
    QCOMPARE(PeerPath(Folder),"D:/프로젝트/납품 100%");
    QCOMPARE(PeerPath(PeerUri(A,"E:/")),"E:/");
    for (const auto& Bad : QStringList{"hc://"+A,"hc://"+A+"/","hc://nobody/D:/a","sftp://"+A+"/home","D:/문서","hc://"+A+"/D:/../x"})
        QVERIFY2(PeerPath(Bad).isEmpty(),qPrintable(Bad));

    for (const auto& Text : QStringList{"hc://"+A,Folder,"|hc://"+A,"D:/문서|"+Folder+"|hc://"+B,"*|hc://"+A+"|hc://"+B}) {
        const auto Scope = SearchScope::Parse(Text);
        QVERIFY(!Scope.LocalOnly());
        QCOMPARE(Scope.Text(),Text);
        QCOMPARE(SearchScope::Parse(Scope.Text()),Scope);
    }
    const auto Slash = SearchScope::Parse("hc://"+A+"/");
    QVERIFY(Slash.Find(A) && Slash.Find(A)->folder_.isEmpty() && !Slash.Find({}));
    QCOMPARE(SearchScope::Parse("hc://nobody|hc://"+A).places_.size(),1);
    QCOMPARE(SearchScope::Parse("hc://"+A+"|"+Folder).places_.size(),1);

    SearchScope Scope;
    Scope.Toggle({A,{}});
    QCOMPARE(Scope.Text(),"|hc://"+A);
    Scope.Toggle({A,"D:/프로젝트"});
    QCOMPARE(Scope.places_.size(),2);
    QCOMPARE(Scope.Find(A)->folder_,"D:/프로젝트");
    Scope.Toggle({});
    QCOMPARE(Scope.places_.size(),1);
    Scope.Toggle({A,"D:/프로젝트"});
    QCOMPARE(Scope.places_.size(),1);
    Scope.Toggle({{},"C:/자료"});
    QVERIFY(Scope.places_.first().pc_.isEmpty());

    Scope = SearchScope::Parse("*|hc://"+A+"|hc://"+B);
    QCOMPARE(Scope.Keep({B}),QStringList{A});
    QCOMPARE(Scope.Text(),"*|hc://"+B);
    QVERIFY(Scope.Keep({B}).isEmpty());
    Scope = SearchScope::Parse("hc://"+A);
    QCOMPARE(Scope.Keep({}),QStringList{A});
    QVERIFY(Scope.places_.isEmpty());

    SearchHistory Saved;
    QVERIFY(Saved.Save({"두 PC","견적서","*|"+Folder}).isEmpty());
    SearchHistory Copy;
    QVERIFY(Copy.Load(Saved.ToJson()));
    QCOMPARE(Copy.Saved().first().scope_,"*|"+Folder);
}
