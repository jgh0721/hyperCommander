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

namespace hc::recycle
{
    struct Command { const char* id_; const char* label_; };
    inline constexpr Command Commands[]{
        {"hc.recycle.restore", QT_TRANSLATE_NOOP("RecycleCommands", "복원")},
        {"hc.recycle.restoreTo", QT_TRANSLATE_NOOP("RecycleCommands", "다른 위치로 복원…")},
        {"hc.recycle.restoreAll", QT_TRANSLATE_NOOP("RecycleCommands", "모두 복원…")},
        {"hc.recycle.restoreFolder", QT_TRANSLATE_NOOP("RecycleCommands", "지운 폴더 전체 복원")},
        {"hc.recycle.empty", QT_TRANSLATE_NOOP("RecycleCommands", "휴지통 비우기…")},
        {"hc.recycle.openOriginal", QT_TRANSLATE_NOOP("RecycleCommands", "원래 위치 열기")},
        {"hc.recycle.open", QT_TRANSLATE_NOOP("RecycleCommands", "이 드라이브의 휴지통 열기")},
        {"hc.recycle.openAll", QT_TRANSLATE_NOOP("RecycleCommands", "모든 드라이브의 휴지통 열기")},
        {"hc.recycle.others", QT_TRANSLATE_NOOP("RecycleCommands", "다른 사용자의 휴지통 열기")},
        {"hc.recycle.raw", QT_TRANSLATE_NOOP("RecycleCommands", "휴지통을 실제 파일 구조로 보기")},
    };
    inline QString CommandLabel(const Command& Item) { return QCoreApplication::translate("RecycleCommands", Item.label_); }
}
