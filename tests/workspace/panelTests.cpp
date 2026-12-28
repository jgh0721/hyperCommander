/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "panelSample.hpp"
#include "UniqueLibs/workspace/ui/panelMove.hpp"
#include <QHBoxLayout>
#include <QDrag>
#include <QDropEvent>
#include <QMimeData>
#include <QStackedWidget>
#include <QtTest>
#include <Windows.h>
#include <thread>

namespace {
class Receiver final : public QWidget {
public:
    Receiver() { setAcceptDrops(true); }
    QString received_;
protected:
    void dragEnterEvent(QDragEnterEvent* Event) override { Event->acceptProposedAction(); }
    void dropEvent(QDropEvent* Event) override
    {
        received_ = Event->mimeData()->text();
        Event->acceptProposedAction();
    }
};
}

class PanelTests final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        auto& Theme = ThemeManager::instance();
        Theme.setDesign(hc::theme::ProductDesign);
        Theme.setScheme(ThemeManager::Scheme::Light);
        Theme.install(*qApp);
        QFont Font("Malgun Gothic");
        Font.setPointSizeF(15 * .75);
        Font.setStyleStrategy(QFont::PreferAntialias);
        Font.setHintingPreference(QFont::PreferFullHinting);
        QApplication::setFont(Font);
        QApplication::setFont(Font, "QMenu");
        Theme.setUiFontPx(15);
    }

    void moveRules()
    {
        using namespace hc::ui::workspace;
        hc::workspace::Settings Settings;
        Entry Here, Away;
        Here.id_ = "work";
        Away.id_ = "other";
        for (const auto* Id : {"source", "first", "last"}) {
            PanelEntry Panel;
            Panel.id_ = Panel.name_ = Id;
            Panel.tabs_.append(TabEntry{QString(Id) + "-tab", "문서"});
            Here.panels_.append(Panel);
        }
        Away.panels_ = Here.panels_.mid(1);
        Away.panels_.last().current_ = true;
        TabRoute Route{"work", "source", "source-tab", "other", {}};
        const auto Decide = [&](bool Quick = false) { return MoveRules::Decide({Here, Away}, Route, Quick, Settings); };
        QCOMPARE(Decide().route_.intoPanel_, QString("last"));
        QCOMPARE(Decide().empty_, EmptyPanel::Close);
        QVERIFY(Decide().message_.contains("빈 패널"));
        Settings.lastTab_ = "newTab";
        QCOMPARE(Decide().empty_, EmptyPanel::NewTab);
        Settings.lastTab_ = "closeWhenThree";
        Here.panels_.removeLast();
        QCOMPARE(Decide().empty_, EmptyPanel::NewTab);
        Here.panels_.removeLast();
        QCOMPARE(Decide().empty_, EmptyPanel::NewTab);
        QVERIFY(!Decide(true).Allowed());
        QVERIFY(Decide(true).problem_.contains("F3"));
        Away.panels_.last().full_ = true;
        QVERIFY(!Decide().Allowed());
        QVERIFY(Decide().problem_.contains("64"));
        Route.split_ = Edge::Bottom;
        QVERIFY(Decide().Allowed());
        Route.split_.reset();
        Route.intoWorkspace_ = "missing";
        QVERIFY(!Decide().Allowed());
        Route.intoWorkspace_ = "other";
        Route.intoPanel_ = "closed";
        QVERIFY(!Decide().Allowed());
        Route.intoPanel_ = "first";
        Route.mode_ = SendMode::Copy;
        Here.panels_.first().tabs_.first().unsaved_ = true;
        QVERIFY(!Decide().Allowed());
        Route.mode_ = SendMode::Follow;
        QVERIFY(Decide().Allowed());
        Here.panels_.first().tabs_.first().unsaved_ = false;
        Here.panels_.first().tabs_.first().tool_ = true;
        Route.mode_ = SendMode::Copy;
        QCOMPARE(Decide().empty_, EmptyPanel::Unchanged);
        QVERIFY(Decide().message_.contains("복사"));
        Route.intoWorkspace_ = "work";
        Route.intoPanel_ = "source";
        Here.panels_.first().full_ = true;
        QVERIFY(!Decide().Allowed());
        Route.mode_ = SendMode::Move;
        QVERIFY(Decide().Allowed());
        QCOMPARE(Decide().empty_, EmptyPanel::Unchanged);
        Route.insertion_ = 7;
        QVERIFY(!Decide().Allowed());
        Route.insertion_ = -1;
        Here.panels_.append(Away.panels_.first());
        Route.split_ = Edge::Right;
        QCOMPARE(Decide().empty_, EmptyPanel::Close);
        Route = {"work", "source", "source-tab", {}, {}, SendMode::Move, -1, {}, true};
        QVERIFY(Decide().Allowed());
        Here.panels_.first().tabs_.clear();
        QVERIFY(!Decide().Allowed());
        QVERIFY(MoveRules::Capacity(62, 2).isEmpty());
        QVERIFY(!MoveRules::Capacity(62, 3).isEmpty());
    }

    void existingSoloBar()
    {
        fm::ui::PanelTabStrip Strip;
        Strip.tabBar()->addTab("문서");
        Strip.resize(658, 32);
        auto* Bar = new QWidget;
        auto* Row = new QHBoxLayout(Bar);
        Row->setContentsMargins(0, 0, 0, 0);
        Row->addWidget(new QPushButton("F11"));
        Strip.setTrailingWidget(Bar);
        Strip.show();
        auto* Head = CPanelHead::Attach(&Strip);
        QVERIFY(Head);
        QCOMPARE(CPanelHead::Attach(&Strip), Head);
        Head->SetPanel({}, 2, false, false);
        QVERIFY(Head->isHidden());
        Head->SetPanel("백업", 3, true, true);
        QTRY_VERIFY(Head->isVisible() && Head->width() >= Head->sizeHint().width());
        QCOMPARE(Strip.trailingWidget(), Bar);
        Head->BeginRename();
        QTRY_VERIFY(Head->width() >= 160);
        QCOMPARE(Bar->findChildren<CPanelHead*>().size(), 1);
    }

    void shellWarning()
    {
        CPanelCloseDialog Dialog("서버", "NAS", 2, "사진", nullptr, "탭 64개", 2);
        Dialog.show();
        QPushButton* Accept = nullptr;
        for (auto* Button : Dialog.findChildren<QPushButton*>()) if (Button->text().contains("패널 닫기")) Accept = Button;
        QVERIFY(Accept && !Accept->isEnabled());
        for (auto* All : Dialog.findChildren<QRadioButton*>()) if (All->isEnabled()) All->click();
        QVERIFY(!Dialog.MoveTabs() && Accept->isEnabled());
        QVERIFY(Shot(&Dialog, "Confirms", {41, 541, 658, 228}, false, "Shells"));
    }

    void hitTest_data()
    {
        QTest::addColumn<int>("Count");
        for (int Count : {1, 2, 3, 6}) QTest::newRow(qPrintable(QString::number(Count))) << Count;
    }
    void hitTest()
    {
        QFETCH(int, Count);
        auto Layout = PanelLayout::Make(Preset::One, {"a"});
        for (int I = 1; I < Count; ++I) QVERIFY(Layout.Split("a", Edge::Right, QString::number(I)));
        const auto Placed = Layout.Arrange({20, 40, Count * 900, 600}, 4, [](const auto&) { return QSize(800, 500); });
        QVERIFY(Placed.fits_);
        TabDropInput Input;
        Input.tabs_ = 4;
        Input.handleWidth_ = 4;
        const auto At = [&](QPoint Pos) { return TabDropAt(Layout, Placed, Pos, Input); };
        for (const auto& Id : Layout.Ids()) {
            const auto Area = Placed.panels_.value(Id);
            const auto Center = Area.center();
            Input.strip_ = QRect(Area.topLeft(), QSize(Area.width(), 32));
            Input.insertion_ = 2;
            Input.lineX_ = Center.x();
            const auto Insert = At(Input.strip_.center());
            QCOMPARE(Insert.panel_, Id);
            QCOMPARE(Insert.kind_, TabDrop::Kind::Insert);
            QCOMPARE(Insert.insertion_, 2);
            QCOMPARE(Insert.mark_.x(), Center.x());
            QCOMPARE(At(Center).kind_, TabDrop::Kind::Append);
            QCOMPARE(At(Center).insertion_, 4);
            const QList<QPair<Edge, QPoint>> Targets{{Edge::Left, {Area.left(), Center.y()}}, {Edge::Top, {Center.x(), Area.top() + 34}},
                {Edge::Right, {Area.right(), Center.y()}}, {Edge::Bottom, {Center.x(), Area.bottom()}}};
            for (auto [Side, Point] : Targets) {
                const auto Drop = At(Point);
                if (Count == 6) { QVERIFY(!Drop.Allowed()); QVERIFY(!Drop.hint_.isEmpty()); continue; }
                QCOMPARE(Drop.kind_, TabDrop::Kind::Split);
                QCOMPARE(Drop.edge_, Side);
                QVERIFY(Drop.mark_.contains(Point));
                QVERIFY(Drop.mark_.width() >= 384 && Drop.mark_.height() >= 240);
            }
        }
        QVERIFY(!At({0, 0}).Allowed());
        for (const auto& Handle : Placed.handles_) QVERIFY(!At(Handle.area_.center()).Allowed());
    }

    void boundaries()
    {
        auto Layout = PanelLayout::Make(Preset::One, {"a"});
        PanelLayout::Placement Placed;
        Placed.panels_["a"] = {0, 0, 771, 483};
        TabDropInput Input;
        Input.handleWidth_ = 4;
        const auto At = [&](QPoint Pos) { return TabDropAt(Layout, Placed, Pos, Input); };
        QVERIFY(!At({0, 245}).Allowed());
        QVERIFY(!At({390, 480}).Allowed());
        QVERIFY(At({390, 245}).edges_.isEmpty());
        Placed.panels_["a"] = {0, 0, 772, 484};
        QCOMPARE(At({0, 245}).mark_.width(), 384);
        QCOMPARE(At({390, 480}).mark_.height(), 240);
        QCOMPARE(At({441, 241}).edge_, Edge::Right);
        Input.tabs_ = 64;
        QVERIFY(!At({390, 245}).Allowed());
        QVERIFY(At({0, 245}).Allowed());
        Input.source_ = "a";
        QVERIFY(At({390, 245}).Allowed());
        Input.copy_ = true;
        QVERIFY(!At({390, 245}).Allowed());
        Input.unsaved_ = true;
        QVERIFY(!At({0, 245}).Allowed());
        Input.copy_ = false;
        Input.quick_ = true;
        QVERIFY(!At({0, 245}).Allowed());
    }

    void head()
    {
        fm::ui::PanelTabStrip Strip;
        Strip.tabBar()->addTab("문서");
        const auto Tall = Strip.sizeHint().height();
        Strip.resize(658, Tall);
        Strip.show();
        auto* Solo = new QPushButton("모두 보기");
        Solo->hide();
        auto* Head = CPanelHead::Attach(&Strip, Solo);
        Head->SetPanel({}, 2, true, false);
        QVERIFY(Head->isHidden());
        Solo->show();
        QVERIFY(Head->isVisible());
        QCOMPARE(Head->width(), Solo->sizeHint().width());
        Solo->hide();
        Head->SetPanel("고른 사진", 3, true, true);
        QVERIFY(Head->isVisible());
        QVERIFY(Head->accessibleName().contains("대상 고정"));
        QCOMPARE(Strip.sizeHint().height(), Tall);
        Strip.resize(479, Tall);
        QCOMPARE(Head->width(), 60);
        Strip.resize(480, Tall);
        QVERIFY(Head->width() > 60);
        QCOMPARE(Head->geometry().right(), 475);
        QSignalSpy Rename(Head, &CPanelHead::renameRequested);
        Head->BeginRename();
        auto* Edit = Head->findChild<QLineEdit*>();
        QCOMPARE(Edit->width(), 160);
        QVERIFY(!Edit->accessibleName().isEmpty());
        Edit->setText("새 이름");
        QTest::keyClick(Edit, Qt::Key_Escape);
        QCOMPARE(Rename.size(), 0);
        Head->BeginRename();
        Edit->setText("   ");
        QTest::keyClick(Edit, Qt::Key_Return);
        QCOMPARE(Rename.size(), 1);
        QCOMPARE(Rename.first().first().toString(), QString());
        QCOMPARE(Strip.sizeHint().height(), Tall);
    }

    void stripInsertion()
    {
        QWidget View;
        View.resize(800, 500);
        fm::ui::PanelTabStrip Strip(&View);
        Strip.setGeometry(35, 22, 658, 32);
        auto* Tabs = Strip.tabBar();
        Tabs->addTab("문서");
        Tabs->addTab("카메라 원본");
        View.show();
        QCoreApplication::processEvents();
        const auto Layout = PanelLayout::Make(Preset::One, {"a"});
        PanelLayout::Placement Placed;
        Placed.panels_["a"] = View.rect();
        for (int I = 0; I <= Tabs->count(); ++I) {
            const auto Rect = Tabs->tabRect(qMin(I, 1));
            const auto Cursor = Tabs->mapTo(&View, QPoint(I == 2 ? Rect.right() : Rect.left() + 2, Rect.center().y()));
            TabDropInput Input;
            Input.ReadStrip(&View, &Strip, Cursor);
            const auto Drop = TabDropAt(Layout, Placed, Cursor, Input);
            QCOMPARE(Drop.kind_, TabDrop::Kind::Insert);
            QCOMPARE(Drop.insertion_, I);
            QCOMPARE(Drop.mark_.height(), Strip.height() - 4);
            QVERIFY(qAbs(Drop.mark_.x() - Cursor.x()) <= 5);
        }
    }

    void mousePicker()
    {
        CTabSendDialog Dialog(Sample(), {});
        Dialog.show();
        QSignalSpy Pick(&Dialog, &CTabSendDialog::selected);
        for (auto* Button : Dialog.findChildren<QAbstractButton*>()) {
            if (Button->accessibleName().contains("지금 자리")) QVERIFY(!Button->isEnabled());
            if (Button->accessibleName().contains("NAS 백업")) {
                QTest::mouseClick(Button, Qt::LeftButton);
                break;
            }
        }
        QCOMPARE(Pick.size(), 1);
        QCOMPARE(Pick.first()[1].toString(), "ws5-p3");
    }

    void picker_data()
    {
        QTest::addColumn<Qt::KeyboardModifiers>("Mods");
        QTest::addColumn<SendMode>("Mode");
        QTest::newRow("move") << Qt::KeyboardModifiers{} << SendMode::Move;
        QTest::newRow("follow") << Qt::KeyboardModifiers(Qt::ShiftModifier) << SendMode::Follow;
        QTest::newRow("copy") << Qt::KeyboardModifiers(Qt::ControlModifier) << SendMode::Copy;
    }

    void picker()
    {
        QFETCH(Qt::KeyboardModifiers, Mods);
        QFETCH(SendMode, Mode);
        CTabSendDialog Dialog(Sample(), {});
        Dialog.show();
        QCoreApplication::processEvents();
        QSignalSpy Pick(&Dialog, &CTabSendDialog::selected);
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_3);
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_Right);
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_Down);
        QVERIFY(Dialog.focusWidget()->accessibleName().contains("파일"));
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_Up);
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_Left);
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_1);
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_Right);
        QTest::keyClick(Dialog.focusWidget(), Qt::Key_Return, Mods);
        QCOMPARE(Pick.size(), 1);
        QCOMPARE(Pick.first()[0].toString(), "ws1");
        QCOMPARE(Pick.first()[1].toString(), "ws1-p2");
        QCOMPARE(Pick.first()[2].value<SendMode>(), Mode);
    }

    void pickerLimits()
    {
        auto Values = TenEntries();
        Values[1].panels_[0].full_ = true;
        DestinationOptions Options;
        Options.copyProblem_ = "저장하지 않은 문서";
        CTabSendDialog Dialog(Values, Options);
        Dialog.show();
        QSignalSpy Pick(&Dialog, &CTabSendDialog::selected), New(&Dialog, &CTabSendDialog::newRequested);
        for (auto* Button : Dialog.findChildren<QAbstractButton*>()) QVERIFY(!Button->accessibleName().isEmpty());
        QTest::keyClick(&Dialog, Qt::Key_9);
        auto* Selected = Dialog.focusWidget();
        QVERIFY(Selected->accessibleName().contains("시험 PC"));
        QTest::keyClick(&Dialog, Qt::Key_2);
        QCOMPARE(Dialog.focusWidget(), Selected);
        QTest::keyClick(&Dialog, Qt::Key_Enter, Qt::ControlModifier);
        QVERIFY(Pick.isEmpty());
        QTest::keyClick(&Dialog, Qt::Key_Escape);
        QVERIFY(!Dialog.isVisible());
        Dialog.show();
        QTest::keyClick(&Dialog, Qt::Key_N);
        QCOMPARE(New.size(), 1);
        QVERIFY(Pick.isEmpty());
    }

    void actions()
    {
        PanelMenuState State;
        State.count_ = 1;
        State.rightProblem_ = "너비가 부족합니다.";
        CPanelMenu Menu(State);
        auto Items = Menu.actions();
        QVERIFY(!Items.last()->isEnabled());
        QVERIFY(!Items[3]->isEnabled());
        QVERIFY(Items[3]->text().contains(State.rightProblem_));
        QSignalSpy Presets(&Menu, &CPanelMenu::layoutRequested);
        auto* Grid = qobject_cast<QWidgetAction*>(Items[5]->menu()->actions().first())->defaultWidget();
        const auto Choices = Grid->findChildren<QAbstractButton*>();
        QCOMPARE(Menu.Layouts(), Items[5]->menu());
        QCOMPARE(Choices.size(), 6);
        Choices[2]->click();
        QCOMPARE(Presets.size(), 1);
        QCOMPARE(Presets.first()[0].value<Preset>(), Preset::NarrowWide);
        CTabSendMenu Send(Sample(), {}, {}, {});
        QSignalSpy Pick(&Send, &CTabSendMenu::selected);
        Send.actions()[Send.actions().size() - 2]->trigger();
        Send.actions()[1]->trigger();
        QCOMPARE(Pick.size(), 1);
        QCOMPARE(Pick.first()[1].toString(), "ws5-p2");
        QCOMPARE(Pick.first()[2].value<SendMode>(), SendMode::Follow);
        CPanelCloseDialog Close("사진 정리", "NAS 백업", 2, "고른 사진");
        QVERIFY(Close.MoveTabs());
        Close.findChildren<QRadioButton*>().last()->click();
        QVERIFY(!Close.MoveTabs());
        CSplitNotice Notice(Edge::Right, State.rightProblem_, true);
        QSignalSpy Try(&Notice, &CSplitNotice::splitRequested);
        Notice.findChild<QPushButton*>()->click();
        QCOMPARE(Try.first().first().value<Edge>(), Edge::Bottom);
    }

    void unavailable()
    {
        CPanelCloseDialog Close("사진 정리", "NAS 백업", 2, "고른 사진", nullptr, "탭이 64개입니다.");
        QVERIFY(!Close.MoveTabs());
        auto* All = Close.findChildren<QRadioButton*>().last();
        auto* Confirm = Close.findChildren<QPushButton*>().last();
        QVERIFY(!Confirm->isEnabled());
        All->click();
        QVERIFY(Confirm->isEnabled());
        CSplitNotice Notice(Edge::Right, "패널은 여섯 개까지 둘 수 있습니다.", false);
        QVERIFY(!Notice.findChild<QPushButton*>());
        DestinationOptions Options;
        Options.newProblem_ = "워크스페이스 개수 제한";
        CTabSendDialog Picker({}, Options);
        QSignalSpy New(&Picker, &CTabSendDialog::newRequested);
        QTest::keyClick(&Picker, Qt::Key_N);
        QTest::keyClick(&Picker, Qt::Key_Enter);
        QCOMPARE(New.size(), 0);
    }

    void targets()
    {
        CCopyTarget Copy;
        Copy.resize(686, 32);
        Copy.SetEntries(Sample());
        Copy.show();
        QCOMPARE(Copy.Path(), Sample()[4].panels_[1].tabs_[0].place_);
        QSignalSpy Pick(&Copy, &CCopyTarget::selected), Browse(&Copy, &CCopyTarget::browseRequested);
        auto* Button = Copy.findChild<QPushButton*>("hc.target.panel");
        QVERIFY(Button->accessibleName().contains("고른 사진"));
        Button->click();
        auto* Popup = QApplication::activePopupWidget();
        QVERIFY(Popup);
        QTest::keyClick(Popup, Qt::Key_B);
        QCOMPARE(Browse.size(), 1);
        Button->click();
        QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_W);
        auto* Other = Copy.findChild<CTabSendDialog*>();
        QVERIFY(Other);
        QTest::keyClick(Other, Qt::Key_1);
        QTest::keyClick(Other, Qt::Key_Return);
        QCOMPARE(Pick.size(), 1);
        QCOMPARE(Pick.first()[0].toString(), "ws1");
        QCOMPARE(Copy.Path(), Sample()[0].panels_[0].tabs_[1].place_);
        Copy.SetTarget("ws3", "ws3-p1");
        QVERIFY(Copy.Path().isEmpty());
        DestinationOptions Options;
        Options.folders_["ws3"]["ws3-p1"] = "D:/Logs";
        Copy.SetEntries(Sample(), Options);
        Copy.SetTarget("ws3", "ws3-p1");
        QCOMPARE(Copy.Path(), "D:/Logs");
    }

    void pictures_data()
    {
        QTest::addColumn<bool>("Dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void pictures()
    {
        QFETCH(bool, Dark);
        ThemeManager::instance().setScheme(Dark ? ThemeManager::Scheme::Dark : ThemeManager::Scheme::Light);
        const auto Values = Sample();
        DestinationOptions Options;
        Options.title_ = "휴대폰";
        fm::ui::PanelTabStrip Strip;
        Strip.resize(658, 32);
        Strip.tabBar()->addTab("고른 사진");
        Strip.tabBar()->addTab("인화할 것");
        Strip.setTabMenuIcon(0, "folder");
        Strip.setTabMenuIcon(1, "folder");
        Strip.show();
        auto* Head = CPanelHead::Attach(&Strip);
        Head->SetPanel("고른 사진", 3, true, false);
        QVERIFY(Shot(&Strip, "PanelHead", {41, 495, 658, 32}, Dark));
        Head->SetPanel({}, 2, true, false);
        // 독립 창에만 Qt가 붙이는 레이아웃 하한을 풀어 시안의 탭 줄 크기로 찍는다.
        Strip.setMinimumWidth(0);
        Strip.resize(320, 32);
        Strip.setPaneActive(true);
        Strip.setInsertionMark(1);
        QVERIFY(Shot(&Strip, "MoveRules", {41, 129, 320, 32}, Dark));
        Strip.setInsertionMark(-1);
        Strip.setPaneActive(false);
        Strip.resize(658, 32);
        Strip.tabBar()->setTabText(0, "가족 사진");
        Strip.tabBar()->setTabText(1, "공유 폴더");
        Head->SetPanel("NAS 백업", 3, true, true);
        QVERIFY(Shot(&Strip, "PanelHead", {41, 715, 658, 32}, Dark, "Pinned"));
        Head->SetPanel("원본", 3, false, false);
        Strip.tabBar()->setTabText(0, "카메라 원본");
        Strip.tabBar()->setTabText(1, "휴대폰");
        Head->BeginRename();
        QVERIFY(Shot(&Strip, "PanelHead", {741, 721, 658, 32}, Dark, "Rename"));
        QTest::keyClick(Head->findChild<QLineEdit*>(), Qt::Key_Escape);
        Head->SetPanel("고른 사진", 3, true, false);
        Strip.resize(398, 32);
        QVERIFY(Shot(&Strip, "PanelHead", {741, 869, 398, 32}, Dark, "Narrow"));
        CPanelMenu Menu({});
        Menu.setAnimated(false);
        Menu.popup({0, 0});
        QVERIFY(Shot(&Menu, "PanelHead", {1069, 191, 320, 357}, Dark, "Menu"));
        auto* Grid = qobject_cast<QWidgetAction*>(Menu.actions()[5]->menu()->actions().first())->defaultWidget();
        Grid->resize(Grid->sizeHint());
        QVERIFY(Shot(Grid, "Layouts", {40, 178, 1352, 176}, Dark));
        Menu.close();
        CTabSendMenu Send(Values, Options, {}, {});
        Send.setAnimated(false);
        Send.popup({0, 0});
        QVERIFY(Shot(&Send, "TabMenu", {460, 268, 368, 428}, Dark));
        Send.close();
        CTabSendDialog Picker(Values, Options);
        Picker.show();
        Picker.Select("ws1", "ws1-p2");
        QCOMPARE(Picker.size(), QSize(1072, 518));
        QVERIFY(Shot(&Picker, "TabSend", {40, 40, 1072, 518}, Dark));
        Picker.close();
        CCopyTarget Copy;
        Copy.resize(686, 32);
        Copy.SetEntries(Values);
        Copy.show();
        QVERIFY(Shot(&Copy, "CopyTarget", {617, 369, 686, 32}, Dark, "Target"));
        Copy.findChild<QPushButton*>("hc.target.panel")->click();
        auto* Popup = QApplication::activePopupWidget();
        QVERIFY(Popup);
        QVERIFY(Shot(Popup, "CopyTarget", {793, 403, 510, 191}, Dark));
        Popup->close();
        CPanelCloseDialog Close("사진 정리", "NAS 백업", 2, "고른 사진");
        Close.show();
        QVERIFY(Shot(&Close, "Confirms", {41, 541, 658, 228}, Dark));
        CSplitNotice Notice(Edge::Right, "패널 너비는 640입니다. 나누면 384보다 좁아집니다.", true);
        Notice.resize(660, 78);
        Notice.show();
        QVERIFY(Shot(&Notice, "Confirms", {740, 596, 660, 78}, Dark, "Notice"));
        QWidget View;
        View.resize(924, 398);
        View.show();
        const auto Layout = PanelLayout::Make(Preset::One, {"a"});
        PanelLayout::Placement Placed;
        Placed.panels_["a"] = View.rect();
        const QPoint Cursor(522, 187);
        TabDropOverlay Overlay(&View);
        const auto Drop = TabDropAt(Layout, Placed, Cursor, {"b", "고른 사진"});
        QCOMPARE(Drop.kind_, TabDrop::Kind::Split);
        Overlay.ShowDrop(&View, Drop, Cursor, Values[4].panels_[0].tabs_[1]);
        QVERIFY(Overlay.windowFlags().testFlag(Qt::WindowTransparentForInput));
        QVERIFY(Shot(&Overlay, "TabDrag", {988, 81, 924, 398}, Dark));
    }

    void switchDuringDrag()
    {
        // offscreen에서는 exec가 즉시 끝난다. VM 전용 하네스가 켠 경우만 마우스를 움직인다.
        if (QGuiApplication::platformName() != "windows" || !qEnvironmentVariableIsSet("HC_UI_LOCAL_ROOT")
            || qEnvironmentVariable("HC_PANEL_VM") != "1") QSKIP("VM only");
        QStackedWidget Stack;
        auto* Source = new QWidget;
        auto* Target = new Receiver;
        Stack.addWidget(Source);
        Stack.addWidget(Target);
        Stack.resize(400, 300);
        Stack.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Stack));
        Stack.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&Stack));
        const auto Before = QCursor::pos();
        QCursor::setPos(Source->mapToGlobal(QPoint{20, 20}));
        QTest::qWait(100);
        QCOMPARE(QApplication::widgetAt(QCursor::pos()), Source);
        mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
        QTest::qWait(100);
        auto* Drag = new QDrag(Source);
        auto* Mime = new QMimeData;
        Mime->setText("tab1");
        Drag->setMimeData(Mime);
        // Windows OLE의 중첩 이벤트 처리 중에도 버튼 해제는 반드시 실행한다.
        POINT Point{};
        GetCursorPos(&Point);
        QTimer::singleShot(120, &Stack, [&] { Stack.setCurrentWidget(Target); });
        std::jthread Pointer([Point] {
            for (int I = 1; I <= 12; ++I) {
                Sleep(60);
                SetCursorPos(Point.x + I * 12, Point.y + I * 8);
            }
            Sleep(100);
            mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
        });
        const auto Result = Drag->exec(Qt::MoveAction);
        Pointer.join();
        QCursor::setPos(Before);
        qInfo() << "switched" << Source->isHidden() << "received" << Target->received_ << Result;
        QVERIFY(Source->isHidden());
        QCOMPARE(Result, Qt::MoveAction);
        QCOMPARE(Target->received_, "tab1");
    }
    void nativeOverlay()
    {
        if (QGuiApplication::platformName() != "windows" || qEnvironmentVariable("HC_PANEL_VM") != "1") QSKIP("VM only");
        QWidget Host;
        Host.resize(400, 300);
        Host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Host));
        Host.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&Host));
        const HWND Child = CreateWindowW(L"STATIC", L"", WS_VISIBLE | WS_CHILD | SS_BLACKRECT,
            0, 0, 350, 250, HWND(Host.winId()), nullptr, GetModuleHandle(nullptr), nullptr);
        QVERIFY(Child);
        auto Sample = [&] {
            QTest::qWait(180);
            const auto Point = Host.mapToGlobal(QPoint(100, 100));
            return Host.screen()->grabWindow(0, Point.x(), Point.y(), 4, 4).toImage().pixelColor(0, 0);
        };
        const auto Native = Sample();
        QWidget Overlay(&Host);
        Overlay.resize(300, 200);
        Overlay.setAutoFillBackground(true);
        Overlay.setBackgroundRole(QPalette::Highlight);
        Overlay.show();
        Overlay.raise();
        const auto Embedded = Sample();
        Overlay.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);
        Overlay.setAttribute(Qt::WA_ShowWithoutActivating);
        Overlay.move(Host.mapToGlobal(QPoint()));
        Overlay.show();
        const auto Floating = Sample();
        qInfo() << "native" << Native << "child" << Embedded << "tool" << Floating;
        QCOMPARE(Floating, Overlay.palette().highlight().color());
        QVERIFY(Floating != Native);
        QCOMPARE(QApplication::activeWindow(), &Host);
    }
};

int main(int Argc, char** Argv)
{
    QTemporaryFile File("panel-screen-XXXXXX");
    if (qEnvironmentVariable("QT_QPA_PLATFORM") == "offscreen") {
        const auto Scale = qMax(1., qEnvironmentVariable("QT_SCALE_FACTOR").toDouble());
        const QJsonObject Screen{{"name", "panel"}, {"x", 0}, {"y", 0}, {"width", qRound(2200 * Scale)}, {"height", qRound(1300 * Scale)},
            {"logicalDpi", 96}, {"logicalBaseDpi", 96}, {"dpr", 1.0}};
        if (!File.open()) return 1;
        File.write(QJsonDocument(QJsonObject{{"screens", QJsonArray{Screen}}}).toJson(QJsonDocument::Compact));
        File.close();
        qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + QFileInfo(File.fileName()).fileName().toUtf8());
    }
    QApplication App(Argc, Argv);
    PanelTests Tests;
    return QTest::qExec(&Tests, Argc, Argv);
}
#include "panelTests.moc"
