#include "stdafx.h"

/// 고유 라이브러리
#include <UniqueLibs/remote/conpty/conPty.hpp>
#include <UniqueLibs/terminal/terminalView.hpp>

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일
#include <QApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QTimer>
#include <thread>

using namespace hc::terminal;
using namespace hc::conpty;

int main(int argc, char** argv)
{
    QApplication App(argc, argv);
    if (!Session::OrdinaryUser()) return 1;
    QTemporaryDir Folder;
    if (!Folder.isValid()) return 2;
    auto& Theme = fm::style::ThemeManager::instance();
    Theme.setDesign(fm::style::Design::PaperFluent);
    Theme.install(App);
    fm::ui::InputIndicator Indicator;
    Session Shell(Builtins());
    CTerminalView View;
    View.resize(706, 578);
    View.setWindowTitle(QStringLiteral("터미널"));
    View.show();
    const bool Smoke = App.arguments().contains("--smoke");
    const auto Id = Smoke || App.arguments().contains("--cmd") ? QStringLiteral("cmd") : QStringLiteral("powershell");
    const auto Grid = View.Grid();
    QTimer Timer;
    QByteArray Received;
    quint64 Read = 0, Applied = 0;
    QObject::connect(&View, &CTerminalView::BytesApplied, &View, [&](qint64 Count) {
        Applied += Count;
        Shell.Ack(Applied);
    });
    QObject::connect(&Timer, &QTimer::timeout, &View, [&] {
        if (Read - Applied >= 262144) return;
        const auto Next = Shell.Take();
        if (!Next.bytes.isEmpty()) {
            if (Smoke) Received += Next.bytes;
            Read += Next.bytes.size();
            View.Feed(Next.bytes);
        } else if (Shell.Finished() && Applied == Read) {
            Timer.stop();
            View.setWindowTitle(QStringLiteral("셸 끝남"));
            if (Smoke) App.exit(Received.contains("xterm-256color") && Shell.ExitCode() == 0 ? 0 : 4);
        }
    });
    std::thread Launch([&] {
        const auto Started = Shell.Start(Id, Folder.path(), Grid);
        QMetaObject::invokeMethod(&View, [&, Started] {
            if (!Started) return App.exit(3);
            QObject::connect(&View, &CTerminalView::GridChanged, &View, [&](QSize Size) { Shell.Resize(Size); });
            QObject::connect(&View, &CTerminalView::BytesReady, &View, [&](QByteArray Bytes) { Shell.Send(std::move(Bytes)); });
            if (View.Grid() != Grid) Shell.Resize(View.Grid());
            Timer.start(8);
            if (Smoke) {
                QTimer::singleShot(10000, &View, [&] { App.exit(5); });
                for (auto Text : {"echo %TERM%", "exit"}) {
                    QInputMethodEvent Input;
                    Input.setCommitString(QString::fromLatin1(Text));
                    QApplication::sendEvent(&View, &Input);
                    QKeyEvent Enter(QEvent::KeyPress, Qt::Key_Return, {}, "\r");
                    QApplication::sendEvent(&View, &Enter);
                }
            }
        }, Qt::QueuedConnection);
    });
    const auto Result = App.exec();
    Launch.join();
    Shell.Close();
    return Result;
}
