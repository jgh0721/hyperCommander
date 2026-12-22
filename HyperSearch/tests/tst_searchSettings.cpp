#include "stdafx.h"
#include "searchFixture.hpp"

/// 모듈
#include "core/searchSettings.hpp"

using namespace hc::search;

void SearchTests::history()
{
    SearchHistory H;
    H.Record("typing", SearchHistory::Event::Typed);
    QVERIFY(H.Recent().isEmpty());
    for (int I = 0; I < 24; ++I) H.Record(QString::number(I), SearchHistory::Event::Enter);
    QCOMPARE(H.Recent().size(), 20);
    H.Record("8", SearchHistory::Event::Opened);
    QCOMPARE(H.Recent().first(), "8");
    QCOMPARE(H.Recent().count("8"), 1);
    H.SetLimit(2);
    QCOMPARE(H.Recent(), QStringList({"8","23"}));
    QVERIFY(H.Save({"A", "ext:pdf", "C:/", 2}).isEmpty());
    QVERIFY(H.Save({"B", "찾을 내용", "D:/", 0, true}).isEmpty());
    for (const auto Name : {"", " ", " a ", "x\ny", "a\r"})
        QCOMPARE(H.Save({Name, "X"}), "빈 이름, 여러 줄 이름 또는 이미 있는 이름은 사용할 수 없습니다.");
    QVERIFY(H.Move(1, 0));
    QVERIFY(H.Save({"새 검색","찾을 내용","D:/",0,true}, 0).isEmpty());
    SearchHistory Copy;
    QVERIFY(Copy.Load(H.ToJson()));
    QVERIFY(Copy.Saved() == H.Saved());
    QCOMPARE(Copy.Saved().first().name_, "새 검색");
    QVERIFY(Copy.Remove(1));
    QVERIFY(!Copy.Move(0, 1));
    Copy.Clear();
    QVERIFY(Copy.Recent().isEmpty());
}

void SearchTests::settings()
{
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    const auto Path = Dir.filePath("HyperSearch.json");
    QCOMPARE(SearchSettings::FileName({"exe"}, Dir.path()), Path);
    QCOMPARE(SearchSettings::FileName({"exe","--config-dir",Dir.path()}, "x"), Path);
    QCOMPARE(SearchSettings::FileName({"exe","--config-dir=" + Dir.path()}, "x"), Path);
    QVERIFY(SearchSettings::FileName({"exe","--config-dir"}, Dir.path()).isEmpty());
    QVERIFY(SearchSettings::FileName({"exe","--config-dir=a","--config-dir=b"}, Dir.path()).isEmpty());
    SearchSettings Store(Path);
    QCOMPARE(Store.Load({{"search", QJsonObject{{"delayMs",230}}}}), SearchSettings::LoadResult::FirstRun);
    const auto& Pages = Store.Current().pages_;
    QCOMPARE(Pages["search"].toObject()["delayMs"].toInt(), 230);
    QCOMPARE(Pages["keys"].toObject()["global"].toString(), "Ctrl+Alt+Space");
    QCOMPARE(Pages["list"].toObject()["lines"].toInt(), 2);
    QCOMPARE(Pages["complete"].toObject()["limit"].toInt(), 8);
    QCOMPARE(Pages["font"].toObject()["list"].toObject()["mode"].toString(), "hc");
    for (const auto Page : {"general","search","complete","list","font","dock","look","keys","about"})
        QVERIFY(!Pages[Page].toObject().isEmpty());
    Store.Draft().pages_.remove("list");
    QVERIFY(!Store.Apply());
    Store.Cancel();
    QCOMPARE(Store.Draft().pages_, Pages);
    Store.Draft().facets_[1].options_[1].expression_ = "ext:txt";
    Store.Draft().history_ = Example({}).history_;
    for (const auto Mode : {"screen","custom","hc"}) {
        auto Font = Pages["font"].toObject(), List = Font["list"].toObject();
        List["mode"] = Mode;
        Font["list"] = List;
        Store.Draft().pages_["font"] = Font;
        QVERIFY(Store.Apply());
        SearchSettings Next(Path);
        QCOMPARE(Next.Load(), SearchSettings::LoadResult::Loaded);
        QCOMPARE(Next.Draft().ToJson(), Store.Current().ToJson());
        QCOMPARE(Next.Current().pages_["font"].toObject()["list"].toObject()["mode"].toString(), Mode);
    }
    Store.Draft().history_.Clear();
    Store.Cancel();
    QVERIFY(!Store.Draft().history_.Recent().isEmpty());
}

void SearchTests::recovery()
{
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    const auto Path = Dir.filePath("HyperSearch.json");
    SearchSettings Store(Path);
    QCOMPARE(Store.Load(), SearchSettings::LoadResult::FirstRun);
    Store.Draft().history_.Record("최근", SearchHistory::Event::Enter);
    QVERIFY(Store.Apply());
    QFile File(Path);
    QVERIFY(File.open(QIODevice::WriteOnly));
    File.write("{broken");
    File.close();
    SearchSettings Next(Path);
    QCOMPARE(Next.Load(), SearchSettings::LoadResult::Recovered);
    QCOMPARE(Next.Current().ToJson(), Store.Current().ToJson());
    QFile Preserved(Next.Preserved());
    QVERIFY(Preserved.open(QIODevice::ReadOnly));
    QCOMPARE(Preserved.readAll(), "{broken");
    SearchSettings Reopen(Path);
    QCOMPARE(Reopen.Load(), SearchSettings::LoadResult::Loaded);
    QCOMPARE(Reopen.Current().history_.Recent().first(), "최근");

    // 경로 중간이 파일이면 관리자 권한과 무관하게 쓰기 실패를 재현한다.
    SearchSettings Blocked(Path + "/HyperSearch.json");
    QCOMPARE(Blocked.Load(), SearchSettings::LoadResult::FirstRun);
    Blocked.Draft().history_.Record("저장 실패", SearchHistory::Event::Opened);
    QVERIFY(!Blocked.Apply());
    QVERIFY(Blocked.Current().history_.Recent().isEmpty());
    QCOMPARE(Blocked.Draft().history_.Recent().size(), 1);
}
