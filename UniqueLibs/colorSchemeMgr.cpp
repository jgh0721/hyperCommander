#include "stdafx.h"
#include "colorSchemeMgr.hpp"

#include "productTheme.hpp"
#include "productFont.hpp"
#include "settings/appSettings.hpp"
#include <fmstyle/ThemeManager.h>
#include <QStyleHints>

DECLARE_CMNLIBSV2_NAMESPACE

void CColorSchemeMgr::Refresh()
{
    const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    const auto Mode = General["themeMode"].toString();
    const bool Dark = Mode == "dark" || (Mode == "system" && qApp->styleHints()->colorScheme() == Qt::ColorScheme::Dark);
    current_ = ForMode(Dark);
}

TyColorScheme CColorSchemeMgr::ForMode(bool Dark) const
{
    using namespace fm::style;
    const auto Appearance = hc::settings::AppSettings().Read(hc::settings::Section::Appearance).toObject();
    auto Theme = hc::theme::ReadProductScheme(Appearance["watercolorTheme"].toObject());
    if (Theme.seeds.useSystemAccent) Theme.seeds.accent = ThemeManager::systemAccent();
    const auto Mode = Dark ? Variant::Dark : Variant::Light;
    const auto Colors = deriveTheme(Mode, Theme.seeds, Theme.overridesFor(hc::theme::ProductDesign, Mode), hc::theme::ProductDesign).colors;

    const auto Fonts = Appearance["fonts"].toObject();
    TyColorScheme Scheme;
    Scheme.IsDarkMode = Dark;
    const hc::theme::AreaFonts Roles(Fonts);
    Scheme.Menu_Font = Roles.menu_;
    Scheme.Dialog_Font = Roles.screen_;
    Scheme.FileList_Font = Roles.list_;
    Scheme.headerFont_ = Roles.header_;
    Scheme.captionFont_ = Roles.caption_;
    Scheme.captionBase_ = Roles.captionBase_;
    Scheme.otherColumnPx_ = Roles.otherPx_;
    Scheme.otherColumnFamily_ = Roles.otherFamily_;
    Scheme.codeFont_ = Roles.code_;
    Scheme.systemGridFont_ = Roles.grid_;
    Scheme.screenCode_ = Roles.screenCode_;
    Scheme.IsInverseCursor = Appearance["inverseCursor"].toBool();
    Scheme.IsInverseSelect = Appearance["inverseSelection"].toBool();
    Scheme.FileList_FGColor = Colors[Token::Fg];
    Scheme.FileList_BGColor = Colors[Token::Surface];
    return Scheme;
}
