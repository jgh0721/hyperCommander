#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "widgets/refineBar.hpp"
#include "widgets/resultView.hpp"

/// 외부 라이브러리
#include <fmdock/DockArea.h>
#include <fmdock/DockManager.h>
#include <fmdock/DockWidget.h>
#include <fmdock/FloatingWindow.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QApplication>
#include <QGraphicsDropShadowEffect>
#include <QPainter>
#include <QSplitter>

using namespace hc::search;
using namespace fm::dock;

namespace
{
    void commitText(QLineEdit* Edit, const QString& Text)
    {
        QInputMethodEvent Event;
        Event.setCommitString(Text);
        QApplication::sendEvent(Edit,&Event);
    }
}

void WindowTests::docks_data()
{
    QTest::addColumn<QString>("id");
    for (auto Id : {"main-default","main-dark","filter-hidden","filter-fly","filter-closed","preview-hidden",
        "preview-fly","preview-closed","both-hidden","refine-open","refine-typing","refine-steps"})
        QTest::newRow(Id) << QString(Id);
}

void WindowTests::docks()
{
    QFETCH(QString,id);
    const auto Root = qEnvironmentVariable("HC_SRH_CAPTURE");
    WindowFixture Fixture;
    SearchWindow Window(Fixture.Services(id));
    Window.resize(1440,900);
    Window.move(Window.screen()->availableGeometry().topLeft());
    Window.Present({Launch::Action::Show,id == "main-dark" ? "2026 ext:pdf;xlsx" : "2026"});
    Window.SetConditions({{"수정","올해","dm:thisyear"}});
    auto* Session = Window.Session();
    QTRY_COMPARE(Session->Status(),IndexSession::State::Results);
    auto* Manager = Window.findChild<DockManager*>();
    QVERIFY(Manager);
    auto* Filter = Manager->findDockWidget("filtersFrame");
    auto* Preview = Manager->findDockWidget("previewFrame");
    QVERIFY(Filter && Preview);
    const bool Steps = id.startsWith("refine-");
    auto* Bar = Window.findChild<RefineBar*>();
    if (Steps) {
        QTest::keyClick(&Window,Qt::Key_S,Qt::ControlModifier);
        QTRY_VERIFY(Bar->isVisible());
        QVERIFY(Bar->Edit()->placeholderText().isEmpty());
        QVERIFY(Bar->Edit()->accessibleDescription().startsWith("더 좁힐 말"));
        if (id == "refine-typing") commitText(Bar->Edit(),"보고");
        if (id == "refine-steps") {
            for (auto Text : {"보고서","하반기"}) {
                commitText(Bar->Edit(),Text);
                QTest::keyClick(Bar->Edit(),Qt::Key_Return);
            }
            QCOMPARE(Bar->Stack().Steps().size(),2);
        }
    }
    const auto Selected = id == "refine-typing" ? "2026 상반기 보고서.pdf" :
        id == "refine-steps" ? "2026 하반기 보고서.pdf" : id == "main-dark" ? "2026 1분기 실적.xlsx" : "2026 사업계획서.pdf";
    const auto& Rows = Session->Cache().Rows();
    for (int I = 0; I < Rows.size(); ++I) if (FileName(Rows[I].path_) == Selected) Window.Select(I);
    if (id == "filter-closed") Filter->toggleView(false);
    if (id == "preview-closed") Preview->toggleView(false);
    if (id == "filter-hidden" || id == "filter-fly" || id == "both-hidden")
        QVERIFY(Manager->setAutoHidden(Filter,true,SideBarLocation::Left));
    if (id == "preview-hidden" || id == "preview-fly" || id == "both-hidden")
        QVERIFY(Manager->setAutoHidden(Preview,true,SideBarLocation::Right));
    if (!Steps) Window.findChild<SearchQueryEdit*>("query")->clearFocus();
    if (id == "filter-fly") Manager->expandAutoHide(Filter);
    if (id == "preview-fly") Manager->expandAutoHide(Preview);
    QTest::qWait(160);
    const auto Rect = [&](QWidget* Widget) { return QRect(Widget->mapTo(&Window,QPoint{}),Widget->size()); };
    const auto Image = Window.grab();
    const auto Scale = Image.devicePixelRatio();
    const auto Pixels = Image.toImage();
    QJsonArray Geometry;
    int Worst = 0;
    const auto Check = [&](QString Name, QRect Actual, QRect Expected, bool HC = false) {
        const auto Array = [](QRect R) { return QJsonArray{R.x(),R.y(),R.width(),R.height()}; };
        Geometry.append(QJsonObject{{"name",Name},{"actual",Array(Actual)},{"design",Array(Expected)},{"hc",HC}});
        if (HC) return;
        auto Diff = std::max({qAbs(Actual.x()-Expected.x()),qAbs(Actual.y()-Expected.y()),
            qAbs(Actual.width()-Expected.width()),qAbs(Actual.height()-Expected.height())});
        if (Diff > 1) qWarning() << Name << Actual << Expected;
        Worst = std::max(Diff,Worst);
    };
    const auto Color = [&](QString Name,QRect Box,QColor Expected) {
        const auto R = QRectF(Box.x()*Scale,Box.y()*Scale,Box.width()*Scale,Box.height()*Scale).toAlignedRect();
        int Best = 1000;
        QColor Actual;
        for (int Y = R.top(); Y <= R.bottom(); ++Y) for (int X = R.left(); X <= R.right(); ++X) {
            const auto C = Pixels.pixelColor(X,Y);
            const int Gap = std::max({qAbs(C.red()-Expected.red()),qAbs(C.green()-Expected.green()),qAbs(C.blue()-Expected.blue())});
            if (Gap < Best) { Actual = C; Best = Gap; }
        }
        Geometry.append(QJsonObject{{"name",Name},{"pixel",Actual.name()},{"expected",Expected.name()}});
        if (Best > 2) qWarning() << Name << Actual << Expected << Box;
        QVERIFY2(Best <= 2,qPrintable(Name));
    };
    const auto Box = [&](QString Name) {
        auto* Widget = Window.findChild<QWidget*>(Name);
        return Widget && Widget->isVisible() ? Rect(Widget) : QRect{};
    };
    const bool Dark = id == "main-dark", Left = Filter->isAutoHidden(), Right = Preview->isAutoHidden();
    const int Y = Steps ? 208 : 160, Height = 868-Y;
    const int X = Left ? 44 : Filter->isClosed() ? 8 : 248;
    const int End = Right ? 1396 : Preview->isClosed() ? 1432 : 1064;
    Check("results",Box("results"),{X,Y,End-X,Height});
    const QColor Accent(Dark ? 0x3f74cc : 0x2f63bd);
    if (Left) Color("badge",{14,235,16,16},Accent);
    for (auto* Dock : {Filter,Preview}) {
        const bool F = Dock == Filter;
        const auto Prefix = F ? QString("filter.") : QString("preview.");
        const bool Fly = Dock->isAutoHidden();
        const int DX = F ? (Fly ? 44 : 8) : (Fly ? 1036 : 1072);
        const int Width = F ? 232 : 360;
        if (Fly) {
            auto* Side = Manager->findChild<QWidget*>(F ? "fmDockSideBarLeft" : "fmDockSideBarRight");
            auto* Tab = Side->findChild<QAbstractButton*>();
            QVERIFY(Tab);
            Check(Prefix+"side",Rect(Tab),{F ? 8 : 1404,Y,28,F ? 104 : 114});
            if (F) QCOMPARE(Dock->sideTabBadge(),"1");
        }
        if (Dock->isClosed() || (Fly && !id.endsWith("-fly"))) {
            QVERIFY(!Dock->isVisible());
            continue;
        }
        auto* Area = Fly ? Dock->parentWidget() : static_cast<QWidget*>(Dock->dockArea());
        QVERIFY(Dock->isVisible());
        Check(Prefix+"area",Rect(Area),{DX,Y,Width,Height});
        if (Fly) {
            auto* Shade = Window.findChild<QWidget*>("flyoutShade");
            QVERIFY(Shade->isVisible());
            Check(Prefix+"shadow",Rect(Shade),Rect(Area));
            auto* Effect = qobject_cast<QGraphicsDropShadowEffect*>(Shade->graphicsEffect());
            QVERIFY(Effect);
            QCOMPARE(Effect->blurRadius(),16);
            QCOMPARE(Effect->offset(),QPointF(0,4));
            QCOMPARE(Effect->color(),QColor(23,23,15,41));
        }
        int Buttons = 0;
        for (auto* Part : Area->findChildren<QWidget*>()) {
            if (!Part->isVisible()) continue;
            const auto Class = QString(Part->metaObject()->className()).section("::",-1);
            if (Class == "DockAreaTitleBar") Check(Prefix+Class,Rect(Part),{DX+1,Y+1,Width-2,32});
            if (Class == "DockTab") Check(Prefix+Class,Rect(Part),{DX+1,Y+1,F ? 106 : 141,32},true);
            if (Class == "TabCloseButton") Check(Prefix+Class,Rect(Part),{DX+(F ? 83 : 118),Y+10,16,16},true);
            if (Class == "DockButton") {
                Check(Prefix+Class+QString::number(Buttons),Rect(Part),{DX+Width-97+32*Buttons,Y+5,24,24},true);
                ++Buttons;
            }
        }
        QCOMPARE(Buttons,3);
        QCOMPARE(Rect(Dock).y()-Y-1,32);
        if (!F) continue;
        const int W = Fly ? 225 : 230;
        Check("summary",Box("facetSummary"),{DX+1,Y+37,230,32},Fly);
        QCOMPARE(Box("facetSummary").width(),W);
        Check("group.vol",Box("group.vol"),{DX+1,Y+69,230,32},Fly);
        Check("group.kind",Box("group.kind"),{DX+1,Y+197,230,32},Fly);
        Check("group.date",Box("group.date"),{DX+1,Y+485,230,32},Fly);
        const auto First = Box("facet.vol.C:");
        Check("row",First,{DX+1,Y+101,230,32},Fly);
        QCOMPARE(First,QRect(DX+1,Y+101,W,32));
        const auto FirstCheck = QRect(First.x()+16,First.y()+8,16,16);
        Check("check",FirstCheck,{DX+17,Y+109,16,16});
        Color("check.background",FirstCheck.adjusted(3,3,-3,-3),QColor(Dark ? 0x1b1b18 : 0xffffff));
        Color("check.border",FirstCheck,QColor(Dark ? 0x9a9a90 : 0x6b6a5f));
        const auto Year = Box("facet.date.thisyear");
        Check("year",Year,{DX+1,Y+613,230,32},Fly);
        QCOMPARE(Year,QRect(DX+1,Y+613,W,32));
        Color("year.bg",{Year.x()+4,Year.y()+4,6,6},QColor(Dark ? 0x2a2a26 : 0xf0f0eb));
        Color("year.radio",{Year.x()+16,Year.y()+8,16,16},Accent);
        Color("disabled",Box("facet.kind.exe").adjusted(40,0,-40,0),QColor(Dark ? 0x5f5f57 : 0xb9b8a6));
        // 헤드리스 글꼴 엔진은 숫자에 불투명한 획이 없다. 같은 글꼴의 기준색으로 0을 따로 그려 비교한다.
        const auto Count = Box("facet.kind.exe");
        const QColor Ink(Dark ? 0x9a9a90 : 0x6b6a5f);
        QColor Expected = Ink;
        if (QGuiApplication::platformName() == "offscreen") {
            QImage Reference(32,32,QImage::Format_ARGB32_Premultiplied);
            Reference.fill(QColor(Dark ? 0x1f1f1c : 0xfbfbf7));
            QPainter P(&Reference);
            auto Font = Window.font();
            Font.setPixelSize(12);
            P.setFont(Font);
            P.setPen(Ink);
            P.drawText(Reference.rect(),Qt::AlignVCenter | Qt::AlignRight,"0");
            P.end();
            Expected = Reference.pixelColor(0,0);
            for (int I = 0; I < 32; ++I) for (int J = 0; J < 32; ++J) {
                const auto Pixel = Reference.pixelColor(I,J);
                if (qAbs(Pixel.red()-Ink.red()) < qAbs(Expected.red()-Ink.red())) Expected = Pixel;
            }
        }
        Color("count",{DX+Width-32,Count.y()+8,15,16},Expected);
    }
    if (Steps) {
        const bool Many = id == "refine-steps";
        const auto Footer = Window.findChild<QWidget*>("resultFooter")->accessibleName();
        if (Many) QVERIFY(Footer.startsWith("일치 1개 · 결과 안에서 2단계"));
        else QVERIFY(!Footer.contains("단계"));
        Check("line",Rect(Bar).adjusted(0,0,0,-8),{0,160,1440,40});
        Check("base",Box("crumb0"),{112,168,Many ? 109 : 111,24});
        if (Many) {
            Check("step1",Box("crumb1"),{242,168,77,24});
            Check("step2",Box("crumb2"),{339,168,77,24});
            QCOMPARE(Window.findChild<QWidget*>("status")->property("expression").toString(),"2026 dm:thisyear ‹보고서› ‹하반기›");
        }
        Check("input",Box("refineInput").adjusted(-17,-1,17,1),{Many ? 437 : 244,164,360,32});
        Color("line",{4,170,8,8},QColor(0xf3f2eb));
        Color("current",Box(Many ? "crumb2" : "crumb0"),QColor(0xdce6f7));
    }
    QCOMPARE(Rows.size(),id == "refine-steps" ? 1 : id == "refine-typing" ? 2 : Dark ? 9 : 24);
    qInfo() << "DPR" << Scale << "measurements" << Geometry.size() << "maximum delta" << Worst;
    QVERIFY(Worst <= 1);
    if (!Root.isEmpty()) {
        QImage Design(qEnvironmentVariable("HC_SRH_DESIGN")+"/states/"+id+".png");
        QVERIFY(!Design.isNull());
        QImage Pair(2880,900,QImage::Format_ARGB32_Premultiplied);
        QPainter Painter(&Pair);
        Painter.drawImage(0,0,Design);
        Painter.drawPixmap(1440,0,Image);
        Painter.end();
        QVERIFY(Pair.save(Root+"/dock-"+id+".png"));
        QFile Out(Root+"/dock-"+id+".json");
        QVERIFY(Out.open(QIODevice::WriteOnly));
        Out.write(QJsonDocument(Geometry).toJson());
    }
}

void WindowTests::dockDefaults()
{
    WindowFixture Fixture;
    SearchWindow Window(Fixture.Services());
    Window.Present({Launch::Action::Show,"2026"});
    auto* Manager = Window.findChild<DockManager*>();
    auto* Filter = Manager->findDockWidget("filtersFrame");
    auto* Preview = Manager->findDockWidget("previewFrame");
    QTRY_VERIFY(Preview->isVisible());
    QTRY_COMPARE(Preview->dockArea()->width(),420);
    QVERIFY(Filter->isAutoHidden());
    QVERIFY(!Filter->isVisible());
    QVERIFY(!Window.findChild<QAbstractButton*>("filter")->isChecked());
    Manager->expandAutoHide(Filter);
    QTRY_VERIFY(Filter->isVisible());
    QCOMPARE(Filter->parentWidget()->width(),232);
}

void WindowTests::dockBehavior()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    auto Dock = Services.settings_->Draft().pages_["dock"].toObject();
    Dock["filter"] = "left";
    Services.settings_->Draft().pages_["dock"] = Dock;
    auto Layout = Services.settings_->Draft().pages_["layout"].toObject();
    Layout["state"] = QString::fromLatin1(QByteArray("broken!!").toBase64());
    Services.settings_->Draft().pages_["layout"] = Layout;
    QVERIFY(Services.settings_->Apply());
    {
        SearchWindow Window(Services);
        Window.Present({Launch::Action::Show,"2026"});
        auto* Manager = Window.findChild<DockManager*>();
        auto* Filter = Manager->findDockWidget("filtersFrame");
        auto* Preview = Manager->findDockWidget("previewFrame");
        auto* Bar = Window.findChild<RefineBar*>();
        auto* Edit = Window.findChild<SearchQueryEdit*>("query");
        auto* Grid = Window.findChild<ResultView*>()->findChild<fm::filelist::FileListView*>();
        const auto Button = [&](QString Name) { return Window.findChild<QAbstractButton*>(Name); };
        const auto& Cache = Window.Session()->Cache();
        QTRY_COMPARE(Cache.Rows().size(),24);
        const auto Reads = Fixture.reads_->load();
        Button("facet.kind.doc")->click();
        const auto Docs = Cache.Rows().size();
        QVERIFY(Docs > 0 && Docs < 24);
        Button("facet.kind.img")->click();
        QVERIFY(Cache.Rows().size() > Docs);
        Button("facet.vol.D:")->click();
        QVERIFY(!Cache.Rows().empty());
        for (const auto& Row : Cache.Rows()) QVERIFY(Row.path_.startsWith("D:"));
        Button("clearFilters")->click();
        QCOMPARE(Cache.Rows().size(),24);
        Button("facet.date.thisyear")->click();
        Button("facet.date.thismonth")->click();
        QVERIFY(Button("facet.date.thismonth")->isChecked());
        QVERIFY(!Button("facet.date.thisyear")->isChecked());
        Button("clearFilters")->click();
        Button("refine")->click();
        commitText(Bar->Edit(),"보고서");
        QCOMPARE(Cache.Rows().size(),2);
        QTest::keyClick(Bar->Edit(),Qt::Key_Return);
        commitText(Bar->Edit(),"하반기");
        QTest::keyClick(Bar->Edit(),Qt::Key_Return);
        QCOMPARE(Cache.Rows().size(),1);
        QTest::keyClick(Bar->Edit(),Qt::Key_Backspace);
        QCOMPARE(Cache.Rows().size(),2);
        Button("facet.kind.doc")->click();
        QCOMPARE(Bar->Stack().Steps().size(),1);
        QCOMPARE(Fixture.reads_->load(),Reads);
        Edit->selectAll();
        QTest::keyClicks(Edit,"pdf");
        QTRY_COMPARE(Window.Session()->Status(),IndexSession::State::Results);
        QCOMPARE(Bar->Stack().Steps().size(),1);
        QCOMPARE(Cache.Rows().size(),3);
        for (const auto& Row : Cache.Rows()) QVERIFY(Row.path_.contains("보고서"));
        Button("crumb0")->click();
        QVERIFY(Bar->Stack().Steps().empty());
        commitText(Bar->Edit(),"pdf");
        Manager->setAreaSize(Filter->dockArea(),Qt::Horizontal,271);
        QTRY_COMPARE(Filter->dockArea()->width(),271);
        QVERIFY(Manager->setAutoHidden(Filter,true,SideBarLocation::Left));
        auto* Tab = Manager->findChild<QWidget*>("fmDockSideBarLeft")->findChild<QAbstractButton*>();
        QTest::mouseClick(Tab,Qt::LeftButton);
        QTRY_COMPARE(Manager->expandedAutoHideDockWidget(),Filter);
        Window.Select(1);
        QTRY_VERIFY(!Manager->expandedAutoHideDockWidget());
        Manager->expandAutoHide(Filter);
        QTest::mouseClick(Edit,Qt::LeftButton);
        QVERIFY(!Manager->expandedAutoHideDockWidget());
        QVERIFY(Manager->setAutoHidden(Preview,true,SideBarLocation::Right));
        Manager->expandAutoHide(Preview);
        QTest::mouseClick(Grid->cellViewport(),Qt::LeftButton,{},QPoint(24,12));
        Window.Select(0);
        QTest::qWait(50);
        QCOMPARE(Manager->expandedAutoHideDockWidget(),Preview);
        QTest::keyClick(&Window,Qt::Key_Escape);
        QVERIFY(!Manager->expandedAutoHideDockWidget());
        QVERIFY(Bar->Edit()->text().isEmpty());
        QVERIFY(!Bar->isVisible());
        QVERIFY(Edit->text().isEmpty());
        QVERIFY(Window.Session()->Cache().Rows().isEmpty());
        Manager->expandAutoHide(Preview);
        QTest::mouseClick(Edit,Qt::LeftButton);
        QVERIFY(!Manager->expandedAutoHideDockWidget());
        QVERIFY(Manager->setAutoHidden(Preview,false));
        Preview->toggleView(false);
        QTest::keyClick(&Window,Qt::Key_Q,Qt::ControlModifier);
        QTRY_VERIFY(Preview->isVisible());
        Preview->setFloating();
        QTRY_COMPARE(Manager->floatingWindows().size(),1);
        Manager->floatingWindows().first()->move(18000,18000);
        Window.hide();
    }
    QVERIFY(!Services.settings_->Current().pages_["layout"].toObject()["state"].toString().isEmpty());
    {
        SearchWindow Window(Services);
        Window.Present({Launch::Action::Show,"2026"});
        auto* Manager = Window.findChild<DockManager*>();
        QTRY_COMPARE(Manager->floatingWindows().size(),1);
        QTRY_VERIFY(QGuiApplication::screenAt(Manager->floatingWindows().first()->frameGeometry().center()));
        auto* Filter = Manager->findDockWidget("filtersFrame");
        QVERIFY(Filter->isAutoHidden());
        Manager->expandAutoHide(Filter);
        QTRY_COMPARE(Filter->parentWidget()->width(),271);
        Manager->expandAutoHide(nullptr);
        Window.findChild<QAbstractButton*>("filter")->click();
        QTRY_VERIFY(Filter->isVisible());
    }
}

void WindowTests::stagePaging()
{
    for (bool Content : {false,true}) {
        WindowFixture Fixture;
        auto Services = Fixture.Services(Content ? "state-content" : "");
        auto Queries = std::make_shared<std::atomic_int>();
        auto Stops = std::make_shared<std::atomic_int>();
        Services.open_ = [=] {
            return [=](Operation Action,const SearchInput& Input,ResultCache::Ticket Ticket,std::stop_token Stop) {
                IndexReply Reply;
                if (Action != Operation::Read) return Reply;
                if (!Ticket.offset_) ++*Queries;
                const auto Expr = Input.query_.expression_;
                if (Expr.contains("cancel")) {
                    for (int I = 0; I < 200 && !Stop.stop_requested(); ++I) QThread::msleep(10);
                    if (Stop.stop_requested()) ++*Stops;
                    return Reply;
                }
                const bool Remote = Expr.contains("part");
                if (Ticket.offset_) QThread::msleep(60);
                hc::index::SearchPage Page{Remote ? 60u : 240u,{},1};
                for (auto I = Ticket.offset_; I < Ticket.offset_+60; ++I) {
                    const QString Kind = Remote || I%3 ? "part" : "other";
                    Page.rows_.append({QString("D:/%1/%2.%3").arg(I).arg(Kind,I < 180 ? "txt" : "jpg"),I,0,0});
                }
                Reply.page_ = Page;
                return Reply;
            };
        };
        SearchWindow Window(Services);
        Window.Present({Launch::Action::Show,"file"});
        auto* Bar = Window.findChild<RefineBar*>();
        const auto& Cache = Window.Session()->Cache();
        const auto Button = [&](QString Name) { return Window.findChild<QAbstractButton*>(Name); };
        QTRY_COMPARE(Cache.Received(),60u);
        if (Content) QCOMPARE(Window.findChild<QWidget*>("resultFooter")->accessibleName(),QString("내용 · 일치 약 60개 (세는 중) 이름순"));
        QVERIFY(Button("facet.kind.doc")->accessibleName().contains('+'));
        Button("refine")->click();
        if (!Content) {
            commitText(Bar->Edit(),"cancel");
            QTRY_COMPARE(Queries->load(),2);
            QTest::keyClick(Bar->Edit(),Qt::Key_Escape);
            QTRY_COMPARE(Stops->load(),1);
            QCOMPARE(Cache.Received(),0u);
            QCOMPARE(Window.Session()->Status(),IndexSession::State::Idle);
            Window.Present({Launch::Action::Show,"file"});
            QTRY_COMPARE(Cache.Received(),60u);
            Button("refine")->click();
        }
        commitText(Bar->Edit(),"part");
        if (Content) {
            QVERIFY(Button("fetchAll")->isVisible());
            Button("fetchAll")->click();
            Button("fetchAll")->click();
            QTRY_COMPARE(Window.Session()->Status(),IndexSession::State::Results);
            QVERIFY(!Cache.Complete());
            Button("fetchAll")->click();
            QTRY_VERIFY(Cache.Complete());
            QCOMPARE(Queries->load(),1);
            QCOMPARE(Cache.Rows().size(),160);
        } else {
            QTRY_VERIFY(Cache.Complete());
            QCOMPARE(Cache.Rows().size(),60);
            QVERIFY(Queries->load() >= 4);
        }
        Button("endRefine")->click();
        if (!Content) QTRY_COMPARE(Cache.Received(),60u);
        Window.SetConditions({{"종류","이미지","ext:jpg;png;gif;webp;heic"}});
        QTRY_VERIFY(Cache.Complete());
        QCOMPARE(Cache.Rows().size(),60);
        QCOMPARE(Cache.Received(),240u);
        if (Content) QCOMPARE(Window.findChild<QWidget*>("resultFooter")->accessibleName(),QString("내용 · 일치 60개 이름순"));
        QVERIFY(!Button("facet.kind.doc")->accessibleName().contains('+'));
        const auto Before = Queries->load();
        Button("refine")->click();
        commitText(Bar->Edit(),"year:2026");
        QTRY_COMPARE(Bar->Edit()->toolTip(), "미디어 태그 조건은 검색어에만 쓸 수 있습니다");
        QCOMPARE(Cache.Rows().size(),60);
        QCOMPARE(Queries->load(),Before);
    }
}
