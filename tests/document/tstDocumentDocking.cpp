#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "commonLibs/document/epub/epubTemplate.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/documentToolPanel.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "UniqueLibs/document/explorerPanel.hpp"
#include "UniqueLibs/document/workspace/workspaceState.hpp"
#include "UniqueLibs/document/markdownDocumentView.hpp"
#include "UniqueLibs/document/markdownProcessView.hpp"
#include "UniqueLibs/document/search/documentSearchPanel.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "documentTabsProbe.hpp"

#include <fmdock/DockManager.h>
#include <fmdock/FloatingWindow.h>

#include <Windows.h>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDir>
#include <QJsonDocument>
#include <QFile>
#include <QFileDialog>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPdfWriter>
#include <QPointer>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStyle>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>

#include <algorithm>

// HyperEditor 도킹 통합(P6): 문서는 중앙 영역의 도크, 파일에서 찾기 · 개요 · 책 구조 · 문제 · 출력은 도구 창.
using namespace hc::document;
using fm::dock::DropArea;
namespace
{
    bool Put(const QString& Path, const QByteArray& Bytes)
    { QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size(); }
    QJsonObject Document(const DocumentWorkspaceWidget& Widget, const QString& Id)
    { for (auto Item : Widget.Snapshot()["documents"].toArray()) if (Item.toObject()["documentId"].toString() == Id) return Item.toObject(); return {}; }
    bool Ready(const DocumentWorkspaceWidget& Widget, const QString& Id) { return Document(Widget, Id)["lifecycle"].toString() == "ready"; }
    QString Active(const DocumentWorkspaceWidget& Widget) { return Widget.Snapshot()["activeDocumentId"].toString(); }
    // Settings and recovery in a temporary product directory for each test.
    struct Profile
    {
        QTemporaryDir root_;
        QVariant previous_ = qApp->property("documentViewsConfigDir");
        Profile()
        {
            qApp->setProperty("documentViewsConfigDir", root_.path());
            Put(hc::settings::UnifiedConfig::FileName(root_.path()), R"({"schemaVersion":2,"documentViews":{}})");
        }
        ~Profile() { qApp->setProperty("documentViewsConfigDir", previous_); }
        QString Path(const QString& Name) const { return root_.filePath(Name); }
    };
    // Opens the menu a context-menu event shows over Target and returns its rows (text before the tab, enabled).
    // Run (optional) is the row to trigger before the menu closes.
    QList<QPair<QString, bool>> MenuRows(QWidget* Target, const QString& Run = {})
    {
        QList<QPair<QString, bool>> Rows;
        QTimer::singleShot(80, [&Rows, Run] {
            auto* Menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()); if (!Menu) return;
            QAction* Chosen = nullptr;
            for (auto* Action : Menu->actions()) {
                if (Action->isSeparator()) continue;
                const auto Text = Action->text().section(QLatin1Char('\t'), 0, 0);
                Rows.append({Text, Action->isEnabled()});
                if (Text == Run) Chosen = Action;
            }
            Menu->close();
            if (Chosen) Chosen->trigger();
        });
        QContextMenuEvent Event(QContextMenuEvent::Mouse, Target->rect().center(), Target->mapToGlobal(Target->rect().center()));
        QApplication::sendEvent(Target, &Event);
        return Rows;
    }
    bool Has(const QList<QPair<QString, bool>>& Rows, const QString& Text, bool Enabled)
    { for (const auto& Row : Rows) if (Row.first == Text) return Row.second == Enabled; return false; }
    // The hit test as Windows routes it: WindowFromPoint names the deepest child window and skips same-thread
    // children that answer HTTRANSPARENT; that window then answers WM_NCHITTEST.
    LRESULT RoutedHit(HWND Root, POINT Point)
    {
        const auto Target = WindowFromPoint(Point);
        if (GetAncestor(Target, GA_ROOT) != Root) return -100;
        return SendMessageW(Target, WM_NCHITTEST, 0, MAKELPARAM(Point.x, Point.y));
    }
    // Left, right and bottom resize borders lie outside the client area, the visible edge; the caption is client
    // area up to the window's top, where a band answers HTTOP. Returns what differs.
    QString EdgeProblems(QWidget& Window)
    {
        const auto Root = reinterpret_cast<HWND>(Window.winId());
        // WindowFromPoint needs the window on top at the probed points.
        SetWindowPos(Root, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        const auto Restore = qScopeGuard([Root] { SetWindowPos(Root, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); });
        QTest::qWait(100);
        RECT Bounds{}, Client{};
        GetWindowRect(Root, &Bounds); GetClientRect(Root, &Client); MapWindowPoints(Root, HWND_DESKTOP, reinterpret_cast<POINT*>(&Client), 2);
        QStringList Problems;
        if (Client.top != Bounds.top || Client.left <= Bounds.left || Client.right >= Bounds.right || Client.bottom >= Bounds.bottom)
            Problems << QString("client %1,%2,%3,%4 in window %5,%6,%7,%8").arg(Client.left).arg(Client.top).arg(Client.right).arg(Client.bottom)
                .arg(Bounds.left).arg(Bounds.top).arg(Bounds.right).arg(Bounds.bottom);
        const LONG Left = Bounds.left + 2, Right = Bounds.right - 2, Top = Bounds.top + 2, Bottom = Bounds.bottom - 2;
        const LONG MidX = (Left + Right) / 2, MidY = (Top + Bottom) / 2;
        const QList<QPair<POINT, LRESULT>> Edges{{{Left, MidY}, HTLEFT}, {{Right, MidY}, HTRIGHT}, {{MidX, Top}, HTTOP}, {{MidX, Bottom}, HTBOTTOM},
            {{Left, Top}, HTTOPLEFT}, {{Right, Top}, HTTOPRIGHT}, {{Left, Bottom}, HTBOTTOMLEFT}, {{Right, Bottom}, HTBOTTOMRIGHT}};
        for (const auto& Edge : Edges)
            if (const auto Hit = RoutedHit(Root, Edge.first); Hit != Edge.second)
                Problems << QString("(%1,%2) hit %3, expected %4").arg(Edge.first.x).arg(Edge.first.y).arg(Hit).arg(Edge.second);
        return Problems.join("; ");
    }
}
class DocumentDockingTests final : public QObject
{
    Q_OBJECT
public:
    static void initMain() { QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings); }

private slots:
    void documentsAreCentralDocks()
    {
        Profile Settings; QVERIFY(Put(Settings.Path("a.txt"), "alpha\r\n")); QVERIFY(Put(Settings.Path("b.txt"), "beta\r\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget); QVERIFY(Tabs);
        // Without documents the start page fills the empty central area.
        auto* Start = Widget.findChild<QWidget*>("documentStartPage"); QVERIFY(Start); QTRY_VERIFY(Start->isVisible());
        // Tool windows have their default positions without taking up space on the start page.
        for (const auto* Kind : {"search", "outline", "bookTree", "problems", "output"}) QVERIFY2(Tabs.tool(QString::fromLatin1(Kind)), Kind);
        for (const auto* Kind : {"search", "outline", "bookTree", "problems", "output"}) QVERIFY2(Tabs.tool(QString::fromLatin1(Kind))->isClosed(), Kind);
        QVERIFY(Tabs.tool("output")->isAutoHidden());
        const auto A = Widget.Handle({{"action", "open"}, {"path", Settings.Path("a.txt")}})["documentId"].toString();
        const auto B = Widget.Handle({{"action", "open"}, {"path", Settings.Path("b.txt")}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, A) && Ready(Widget, B));
        QCOMPARE(Tabs.count(), 2); QCOMPARE(Tabs.tabText(0), QString("a.txt")); QCOMPARE(Tabs.tabText(1), QString("b.txt"));
        QVERIFY(Tabs.dock(0)->isInCentralArea()); QCOMPARE(Tabs.dock(0)->dockArea(), Tabs.dock(1)->dockArea());
        QVERIFY(Tabs.dock(0)->isDocument()); QCOMPARE(Active(Widget), B); QVERIFY(!Start->isVisible());
        // An edit marks the tab like the old tab bar did.
        QVERIFY(!Widget.Handle({{"action", "replaceText"}, {"documentId", B}, {"text", "changed"}}).contains("error"));
        QTRY_VERIFY(Tabs.tabText(1).endsWith(" *"));
        // The tab close button goes through the save prompt.
        int Prompts = 0; Widget.SetClosePrompt([&](const QString&) { ++Prompts; return int(QMessageBox::Discard); });
        Tabs.requestClose(1); QTRY_COMPARE(Tabs.count(), 1); QCOMPARE(Prompts, 1); QTRY_COMPARE(Active(Widget), A);
        Tabs.requestClose(0); QTRY_COMPARE(Tabs.count(), 0); QTRY_VERIFY(Start->isVisible());
    }
    void closingTabByShortcutFocusesNextText_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::newRow("editor") << false;
        QTest::newRow("viewer") << true;
    }
    void closingTabByShortcutFocusesNextText()
    {
        QFETCH(bool, Hosted);
        Profile Settings;
        QVERIFY(Put(Settings.Path("a.txt"), "alpha\r\n"));
        QVERIFY(Put(Settings.Path("b.txt"), "beta\r\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery"), Hosted);
        Widget.resize(1000, 700);
        Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        QApplication::setActiveWindow(&Widget);
        test::DocumentTabs Tabs(&Widget);
        const auto A = Widget.Handle({{"action", "open"}, {"path", Settings.Path("a.txt")}})["documentId"].toString();
        const auto B = Widget.Handle({{"action", "open"}, {"path", Settings.Path("b.txt")}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, A) && Ready(Widget, B));
        QCOMPARE(Active(Widget), B);
        auto* Second = qobject_cast<DocumentViewPane*>(Tabs.currentWidget());
        QVERIFY(Second && Second->InputWidget());
        QTRY_VERIFY(Second->InputWidget()->hasFocus());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_W, Qt::ControlModifier);
        QTRY_COMPARE(Tabs.count(), 1);
        QCOMPARE(Active(Widget), A);
        auto* First = qobject_cast<DocumentViewPane*>(Tabs.currentWidget());
        QVERIFY(First && First->InputWidget());
        QTRY_VERIFY(First->InputWidget()->hasFocus());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_W, Qt::ControlModifier);
        QTRY_COMPARE(Tabs.count(), 0);
    }
    void splitMoveAndFocusFollow()
    {
        Profile Settings; QVERIFY(Put(Settings.Path("a.txt"), "alpha\r\n")); QVERIFY(Put(Settings.Path("b.txt"), "beta\r\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget)); QApplication::setActiveWindow(&Widget);
        test::DocumentTabs Tabs(&Widget);
        const auto A = Widget.Handle({{"action", "open"}, {"path", Settings.Path("a.txt")}})["documentId"].toString();
        const auto B = Widget.Handle({{"action", "open"}, {"path", Settings.Path("b.txt")}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, A) && Ready(Widget, B));
        auto* Next = Widget.findChild<QAction*>("tab.next"); QVERIFY(Next); QTRY_VERIFY(Next->isEnabled());
        // Split: the two documents sit side by side in two central groups.
        QVERIFY(Tabs.manager()->moveDockWidget(Tabs.dock(1), DropArea::Right, Tabs.dock(0)->dockArea()));
        QTRY_COMPARE(Tabs.manager()->dockContainer()->centralAreas().size(), 2);
        QVERIFY(Tabs.dock(0)->isInCentralArea() && Tabs.dock(1)->isInCentralArea());
        // The focused document is the active one: status bar, menus and title follow it.
        qobject_cast<DocumentViewPane*>(Tabs.widget(0))->Focus(); QTRY_COMPARE(Active(Widget), A);
        QTRY_COMPARE(Widget.windowTitle(), QString("a.txt — HyperEditor"));
        qobject_cast<DocumentViewPane*>(Tabs.widget(1))->Focus(); QTRY_COMPARE(Active(Widget), B);
        // Each group holds one document now: next/previous tab cycles within the focused group only.
        QTRY_VERIFY(!Next->isEnabled());
        // A floating document window still activates through the workspace.
        Tabs.dock(0)->setFloating(); QTRY_VERIFY(Tabs.dock(0)->isFloating());
        Widget.Handle({{"action", "activate"}, {"documentId", A}}); QTRY_COMPARE(Active(Widget), A);
        Tabs.dock(0)->setFloating(); // already floating: no change
        QVERIFY(Tabs.manager()->moveDockWidget(Tabs.dock(0), DropArea::Center, Tabs.dock(1)->dockArea()));
        QTRY_VERIFY(!Tabs.dock(0)->isFloating()); QCOMPARE(Tabs.dock(0)->dockArea(), Tabs.dock(1)->dockArea());
        QTRY_VERIFY(Next->isEnabled());
    }
    void captionCloseResumesAfterRecoveryPublication()
    {
        class EditorWindow final : public DocumentWorkspaceWidget
        {
        public:
            using DocumentWorkspaceWidget::DocumentWorkspaceWidget;
        protected:
            void closeEvent(QCloseEvent* Event) override { Event->setAccepted(RequestClose()); }
        };

        Profile Settings;
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Settings.root_.path()),
            R"({"schemaVersion":2,"documentViews":{"textView":{"hotExitEnabled":true,"hotExitPolicyVersion":1}}})"));
        const auto Path = Settings.Path("close.txt");
        QVERIFY(Put(Path, "text opened for recovery"));
        EditorWindow Window(Settings.Path("recovery"));
        Window.resize(820, 580);
        Window.show();
        const auto Id = Window.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString();
        QTRY_VERIFY(Ready(Window, Id) && Window.IsIdle());
        QTest::qWait(120); // Drain the initial view-status updates before publishing.
        QTRY_VERIFY(Window.IsIdle());

        auto* Button = Window.findChild<QAbstractButton*>("fm.window.close");
        QVERIFY(Button);
        Window.move(Window.pos() + QPoint(24, 24)); // The session's window geometry changed.
        Window.Checkpoint();
        QVERIFY(!Window.IsIdle());
        Button->click();
        QVERIFY(Window.isVisible()); // The first close is waiting for the periodic write.
        QCOMPARE(Window.Snapshot()["documents"].toArray().size(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!Window.isVisible(), 10000);
    }

    // The title bar draws over the native frame. A native editor (Qt then makes its siblings and ancestors native)
    // and a floating document window keep every resize border; the content reaches the window's edges.
    void nativeWindowEdges()
    {
        if (QGuiApplication::platformName() != QLatin1String("windows")) QSKIP("needs real windows (QT_QPA_PLATFORM=windows)");
        const auto Dpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto RestoreDpi = qScopeGuard([Dpi] { SetThreadDpiAwarenessContext(Dpi); });
        Profile Settings; QVERIFY(Put(Settings.Path("a.txt"), "alpha\r\n")); QVERIFY(Put(Settings.Path("b.txt"), "beta\r\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1000, 700); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        QVERIFY(!Widget.windowFlags().testFlag(Qt::FramelessWindowHint)); QCOMPARE(Widget.layout()->contentsMargins(), QMargins{});
        test::DocumentTabs Tabs(&Widget);
        const auto A = Widget.Handle({{"action", "open"}, {"path", Settings.Path("a.txt")}})["documentId"].toString();
        const auto B = Widget.Handle({{"action", "open"}, {"path", Settings.Path("b.txt")}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, A) && Ready(Widget, B));
        Tabs.widget(0)->winId(); QTest::qWait(100);
        const auto Problems = EdgeProblems(Widget); QVERIFY2(Problems.isEmpty(), qPrintable(Problems));
        Tabs.dock(1)->setFloating(); QTRY_VERIFY(Tabs.dock(1)->isFloating());
        auto* Floating = Tabs.dock(1)->floatingWindow(); QVERIFY(Floating && QTest::qWaitForWindowExposed(Floating));
        QVERIFY(!Floating->windowFlags().testFlag(Qt::FramelessWindowHint));
        Tabs.widget(1)->winId(); QTest::qWait(100);
        const auto FloatingProblems = EdgeProblems(*Floating); QVERIFY2(FloatingProblems.isEmpty(), qPrintable(FloatingProblems));
    }
    void documentTabMenu()
    {
        Profile Settings; QVERIFY(Put(Settings.Path("a.txt"), "alpha\r\n")); QVERIFY(Put(Settings.Path("b.txt"), "beta\r\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget)); QApplication::setActiveWindow(&Widget);
        test::DocumentTabs Tabs(&Widget);
        const auto A = Widget.Handle({{"action", "open"}, {"path", Settings.Path("a.txt")}})["documentId"].toString();
        const auto B = Widget.Handle({{"action", "open"}, {"path", Settings.Path("b.txt")}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, A) && Ready(Widget, B));
        QTRY_VERIFY(Tabs.tabButton(0));
        // The document tab menu replaces the dock's own menu: the old items plus split · move · detach.
        const auto Rows = MenuRows(Tabs.tabButton(0));
        QVERIFY2(Has(Rows, QString::fromUtf8("오른쪽으로 분할"), true), "split right");
        QVERIFY(Has(Rows, QString::fromUtf8("아래로 분할"), true)); QVERIFY(Has(Rows, QString::fromUtf8("새 창으로 떼어 내기"), true));
        QVERIFY(Has(Rows, QString::fromUtf8("다른 묶음으로 옮기기"), false)); QVERIFY(Has(Rows, QString::fromUtf8("다른 탭 닫기"), true));
        QVERIFY(Has(Rows, QString::fromUtf8("경로 복사"), true)); QVERIFY(Has(Rows, QString::fromUtf8("다시 읽기"), true));
        QCOMPARE(Active(Widget), A);
        // Running "오른쪽으로 분할" from the menu splits like a drop at the right of the group.
        MenuRows(Tabs.tabButton(0), QString::fromUtf8("오른쪽으로 분할"));
        QTRY_COMPARE(Tabs.manager()->dockContainer()->centralAreas().size(), 2);
        QVERIFY(Tabs.dock(0)->dockArea() != Tabs.dock(1)->dockArea());
        // Now each group holds one document: splitting is off, moving to the other group is on.
        const auto After = MenuRows(Tabs.tabButton(0));
        QVERIFY(Has(After, QString::fromUtf8("오른쪽으로 분할"), false)); QVERIFY(Has(After, QString::fromUtf8("다른 묶음으로 옮기기"), true));
    }
    void outlineToolWindowFollowsDocument()
    {
        Profile Settings; QVERIFY(Put(Settings.Path("guide.md"), "# 사용 설명서\n\n## 설치\n\n## 도킹 배치\n")); QVERIFY(Put(Settings.Path("notes.txt"), "plain\r\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget);
        const auto Guide = Widget.Handle({{"action", "open"}, {"path", Settings.Path("guide.md")}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Guide));
        auto* Host = Widget.findChild<DocumentToolHost*>("documentTool.outline"); QVERIFY(Host);
        auto* View = Widget.findChild<MarkdownDocumentView*>(); QVERIFY(View);
        // The view's outline column moved into the 개요 tool window and follows the focused document.
        QTRY_VERIFY(Host->CurrentPanel() && Host->CurrentPanel()->findChild<QLineEdit*>("markdownOutlineFilter"));
        // The view's own 개요 button (its toolbar sits in the pane's toolbar row); the window has a command of the same name.
        QAction* Toggle = nullptr;
        for (auto* Action : Widget.findChildren<QAction*>("markdown.toggleToc")) if (Action->isCheckable() && qobject_cast<QToolBar*>(Action->parent())) Toggle = Action;
        QVERIFY(Toggle);
        auto* Outline = Tabs.tool("outline");
        if (Toggle->isChecked()) { QTRY_VERIFY(!Outline->isClosed()); Toggle->trigger(); }
        QTRY_VERIFY(Outline->isClosed());
        // The view's 개요 button opens and closes the tool window …
        Toggle->trigger(); QTRY_VERIFY(!Outline->isClosed()); QVERIFY(Toggle->isChecked());
        // … and closing the tool window turns the button off.
        Outline->toggleView(false); QTRY_VERIFY(!Toggle->isChecked());
        Outline->toggleView(true); QTRY_VERIFY(Toggle->isChecked());
        // A document without an outline hides the dock and keeps the Markdown preference.
        const auto Notes = Widget.Handle({{"action", "open"}, {"path", Settings.Path("notes.txt")}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Notes)); QTRY_COMPARE(Active(Widget), Notes);
        QTRY_VERIFY(!Host->CurrentPanel()); QVERIFY(Outline->isClosed()); QVERIFY(Toggle->isChecked());
        Widget.Handle({{"action", "activate"}, {"documentId", Guide}}); QTRY_VERIFY(Host->CurrentPanel()); QVERIFY(!Outline->isClosed());
        // Closing the Markdown document removes its panel from the host.
        QPointer<QWidget> Panel = Host->CurrentPanel();
        Widget.SetClosePrompt([](const QString&) { return int(QMessageBox::Discard); });
        Tabs.requestClose(0); QTRY_COMPARE(Tabs.count(), 1);
        QTRY_VERIFY(!Panel); QVERIFY(!Host->CurrentPanel());
    }
    void outlineResizesWithToolWindow_data()
    {
        QTest::addColumn<QString>("Kind");
        QTest::newRow("rst") << QStringLiteral("rst");
        QTest::newRow("markdown") << QStringLiteral("md");
    }
    void outlineResizesWithToolWindow()
    {
        QFETCH(QString, Kind);
        Profile Settings;
        const auto Path = Settings.Path("guide." + Kind);
        QVERIFY(Put(Path, Kind == "rst" ? "Guide\n=====\n\nBody\n" : "# Guide\n\nBody\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery"));
        Widget.show(); QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget);
        const auto Id = Widget.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Id));
        auto* Host = Widget.findChild<DocumentToolHost*>("documentTool.outline"); QVERIFY(Host);
        QTRY_VERIFY(Host->CurrentPanel());
        auto* Outline = Tabs.tool("outline"); QVERIFY(Outline);
        Outline->toggleView(true);
        Outline->setFloating(); QTRY_VERIFY(Outline->isFloating());
        auto* Floating = Outline->floatingWindow(); QVERIFY(Floating && QTest::qWaitForWindowExposed(Floating));
        auto* Panel = Host->CurrentPanel();
        for (const int Width : {650, 360}) {
            Floating->resize(Width, 450);
            QTRY_COMPARE(Floating->width(), Width);
            QVERIFY(Host->width() > Width - 30);
            QTRY_COMPARE(Panel->size(), Host->size());
            if (Kind == "rst") {
                auto* Pages = Panel->findChild<QTabWidget*>("rstOutlineTabs"); QVERIFY(Pages);
                for (const auto* Name : {"rstOutlineDocument", "rstOutlineProject"}) {
                    auto* Tree = Panel->findChild<QWidget*>(Name); QVERIFY(Tree);
                    Pages->setCurrentWidget(Tree->parentWidget());
                    auto* Filter = Panel->findChild<QLineEdit*>(QString::fromLatin1(Name) + "Filter"); QVERIFY(Filter);
                    QTRY_VERIFY(Filter->isVisible() && Tree->isVisible());
                    QVERIFY(Filter->width() >= Panel->width() - 8);
                    QCOMPARE(Tree->width(), Filter->width());
                }
            }
        }
    }
    void toolsFollowNewDocumentKind()
    {
        Profile Settings;
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget);
        auto* Output = Tabs.tool("output"); QVERIFY(Output);
        auto* Problems = Tabs.tool("problems"); QVERIFY(Problems);
        auto* Menu = Widget.findChild<QMenu*>("documentToolMenu"); QVERIFY(Menu);

        const auto Rst = Widget.Handle({{"action", "new"}, {"kind", "rst"}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Rst)); QTRY_VERIFY(!Output->isClosed());
        QVERIFY(Tabs.tool("bookTree")->isClosed()); QVERIFY(Output->isAutoHidden());
        Problems->toggleView(true); QVERIFY(!Problems->isClosed());
        Output->toggleView(false);

        const auto Markdown = Widget.Handle({{"action", "new"}, {"kind", "markdown"}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Markdown));
        QVERIFY(Problems->isClosed()); QVERIFY(Output->isClosed()); QVERIFY(Tabs.tool("bookTree")->isClosed());
        emit Menu->aboutToShow();
        QVERIFY(Menu->findChild<QAction*>("view.tool.outline"));
        QVERIFY(!Menu->findChild<QAction*>("view.tool.output"));

        const auto Text = Widget.Handle({{"action", "new"}, {"kind", "text"}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Text));
        for (const auto* Kind : {"outline", "bookTree", "problems", "output"}) QVERIFY(Tabs.tool(Kind)->isClosed());
        QVERIFY(!Tabs.tool("explorer")->isClosed());
        emit Menu->aboutToShow();
        QVERIFY(!Menu->findChild<QAction*>("view.tool.outline"));
        QVERIFY(Menu->findChild<QAction*>("view.tool.search"));

        Widget.Handle({{"action", "activate"}, {"documentId", Rst}});
        QTRY_VERIFY(!Problems->isClosed()); QVERIFY(Output->isClosed());
        auto* Pane = qobject_cast<DocumentViewPane*>(Tabs.currentWidget()); QVERIFY(Pane);
        Pane->RunViewCommand("rst.showLog");
        QTRY_VERIFY(!Output->isClosed());
        QCOMPARE(Tabs.manager()->expandedAutoHideDockWidget(), Output);
        Widget.Handle({{"action", "activate"}, {"documentId", Text}});
        QTRY_VERIFY(Output->isClosed());
        QVERIFY(!Tabs.manager()->expandedAutoHideDockWidget());
    }
    void epubAutoHideKeepsToolTitles()
    {
        Profile Settings;
        epub::NewBook Book;
        Book.title_ = "Docking";
        Book.language_ = "ko";
        Book.chapterTitle_ = "본문";
        const auto Epub = epub::CreateBook(Book);
        QVERIFY2(Epub, qPrintable(Epub.error_ + " " + Epub.location_));
        const auto Path = Settings.Path("book.epub");
        QVERIFY(Put(Path, Epub.bytes_));

        DocumentWorkspaceWidget Widget(Settings.Path("recovery"));
        Widget.ConfigureEpub(MakeProductEpubRuntime(QCoreApplication::applicationDirPath(), {}));
        Widget.resize(1200, 800);
        Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget);
        auto* Manager = Tabs.manager();
        QVERIFY(Manager);
        // A restored output dock starts closed before an EPUB enters Edit mode.
        QVERIFY(Manager->restoreState(Manager->saveState()));
        const auto Id = Widget.OpenForEpubEdit(Path)["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Id));

        auto* Explorer = Tabs.tool("explorer");
        auto* Tree = Tabs.tool("bookTree");
        auto* Output = Tabs.tool("output");
        QVERIFY(Explorer && Tree && Output);
        QTRY_VERIFY(!Tree->isClosed() && !Output->isClosed());
        auto* Area = Explorer->dockArea();
        QVERIFY(Area);
        Manager->addDockWidgetTab(Tree, Area);
        Tree->bringToFront();
        QCOMPARE(Area->currentDockWidget(), Tree);
        QVERIFY(Manager->setAutoHidden(Tree, true, fm::dock::SideBarLocation::Left));
        QCOMPARE(Area->currentDockWidget(), Explorer);
        auto* ExplorerTitle = Area->findChild<QWidget*>("fmDockAreaTitleBar");
        QVERIFY(ExplorerTitle);
        auto ExplorerTabs = ExplorerTitle->findChildren<QWidget*>();
        const auto ExplorerTab = std::ranges::find(ExplorerTabs, Explorer->title(), &QWidget::accessibleName);
        QVERIFY(ExplorerTab != ExplorerTabs.end());
        QTRY_VERIFY((*ExplorerTab)->isVisible() && !(*ExplorerTab)->rect().isEmpty());

        Manager->expandAutoHide(Tree);
        QTRY_VERIFY(Tree->isVisible());
        auto* TreeTitle = Tree->parentWidget()->findChild<QWidget*>("fmDockFlyoutTitle", Qt::FindDirectChildrenOnly);
        QVERIFY(TreeTitle && TreeTitle->isVisible());
        auto* Resources = Tree->findChild<QWidget*>("epubResourcePane");
        QVERIFY(Resources && Resources->isVisible());
        for (auto* Label : Resources->findChildren<QLabel*>())
            QVERIFY(!Label->isVisible() || Label->text() != Tree->title());
        for (const auto* Name : {"epubResourceAdd", "epubResourceCollapse", "epubResourceFilter"}) {
            auto* Control = Resources->findChild<QWidget*>(Name);
            QVERIFY2(Control && Control->isVisible(), Name);
        }
        Manager->expandAutoHide(nullptr);

        auto* SideBar = Manager->findChild<QWidget*>("fmDockSideBarBottom");
        QVERIFY(SideBar);
        auto* OutputTab = SideBar->findChild<QAbstractButton*>();
        QVERIFY(OutputTab);
        QTRY_VERIFY(OutputTab->isVisible());
        QCOMPARE(OutputTab->accessibleName(), Output->title());
        const int Padding = OutputTab->style()->pixelMetric(QStyle::PM_TabBarTabHSpace, nullptr, OutputTab);
        QTRY_VERIFY(OutputTab->width() >= OutputTab->fontMetrics().horizontalAdvance(Output->title()) + Padding);
        QTest::mouseClick(OutputTab, Qt::LeftButton);
        QTRY_COMPARE(Manager->expandedAutoHideDockWidget(), Output);
        QTRY_VERIFY(Output->isVisible());
        auto* Flyout = Output->parentWidget();
        auto* FlyoutTitle = Flyout->findChild<QWidget*>("fmDockFlyoutTitle", Qt::FindDirectChildrenOnly);
        QVERIFY(FlyoutTitle && FlyoutTitle->isVisible());
        QVERIFY(FlyoutTitle->geometry().bottom() < Output->geometry().top());
        QVERIFY(Flyout->mapTo(&Widget, Flyout->rect().bottomLeft()).y() < OutputTab->mapTo(&Widget, QPoint()).y());
        QVERIFY((*ExplorerTab)->isVisible());
        QVERIFY(!ExplorerTitle->testAttribute(Qt::WA_NativeWindow));
        QVERIFY(!SideBar->testAttribute(Qt::WA_NativeWindow));

        QTest::mouseClick(OutputTab, Qt::LeftButton);
        QTRY_VERIFY(!Flyout->isVisible());
        QVERIFY(!Manager->expandedAutoHideDockWidget());
        QTRY_VERIFY_WITH_TIMEOUT(Widget.RequestClose(), 15000);
    }
    void epubToolsFollowReadAndEdit()
    {
        Profile Settings;
        epub::NewBook Book; Book.title_ = "Docking"; Book.language_ = "en"; Book.chapterTitle_ = "Chapter";
        const auto Epub = epub::CreateBook(Book); QVERIFY2(Epub, qPrintable(Epub.error_ + " " + Epub.location_));
        const auto Path = Settings.Path("book.epub"); QVERIFY(Put(Path, Epub.bytes_));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery"));
        // The source editor does not require a web renderer to exercise its Read and Edit modes.
        Widget.ConfigureEpub(MakeProductEpubRuntime(QCoreApplication::applicationDirPath(), {}));
        Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget);
        const auto Id = Widget.OpenForEpubEdit(Path)["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Id));
        auto* Tree = Tabs.tool("bookTree"); QVERIFY(Tree);
        auto* Output = Tabs.tool("output"); QVERIFY(Output);
        QTRY_VERIFY(!Output->isClosed()); QTRY_VERIFY(!Tree->isClosed());
        QVERIFY(Tabs.tool("outline")->isClosed());
        auto* Read = Widget.findChild<QAction*>("epubRead"); QVERIFY(Read);
        auto* Edit = Widget.findChild<QAction*>("epubEdit"); QVERIFY(Edit);
        Read->trigger();
        QTRY_VERIFY(Tree->isClosed() && Output->isClosed() && Tabs.tool("problems")->isClosed());
        Edit->setChecked(true);
        QTRY_VERIFY(!Tree->isClosed() && !Output->isClosed());
        const auto Text = Widget.Handle({{"action", "new"}, {"kind", "text"}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Text)); QVERIFY(Tree->isClosed()); QVERIFY(Output->isClosed());
        Widget.Handle({{"action", "activate"}, {"documentId", Id}});
        QTRY_VERIFY(!Tree->isClosed() && !Output->isClosed());
        QTRY_VERIFY_WITH_TIMEOUT(Widget.RequestClose(), 15000);
    }
    void previewBesideRoundTrip()
    {
        Profile Settings; QVERIFY(Put(Settings.Path("guide.md"), "# 제목\n\n본문\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget);
        const auto Guide = Widget.Handle({{"action", "open"}, {"path", Settings.Path("guide.md")}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Guide));
        auto* Beside = Widget.findChild<QAction*>("view.previewBeside"); QVERIFY(Beside); QTRY_VERIFY(Beside->isEnabled());
        auto* Preview = Widget.findChild<MarkdownProcessView*>(); QVERIFY(Preview);
        auto* Pane = qobject_cast<DocumentViewPane*>(Tabs.widget(0)); QVERIFY(Pane && Pane->isAncestorOf(Preview));
        Beside->trigger();
        auto* Dock = Tabs.manager()->findDockWidget(QStringLiteral("preview:") + Guide); QVERIFY(Dock);
        // The preview column now lives in its own document tab beside the source group; the source keeps the focus.
        QVERIFY(Dock->isAncestorOf(Preview)); QVERIFY(!Pane->isAncestorOf(Preview));
        QVERIFY(Dock->isInCentralArea()); QVERIFY(Dock->dockArea() != Tabs.dock(0)->dockArea());
        QTRY_COMPARE(Dock->title(), QString::fromUtf8("guide.md 미리보기"));
        QCOMPARE(Active(Widget), Guide); QCOMPARE(Tabs.count(), 1);
        auto* View = Widget.findChild<MarkdownDocumentView*>(); QVERIFY(View);
        QVERIFY(!View->CanRun("markdown.preview")); QVERIFY(!View->CanRun("markdown.source"));
        // Focusing the preview keeps its source the active document.
        Dock->bringToFront(); QApplication::processEvents(); QCOMPARE(Active(Widget), Guide);
        // Closing the preview tab returns the column to the view.
        Dock->requestClose(); QTRY_VERIFY(Pane->isAncestorOf(Preview));
        QTRY_VERIFY(!Tabs.manager()->findDockWidget(QStringLiteral("preview:") + Guide) || Tabs.manager()->findDockWidget(QStringLiteral("preview:") + Guide)->isClosed());
        QVERIFY(View->CanRun("markdown.preview"));
        // Open it again and close the document: both tabs go.
        Beside->trigger(); QVERIFY(Tabs.manager()->findDockWidget(QStringLiteral("preview:") + Guide));
        Widget.SetClosePrompt([](const QString&) { return int(QMessageBox::Discard); });
        Tabs.requestClose(0); QTRY_COMPARE(Tabs.count(), 0);
        QTRY_VERIFY(!Tabs.manager()->findDockWidget(QStringLiteral("preview:") + Guide));
    }
    void nativePreviewSurvivesMoves()
    {
        // The preview is another process's window under a native host widget (SetParent). Moving its dock — another
        // group, a floating window, back, and ‘옆에 미리보기’ — reparents ancestors only: the helper window must stay
        // a child of the same host (a recreated host would destroy it; EPUB and HWP views close on WinIdChange).
        if (!QFile::exists(QCoreApplication::applicationDirPath() + "/hc-markdown-render.exe")) QSKIP("Markdown preview helper not deployed");
        Profile Settings; QVERIFY(Put(Settings.Path("guide.md"), "# 제목\n\n본문\n")); QVERIFY(Put(Settings.Path("b.txt"), "beta\r\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget);
        const auto Guide = Widget.Handle({{"action", "open"}, {"path", Settings.Path("guide.md")}})["documentId"].toString(); QTRY_VERIFY(Ready(Widget, Guide));
        auto* Preview = Widget.findChild<MarkdownProcessView*>(); QVERIFY(Preview);
        // Show source and preview side by side so the helper starts and attaches whatever the saved mode was.
        auto* View = Widget.findChild<MarkdownDocumentView*>(); QVERIFY(View); View->Run("markdown.split");
        const auto Host = reinterpret_cast<HWND>(Preview->winId());
        HWND Child = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((Child = GetWindow(Host, GW_CHILD)) != nullptr, 30000);
        DWORD Pid = 0; GetWindowThreadProcessId(Child, &Pid); QVERIFY(Pid != GetCurrentProcessId());
        const auto Attached = [&](QWidget* Root) { return IsWindow(Child) && GetParent(Child) == Host && reinterpret_cast<HWND>(Preview->winId()) == Host
            && GetAncestor(Child, GA_ROOT) == reinterpret_cast<HWND>(Root->winId()); };
        QVERIFY(Attached(&Widget));
        const auto B = Widget.Handle({{"action", "open"}, {"path", Settings.Path("b.txt")}})["documentId"].toString(); QTRY_VERIFY(Ready(Widget, B));
        // Another group.
        QVERIFY(Tabs.manager()->moveDockWidget(Tabs.dock(0), DropArea::Right, Tabs.dock(1)->dockArea())); QApplication::processEvents();
        QTRY_VERIFY(Attached(&Widget));
        // A floating window and back.
        Tabs.dock(0)->setFloating(); QTRY_VERIFY(Tabs.dock(0)->isFloating());
        QTRY_VERIFY(Attached(Tabs.dock(0)->window()));
        QVERIFY(Tabs.manager()->moveDockWidget(Tabs.dock(0), DropArea::Center, Tabs.dock(1)->dockArea()));
        QTRY_VERIFY(!Tabs.dock(0)->isFloating()); QTRY_VERIFY(Attached(&Widget));
        // The preview column in its own tab beside the source, and back.
        Widget.Handle({{"action", "activate"}, {"documentId", Guide}}); QTRY_COMPARE(Active(Widget), Guide);
        auto* Beside = Widget.findChild<QAction*>("view.previewBeside"); QTRY_VERIFY(Beside->isEnabled()); Beside->trigger();
        auto* Dock = Tabs.manager()->findDockWidget(QStringLiteral("preview:") + Guide); QVERIFY(Dock);
        QTRY_VERIFY(Attached(&Widget)); QVERIFY(Dock->isAncestorOf(Preview));
        Dock->requestClose(); QTRY_VERIFY(Tabs.dock(0)->isAncestorOf(Preview)); QTRY_VERIFY(Attached(&Widget));
        Widget.SetClosePrompt([](const QString&) { return int(QMessageBox::Discard); });
    }
    void layoutPersistsAndPerspectives()
    {
        Profile Settings; QVERIFY(Put(Settings.Path("a.rst"), "Title\r\n=====\r\n"));
        QJsonObject Stored;
        {
            DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
            QVERIFY(QTest::qWaitForWindowExposed(&Widget));
            test::DocumentTabs Tabs(&Widget);
            const auto A = Widget.Handle({{"action", "open"}, {"path", Settings.Path("a.rst")}})["documentId"].toString(); QTRY_VERIFY(Ready(Widget, A));
            // The user moves 문제 to the left edge and opens it.
            auto* Problems = Tabs.tool("problems"); Problems->toggleView(true);
            QVERIFY(Tabs.manager()->moveDockWidget(Problems, DropArea::Left)); QTRY_VERIFY(!Problems->isClosed());
            // Every way of closing the window passes RequestClose, which stores the layout (HotExit may finish later).
            QSignalSpy Saved(&Widget, &DocumentWorkspaceWidget::ChromeSettingsChanged);
            Widget.RequestClose(); QTRY_VERIFY(!Saved.isEmpty());
            Stored = Saved.last().first().toJsonObject();
        }
        QVERIFY(!Stored["dockLayout"].toString().isEmpty());
        // A new window restores the tool windows' places (documents are not part of the layout).
        Stored["dockPerspectives"] = QJsonObject{{"검토용", Stored["dockLayout"]}};
        Stored["dockLocked"] = true;
        DocumentWorkspaceWidget Next(Settings.Path("recovery2")); Next.resize(1200, 800);
        QVERIFY(Next.ApplyChromeSettings(Stored)); Next.show(); QVERIFY(QTest::qWaitForWindowExposed(&Next));
        test::DocumentTabs Tabs(&Next);
        auto* Problems = Tabs.tool("problems"); QVERIFY(Problems); QVERIFY(Problems->isClosed());
        const auto A = Next.Handle({{"action", "open"}, {"path", Settings.Path("a.rst")}})["documentId"].toString(); QTRY_VERIFY(Ready(Next, A));
        Problems->toggleView(true); QTRY_VERIFY(!Problems->isClosed());
        QVERIFY(Problems->dockArea()); QVERIFY(!Problems->dockArea()->isCentral());
        auto* DocumentArea = Tabs.dock(0)->dockArea(); QVERIFY(DocumentArea);
        QVERIFY(Problems->dockArea()->mapTo(&Next, QPoint()).x() < DocumentArea->mapTo(&Next, QPoint()).x());
        QVERIFY(Tabs.manager()->perspectiveNames().contains(QString::fromUtf8("검토용")));
        QVERIFY(Tabs.manager()->lockedFeatures() != fm::dock::DockWidget::NoFeatures);
        // The layout button names the layout in use.
        auto* Button = Next.findChild<QToolButton*>("documentLayoutButton"); QVERIFY(Button); QVERIFY(Button->text().startsWith(QString::fromUtf8("창 배치: ")));
    }
    void searchToolWindowPlacement()
    {
        // 파일에서 찾기 = 도구 창 "tool:search". 위치(분리 창 · 콘텐츠 탭 · 하단 패널)는 그 자리로 옮기고,
        // 닫았다 다시 열면 마지막 자리에서 열린다.
        Profile Settings; QVERIFY(Put(Settings.Path("a.txt"), "hello world\r\n"));
        {
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget);
        const auto A = Widget.Handle({{"action", "open"}, {"path", Settings.Path("a.txt")}})["documentId"].toString(); QTRY_VERIFY(Ready(Widget, A));
        auto* Find = Widget.findChild<QAction*>("document.findInFiles"); QVERIFY(Find); Find->trigger();
        auto* Panel = Widget.findChild<search::Panel*>(); QVERIFY(Panel); QTRY_VERIFY(Panel->isVisible());
        auto* Dock = Tabs.tool("search"); QVERIFY(Dock); QVERIFY(Dock->isAncestorOf(Panel)); QVERIFY(!Dock->isClosed());
        emit Panel->PlacementRequested("floating"); QTRY_VERIFY(Dock->isFloating()); QVERIFY(Panel->isVisible());
        emit Panel->PlacementRequested("tab"); QTRY_VERIFY(!Dock->isFloating()); QVERIFY(Dock->isInCentralArea()); QVERIFY(Dock->isCurrentTab());
        QCOMPARE(Dock->dockArea(), Tabs.dock(0)->dockArea());
        // The document stays the active one while the search tab is in front of it.
        QCOMPARE(Active(Widget), A);
        emit Panel->PlacementRequested("bottom"); QTRY_VERIFY(!Dock->isInCentralArea()); QVERIFY(!Dock->isFloating()); QVERIFY(Panel->isVisible());
        // Closing hides it; Ctrl+Shift+F reopens it where it was.
        emit Panel->CloseRequested(); QTRY_VERIFY(Dock->isClosed());
        Find->trigger(); QTRY_VERIFY(!Dock->isClosed()); QVERIFY(!Dock->isInCentralArea()); QTRY_VERIFY(Panel->isVisible());
        // 보기 › 도구 창 shows it checked.
        auto* Menu = Widget.findChild<QMenu*>("documentToolMenu"); QVERIFY(Menu); emit Menu->aboutToShow();
        auto* Item = Menu->findChild<QAction*>("view.tool.search"); QVERIFY(Item); QVERIFY(Item->isChecked());
        Item->trigger(); QTRY_VERIFY(Dock->isClosed());
        }
        // The panel's workers stop with the window.
        QTRY_VERIFY_WITH_TIMEOUT(search::Panel::AllStopped(), 10000);
    }
    void hostedHasNoFloating()
    {
        Profile Settings; QVERIFY(Put(Settings.Path("a.txt"), "alpha\r\n"));
        DocumentWorkspaceWidget Viewer(Settings.Path("recovery"), true); Viewer.resize(900, 600); Viewer.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Viewer));
        test::DocumentTabs Tabs(&Viewer);
        QVERIFY(Tabs.manager()->testConfigFlag(fm::dock::DockManager::NoTopLevelWindows));
        // Narrow host: tool windows start in the side bars; only 개요 and 파일에서 찾기 show a tab.
        QVERIFY(Tabs.tool("outline")->isAutoHidden() && !Tabs.tool("outline")->isClosed());
        QVERIFY(Tabs.tool("search")->isAutoHidden() && !Tabs.tool("search")->isClosed());
        QVERIFY(Tabs.tool("problems")->isClosed());
        const auto A = Viewer.Handle({{"action", "open"}, {"path", Settings.Path("a.txt")}})["documentId"].toString(); QTRY_VERIFY(Ready(Viewer, A));
        Tabs.dock(0)->setFloating(); QApplication::processEvents(); QVERIFY(!Tabs.dock(0)->isFloating());
        QVERIFY(!Viewer.findChild<QToolButton*>("documentLayoutButton"));
    }
    // 탐색기 · 워크스페이스(설계 5.1 · 6): 탐색기는 기본 기능이라 HyperEditor 의 왼쪽 위에 처음부터 열려 있다.
    void explorerDefaultPlacement()
    {
        Profile Settings; QVERIFY(Put(Settings.Path("a.md"), "# alpha\r\n"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        test::DocumentTabs Tabs(&Widget);
        auto* Explorer = Tabs.tool("explorer"); QVERIFY(Explorer); QVERIFY(!Explorer->isClosed()); QVERIFY(!Explorer->isAutoHidden());
        QVERIFY(Widget.Explorer()); QVERIFY(Explorer->isAncestorOf(Widget.Explorer()));
        auto* Placeholder = Tabs.manager()->dockContainer()->centralPlaceholder(); QVERIFY(Placeholder);
        QVERIFY(Explorer->dockArea()->mapTo(&Widget, QPoint()).x() < Placeholder->mapTo(&Widget, QPoint()).x());
        // 문서 모드: 포커스 문서의 폴더를 따른다.
        const auto A = Widget.Handle({{"action", "open"}, {"path", Settings.Path("a.md")}})["documentId"].toString(); QTRY_VERIFY(Ready(Widget, A));
        // 개요는 탐색기 아래 칸에 열린다.
        auto* Outline = Tabs.tool("outline"); Outline->toggleView(true); QTRY_VERIFY(!Outline->isClosed());
        QTRY_VERIFY(Outline->dockArea()->mapTo(&Widget, QPoint()).y() > Explorer->dockArea()->mapTo(&Widget, QPoint()).y());
        QTRY_COMPARE(Widget.Explorer()->CurrentMode(), ExplorerPanel::Mode::Document);
        QCOMPARE(QDir::cleanPath(Widget.Explorer()->DocumentFolder()).toLower(), QDir::cleanPath(Settings.root_.path()).toLower());
        // 보기 › 도구 창 맨 위 · 탐색기로 이동(Ctrl+Shift+X, Ctrl+Shift+E 는 EPUB 읽기 설정).
        auto* Menu = Widget.findChild<QMenu*>("documentToolMenu"); QVERIFY(Menu); emit Menu->aboutToShow();
        auto* Item = Menu->findChild<QAction*>("view.tool.explorer"); QVERIFY(Item); QVERIFY(Item->isChecked());
        QCOMPARE(Menu->actions().first(), Item);
        Item->trigger(); QTRY_VERIFY(Explorer->isClosed());
        auto* Go = Widget.findChild<QAction*>("view.explorer"); QVERIFY(Go); QCOMPARE(Go->shortcut(), QKeySequence("Ctrl+Shift+X"));
        Go->trigger(); QTRY_VERIFY(!Explorer->isClosed());
    }
    void openDialogsFollowActiveTab_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::newRow("editor-workspace") << false;
        QTest::newRow("viewer-original") << true;
    }
    void openDialogsFollowActiveTab()
    {
        QFETCH(bool, Hosted);
        const bool NativeDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        const auto Restore = qScopeGuard([NativeDisabled] { QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, NativeDisabled); });
        Profile Settings;
        const auto Root = Settings.Path("docs"), First = Root + "/first", Second = Root + "/second";
        QVERIFY(QDir().mkpath(First) && QDir().mkpath(Second));
        QVERIFY(Put(First + "/a.txt", "alpha") && Put(Second + "/b.txt", "beta"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery"), Hosted);
        Widget.resize(1000, 700); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        QString A;
        if (Hosted) {
            // F3의 작업 사본과 원본을 서로 다른 폴더에 둔다.
            QVERIFY(Put(Settings.Path("copy.txt"), "alpha"));
            const auto State = Widget.Snapshot();
            int Sequence = 0;
            const auto Send = [&](const QString& Type, const QJsonObject& Payload) {
                return Widget.HandleMessage({{"protocolVersion", State["protocolVersion"]}, {"requestId", QString::number(++Sequence)},
                    {"workspaceId", State["workspaceId"]}, {"messageType", Type}, {"payload", Payload},
                    {"payloadLength", QJsonDocument(Payload).toJson(QJsonDocument::Compact).size()}});
            };
            QCOMPARE(Send("Hello", {})["messageType"].toString(), QString("Ready"));
            const QJsonObject Input{{"path", Settings.Path("copy.txt")}, {"displayName", "a.txt"}, {"sourceToken", QString(32, 'a')}, {"hostSlot", true},
                {"broker", true}, {"readingSource", QJsonObject{{"path", First + "/a.txt"}}}};
            const auto Reply = Send("OpenDocuments", {{"documents", QJsonArray{Input}}});
            QCOMPARE(Reply["messageType"].toString(), QString("OpenDocumentsResult"));
            A = Reply["payload"].toObject()["documents"].toArray().first().toObject()["documentId"].toString();
        } else {
            QVERIFY(Widget.OpenWorkspace(Root));
            A = Widget.Handle({{"action", "open"}, {"path", First + "/a.txt"}})["documentId"].toString();
        }
        QVERIFY(!A.isEmpty());
        QTRY_VERIFY(Ready(Widget, A));
        const auto B = Widget.Handle({{"action", "open"}, {"path", Second + "/b.txt"}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, B));
        auto* Menu = Widget.findChild<QMenu*>("documentFileMenu"); QVERIFY(Menu);
        for (const auto& Id : {B, A}) {
            Widget.Handle({{"action", "activate"}, {"documentId", Id}});
            QTRY_COMPARE(Active(Widget), Id);
            for (const auto& Name : {QString("openDocument"), QString("workspace.openFolder")}) {
                auto* Action = Widget.findChild<QAction*>(Name);
                QVERIFY(Action && Menu->actions().contains(Action));
                Action->trigger();
                QPointer<QFileDialog> Dialog = Widget.findChild<QFileDialog*>();
                QVERIFY(Dialog && Dialog->isVisible());
                QCOMPARE(Dialog->directory(), QDir(Id == A ? First : Second));
                if (Hosted && Id == A && Dialog->fileMode() == QFileDialog::Directory) {
                    emit Dialog->fileSelected(Second);
                    const auto Request = Widget.Snapshot()["editRequest"].toObject();
                    QVERIFY(Request["folder"].toBool());
                    QCOMPARE(QDir(Request["path"].toString()), QDir(Second));
                    QVERIFY(Widget.WorkspaceRoot().isEmpty());
                }
                Dialog->reject();
                QTRY_VERIFY(!Dialog);
            }
        }
    }
    void hostedExplorerAndQuickView()
    {
        Profile Settings;
        // F3 보기: 보기 전용 탐색기가 왼쪽 사이드바에 있다.
        {
            DocumentWorkspaceWidget Viewer(Settings.Path("recovery"), true); Viewer.resize(900, 600); Viewer.show();
            QVERIFY(QTest::qWaitForWindowExposed(&Viewer));
            test::DocumentTabs Tabs(&Viewer);
            auto* Explorer = Tabs.tool("explorer"); QVERIFY(Explorer); QVERIFY(Explorer->isAutoHidden()); QVERIFY(!Explorer->isClosed());
            QVERIFY(!Viewer.findChild<QWidget*>("explorerNewFile") || !Viewer.findChild<QWidget*>("explorerNewFile")->isVisibleTo(Viewer.Explorer()));
            QVERIFY(!Viewer.OpenWorkspace(Settings.root_.path()));
        }
        // Ctrl+Q 빠른 보기에는 탐색기가 없다.
        DocumentWorkspaceWidget Quick(Settings.Path("recovery2"), true); Quick.resize(900, 600); Quick.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Quick));
        Quick.setProperty("hc.quickPreview", true);
        test::DocumentTabs Tabs(&Quick);
        QTRY_VERIFY(!Tabs.tool("explorer")); QVERIFY(!Quick.Explorer());
        auto* Menu = Quick.findChild<QMenu*>("documentToolMenu"); QVERIFY(Menu); emit Menu->aboutToShow();
        QVERIFY(!Menu->findChild<QAction*>("view.tool.explorer"));
    }
    // 빠른 보기: 도구 줄은 전체 너비를 쓰고, 개요와 찾기는 왼쪽 띠에 접혀 있다. 개요를 켜면 넓을 때만 문서 옆에 붙는다.
    void quickPreviewToolPlacement()
    {
        using fm::dock::SideBarLocation;
        Profile Settings;
        // 미리보기를 그리는 도우미 없이도 열리도록 소스로 연다.
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Settings.root_.path()), R"({"schemaVersion":2,"documentViews":{"markdown":{"viewerMode":"source"}}})"));
        QVERIFY(Put(Settings.Path("a.txt"), "alpha\r\n"));
        QVERIFY(Put(Settings.Path("guide.md"), "# Title\n\n## Part\n\ntext\n"));
        QVERIFY(QImage(40, 30, QImage::Format_RGB32).save(Settings.Path("a.png")));
        {
            QPdfWriter Writer(Settings.Path("paper.pdf"));
            QPainter Painter(&Writer);
            Painter.drawText(200, 400, "synthetic");
            Writer.newPage();
        }
        DocumentWorkspaceWidget Quick(Settings.Path("recovery"), true);
        Quick.setProperty("hc.quickPreview", true);
        Quick.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Quick));
        Quick.resize(1300, 700);
        test::DocumentTabs Tabs(&Quick);
        const auto Open = [&](const QString& Name) {
            const auto Id = Quick.Handle({{"action", "openHost"}, {"path", Settings.Path(Name)}})["documentId"].toString();
            return QTest::qWaitFor([&] { return Ready(Quick, Id) && Active(Quick) == Id; }, 20000);
        };
        const auto Pane = [&] { return Tabs.currentWidget() ? Tabs.currentWidget()->findChild<DocumentViewPane*>() ? Tabs.currentWidget()->findChild<DocumentViewPane*>()
            : qobject_cast<DocumentViewPane*>(Tabs.currentWidget()) : nullptr; };
        const auto OnLeft = [&](const char* Kind) { auto* Dock = Tabs.tool(QString::fromLatin1(Kind)); return Dock && !Dock->isClosed() && Dock->autoHideSide() == SideBarLocation::Left; };
        const auto FullWidth = [&] {
            auto* Bar = Pane() ? Pane()->PrimaryToolbar() : nullptr;
            const auto* Row = Bar ? Bar->parentWidget() : nullptr;
            return Bar && Bar->isVisible() && Row->parentWidget() == &Quick && Row->x() == 0 && Row->width() == Quick.width() && Bar->width() > Quick.width() - 24;
        };
        const auto Toggle = [&] { return Pane()->Part<QAction>("markdown.toggleToc"); };
        QVERIFY(Open("paper.pdf"));
        QTRY_VERIFY(FullWidth());
        QTRY_VERIFY(Tabs.tool("outline")->isClosed() && Tabs.tool("search")->isClosed());
        // 쪽 목록 옆에 칠하지 않은 띠가 없다.
        auto* Sidebar = Pane()->findChild<QWidget*>("pdfSidebar"); auto* Canvas = Pane()->findChild<QWidget*>("canvasScrollArea");
        QVERIFY(Sidebar && Canvas && Sidebar->isVisible());
        QTRY_VERIFY2(Canvas->x() - Sidebar->geometry().right() <= 6, qPrintable(QString("%1 %2").arg(Sidebar->geometry().right()).arg(Canvas->x())));
        const auto Shot = Quick.grab().toImage();
        const auto At = Canvas->mapTo(&Quick, QPoint(-1, Canvas->height() - 8)) * Quick.devicePixelRatioF();
        QVERIFY2(Shot.pixelColor(At).lightness() > 100, qPrintable(Shot.pixelColor(At).name()));
        QVERIFY(Open("a.txt"));
        QTRY_VERIFY(OnLeft("outline") && OnLeft("search"));
        QTRY_VERIFY(FullWidth());
        QVERIFY(Tabs.tool("problems")->isClosed());

        QVERIFY2(Open("guide.md"), QJsonDocument(Quick.Snapshot()["documents"].toArray()).toJson());
        QTRY_VERIFY(FullWidth());
        QVERIFY(Toggle());
        if (!Toggle()->isChecked()) Toggle()->trigger();
        auto* Outline = Tabs.tool("outline");
        QTRY_VERIFY(!Outline->isAutoHidden() && !Outline->isClosed());
        QTRY_VERIFY2(qAbs(Outline->dockArea()->width() - 260) < 12, qPrintable(QString::number(Outline->dockArea()->width())));
        QVERIFY(Outline->mapTo(&Quick, QPoint()).x() < Pane()->mapTo(&Quick, QPoint()).x());
        QTRY_VERIFY(Tabs.tool("search")->isClosed());
        // 좁아지면 띠로 접고, 넓어지면 다시 붙인다.
        Quick.resize(800, 700);
        QTRY_VERIFY(OnLeft("outline") && OnLeft("search"));
        QTRY_VERIFY(FullWidth());
        Quick.resize(1300, 700);
        QTRY_VERIFY(!Outline->isAutoHidden());
        // 끄거나 창의 닫기를 누르면 띠로 돌아가고 단추도 꺼진다.
        Toggle()->trigger();
        QTRY_VERIFY(OnLeft("outline"));
        Toggle()->trigger();
        QTRY_VERIFY(!Outline->isAutoHidden() && !Outline->isClosed());
        Outline->requestClose();
        QTRY_VERIFY(OnLeft("outline"));
        QVERIFY(!Toggle()->isChecked());
        // 그림에는 도구 창이 없다. 텍스트로 돌아오면 띠도 돌아온다.
        QVERIFY(Open("a.png"));
        QTRY_VERIFY(Outline->isClosed() && Tabs.tool("search")->isClosed());
        QVERIFY(Open("a.txt"));
        QTRY_VERIFY(OnLeft("outline") && OnLeft("search"));
        QTRY_VERIFY(FullWidth());
        QTRY_VERIFY_WITH_TIMEOUT(Quick.RequestClose(), 20000);
    }
    void workspaceStateRoundTrip()
    {
        Profile Settings;
        const auto Root = Settings.Path("docs"); QVERIFY(QDir().mkpath(Root + "/guide"));
        QVERIFY(Put(Root + "/index.rst", "Title\r\n=====\r\n")); QVERIFY(Put(Root + "/guide/a.txt", "alpha\r\n")); QVERIFY(Put(Root + "/guide/b.txt", "beta\r\n"));
        {
            DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
            QVERIFY(QTest::qWaitForWindowExposed(&Widget));
            QVERIFY(Widget.OpenWorkspace(Root));
            QCOMPARE(QDir::cleanPath(Widget.WorkspaceRoot()).toLower(), QDir::cleanPath(Root).toLower());
            QCOMPARE(Widget.Snapshot()["workspaceRoot"].toString(), Widget.WorkspaceRoot());
            QCOMPARE(Widget.Explorer()->CurrentMode(), ExplorerPanel::Mode::Workspace);
            QVERIFY(Widget.windowTitle().contains("docs"));
            QVERIFY(Widget.findChild<QAction*>("workspace.close")->isEnabled());
            // 처음 연 폴더에도 상태 파일을 만든다.
            QVERIFY(QFileInfo::exists(workspace::Store::FolderStatePath(Root)));
            const auto A = Widget.Handle({{"action", "open"}, {"path", Root + "/guide/a.txt"}})["documentId"].toString();
            const auto B = Widget.Handle({{"action", "open"}, {"path", Root + "/guide/b.txt"}})["documentId"].toString();
            QTRY_VERIFY(Ready(Widget, A) && Ready(Widget, B));
            Widget.Handle({{"action", "activate"}, {"documentId", A}}); QTRY_COMPARE(Active(Widget), A);
            // 같은 폴더를 다시 열면 이 창 그대로.
            QVERIFY(Widget.OpenWorkspace(Root + "/"));
            Widget.RequestClose();
        }
        QFile State(workspace::Store::FolderStatePath(Root)); QVERIFY(State.open(QIODevice::ReadOnly));
        const auto Json = QJsonDocument::fromJson(State.readAll()).object();
        QCOMPARE(Json["schema"].toInt(), 1);
        QStringList Stored; for (const auto& Item : Json["documents"].toArray()) Stored.append(Item.toObject()["path"].toString());
        QCOMPARE(Stored, (QStringList{"guide/a.txt", "guide/b.txt"}));
        // 새 창: 빈 창이면 지난 세션 문서와 활성 문서까지 되살린다.
        DocumentWorkspaceWidget Next(Settings.Path("recovery2")); Next.resize(1200, 800); Next.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Next));
        QVERIFY(Next.OpenWorkspace(Root));
        QTRY_COMPARE(Next.Snapshot()["documents"].toArray().size(), 2);
        QTRY_VERIFY(Document(Next, Active(Next))["path"].toString().endsWith("a.txt"));
        // 워크스페이스 닫기: 문서를 닫고 문서 모드(빈 상태)로.
        QVERIFY(Next.CloseWorkspace());
        QVERIFY(Next.WorkspaceRoot().isEmpty()); QCOMPARE(Next.Snapshot()["documents"].toArray().size(), 0);
        QVERIFY(!Next.findChild<QAction*>("workspace.close")->isEnabled());
    }
    void ancestorWorkspaceOpensAutomatically()
    {
        Profile Settings;
        const auto Root = Settings.Path("book"); QVERIFY(QDir().mkpath(Root + "/.multiroot")); QVERIFY(QDir().mkpath(Root + "/part/ch1"));
        QVERIFY(Put(Root + "/part/ch1/intro.txt", "intro\r\n"));
        QVERIFY(Put(workspace::Store::FolderStatePath(Root), R"({"schema":1,"documents":[]})"));
        DocumentWorkspaceWidget Widget(Settings.Path("recovery")); Widget.resize(1200, 800); Widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Widget));
        // 명령줄 · 두 번째 프로세스로 연 파일(ancestors): 위 폴더의 워크스페이스가 하나면 자동으로 묶고 되돌리기를 보인다.
        const auto Id = Widget.Handle({{"action", "open"}, {"path", Root + "/part/ch1/intro.txt"}, {"ancestors", "plain"}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Id));
        QTRY_COMPARE(QDir::cleanPath(Widget.WorkspaceRoot()).toLower(), QDir::cleanPath(Root).toLower());
        QCOMPARE(Widget.Explorer()->NoticeId(), QStringLiteral("ancestorOpened"));
        QCOMPARE(Active(Widget), Id);
        // 되돌리기: 워크스페이스를 닫되 방금 연 파일은 남긴다.
        emit Widget.Explorer()->NoticeAction(QStringLiteral("ancestorOpened"), 0);
        QVERIFY(Widget.WorkspaceRoot().isEmpty()); QCOMPARE(Widget.Snapshot()["documents"].toArray().size(), 1);
        // 후보가 둘이면 선택 카드(바로 위 폴더 · 워크스페이스 없이 포함).
        QVERIFY(QDir().mkpath(Root + "/part/.multiroot"));
        QVERIFY(Put(workspace::Store::FolderStatePath(Root + "/part"), R"({"schema":1,"documents":[]})"));
        QVERIFY(Put(Root + "/part/ch1/two.txt", "two\r\n"));
        const auto Two = Widget.Handle({{"action", "open"}, {"path", Root + "/part/ch1/two.txt"}, {"ancestors", "plain"}})["documentId"].toString();
        QTRY_VERIFY(Ready(Widget, Two));
        QTRY_VERIFY(Widget.Explorer()->PickVisible());
        QVERIFY(Widget.WorkspaceRoot().isEmpty());
        // 맨 위(가장 가까운 후보 part)를 고른다.
        emit Widget.Explorer()->PickChosen(0, false);
        QTRY_COMPARE(QDir::cleanPath(Widget.WorkspaceRoot()).toLower(), QDir::cleanPath(Root + "/part").toLower());
    }
};
QTEST_MAIN(DocumentDockingTests)
#include "tstDocumentDocking.moc"
