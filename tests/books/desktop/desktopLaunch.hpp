#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QDebug>
#include <Windows.h>

namespace hc::tests::desktop
{
    // 열기 전부터 종료 후까지 실제 LocalAppData 폴더의 쓰기·생성·삭제 알림을 감시한다.
    class ProfileWatch
    {
        QString path_ = QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath("HyperCommander");
        bool existed_ = QDir(path_).exists();
        HANDLE handle_ = existed_ ? FindFirstChangeNotificationW(QDir::toNativeSeparators(path_).toStdWString().c_str(),
            TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE) : INVALID_HANDLE_VALUE;
    public:
        bool Good() const
        {
            return existed_ ? handle_ != INVALID_HANDLE_VALUE && WaitForSingleObject(handle_, 0) == WAIT_TIMEOUT
                            : !QFileInfo::exists(path_);
        }
        ~ProfileWatch() { if (handle_ != INVALID_HANDLE_VALUE) FindCloseChangeNotification(handle_); }
    };

    // QtTest의 각 시험을 별도 프로필로 시작한다. 두 번째 실행도 같은 실제 시작 경로를 거친다.
    inline int Launch(int Count, char** Args)
    {
        QCoreApplication App(Count, Args);
        QStringList Options = App.arguments().mid(1);
        const QString Test = Options.value(0);
        const bool Smoke = qEnvironmentVariable("HC_BOOK_SMOKE") == "1";
        const QStringList Cases{"firstRun", "readComic", "readFormats", "keys", "dragDrop", "restart",
                                "trouble", "private", "epubShots", "performance"};
        if (!Cases.contains(Test) || (Smoke ? Test != "firstRun" : qEnvironmentVariable("HC_INPUT_NATIVE_VM") != "1")) {
            qCritical() << "Choose one book desktop test in an interactive VM. Only firstRun supports HC_BOOK_SMOKE=1." << Cases;
            return 92;
        }
        if (Test == "private") Options[0] = "privateReading";
        if (Options.size() != 1 && (Options.size() != 3 || Options[1] != "-o")) return 93;
        if (qEnvironmentVariableIsEmpty("LOCALAPPDATA")) return 94;
        ProfileWatch Watch;
        QTemporaryDir Temp(QDir::tempPath() + "/hc-book-desktop-XXXXXX");
        if (!Temp.isValid() || !Watch.Good()) return 95;
        const auto Root = Temp.path();
        const bool Twice = Test == "restart" || Test == "performance";
        QElapsedTimer Time;
        Time.start();
        for (int Phase = 1; Phase <= (Twice ? 2 : 1); ++Phase) {
            QProcess Child;
            Child.setProcessChannelMode(QProcess::ForwardedChannels);
            auto Env = QProcessEnvironment::systemEnvironment();
            Env.remove("HC_BOOK_INTEGRATION");
            Env.remove("HC_GIT_PANEL_OFFSCREEN");
            Env.remove("HC_TEST_DISCONNECTED_DRIVE");
            Env.insert("QT_QPA_PLATFORM", "windows");
            Env.insert("HC_BOOK_DESKTOP_ROOT", Root);
            Env.insert("HC_BOOK_PHASE", QString::number(Phase));
            Env.insert("HC_TEST_CONFIG_DIR", Root);
            Env.insert("HC_DOCUMENT_CONFIG_DIR", Root);
            Env.insert("HC_BOOK_COVERS_DIR", Root + "/covers");
            Env.insert("HC_COMIC_CACHE_DIR", Root + "/comic");
            Env.insert("HC_IMAGE_UPSCALE_RUNTIME_DIR", Root + "/onnx");
            Env.insert("HC_UI_LOCAL_ROOT", Root);
            Child.setProcessEnvironment(Env);
            auto Current = Options;
            if (Twice && Phase == 1 && Current.size() == 3) {
                auto File = Current.last().section(',', 0, 0);
                if (File != "-") Current.last().insert(File.size(), ".first");
            }
            Child.start(App.applicationFilePath(), Current);
            if (!Child.waitForStarted(3000)) { qCritical() << Child.errorString(); return 96; }
            // 2,000권을 읽는 측정만 길게 기다린다.
            const auto Left = (Test == "performance" ? 150000 : 60000) - Time.elapsed();
            if (Left <= 0 || !Child.waitForFinished(int(Left))) {
                qCritical() << Test << "exceeded the time limit at phase" << Phase;
                Child.kill();
                Child.waitForFinished(2000);
                return 97;
            }
            if (!Watch.Good()) { qCritical() << "LocalAppData/HyperCommander changed during" << Test; return 98; }
            if (Child.exitStatus() != QProcess::NormalExit || Child.exitCode() != 0) {
                qCritical() << Test << "phase" << Phase << "exit" << Child.exitCode();
                return 1;
            }
            if (Test == "restart" && Phase == 2) {
                QFile Stamp(Temp.filePath("closing"));
                if (!Stamp.open(QIODevice::ReadOnly)) return 99;
                const auto Elapsed = GetTickCount64() - Stamp.readAll().toULongLong();
                qInfo() << "scan shutdown (ms)" << Elapsed;
                // 훑지 않고 끝내도 뷰어를 정리하며 2초 안팎이 걸린다. 650권을 다 훑으면 10초가 넘는다.
                if (Elapsed >= 6000) return 100;
            }
        }
        return 0;
    }
}
