#include "stdafx.h"
#include "peerTests.hpp"

/// 모듈
#include "core/searchText.hpp"
#include "runtime/previewController.hpp"
#include "widgets/facetList.hpp"
#include "widgets/previewPane.hpp"
#include "widgets/queryCompleter.hpp"
#include "widgets/queryEdit.hpp"
#include "widgets/resultView.hpp"
#include "widgets/settingsDialog.hpp"

/// 고유 라이브러리
#include "UniqueLibs/remote/locationMime.hpp"

/// 외부 라이브러리
#include <fmfilelist/FileListView.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QClipboard>
#include <QMenu>
#include <QMimeData>
#include <QScrollBar>

using namespace hc;
using namespace hc::search;
using namespace hc::search::test;
using Link = SearchSession::Pc::Link;

namespace
{
    QString named(const QWidget& Window, const char* Id)
    {
        const auto* Widget = Window.findChild<QWidget*>(Id);
        return Widget ? Widget->accessibleName() : QString("(없음)");
    }

    QAbstractButton* button(const QWidget& Window, const QString& Id) { return Window.findChild<QAbstractButton*>(Id); }

    QMenu* menu(const QWidget& Window)
    {
        for (auto* Menu : Window.findChildren<QMenu*>("popup")) if (Menu->isVisible()) return Menu;
        return nullptr;
    }

    QMenu* rowMenu(const SearchWindow& Window)
    {
        emit Window.findChild<ResultView*>()->contextRequested(-1,{10,10});
        return menu(Window);
    }

    QAction* action(const QMenu* Menu, const QString& Id)
    {
        for (auto* Item : Menu->actions()) {
            if (Item->objectName() == Id) return Item;
            if (Item->menu()) if (auto* Found = action(Item->menu(),Id)) return Found;
        }
        return nullptr;
    }

    // 행 메뉴에서 명령을 실행한다. 흐린 명령이면 거짓이다.
    bool run(const SearchWindow& Window, const QString& Id)
    {
        auto* Menu = rowMenu(Window);
        auto* Item = action(Menu,Id);
        const bool On = Item && Item->isEnabled();
        if (On) Item->trigger();
        Menu->close();
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        return On;
    }

    int row(const SearchWindow& Window, const QString& Path, quint32 Source)
    {
        const auto& Rows = Window.Session()->Cache().Rows();
        for (int I = 0; I < Rows.size(); ++I) if (Rows[I].path_ == Path && Rows[I].source_ == Source) return I;
        return -1;
    }

    QStringList facets(const SearchWindow& Window, const QString& Group)
    {
        QStringList Values;
        for (auto* Item : Window.findChild<FacetList*>()->findChildren<QAbstractButton*>())
            if (Item->objectName().startsWith("facet."+Group+'.')) Values << Item->accessibleName();
        return Values;
    }

    QStringList banner(const SearchWindow& Window)
    {
        const auto* Strip = Window.findChild<QWidget*>("banner");
        if (!Strip || Strip->parentWidget()->isHidden()) return {};
        QStringList Text{Strip->accessibleName()};
        for (const auto* Id : {"notice","notice2"}) if (!button(Window,Id)->isHidden()) Text << button(Window,Id)->text();
        return Text;
    }

    const QString Same = "D:/자료/견적서.xlsx";
}

// 다른 PC를 고르지 않으면 등록한 PC가 있어도 지금과 같은 길로만 찾는다.
void PeerTests::localOnly()
{
    PeerFixture F;
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서"});
    QVERIFY(Settle(Window));
    QVERIFY(!Window.Session()->Many());
    QCOMPARE(Window.Session()->Cache().Total(),5u);
    QCOMPARE(Window.Scope(),QString());
    QCOMPARE(button(Window,"scope")->text(),"모든 볼륨 (C: D: E:)");
    QVERIFY(!Window.findChild<ResultView*>()->Visible(ResultModel::Pc));
    QVERIFY(facets(Window,"pc").empty());
    QVERIFY(banner(Window).empty());
    QVERIFY2(!named(Window,"resultFooter").contains("작업실"),qPrintable(named(Window,"resultFooter")));
    QTest::qWait(350);
    QCOMPARE(F.PeerCalls(),0);
}

// 메뉴를 열고 PC를 살펴보는 동안에는 다른 PC에 접속하지 않는다.
void PeerTests::scopeMenu()
{
    PeerFixture F;
    F.connected_ = {F.work_->id_};
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서","D:/문서"});
    QVERIFY(Settle(Window));
    button(Window,"scope")->click();
    auto* Menu = menu(Window);
    QVERIFY(Menu);
    QStringList Text;
    for (const auto* Item : Menu->actions()) {
        if (Item->isSeparator() && Item->text().isEmpty()) { Text << "-"; continue; }
        const auto Note = Item->isSeparator() ? Item->property("state").toString() : Item->property("keyLabel").toString();
        Text << (Item->isChecked() ? "v " : "") + Item->text() + (Note.isEmpty() ? QString{} : " | " + Note);
    }
    qInfo().noquote() << Text.join('\n');
    QCOMPARE(Text,QStringList({"내 PC","모든 볼륨 (C: D: E:)","v HC 현재 폴더 | D:\\문서","D:\\내려받기 | 즐겨찾기","-",
        "작업실 PC | 연결됨","모든 볼륨","D:\\프로젝트 | 즐겨찾기","-","노트북 | 연결 안 됨","모든 볼륨 | 고르면 연결","-",
        "연결된 모든 PC | 2대","-","PC 추가…"}));
    QTest::qWait(300);
    QCOMPARE(F.PeerCalls(),0);

    // 고른 뒤에도 메뉴가 남아 여러 곳을 이어서 고른다.
    const auto Click = [&](int Index) {
        QTest::mouseClick(Menu,Qt::LeftButton,{},Menu->actionGeometry(Menu->actions()[Index]).center());
    };
    Click(6);
    QVERIFY(Menu->isVisible());
    QVERIFY(Menu->actions()[2]->isChecked() && Menu->actions()[6]->isChecked());
    QCOMPARE(SearchScope::Parse(Window.Scope()).places_.size(),2);
    QVERIFY(Settle(Window));
    QVERIFY(F.work_->calls_ > 0);
    QCOMPARE(F.note_->calls_,0);
    QCOMPARE(button(Window,"scope")->text(),"내 PC · 작업실 PC");
    // 같은 PC에서는 한 곳만 고른다.
    Click(7);
    QVERIFY(!Menu->actions()[6]->isChecked() && Menu->actions()[7]->isChecked());
    Click(2);
    QCOMPARE(Window.Scope(),PeerUri(F.work_->id_,"D:/프로젝트"));
    QCOMPARE(button(Window,"scope")->text(),"작업실 PC · D:\\프로젝트");
    // 마지막 한 곳은 꺼지지 않는다.
    Click(7);
    QCOMPARE(Window.Scope(),PeerUri(F.work_->id_,"D:/프로젝트"));
    Click(12);
    QCOMPARE(button(Window,"scope")->text(),"연결된 모든 PC (2대)");
    QCOMPARE(F.note_->calls_,0);
    Menu->close();
}

// 등록한 PC가 없으면 메뉴와 단추가 전과 같다.
void PeerTests::noPeers()
{
    PeerFixture F;
    F.registered_.clear();
    F.folders_ = {"D:/내려받기"};
    SearchWindow Window(F.Services());
    Window.resize(1440,900);
    Window.Present({Launch::Action::Show,"견적서"});
    QVERIFY(Settle(Window));
    QCOMPARE(button(Window,"scope")->width(),216);
    button(Window,"scope")->click();
    auto* Menu = menu(Window);
    QStringList Text;
    for (const auto* Item : Menu->actions()) Text << Item->text();
    QCOMPARE(Text,QStringList({"모든 볼륨","HC 현재 폴더","D:\\내려받기"}));
    QCOMPARE(Menu->width(),280);
    Menu->actions()[2]->trigger();
    QCOMPARE(Window.Scope(),"D:/내려받기");
    Menu->close();
}

void PeerTests::otherOnly()
{
    PeerFixture F;
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",PeerUri(F.work_->id_,{})});
    QVERIFY(Settle(Window));
    QCOMPARE(Window.Session()->Cache().Total(),8u);
    QCOMPARE(F.mine_->calls_,0);
    QCOMPARE(F.note_->calls_,0);
    QCOMPARE(button(Window,"scope")->text(),"작업실 PC · 모든 볼륨");
    for (const auto& Row : Window.Session()->Cache().Rows()) QCOMPARE(Row.source_,Window.Session()->Number(F.work_->id_));

    // 폴더를 고르면 그 PC에는 경로만 보낸다.
    Window.Present({Launch::Action::Show,"견적서",PeerUri(F.work_->id_,"D:/프로젝트/납품")});
    QVERIFY(Settle(Window));
    QCOMPARE(Window.Session()->Cache().Total(),4u);
    QCOMPARE(F.work_->scopes_.last(),"D:/프로젝트/납품");
    QCOMPARE(F.mine_->calls_,0);
}

void PeerTests::together()
{
    PeerFixture F;
    F.connected_ = {F.work_->id_};
    F.mine_->delayMs_ = 2;
    F.work_->delayMs_ = 14;
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    auto* View = Window.findChild<ResultView*>();
    QTRY_COMPARE(View->Model()->rowCount(),13);
    QStringList Rows;
    for (int I = 0; I < 13; ++I) Rows << View->Model()->index(I,ResultModel::Name).data().toString() + '|'
        + View->Model()->index(I,ResultModel::Pc).data().toString();
    QCOMPARE(Rows,QStringList({"견적서 v2.xlsx|작업실 PC","견적서 모음|내 PC","견적서 모음.zip|작업실 PC","견적서 서식.docx|내 PC",
        "견적서 서식.docx|작업실 PC","견적서.xlsx|내 PC","견적서.xlsx|작업실 PC","견적서_검토.pdf|작업실 PC","견적서_최종.pdf|내 PC",
        "납품 견적서.pdf|작업실 PC","설비 견적서.pdf|작업실 PC","설비 견적서.xlsx|내 PC","운송 견적서.docx|작업실 PC"}));
    QVERIFY(View->Visible(ResultModel::Pc));
    QCOMPARE(named(Window,"resultFooter"),"일치 13개 · 내 PC 5 · 작업실 PC 8 모두 받음 · 이름 ↑");
    QCOMPARE(facets(Window,"pc"),QStringList({"내 PC 5","작업실 PC 8"}));
    qInfo() << facets(Window,"vol") << named(Window,"status");
    QCOMPARE(facets(Window,"vol"),QStringList({"내 PC C: 0","내 PC D: 5","내 PC E: 0","작업실 PC C: 0","작업실 PC D: 6","작업실 PC E: 2"}));
    const auto Status = named(Window,"status");
    QVERIFY2(QRegularExpression("내 PC \\d+(\\.\\d)? ms · 작업실 PC \\d+(\\.\\d)? ms").match(Status).hasMatch(),qPrintable(Status));
    QVERIFY2(Status.contains("내 PC · C: D: E:, 작업실 PC · C: D: E:, 노트북 · 연결 안 됨"),qPrintable(Status));
    QCOMPARE(F.note_->calls_,0);
    QVERIFY(banner(Window).empty());

    // 한 PC가 늦으면 온 결과부터 보이고, 덜 온 PC를 알린다.
    F.work_->delayMs_ = 900;
    Window.Present({Launch::Action::Show,"견적서"});
    QTRY_VERIFY_WITH_TIMEOUT(named(Window,"resultFooter").contains("작업실 PC 찾는 중"),700);
    QTRY_COMPARE_WITH_TIMEOUT(View->Model()->rowCount(),5,700);
    QVERIFY2(named(Window,"status").contains("작업실 PC 찾는 중"),qPrintable(named(Window,"status")));
    Window.Select(row(Window,"D:/내려받기/견적서.xlsx",0));
    QTRY_COMPARE_WITH_TIMEOUT(View->Model()->rowCount(),13,3000);
    // 사이에 행이 끼어도 고른 파일은 그대로다.
    QCOMPARE(View->Current(),row(Window,"D:/내려받기/견적서.xlsx",0));
    F.work_->delayMs_ = 0;
}

// 두 PC에 같은 경로가 있어도 선택, 경로 복사, 보내기, 미리 보기가 섞이지 않는다.
void PeerTests::samePath()
{
    PeerFixture F;
    F.mine_->rows_ = {Entry(Same,100,"2026-12-01 09:00:00")};
    F.work_->rows_ = {Entry(Same,200,"2026-12-02 09:00:00")};
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    auto* View = Window.findChild<ResultView*>();
    QTRY_COMPARE(View->Model()->rowCount(),2);
    const auto Number = Window.Session()->Number(F.work_->id_);
    const int Mine = row(Window,Same,0), Other = row(Window,Same,Number);
    QVERIFY(Mine >= 0 && Other >= 0 && Mine != Other);
    const auto Uri = F.work_->Uri(Same);

    Window.Select(Other);
    QCOMPARE(View->Selected(),QList<int>{Other});
    auto* Pane = Window.findChild<PreviewPane*>();
    QTRY_COMPARE(Pane->Origin().uri_,Uri);
    QCOMPARE(Pane->Origin().pc_,"작업실 PC");
    QVERIFY(run(Window,"full"));
    QCOMPARE(QApplication::clipboard()->text(),Uri);
    QVERIFY(run(Window,"parent"));
    QCOMPARE(QApplication::clipboard()->text(),F.work_->Uri("D:/자료"));
    QVERIFY(run(Window,"fileName"));
    QCOMPARE(QApplication::clipboard()->text(),"견적서.xlsx");
    QVERIFY(run(Window,"copyFiles"));
    const auto* Data = QApplication::clipboard()->mimeData();
    QCOMPARE(remote::DecodeLocations(Data->data(remote::LocationMime)),QStringList{Uri});
    // 다른 프로그램이 이 PC의 같은 경로로 붙여 넣지 못하게 한다.
    QVERIFY(!Data->hasUrls() && !Data->hasText());
    QVERIFY(run(Window,"send"));
    QTRY_COMPARE(F.sent_.size(),1);
    QCOMPARE(F.sent_[0].folder_,F.work_->Uri("D:/자료"));
    QCOMPARE(F.sent_[0].cursor_,"견적서.xlsx");
    QVERIFY(run(Window,"location"));
    QTRY_COMPARE(F.sent_.size(),2);
    QCOMPARE(F.sent_[1].folder_,F.work_->Uri("D:/자료"));
    QVERIFY(run(Window,"open"));
    QCOMPARE(F.opened_,QStringList{Uri});
    // HyperViewer가 다루지 못하는 형식은 HC 패널에서 그 자리를 연다.
    F.viewer_ = false;
    QVERIFY(run(Window,"open"));
    QTRY_COMPARE(F.sent_.size(),3);
    QCOMPARE(F.sent_[2].cursor_,"견적서.xlsx");
    // 이 PC의 파일을 다루는 길로는 아무것도 가지 않았다.
    QVERIFY(F.actions_.empty());

    Window.Select(Mine);
    QTRY_VERIFY(Pane->Origin().uri_.isEmpty());
    QVERIFY(run(Window,"full"));
    QCOMPARE(QApplication::clipboard()->text(),"D:\\자료\\견적서.xlsx");
    QVERIFY(run(Window,"copyFiles"));
    QCOMPARE(QApplication::clipboard()->mimeData()->urls(),QList<QUrl>{QUrl::fromLocalFile(Same)});
    QVERIFY(run(Window,"open"));
    QCOMPARE(F.actions_.size(),1);
    QCOMPARE(F.actions_[0].second,QStringList{"D:\\자료\\견적서.xlsx"});
}

// 탐색기 메뉴는 이 창에서 파일을 지우거나 이름을 바꿀 수 있는 유일한 길이다. 다른 PC의 행이 하나라도 있으면 열지 않는다.
void PeerTests::destructive()
{
    PeerFixture F;
    F.mine_->rows_ = {Entry(Same,100,"2026-12-01 09:00:00"),Entry("D:/자료/견적서 2.xlsx",1,"2026-12-01 09:00:00")};
    F.work_->rows_ = {Entry(Same,200,"2026-12-02 09:00:00")};
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    auto* View = Window.findChild<ResultView*>();
    QTRY_COMPARE(View->Model()->rowCount(),3);
    const int Mine = row(Window,Same,0), Other = row(Window,Same,Window.Session()->Number(F.work_->id_));
    for (const auto& Selection : {QList<int>{Other},QList<int>{Mine,Other},QList<int>{Other,Mine}}) {
        View->Select(Selection.first());
        if (Selection.size() > 1) View->Select(Selection[1],Qt::ControlModifier);
        QCOMPARE(View->Selected().size(),Selection.size());
        auto* Menu = rowMenu(Window);
        auto* Shell = action(Menu,"shell");
        QVERIFY(!Shell->isEnabled());
        QCOMPARE(Shell->property("reason").toString(),"탐색기 메뉴와 Windows 속성은 이 PC의 파일에만 쓸 수 있습니다.");
        Menu->close();
        // 메뉴를 거치지 않는 키와 마우스도 막는다. 속성은 지금 행 하나만 본다.
        emit View->command("shell");
        QVERIFY(F.actions_.empty());
        emit View->command("properties");
        QCOMPARE(F.actions_.size(),Selection.last() == Mine ? 1 : 0);
        F.actions_.clear();
        // 섞인 선택을 복사하면 이 PC의 파일도 위치로만 담는다. 두 형식이 다른 파일을 가리키지 않게 한다.
        QVERIFY(run(Window,"copyFiles"));
        const auto* Data = QApplication::clipboard()->mimeData();
        QVERIFY(!Data->hasUrls());
        QCOMPARE(remote::DecodeLocations(Data->data(remote::LocationMime)).size(),Selection.size());
        QVERIFY(remote::DecodeLocations(Data->data(remote::LocationMime)).contains(F.work_->Uri(Same)));
    }
    View->Select(Mine);
    View->Select(row(Window,"D:/자료/견적서 2.xlsx",0),Qt::ControlModifier);
    QVERIFY(run(Window,"shell"));
    QCOMPARE(F.actions_.size(),1);
    QCOMPARE(F.actions_[0].second.size(),2);
}

// 끊긴 PC의 행만 흐리게 남고, 돌아오면 그 PC에만 다시 묻는다.
void PeerTests::lostAndBack()
{
    PeerFixture F;
    F.mine_->rows_.clear();
    F.work_->rows_.clear();
    for (int I = 0; I < 200; ++I) {
        F.mine_->rows_ << Entry(QString("D:/자료/견적서 %1.txt").arg(I,3,10,QChar('0')),I,"2026-12-01 09:00:00");
        F.work_->rows_ << Entry(QString("D:/자료/견적서 %1.txt").arg(I,3,10,QChar('0')),I,"2026-12-01 09:00:00");
    }
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    auto* View = Window.findChild<ResultView*>();
    QTRY_COMPARE(View->Model()->rowCount(),400);
    const auto Number = Window.Session()->Number(F.work_->id_);
    const int Chosen = row(Window,"D:/자료/견적서 120.txt",Number);
    View->Select(Chosen);
    auto* Grid = View->findChild<fm::filelist::FileListView*>();
    QScrollBar* Bar = nullptr;
    for (auto* Each : Grid->findChildren<QScrollBar*>())
        if (Each->orientation() == Qt::Vertical && Each->maximum() > 0) Bar = Each;
    QVERIFY(Bar);
    qInfo() << "scroll bar" << Bar->objectName() << Bar->maximum() << Bar->singleStep();
    Bar->setValue(Bar->maximum()/2+3);
    const auto Offset = Bar->value();
    const int Local = F.mine_->pages_, Remote = F.work_->pages_;

    F.work_->online_ = false;
    QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Find(Number)->link_ == Link::Retrying,5000);
    QTRY_COMPARE(banner(Window).size(),3);
    const auto Text = banner(Window);
    qInfo() << Text << named(Window,"resultFooter") << named(Window,"status");
    QVERIFY(Text[0].startsWith("작업실 PC와 연결이 끊겼습니다. 받은 결과는 흐리게 남겨 둡니다. 다시 연결하면 작업실 PC에서만 다시 찾습니다. ("));
    QCOMPARE(Text.mid(1),QStringList({"지금 다시 연결","작업실 PC 빼기"}));
    QCOMPARE(View->Model()->rowCount(),400);
    QCOMPARE(View->Current(),Chosen);
    QCOMPARE(Bar->value(),Offset);
    QCOMPARE(named(Window,"resultFooter"),"받은 결과 400개 · 내 PC 200 · 작업실 PC 200 작업실 PC의 결과는 끊기기 전에 받은 것 · 이름 ↑");
    QVERIFY(named(Window,"status").contains("작업실 PC에 다시 연결하는 중"));
    QVERIFY(named(Window,"status").contains("작업실 PC · 다시 연결 중"));
    QCOMPARE(facets(Window,"pc"),QStringList({"내 PC 200","작업실 PC 200"}));
    // 그 PC의 행만 흐리다.
    const ResultDelegate* Delegate = nullptr;
    for (auto* Each : View->findChildren<QStyledItemDelegate*>()) if (auto* Mine = dynamic_cast<ResultDelegate*>(Each)) Delegate = Mine;
    QVERIFY(Delegate);
    for (int I = 0; I < 400; ++I)
        QCOMPARE(Delegate->lost_.contains(Window.Session()->Cache().Rows()[I].source_),Window.Session()->Cache().Rows()[I].source_ == Number);
    auto* Pane = Window.findChild<PreviewPane*>();
    QTRY_VERIFY(Pane->Origin().lost_);
    auto* Menu = rowMenu(Window);
    for (const auto* Id : {"open","location"}) {
        QVERIFY(!action(Menu,Id)->isEnabled());
        QCOMPARE(action(Menu,Id)->property("reason").toString(),"연결이 끊긴 PC의 파일입니다. 다시 연결되면 열 수 있습니다.");
    }
    QVERIFY(action(Menu,"full")->isEnabled() && action(Menu,"send")->isEnabled());
    Menu->close();

    F.work_->online_ = true;
    button(Window,"notice")->click();
    QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Find(Number)->link_ == Link::Ready,5000);
    QTRY_VERIFY(banner(Window).empty());
    QCOMPARE(View->Model()->rowCount(),400);
    QCOMPARE(View->Current(),Chosen);
    QCOMPARE(View->Selected(),QList<int>{Chosen});
    QCOMPARE(Bar->value(),Offset);
    QTRY_VERIFY(!Pane->Origin().lost_);
    QCOMPARE(F.mine_->pages_,Local);
    QVERIFY(F.work_->pages_ > Remote);

    // 돌아온 뒤 행이 늘어도 보던 파일과 줄 안 위치가 그대로다.
    const int Top = Offset / View->Pitch();
    const auto Before = Window.Session()->Cache().Rows()[Top];
    F.work_->online_ = false;
    QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Find(Number)->Lost(),5000);
    for (int I = 0; I < 7; ++I) F.work_->rows_ << Entry(QString("D:/자료/견적서 00%1 추가.txt").arg(I),1,"2026-12-01 09:00:00");
    F.work_->online_ = true;
    button(Window,"notice")->click();
    QTRY_COMPARE_WITH_TIMEOUT(View->Model()->rowCount(),407,5000);
    QCOMPARE(Window.Session()->Cache().Rows()[View->Current()].path_,"D:/자료/견적서 120.txt");
    QCOMPARE(Window.Session()->Cache().Rows()[View->Current()].source_,Number);
    QTRY_COMPARE(Bar->value() % View->Pitch(),Offset % View->Pitch());
    QCOMPARE(Window.Session()->Cache().Rows()[Bar->value() / View->Pitch()].path_,Before.path_);
    QCOMPARE(Window.Session()->Cache().Rows()[Bar->value() / View->Pitch()].source_,Before.source_);

    // 끊긴 PC를 빼면 내 PC만 남는다.
    F.work_->online_ = false;
    QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Find(Number)->Lost(),5000);
    button(Window,"notice2")->click();
    QTRY_COMPARE(View->Model()->rowCount(),200);
    QVERIFY(!Window.Session()->Many());
    QCOMPARE(Window.Scope(),QString());
}

void PeerTests::reasons_data()
{
    QTest::addColumn<int>("fault");
    QTest::addColumn<QString>("title");
    QTest::addColumn<QString>("reason");
    using F = PeerFault;
    QTest::newRow("offline") << int(F::Offline) << "작업실 PC에 연결할 수 없습니다." << "";
    QTest::newRow("index off") << int(F::IndexOff) << "작업실 PC에 연결할 수 없습니다." << "색인";
    QTest::newRow("denied") << int(F::Denied) << "작업실 PC에 연결할 수 없습니다." << "폴더";
    QTest::newRow("version") << int(F::Version) << "작업실 PC에 연결할 수 없습니다." << "버전";
    QTest::newRow("revoked") << int(F::Revoked) << "작업실 PC에 연결할 수 없습니다." << "";
    QTest::newRow("key") << int(F::KeyChanged) << "작업실 PC에 연결할 수 없습니다." << "";
}

// 찾지 못한 까닭을 PC마다 알리고 내 PC의 결과는 그대로 둔다. 내 PC의 색인이나 Everything으로 대신하지 않는다.
void PeerTests::reasons()
{
    QFETCH(int,fault);
    QFETCH(QString,title);
    QFETCH(QString,reason);
    PeerFixture F;
    F.work_->online_ = false;
    F.work_->fault_ = PeerFault(fault);
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    const auto Number = Window.Session()->Number(F.work_->id_);
    QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Find(Number) && int(Window.Session()->Find(Number)->fault_) == fault,5000);
    QTRY_VERIFY(!banner(Window).empty());
    auto* View = Window.findChild<ResultView*>();
    QTRY_COMPARE(View->Model()->rowCount(),5);
    const auto Text = banner(Window);
    qInfo().noquote() << Text.join(" | ") << '\n' << named(Window,"status") << '\n' << named(Window,"resultFooter");
    QVERIFY(Text[0].startsWith(title));
    QVERIFY(Text[0].contains(reason));
    QVERIFY(Text.contains("작업실 PC 빼기"));
    for (const auto& Row : Window.Session()->Cache().Rows()) QCOMPARE(Row.source_,0u);
    if (Settled(PeerFault(fault))) {
        const int Calls = F.work_->calls_;
        QTest::qWait(500);
        QCOMPARE(F.work_->calls_,Calls);
        QCOMPARE(Window.Session()->Find(Number)->link_,Link::Down);
    }
}

// 다른 사용자 서비스로 도는 색인기는 본문을 내주지 않는다. 그 PC만 빼고 까닭을 보인다.
void PeerTests::contentService()
{
    PeerFixture F;
    F.work_->service_ = true;
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    button(Window,"content")->click();
    const auto Number = Window.Session()->Number(F.work_->id_);
    QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Find(Number) && Window.Session()->Find(Number)->link_ == Link::Skipped,5000);
    QTRY_VERIFY(!banner(Window).empty());
    qInfo() << banner(Window);
    QVERIFY(banner(Window)[0].startsWith("작업실 PC는 찾지 않았습니다."));
    QCOMPARE(Window.Session()->Find(Number)->fault_,PeerFault::Service);
    QTRY_COMPARE(Window.findChild<ResultView*>()->Model()->rowCount(),5);
    button(Window,"notice")->click();
    QVERIFY(Settle(Window));
    QVERIFY(!Window.Session()->Many());
}

// 발췌는 그 파일이 있는 PC에만 묻는다.
void PeerTests::snippets()
{
    PeerFixture F;
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    button(Window,"content")->click();
    QTRY_COMPARE_WITH_TIMEOUT(Window.findChild<ResultView*>()->Model()->rowCount(),13,5000);
    const auto Asked = [](const std::shared_ptr<FakePc>& Pc) {
        const std::scoped_lock Guard(Pc->lock_);
        QSet<QString> Paths;
        for (const auto& Each : Pc->snippets_) for (const auto& Path : Each) Paths.insert(Path);
        return Paths;
    };
    QTRY_VERIFY(!Asked(F.mine_).empty() && !Asked(F.work_).empty());
    QTest::qWait(200);
    const auto Check = [&](const std::shared_ptr<FakePc>& Pc) {
        for (const auto& Path : Asked(Pc))
            QVERIFY2(std::any_of(Pc->rows_.cbegin(),Pc->rows_.cend(),[&](const auto& Row) { return Row.path_ == Path; }),qPrintable(Pc->name_+' '+Path));
    };
    Check(F.mine_);
    Check(F.work_);
}

void PeerTests::dropped()
{
    PeerFixture F;
    F.settings_.Load();
    auto Page = F.settings_.Draft().pages_["search"].toObject();
    Page["scope"] = "hc://33333333-3333-4333-8333-333333333333";
    F.settings_.Draft().pages_["search"] = Page;
    F.settings_.Apply();
    {
        SearchWindow Window(F.Services());
        Window.resize(1600,900);
        Window.Present({Launch::Action::Show,"견적서"});
        QVERIFY(Settle(Window));
        QVERIFY(!Window.Session()->Many());
        QCOMPARE(Window.Scope(),QString());
        QCOMPARE(banner(Window),QStringList({"등록을 해제한 PC를 찾을 범위에서 뺐습니다. 그 PC에서 찾으려면 PC 추가로 다시 등록하세요.","PC 추가…","확인"}));
        button(Window,"notice")->click();
        QTRY_COMPARE(F.sent_.size(),1);
        QCOMPARE(F.sent_[0].page_,"addPc");
        button(Window,"notice2")->click();
        QVERIFY(banner(Window).empty());
    }
    // 저장된 값도 고쳐서 다음에는 다시 알리지 않는다.
    SearchSettings Again(F.settings_.Path());
    Again.Load();
    QCOMPARE(Again.Current().pages_["search"].toObject()["scope"].toString(),QString());
    QCOMPARE(F.PeerCalls(),0);
}

void PeerTests::savedSearch()
{
    PeerFixture F;
    F.settings_.Load();
    const auto Work = PeerUri(F.work_->id_,"D:/프로젝트");
    F.settings_.Draft().history_.Save({"작업실 견적","견적서",Work});
    F.settings_.Draft().history_.Save({"옛 PC 견적","견적서","hc://33333333-3333-4333-8333-333333333333"});
    F.settings_.Draft().history_.Save({"둘 다","견적서","|" + PeerUri(F.work_->id_,{})});
    F.settings_.Apply();
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"보고서"});
    QVERIFY(Settle(Window));
    const auto Restore = [&](const QString& Name) {
        button(Window,"menu4")->click();
        auto* Menu = menu(Window);
        for (auto* Item : Menu->actions()) if (Item->text() == Name) { Item->trigger(); break; }
        Menu->close();
    };
    Restore("작업실 견적");
    QVERIFY(Settle(Window));
    QCOMPARE(Window.Scope(),Work);
    QCOMPARE(Window.Session()->Cache().Total(),6u);
    Restore("둘 다");
    QVERIFY(Settle(Window));
    QCOMPARE(Window.Session()->Cache().Total(),13u);

    // 등록을 해제한 PC의 검색은 다른 곳을 대신 찾지 않고 범위를 고르게 한다.
    const int Mine = F.mine_->pages_, Other = F.work_->pages_;
    Restore("옛 PC 견적");
    auto* Menu = menu(Window);
    QVERIFY(Menu && Menu->width() == 400);
    Menu->close();
    QTest::qWait(300);
    QCOMPARE(F.mine_->pages_,Mine);
    QCOMPARE(F.work_->pages_,Other);
    QCOMPARE(banner(Window),QStringList({"저장한 검색의 PC가 등록 해제되어 찾지 않았습니다. 찾을 범위를 다시 고르세요.","범위 고르기"}));

    Restore("작업실 견적");
    QVERIFY(Settle(Window));
}

void PeerTests::filters()
{
    PeerFixture F;
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    auto* View = Window.findChild<ResultView*>();
    QTRY_COMPARE(View->Model()->rowCount(),13);
    const auto Click = [&](const QString& Label) {
        for (auto* Item : Window.findChild<FacetList*>()->findChildren<QAbstractButton*>())
            if (Item->accessibleName().startsWith(Label+' ')) { Item->click(); return true; }
        return false;
    };
    const int Calls = F.mine_->pages_ + F.work_->pages_;
    QVERIFY(Click("작업실 PC"));
    QTRY_COMPARE(View->Model()->rowCount(),8);
    // 다른 묶음의 수만 좁혀지고 자기 묶음의 수는 남는다.
    QCOMPARE(facets(Window,"pc"),QStringList({"내 PC 5","작업실 PC 8"}));
    QCOMPARE(facets(Window,"vol"),QStringList({"내 PC C: 0","내 PC D: 0","내 PC E: 0","작업실 PC C: 0","작업실 PC D: 6","작업실 PC E: 2"}));
    QVERIFY(Click("작업실 PC E:"));
    QTRY_COMPARE(View->Model()->rowCount(),2);
    for (const auto& Row : Window.Session()->Cache().Rows()) QVERIFY(Row.path_.startsWith("E:"));
    QVERIFY(Click("작업실 PC E:"));
    QVERIFY(Click("작업실 PC"));
    QTRY_COMPARE(View->Model()->rowCount(),13);
    // 필터는 받은 행에서 거른다. 다시 묻지 않는다.
    QCOMPARE(F.mine_->pages_ + F.work_->pages_,Calls);
}

void PeerTests::pcSort()
{
    PeerFixture F;
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    auto* View = Window.findChild<ResultView*>();
    QTRY_COMPARE(View->Model()->rowCount(),13);
    const auto Order = [&] {
        QStringList Names;
        for (int I = 0; I < View->Model()->rowCount(); ++I) Names << View->Model()->index(I,ResultModel::Pc).data().toString();
        return Names;
    };
    emit View->sortRequested(ResultModel::Pc,false);
    QTRY_COMPARE(Order(),QStringList(5,"내 PC") + QStringList(8,"작업실 PC"));
    QVERIFY(named(Window,"resultFooter").endsWith("PC ↑"));
    // 같은 PC 안에서는 이름 순서다.
    QCOMPARE(View->Model()->index(0,ResultModel::Name).data().toString(),"견적서 모음");
    emit View->sortRequested(ResultModel::Pc,true);
    QTRY_COMPARE(Order(),QStringList(8,"작업실 PC") + QStringList(5,"내 PC"));
    emit View->sortRequested(ResultModel::Size,true);
    QTRY_COMPARE(Window.Session()->Cache().Rows().first().size_,88290099u);

    // 내 PC만 찾으면 PC 열과 PC 정렬이 사라지고 이름 순서로 돌아간다.
    emit View->sortRequested(ResultModel::Pc,false);
    QTRY_COMPARE(Order(),QStringList(5,"내 PC") + QStringList(8,"작업실 PC"));
    Window.Present({Launch::Action::Show,"견적서",QString()});
    QVERIFY(Settle(Window));
    QVERIFY(!View->Visible(ResultModel::Pc));
    QVERIFY(!Window.Session()->Many());
}

// 100,000건씩 있어도 첫 화면까지 PC마다 한 쪽만 받고, 아래로 내릴 때만 더 받는다.
void PeerTests::largePages()
{
    PeerFixture F;
    F.mine_->large_ = F.work_->large_ = 100000;
    F.settings_.Load();
    auto Page = F.settings_.Draft().pages_["search"].toObject();
    Page["hideInaccessible"] = false; // 접근할 수 없는 파일을 거르면 전체 수를 알 수 없다.
    F.settings_.Draft().pages_["search"] = Page;
    F.settings_.Apply();
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"",F.All()});
    QVERIFY(Settle(Window));
    auto* View = Window.findChild<ResultView*>();
    QTRY_VERIFY(View->Model()->rowCount() > 0);
    QTest::qWait(300);
    QCOMPARE(F.mine_->pages_,1);
    QCOMPARE(F.work_->pages_,1);
    // 순서가 확정된 행까지만 보인다.
    QCOMPARE(View->Model()->rowCount(),1999);
    QCOMPARE(Window.Session()->Cache().Total(),200000u);
    qInfo() << named(Window,"resultFooter");
    for (int I = 0; I < 1999; ++I) QCOMPARE(Window.Session()->Cache().Rows()[I].size_,quint64(I/2));
    QScrollBar* Bar = nullptr;
    for (auto* Each : View->findChild<fm::filelist::FileListView*>()->findChildren<QScrollBar*>())
        if (Each->orientation() == Qt::Vertical && Each->maximum() > 0) Bar = Each;
    QVERIFY(Bar);
    Bar->setValue(Bar->maximum());
    QTRY_VERIFY_WITH_TIMEOUT(View->Model()->rowCount() > 1999,5000);
    QTest::qWait(200);
    // 두 PC의 이름이 번갈아 나오므로 한 화면을 더 채우려면 PC마다 한 쪽씩 필요하다.
    QCOMPARE(F.mine_->pages_,2);
    QCOMPARE(F.work_->pages_,2);
    for (int I = 0; I < View->Model()->rowCount(); ++I) QCOMPARE(Window.Session()->Cache().Rows()[I].size_,quint64(I/2));
}

// 다른 PC의 문서는 원본을 다 받지 않았음을 함께 적는다. 내 PC의 문서는 전과 같다.
void PeerTests::previewParts()
{
    using Info = QtViewerSurface::DocumentInfo;
    const auto Pdf = Entry("D:/a.pdf",2474640,"2026-12-23 15:02:18");
    const auto Text = Entry("D:/a.log",2474640,"2026-12-23 15:02:18");
    const Info Pages{.kind_ = "pdf",.current_ = 1,.total_ = 6};
    QCOMPARE(PreviewController::Describe(Pdf,Pages,true),"1 / 6쪽 · 보이는 쪽만 받음");
    QCOMPARE(PreviewController::Describe(Pdf,Pages,false),"1 / 6 쪽 · PDF");
    QCOMPARE(PreviewController::Describe(Text,{.kind_ = "text",.encoding_ = "UTF-8"},true),"LOG · UTF-8 · 보이는 줄만 받음");
    QCOMPARE(PreviewController::Describe(Text,{.kind_ = "text",.encoding_ = "UTF-8"},false),"LOG · UTF-8");
    QVERIFY(PreviewController::Describe(Entry("D:/a.png",2048,"2026-12-23 15:02:18"),{.kind_ = "image"},true).endsWith(" · 줄인 그림만 받음"));
}

// 다른 PC의 파일은 주소로만 열고, 같은 경로의 로컬 파일을 대신 보이지 않는다.
void PeerTests::previewSource()
{
    PeerFixture F;
    F.mine_->rows_ = {Entry(Same,100,"2026-12-01 09:00:00")};
    F.work_->rows_ = {Entry(Same,200ull<<20,"2026-12-02 09:00:00")};
    auto Services = F.Services();
    std::mutex Lock;
    QStringList Local, Remote;
    Services.viewerConfig_ = F.dir_.path();
    Services.previewSource_ = [&](const QString& Path) { const std::scoped_lock Guard(Lock); Local << Path; return Path; };
    Services.peers_.document_ = [&](const QString& Uri, std::stop_token) {
        const std::scoped_lock Guard(Lock);
        Remote << Uri;
        return std::shared_ptr<storage::IContentSource>{};
    };
    SearchWindow Window(std::move(Services));
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    QTRY_COMPARE(Window.findChild<ResultView*>()->Model()->rowCount(),2);
    const auto Asked = [&](QStringList& From) { const std::scoped_lock Guard(Lock); return From; };
    const auto Number = Window.Session()->Number(F.work_->id_);
    const auto Uri = F.work_->Uri(Same);
    // 크기 한도(64 MB)를 넘어도 보이는 부분만 받으므로 연다.
    Window.Select(row(Window,Same,Number));
    QTRY_COMPARE(Asked(Remote),QStringList{Uri});
    QTest::qWait(150);
    QVERIFY(Asked(Local).empty());
    Window.Select(row(Window,Same,0));
    QTRY_COMPARE(Asked(Local),QStringList{Same});
    QTest::qWait(150);
    QCOMPARE(Asked(Remote).size(),1);

    // 끊기면 까닭을 보이고 더 열지 않는다. 돌아오면 같은 파일을 이어서 연다.
    Window.Select(row(Window,Same,Number));
    QTRY_COMPARE(Asked(Remote).size(),2);
    F.work_->online_ = false;
    auto* Missing = Window.findChild<QWidget*>("pvLost");
    QTRY_VERIFY_WITH_TIMEOUT(Missing->isVisible(),5000);
    QTest::qWait(300);
    QCOMPARE(Asked(Remote).size(),2);
    F.work_->online_ = true;
    button(Window,"notice")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!Missing->isVisible(),5000);
    QTRY_COMPARE(Asked(Remote),QStringList({Uri,Uri,Uri}));
    QCOMPARE(Asked(Local).size(),1);
}

void PeerTests::commands()
{
    PeerFixture F;
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QVERIFY(Settle(Window));
    QTRY_COMPARE(Window.findChild<ResultView*>()->Model()->rowCount(),13);
    const auto States = [&] {
        QHash<QString,bool> On;
        auto* Menu = rowMenu(Window);
        for (const auto* Id : {"open","location","send","copyFiles","full","fileName","parent","openWith","properties","shell"})
            On[Id] = action(Menu,Id)->isEnabled();
        Menu->close();
        return On;
    };
    Window.Select(row(Window,"D:/내려받기/견적서.xlsx",0));
    auto Mine = States();
    for (auto It = Mine.cbegin(); It != Mine.cend(); ++It) QVERIFY2(It.value(),qPrintable(It.key()));
    Window.Select(row(Window,"D:/프로젝트/납품/견적서.xlsx",Window.Session()->Number(F.work_->id_)));
    auto Other = States();
    for (auto It = Other.cbegin(); It != Other.cend(); ++It)
        QCOMPARE(It.value(),!QStringList({"openWith","properties","shell"}).contains(It.key()));
    // 폴더는 그 PC의 폴더로 보낸다.
    F.work_->rows_ = {Entry("D:/프로젝트/견적서 폴더",0,"2026-12-01 09:00:00",true)};
    Window.Present({Launch::Action::Show,"견적서"});
    QVERIFY(Settle(Window));
    QTRY_COMPARE(Window.findChild<ResultView*>()->Model()->rowCount(),6);
    Window.Select(row(Window,"D:/프로젝트/견적서 폴더",Window.Session()->Number(F.work_->id_)));
    QVERIFY(run(Window,"open"));
    QTRY_COMPARE(F.sent_.size(),1);
    QCOMPARE(F.sent_[0].folder_,F.work_->Uri("D:/프로젝트/견적서 폴더"));
    QVERIFY(F.sent_[0].cursor_.isEmpty());
    QVERIFY(F.opened_.empty() && F.actions_.empty());
}

void PeerTests::handover()
{
    PeerFixture F;
    const auto Folder = PeerUri(F.work_->id_,"D:/프로젝트/납품");
    const auto Request = Launch::Parse({"HyperSearch","--query","견적서","--scope",Folder});
    QVERIFY(Request);
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"보고서"});
    QVERIFY(Settle(Window));
    Window.Present(*Request);
    QVERIFY(Settle(Window));
    QCOMPARE(Window.Scope(),Folder);
    QCOMPARE(Window.Session()->Cache().Total(),4u);
    // 넘겨받은 다른 PC 폴더도 메뉴의 그 PC 아래에 보인다.
    button(Window,"scope")->click();
    auto* Menu = menu(Window);
    int Head = -1, Found = -1;
    for (int I = 0; I < Menu->actions().size(); ++I) {
        const auto* Item = Menu->actions()[I];
        if (Item->isSeparator() && Item->text() == "작업실 PC") Head = I;
        if (Item->text() == "HC 현재 폴더") { Found = I; QCOMPARE(Item->property("keyLabel").toString(),"D:\\프로젝트\\납품"); }
    }
    QVERIFY(Head > 0 && Found > Head);
    Menu->close();
}

// Everything은 이 PC에서만 쓴다. 다른 PC에는 넘기지 않고 그 사실을 알린다.
void PeerTests::everything()
{
    PeerFixture F;
    F.settings_.Load();
    auto Page = F.settings_.Draft().pages_["search"].toObject();
    Page["everythingFallback"] = true;
    F.settings_.Draft().pages_["search"] = Page;
    F.settings_.Apply();
    auto Services = F.Services();
    std::atomic_int Everything = 0;
    Services.open_ = [&Everything,Mine = F.mine_] {
        return [&Everything,Mine](Operation Action, const SearchInput& Input, ResultCache::Ticket Ticket, std::stop_token Stop) {
            if (Action == Operation::Everything) {
                ++Everything;
                return Mine->Open(Mine)()(Operation::Read,Input,Ticket,Stop);
            }
            IndexReply Reply;
            Reply.error_ = IndexReply::Error::Disconnected;
            return Reply;
        };
    };
    SearchWindow Window(std::move(Services));
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",F.All()});
    QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Find(0) && Window.Session()->Find(0)->Lost(),8000);
    QTRY_VERIFY_WITH_TIMEOUT(!banner(Window).empty(),8000);
    qInfo() << banner(Window);
    QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Everything() || banner(Window).contains(text::Fallback),12000);
    if (!Window.Session()->Everything()) {
        for (const auto* Id : {"notice","notice2"}) if (button(Window,Id)->text() == text::Fallback) { button(Window,Id)->click(); break; }
    }
    QTRY_VERIFY_WITH_TIMEOUT(Window.Session()->Everything(),5000);
    QTRY_COMPARE(Window.findChild<ResultView*>()->Model()->rowCount(),13);
    QVERIFY(Everything > 0);
    QTRY_VERIFY(!banner(Window).empty());
    QVERIFY2(banner(Window)[0].startsWith("내 PC에서는 Everything으로 찾았습니다."),qPrintable(banner(Window)[0]));
}

void PeerTests::completionCounts_data()
{
    QTest::addColumn<bool>("hide");
    QTest::addColumn<bool>("many");
    for (const bool Many : {false,true}) {
        QTest::addRow("visible rows %d",Many) << true << Many;
        QTest::addRow("totals %d",Many) << false << Many;
    }
}

// 검색어 후보의 수는 PC마다 따로 물어 더한다.
void PeerTests::completionCounts()
{
    QFETCH(bool,hide);
    QFETCH(bool,many);
    PeerFixture F;
    F.settings_.Load();
    auto Page = F.settings_.Draft().pages_["search"].toObject();
    Page["hideInaccessible"] = hide;
    F.settings_.Draft().pages_["search"] = Page;
    F.settings_.Apply();
    SearchWindow Window(F.Services());
    Window.resize(1600,900);
    Window.Present({Launch::Action::Show,"견적서",many ? F.All() : QString()});
    QVERIFY(Settle(Window));
    QTRY_COMPARE(Window.findChild<ResultView*>()->Model()->rowCount(),many ? 13 : 5);
    auto* Edit = Window.findChild<SearchQueryEdit*>();
    Edit->setFocus();
    QTest::keyClicks(Edit," ext:");
    auto* Popup = Window.findChild<QueryCompleter*>();
    QTRY_VERIFY(Popup->isVisible());
    const auto Counts = [&] {
        QHash<QString,QString> Map;
        for (int I = 0; I < Popup->Rows().size(); ++I) Map[Popup->Items()[I].label_] = Popup->Rows()[I].count_;
        return Map;
    };
    QTRY_VERIFY_WITH_TIMEOUT(!Counts().value("ext:xlsx").isEmpty(),2000);
    QTest::qWait(500);
    // 접근할 수 없는 파일을 거르면 받은 행에서만 세므로 전과 같이 +가 붙는다.
    const QString Unit = hide ? "+개" : "개";
    QCOMPARE(Counts().value("ext:pdf"),QString::number(many ? 4 : 1) + Unit);
    QCOMPARE(Counts().value("ext:docx"),QString::number(many ? 3 : 1) + Unit);
    // 결과에 없는 확장자는 후보에 없다.
    QCOMPARE(Counts().value("ext:zip"),many ? "1" + Unit : QString());
    // 필터로 뺀 PC에는 묻지 않는다.
    if (many && !hide) {
        for (auto* Item : Window.findChild<FacetList*>()->findChildren<QAbstractButton*>())
            if (Item->accessibleName().startsWith("작업실 PC E:")) Item->click();
        QTest::qWait(300);
        const int Mine = F.mine_->pages_;
        Edit->setFocus();
        Edit->setText("견적서");
        QTest::keyClicks(Edit," ext:");
        QTRY_COMPARE_WITH_TIMEOUT(Counts().value("ext:pdf"),"1개",3000);
        QCOMPARE(Counts().value("ext:zip"),"1개");
        QVERIFY(!Counts().contains("ext:xlsx"));
        QCOMPARE(F.mine_->pages_,Mine);
    }
    QCOMPARE(F.note_->calls_,0);
}

// 고른 범위는 지금 있는 검색 설정과 같은 자리에 저장되고 다음 창에서 되살아난다.
void PeerTests::scopeSettings()
{
    PeerFixture F;
    const auto Scope = F.All();
    {
        F.settings_.Load();
        auto Page = F.settings_.Draft().pages_["general"].toObject();
        Page["open"] = "last";
        F.settings_.Draft().pages_["general"] = Page;
        F.settings_.Apply();
        SearchWindow Window(F.Services());
        Window.resize(1600,900);
        Window.Present({Launch::Action::Show,"견적서",Scope});
        QVERIFY(Settle(Window));
        QTRY_COMPARE(Window.findChild<ResultView*>()->Model()->rowCount(),13);
        Window.Select(row(Window,"D:/내려받기/견적서.xlsx",0));
        QVERIFY(run(Window,"open"));
    }
    SearchSettings Saved(F.settings_.Path());
    Saved.Load();
    QCOMPARE(Saved.Current().pages_["layout"].toObject()["lastScope"].toString(),Scope);
    // 창을 만드는 것만으로는 접속하지 않는다.
    const int Calls = F.PeerCalls();
    SearchWindow Window(F.Services());
    QCOMPARE(Window.Scope(),Scope);
    QCOMPARE(button(Window,"scope")->text(),"연결된 모든 PC (2대)");
    QTest::qWait(200);
    QCOMPARE(F.PeerCalls(),Calls);
    // 설정 화면의 기본 범위 목록에는 주소가 아니라 PC 이름이 보인다.
    SettingsDialog Dialog(&Window,F.Services(),{});
    auto* Box = Dialog.findChild<QComboBox*>("scope");
    QVERIFY(Box);
    QStringList Labels;
    for (int I = 0; I < Box->count(); ++I) Labels << Box->itemText(I);
    qInfo() << Labels;
    QVERIFY(Labels.contains("작업실 PC · 모든 볼륨") && Labels.contains("작업실 PC · D:\\프로젝트"));
    for (const auto& Label : Labels) QVERIFY2(!Label.contains("hc:"),qPrintable(Label));
    QCOMPARE(F.note_->calls_,0);
}
