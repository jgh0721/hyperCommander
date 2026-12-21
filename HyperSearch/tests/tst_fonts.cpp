#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "runtime/fontBinding.hpp"
#include "runtime/hcSettingsReader.hpp"
#include "widgets/previewPane.hpp"
#include "widgets/resultView.hpp"
#include "widgets/settingsDialog.hpp"

/// 외부 라이브러리
#include <fmdock/DockManager.h>
#include <fmdock/DockWidget.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QListWidget>
#include <QSaveFile>
#include <QSpinBox>

using namespace hc::search;

namespace
{
    void push(QWidget* Parent,QString Id)
    {
        auto* Button = Parent->findChild<QAbstractButton*>(Id);
        QVERIFY2(Button && Button->isEnabled(),qPrintable(Id));
        Button->click();
        QCoreApplication::processEvents();
    }

    void choose(QWidget* Parent,QString Id,QString Value)
    {
        auto* Box = Parent->findChild<QComboBox*>(Id);
        QVERIFY2(Box && Box->findData(Value)>=0,qPrintable(Id));
        Box->setCurrentIndex(Box->findData(Value));
    }
}

void WindowTests::fontBinding()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    const auto Path = Fixture.dir_.filePath("HyperCommander.json");
    HcSettingsReader Reader(Fixture.dir_.path());
    QVERIFY(Reader.Product().isEmpty());
    const auto Replace = [&](int Px,QString Family = "Malgun Gothic",bool Dark = false){
        QSaveFile File(Path);
        QVERIFY(File.open(QIODevice::WriteOnly));
        const QJsonObject Fonts{{"list",QJsonObject{{"family",Family},{"pixelSize",Px}}},
            {"dialog",QJsonObject{{"family","Malgun Gothic"},{"pixelSize",17}}}};
        const QJsonObject General{{"themeMode",Dark ? "dark" : "light"},{"monoFontFamily","Consolas"},{"monoFontPx",18}};
        const QJsonObject Data{{"general",General},{"appearance",QJsonObject{{"fonts",Fonts}}}};
        const auto Bytes = QJsonDocument(Data).toJson();
        QCOMPARE(File.write(Bytes),Bytes.size());
        QVERIFY(File.commit());
    };
    const auto Hash = [&]{
        QFile File(Path);
        return File.open(QIODevice::ReadOnly) ? QCryptographicHash::hash(File.readAll(),QCryptographicHash::Sha256) : QByteArray{};
    };
    Services.reader_ = &Reader;
    connect(&Reader,&HcSettingsReader::changed,&Reader,[&]{
        InstallSearchTheme(Reader.Product(),Fixture.settings_.Current().pages_["font"].toObject());
    });
    SearchWindow Window(Services);
    Window.Present({Launch::Action::Show,"2026"});
    auto* View = Window.findChild<ResultView*>();
    QCOMPARE(View->Pitch(),30);
    Replace(22);
    QTRY_COMPARE(View->ListFont().pixelSize(),22);
    QCOMPARE(View->HeaderFont().pixelSize(),22);
    SearchSettings Fresh(Fixture.dir_.filePath("first.json"));
    Fresh.Load({{"font",FontBinding::Initial(Reader.Product())}});
    const auto First = Fresh.Current().pages_["font"].toObject();
    QCOMPARE(First["screen"].toObject()["pixels"].toInt(),17);
    QCOMPARE(First["roles"].toObject()["body"].toInt(),17);
    QCOMPARE(First["mono"].toObject()["pixels"].toInt(),18);
    QVERIFY(Fresh.Apply());
    Fresh.Load({{"font",FontBinding::Initial({})}});
    QCOMPARE(Fresh.Current().pages_["font"].toObject(),First);
    Window.RequestSettings();
    auto* Dialog = Window.findChild<SettingsDialog*>();
    Dialog->SelectPage("look");
    Replace(24,"Missing Search Family",true);
    QTRY_COMPARE(View->ListFont().pixelSize(),24);
    QTRY_VERIFY(themeColorsFor(&Window).isDark());
    auto* Query = Window.findChild<QLineEdit*>("query");
    QVERIFY(Query);
    QTRY_COMPARE(Query->palette().color(QPalette::Text),themeColorsFor(Query)[fm::style::Token::Fg]);
    QTRY_VERIFY(Dialog->findChild<QLabel*>("themeName")->text().contains("다크"));
    QVERIFY(Dialog->findChild<QLineEdit*>("listSummary")->toolTip().contains("Missing Search Family 글꼴이 없어"));
    QVERIFY(View->ListFont().family()!="Missing Search Family");
    qInfo() << "fallback" << View->ListFont().family() << View->Pitch();
    // 교체 직후 같은 경로에 직접 쓰는 저장기도 계속 감시한다.
    QFile Direct(Path);
    QVERIFY(Direct.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(Direct.write("{"),1);
    Direct.close();
    QTest::qWait(180);
    QCOMPARE(View->ListFont().pixelSize(),24);
    auto InPlace = QJsonDocument(Reader.Product()).toJson();
    QVERIFY(InPlace.contains("\"pixelSize\": 24"));
    InPlace.replace("\"pixelSize\": 24","\"pixelSize\": 23");
    QVERIFY(Direct.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(Direct.write(InPlace),InPlace.size());
    Direct.close();
    QTRY_COMPARE(View->ListFont().pixelSize(),23);
    QVERIFY(QFile::remove(Path));
    QTest::qWait(180);
    QCOMPARE(View->ListFont().pixelSize(),23);
    Replace(19);
    QTRY_COMPARE(View->ListFont().pixelSize(),19);
    QTRY_VERIFY(!themeColorsFor(Dialog).isDark());
    const auto Before = Hash();
    Dialog->SelectPage("font");
    choose(Dialog,"list.mode","screen");
    push(Dialog,"apply");
    QCOMPARE(View->ListFont().pixelSize(),15);
    QCOMPARE(Hash(),Before);
    QVERIFY(!Before.isEmpty());
    qInfo() << "HC SHA256" << Before.toHex() << Hash().toHex();
    Replace(26);
    QTRY_COMPARE(Reader.Product()["appearance"].toObject()["fonts"].toObject()["list"].toObject()["pixelSize"].toInt(),26);
    QCOMPARE(View->ListFont().pixelSize(),15);
    choose(Dialog,"list.mode","hc");
    push(Dialog,"ok");
    QCOMPARE(View->ListFont().pixelSize(),26);
}

void WindowTests::appearanceEditing()
{
    WindowFixture Fixture;
    auto Services = Fixture.Services();
    {
        SearchWindow Window(Services);
        Window.Present({Launch::Action::Show,"2026"});
        auto* View = Window.findChild<ResultView*>();
        Window.RequestSettings();
        auto* Dialog = Window.findChild<SettingsDialog*>();
        Dialog->SelectPage("font");
        Dialog->findChild<QSpinBox*>("screen.pixels")->setValue(17);
        choose(Dialog,"list.mode","custom");
        Dialog->findChild<QSpinBox*>("list.pixels")->setValue(25);
        choose(Dialog,"header.mode","custom");
        Dialog->findChild<QSpinBox*>("header.pixels")->setValue(27);
        choose(Dialog,"preview.mode","custom");
        Dialog->findChild<QSpinBox*>("preview.pixels")->setValue(19);
        QCOMPARE(View->Pitch(),30);
        push(Dialog,"apply");
        QCOMPARE(View->ListFont().pixelSize(),25);
        QCOMPARE(Window.findChild<QToolButton*>("case")->font().pixelSize(),17);
        QCOMPARE(Dialog->findChild<QLabel*>("title.font")->font().pixelSize(),23);
        QCOMPARE(View->HeaderFont().pixelSize(),27);
        QCOMPARE(View->Header(0).height(),std::max(33,QFontMetrics(View->HeaderFont()).height()+5));
        QVERIFY(View->Pitch()>30);
        QCOMPARE(fm::style::ThemeManager::instance().monoFontPx(),19);
        push(Dialog,"resetFont");
        push(Dialog,"cancel");
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        QCOMPARE(View->ListFont().pixelSize(),25);
        Window.RequestSettings();
        Dialog = Window.findChild<SettingsDialog*>();
        Dialog->SelectPage("font");
        push(Dialog,"resetFont");
        push(Dialog,"apply");
        QCOMPARE(View->Pitch(),30);
        QCOMPARE(View->HeaderFont(),View->ListFont());
        choose(Dialog,"list.mode","screen");
        Dialog->SelectPage("list");
        auto* Columns = Dialog->findChild<QTableWidget*>("columns");
        QCOMPARE(Columns->item(0,3)->text(),"31 %");
        Columns->item(0,3)->setText("42 %");
        push(Dialog,"apply");
        QCOMPARE(View->Pitch(),24);
        QVERIFY(View->Header(0).width()>View->Header(1).width());
        push(Dialog,"density2");
        push(Dialog,"apply");
        QVERIFY(View->Pitch()>24);
        push(Dialog,"lines1");
        QCOMPARE(Columns->item(1,3)->text(),"—");
        push(Dialog,"apply");
        QVERIFY(View->Pitch()>32);
        push(Dialog,"lines0");
        QCOMPARE(Columns->item(0,3)->text(),"42 %");
        push(Dialog,"density0");
        push(Dialog,"visible4");
        Dialog->SelectPage("dock");
        choose(Dialog,"filter","auto");
        choose(Dialog,"preview","closed");
        push(Dialog,"follow");
        auto* Limit = Dialog->findChild<QSpinBox*>("maxMB");
        QCOMPARE(Limit->value(),64);
        Limit->setValue(3);
        push(Dialog,"ok");
        QVERIFY(View->Pitch()<24);
        QVERIFY(!View->Visible(4));
        QVERIFY(!Window.findChild<PreviewPane*>()->Following());
        auto* Manager = Window.findChild<fm::dock::DockManager*>();
        QVERIFY(Manager->findDockWidget("filtersFrame")->isAutoHidden());
        QVERIFY(Manager->findDockWidget("previewFrame")->isClosed());
    }
    SearchSettings Reload(Fixture.settings_.Path());
    Reload.Load();
    QCOMPARE(Reload.Current().pages_["list"].toObject()["screenWidths"].toArray().first().toInt(),42);
    QCOMPARE(Reload.Current().pages_["dock"].toObject()["maxMB"].toInt(),3);
    QVERIFY(!Reload.Current().pages_["layout"].toObject()["state"].toString().isEmpty());
    Services.settings_ = &Reload;
    SearchWindow Reopened(Services);
    Reopened.Present({Launch::Action::Show,"2026"});
    auto* Manager = Reopened.findChild<fm::dock::DockManager*>();
    QVERIFY(Manager->findDockWidget("filtersFrame")->isAutoHidden());
    QVERIFY(Manager->findDockWidget("previewFrame")->isClosed());
    Reopened.RequestSettings();
    auto* Dialog = Reopened.findChild<SettingsDialog*>();
    Dialog->SelectPage("dock");
    choose(Dialog,"filter","left");
    choose(Dialog,"preview","right");
    push(Dialog,"restore");
    push(Dialog,"ok");
    QVERIFY(!Manager->findDockWidget("filtersFrame")->isAutoHidden());
    QVERIFY(!Manager->findDockWidget("previewFrame")->isClosed());
    QVERIFY(Reload.Current().pages_["layout"].toObject()["state"].toString().isEmpty());
}

void WindowTests::filterEditing()
{
    WindowFixture Fixture;
    SearchWindow Window(Fixture.Services());
    Window.Present({Launch::Action::Show,"2026"});
    Window.RequestSettings();
    auto* Dialog = Window.findChild<SettingsDialog*>();
    Dialog->SelectPage("dock");
    push(Dialog,"editGroups");
    auto* Child = Dialog->findChild<QDialog*>("groupEditor");
    QVERIFY(Child);
    auto* List = Child->findChild<QListWidget*>("groupList");
    const int Count = List->count();
    QCOMPARE(List->currentRow(),1);
    List->setCurrentRow(0);
    QVERIFY(!Child->findChild<QComboBox*>("groupKey")->isEnabled());
    QVERIFY(!Child->findChild<QAbstractButton*>("removeGroup")->isEnabled());
    push(Child,"addGroup");
    QCOMPARE(List->count(),Count+1);
    push(Child,"addItem");
    QVERIFY(!Child->findChild<QAbstractButton*>("groupOk")->isEnabled());
    push(Child,"removeGroup");
    List->setCurrentRow(1);
    push(Child,"copyGroup");
    push(Child,"groupUp");
    QCOMPARE(List->currentRow(),Count-1);
    push(Child,"groupDown");
    QCOMPARE(List->currentRow(),Count);
    auto* Name = Child->findChild<QLineEdit*>("groupName");
    Name->selectAll();
    QTest::keyClicks(Name,"Reports");
    auto* Items = Child->findChild<QTableWidget*>("groupItems");
    Items->item(1,2)->setText("artist:test");
    auto* Ok = Child->findChild<QAbstractButton*>("groupOk");
    QVERIFY(!Ok->isEnabled());
    Items->item(1,2)->setText("ext:pdf");
    Items->item(1,1)->setText("PDF");
    QVERIFY(Ok->isEnabled());
    push(Child,"groupOk");
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    QCOMPARE(Fixture.settings_.Current().facets_.size(),Count);
    push(Dialog,"apply");
    const auto Groups = Fixture.settings_.Current().facets_;
    QCOMPARE(Groups.size(),Count+1);
    const auto& Last = Groups.last();
    QCOMPARE(Last.title_,"Reports");
    const auto Option = Last.options_[1];
    QCOMPARE(Option.expression_,"ext:pdf");
    const auto Id = "facet."+Last.id_+"."+Option.id_;
    auto* Entry = Window.findChild<QAbstractButton*>(Id);
    QVERIFY(Entry);
    QCOMPARE(Entry->text(),"PDF");
    push(Dialog,"editGroups");
    Child = Dialog->findChild<QDialog*>("groupEditor");
    push(Child,"reset");
    push(Child,"groupCancel");
    push(Dialog,"apply");
    QCOMPARE(Fixture.settings_.Current().facets_.size(),Count+1);
    push(Dialog,"resetGroups");
    push(Dialog,"ok");
    QCOMPARE(Fixture.settings_.Current().facets_.size(),Count);
    QVERIFY(!Window.findChild<QAbstractButton*>(Id));
}
