#include <QApplication>
#include <QHBoxLayout>
#include <QTabWidget>
#include <QTest>
#include <QSignalSpy>
#include <QWebEngineProfile>
#include <QWebEngineView>

class PanelWeb final : public QObject
{
    Q_OBJECT
private slots:
    void reparent()
    {
        QWebEngineProfile Profile;
        QWidget Window;
        QHBoxLayout Row(&Window);
        QTabWidget A, B;
        Row.addWidget(&A); Row.addWidget(&B);
        Window.resize(1100, 460);
        auto* Web = new QWebEngineView(&Profile, &A);
        A.addTab(Web, "A");
        Window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Window));
        QSignalSpy Ready(Web, &QWebEngineView::loadFinished);
        Web->setHtml("<html><body><input id='draft' value='before'><p>HC page</p></body></html>");
        QTRY_COMPARE_WITH_TIMEOUT(Ready.size(), 1, 30000);
        QVERIFY(Ready.front().front().toBool());
        const auto Process = Web->page()->renderProcessPid();
        QVERIFY(Process > 0);
        const auto Handle = Web->winId();
        Web->page()->runJavaScript("document.title = draft.value = 'HC-unsaved'");
        QTRY_COMPARE(Web->title(), QString("HC-unsaved"));
        QTest::qWait(500);
        const auto Before = Web->grab(QRect(0, 0, 240, 100)).toImage();
        QVERIFY(!Before.isNull() && Before != Before.flipped(Qt::Horizontal));
        A.removeTab(0);
        B.insertTab(0, Web, "B");
        QTRY_VERIFY(Web->isVisible());
        QTest::qWait(500);
        qInfo() << "web pid/page" << Process << Web->page()->renderProcessPid() << Handle << Web->winId();
        QCOMPARE(Web->page()->renderProcessPid(), Process);
        QCOMPARE(Web->winId(), Handle);
        QCOMPARE(Web->grab(QRect(0, 0, 240, 100)).toImage(), Before);
        Web->page()->runJavaScript("document.title = draft.value + '-after'");
        QTRY_COMPARE(Web->title(), QString("HC-unsaved-after"));
        QCOMPARE(Ready.size(), 1);
    }
};

QTEST_MAIN(PanelWeb)
#include "panelWeb.moc"
