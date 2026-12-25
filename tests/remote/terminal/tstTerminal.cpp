#include "stdafx.h"

/// 고유 라이브러리
#include <UniqueLibs/terminal/terminalView.hpp>

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/ContentDialog.h>
#include <fmwidgets/FindBox.h>

/// 플랫폼/프레임워크 헤더파일
#include <QClipboard>
#include <QShortcut>
#include <QSignalSpy>
#include <QWheelEvent>

using namespace hc::terminal;

namespace
{
QByteArray sample()
{
    const QByteArray User = "\x1b[32mdev@build-01\x1b[0m:\x1b[34m";
    const QByteArray Prompt = User + "/srv/www/app\x1b[0m$ ";
    return User + "~\x1b[0m$ cd /srv/www/app\r\n"
        + Prompt + "git status -sb\r\n"
        "## \x1b[32mmain\x1b[0m...\x1b[31morigin/main\x1b[0m\r\n"
        " \x1b[31mM\x1b[0m config.yml\r\n"
        "\x1b[31m??\x1b[0m notes.txt\r\n"
        + Prompt + "sudo systemctl restart app\r\n"
        "[sudo] password for dev:\r\n"
        + Prompt + "systemctl status app --no-pager\r\n"
        "\x1b[32m●\x1b[0m app.service - 웹 서비스\r\n"
        "     Loaded: loaded (/etc/systemd/system/app.service; enabled)\r\n"
        "     Active: \x1b[32mactive (running)\x1b[0m since Thu 2026-12-24 11:02:18 KST; 4s ago\r\n"
        "   Main PID: 48213 (app)\r\n"
        "      Tasks: 12 (limit: 9390)\r\n"
        "     Memory: 84.6M\r\n"
        + Prompt + "tail -n 4 logs/app.log\r\n"
        "\x1b[90m11:02:18\x1b[0m INFO  listening on 0.0.0.0:8080\r\n"
        "\x1b[90m11:02:19\x1b[0m INFO  worker 1 ready\r\n"
        "\x1b[90m11:02:19\x1b[0m INFO  worker 2 ready\r\n"
        "\x1b[90m11:02:21\x1b[0m \x1b[31mWARN\x1b[0m  cache miss ratio 0.42\r\n"
        + Prompt + "\x1b[2 q";
}
}

class TerminalTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        auto& Manager = fm::style::ThemeManager::instance();
        Manager.setDesign(fm::style::Design::PaperFluent);
        Manager.setScheme(fm::style::ThemeManager::Scheme::Light);
        Manager.install(*qApp);
    }

    void unit()
    {
        CTerminalView View;
        View.resize(706, 578);
        View.show();
        QTRY_VERIFY(View.hasFocus());
        for (int Y = 0; Y < View.Grid().height(); ++Y)
            for (int X = 0; X < View.Grid().width(); ++X)
                QCOMPARE(View.CellAt(View.CellRect({X, Y}).center()), QPoint(X, Y));
        QVERIFY(!View.accessibleName().isEmpty());
        fm::ui::InputIndicator Indicator;
        Indicator.setLanguageReader([](const QWidget*) { return fm::ui::InputLanguage::Hangul; });
        QTRY_COMPARE(Indicator.input(), &View);
        QTRY_VERIFY(Indicator.badge() && Indicator.badge()->isVisible());
        View.Feed("한글");
        QTRY_COMPARE(View.accessibleDescription(), QStringLiteral("한글"));
        QCOMPARE(View.inputMethodQuery(Qt::ImCursorRectangle).toRect(), View.CellRect({4, 0}).toAlignedRect());
        QSignalSpy Sent(&View, &CTerminalView::BytesReady);
        QInputMethodEvent Preedit(QStringLiteral("가"), {});
        QApplication::sendEvent(&View, &Preedit);
        QCOMPARE(Sent.size(), 0);
        QInputMethodEvent Commit;
        Commit.setCommitString(QStringLiteral("각"));
        QApplication::sendEvent(&View, &Commit);
        QCOMPARE(Sent.size(), 1);
        QCOMPARE(Sent.takeFirst().first().toByteArray(), QByteArray("각"));
        QSignalSpy Panels(&View, &CTerminalView::PanelRequested);
        QSignalSpy Tabs(&View, &CTerminalView::NextTabRequested);
        QTest::keyClick(&View, Qt::Key_QuoteLeft, Qt::ControlModifier);
        QTest::keyClick(&View, Qt::Key_Tab, Qt::ControlModifier);
        QCOMPARE(Panels.size(), 1);
        QCOMPARE(Tabs.size(), 1);
        QVERIFY(Sent.isEmpty());
        QShortcut Local(Qt::Key_F5, &View);
        QSignalSpy LocalHits(&Local, &QShortcut::activated);
        for (auto Key : {Qt::Key_F5, Qt::Key_F10, Qt::Key_Tab, Qt::Key_Escape, Qt::Key_X}) {
            auto Mod = Key == Qt::Key_X ? Qt::AltModifier : Qt::NoModifier;
            QTest::keyClick(&View, Key, Mod);
            QCOMPARE(Sent.size(), 1);
            auto Bytes = Sent.takeFirst().first().toByteArray();
            if (Key == Qt::Key_Tab) QCOMPARE(Bytes, "\t");
            if (Key == Qt::Key_Escape) QCOMPARE(Bytes, "\x1b");
            if (Key == Qt::Key_X) QCOMPARE(Bytes, "\x1bx");
        }
        QCOMPARE(LocalHits.size(), 0);
        QTest::keyClick(&View, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(Sent.takeFirst().first().toByteArray(), QByteArray(1, 3));
        QApplication::sendEvent(&View, &Preedit);
        QTest::keyClick(&View, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(!View.hasFocus());
        QVERIFY(Sent.isEmpty());
        QTest::keyClick(View.findChild<fm::ui::FindBox*>(), Qt::Key_Escape);
        QTest::keyClick(&View, Qt::Key_A);
        QCOMPARE(Sent.size(), 1);
        QCOMPARE(Sent.first().first().toByteArray(), "a");
    }

    void loop()
    {
        CTerminalView View;
        QSignalSpy Changed(&View, &CTerminalView::GridChanged);
        QSignalSpy Sent(&View, &CTerminalView::BytesReady);
        QSignalSpy Applied(&View, &CTerminalView::BytesApplied);
        View.resize(706, 578);
        View.show();
        QTRY_VERIFY(View.hasFocus());
        QVERIFY(!Changed.isEmpty());
        View.Feed("abc한글\x1b[?1000h\x1b[?1006h");
        QTRY_COMPARE(Applied.size(), 1);
        auto Start = View.CellRect({0, 0}).center().toPoint();
        auto End = View.CellRect({6, 0}).center().toPoint();
        QTest::mousePress(&View, Qt::LeftButton, Qt::ShiftModifier, Start);
        QTest::mouseMove(&View, End);
        QTest::mouseRelease(&View, Qt::LeftButton, Qt::ShiftModifier, End);
        QCOMPARE(View.SelectedText(), QStringLiteral("abc한글"));
        constexpr auto CtrlShift = Qt::ControlModifier | Qt::ShiftModifier;
        QTest::keyClick(&View, Qt::Key_C, CtrlShift);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("abc한글"));
        QTest::keyClick(&View, Qt::Key_V, CtrlShift);
        QCOMPARE(Sent.size(), 1);
        QCOMPARE(Sent.takeFirst().first().toByteArray(), QByteArray("abc한글"));
        QTest::mouseClick(&View, Qt::LeftButton, {}, Start);
        QCOMPARE(Sent.size(), 2);
        QCOMPARE(Sent.takeFirst().first().toByteArray(), "\x1b[<0;1;1M");
        Sent.clear();
        QTest::keyClick(&View, Qt::Key_F, CtrlShift);
        auto* Find = View.findChild<fm::ui::FindBox*>();
        QVERIFY(Find && Find->hasFocus());
        Find->setText("abc");
        QTest::keyClick(Find, Qt::Key_Return);
        QCOMPARE(View.SelectedText(), "abc");
        QTest::keyClick(Find, Qt::Key_Escape);
        QVERIFY(View.hasFocus());
        QTest::keyClick(&View, Qt::Key_K, CtrlShift);
        QVERIFY(View.accessibleDescription().isEmpty());
        QApplication::clipboard()->setText("a\nb");
        QTimer::singleShot(10, &View, [&] {
            if (auto* Dialog = View.findChild<fm::ui::ContentDialog*>()) Dialog->reject();
        });
        View.Paste();
        QVERIFY(Sent.isEmpty());
        View.Feed("\x1b[?1000l\x1b[?1049h");
        QTRY_COMPARE(Applied.size(), 2);
        QWheelEvent Wheel(Start, Start, {}, {0, 120}, {}, {}, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&View, &Wheel);
        QCOMPARE(Sent.size(), 1);
        QCOMPARE(Sent.first().first().toByteArray(), "\x1b[A");
    }

    void selection()
    {
        CTerminalView View;
        View.resize(706, 150);
        View.show();
        View.Feed(QByteArray("old\r\n").repeated(30) + "ab (~/x-y.z_1) 한글");
        QTRY_VERIFY(View.accessibleDescription().endsWith("한글"));
        const auto P = View.CellRect({6, View.Grid().height() - 1}).center().toPoint();
        QTest::mouseDClick(&View, Qt::LeftButton, {}, P);
        QTest::mouseRelease(&View, Qt::LeftButton, {}, P);
        QCOMPARE(View.SelectedText(), "~/x-y.z_1");
        QTest::mouseClick(&View, Qt::LeftButton, {}, P);
        QCOMPARE(View.SelectedText().trimmed(), "ab (~/x-y.z_1) 한글");
        QTest::mousePress(&View, Qt::LeftButton, {}, P);
        QTest::mouseMove(&View, {2, -5});
        QTRY_VERIFY_WITH_TIMEOUT(View.SelectedText().count("old") > View.Grid().height(), 1500);
        QTest::mouseRelease(&View, Qt::LeftButton, {}, {2, -5});
    }

    void capture()
    {
        auto Folder = qEnvironmentVariable("HC_TERMINAL_CAPTURE");
        if (Folder.isEmpty()) QSKIP("Set HC_TERMINAL_CAPTURE to save screenshots");
        CTerminalView View;
        View.resize(706, 578);
        View.show();
        View.Feed(sample());
        QTRY_VERIFY(View.accessibleDescription().endsWith('$'));
        qInfo() << View.Grid() << View.CellRect({}) << View.devicePixelRatioF();
        QVERIFY(View.grab().save(Folder + "/light.png"));
        fm::style::ThemeManager::instance().setScheme(fm::style::ThemeManager::Scheme::Dark);
        QCoreApplication::processEvents();
        QVERIFY(View.grab().save(Folder + "/dark.png"));
    }

    void performance()
    {
        CTerminalView View;
        View.show();
        for (auto Grid : {QSize(80, 28), QSize(200, 60)}) {
            const auto End = View.CellRect({Grid.width(), Grid.height()}).topLeft();
            View.resize(qCeil(End.x()) + 16, qCeil(End.y()) + 8);
            QCOMPARE(View.Grid(), Grid);
            QSignalSpy Applied(&View, &CTerminalView::BytesApplied);
            View.Feed(QByteArray(Grid.width() * Grid.height(), 'x'));
            QTRY_VERIFY(!Applied.isEmpty());
            QImage Target(View.size(), QImage::Format_ARGB32_Premultiplied);
            View.render(&Target);
            QElapsedTimer Timer;
            Timer.start();
            for (int I = 0; I < 20; ++I) View.render(&Target);
            qInfo() << Grid << "full frame ms" << Timer.nsecsElapsed() / 20e6;
        }
        QByteArray Chunk;
        for (int I = 0; I < 1250; ++I)
            Chunk += QByteArray::number(I).leftJustified(78, 'x') + "\r\n";
        qint64 Applied = 0, Longest = 0;
        QElapsedTimer Total, Gap;
        QTimer Heartbeat;
        Heartbeat.setTimerType(Qt::PreciseTimer);
        auto Tick = [&] { Longest = qMax(Longest, Gap.nsecsElapsed()); Gap.restart(); };
        connect(&Heartbeat, &QTimer::timeout, &View, Tick);
        connect(&View, &CTerminalView::BytesApplied, &View, [&](qint64 N) { Applied += N; });
        Total.start();
        Gap.start();
        Heartbeat.start(2);
        for (int I = 0; I < 500; ++I) View.Feed(Chunk);
        while (Applied < 50000000 && Total.elapsed() < 45000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        Tick();
        qInfo() << Applied << "bytes, elapsed ms" << Total.elapsed() << "max gap ms" << Longest / 1e6;
        QCOMPARE(Applied, 50000000);
        View.Feed("end of stream");
        QTRY_COMPARE(View.accessibleDescription(), "end of stream");
        QVERIFY(Longest < 100000000);
    }
};

QTEST_MAIN(TerminalTest)
#include "tstTerminal.moc"
