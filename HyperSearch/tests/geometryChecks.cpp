#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "widgets/queryEdit.hpp"
#include "widgets/resultView.hpp"
#include "widgets/searchStyle.hpp"

/// 외부 라이브러리
#include <fmwidgets/DialogHeader.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QMenu>
#include <QDialog>

using namespace hc::search;

void WindowTests::boards_data()
{
    QTest::addColumn<QString>("id");
    for (auto Id : {"main-default","main-dark","main-2line","main-listfont-screen","menu-row","menu-head","state-indexing","state-offline","state-changed","state-syntax",
        "state-syntax-dc","state-empty","state-service","state-content","menu-file","menu-edit","menu-view","menu-search",
        "menu-fav","menu-tools","menu-help","menu-gear","dlg-save","dlg-save-dup"}) QTest::newRow(Id) << QString(Id);
}

void WindowTests::boards()
{
    QFETCH(QString,id);
    const auto Root = qEnvironmentVariable("HC_SRH_CAPTURE");
    const auto File = qEnvironmentVariable("HC_SRH_DESIGN") + "/states/" + id;
    QJsonArray Items;
    if (!Root.isEmpty()) {
        QFile Data(File+".json");
        QVERIFY(Data.open(QIODevice::ReadOnly));
        Items = QJsonDocument::fromJson(Data.readAll()).object()["items"].toArray();
        QVERIFY(!Items.empty());
    }

    WindowFixture Fixture;
    SearchWindow Window(Fixture.Services(id));
    Window.resize(1440,900);
    // 작은 오프스크린 모니터에서도 검사할 팝업 앵커를 작업 영역 안에 놓는다.
    Window.move((id == "menu-gear" || id == "menu-row" || id == "menu-head") ? std::min(0,Window.screen()->availableGeometry().width()-1440) : 0,0);
    const bool Content = id == "state-content", Syntax = id.startsWith("state-syntax");
    const QString Query = Content ? "색인 서비스" : id == "main-dark" ? "2026 ext:pdf;xlsx" :
        id == "state-empty" ? "2026 견적 ext:hwpx" : "2026";
    Window.Present({Launch::Action::Show,Query});
    auto* Session = Window.Session();
    if (!Content) Window.SetConditions({{"수정","올해","dm:thisyear"}});
    if (id == "state-service") QTRY_COMPARE(Session->Status(),IndexSession::State::Retry);
    else QTRY_COMPARE(Session->Status(),IndexSession::State::Results);
    QTRY_VERIFY(Window.isVisible());
    auto* Edit = Window.findChild<SearchQueryEdit*>();
    const auto Selected = Content ? "2026 하반기 보고서.pdf" : id == "main-dark" ? "2026 1분기 실적.xlsx" : "2026 사업계획서.pdf";
    for (int I = 0; I < Session->Cache().Rows().size(); ++I)
        if (FileName(Session->Cache().Rows()[I].path_) == Selected) Window.Select(I);
    if (Syntax) {
        QTest::keyClicks(Edit,id.endsWith("-dc") ? " dc:today" : " size:>10xb");
        QCOMPARE(Session->Status(),IndexSession::State::Syntax);
    }
    if (id == "state-changed") {
        ++*Fixture.publication_;
        Session->CheckPublication();
        QTRY_COMPARE(Session->Status(),IndexSession::State::Changed);
    }
    Edit->clearFocus();
    QList<QWidget*> Overlays;
    if (id.startsWith("menu-")) {
        if (id == "menu-gear" && Window.screen()->availableGeometry().width() < 1440)
            Window.move(Window.screen()->availableGeometry().width()-1440,0);
        const auto Index = QStringList{"file","edit","view","search","fav","tools","help","gear"}.indexOf(id.mid(5));
        if (id == "menu-row" || id == "menu-head") {
            auto* View = Window.findChild<ResultView*>();
            auto* Target = id == "menu-row" ? View->findChild<fm::filelist::FileListView*>()->cellViewport() :
                View->findChild<QWidget*>("resultHeader");
            QTest::mouseClick(Target,Qt::RightButton,{},Target->mapFrom(&Window,id == "menu-row" ? QPoint(560,329) : QPoint(740,180)));
        } else Window.findChild<QToolButton*>("menu"+QString::number(Index))->click();
        auto* Menu = Window.findChild<QMenu*>();
        QTRY_VERIFY(Menu && Menu->isVisible());
        Overlays << Menu;
        if (Index == 2 || id == "menu-row" || id == "menu-head") {
            auto* A = Menu->actions().at(Index == 2 ? 7 : id == "menu-row" ? 5 : 3);
            QVERIFY(A->menu());
            Menu->setActiveAction(A);
            QTest::keyClick(Menu,Qt::Key_Right);
            QTRY_VERIFY(A->menu()->isVisible());
            A->menu()->setActiveAction(nullptr);
            Overlays << A->menu();
        }
    } else if (id.startsWith("dlg-")) {
        QTest::keyClick(&Window,Qt::Key_D,Qt::ControlModifier);
        QTRY_VERIFY(Window.findChild<QDialog*>());
        auto* Dialog = Window.findChild<QDialog*>();
        if (id.endsWith("dup")) Dialog->findChild<QLineEdit*>("saveName")->setText("이번 주 문서");
        Overlays << Dialog;
    }
    QTest::qWait(60);
    const auto Origin = Window.mapToGlobal(QPoint{});
    auto Shot = Window.grab().toImage();
    {
        QPainter Paint(&Shot);
        for (auto* Overlay : Overlays) Paint.drawPixmap(Overlay->mapToGlobal(QPoint{}) - Origin,Overlay->grab());
    }

    QStringList Failures;
    QJsonArray Geometry;
    auto Check = [&](QString Name, QRect Actual, QRect Expected, QString Css = {}, int N = 0, bool Text = false) {
        const auto Reference = Expected;
        if (!Items.empty() && !Css.isEmpty()) {
            bool Found = false;
            for (const auto& V : std::as_const(Items)) {
                const auto Item = V.toObject();
                if (!Item["path"].toString().section(" > ",-1).startsWith(Css)) continue;
                if (N-- > 0) continue;
                Expected = {Item["x"].toInt(),Item["y"].toInt(),Item["w"].toInt(),Item["h"].toInt()};
                Found = true;
                break;
            }
            if (!Found) Failures << Name + " css missing";
        }
        const auto Rect = [](QRect R) { return QJsonArray{R.x(),R.y(),R.width(),R.height()}; };
        Geometry.append(QJsonObject{{"name",Name},{"actual",Rect(Actual)},{"design",Rect(Expected)},{"textWidth",Text}});
        if (std::abs(Actual.y()-Expected.y()) > 1 || std::abs(Actual.height()-Expected.height()) > 1 ||
            (!Text && (std::abs(Actual.width()-Expected.width()) > 1 || std::abs(Actual.x()-Expected.x()) > 1))) {
            qWarning() << Name << Actual << Expected << Reference;
            Failures << Name;
        }
    };
    auto Widget = [&](QString Name, QRect Expected, QString Css = {}, int N = 0, bool Text = false) {
        auto* W = Window.findChild<QWidget*>(Name);
        if (!W || !W->isVisible()) { Failures << Name + " missing"; return; }
        Check(Name,QRect(W->mapToGlobal(QPoint{})-Origin,W->size()),Expected,Css,N,Text);
    };
    Widget("searchTitle",{0,0,1440,32});
    Widget("menuRow",{0,32,1440,40},"div.mrow");
    const int X[]{8,87,166,246,325,435,515}, W[]{71,71,73,71,102,71,89};
    for (int I = 0; I < 7; ++I) Widget("menu"+QString::number(I),{X[I],36,W[I],32},"span.menu",I);
    Widget("queryRow",{0,72,1440,48},"div.qrow");
    Widget("field",{8,80,885,32},"div.fld.qf");
    Widget("query",{45,81,741,30},"input.qin",0,Root.isEmpty());
    Widget("scope",{901,80,216,32},"div.fld.sel-box");
    Widget("options",{1125,80,188,32},"div.seg.sm");
    Widget("mode",{1321,80,111,32},"div.seg.sm",1);
    Widget("conditionRow",{0,120,1440,40},"div.crow");
    if (!Syntax && !Content) Widget("chip",{48,128,90,24},"span.chp");
    if (!Syntax && id != "state-service") Widget("count",{794,88,25,16},"span.lbl.hlp.num",0,Root.isEmpty());
    Widget("filter",{Content ? 848 : 824,128,Content ? 62 : 86,24});
    Widget("preview",{918,128,90,24});
    Widget("refine",{1016,128,152,24});
    Widget("send",{1317,128,115,24});
    Widget("lines",{1176,128,133,24});
    Widget("status",{0,876,1440,24},"div.sbar");
    if (id == "state-service") Widget("errorPanel",{273,185,766,276},"div.epn");
    if (id == "state-empty") Widget("empty",{416,413,480,178});
    if (Content || id == "state-offline" || id == "state-changed" || id == "state-indexing") {
        Widget("banner",{8,160,1424,42},"div.bnr");
        const auto NoticeWidth = Content ? 98 : id == "state-indexing" ? 70 : 87;
        Widget("notice",{1423-NoticeWidth,169,NoticeWidth,24});
    }
    int MenuRow = 0, Separator = 0;
    for (int I = 0; I < Overlays.size(); ++I) {
        auto* Overlay = Overlays[I];
        const auto Panel = QRect(Overlay->mapToGlobal(QPoint{})-Origin,Overlay->size());
        if (auto* Menu = qobject_cast<QMenu*>(Overlay)) {
            Check("popup",Panel,Panel,"div.pop.mpop",I);
            for (auto* A : Menu->actions()) {
                const auto R = Menu->actionGeometry(A).translated(Panel.topLeft());
                if (A->isSeparator()) {
                    QCOMPARE(R.height(),9);
                    Check("separator",R.adjusted(0,4,0,-4),R.adjusted(0,4,0,-4),"div.msep",Separator++);
                } else {
                    Check(A->text(),R,QRect(Panel.x()+1,R.y(),Panel.width()-2,32),"div.mi",MenuRow++);
                }
            }
        } else {
            Check("dialog",Panel,{480,236,480,id.endsWith("dup") ? 390 : 342},"div.dlg.dlgw");
            Widget("saveHeader",{497,253,412,48});
            Widget("saveName",{625,369,318,32},"div.fld.act");
            Widget("saveQuery",{625,id.endsWith("dup") ? 465 : 417,318,32},"div.fld.ro");
            auto* Header = Window.findChild<fm::ui::DialogHeader*>();
            QCOMPARE(Header->glyph(),fm::ui::glyph::Star);
            QCOMPARE(Header->title(),QString("지금 검색 저장"));
            QCOMPARE(Header->heightForWidth(Header->width()),28+2+16);
            QCOMPARE(Header->minimumSizeHint().width(),32+16+120);
            const auto Badge = Header->grab().toImage();
            const auto Dpr = Badge.devicePixelRatio();
            QVERIFY(Badge.pixelColor(qRound(3*Dpr),qRound(16*Dpr)) == themeColorsFor(Header)[T::AccentSoft]);
            Check("badge",QRect(Header->mapToGlobal(QPoint{})-Origin,QSize(32,32)),{497,253,32,32},"span.dicon");
        }
    }
    const auto& C = themeColorsFor(&Window);
    const auto Sample = [&](int X, int Y) { return Shot.pixelColor(qRound(X*Shot.devicePixelRatio()),qRound(Y*Shot.devicePixelRatio())); };
    auto* Results = Window.findChild<ResultView*>();
    auto* Grid = Results->findChild<fm::filelist::FileListView*>();
    const bool Two = id == "main-2line", Screen = id == "main-listfont-screen";
    const int Top = Window.findChild<QWidget*>("banner")->isVisible() ? 210 : 160;
    Widget("results",{248,Top,816,868-Top},"section.pnl.grid");
    Widget("resultFooter",{249,843,814,24},"div.pstat");
    if (id == "state-service") {
        Widget("pvBody",{1073,225,358,577},"div.pvb");
        Widget("pvProps",{1073,802,358,17},"div.kv");
        Widget("pvEmpty",{1085,237,334,553},"div.emp");
        QCOMPARE(Window.findChild<QLabel*>("pvEmpty")->text(),QString("결과가 없어 미리 볼 항목이 없습니다"));
        QCOMPARE(Window.findChild<QToolButton*>("scope")->text(),QString("모든 볼륨 (C: D: E:)"));
        for (auto Id : {"case","word","path","regex","content"}) QVERIFY(Window.findChild<QToolButton*>(Id)->isEnabled());
        if (Shot.devicePixelRatio() == 1.)
            for (int X : {1338,1372,1407}) QCOMPARE(Sample(X,889),C[T::Danger]);
    } else if (!Content && id != "state-empty") {
        Widget("resultHeader",{249,Top+1,814,33},"thead");
        const int Pitch = Two ? 56 : Screen ? 24 : 30;
        QCOMPARE(Results->Pitch(),Pitch);
        const QFontMetrics Metrics(Results->ListFont());
        qInfo() << id << "list" << QFontInfo(Results->ListFont()).family() << Results->ListFont().pixelSize()
            << "height" << Metrics.height() << "pitch" << Results->Pitch() << "header" << Results->Header(0).height();
        QVERIFY(Metrics.height() <= Pitch);
        QVERIFY(Metrics.height() <= 32);
        if (Two) QVERIFY(Metrics.height()+16 <= Pitch);
        QCOMPARE(Results->ListFont().pixelSize(),Screen ? 15 : 21);
        if (!Root.isEmpty()) QCOMPARE(Results->ListFont().family(),Screen ? QString("Malgun Gothic") : QString("D2Coding ligature"));
        int Slot = 0;
        for (int I = 0; I < 5; ++I) {
            if (!Results->Visible(I)) continue;
            const auto Head = Results->Header(I).translated(249,Top+1);
            const auto Button = Head.adjusted(0,0,I == 4 ? 0 : -1,-1);
            Check("head"+QString::number(I),Button,Button,I == 4 ? "span.thb" : "button.thb",I == 4 ? 0 : Slot++);
        }
        const int Y = Top+34;
        const auto Row = QRect(Grid->cellViewport()->mapToGlobal(QPoint{})-Origin,QSize(Grid->cellViewport()->width(),Pitch));
        Check("row",Row,{249,Y,814,Pitch});
        const int Size = Two ? 48 : 24;
        const auto Cell = Results->Header(0);
        const auto Icon = ResultDelegate::Icon(Cell.translated(Row.topLeft()).adjusted(0,0,0,Pitch-33),Two);
        Check("shell",Icon,{257,Y+(Pitch-Size)/2,Size,Size},Screen ? "" : "span.fi.k-xlsx");
        QVERIFY(Row.contains(Icon));
        const int Start = ResultDelegate::TextLeft(Icon,Two);
        QCOMPARE(Start,Two ? 313 : 287);
        const auto Current = Results->Current();
        const auto Line = Row.translated(0,Pitch*Current);
        Check("cursor",Line,{249,Y+Pitch*Current,814,Pitch},Screen ? "" : "tr.sel.cur");
        if (!Syntax && Overlays.empty() && Current >= 0) {
            for (int DY : {0,1,Pitch-1,Pitch-2}) QCOMPARE(Sample(450,Line.y()+DY),C[T::Focus]);
            QCOMPARE(Sample(250,Line.y()+5),C[T::Focus]);
            QCOMPARE(Sample(450,Line.y()+2),C[T::AccentSoft]);
            const auto Fill = Current ? C[T::Surface] : C[T::AccentSoft];
            const auto Mark = mix(Fill,C[C.isDark() ? T::Warn : T::Shield],42);
            const auto Near = [](QColor A,QColor B) {
                return std::max({std::abs(A.red()-B.red()),std::abs(A.green()-B.green()),std::abs(A.blue()-B.blue())}) <= 2;
            };
            const int MarkY = Y+(Two ? 8 : Screen ? 2 : 3);
            int First = 10000, Last = 0;
            for (int X = Start-3; X < Start+48; ++X) {
                for (int DY = 0; DY < 16; ++DY) {
                    if (!Near(Sample(X,MarkY+DY),Mark)) continue;
                    First = std::min(First,X);
                    Last = std::max(Last,X);
                }
            }
            if (Shot.devicePixelRatio() == 1.) {
                const int MarkH = Screen ? 20 : 24;
                const int Width = Root.isEmpty() ? qRound(QFontMetricsF(Results->ListFont()).horizontalAdvance("2026")) :
                    Screen ? 33 : 42;
                Check("mark",{First,MarkY,Last-First+1,MarkH},{Start,MarkY,Width,MarkH},Screen ? "" : "span.mk");
            } else QVERIFY(First < Last);
        }
    }
    QCOMPARE(Window.findChild<QToolButton*>("case")->font().pixelSize(),15);
    QCOMPARE(Window.findChild<QToolButton*>("filter")->font().pixelSize(),12);
    QCOMPARE(Window.findChild<QLabel*>("count")->font().pixelSize(),12);
    QCOMPARE(Edit->font().pixelSize(),16);
    QCOMPARE(Edit->font().family(),QString("Malgun Gothic"));
    if (Overlays.empty()) {
        QCOMPARE(Sample(700,77),C[T::Win]);
        QCOMPARE(Sample(13,96),C[T::Field]);
        QCOMPARE(Sample(650,94),C[T::Field]);
        QCOMPARE(Sample(Content ? 1381 : 1328,96),C[T::AccentSoft]);
        QCOMPARE(Sample(300,880),C[T::Win]);
        if (Syntax) QCOMPARE(Sample(500,111),C[T::Danger]);
    }
    qInfo() << id << QGuiApplication::platformName() << Shot.devicePixelRatio() << Session->Cache().Total() << Failures;
    if (!Root.isEmpty()) {
        const QImage Design(File+".png");
        QCOMPARE(Shot.deviceIndependentSize().toSize(),QSize(1440,900));
        QCOMPARE(Design.size(),QSize(1440,900));
        QImage Pair(2880,900,QImage::Format_RGB32);
        QPainter P(&Pair);
        P.drawImage(0,0,Design);
        P.drawImage(1440,0,Shot);
        P.setFont(face(&Window,14));
        P.setPen(C[T::Fg3]);
        P.end();
        const auto Prefix = Root+"/"+(id == "main-default" || id == "main-dark" ? "grid-" : "")+id;
        QVERIFY(Pair.save(Prefix+".png"));
        if (Shot.devicePixelRatio()>1) QVERIFY(Shot.save(Prefix+"-native.png"));
        QFile Out(Prefix+".json");
        QVERIFY(Out.open(QIODevice::WriteOnly));
        Out.write(QJsonDocument(Geometry).toJson());
        if (Overlays.empty()) {
            for (const auto Point : {QPoint(5,45),QPoint(600,77),QPoint(500,96),QPoint(700,129),QPoint(101,880)})
                QCOMPARE(Sample(Point.x(),Point.y()),Design.pixelColor(Point));
        }
        if (Window.findChild<QWidget*>("banner")->isVisible())
            QCOMPARE(Sample(1200,166),Design.pixelColor(1200,166));
    }
    for (auto It = Overlays.crbegin(); It != Overlays.crend(); ++It) (*It)->close();
    QVERIFY2(Failures.empty(),qPrintable(Failures.join(", ")));
}
