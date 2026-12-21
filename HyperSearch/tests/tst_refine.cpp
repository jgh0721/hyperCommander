#include "stdafx.h"
#include "searchFixture.hpp"

/// 모듈
#include "core/refineStack.hpp"

using namespace hc;
using namespace hc::search;

void SearchTests::refine()
{
    auto Rows = Example({}).rows_;
    const index::SearchExpression Base("2026", true);
    Rows.removeIf([&](const auto& Row) { return !Base.Matches(FileName(Row.path_), Row); });
    RefineStack Stack(ParseQuery("2026"));
    Stack.Open();
    QCOMPARE(Stack.Plan(Rows, true).rows_.size(), 24);
    Stack.Edit("보고");
    QCOMPARE(Stack.Plan(Rows, true).rows_.size(), 2);
    QVERIFY(!Stack.Backspace());
    Stack.Edit("보고서");
    QVERIFY(Stack.Push());
    Stack.Edit("하반기");
    QVERIFY(Stack.Push());
    const auto Local = Stack.Plan(Rows, true);
    QCOMPARE(Local.action_, RefinePlan::Action::Filter);
    QCOMPARE(Local.counts_, QList<qsizetype>({24,2,1}));
    QCOMPARE(FileName(Rows[Local.rows_[0]].path_), "2026 하반기 보고서.pdf");
    const auto Remote = Stack.Plan(Rows, false);
    QCOMPARE(Remote.action_, RefinePlan::Action::Requery);
    QCOMPARE(Remote.query_.expression_, "2026 보고서 하반기");
    Stack.ReturnTo(1);
    QCOMPARE(Stack.Plan(Rows, true).rows_.size(), 2);
    QVERIFY(Stack.Backspace());
    QCOMPARE(Stack.Plan(Rows, true).rows_.size(), 24);
    Stack.Edit("dc:today");
    QVERIFY(!Stack.Push());
    QVERIFY(!Stack.Plan(Rows, true).error_.message_.isEmpty());
    Stack.Close();
    QVERIFY(!Stack.IsOpen());
    QVERIFY(Stack.Editing().isEmpty());
}

void SearchTests::combined()
{
    using Action = RefinePlan::Action;
    const auto Rows = Example({}).rows_;
    for (quint32 Flags = 0; Flags <= index::QueryOptions; ++Flags) {
        const QString Source = Flags & index::MatchRegex ? "202[56]" : "2026|2025";
        RefineStack Stack(ParseQuery(Source, Flags));
        Stack.Open();
        Stack.Edit("ext:pdf|ext:docx");
        const auto Plan = Stack.Plan(Rows, false);
        QCOMPARE(Plan.action_, Action::Requery);
        QCOMPARE(Plan.query_.options_, 0);
        const index::SearchExpression Left(Source, true, {}, Flags), Right("ext:pdf|ext:docx", true);
        const index::SearchExpression Combined(Plan.query_.expression_, true);
        for (const auto& Row : Rows) {
            const auto Name = FileName(Row.path_);
            QCOMPARE(Combined.Matches(Name, Row), Left.Matches(Name, Row) && Right.Matches(Name, Row));
        }
    }
    const auto Try = [&](Query Base, const QString& Step) {
        RefineStack Stack(Base);
        Stack.Open();
        Stack.Edit(Step);
        return Stack.Plan(Rows, false);
    };
    QCOMPARE(Try(ParseQuery("content:색인 서비스"), "ext:pdf").action_, Action::FilterAndFetch);
    QCOMPARE(Try(ParseQuery("ㄱ가", index::DisableInitials), "ext:pdf").action_, Action::FilterAndFetch);
    QCOMPARE(Try(ParseQuery(QString(4095,'a')), "aa").action_, Action::FilterAndFetch);
    QCOMPARE(Try(ParseQuery(QString("a ").repeated(512)), "aa").action_, Action::FilterAndFetch);
    QCOMPARE(Try(ParseQuery(QString("a|").repeated(63) + "a"), "a|b").action_, Action::FilterAndFetch);
    QCOMPARE(Try(ParseQuery("a"), QString(32,'<') + "b" + QString(32,'>')).action_, Action::FilterAndFetch);
    QCOMPARE(Try(ParseQuery("artist:현장"), "ext:flac year:2026").error_.message_,
        "미디어 태그 조건은 검색어에만 쓸 수 있습니다");
    const auto Media = Try(ParseQuery("artist:현장"), "ext:flac");
    QCOMPARE(Media.action_, Action::Requery);
    QCOMPARE(Media.query_.expression_, "ext:flac");
    QCOMPARE(Media.query_.tags_.terms_.size(), 1);
    QCOMPARE(Try(ParseQuery("artist:현장"), "a|b").action_, Action::FilterAndFetch);
}
