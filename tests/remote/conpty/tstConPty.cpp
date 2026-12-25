#include "stdafx.h"

/// 고유 라이브러리
#include <UniqueLibs/remote/conpty/conPty.hpp>

/// 공통 라이브러리
#include <commonLibs/terminal/terminal.hpp>

/// 플랫폼/프레임워크 헤더파일
#include <QFile>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QtTest/QTest>
#include <Windows.h>
#include <atomic>

using namespace hc::conpty;
using namespace std::chrono_literals;

namespace
{
void print(const QString& Text)
{
    DWORD Written{};
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), Text.utf16(), DWORD(Text.size()), &Written, nullptr);
}

int fixture(const QString& Mode)
{
    auto Out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD Flags{};
    if (!GetConsoleMode(Out, &Flags) || !SetConsoleMode(Out, Flags | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
        return 11;
    if (Mode == "flood") {
        auto Data = QString(2000, 'x') + "\r\n";
        for (int I = 0; I < 5500; ++I) print(QString::number(I) + Data);
        print("FLOOD-END");
        Sleep(500);
        return 0;
    }
    if (Mode == "parent") {
        auto Exe = QCoreApplication::applicationFilePath().toStdWString();
        auto Line = L"\"" + Exe + L"\" --fixture sleeper";
        STARTUPINFOW Start{sizeof Start};
        PROCESS_INFORMATION Info{};
        if (!CreateProcessW(Exe.c_str(), Line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &Start, &Info))
            return 12;
        QFile Marker("child.pid");
        if (!Marker.open(QIODevice::WriteOnly)) return 13;
        Marker.write(QByteArray::number(Info.dwProcessId));
        Marker.close();
        CloseHandle(Info.hThread);
        CloseHandle(Info.hProcess);
        Sleep(60000);
        return 0;
    }
    if (Mode == "sleeper") {
        Sleep(60000);
        return 0;
    }
    if (qEnvironmentVariable("TERM") != "xterm-256color" || qEnvironmentVariable("HC_TEST_VALUE") != "한글")
        return 14;
    print(QStringLiteral("\x1b[31m한글\x1b[0m READY\r\n"));
    for (int I = 0; I < 1000; ++I) {
        CONSOLE_SCREEN_BUFFER_INFO Screen{};
        GetConsoleScreenBufferInfo(Out, &Screen);
        if (Screen.dwSize.X == 100 && Screen.dwSize.Y == 40) {
            for (int N = 0; N < 20; ++N) {
                print(QString("record-%1-end\r\n").arg(N, 2, 10, QChar('0')));
                Sleep(10);
            }
            Sleep(100);
            TerminateProcess(GetCurrentProcess(), 37);
        }
        Sleep(10);
    }
    return 15;
}

Commands profiles()
{
    auto List = Builtins();
    List["cmd"].arguments = {"/d"};
    List["powershell"].arguments = {"-NoLogo", "-NoProfile"};
    for (auto Mode : {"parent", "sleeper", "flood", "numbers"})
        List.insert(Mode, {QCoreApplication::applicationFilePath(), {"--fixture", Mode}, {{"HC_TEST_VALUE", "한글"}}});
    return List;
}

QByteArray collect(Session& Shell, QByteArrayView Until, int Timeout = 5000)
{
    QElapsedTimer Timer;
    Timer.start();
    QByteArray Result;
    while (Timer.elapsed() < Timeout) {
        auto Next = Shell.Take();
        if (Next.bytes.isEmpty()) {
            if (Shell.Finished()) break;
            Sleep(5);
            continue;
        }
        Result += Next.bytes;
        if (!Shell.Ack(Next.offset + Next.bytes.size())) return {};
        if (!Until.isEmpty() && Result.contains(Until)) break;
    }
    return Result;
}
}

class ConPtyTest : public QObject
{
    Q_OBJECT
private slots:
    void unit()
    {
        OutputWindow W;
        auto Time = Clock::time_point{};
        const QByteArray Full(OutputWindow::Capacity, 'x');
        QVERIFY(W.Append(Full));
        QCOMPARE(W.Available(), 0);
        QVERIFY(!W.Append("y"));
        QCOMPARE(W.Take(13).bytes, Full.first(13));
        QVERIFY(!W.Ack(14));
        QVERIFY(W.Ack(5));
        QVERIFY(!W.Ack(4));
        QCOMPARE(W.Available(), 5);
        QVERIFY(W.Append("abcde"));
        W.Detach(Time);
        QVERIFY(!W.Ack(9));
        QVERIFY(W.Take(1).bytes.isEmpty());
        QVERIFY(!W.Attach(4, Time + 599s));
        QVERIFY(!W.Attach(14, Time + 599s));
        QVERIFY(W.Attach(9, Time + 599s));
        const auto Rest = W.Take(OutputWindow::Capacity);
        QCOMPARE(Rest.offset, 9u);
        QCOMPARE(Rest.bytes, Full.sliced(9) + "abcde");
        QVERIFY(W.Ack(OutputWindow::Capacity + 5));
        W.Detach(Time);
        W.Detach(Time + 500s);
        QVERIFY(!W.Expired(Time + 599s));
        QVERIFY(W.Expired(Time + 600s));
        QVERIFY(!W.Attach(OutputWindow::Capacity + 5, Time + 600s));
        Session Denied({});
        QVERIFY(!Denied.Start("cmd", QDir::tempPath(), {80, 28}));
        Session Local(profiles());
        QVERIFY(!Local.Start("not-listed", QDir::tempPath(), {80, 28}));
        QVERIFY(!Local.Start("cmd", QDir::tempPath(), {-1, 0}));
        if (!Session::OrdinaryUser()) QVERIFY(!Local.Start("cmd", QDir::tempPath(), {80, 28}));
    }

    void loop()
    {
        QVERIFY2(Session::OrdinaryUser(), "Run under an interactive non-elevated token");
        QTemporaryDir Folder(QDir::tempPath() + "/hc-한글-XXXXXX");
        QVERIFY(Folder.isValid());
        Session Numbers(profiles());
        QVERIFY(Numbers.Start("numbers", Folder.path(), {80, 28}));
        QByteArray Output;
        QElapsedTimer Timer;
        Timer.start();
        while (!Output.contains("READY") && Timer.elapsed() < 5000) {
            Output += Numbers.Take().bytes;
            if (Numbers.Finished()) break;
            Sleep(5);
        }
        qInfo() << "numbers" << Numbers.ExitCode().value_or(STILL_ACTIVE) << Output.size();
        QVERIFY(Output.contains("READY"));
        QVERIFY(Output.contains("한글"));
        QVERIFY(Output.contains("\x1b["));
        QVERIFY(Numbers.Ack(Output.size() - 3));
        QVERIFY(Numbers.Resize({100, 40}));
        Numbers.Detach();
        QVERIFY(!Numbers.Send("x"));
        QTest::qWait(150);
        QVERIFY(Numbers.Take().bytes.isEmpty());
        QVERIFY(Numbers.Attach(Output.size()));
        QTRY_VERIFY_WITH_TIMEOUT(Numbers.Finished(), 5000);
        QCOMPARE(Numbers.ExitCode().value_or(0), 37u);
        auto Next = Numbers.Take();
        QCOMPARE(Next.offset, quint64(Output.size()));
        Output += Next.bytes;
        QVERIFY(Numbers.Ack(Output.size()));
        QVERIFY(Numbers.Take().bytes.isEmpty());
        for (int I = 0; I < 20; ++I)
            QCOMPARE(Output.count(QString("record-%1-end").arg(I, 2, 10, QChar('0')).toUtf8()), 1);

        Session Cmd(profiles());
        QVERIFY(Cmd.Start("cmd", Folder.path(), {80, 28}));
        QVERIFY(Cmd.Send("echo %TERM%\rexit\r"));
        auto CmdText = collect(Cmd, "xterm-256color");
        QVERIFY(CmdText.contains("xterm-256color"));
        Cmd.Close();

        auto PowerProfiles = profiles();
        PowerProfiles["powershell"].arguments << "-NonInteractive" << "-Command"
            << "Write-Host -ForegroundColor Green ([char]0xD55C + [string][char]0xAE00)";
        Session Power(PowerProfiles);
        QVERIFY(Power.Start("powershell", Folder.path(), {80, 28}));
        auto PowerText = collect(Power, "한글", 10000);
        QVERIFY(PowerText.contains("한글"));
        hc::terminal::Terminal Screen;
        Screen.Feed(PowerText);
        Screen.Refresh();
        bool Colored = false;
        for (int Y = 0; Y < Screen.Grid().height(); ++Y)
            for (auto& Cell : Screen.Row(Y))
                if (Cell.text == QStringLiteral("한") && Cell.foreground.index != -1) Colored = true;
        QVERIFY(Colored);
        Power.Close();
    }

    void profilesAndIdle()
    {
        std::atomic_int Wakes{};
        Session Idle(profiles(), [&] { ++Wakes; return Clock::now(); });
        QVERIFY(Idle.Start("sleeper", QDir::tempPath(), {80, 28}));
        QTest::qWait(5000);
        qInfo() << "idle checks" << Wakes.load() << Builtins()["cmd"].arguments << Builtins()["powershell"].arguments;
        QVERIFY(!Idle.Finished());
        QVERIFY(Wakes <= 5);
        QVERIFY(!Builtins()["cmd"].arguments.contains("/d"));
        QVERIFY(!Builtins()["powershell"].arguments.contains("-NoProfile"));
    }

    void lifetime()
    {
        QVERIFY(Session::OrdinaryUser());
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        std::atomic_int Seconds{};
        Session Parent(profiles(), [&] { return Clock::time_point{} + std::chrono::seconds(Seconds.load()); });
        QVERIFY(Parent.Start("parent", Folder.path(), {80, 28}));
        QFile Marker(Folder.filePath("child.pid"));
        QTRY_VERIFY_WITH_TIMEOUT(Marker.size() > 0 || Parent.Finished(), 5000);
        qInfo() << "parent" << Parent.ExitCode().value_or(STILL_ACTIVE) << Marker.size();
        QVERIFY(Marker.open(QIODevice::ReadOnly));
        HANDLE Child = OpenProcess(SYNCHRONIZE, FALSE, Marker.readAll().toUInt());
        QVERIFY(Child);
        auto Cleanup = qScopeGuard([Child] { CloseHandle(Child); });
        Parent.Detach();
        Seconds = 599;
        QTest::qWait(100);
        QVERIFY(!Parent.Finished());
        QCOMPARE(WaitForSingleObject(Child, 0), DWORD(WAIT_TIMEOUT));
        Seconds = 600;
        Parent.Detach(); // Wake the supervisor after moving the test clock.
        QTRY_VERIFY_WITH_TIMEOUT(Parent.Finished(), 5000);
        QCOMPARE(WaitForSingleObject(Child, 1000), DWORD(WAIT_OBJECT_0));
        QVERIFY(!Parent.Attach(0));
    }

    void pressure()
    {
        QVERIFY(Session::OrdinaryUser());
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        Session Flood(profiles());
        QVERIFY(Flood.Start("flood", Folder.path(), {120, 40}));
        QElapsedTimer Timer;
        Timer.start();
        quint64 Count = 0;
        while (Count < OutputWindow::Capacity && Timer.elapsed() < 15000) {
            auto Next = Flood.Take();
            QCOMPARE(Next.offset, Count);
            Count += Next.bytes.size();
            if (Flood.Finished() && Next.bytes.isEmpty()) break;
            if (Next.bytes.isEmpty()) Sleep(5);
        }
        qInfo() << "flood" << Flood.ExitCode().value_or(STILL_ACTIVE) << Count;
        QCOMPARE(Count, quint64(OutputWindow::Capacity));
        QVERIFY(!Flood.Finished());
        QVERIFY(Flood.Take().bytes.isEmpty());
        QVERIFY(Flood.Ack(Count));
        const auto Rest = collect(Flood, "FLOOD-END", 10000);
        QVERIFY(Rest.contains("FLOOD-END"));
        Flood.Close();
        Session Stalled(profiles());
        QVERIFY(Stalled.Start("flood", Folder.path(), {120, 40}));
        QVERIFY(Stalled.Send(QByteArray(1 << 20, 'x')));
        Stalled.Detach();
        QTest::qWait(500);
        Timer.restart();
        Stalled.Close();
        QVERIFY(Timer.elapsed() < 5000);
    }
};

int main(int argc, char** argv)
{
    QCoreApplication App(argc, argv);
    const auto Args = App.arguments();
    if (Args.size() == 3 && Args[1] == "--fixture") return fixture(Args[2]);
    ConPtyTest Test;
    return QTest::qExec(&Test, argc, argv);
}

#include "tstConPty.moc"
