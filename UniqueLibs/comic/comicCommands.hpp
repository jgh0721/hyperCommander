#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QString>

namespace hc::comic
{
    struct Command { const char* id_; const char* label_; };
    inline constexpr Command Commands[]{
        {"hc.comic.edit", QT_TRANSLATE_NOOP("ComicCommands", "ComicInfo.xml 만들기 · 편집…")},
        {"hc.comic.find", QT_TRANSLATE_NOOP("ComicCommands", "만화 정보 찾기…")},
        {"hc.comic.again", QT_TRANSLATE_NOOP("ComicCommands", "만화 정보 다시 가져오기…")},
        {"hc.comic.popup", QT_TRANSLATE_NOOP("ComicCommands", "만화 정보를 팝업에서 열기")},
        {"hc.comic.below", QT_TRANSLATE_NOOP("ComicCommands", "만화 정보를 패널 아래에서 열기")},
        {"hc.comic.opposite", QT_TRANSLATE_NOOP("ComicCommands", "만화 정보를 반대 패널에서 열기")},
        {"hc.comic.ridi", QT_TRANSLATE_NOOP("ComicCommands", "만화 정보를 리디북스에서 고르기…")},
        {"hc.comic.xml", QT_TRANSLATE_NOOP("ComicCommands", "ComicInfo.xml 보기")},
        {"hc.comic.remove", QT_TRANSLATE_NOOP("ComicCommands", "ComicInfo.xml 빼기…")},
        {"hc.comic.undo", QT_TRANSLATE_NOOP("ComicCommands", "만화 정보 저장 되돌리기…")},
        {"hc.comic.settings", QT_TRANSLATE_NOOP("ComicCommands", "만화 정보 설정…")},
    };
    inline QString CommandLabel(const Command& Item) { return QCoreApplication::translate("ComicCommands", Item.label_); }
}
