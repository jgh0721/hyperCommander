#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "widgets/queryEdit.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmstyle/ThemeManager.h>
#include <QDialog>
#include <QMenu>
#include <QToolButton>

using namespace hc::search;
using State = IndexSession::State;

void WindowTests::editing()
{
    WindowFixture Fixture;
    SearchWindow Window(Fixture.Services());
    Window.Present({Launch::Action::Show,"2026"});
    auto* Edit = Window.findChild<SearchQueryEdit*>();
    auto* Session = Window.Session();
    QTRY_COMPARE(Session->Status(),State::Results);
    Edit->setFocus();
    QTRY_VERIFY(Edit->hasFocus());
    const auto Field = Edit->parentWidget()->grab().toImage();
    QCOMPARE(Field.pixelColor(qRound(300*Field.devicePixelRatio()),qRound(30*Field.devicePixelRatio())),
        fm::style::themeColorsFor(Edit)[fm::style::Token::Accent]);
    Edit->selectAll();
    QTest::keyClicks(Edit,"2026 ext:pdf");
    QTest::qWait(100);
    QCOMPARE(Fixture.reads_->load(),1);
    QTRY_COMPARE(Session->Status(),State::Results);
    QCOMPARE(Fixture.reads_->load(),2);
    const auto Before = Session->Cache().Total();
    QInputMethodEvent Pre("한",{});
    QApplication::sendEvent(Edit,&Pre);
    QTest::qWait(200);
    QVERIFY(Edit->Composing());
    QCOMPARE(Fixture.reads_->load(),2);
    QInputMethodEvent Commit;
    Commit.setCommitString("한");
    QApplication::sendEvent(Edit,&Commit);
    QVERIFY(!Edit->Composing());
    QVERIFY(Edit->text().endsWith("한"));
    Edit->selectAll();
    QTest::keyClicks(Edit,"2026 size:>10xb");
    QTest::qWait(200);
    QCOMPARE(Session->Status(),State::Syntax);
    QCOMPARE(Session->Cache().Total(),Before);
    QCOMPARE(Fixture.reads_->load(),2);
    Edit->selectAll();
    QTest::keyClicks(Edit,"2026");
    QTest::keyClick(Edit,Qt::Key_Escape);
    QCOMPARE(Session->Status(),State::Idle);
    QCOMPARE(Session->Cache().Total(),0u);
    Edit->setText("2026");
    QTest::keyClick(Edit,Qt::Key_Return);
    QVERIFY(Session->Status() != State::Waiting);
    QTRY_COMPARE(Session->Status(),State::Results);
    QCOMPARE(Fixture.reads_->load(),3);
    QCOMPARE(Fixture.settings_.Current().history_.Recent().first(),"2026");
    Window.SetConditions({{"수정","올해","dm:thisyear"}});
    QTRY_COMPARE(Session->Status(),State::Results);
    auto* Chip = Window.findChild<QToolButton*>("chip");
    QVERIFY(Chip);
    QCOMPARE(Chip->toolTip(),"dm:thisyear");
    Chip->click();
    QTRY_COMPARE(Session->Status(),State::Results);
    QCOMPARE(Window.Query(),"2026");
    QTest::keyClicks(Edit," dm:th");
    QTRY_COMPARE(Session->Status(),State::Results);
    QTest::keyClick(Edit,Qt::Key_Space);
    QCOMPARE(Session->Status(),State::Syntax);
}

void WindowTests::shortcuts()
{
    WindowFixture Fixture;
    SearchWindow Window(Fixture.Services());
    Window.Present({Launch::Action::Show,"2026"});
    auto* Edit = Window.findChild<SearchQueryEdit*>();
    QTRY_VERIFY(Window.isActiveWindow());
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    Window.Select(0);
    QSignalSpy Delivery(&Fixture.bridge_,&HcBridge::completed);
    QTest::keyClick(Edit,Qt::Key_Return,Qt::ControlModifier);
    QTRY_COMPARE(Delivery.count(),1);
    Window.findChild<QToolButton*>("send")->click();
    QTRY_COMPARE(Delivery.count(),2);
    for (auto Key : {Qt::Key_C,Qt::Key_W,Qt::Key_P,Qt::Key_R}) QTest::keyClick(Edit,Key,Qt::AltModifier);
    for (auto Id : {"case","word","path","regex"}) QVERIFY(Window.findChild<QToolButton*>(Id)->isChecked());
    QTest::keyClick(Edit,Qt::Key_2,Qt::AltModifier);
    QVERIFY(Window.findChild<QToolButton*>("content")->isChecked());
    QTest::keyClick(Edit,Qt::Key_1,Qt::AltModifier);
    QVERIFY(Window.findChild<QToolButton*>("name")->isChecked());
    QTest::keyClick(Edit,Qt::Key_F,Qt::AltModifier);
    QTRY_VERIFY(QApplication::activePopupWidget());
    QTest::keyClick(QApplication::activePopupWidget(),Qt::Key_Escape);
    QTRY_VERIFY(!QApplication::activePopupWidget());
    QCOMPARE(Window.Query(),"2026");
    QTest::keyClick(Edit,Qt::Key_Escape);
    QCOMPARE(Window.Query(),QString{});
    for (auto Id : {"case","word","path","regex"}) QVERIFY(!Window.findChild<QToolButton*>(Id)->isChecked());
}

void WindowTests::save()
{
    WindowFixture Fixture;
    SearchWindow Window(Fixture.Services());
    Window.Present({Launch::Action::Show,"2026"});
    Window.SetConditions({{"수정","올해","dm:thisyear"}});
    QTRY_VERIFY(Window.isActiveWindow());
    QTRY_COMPARE(Window.Session()->Status(),State::Results);
    QTest::keyClick(&Window,Qt::Key_D,Qt::ControlModifier);
    QTRY_VERIFY(Window.findChild<QDialog*>());
    auto* Dialog = Window.findChild<QDialog*>();
    auto* Name = Dialog->findChild<QLineEdit*>("saveName");
    auto* Ok = Dialog->findChild<QToolButton*>("confirm");
    QCOMPARE(Dialog->findChild<QLineEdit*>("saveQuery")->text(),"2026 dm:thisyear");
    Name->setText("이번 주 문서");
    QVERIFY(!Ok->isEnabled());
    QCOMPARE(Dialog->height(),390);
    Name->setText("2026");
    QVERIFY(Ok->isEnabled());
    Ok->click();
    QCOMPARE(Fixture.settings_.Current().history_.Saved().last().name_,"2026");
    QCOMPARE(Fixture.settings_.Current().history_.Saved().last().query_,"2026 dm:thisyear");
    QTRY_VERIFY(!Window.findChild<QDialog*>());
    Window.findChild<QToolButton*>("content")->click();
    Window.Present({Launch::Action::Show,"색인 서비스"});
    QTRY_VERIFY(Window.isActiveWindow());
    QTest::keyClick(&Window,Qt::Key_D,Qt::ControlModifier);
    QTRY_VERIFY(Window.findChild<QDialog*>());
    Window.findChild<QToolButton*>("confirm")->click();
    QTRY_VERIFY(!Window.findChild<QDialog*>());
    Window.SetConditions({});
    Window.findChild<QToolButton*>("menu4")->click();
    auto* Menu = Window.findChild<QMenu*>();
    QVERIFY(Menu);
    for (auto* A : Menu->actions()) if (A->text() == "색인 서비스") A->trigger();
    Menu->close();
    QTRY_VERIFY(Window.findChild<QToolButton*>("chip") && Window.findChild<QToolButton*>("chip")->isVisible());
    QCOMPARE(Window.Query(),"색인 서비스");
    QCOMPARE(Window.findChild<QToolButton*>("chip")->toolTip(),"dm:thisyear");
}

QTEST_MAIN(WindowTests)
