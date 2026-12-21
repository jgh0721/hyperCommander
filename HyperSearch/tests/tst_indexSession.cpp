#include "stdafx.h"
#include "windowFixture.hpp"

using namespace hc;
using namespace hc::search;
using State = IndexSession::State;

void WindowTests::generations()
{
    auto Started = std::make_shared<std::atomic_int>();
    auto Stopped = std::make_shared<std::atomic_int>();
    IndexSession Session([=] {
        return [=](Operation, const SearchInput& Input, ResultCache::Ticket Ticket, std::stop_token Stop) {
            ++*Started;
            if (Input.query_.source_ == "slow") {
                while (!Stop.stop_requested()) QThread::msleep(2);
                ++*Stopped;
            }
            IndexReply Reply;
            Reply.page_ = index::SearchPage{2,{{Input.query_.source_,0,0,0}},Ticket.offset_ ? 2u : 1u};
            return Reply;
        };
    });
    Session.Search({ParseQuery("slow")},0);
    QTRY_COMPARE(Started->load(),1);
    Session.Search({ParseQuery("new")},0);
    QTRY_COMPARE(Stopped->load(),1);
    QTRY_COMPARE(Session.Status(),State::Results);
    QCOMPARE(Session.Cache().Rows().first().path_,"new");
    Session.Next();
    QTRY_COMPARE(Session.Status(),State::Failed);
    QCOMPARE(Session.Cache().Received(),1u);
    QVERIFY(!Session.CanFallback());
    Session.Cancel();
    QCOMPARE(Session.Status(),State::Idle);

    WindowFixture Fixture;
    IndexSession Changed(Fixture.Services().open_);
    Changed.Search({ParseQuery("2026")},0);
    QTRY_COMPARE(Changed.Status(),State::Results);
    const auto Count = Changed.Cache().Rows().size();
    QVERIFY(Count > 0);
    ++*Fixture.publication_;
    Changed.CheckPublication();
    QTest::qWait(50);
    QCOMPARE(Changed.Status(),State::Results);
    Changed.SetVisible(true);
    Changed.CheckPublication();
    QTRY_COMPARE(Changed.Status(),State::Changed);
    QCOMPARE(Changed.Cache().Rows().size(),Count);
    QVERIFY(Changed.Cache().Stale());
    Changed.Retry();
    QTRY_COMPARE(Changed.Status(),State::Results);
}

void WindowTests::retry()
{
    WindowFixture Fixture;
    IndexSession Session(Fixture.Services("state-service").open_);
    QList<int> Seconds;
    connect(&Session,&IndexSession::changed,this,[&] {
        if (Session.Status() == State::Retry) Seconds << Session.Seconds();
    });
    QElapsedTimer Time;
    Time.start();
    Session.Search({ParseQuery("2026")},0);
    QTRY_COMPARE_WITH_TIMEOUT(Session.Status(),State::Failed,10000);
    QCOMPARE(Seconds,QList<int>({1,2,4}));
    QVERIFY(Time.elapsed() >= 6500);
    QCOMPARE(Fixture.reads_->load(),4);
    QVERIFY(!Session.CanFallback());
}

void WindowTests::restricted()
{
    IndexSession Session([] {
        return [](Operation Action,const SearchInput& Input,ResultCache::Ticket,std::stop_token) {
            IndexReply Reply;
            if (Action == Operation::Everything) Reply.page_ = index::SearchPage{};
            else Reply.error_ = Input.query_.source_ == "denied" ? IndexReply::Error::Rejected : IndexReply::Error::Disconnected;
            return Reply;
        };
    });
    for (const auto* Text : {"artist:현장","content:색인","denied","ㅅㅇㄱㅎ","2026"}) {
        SearchInput Input{ParseQuery(Text)};
        Input.allowFallback_ = true;
        Session.Search(Input,0);
        QTRY_VERIFY(Session.Status() == State::Retry || Session.Status() == State::Failed);
        QCOMPARE(Session.CanFallback(),Input.query_.source_ == "2026");
        Session.Fallback();
    }
    QTRY_COMPARE(Session.Status(),State::Results);
    QVERIFY(Session.Everything());
}
