#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "widgets/resultView.hpp"
#include "widgets/searchStyle.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QClipboard>
#include <QMenu>
#include <windows.h>
#include <psapi.h>

using namespace hc::search;
using State = IndexSession::State;

void WindowTests::capabilities()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    auto Online = std::make_shared<std::atomic_bool>(true);
    Services.open_ = [Online] {
        return [Online](Operation,const SearchInput&,ResultCache::Ticket,std::stop_token) {
            IndexReply Reply;
            if (!*Online) Reply.error_ = IndexReply::Error::Disconnected;
            else {
                Reply.caps_ = hc::index::SearchCapabilities{hc::index::MatchWord,true,false,15};
                Reply.stats_ = {{"volumes",QJsonArray{QJsonObject{{"root","H:/"},{"state","ready"}}}}};
                Reply.page_ = hc::index::SearchPage{0,{},1};
            }
            return Reply;
        };
    };
    {
        SearchWindow Window(Services);
        Window.Present({Launch::Action::Show,"2026"});
        QTRY_COMPARE(Window.Session()->Status(),State::Results);
        *Online = false;
        Window.Session()->Retry();
        QTRY_COMPARE(Window.Session()->Status(),State::Retry);
        QCOMPARE(Window.findChild<QToolButton*>("scope")->text(),QString("모든 볼륨 (H:)"));
        QVERIFY(Window.findChild<QWidget*>("status")->property("serviceError").toBool());
    }
    SearchSettings Restart(Fixture.dir_.filePath("HyperSearch.json"));
    Restart.Load();
    Services.settings_ = &Restart;
    SearchWindow Window(Services);
    Window.Present({Launch::Action::Show,"2026"});
    QTRY_COMPARE(Window.Session()->Status(),State::Retry);
    QVERIFY(Window.findChild<QToolButton*>("word")->isEnabled());
    QVERIFY(!Window.findChild<QToolButton*>("case")->isEnabled());
    QVERIFY(Window.findChild<QToolButton*>("case")->toolTip().contains("지원하지"));
    QCOMPARE(Window.findChild<QToolButton*>("scope")->text(),QString("모든 볼륨 (C: D: E:)"));
}

void WindowTests::matches()
{
    ResultCache Cache;
    ResultModel Model(Cache,this);
    Model.Sync(ParseQuery("2026 026 26"));
    const QList<Range> Hits{{0,4},{5,4}};
    QCOMPARE(Model.Matches("2026 2026",false),Hits);
    QVERIFY(Model.Matches("2026",true).empty());
    Model.Sync(ParseQuery("ㅅㅇㄱㅎ"));
    QCOMPARE(Model.Matches("사업계획서",false),QList<Range>({{0,4}}));
    Model.Sync(ParseQuery("ㅅㅇㄱㅎ",hc::index::DisableInitials));
    QVERIFY(Model.Matches("사업계획서",false).empty());
    Model.Sync(ParseQuery("Ab",hc::index::MatchCase));
    QCOMPARE(Model.Matches("Ab ab",false),QList<Range>({{0,2}}));
    Model.Sync(ParseQuery("!pdf path:work"));
    QVERIFY(Model.Matches("book.pdf",false).empty());
    QCOMPARE(Model.Matches("D:/Work",true),QList<Range>({{3,4}}));
}

void WindowTests::pages()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    struct Log {
        std::atomic_int active{0}, peak{0};
        QList<ResultCache::Ticket> tickets;
        QList<int> columns;
    };
    auto Calls = std::make_shared<Log>();
    Services.open_ = [Calls] {
        return [Calls](Operation Action,const SearchInput& Input,ResultCache::Ticket Ticket,std::stop_token) {
            IndexReply Reply;
            if (Action == Operation::Stats) return Reply;
            Calls->peak = std::max(Calls->peak.load(),++Calls->active);
            Calls->tickets.append(Ticket);
            Calls->columns.append(int(Input.sort_));
            hc::index::SearchPage Page{240,{},1};
            for (quint32 I = Ticket.offset_; I < std::min(240u,Ticket.offset_+60); ++I)
                Page.rows_.append({QString("D:/%1/same.txt").arg(I),Input.descending_ ? 240-I : I,0,0});
            Reply.page_ = Page;
            --Calls->active;
            return Reply;
        };
    };
    SearchWindow Window(Services);
    Window.Present({Launch::Action::Show,"same"});
    auto* View = Window.findChild<ResultView*>();
    auto* Grid = View->findChild<fm::filelist::FileListView*>();
    auto* Header = View->findChild<QWidget*>("resultHeader");
    QSignalSpy Range(Grid,&fm::filelist::FileListView::visibleRowsChanged);
    auto* Model = View->Model();
    QTRY_COMPARE(Model->rowCount(),60);
    QTest::qWait(60);
    QCOMPARE(Calls->tickets.size(),1);
    auto* Surface = Grid->cellViewport();
    QWheelEvent Wheel(QPointF(100,100),Surface->mapToGlobal(QPoint(100,100)),{},QPoint(0,-120),{},Qt::NoModifier,Qt::NoScrollPhase,false);
    QApplication::sendEvent(Surface,&Wheel);
    QTRY_VERIFY(Grid->scrollOffset() > 0);
    QVERIFY(!Range.isEmpty());
    for (int I = 1; I < 4; ++I) {
        QTest::keyClick(Grid->focusProxy(),Qt::Key_End);
        qInfo() << "end" << I << Grid->scrollOffset() << Grid->cursorRow() << View->Current() << int(Window.Session()->Status());
        QTRY_COMPARE(Model->rowCount(),60*(I+1));
        QCOMPARE(Calls->tickets[I].offset_,quint32(60*I));
        QCOMPARE(View->Current(),60*I-1);
        QCOMPARE(View->Selected(),QList<int>({60*I-1}));
        QCOMPARE(Model->index(View->Current(),1).data().toString(),QString("D:/%1").arg(60*I-1).replace('/','\\'));
    }
    QVERIFY(Window.Session()->Cache().Complete());
    for (int I = 0; I < 4; ++I) {
        QTest::mouseClick(Header,Qt::LeftButton,{},View->Header(I).center());
        QTRY_COMPARE(Window.Session()->Status(),State::Results);
        QCOMPARE(Calls->columns.last(),I);
        QCOMPARE(Calls->tickets.last().offset_,0u);
        QCOMPARE(Model->rowCount(),60);
        QCOMPARE(View->Current(),-1);
        QCOMPARE(Model->index(0,2).data().toString(),I == 0 ? "240 B" : "0 B");
    }
    QTest::mouseClick(Header,Qt::LeftButton,{},View->Header(4).center());
    QTest::qWait(40);
    QCOMPARE(Calls->tickets.size(),8);
    QCOMPARE(Calls->peak.load(),1);
}

void WindowTests::menus()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    QStringList Actions;
    Services.fileAction_ = [&](QString Id,QStringList) { Actions << Id; return true; };
    SearchWindow Window(Services);
    Window.Present({Launch::Action::Show,"2026"});
    auto* View = Window.findChild<ResultView*>();
    auto* Grid = View->findChild<fm::filelist::FileListView*>();
    auto* Surface = Grid->cellViewport();
    auto* Header = View->findChild<QWidget*>("resultHeader");
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    QTest::mouseDClick(Surface,Qt::LeftButton,{},QPoint(110,10));
    QTest::mouseClick(Surface,Qt::RightButton,Qt::ShiftModifier,QPoint(110,10));
    QCOMPARE(Actions,QStringList({"open","shell"}));
    QTest::mouseClick(Surface,Qt::RightButton,{},QPoint(110,10));
    auto* Menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    QVERIFY(Menu);
    auto* With = Menu->findChild<QAction*>("openWith");
    QVERIFY(With && With->isEnabled());
    With->trigger();
    QCOMPARE(Actions.last(),"openWith");
    QVERIFY(!Menu->findChild<QAction*>("cut"));
    Menu->close();
    QSignalSpy Delivered(&Fixture.bridge_,&HcBridge::completed);
    QTest::mouseDClick(Surface,Qt::LeftButton,{},QPoint(110,40));
    QTRY_COMPARE(Delivered.count(),1);
    QTest::mouseClick(Header,Qt::RightButton,{},View->Header(4).center());
    Menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    QVERIFY(Menu);
    QVERIFY(!Menu->findChild<QAction*>("headAsc")->isEnabled());
    QVERIFY(!Menu->findChild<QAction*>("headDesc")->isEnabled());
    QVERIFY(!Menu->findChild<QAction*>("column0")->isEnabled());
    Menu->findChild<QAction*>("column4")->trigger();
    Menu->close();
    QVERIFY(!View->Visible(4));
    const int Width = View->Header(0).width();
    const QPoint Edge(Width-1,10);
    QTest::mousePress(Header,Qt::LeftButton,{},Edge);
    QTest::mouseRelease(Header,Qt::LeftButton,{},Edge+QPoint(42,0));
    QCOMPARE(View->Header(0).width(),Width+42);
    SearchSettings Read(Fixture.dir_.filePath("HyperSearch.json"));
    Read.Load();
    const auto List = Read.Current().pages_["list"].toObject();
    QVERIFY(!List["visible"].toArray().at(4).toBool());
    QVERIFY(List["widths"].toArray().first().toInt() > 30);
    View->Fit(0);
    QVERIFY(View->Header(0).width() != Width+42);
    View->Fit(-1);
    View->ResetWidths();
    QCOMPARE(View->Header(0).width(),Width);
    // 실제 사용자 클립보드는 건드리지 않는다.
    if (QGuiApplication::platformName() == "offscreen") {
        View->Select(0);
        View->Select(2,Qt::ControlModifier);
        QTest::keyClick(Grid->focusProxy(),Qt::Key_C,Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->mimeData()->urls().size(),2);
        QTest::keyClick(Grid->focusProxy(),Qt::Key_C,Qt::ControlModifier|Qt::ShiftModifier);
        QCOMPARE(QApplication::clipboard()->text().split("\r\n").size(),2);
    }
}

void WindowTests::volume()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    auto Reads = std::make_shared<std::atomic_int>();
    Services.open_ = [Reads] {
        return [Reads](Operation Action,const SearchInput&,ResultCache::Ticket Ticket,std::stop_token) {
            IndexReply Reply;
            if (Action == Operation::Stats) return Reply;
            ++*Reads;
            hc::index::SearchPage Page{100000,{},1};
            for (quint32 I = Ticket.offset_; I < Ticket.offset_+1000; ++I)
                Page.rows_.append({QString("D:/sample/item.%1").arg(I),I,0,0});
            Reply.page_ = Page;
            return Reply;
        };
    };
    SearchWindow Window(Services);
    auto* View = Window.findChild<ResultView*>();
    auto* Grid = View->findChild<fm::filelist::FileListView*>();
    auto* Model = View->Model();
    int Icons = 0, Outside = 0;
    Model->icon_ = [&](QString Ext,bool,int) {
        ++Icons;
        const int Y = Ext.toInt()*View->Pitch()-Grid->scrollOffset();
        if (Y >= Grid->height() || Y+View->Pitch() <= 0) ++Outside;
        return QIcon{};
    };
    auto Working = [] {
        PROCESS_MEMORY_COUNTERS Memory{sizeof(PROCESS_MEMORY_COUNTERS)};
        GetProcessMemoryInfo(GetCurrentProcess(),&Memory,sizeof Memory);
        return qint64(Memory.WorkingSetSize);
    };
    const auto Before = Working();
    QElapsedTimer Timer;
    Timer.start();
    Window.Present({Launch::Action::Show,"item"});
    for (int Page = 1; Page <= 100; ++Page) {
        QVERIFY(QTest::qWaitFor([&] { return Model->rowCount() == Page*1000; },3000));
        QTest::keyClick(Grid->focusProxy(),Qt::Key_End);
    }
    QTRY_COMPARE(View->Current(),99999);
    Grid->grab();
    const auto Received = Timer.elapsed(), Delta = Working()-Before;
    Timer.restart();
    for (int I = 0; I < 20; ++I) {
        QTest::keyClick(Grid->focusProxy(),Qt::Key_Home);
        QTest::keyClick(Grid->focusProxy(),Qt::Key_End);
    }
    qInfo() << "100k ms" << Received << "working set delta bytes" << Delta << "20 round trips ms" << Timer.elapsed()
            << "pages" << Reads->load() << "icons" << Icons << "outside" << Outside;
    QCOMPARE(Reads->load(),100);
    QVERIFY(Icons > 0 && Icons < 3000);
    QCOMPARE(Outside,0);
}

void WindowTests::escapeReset()
{
    WindowFixture Fixture;
    SearchWindow Window(Fixture.Services());
    QSignalSpy Closed(&Window,&SearchWindow::closed);
    Window.Present({Launch::Action::Show,"2026"});
    QTRY_VERIFY(Window.isActiveWindow());
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    auto* View = Window.findChild<ResultView*>();
    auto* Grid = View->findChild<fm::filelist::FileListView*>();
    auto* Edit = Window.findChild<QWidget*>("query");
    Window.SetConditions({{"수정","올해","dm:thisyear"}});
    QVERIFY(Window.findChild<QWidget*>("chip"));
    Window.Select(0);
    Grid->focusProxy()->setFocus();
    QTest::keyClick(Grid->focusProxy(),Qt::Key_Escape);
    QVERIFY(Window.isVisible());
    QVERIFY(Window.Query().isEmpty());
    QVERIFY(!Window.findChild<QWidget*>("chip"));
    QCOMPARE(View->Model()->rowCount(),0);
    QVERIFY(View->Selected().isEmpty());
    QCOMPARE(Window.Session()->Status(),State::Idle);
    QTRY_VERIFY(Edit->hasFocus());
    QTest::keyClick(Edit,Qt::Key_Escape);
    QVERIFY(!Window.isVisible());
    QCOMPARE(Closed.count(),1);

    Window.SetResident(true);
    Window.Present({Launch::Action::Show,QString{}});
    QTRY_VERIFY(Window.isActiveWindow());
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    QTest::keyClick(Edit,Qt::Key_Escape);
    QCOMPARE(View->Model()->rowCount(),0);
    QVERIFY(Window.isVisible());
    QTest::keyClick(Edit,Qt::Key_Escape);
    QVERIFY(!Window.isVisible());
    QCOMPARE(Closed.count(),1);
}

void WindowTests::resultKeys()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    QList<QString> Actions;
    Services.fileAction_ = [&](QString Id,QStringList) { Actions << Id; return true; };
    SearchWindow Window(Services);
    Window.Present({Launch::Action::Show,QString("2026")});
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    auto* View = Window.findChild<ResultView*>();
    auto* Grid = View->findChild<fm::filelist::FileListView*>();
    QCOMPARE(View->Model()->rowCount(),24);
    QCOMPARE(View->Pitch(),30);
    auto* Keys = Grid->focusProxy();
    QTest::keyClick(Window.findChild<QWidget*>("query"),Qt::Key_Down);
    QCOMPARE(View->Current(),0);
    QTest::keyClick(Keys,Qt::Key_Down,Qt::ShiftModifier);
    QCOMPARE(View->Selected(),QList<int>({0,1}));
    QVERIFY(Window.findChild<QWidget*>("status")->accessibleName().contains("선택 2개 · 45.72 KB"));
    QTest::keyClick(Keys,Qt::Key_End);
    QCOMPARE(View->Current(),23);
    QTRY_VERIFY(Grid->scrollOffset() > 0);
    QTest::keyClick(Keys,Qt::Key_PageUp);
    QVERIFY(View->Current() < 23);
    QTest::keyClick(Keys,Qt::Key_PageDown);
    QCOMPARE(View->Current(),23);
    QTest::keyClick(Keys,Qt::Key_Home);
    QCOMPARE(View->Current(),0);
    QTest::keyClick(Keys,Qt::Key_Return);
    QTest::keyClick(Keys,Qt::Key_Return,Qt::ShiftModifier);
    QTest::keyClick(Keys,Qt::Key_Return,Qt::AltModifier);
    QCOMPARE(Actions,QStringList({"open","shell","properties"}));
    QCOMPARE(Fixture.settings_.Current().history_.Recent().first(),"2026");
    Window.findChild<QToolButton*>("two")->click();
    QCOMPARE(View->Pitch(),56);
    QVERIFY(!View->Visible(1));
    Window.findChild<QToolButton*>("one")->click();
    QCOMPARE(View->Pitch(),30);
    QVERIFY(View->Visible(1));
    auto* Auto = Window.findChild<QToolButton*>("autoLines");
    QVERIFY(Auto);
    Auto->click();
    QVERIFY(Auto->isChecked());
    QCOMPARE(Grid->viewMode(),fm::filelist::ViewMode::Auto);
    Grid->setFixedWidth(600);
    QTRY_COMPARE(View->Pitch(),56);
    QVERIFY(!View->Visible(1));
    Grid->setFixedWidth(1200);
    QTRY_COMPARE(View->Pitch(),30);
    QVERIFY(View->Visible(1));
    QCOMPARE(Fixture.settings_.Current().pages_["list"].toObject()["lines"].toInt(),3);
}
