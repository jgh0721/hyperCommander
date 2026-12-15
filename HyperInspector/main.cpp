#include "stdafx.h"
#include "window.hpp"

/// 모듈
#include "channel.hpp"

/// 고유 라이브러리
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/productFont.hpp"
#include "UniqueLibs/qtTranslation.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

int main(int Argc,char** Argv)
{
    QApplication App(Argc,Argv);
    App.setApplicationName("HyperInspector");
    if (!hc::inspector::AllowedProcess()) {
        QMessageBox::warning(nullptr,"HyperInspector",QObject::tr("일반 사용자 권한으로 실행하세요."));
        return 2;
    }
    hc::fonts::RegisterBundledFonts();
    hc::ui::InstallQtTranslation(App);
    auto& Theme=fm::style::ThemeManager::instance();
    Theme.setDesign(hc::theme::ProductDesign);
    Theme.install(App);
    QFile File(hc::defaults::SettingsFile(hc::defaults::ConfigDirectory(App.applicationDirPath())));
    {
        const auto Settings=File.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(File.readAll()).object() : QJsonObject();
        const auto General=Settings["general"].toObject();
        Theme.setColorScheme(hc::theme::ReadProductScheme(Settings["appearance"].toObject()["watercolorTheme"].toObject()));
        Theme.setDarkTitleBar(General["darkTitleBar"].toBool(hc::defaults::DefaultValue("general/darkTitleBar").toBool()));
        Theme.setMonoFont(General["monoFontFamily"].toString(hc::defaults::DefaultValue("general/monoFontFamily").toString()),
            General["monoFontPx"].toInt(hc::defaults::DefaultValue("general/monoFontPx").toInt()));
        const auto Mode=General["themeMode"].toString().toLower();
        using Scheme=fm::style::ThemeManager::Scheme;
        Theme.setScheme(Mode=="dark"?Scheme::Dark:Mode=="light"?Scheme::Light:Scheme::System);
        const auto Fonts=Settings["appearance"].toObject()["fonts"].toObject();
        QApplication::setFont(hc::theme::DisplayFont(Fonts,"dialog"));
        QApplication::setFont(hc::theme::DisplayFont(Fonts,"menu"),"QMenu");
        QApplication::setFont(hc::theme::DisplayFont(Fonts,"menu"),"QMenuBar");
    }
    hc::inspector::Window Inspector;
    if (!Inspector.Listen()) return 1;
    Inspector.show();
    return App.exec();
}
