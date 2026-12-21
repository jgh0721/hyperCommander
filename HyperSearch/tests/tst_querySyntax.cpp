#include "stdafx.h"
#include "searchFixture.hpp"

using namespace hc;
using namespace hc::search;

void SearchTests::syntax_data()
{
    QTest::addColumn<QString>("source");
    QTest::addColumn<QString>("roles");
    QTest::addColumn<QString>("message");
    const auto Add = [](const char* Id, QString Input, QString Roles, QString Message = {}) {
        QTest::newRow(Id) << Input << Roles << Message;
    };
    for (const auto Id : {"main-default","main-2line","main-listfont-screen","refine-open","refine-steps","refine-typing"})
        Add(Id, "2026", "vvvv");
    Add("main-dark", "2026 ext:pdf;xlsx", "vvvvvkkkkvvvovvvv");
    Add("operators", "!<a|b> !ext:h,cpp", "novovovnkkkkvovvv");
    Add("quoted", "regex:😀 !path:\"D:\\두 글자\"", "kkkkkkvvvn" + QString(5,'k') + QString(9,'v'));
    Add("state-syntax", "2026 size:>10xb", "vvvvvKKKKKOVVVV",
        "size: 단위 ‘xb’ 를 알 수 없습니다 — b · kb · mb · gb · tb 를 씁니다");
    Add("state-syntax-dc", "2026 dc:today", "vvvvvKKKVVVVV",
        "‘dc:’ 는 쓸 수 없는 조건이라 찾지 않았습니다 — 색인에는 수정한 날짜만 있어 dm: 을 씁니다");
    Add("attributes", "attrib:x", "KKKKKKKV", "attrib: 에는 h s r d a 만 씁니다");
    Add("regex", "regex:[", "KKKKKKV", "정규식이 올바르지 않습니다 — [");
    Add("date", "dm:2026-02-30", "KKKVVVVVVVVVV",
        "dm: ‘2026-02-30’ 는 날짜로 읽을 수 없습니다 — today · thisweek · last7days · 2026-12 처럼 씁니다");
}

void SearchTests::syntax()
{
    QFETCH(QString, source);
    QFETCH(QString, roles);
    QFETCH(QString, message);
    const auto Q = ParseQuery(source);
    QCOMPARE(Q.error_.message_, message);
    QString Observed;
    for (const auto& S : Q.spans_) {
        QCOMPARE(S.range_.start_, Observed.size());
        const QChar Code = QString("v k n o").at(int(S.role_) * 2);
        Observed += QString(S.range_.length_, S.error_ ? Code.toUpper() : Code);
    }
    QCOMPARE(Observed.size(), source.size());
    QCOMPARE(Observed, roles);
}

void SearchTests::limits()
{
    for (const auto Key : {"dc","da","dupe","type","len","depth","other","genre"})
        QVERIFY(!ParseQuery(QString(Key) + ":x").Valid());
    for (const auto Input : {"D:\\Projects","C:/","datemodified:last7days","dm:2025..2026",
        "size:>=1.5gb","attrib:hsrda","folder:","file:*.txt","wholeword:a","!<a | b> c","ext:pdf,docx"})
        QVERIFY2(ParseQuery(Input).Valid(), Input);
    QVERIFY(ParseQuery("size:1mb..16mb").Valid());
    for (const auto Input : {"size:16mb..1mb","dm:2026-02-30","a |","<a","\"foo","a || b","size:>2xb"})
        QVERIFY2(!ParseQuery(Input).Valid(), Input);
    QVERIFY(ParseQuery(QString(4096,'a')).Valid());
    QVERIFY(!ParseQuery(QString(4097,'a')).Valid());
    QVERIFY(ParseQuery(QString("a ").repeated(512)).Valid());
    QVERIFY(!ParseQuery(QString("a ").repeated(513)).Valid());
    QVERIFY(ParseQuery(QString("a|").repeated(63) + "a").Valid());
    QVERIFY(!ParseQuery(QString("a|").repeated(64) + "a").Valid());
    QVERIFY(ParseQuery(QString(32,'<') + "a" + QString(32,'>')).Valid());
    QVERIFY(!ParseQuery(QString(33,'<') + "a" + QString(33,'>')).Valid());
    QVERIFY(ParseQuery("abc|a:b", index::MatchRegex).Valid());
    QVERIFY(!ParseQuery("[", index::MatchRegex).Valid());
    QCOMPARE(ParseQuery("😀").Valid(), index::SearchExpression("😀", true).Valid());
    QCOMPARE(ParseQuery("regex:😀 dc:today").error_.range_.start_, 9);
}

void SearchTests::media()
{
    QVERIFY(ParseQuery(R"(content:"대상 artist:현장")").Valid());
    for (const auto Text : {R"(content:"대상" artist:"현장 팀")", "content:year:2026", "보기 tag.photo.camera:Sony"})
        QCOMPARE(ParseQuery(Text, 0, true).error_.message_, "내용 검색에는 미디어 태그 조건을 함께 쓸 수 없습니다");
    const auto Q = ParseQuery("ext:flac artist:\"현장 팀\" album:집 year:>2020 rating:>=3 title:녹음 tag.bpm:>1.1");
    QVERIFY(Q.Valid());
    QCOMPARE(Q.Match(), "props");
    QCOMPARE(Q.expression_, "ext:flac");
    QCOMPARE(Q.tags_.terms_.size(), 6);
    QCOMPARE(ParseQuery("artist:a | year:2026").error_.message_,
        "미디어 태그 조건에는 | 를 쓸 수 없습니다 — 그리고만 됩니다");
    QCOMPARE(ParseQuery("tag:foo").error_.message_,
        "‘tag:’ 는 쓸 수 없는 조건이라 찾지 않았습니다 — 미디어 태그는 artist: · year: · tag.photo.camera: 처럼 씁니다");
    for (const auto Invalid : {"tag.unknown:x", "rating:a", "tag.bpm:nan", "artist:a|b", "!artist:hello", "year:2.5"})
        QVERIFY2(!ParseQuery(Invalid).Valid(), Invalid);
    QVERIFY(ParseQuery(QString("year:1 ").repeated(32)).Valid());
    QVERIFY(!ParseQuery(QString("year:1 ").repeated(33)).Valid());
    meta::ReadResult Row;
    Row.state_ = meta::ReadState::Hit;
    Row.fields_["tag.year"].append(meta::TagValue{qint64(2026)});
    const auto Year = ParseQuery("year:>2020");
    QVERIFY(Year.tags_.Matches(Row));
    Row.fields_["tag.year"].first().truncated_ = true;
    QVERIFY(!Year.tags_.Matches(Row));
    Row.fields_["tag.year"].first() = meta::TagValue{QString("2026")};
    QVERIFY(!Year.tags_.Matches(Row));
}

void SearchTests::content()
{
    const auto Q = ParseQuery("content:\"색인 서비스\"");
    QCOMPARE(Q.Match(), "content");
    QCOMPARE(Q.expression_, "색인 서비스");
    QCOMPARE(Q.spans_.size(), 1);
    QVERIFY(!Q.pending_);
    QVERIFY(ParseQuery("content:가").pending_);
    QVERIFY(ParseQuery("startwith:가", 0, true).pending_);
    QVERIFY(!ParseQuery("content:검색 ext:pdf").Valid());
    QCOMPARE(ParseQuery("a content:검색").error_.message_,
        "content: 는 검색어 맨 앞에서만 씁니다 — 내용 검색은 문구 하나로 찾습니다 (Alt+2)");
}

void SearchTests::typing()
{
    QuerySyntax State;
    QVERIFY(State.Update("2026", 0, false).Valid());
    const auto Error = State.Update("2026 dc:today", 0, false);
    QCOMPARE(Error.error_.alternative_, "dm:");
    QCOMPARE(State.LastGood()->source_, "2026");
    const auto Source = QString("2026 dm:th");
    const auto Options = Suggest(Example(Source));
    QVERIFY(!ParseQuery(Source).Valid());
    const auto Partial = State.Update(Source, 0, false, Options.Selectable());
    QVERIFY(Partial.Valid());
    QCOMPARE(Partial.expression_, "2026");
    QVERIFY(!State.Update("2026 dm:th ", 0, false, Options.Selectable()).Valid());
    QVERIFY(!State.Update("dc:test dm:", 0, false, Range{8,3}).Valid());
    QVERIFY(!State.Update("2026 dc:", 0, false, Suggest(Example("2026 dc:")).Selectable()).Valid());
}
