#include "stdafx.h"
#include "peerTests.hpp"

/// 모듈
#include "runtime/previewController.hpp"
#include "widgets/previewPane.hpp"
#include "widgets/queryEdit.hpp"
#include "widgets/resultView.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QMenu>
#include <QPainter>

using namespace hc;
using namespace hc::search;
using namespace hc::search::test;
using Link = SearchSession::Pc::Link;

void PeerTests::boards_data()
{
    QTest::addColumn<QString>("board");
    QTest::addColumn<bool>("dark");
    for (const auto* Board : {"PeerSearch","PeerSearchScope","PeerSearchLost"}) {
        QTest::addRow("%s-light",Board) << QString(Board) << false;
        QTest::addRow("%s-dark",Board) << QString(Board) << true;
    }
}

// 시안과 같은 자료로 제품 창을 채운다. HC_SRH_CAPTURE가 있으면 그 폴더에 그림과 자리를 남긴다.
void PeerTests::boards()
{
    QFETCH(QString,board);
    QFETCH(bool,dark);
    const bool Scope = board == "PeerSearchScope", Lost = board == "PeerSearchLost";
    PeerFixture F;
    F.connected_ = {F.work_->id_};
    F.mine_->delayMs_ = 1;
    F.work_->delayMs_ = 13;
    SearchWindow Window(F.Services(dark));
    Window.resize(1600,900);
    Window.move(0,0);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    // 앞서 연결한 PC의 볼륨은 이 창이 안다. 메뉴를 열면서 다시 묻지는 않는다.
    const int Calls = F.PeerCalls();
    if (Scope) {
        Window.Present({Launch::Action::Show,"견적서",QString("D:/문서")});
        Window.Present({Launch::Action::Show,"견적서"},true);
        QVERIFY(Settle(Window));
    }
    auto* View = Window.findChild<ResultView*>();
    QTRY_COMPARE(View->Model()->rowCount(),Scope ? 5 : 13);
    const auto Selected = Scope ? "견적서_최종.pdf" : "견적서_검토.pdf";
    for (int I = 0; I < View->Model()->rowCount(); ++I)
        if (FileName(Window.Session()->Cache().Rows()[I].path_) == Selected) Window.Select(I);
    if (Lost) {
        const auto Number = Window.Session()->Number(F.work_->id_);
        F.work_->online_ = false;
        QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Find(Number)->link_ == Link::Retrying,5000);
        QTRY_COMPARE_WITH_TIMEOUT(Window.Session()->Find(Number)->attempt_,2,8000);
    }
    Window.findChild<SearchQueryEdit*>()->clearFocus();
    QTest::qWait(150);
    // 뷰어는 네이티브 창이라 여기서 뜨지 않는다. 뷰어가 알린 쪽 수만 넣고 글자는 제품이 만든다.
    if (!Scope && !Lost) {
        const auto& Row = Window.Session()->Cache().Rows()[View->Current()];
        auto* Preview = Window.findChild<PreviewController*>();
        emit Preview->message({});
        emit Preview->opened(PreviewController::Describe(Row,{.kind_ = "pdf",.current_ = 1,.total_ = 6},true),"HyperViewer");
    }

    const auto Rect = [&](const char* Name) {
        const auto* Widget = Window.findChild<QWidget*>(Name);
        return Widget && Widget->isVisible() ? QRect(Widget->mapTo(&Window,QPoint{}),Widget->size()) : QRect{};
    };
    QMenu* Menu = nullptr;
    if (Scope) {
        Window.findChild<QAbstractButton*>("scope")->click();
        for (auto* Each : Window.findChildren<QMenu*>("popup")) if (Each->isVisible()) Menu = Each;
        QVERIFY(Menu);
        // 메뉴 자리는 화면 크기에 따라 밀린다. 크기와 맞춤만 본다.
        QCOMPARE(Menu->size(),QSize(400,374));
        QCOMPARE(Menu->actionGeometry(Menu->actions()[0]).height(),24);
        QCOMPARE(Menu->actionGeometry(Menu->actions()[1]).height(),32);
        QCOMPARE(F.PeerCalls(),Calls);
    }
    const auto Field = Rect("scope");
    QCOMPARE(Field.size(),QSize(240,32));
    QCOMPARE(Field.right()+1,1277);
    if (Lost) {
        QCOMPARE(Rect("banner"),QRect(8,160,1584,42));
        QCOMPARE(Rect("notice").height(),24);
        QCOMPARE(Rect("notice2").left()-Rect("notice").right()-1,12);
    }

    const auto Folder = qEnvironmentVariable("HC_SRH_CAPTURE");
    if (Folder.isEmpty()) return;
    auto Shot = Window.grab().toImage();
    if (Menu) {
        QPainter Paint(&Shot);
        Paint.drawPixmap(QPoint(Field.right()+4-Menu->width(),Field.bottom()+5),Menu->grab());
        Paint.end();
        Menu->close();
    }
    const auto Name = QString("%1/%2-%3-%4.png").arg(Folder,board,dark ? "dark" : "light").arg(qRound(Shot.devicePixelRatio()*100));
    const bool Actual = Shot.devicePixelRatio() == 1;
    Shot.setDevicePixelRatio(1);
    QVERIFY(Shot.save(Name));

    // 시안의 같은 자리를 3배로 키워 위(시안) 아래(제품)로 붙인다.
    const QImage Design(qEnvironmentVariable("HC_SRH_DESIGN")+QString("/%1-%2.png").arg(board,dark ? "dark" : "light"));
    if (Design.isNull() || !Actual) return;
    QList<QPair<QString,QRect>> Parts{{"bar",{880,72,720,88}},{"filter",{0,160,248,360}},{"head",{248,160,560,130}},
        {"rows",{248,340,560,130}},{"right",{808,160,440,220}},{"foot",{248,836,520,64}},{"footEnd",{880,836,720,64}},
        {"props",{1232,670,368,200}},{"preview",{1232,160,368,500}}};
    if (Scope) Parts = {{"button",{880,72,410,60}},{"menuTop",{872,110,416,190}},{"menuEnd",{872,290,416,210}},{"footEnd",{880,836,720,64}}};
    if (Lost) Parts << QPair<QString,QRect>{"banner",{0,152,960,60}} << QPair<QString,QRect>{"bannerEnd",{960,152,640,60}};
    for (const auto& [Id,Area] : Parts) {
        QImage Pair(Area.width()*3,Area.height()*6+6,QImage::Format_RGB32);
        Pair.fill(Qt::magenta);
        QPainter Paint(&Pair);
        Paint.drawImage(0,0,Design.copy(Area).scaled(Area.size()*3));
        Paint.drawImage(0,Area.height()*3+6,Shot.copy(Area).scaled(Area.size()*3));
        Paint.end();
        QVERIFY(Pair.save(QString("%1/zoom-%2-%3-%4.png").arg(Folder,board,dark ? "dark" : "light",Id)));
    }
}

QTEST_MAIN(PeerTests)
