#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "core/searchText.hpp"
#include "runtime/countRequests.hpp"
#include "runtime/tagSearch.hpp"
#include "widgets/queryCompleter.hpp"
#include "widgets/queryEdit.hpp"

using namespace hc;
using namespace hc::search;
using State = IndexSession::State;

void WindowTests::verifyTags(const QString& Pipe, const QString& Root)
{
    using namespace index;
    const auto Lookup = OpenTagReader(Pipe,{},{});
    const auto Native = NativeIndex(Pipe);
    const IndexClient Client(Pipe);
    for (const auto& Source : QStringList{R"(artist:"현장 팀")", R"(tag.artist:="공유 음악단")",
        "ext:flac artist:현장 album:워크숍 year:>=2026", "ext:mp3 artist:현장",
        R"(tag.photo.camera:"Sony A7 IV")", "tag.photo.camera:Galaxy", "title:배경", "year:>2025",
        "rating:>=4", "tag.photo.taken:>=2026-01-01", "tag.video.codec:HEVC"}) {
        const auto Q = ParseQuery(Source);
        QVERIFY2(Q.Valid(),qPrintable(Source));
        const auto Filter = TagExpression::Parse(Source);
        QCOMPARE(Q.expression_,Filter.names_);
        // HC의 페이지 축소 방식과 HyperSearch의 빈 슬롯 보존 방식을 같은 루트에서 대조한다.
        IndexClient::Connection Connection;
        SearchRequest Request{Filter.names_,"props",{},0,64};
        QSet<QString> Expected, Actual;
        for (;;) {
            auto Result = TagSearchFilter{Filter,Lookup}.Read(Connection,Request,{},Client);
            QVERIFY(Result.page_);
            auto& Page = *Result.page_;
            for (const auto& Row : Page.rows_) Expected.insert(Row.path_);
            if (!Page.approximate_) break;
            QVERIFY(Page.total_ > Request.offset_);
            Request.offset_ = quint32(Page.total_);
            Request.revision_ = Page.revision_;
        }
        IndexSession Session(Native);
        SearchInput Input{Q};
        Input.limit_ = 2;
        Session.Search(Input,0);
        for (;;) {
            QTRY_COMPARE_WITH_TIMEOUT(Session.Status(),State::Results,8000);
            if (Session.Cache().Complete()) break;
            Session.Next();
        }
        for (const auto& Row : Session.Cache().Rows()) {
            QVERIFY(Row.path_.startsWith(Root+'/'));
            Actual.insert(Row.path_);
        }
        qInfo() << "HC/HyperSearch" << Source << Expected.size() << Actual.size();
        QCOMPARE(Actual,Expected);
        QCOMPARE(Session.Cache().Total(),quint64(Expected.size()));
        if (Source.startsWith("ext:mp3")) QVERIFY(Actual.empty());
        else QVERIFY2(!Actual.isEmpty(),qPrintable(Source));
    }
}

void WindowTests::tagMany()
{
    using namespace index;
    if (qEnvironmentVariableIsEmpty("HC_SRH_MEDIA")) QSKIP("Requires the isolated tag fixture runtime");
    QTemporaryDir Temp;
    QVERIFY(Temp.isValid());
    const auto Root = Temp.filePath("songs");
    QVERIFY(QDir().mkpath(Root));
    const auto Sample = QCoreApplication::applicationDirPath()+"/tag-data/core/sample.mp3";
    for (int I = 0; I < 70; ++I) QVERIFY(QFile::copy(Sample,Root+'/'+QString::number(I)+".mp3"));
    const auto Pipe = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QProcess Daemon;
    Daemon.start(QCoreApplication::applicationDirPath()+"/hc-indexd.exe",
        {"user","--root",Root,"--pipe",Pipe,"--data",Temp.filePath("index"),"--config",Temp.filePath("user.json")});
    QVERIFY(Daemon.waitForStarted());
    IndexClient Client(Pipe);
    const auto Close = qScopeGuard([&] {
        Client.Request(Message::Shutdown,{},3000);
        if (Daemon.state() != QProcess::NotRunning) Daemon.waitForFinished(5000);
    });
    const auto Ready = [&] {
        const auto Stats = QJsonDocument::fromJson(Client.Request(Message::Stats,{},500).value_or(QByteArray{})).object();
        return Stats["volumes"].toArray().at(0).toObject()["state"] == "ready";
    };
    QTRY_VERIFY_WITH_TIMEOUT(Ready(),20000);
    const auto Native = NativeIndex(Pipe);
    IndexSession Session(Native);
    SearchInput Input{ParseQuery("artist:=First")};
    Input.limit_ = 64;
    Session.Search(Input,0);
    QTRY_COMPARE_WITH_TIMEOUT(Session.Status(),State::Results,10000);
    for (int Page = 1; Page <= 2; ++Page) {
        QCOMPARE(Session.Cache().Received(),quint32(Page * meta::limits::Files));
        Session.Next();
        QTRY_COMPARE_WITH_TIMEOUT(Session.Status(),State::Results,10000);
    }
    QVERIFY(Session.Cache().Complete());
    QCOMPARE(Session.Cache().Total(),70u);
    Input.query_ = ParseQuery("artist:missing");
    Session.Search(Input,0);
    QTRY_VERIFY_WITH_TIMEOUT(Session.Cache().Complete(),10000);
    QCOMPARE(Session.Cache().Received(),70u);
    QCOMPARE(Session.Cache().Total(),0u);

    CountRequests Counts(Native);
    QSignalSpy Totals(&Counts,&CountRequests::counted);
    Input.query_ = ParseQuery("title:synthetic");
    Input.field_ = "tag.artist";
    Counts.Start({},Input);
    QTRY_VERIFY_WITH_TIMEOUT(Totals.size() >= 2 && Totals.last()[2].toString() == "70개",3500);
    QCOMPARE(Totals.first()[2].toString(),"32+개");

    // 후보를 받은 직후 지워지거나 독점 잠금된 파일은 이전 속성으로 되살리지 않는다.
    IndexClient::Connection Connection;
    auto Result = ReadIndexPage(Connection,SearchRequest{"","props",{},0,10},{},Client);
    QVERIFY(Result.page_ && Result.page_->rows_.size()==10);
    auto& Page = *Result.page_;
    QVERIFY(QFile::remove(Page.rows_[0].path_));
    const auto Handle = CreateFileW(reinterpret_cast<LPCWSTR>(Page.rows_[1].path_.utf16()),GENERIC_READ,0,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    QVERIFY(Handle != INVALID_HANDLE_VALUE);
    const auto Unlock = qScopeGuard([Handle] { CloseHandle(Handle); });
    const TagSearchFilter Check{TagExpression::Parse("artist:=First"), OpenTagReader(Pipe,{},{})};
    QVERIFY(Check.Apply(Page,{},true));
    QVERIFY(Page.rows_[0].path_.isEmpty() && Page.rows_[1].path_.isEmpty());
    QCOMPARE(std::count_if(Page.rows_.cbegin(),Page.rows_.cend(),[](const auto& Row) { return !Row.path_.isEmpty(); }),8);
    qInfo() << "native candidates 70, 32+ / 70, deleted and locked 2";
}

void WindowTests::tagPages()
{
    using namespace index;
    auto Calls = std::make_shared<std::atomic_int>();
    IndexSession Session([Calls] {
        return [Calls](Operation,const SearchInput& Input,ResultCache::Ticket Ticket,std::stop_token Stop) {
            ++*Calls;
            IndexReply Reply;
            Reply.caps_ = SearchCapabilities{QueryOptions,false,true,propsWire::Features};
            SearchPage Page{132,{},18};
            for (quint32 I = Ticket.offset_; I < Ticket.offset_ + Ticket.limit_; ++I)
                Page.rows_.append(SearchRow{"D:/"+QString::number(I)+".mp3"});
            const TagLookup Lookup = [](const QStringList& Paths,const QStringList& Fields,std::stop_token) {
                QList<meta::ReadResult> Rows;
                if (Fields != QStringList{"tag.artist"}) return Rows;
                for (const auto& Path : Paths) {
                    const auto N = QFileInfo(Path).baseName().toInt();
                    meta::ReadResult Value;
                    Value.key_.path_ = N == 19 ? "D:/different.mp3" : Path;
                    Value.state_ = N == 20 ? meta::ReadState::Denied : N == 21 ? meta::ReadState::Miss : meta::ReadState::Hit;
                    Value.fields_["tag.artist"].append(meta::TagValue{QString(N == 0 || N == 131 || (N >= 19 && N <= 22) ? "yes" : "no")});
                    Value.fields_["tag.artist"].last().truncated_ = N == 22;
                    Rows.append(Value);
                }
                return Rows;
            };
            if (TagSearchFilter{Input.query_.tags_,Lookup}.Apply(Page,Stop,true)) Reply.page_ = Page;
            return Reply;
        };
    });
    SearchInput Input{ParseQuery("artist:yes")};
    Input.limit_ = 33;
    Session.Search(Input,0);
    QTRY_COMPARE(Session.Status(),State::Results);
    QCOMPARE(Session.Cache().Total(),1u);
    Session.Next();
    QTRY_VERIFY(Session.Cache().Complete());
    QCOMPARE(Session.Cache().Total(),2u);
    QCOMPARE(Session.Cache().Received(),132u);
    QCOMPARE(Calls->load(),4);
    QCOMPARE(Session.Cache().Rows().last().path_,"D:/131.mp3");
    QVERIFY(Session.Capabilities()->service_ && Session.TagsAvailable());
}

void WindowTests::tagCounts()
{
    auto Opens = std::make_shared<std::atomic_int>();
    auto Stops = std::make_shared<std::atomic_int>();
    CountRequests Counts([=] {
        ++*Opens;
        return [=](Operation Action,const SearchInput& Input,ResultCache::Ticket Ticket,std::stop_token Stop) {
            IndexReply Reply;
            if (Action != Operation::Values || !Input.hide_ || Input.field_ != "tag.artist") return Reply;
            if (Ticket.offset_ && Ticket.generation_ != 1) {
                while (!Stop.stop_requested()) QThread::msleep(5);
                ++*Stops;
                return Reply;
            }
            index::SearchPage Page{Ticket.offset_ ? 33u : 32u,{},9};
            Page.approximate_ = !Ticket.offset_;
            const meta::TagValue A{QString(Ticket.offset_ ? "팀" : "현장 팀")};
            auto Truncated = meta::TagValue{QString("잘림")};
            Truncated.truncated_ = true;
            for (int I = 0; I < (Ticket.offset_ ? 1 : 32); ++I) {
                Page.rows_.append(index::SearchRow{QString::number(I)});
                if (I != 2) Reply.values_.append(QList<meta::TagValue>{A,A,Truncated});
            }
            Reply.page_ = Page;
            return Reply;
        };
    });
    SearchInput Input{ParseQuery("")};
    Input.field_ = "tag.artist";
    CountPlan Plan;
    Plan.generation_ = 1;
    QSignalSpy Values(&Counts,&CountRequests::valuesReady);
    QSignalSpy Totals(&Counts,&CountRequests::counted);
    Counts.Start(Plan,Input);
    QTRY_COMPARE(Totals.size(),3);
    QCOMPARE(Opens->load(),1);
    QCOMPARE(Totals[0][2].toString(),"31+개");
    QCOMPARE(Totals[1][2].toString(),"32개");
    QCOMPARE(Totals[2][2].toString(),"31개");
    QCOMPARE(Values.last()[1].toStringList().size(),2);
    QElapsedTimer Timer;
    Timer.start();
    ++Plan.generation_;
    Counts.Start(Plan,Input);
    QTRY_COMPARE(Totals.size(),4);
    QTRY_COMPARE_WITH_TIMEOUT(Stops->load(),1,3000);
    QVERIFY(Timer.elapsed() >= CountPlan::BudgetMs);
    QCOMPARE(Totals.last()[2].toString(),"31+개");
    ++Plan.generation_;
    Counts.Start(Plan,Input);
    QTRY_COMPARE(Totals.size(),5);
    Counts.Cancel();
    QTRY_COMPARE_WITH_TIMEOUT(Stops->load(),2,750);
    QCOMPARE(Totals.size(),5);

    CountRequests Years([] {
        return [](Operation,const SearchInput&,ResultCache::Ticket Ticket,std::stop_token) {
            IndexReply Reply;
            index::SearchPage Page{Ticket.offset_ ? 10u : 8u,{},11};
            Page.approximate_ = !Ticket.offset_;
            for (int I = int(Ticket.offset_); I < int(Page.total_); ++I) {
                Page.rows_.append(index::SearchRow{QString::number(I)});
                Reply.values_.append(QList<meta::TagValue>{meta::TagValue{qint64(2017+I)}});
            }
            Reply.page_ = Page;
            return Reply;
        };
    });
    QSignalSpy Sorted(&Years,&CountRequests::valuesReady);
    QSignalSpy Numbers(&Years,&CountRequests::counted);
    Input.field_ = "tag.year";
    Years.Start({},Input);
    QTRY_COMPARE(Numbers.size(),14);
    QCOMPARE(Sorted.last()[1].toStringList(),QStringList({"2026","2025","2024","2023","2022","2021","2020"}));
    QCOMPARE(Numbers[0][2].toString(),"1+개");
    QCOMPARE(Numbers[7][2].toString(),"1개");
}

void WindowTests::tagCapabilities()
{
    for (const int Bit : {index::propsWire::Page,index::propsWire::Search,index::propsWire::Query}) {
        WindowFixture Fixture;
        auto Services = Fixture.Services();
        Services.open_ = [Open = Services.open_,Bit] {
            return [Read = Open(),Bit](Operation Op,const SearchInput& Input,ResultCache::Ticket Ticket,std::stop_token Stop) {
                auto Reply = Read(Op,Input,Ticket,Stop);
                Reply.caps_ = index::SearchCapabilities{index::QueryOptions,true,false,index::propsWire::Features & ~Bit};
                return Reply;
            };
        };
        SearchWindow Window(Services);
        Window.Present({Launch::Action::Show,""});
        QTRY_COMPARE(Window.Session()->Status(),State::Results);
        auto* Edit = Window.findChild<SearchQueryEdit*>();
        auto* Popup = Window.findChild<QueryCompleter*>();
        const auto Reads = Fixture.reads_->load();
        Edit->setFocus();
        QInputMethodEvent Event;
        Event.setCommitString("artist:");
        QApplication::sendEvent(Edit,&Event);
        QTRY_VERIFY(!Popup->Items().empty());
        QVERIFY(Popup->Items().first().disabled_);
        QCOMPARE(Popup->Items().first().description_,text::TagUnsupported);
        QTest::keyClicks(Edit,"test");
        QTest::keyClick(Edit,Qt::Key_Return);
        QTRY_COMPARE(Window.Session()->Status(),State::Syntax);
        QCOMPARE(Window.findChild<QWidget*>("conditions")->toolTip(),"색인기가 미디어 태그 검색을 지원하지 않습니다");
        QTest::qWait(250);
        QCOMPARE(Fixture.reads_->load(),Reads);
    }
}
