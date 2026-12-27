#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <Qt>

namespace hc::video
{
    // 패널, HyperViewer와 PIP가 같은 단축키 설정을 사용한다.
    struct ShortcutDefault
    {
        const char* id_;
        const char* label_;
        QKeyCombination key_;
    };

    inline constexpr ShortcutDefault ShortcutDefaults[] = {
        {"hc.video.playPause", QT_TRANSLATE_NOOP("VideoCommands", "재생 · 일시정지"), Qt::Key_Space},
        {"hc.video.seekBack", QT_TRANSLATE_NOOP("VideoCommands", "뒤로"), Qt::Key_Left},
        {"hc.video.seekForward", QT_TRANSLATE_NOOP("VideoCommands", "앞으로"), Qt::Key_Right},
        {"hc.video.seekBack30", QT_TRANSLATE_NOOP("VideoCommands", "30초 뒤로"), Qt::CTRL | Qt::Key_Left},
        {"hc.video.seekForward30", QT_TRANSLATE_NOOP("VideoCommands", "30초 앞으로"), Qt::CTRL | Qt::Key_Right},
        {"hc.video.previousFrame", QT_TRANSLATE_NOOP("VideoCommands", "이전 프레임"), Qt::Key_Comma},
        {"hc.video.nextFrame", QT_TRANSLATE_NOOP("VideoCommands", "다음 프레임"), Qt::Key_Period},
        {"hc.video.volumeUp", QT_TRANSLATE_NOOP("VideoCommands", "음량 높이기"), Qt::Key_Up},
        {"hc.video.volumeDown", QT_TRANSLATE_NOOP("VideoCommands", "음량 낮추기"), Qt::Key_Down},
        {"hc.video.mute", QT_TRANSLATE_NOOP("VideoCommands", "음소거"), Qt::Key_M},
        {"hc.video.previousChapter", QT_TRANSLATE_NOOP("VideoCommands", "이전 챕터"), Qt::CTRL | Qt::Key_PageUp},
        {"hc.video.nextChapter", QT_TRANSLATE_NOOP("VideoCommands", "다음 챕터"), Qt::CTRL | Qt::Key_PageDown},
        {"hc.video.previous", QT_TRANSLATE_NOOP("VideoCommands", "이전 영상"), Qt::Key_PageUp},
        {"hc.video.next", QT_TRANSLATE_NOOP("VideoCommands", "다음 영상"), Qt::Key_PageDown},
        {"hc.video.subtitle", QT_TRANSLATE_NOOP("VideoCommands", "자막 바꾸기"), Qt::Key_S},
        {"hc.video.subtitleEarlier", QT_TRANSLATE_NOOP("VideoCommands", "자막 0.5초 빠르게"), Qt::SHIFT | Qt::Key_Comma},
        {"hc.video.subtitleLater", QT_TRANSLATE_NOOP("VideoCommands", "자막 0.5초 느리게"), Qt::SHIFT | Qt::Key_Period},
        {"hc.video.audio", QT_TRANSLATE_NOOP("VideoCommands", "오디오 트랙 바꾸기"), Qt::Key_A},
        {"hc.video.slower", QT_TRANSLATE_NOOP("VideoCommands", "느리게"), Qt::Key_BracketLeft},
        {"hc.video.faster", QT_TRANSLATE_NOOP("VideoCommands", "빠르게"), Qt::Key_BracketRight},
        {"hc.video.normal", QT_TRANSLATE_NOOP("VideoCommands", "보통 속도"), Qt::Key_Backslash},
        {"hc.video.loop", QT_TRANSLATE_NOOP("VideoCommands", "A–B 구간 반복"), Qt::Key_B},
        {"hc.video.save", QT_TRANSLATE_NOOP("VideoCommands", "현재 장면 저장"), Qt::Key_C},
        {"hc.video.copy", QT_TRANSLATE_NOOP("VideoCommands", "현재 장면 복사"), Qt::CTRL | Qt::Key_C},
        {"hc.video.pip", QT_TRANSLATE_NOOP("VideoCommands", "PIP 창"), Qt::Key_P},
        {"hc.video.fullscreen", QT_TRANSLATE_NOOP("VideoCommands", "전체 화면"), Qt::Key_F11},
        {"hc.video.fullscreenAlt", QT_TRANSLATE_NOOP("VideoCommands", "전체 화면 전환"), Qt::ALT | Qt::Key_Return},
        {"hc.video.info", QT_TRANSLATE_NOOP("VideoCommands", "재생 정보"), Qt::Key_I},
        {"hc.video.start", QT_TRANSLATE_NOOP("VideoCommands", "처음부터"), Qt::Key_Home},
        {"hc.video.escape", QT_TRANSLATE_NOOP("VideoCommands", "전체 화면 끝내기 · PIP 닫기"), Qt::Key_Escape},
    };
}
