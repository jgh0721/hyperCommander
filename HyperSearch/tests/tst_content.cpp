#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "runtime/snippetRequests.hpp"
#include "widgets/resultView.hpp"
#include "widgets/queryEdit.hpp"
#include "core/searchText.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QToolButton>

using namespace hc;
using namespace hc::search;
using State = IndexSession::State;

void WindowTests::snippets()
{
    struct History {
        QMutex lock_;
        QList<index::SnippetRequest> requests_;
        std::atomic_int calls_ = 0, cancelled_ = 0;
        std::atomic<index::SnippetStatus> status_ = index::SnippetStatus::Ok;
        std::atomic_bool pause_ = false;
    };
    auto H = std::make_shared<History>();
    SnippetRequests Requests([H] {
        return [H](Operation Op,const SearchInput& Input,ResultCache::Ticket,std::stop_token Stop) {
            IndexReply Reply;
            if (Op != Operation::Snippets) return Reply;
            {
                QMutexLocker Lock(&H->lock_);
                H->requests_ << Input.snippet_;
            }
            ++H->calls_;
            while (H->pause_ && !Stop.stop_requested()) QThread::msleep(1);
            if (Stop.stop_requested()) ++H->cancelled_;
            Reply.snippets_.status_ = H->status_;
            for (const auto& File : Input.snippet_.files_) {
                if (File.modified_ == 3) Reply.snippets_.page_.rows_.append(index::SnippetRow{});
                else Reply.snippets_.page_.rows_.append({Input.snippet_.phrase_,1,0,2});
            }
            return Reply;
        };
    });
    QList<index::SearchRow> Rows;
    for (int I = 0; I < 300; ++I) Rows.append({QString("C:/%1.txt").arg(I),10,2});
    auto Query = ParseQuery("색인 서비스",0,true);
    const auto Show = [&](int First,int Last,bool Available = true) { Requests.Visible(Query,Rows,First,Last,Available); };
    Show(0,19);
    QTest::qWait(40);
    Show(240,290);
    Show(100,229);
    QElapsedTimer Timer;
    Timer.start();
    QVERIFY(Requests.At(100).text_.isEmpty());
    QTest::qWait(70);
    QCOMPARE(H->calls_.load(),0);
    QTRY_COMPARE(Requests.At(229).hits_,1u);
    QVERIFY(Timer.elapsed() >= 100);
    QCOMPARE(H->calls_.load(),3);
    {
        QMutexLocker Lock(&H->lock_);
        int Row = 100;
        for (const auto& Page : H->requests_) {
            QCOMPARE(Page.files_.size(),Row == 228 ? 2 : 64);
            for (const auto& File : Page.files_) QCOMPARE(File.path_,Rows[Row++].path_);
        }
        QCOMPARE(Row,230);
    }
    Show(-1,-1);
    Show(103,109);
    QCOMPARE(Requests.At(109).hits_,1u);
    Rows[109].modified_ = 3;
    Show(103,109);
    QTRY_COMPARE(Requests.At(109).text_,text::NoSnippet);
    QCOMPARE(H->calls_.load(),4);
    H->pause_ = true;
    Show(270,279);
    QTRY_COMPARE(H->calls_.load(),5);
    Show(103,109);
    QTRY_COMPARE(H->cancelled_.load(),1);
    QCOMPARE(Requests.At(103).text_,Query.expression_);
    Query.options_ = index::MatchCase;
    Show(103,109);
    QTRY_COMPARE(H->calls_.load(),6);
    Query = ParseQuery("다른 문구",0,true);
    Show(103,109);
    QTRY_COMPARE(H->cancelled_.load(),2);
    H->pause_ = false;
    QTRY_COMPARE(Requests.At(103).text_,Query.expression_);
    QCOMPARE(H->calls_.load(),7);
    Show(0,4,false);
    QCOMPARE(Requests.At(0).text_,QString("발췌 미지원"));
    QCOMPARE(Requests.At(0).hits_,0u);
    H->status_ = index::SnippetStatus::Denied;
    Show(0,4);
    QTRY_COMPARE(Requests.At(0).text_,QString("발췌 불가"));
    QCOMPARE(H->calls_.load(),8);
    H->status_ = index::SnippetStatus::Ok;
    Show(1,4);
    Show(0,4);
    QTRY_COMPARE(Requests.At(0).hits_,1u);
    QCOMPARE(H->calls_.load(),9);
    H->pause_ = true;
    Show(10,12);
    QTRY_COMPARE(H->calls_.load(),10);
    Query = ParseQuery("이름");
    Show(10,12);
    QTRY_COMPARE(H->cancelled_.load(),3);
    QVERIFY(Requests.At(10).text_.isEmpty());
}

void WindowTests::contentModes()
{
    auto Input = Example("content:색인");
    Input.forced_ = true;
    const auto Choices = Suggest(Input);
    QVERIFY(!Choices.items_.isEmpty());
    QCOMPARE(Choices.items_.first().group_,text::Content);
    QCOMPARE(Choices.items_.first().badge_,text::Mode);
    QCOMPARE(Choices.items_.first().description_,text::Phrase);
    for (const QString Mode : {"service","disabled","building","partial","unsupported","ready"}) {
        WindowFixture Fixture;
        auto Services = Fixture.Services();
        auto Sent = std::make_shared<std::atomic_int>();
        auto Batch = std::make_shared<index::SnippetRequest>();
        Services.open_ = [=] {
            return [=](Operation Op,const SearchInput& In,ResultCache::Ticket Ticket,std::stop_token) {
                IndexReply Reply;
                Reply.caps_ = index::SearchCapabilities{index::QueryOptions,Mode != "unsupported",Mode == "service",15};
                Reply.stats_ = {{"content",QJsonObject{{"state",Mode},{"volumes",QJsonArray{
                    QJsonObject{{"root","D:/"},{"state","building"}}}}}}};
                if (Mode == "partial")
                    Reply.stats_["content"] = QJsonObject{{"state","building"},{"volumes",QJsonArray{
                        QJsonObject{{"root","D:/"},{"state","ready"}}, QJsonObject{{"root","I:/"},{"state","building"}}}}};
                if (Op == Operation::Snippets) {
                    Reply.snippets_.status_ = index::SnippetStatus::Ok;
                    for (const auto& File : In.snippet_.files_) Reply.snippets_.page_.rows_.append({"색인 서비스",2,0,6});
                    if (!Sent->load()) *Batch = In.snippet_;
                    ++*Sent;
                    return Reply;
                }
                if (In.query_.content_ && Mode != "ready" && Mode != "partial" && Mode != "unsupported") {
                    Reply.error_ = IndexReply::Error::Rejected;
                    return Reply;
                }
                QList<index::SearchRow> Rows;
                for (int I = 0; I < 120; ++I) Rows.append({QString("D:/%1.txt").arg(I),512,2});
                Reply.page_ = index::SearchPage{120,Rows.mid(Ticket.offset_,Ticket.limit_),1};
                return Reply;
            };
        };
        SearchWindow Window(Services);
        Window.Present({Launch::Action::Show,"content:\"색인 서비스\""});
        auto* View = Window.findChild<ResultView*>();
        auto* Model = View->Model();
        auto* Content = Window.findChild<QToolButton*>("content");
        auto* Banner = Window.findChild<QWidget*>("banner");
        auto* Settings = Window.findChild<QToolButton*>("notice");
        auto* Edit = Window.findChild<SearchQueryEdit*>();
        QTRY_VERIFY(Window.Session()->Status() != State::Reading);
        QCOMPARE(Model->Heading(1),QString("일치한 내용"));
        const QMap<QString,QString> Tips{{"case","대소문자 구분 (Alt+C)"},{"word","단어 단위 (Alt+W)"},
            {"path","경로까지 찾기 (Alt+P)"},{"regex","정규식 (Alt+R)"}};
        for (auto It = Tips.cbegin(); It != Tips.cend(); ++It) {
            auto* Button = Window.findChild<QToolButton*>(It.key());
            QVERIFY(Button && !Button->isEnabled());
            QCOMPARE(Button->toolTip(),It.value() + " · 내용 검색에서는 쓸 수 없음");
        }
        if (Mode == "service") {
            QVERIFY(!Content->isEnabled());
            QCOMPARE(Content->toolTip(),QString("파일 내용 (Alt+2) · 서비스 모드에서는 쓸 수 없음"));
            QCOMPARE(Banner->property("title").toString(),QString("서비스 모드에서는 내용 검색을 쓸 수 없습니다"));
            QVERIFY(!Settings->isVisible());
        } else if (Mode == "disabled") {
            QCOMPARE(Banner->property("title").toString(),QString("내용 색인이 꺼져 있습니다"));
            QCOMPARE(Settings->text(),text::ContentSettings);
            QSignalSpy Done(&Fixture.bridge_,&HcBridge::completed);
            Settings->click();
            QTRY_COMPARE(Done.size(),1);
        } else if (Mode == "building") {
            QCOMPARE(Banner->property("title").toString(),QString("아직 검색할 수 있는 내용 색인이 없습니다"));
            QVERIFY(Banner->toolTip().contains("D:"));
            QVERIFY(Settings->isVisible());
        } else if (Mode == "partial") {
            QCOMPARE(Window.Session()->Status(),State::Results);
            QCOMPARE(Model->rowCount(),120);
            QCOMPARE(Banner->property("title").toString(),QString("내용 색인이 준비된 볼륨만 검색했습니다"));
            QCOMPARE(Banner->property("message").toString(),QString("검색에서 제외됨 · I:"));
            QTRY_COMPARE(Model->Snippet(0).hits_,2u);
        } else if (Mode == "unsupported") {
            QTRY_COMPARE(Model->Snippet(0).text_,QString("발췌 미지원"));
            QCOMPARE(Sent->load(),0);
        } else {
            QTRY_COMPARE(Model->Snippet(0).hits_,2u);
            QCOMPARE(Sent->load(),1);
            auto* Grid = Window.findChild<fm::filelist::FileListView*>();
            const int Visible = (Grid->cellViewport()->height()+View->Pitch()-1)/View->Pitch();
            QCOMPARE(Batch->files_.size(),Visible);
            for (int I = 0; I < Visible; ++I) QCOMPARE(Batch->files_[I].path_,QString("D:/%1.txt").arg(I));
            QVERIFY(!Banner->property("message").toString().contains("문서"));
            QCOMPARE(View->findChild<QWidget*>("resultFooter")->accessibleName(),QString("내용 · 일치 120개 이름순"));
            QSignalSpy Sorted(View,&ResultView::sortRequested);
            QTest::mouseClick(Window.findChild<QWidget*>("resultHeader"),Qt::LeftButton,{},View->Header(1).center());
            QCOMPARE(Sorted.size(),0);
            QTest::keyClick(Edit,Qt::Key_1,Qt::AltModifier);
            QTRY_COMPARE(Window.Session()->Status(),State::Results);
            QCOMPARE(Window.Query(),QString("색인 서비스"));
            QCOMPARE(Model->Heading(1),QString("경로"));
            QTest::keyClick(Edit,Qt::Key_2,Qt::AltModifier);
            QTRY_COMPARE(Model->Heading(0,true),QString("이름 · 일치한 내용"));
            Window.findChild<QToolButton*>("name")->click();
            QTRY_COMPARE(Model->Heading(1),QString("경로"));
            Window.Present({Launch::Action::Show,"a content:검색"});
            QCOMPARE(Window.Session()->Status(),State::Syntax);
            QCOMPARE(Window.findChild<QWidget*>("conditions")->toolTip(),text::ContentPosition);
        }
        Window.hide();
    }
}
