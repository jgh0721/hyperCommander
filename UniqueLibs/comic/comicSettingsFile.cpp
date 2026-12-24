#include "stdafx.h"
#include "comicSettings.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicSettingsFile, "hc.comic.settingsFile")

// The settings file of the program. Apart from the values, which the tests use without it.
namespace hc::comic
{
    ComicSettings ComicSettings::Load()
    {
        const auto Out = From(settings::AppSettings().Read(settings::Section::General).toObject().value("comic").toObject());
        UseNameRules(Out.names_); return Out;
    }
    void ComicSettings::Save() const
    {
        auto& File = settings::AppSettings();
        auto General = File.Read(settings::Section::General).toObject();
        General["comic"] = To(); UseNameRules(names_);
        File.Put(settings::Section::General, General);
    }
    QString HistoryFolder() { return QDir(settings::Paths().directory_).filePath("comic/history"); }
}
