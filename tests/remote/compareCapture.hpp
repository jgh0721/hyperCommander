#pragma once

/// 모듈
#include "HyperCompare/widgets/compareWindow.hpp"
#include "captureBoard.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/document/remoteSaveIssues.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <fmstyle/ThemeManager.h>
#include <QApplication>
#include <QLabel>
#include <QTemporaryDir>
#include <QTreeView>

// Exercise the product widgets on an isolated offscreen desktop.
inline int CaptureCompare(const QString &Left, const QString &Right, const QString &Name)
{
    QTemporaryDir Settings;
    if (!Settings.isValid() || QApplication::platformName() != "offscreen") return 1;
    qApp->setProperty("compareSettingsDirectory", Settings.path());
    hc::fonts::RegisterBundledFonts();
    auto &Theme = fm::style::ThemeManager::instance();
    Theme.install(*qApp);
    hc::tests::CaptureFonts Fonts(true);
    const auto Folder = qEnvironmentVariable("HC_COMPARE_SHOTS");
    if (!QDir(Folder).exists()) return 1;
    for (QString Scheme : {"light", "dark"}) {
        hc::compare::Request Request;
        Request.mode_ = "directory";
        Request.directory_.level_ = "text";
        Request.file1_ = Left;
        Request.file2_ = Right;
        Request.theme_ = Scheme;
        hc::compare::CompareWindow Window(Request);
        Window.resize(1440, 900);
        Window.show();
        QElapsedTimer Time;
        Time.start();
        int Best = 100;
        while (Window.ExitCode() == 3 && Time.elapsed() < 20000) {
            QApplication::processEvents();
            auto *Bar = Window.findChild<QProgressBar *>("compareRemoteProgress");
            if (Bar && Bar->isVisible() && Bar->value() > 0 && Bar->value() < 100 && qAbs(Bar->value() - 71) < Best) {
                Best = qAbs(Bar->value() - 71);
                if (!Window.grab().save(Folder + "/" + Name + "Progress-" + Scheme + "-" +
                        QString::number(qRound(Window.devicePixelRatioF() * 100)) + ".png")) return 1;
            }
            QThread::msleep(5);
        }
        QApplication::processEvents();
        auto *Status = Window.findChild<QLabel *>("compareStatus");
        qInfo() << Scheme << Window.ExitCode() << (Status ? Status->text() : QString{});
        qInfo() << "progress distance" << Best << Time.elapsed();
        if (Window.ExitCode() != 1 || (Name == "Compare" && Best == 100)) return 1;
        auto Capture = [&](QWidget *Widget, const QString &Title) {
            QApplication::processEvents();
            auto File = Folder + "/" + Title + "-" + Scheme + "-" + QString::number(qRound(Window.devicePixelRatioF() * 100)) + ".png";
            return Widget->grab().save(File);
        };
        if (!Capture(&Window, Name)) return 1;
        if (Name == "Compare") {
            hc::document::RemoteDocument Doc;
            Doc.name_ = hc::compare::CompareConnectionName(Right);
            Doc.display_ = "/srv/www/app/config.yml";
            Doc.user_ = "dev";
            Doc.entry_.hints_["posix.mode"] = "420";
            Doc.entry_.hints_["owner"] = "root";
            Doc.entry_.size_ = 2520;
            Doc.entry_.modifiedUtcMs_ = 1700000000000;
            auto Current = Doc.entry_;
            Current.size_ += 312;
            Current.modifiedUtcMs_ += 60000;
            for (bool Conflict : {true, false}) {
                if (!Conflict) Doc.display_ = "/srv/www/app/nginx.conf";
                using Category = hc::storage::ErrorCategory;
                auto *Issue = hc::document::SaveIssue(&Window, Doc,
                    {Conflict ? Category::StaleRevision : Category::AccessDenied, Conflict ? "save.changed" : "save.denied"},
                    Current, true, [](auto) {});
                if (!Capture(Issue, Conflict ? "SaveConflict" : "SaveDenied")) return 1;
                Issue->reject();
            }
        }
    }
    return 0;
}
