#include "stdafx.h"
#include "searchFixture.hpp"

using namespace hc;
using namespace hc::search;

void SearchTests::completions_data()
{
    QTest::addColumn<QString>("source");
    QTest::addColumn<QString>("group");
    QTest::addColumn<QStringList>("labels");
    QTest::addColumn<QStringList>("inserts");
    QTest::addColumn<QString>("roles");
    const auto Add = [](const char* Id, QString Input, QString Group, QStringList Labels, QStringList Inserts, QString Roles) {
        QTest::newRow(Id) << Input << Group << Labels << Inserts << Roles;
    };
    Add("ac-name","2026 e","조건", {"ext:", "endwith:", "ext:pdf dm:thismonth", "parent:D:\\Downloads size:>10mb",
        "HyperCommander-2026.12.10.1.zip", "hc-2026.12.20.1-portable.zip"},
        {"ext:", "endwith:", "ext:pdf dm:thismonth", "parent:D:\\Downloads size:>10mb", "", ""}, "vvvvvv");
    const QStringList Ext{"ext:pdf","ext:jpg","ext:xlsx","ext:zip","ext:docx","ext:mp4","ext:7z"};
    const QStringList Multi{"ext:pdf;jpg","ext:pdf;xlsx","ext:pdf;zip","ext:pdf;docx","ext:pdf;mp4","ext:pdf;7z","ext:pdf;gz"};
    Add("ac-ext","2026 ext:","확장자 — 지금 검색어에 더했을 때 일치 수",Ext,Ext,"vvvvvkkkk");
    Add("ac-ext-multi","2026 ext:pdf;","확장자 — 지금 검색어에 더했을 때 일치 수",Multi,Multi,"vvvvvkkkkvvvo");
    const QStringList Dates{"dm:today","dm:yesterday","dm:thisweek","dm:lastweek","dm:thismonth","dm:last7days","dm:thisyear"};
    QStringList Insert;
    for (const auto& V : Dates) Insert.append(V + ' ');
    Add("ac-dm","2026 dm:","수정한 날짜 — 범위 a..b 도 씁니다",Dates,Insert,"vvvvvkkk");
    const QString Base = "path:D:\\Projects\\HyperCommander";
    const QStringList Paths{"path:D:\\Projects",Base,Base+"\\_build",Base+"\\_build\\package",
        Base+"\\설계 문서",Base+"\\logs",Base+"\\src"};
    Insert.clear();
    for (const auto& P : Paths) Insert.append(P.contains(' ') ? "path:\"" + P.mid(5) + "\" " : P + ' ');
    Add("ac-path","2026 path:D:\\Pro","경로 — 포함",Paths,Insert,"vvvvvkkkkkvvvvvv");
    const QStringList Recent{"2026 사업계획","ext:pdf dm:thismonth","parent:D:\\Downloads size:>10mb"};
    const QStringList Saved{"ext:pdf;docx;xlsx;pptx dm:thisweek","ext:mp4;mkv size:>100mb","path:D:\\Projects\\HyperCommander\\src ext:cpp;hpp"};
    Add("ac-recent","2026 ","최근 검색",Recent + QStringList{"이번 주 문서  " + Saved[0],"큰 동영상  " + Saved[1],"HC 소스  " + Saved[2]},
        Recent + Saved, "vvvvv");
    Add("ac-chosung","ㅅㅇㄱㅎ","바로 가기 — 초성 일치",
        {"2026 사업계획서.pdf","2026 사업계획서 (수정).pdf","2026 사업계획 발표.mp4"},{"","",""},"vvvv");
    Add("ac-invalid","2026 dc:","조건",{"dc:"},{""},"vvvvvKKK");
    Add("ac-tag-artist","artist:","미디어 태그 — 미디어 파일만 · 그리고만",
        {"artist:공유 음악단","artist:현장 팀"},{"artist:\"공유 음악단\" ","artist:\"현장 팀\" "},"kkkkkkk");
    Add("ac-tag-id","tag.photo.camera:","미디어 태그 — 미디어 파일만 · 그리고만",
        {"tag.photo.camera:Galaxy S26","tag.photo.camera:Sony A7 IV"},
        {"tag.photo.camera:\"Galaxy S26\" ","tag.photo.camera:\"Sony A7 IV\" "},QString(17,'k'));
    const QStringList Photo{"tag.photo.camera:"};
    Add("ac-tag-prefix","tag.p","미디어 태그",Photo,Photo,"vvvvv");
}

void SearchTests::completions()
{
    QFETCH(QString, source);
    QFETCH(QString, group);
    QFETCH(QStringList, labels);
    QFETCH(QStringList, inserts);
    QFETCH(QString, roles);
    const auto Result = Suggest(Example(source));
    QVERIFY(!Result.items_.isEmpty());
    QCOMPARE(Result.items_.first().group_, group);
    QStringList Labels, Inserts;
    for (const auto& Item : Result.items_) {
        Labels.append(Item.label_);
        Inserts.append(Item.insert_);
        QVERIFY(Item.highlight_.End() <= Item.label_.size());
        const auto Updated = Result.Apply(source, Item);
        QCOMPARE(Item.cursor_, Updated.size());
    }
    QCOMPARE(Labels, labels);
    QCOMPARE(Inserts, inserts);
    QuerySyntax Syntax;
    const auto Q = Syntax.Update(source, 0, false, Result.Selectable());
    QString Seen;
    for (const auto& S : Q.spans_)
        Seen += QString(S.range_.length_, S.error_ ? 'K' : QString("vkno")[int(S.role_)]);
    QCOMPARE(Seen, roles);
    const auto& First = Result.items_.first();
    if (source == "2026 e") {
        QCOMPARE(First.description_, "확장자  ·  ext:pdf;docx");
        QCOMPARE(First.badge_, "조건");
        QVERIFY(First.keep_);
        QCOMPARE(Result.Apply(source, Result.items_[2]), labels[2]);
    } else if (source == "ㅅㅇㄱㅎ") {
        QCOMPARE(First.label_.mid(First.highlight_.start_, First.highlight_.length_), "사업계획");
        QVERIFY(First.jumpPath_.endsWith(First.label_));
    } else if (source == "2026 dc:") {
        QVERIFY(First.disabled_);
        QCOMPARE(First.description_, "만든 · 연 날짜는 색인에 없습니다 — dm: (수정한 날짜)");
        QVERIFY(!Q.Valid());
    } else if (source == "2026 ") {
        QCOMPARE(Result.Apply(source, First), "2026 2026 사업계획");
        QCOMPARE(Result.Apply(source, Result.items_[3]), inserts[3]);
    } else if (source == "tag.photo.camera:") QCOMPARE(First.description_, "카메라");
}

void SearchTests::countPlan()
{
    auto In = Example("2026 ext:pdf;");
    In.generation_ = 14;
    In.scope_ = "D:/";
    const auto Plan = Suggest(In).counts_;
    QCOMPARE(Plan.candidates_.size(), 7);
    QCOMPARE(Plan.generation_, 14);
    QCOMPARE(Plan.scope_, "D:/");
    QCOMPARE(Plan.method_, CountPlan::Method::Totals);
    QCOMPARE(Plan.Limit, 1);
    const auto Requests = Plan.Requests();
    QCOMPARE(Requests.size(), 7);
    for (const auto& R : Requests) {
        QCOMPARE(R.limit_, 1);
        QCOMPARE(R.scope_, "D:/");
        QCOMPARE(R.match_, "everything");
    }
    QCOMPARE(Plan.DelayMs, 100);
    QCOMPARE(Plan.candidates_.first().query_.expression_, "2026 ext:pdf;jpg");
    const QList<int> Expected{9,9,9,8,8,7,7};
    for (const auto& C : Plan.candidates_) {
        const index::SearchExpression Match(C.query_.expression_, true);
        QCOMPARE(std::count_if(In.rows_.begin(), In.rows_.end(), [&](const auto& R) {
            return Match.Matches(FileName(R.path_), R);
        }), Expected[C.item_]);
    }
    In.hideInaccessible_ = true;
    QCOMPARE(Suggest(In).counts_.method_, CountPlan::Method::VisibleRows);
    QVERIFY(Suggest(In).counts_.Requests().isEmpty());
    In.source_ = "ext:flac artist:";
    auto Stream = Suggest(In).counts_;
    QCOMPARE(Stream.method_, CountPlan::Method::MediaStream);
    QCOMPARE(Stream.stream_.expression_, "ext:flac");
    QCOMPARE(Stream.candidates_.size(), 2);
    QCOMPARE(Stream.Requests().size(), 1);
    QCOMPARE(Stream.Requests().first().match_, "props");
    QCOMPARE(Stream.Requests().first().text_, "ext:flac");
    QVERIFY(Stream.visibleOnly_);
    QCOMPARE(Stream.BudgetMs, 1500);
    QCOMPARE(Stream.Display(2, false), "2+개");
    QCOMPARE(Stream.Display(2, true), "2개");
    In.showCounts_ = false;
    QVERIFY(Suggest(In).counts_.candidates_.isEmpty());
    In.source_ = "ext:zz";
    In.history_.Record("ext:zzz", SearchHistory::Event::Opened);
    QCOMPARE(Suggest(In).items_.first().insert_, "ext:zzz");
    In.source_ = "tag:";
    QVERIFY(!Suggest(In).Selectable());
    In.fields_.clear();
    In.source_ = "tag.photo.l";
    QCOMPARE(Suggest(In).items_.first().insert_, "tag.photo.lens:");
}

void SearchTests::midToken()
{
    auto In = Example("2026 !ext:pdX dm:today");
    In.cursor_ = 12;
    auto Out = Suggest(In);
    QVERIFY(!Out.items_.isEmpty());
    QCOMPARE(Out.Apply(In.source_, Out.items_.first()), "2026 !ext:pdf dm:today");
    QCOMPARE(Out.items_.first().cursor_, 13);
    In = Example("path:\"D:\\Projects\\HyperCommander\\설계 문\" ext:pdf");
    In.cursor_ = In.source_.indexOf("문");
    Out = Suggest(In);
    QVERIFY(!Out.items_.isEmpty());
    QCOMPARE(Out.Apply(In.source_, Out.items_.first()), "path:\"D:\\Projects\\HyperCommander\\설계 문서\" ext:pdf");
    In.composing_ = true;
    QVERIFY(Suggest(In).items_.isEmpty());
    In = Example("ㅅㅇㄱㅎ");
    In.options_ = index::DisableInitials;
    QVERIFY(Suggest(In).items_.isEmpty());
    In = Example("ext:pdf,j");
    QCOMPARE(Suggest(In).items_.first().insert_, "ext:pdf,jpg");
    In = Example("attrib:h");
    QCOMPARE(Suggest(In).items_.first().insert_, "attrib:hr ");
    In = Example("size:>");
    QCOMPARE(Suggest(In).items_.first().insert_, "size:>1mb ");
    In = Example("size:1mb");
    const auto RangeItem = Suggest(In).items_.first();
    QCOMPARE(RangeItem.label_, "size:1mb..16mb");
    QCOMPARE(RangeItem.insert_, "size:1mb..16mb ");
    QVERIFY(ParseQuery(RangeItem.insert_).Valid());
    QVERIFY(!Suggest(Example("attrib:x")).Selectable());
    In = Example("rating:");
    QCOMPARE(Suggest(In).items_.first().insert_, "rating:>=4 ");
}
