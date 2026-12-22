#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "runtime/backgroundController.hpp"
#include "widgets/settingsDialog.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHeaderView>
#include <QShortcut>
#include <QSpinBox>

using namespace hc::search;

namespace
{
    void click(QWidget& Parent,QString Name)
    {
        auto* Button = Parent.findChild<QAbstractButton*>(Name);
        QVERIFY2(Button && Button->isEnabled(),qPrintable(Name));
        Button->click();
        QCoreApplication::processEvents();
    }

    void geometry(QWidget& Root,QString Name,QRect Expected)
    {
        auto* W = Root.findChild<QWidget*>(Name);
        QVERIFY2(W && W->isVisible(),qPrintable(Name));
        const QRect Actual(W->mapTo(&Root,QPoint()),W->size());
        QCOMPARE(Actual,Expected);
    }
}

void WindowTests::settingsBoards_data()
{
    QTest::addColumn<QString>("Id");
    for (const auto Page : {"general","dark","list","font","dock","look","group-edit","search","complete","keys","about","key-capture","key-conflict",
        "hotkey-fail","saved-add","saved-rename"}) {
        const QString State = QString("settings-")+Page;
        QTest::newRow(qPrintable(State)) << State;
    }
}

void WindowTests::settingsBoards()
{
    QFETCH(QString,Id);
    WindowFixture Fixture;
    auto Services = Fixture.Services(Id=="settings-dark" ? "main-dark" : "");
    for (int I=0;I<10;++I)
        Fixture.settings_.Draft().history_.Record(QString::number(I),SearchHistory::Event::Enter);
    QVERIFY(Fixture.settings_.Apply());
    if (Id.endsWith("hotkey-fail")) Fixture.settings_.Runtime().error_ = tray::Failure.arg("Ctrl+Alt+Space").arg(1409);
    QJsonArray Volumes;
    int N=0;
    for (const auto Root : {"C:/","D:/","E:/"}) {
        const int Counts[]{1102331,3341870,260114};
        Volumes.append(QJsonObject{{"root",Root},{"entries",Counts[N++]},{"state","ready"}});
    }
    SettingsDialog Dialog(nullptr,Services,{{"volumes",Volumes},{"content",QJsonObject{{"state","disabled"}}}});
    Dialog.show();
    Dialog.activateWindow();
    QVERIFY(QTest::qWaitForWindowExposed(&Dialog));
    const bool Edit = Id.contains("key-") && !Id.contains("hotkey");
    const bool Saved = Id.contains("saved-");
    const bool Rename = Id.endsWith("rename");
    const bool Group = Id.endsWith("group-edit");
    const auto Page = Group ? QString("dock") : Edit ? QString("keys") : Saved ? QString("complete") : Id.mid(9);
    Dialog.SelectPage(Page);
    QDialog* Child = nullptr;
    if (Edit) {
        click(Dialog,"changeKey");
        auto* Input = Dialog.findChild<fm::ui::KeyCaptureEdit*>();
        QVERIFY(Input->isCapturing());
        if (Id.endsWith("conflict")) QTest::keyClick(Input,Qt::Key_Q,Qt::ControlModifier);
    } else if (Group) {
        click(Dialog,"editGroups");
        Child = Dialog.findChild<QDialog*>("groupEditor");
        QVERIFY(Child);
        QVERIFY(QTest::qWaitForWindowExposed(Child));
    } else if (Saved) {
        click(Dialog,Rename ? "rename" : "add");
        Child = Dialog.findChild<QDialog*>("savedEditor");
        QVERIFY(Child);
        if (!Rename) Child->findChild<QLineEdit*>("query")->setText("ext:pdf;docx dm:lastweek");
        QVERIFY(QTest::qWaitForWindowExposed(Child));
    }
    QTest::qWait(60);
    const auto Root = qEnvironmentVariable("HC_SRH_CAPTURE");
    const auto Design = qEnvironmentVariable("HC_SRH_DESIGN");
    const auto Dpr = Dialog.devicePixelRatioF();
    auto Product = Dialog.grab().toImage();
    if (Child) {
        QPainter P(&Product);
        P.drawPixmap(Group ? QPoint(140,32) : Rename ? QPoint(380,240) : QPoint(320,170),Child->grab());
    }
    if (!Root.isEmpty() && !Design.isEmpty()) {
        const auto Path = Design+"/states/"+Id;
        const QImage Reference(Path+".png");
        QCOMPARE(Reference.size(),QSize(1200,800));
        QCOMPARE(Product.size(),QSize(qRound(1200*Dpr),qRound(800*Dpr)));
        QImage Pair(2400,800,QImage::Format_RGB32);
        QPainter P(&Pair);
        P.drawImage(0,0,Reference);
        P.drawImage(1200,0,Product);
        P.end();
        QVERIFY(Pair.save(Root+"/"+Id+".png"));
        if (Dpr>1) QVERIFY(Product.save(Root+"/"+Id+"-native.png"));
        QFile Dump(Path+".json");
        QVERIFY(Dump.open(QIODevice::ReadOnly));
        QList<QRect> Areas;
        QHash<QString,QRect> Layout;
        for (const auto& V : QJsonDocument::fromJson(Dump.readAll()).object()["items"].toArray()) {
            const auto A = V.toObject();
            const auto Type = A["path"].toString().section(" > ",-1);
            const QRect Rect(A["x"].toInt(),A["y"].toInt(),A["w"].toInt(),A["h"].toInt());
            if (Type.startsWith("section.card")) Areas.append(Rect);
            if (Type=="div.df" && Rect.width()!=1200) continue;
            Layout.insert(Type,Rect);
        }
        QCOMPARE(Layout["div.tbar"],QRect(0,0,1200,32));
        QCOMPARE(Layout["nav.nav"],QRect(0,32,256,704));
        QCOMPARE(Layout["div.df"],QRect(0,736,1200,64));
        if (Layout.contains("span.tgl.on")) geometry(Dialog,"globalEnabled",Layout["span.tgl.on"]);
        const auto Current = Page=="dark" || Page=="hotkey-fail" ? QString("general") : Page;
        const auto* Title = Dialog.findChild<QLabel*>("title."+Current);
        QCOMPARE(Title->font().pixelSize(),20);
        if (!Edit) geometry(Dialog,"title."+Current,{288,56,Current=="font" ? 661 : 880,28});
        for (auto* W : Dialog.findChildren<QWidget*>()) {
            if (!W->isVisible() || !W->property("card").toBool()) continue;
            const bool Detail = Group && Child->isAncestorOf(W);
            const QRect R(Detail ? W->mapTo(Child,QPoint())+QPoint(140,32) : W->mapTo(&Dialog,QPoint()),W->size());
            QVERIFY2(Areas.removeOne(R),qPrintable(W->objectName()));
            const auto* Head = W->findChild<QLabel*>(W->objectName()+".title");
            QCOMPARE(Head->height(),W->objectName()=="groupDetail" ? 26 : 40);
            QCOMPARE(Head->font().pixelSize(),15);
        }
        QVERIFY(Areas.empty());
        const auto& C = themeColorsFor(&Dialog);
        const auto Color = [&](int X,int Y,T Token){
            QCOMPARE(Reference.pixelColor(X,Y),C[Token]);
            QCOMPARE(Product.pixelColor(qRound(X*Dpr),qRound(Y*Dpr)),C[Token]);
        };
        for (auto* Table : Dialog.findChildren<QTableWidget*>()) {
            if (!Table->isVisible()) continue;
            QCOMPARE(Table->horizontalHeader()->height(),32);
            QCOMPARE(Table->rowHeight(0),32);
        }
        if (!Group) Color(246,95,T::Surface);
        if (!Group) Color(270,710,T::Win);
        if (!Group) Color(750,748,T::Foot);
        if (!Group) Color(255,570,T::Grid);
        if (Group) {
            Color(690,751,T::Foot);
            Color(820,67,T::Surface);
            Color(810,691,T::Win);
        }
        else Color(268,31,T::Grid);
        if (!Group) Color(255,736,T::Line);
        if (Current=="general") Color(937,193,T::Accent);
        if (!Group) Color(20,769,T::Ok);
        if (!Group) Color(1,Dialog.findChild<QAbstractButton*>("nav."+(Page=="dark" || Page=="hotkey-fail" ? QString("general") : Page))->y()+15,T::Accent);
        qInfo() << Id << "DPR" << Dpr << Product.size();
    }
    geometry(Dialog,"settingsClose",{1152,0,48,32});
    geometry(Dialog,"settingsFind",{16,48,223,32});
    geometry(Dialog,"cancel",{918,753,83,32});
    geometry(Dialog,"apply",{1008,753,83,32});
    geometry(Dialog,"ok",{1099,753,85,32});
    if (Page=="keys") {
        geometry(Dialog,"keyTable",{288,Edit ? 56 : 184,880,322});
        if (Edit) geometry(Dialog,"captureField",{481,483,260,32});
    } else if (Page=="complete") geometry(Dialog,"savedTable",{305,475,846,130});
    else if (Page=="search") geometry(Dialog,"scope",{481,177,320,32});
    else if (Page=="about") geometry(Dialog,"openIndex",{481,297,206,32});
    else if (Page=="list") geometry(Dialog,"columns",{305,459,846,194});
    else if (Page=="font") {
        geometry(Dialog,"roleTable",{305,273,846,162});
        geometry(Dialog,"areaTable",{305,525,846,130});
        const auto* Table = Dialog.findChild<QTableWidget*>("roleTable");
        const int Sizes[]{15,16,20,12};
        for (int I=0;I<4;++I) {
            const auto Font = Table->item(I,1)->font();
            QCOMPARE(Font.pixelSize(),Sizes[I]);
            qInfo() << "sample" << QFontInfo(Font).family() << Sizes[I] << QFontMetrics(Font).height();
        }
    } else if (Page=="dock") geometry(Dialog,"facetTable",{305,387,846,194});
    else if (Page=="look") geometry(Dialog,"hcTheme",{481,339,206,32});
    else {
        geometry(Dialog,"startup.label57",{305,183,160,20});
        geometry(Dialog,"open",{481,177,222,32});
        geometry(Dialog,"globalEnabled",{929,185,32,16});
        if (Id.endsWith("hotkey-fail")) {
            geometry(Dialog,"keyFailed",{753,277,160,20});
            geometry(Dialog,"keyWarning",{929,259,16,16});
            geometry(Dialog,"keyError",{953,257,198,60});
        }
    }
    if (Group) {
        QCOMPARE(Child->size(),QSize(920,728));
        geometry(*Child,"saveHeader",{17,17,852,48});
        geometry(*Child,"groupItems",{350,300,536,290});
        QTest::keyClick(Child,Qt::Key_Escape);
    } else if (Child) {
        geometry(*Child,"saveHeader",{17,17,Rename ? 412 : 492,48});
        geometry(*Child,"saveName",Rename ? QRect(17,125,446,32) : QRect(193,97,350,32));
        QTest::keyClick(Child,Qt::Key_Escape);
        QVERIFY(Dialog.isVisible());
    }
}

void WindowTests::settingsEditing()
{
    WindowFixture Fixture;
    SettingsDialog Dialog(nullptr,Fixture.Services(),{});
    Dialog.show();
    Dialog.activateWindow();
    QVERIFY(QTest::qWaitForWindowExposed(&Dialog));
    auto* Find = Dialog.findChild<QLineEdit*>("settingsFind");
    QTest::keyClick(&Dialog,Qt::Key_F,Qt::ControlModifier);
    QTRY_VERIFY(Find->hasFocus());
    Find->setText("즐겨찾기");
    QVERIFY(Dialog.findChild<QWidget*>("saved")->isVisible());
    QTest::keyClick(Find,Qt::Key_Escape);
    QVERIFY(Find->text().isEmpty());
    Find->setText("Everything");
    QTest::keyClick(Find,Qt::Key_Return);
    QCOMPARE(Dialog.focusWidget()->objectName(),"pageSize");
    Find->clear();
    auto* Nav = Dialog.findChild<QAbstractButton*>("nav.general");
    QTest::keyClick(Nav,Qt::Key_Down);
    QVERIFY(Dialog.findChild<QWidget*>("match")->isVisible());
    click(Dialog,"option1");
    Dialog.findChild<QSpinBox*>("pageSize")->setValue(124);
    Dialog.SelectPage("complete");
    const auto Count = Dialog.Draft().history_.Saved().size();
    click(Dialog,"clearHistory");
    QVERIFY(Dialog.Draft().history_.Recent().empty());
    QVERIFY(!Fixture.settings_.Current().history_.Recent().empty());
    click(Dialog,"add");
    auto* Editor = Dialog.findChild<QDialog*>("savedEditor");
    QVERIFY(Editor);
    auto* Name = Editor->findChild<QLineEdit*>("saveName");
    auto* Query = Editor->findChild<QLineEdit*>("query");
    Query->setFocus();
    QTest::keyClicks(Query,"ex");
    QVERIFY(Editor->findChild<QWidget*>("queryCompleter")->isVisible());
    QTest::keyClick(Query,Qt::Key_Escape);
    QVERIFY(Editor->isVisible());
    Query->setText("ext:docx");
    Name->setText("이번 주 문서");
    QVERIFY(!Editor->findChild<QAbstractButton*>("confirm")->isEnabled());
    Name->setText("시험");
    Editor->findChild<QComboBox*>("saveScope")->setCurrentIndex(1);
    click(*Editor,"confirm");
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    QCOMPARE(Dialog.Draft().history_.Saved().size(),Count+1);
    click(Dialog,"up");
    click(Dialog,"rename");
    Editor = Dialog.findChild<QDialog*>("savedEditor");
    QVERIFY(Editor);
    Editor->findChild<QLineEdit*>("saveName")->setText("수정");
    click(*Editor,"confirm");
    QCOMPARE(Dialog.Draft().history_.Saved()[Count-1].scope_,"C:/");
    QCOMPARE(Dialog.Draft().history_.Saved()[Count-1].name_,"수정");
    Dialog.SelectPage("keys");
    click(Dialog,"changeKey");
    auto* Capture = Dialog.findChild<fm::ui::KeyCaptureEdit*>();
    QTest::keyClick(Capture,Qt::Key_Escape);
    QVERIFY(!Capture->isVisible());
    click(Dialog,"changeKey");
    QTest::keyClick(Capture,Qt::Key_Q,Qt::ControlModifier);
    click(Dialog,"assign");
    QCOMPARE(Dialog.Draft().pages_["keys"].toObject()["preview"].toString(),"Ctrl+Q");
    click(Dialog,"take");
    QCOMPARE(Dialog.Draft().pages_["keys"].toObject()["preview"].toString(),"");
    QCOMPARE(Dialog.Draft().pages_["keys"].toObject()["refine"].toString(),"Ctrl+Q");
    click(Dialog,"apply");
    QCOMPARE(Fixture.settings_.Current().pages_["search"].toObject()["pageSize"].toInt(),124);
    click(Dialog,"resetKeys");
    Dialog.SelectPage("complete");
    click(Dialog,"delete");
    QCOMPARE(Dialog.Draft().history_.Saved().size(),Count);
    QTest::keyClick(&Dialog,Qt::Key_Escape);
    QVERIFY(!Dialog.isVisible());
    SearchSettings Reload(Fixture.settings_.Path());
    QCOMPARE(Reload.Load(),SearchSettings::LoadResult::Loaded);
    QCOMPARE(Reload.Current().history_.Saved().size(),Count+1);
    QCOMPARE(Reload.Current().pages_["keys"].toObject()["refine"].toString(),"Ctrl+Q");
    QCOMPARE(Reload.Current().pages_["search"].toObject()["options"].toInt(),2);
    QVERIFY(Reload.Current().history_.Recent().isEmpty());
}

void WindowTests::settingsEffects()
{
    struct TestKeys final : Hotkeys {
        QString value_;
        quint32 Bind(const QString& Key) override {
            if (Key=="Ctrl+F8") return 1409;
            value_ = Key;
            return 0;
        }
        void Release() override { value_.clear(); }
    } Keys;
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    bool Applied = false, Deny = false;
    LoginEntry Login;
    Login.stage_ = [&](bool Enable,std::function<void()>& Undo) -> quint32 {
        Undo = [&,Before = Applied]{ Applied = Before; };
        Applied = Enable;
        return Deny ? 5 : 0;
    };
    BackgroundController Control(Fixture.settings_,Keys,Login,[](const auto&){});
    Control.Start({Launch::Action::Background});
    QCOMPARE(Keys.value_,"Ctrl+Alt+Space");
    QVERIFY(Applied);
    Services.apply_ = [&Control](Preferences Draft){ return Control.ApplySettings(std::move(Draft)); };
    SettingsDialog Dialog(nullptr,Services,{});
    Dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&Dialog));
    const auto Global = [&](Qt::Key Key) {
        click(Dialog,"changeGlobal");
        QTest::keyClick(Dialog.findChild<fm::ui::KeyCaptureEdit*>(),Key,Qt::ControlModifier);
        click(Dialog,"assign");
        click(Dialog,"ok");
    };
    Global(Qt::Key_F8);
    QVERIFY(Dialog.isVisible());
    QCOMPARE(Keys.value_,"Ctrl+Alt+Space");
    QVERIFY(Dialog.findChild<QLabel*>("keyError")->text().contains("1409"));
    QCOMPARE(Dialog.Draft().pages_["keys"].toObject()["global"].toString(),"Ctrl+F8");
    Deny = true;
    click(Dialog,"logon");
    Global(Qt::Key_F9);
    QVERIFY(Dialog.isVisible() && Applied);
    QVERIFY(Dialog.findChild<QLabel*>("loginError")->text().contains("(5)"));
    QCOMPARE(Keys.value_,"Ctrl+Alt+Space");
    Deny = false;
    const auto Path = Fixture.settings_.Path();
    QVERIFY(QFile::rename(Path,Path+".hold"));
    QVERIFY(QDir().mkdir(Path));
    click(Dialog,"apply");
    QVERIFY(Dialog.isVisible() && Applied);
    QCOMPARE(Keys.value_,"Ctrl+Alt+Space");
    QCOMPARE(Fixture.settings_.Current().pages_["keys"].toObject()["global"].toString(),"Ctrl+Alt+Space");
    QVERIFY(QDir().rmdir(Path));
    QVERIFY(QFile::rename(Path+".hold",Path));
    click(Dialog,"apply");
    QCOMPARE(Keys.value_,"Ctrl+F9");
    QVERIFY(!Applied);
    click(Dialog,"resident");
    click(Dialog,"ok");
    QVERIFY(!Control.Resident());
    QVERIFY(Keys.value_.isEmpty() && !Applied);
    QVERIFY(!Dialog.isVisible());
    Control.Stop();
}

void WindowTests::settingsIntegration()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    SearchWindow Window(Services);
    Window.Present({Launch::Action::Show,QString("report"),QString("D:/")});
    QVERIFY(QTest::qWaitForWindowExposed(&Window));
    Window.RequestSettings();
    auto* Dialog = Window.findChild<SettingsDialog*>();
    QVERIFY(Dialog && Dialog->isVisible());
    Dialog->SelectPage("list");
    auto* Auto = Dialog->findChild<QAbstractButton*>("lines2");
    QVERIFY(Auto && Auto->isVisible());
    QCOMPARE(Auto->text(), "자동");
    Auto->click();
    QCOMPARE(Dialog->Draft().pages_["list"].toObject()["lines"].toInt(),3);
    Dialog->SelectPage("search");
    Dialog->findChild<QComboBox*>("scope")->setCurrentIndex(1);
    Dialog->SelectPage("complete");
    click(*Dialog,"confirmedOnly");
    click(*Dialog,"delete");
    Dialog->SelectPage("keys");
    Dialog->findChild<QTableWidget*>("keyTable")->setCurrentCell(8,0);
    click(*Dialog,"changeKey");
    QTest::keyClick(Dialog->findChild<fm::ui::KeyCaptureEdit*>(),Qt::Key_F8);
    click(*Dialog,"assign");
    click(*Dialog,"ok");
    QCOMPARE(Window.Scope(),"D:/");
    auto* ToolbarAuto = Window.findChild<QAbstractButton*>("autoLines");
    QVERIFY(ToolbarAuto && ToolbarAuto->isVisible() && ToolbarAuto->isChecked());
    QCOMPARE(ToolbarAuto->text(),"자동");
    bool Bound = false;
    for (auto* Key : Window.findChildren<QShortcut*>("searchCommand")) {
        Bound |= Key->key()==QKeySequence("F8");
        QVERIFY(Key->key()!=QKeySequence("F5"));
    }
    QVERIFY(Bound);
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    Window.Present({Launch::Action::Show,QString("2026")});
    QTRY_VERIFY(Fixture.settings_.Current().history_.Recent().contains("2026"));
    QCOMPARE(Fixture.settings_.Current().history_.Saved().size(),2);
    Window.activateWindow();
    QTRY_VERIFY(Window.isActiveWindow());
    QTest::keyClick(&Window,Qt::Key_D,Qt::ControlModifier);
    auto* Save = Window.findChild<QDialog*>("saveDialog");
    QVERIFY(Save);
    Save->findChild<QLineEdit*>("saveName")->setText("현재 검색");
    click(*Save,"confirm");
    Window.RequestSettings();
    Dialog = Window.findChild<SettingsDialog*>();
    QCOMPARE(Dialog->Draft().history_.Saved().last().name_,"현재 검색");
    QCOMPARE(Dialog->Draft().history_.Saved().size(),3);
    click(*Dialog,"cancel");
}
