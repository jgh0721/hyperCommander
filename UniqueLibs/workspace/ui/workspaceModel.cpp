#include "stdafx.h"
#include "workspaceModel.hpp"

/// 모듈

/// UIs
#include "workspaceMarks.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
namespace {
struct Named { const char* name_; Mark mark_; const char* title_; };
// 저장하는 이름이므로 바꾸지 않는다. 앞에 있는 것이 고르기 화면의 순서다.
constexpr Named Icons[] = {
    {"folder", Mark::Folder, QT_TRANSLATE_NOOP("hc::ui::workspace", "폴더")},
    {"git", Mark::Branch, QT_TRANSLATE_NOOP("hc::ui::workspace", "Git")},
    {"terminal", Mark::Terminal, QT_TRANSLATE_NOOP("hc::ui::workspace", "터미널")},
    {"document", Mark::Document, QT_TRANSLATE_NOOP("hc::ui::workspace", "문서")},
    {"picture", Mark::Image, QT_TRANSLATE_NOOP("hc::ui::workspace", "사진")},
    {"music", Mark::Music, QT_TRANSLATE_NOOP("hc::ui::workspace", "음악")},
    {"video", Mark::Video, QT_TRANSLATE_NOOP("hc::ui::workspace", "동영상")},
    {"server", Mark::Server, QT_TRANSLATE_NOOP("hc::ui::workspace", "서버")},
    {"link", Mark::Link, QT_TRANSLATE_NOOP("hc::ui::workspace", "연결")},
    {"list", Mark::List, QT_TRANSLATE_NOOP("hc::ui::workspace", "목록")},
    {"bolt", Mark::Bolt, QT_TRANSLATE_NOOP("hc::ui::workspace", "번개")},
    {"workspace", Mark::Workspace, QT_TRANSLATE_NOOP("hc::ui::workspace", "창")},
    {"book", Mark::Book, QT_TRANSLATE_NOOP("hc::ui::workspace", "책")},
};
const Named& Find(const QString& Name)
{
    for (const auto& Item : Icons)
        if (Name == QLatin1String(Item.name_)) return Item;
    return Icons[0];
}
}

QString CloseWindowTip(const QString& Name)
{
    return QCoreApplication::translate("hc::ui::workspace", "닫기 — ‘%1’ 워크스페이스도 닫습니다").arg(Name);
}

QStringList IconNames()
{
    QStringList Result;
    for (const auto& Item : Icons) Result.append(QString::fromLatin1(Item.name_));
    return Result;
}

QString IconTitle(const QString& Name) { return QCoreApplication::translate("hc::ui::workspace", Find(Name).title_); }

Mark MarkOf(const QString& IconName) { return Find(IconName).mark_; }

QIcon WorkspaceIcon(const QString& Name, const QWidget* On) { return MarkIcon(Find(Name).mark_, On); }
}
