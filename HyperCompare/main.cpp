#include "stdafx.h"
#include "runtime/session.hpp"
#ifdef HC_INSPECTOR_ENABLED
#include "HyperInspector/probe.hpp"
#endif
#include "UniqueLibs/fonts/startupFontWarmup.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/inputIndicatorSettings.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "runtime/batch.hpp"
#include "runtime/guiIpc.hpp"
#include "widgets/guiRequestServer.hpp"
#include "widgets/compareWindow.hpp"
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/qtTranslation.hpp"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QMessageBox>
#include <QTimer>
#include <fmstyle/ThemeManager.h>
#include <Windows.h>
#include <shellapi.h>

namespace
{
    std::shared_ptr<std::atomic_bool> canceled = std::make_shared<std::atomic_bool>(false);
    BOOL WINAPI control(DWORD Type)
    { if (Type != CTRL_C_EVENT && Type != CTRL_BREAK_EVENT) return FALSE; canceled->store(true); return TRUE; }
    void print(const QByteArray& Text, FILE* Stream)
    { QFile file; if (file.open(Stream, QIODevice::WriteOnly)) { file.write(Text); file.flush(); } }
}
int main(int argc, char** argv)
{
    hc::fonts::StartupFontWarmup FontWarmup(argc, argv);
    QCoreApplication::setApplicationName("HyperCompare"); QCoreApplication::setOrganizationName("HyperCommander");
    QCoreApplication::setApplicationVersion("0.1.0");
    int count = 0; auto** wide = CommandLineToArgvW(GetCommandLineW(), &count); QStringList arguments;
    if (!wide) return 2;
    for (int i = 0; i < count; ++i) arguments.push_back(QString::fromWCharArray(wide[i])); LocalFree(wide);
    const bool host = arguments.size() == 2 && arguments[1] == "-internal-gui-host";
    const auto parsed = hc::compare::Parse(host ? QStringList{arguments[0]} : arguments, false); const auto& request = parsed.request_;
    if (request.headless_ || request.help_ || request.version_ || request.mode_ == "capabilities")
    {
        QCoreApplication app(argc, argv); SetConsoleCtrlHandler(control, TRUE);
        if (!parsed.error_.isEmpty()) { print(parsed.error_.toUtf8() + '\n', stderr); return 2; }
        if (request.help_) { print(parsed.help_.toUtf8(), stdout); return 0; }
        if (request.version_) { print("HyperCompare 0.1.0; CLI schema 1; foundation\n", stdout); return 0; }
        if (request.mode_ == "capabilities") { print(QJsonDocument(hc::compare::Capabilities()).toJson(), stdout); return 0; }
        if (request.mode_ == "batch") return hc::compare::RunBatchAndReport(request, canceled);
        const auto result = hc::compare::Execute(request, canceled, true);
        return hc::compare::WriteReport(request, result);
    }
    if (!host && parsed.error_.isEmpty() && (request.reuse_ || request.wait_))
    {
        QCoreApplication app(argc, argv); SetConsoleCtrlHandler(control, TRUE); QString error;
        const int code = hc::compare::SubmitGuiRequest(arguments, request, canceled, error);
        if (!error.isEmpty()) print(error.toUtf8() + '\n', stderr); return code;
    }
    QApplication app(argc, argv);
    FontWarmup.WatchFirstWindow();
    hc::fonts::RegisterBundledFonts();
    hc::ui::InstallQtTranslation(app);
    auto& theme = fm::style::ThemeManager::instance(); theme.setDesign(hc::theme::ProductDesign); theme.install(app);
    // Tokens, accent and fonts come from HyperCommander's settings next to the executable (read only);
    // HyperCompare chooses only light/dark itself. Without the file the design defaults stay.
    {
        QFile product(hc::defaults::SettingsFile(hc::defaults::ConfigDirectory(QCoreApplication::applicationDirPath())));
        if (product.open(QIODevice::ReadOnly))
        {
            const auto settings = QJsonDocument::fromJson(product.readAll()).object(); const auto general = settings["general"].toObject();
            theme.setColorScheme(hc::theme::ReadProductScheme(settings["appearance"].toObject()["watercolorTheme"].toObject()));
            theme.setDarkTitleBar(general["darkTitleBar"].toBool(hc::defaults::DefaultValue("general/darkTitleBar").toBool()));
            theme.setMonoFont(general["monoFontFamily"].toString(hc::defaults::DefaultValue("general/monoFontFamily").toString()), general["monoFontPx"].toInt(hc::defaults::DefaultValue("general/monoFontPx").toInt()));
            app.setProperty("hc.productThemeMode", general["themeMode"].toString(hc::defaults::DefaultValue("general/themeMode").toString()));
        }
    }
    hc::ui::InputIndicatorSettings indicator(hc::defaults::ConfigDirectory(QCoreApplication::applicationDirPath()), hc::ui::InputIndicatorSettings::Compare);
    if (!parsed.error_.isEmpty()) { hc::ui::MessageDialog::warning(nullptr, "HyperCompare", parsed.error_); return 2; }
    hc::compare::GuiRequestServer server; const bool listening = server.Listen();
#ifdef HC_INSPECTOR_ENABLED
    hc::inspector::Install(&app);
#endif
    if (host)
    {
        if (!listening) return 2;
        QTimer::singleShot(15000, &app, [&] { if (QApplication::topLevelWidgets().isEmpty()) app.quit(); });
        return app.exec();
    }
    hc::compare::CompareWindow window(request); window.show(); app.exec();
    return request.wait_ ? window.ExitCode() : 0;
}
