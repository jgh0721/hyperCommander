#pragma once
#include <QJsonObject>
#include <QSize>
#include <QString>
#include <QList>
#include <memory>

namespace hc::video
{
    // All times are signed milliseconds on the media timeline, all sizes physical pixels.
    // Track IDs are stable for one Open and unique within a kind. -1 means off/unset.
    enum class Purpose
    {
        QuickPreview,
        Viewer
    };
    enum class Start
    {
        Still,
        MutedPlay,
        Play
    };
    enum class State
    {
        Idle,
        Opening,
        Ready,
        Playing,
        Paused,
        Buffering,
        Ended,
        Failed
    };
    enum class Transfer
    {
        SDR,
        PQ,
        HLG
    };
    enum class Source
    {
        Embedded,
        Sidecar,
        Manual
    };
    enum class Place
    {
        Panel,
        Viewer,
        Fullscreen,
        Pip
    };
    enum class SeekMode
    {
        Exact,
        Fast
    };
    enum class EndAction
    {
        Stop,
        Repeat,
        Next
    };
    enum class Aspect
    {
        Auto,
        Ratio16x9,
        Ratio4x3,
        Ratio21x9,
        Stretch
    };
    enum class Fit
    {
        Window,
        Original
    };
    enum class NoticeKind
    {
        Network,
        Cpu,
        NoAudio
    };
    enum class FailureKind
    {
        Protected,
        Incomplete,
        Unsupported,
        Unreadable,
        Crashed,
        MissingFfmpeg
    };
    enum class Action
    {
        Open,
        Close,
        Play,
        Pause,
        Toggle,
        Stop,
        SeekTo,
        SeekBy,
        StepFrame,
        SetRate,
        SetVolume,
        SetMuted,
        SelectAudio,
        SelectSubtitle,
        SelectSecondarySubtitle,
        AddSubtitleFile,
        SetSubtitleDelay,
        SetAudioDelay,
        SetLoop,
        SetAspect,
        SetRotation,
        SetFit,
        SetSubtitleStyle,
        SetEndAction,
        ShowOsd,
        RequestThumbnail,
        CaptureScene,
        SetViewport,
        SetPlace,
        Retry,
        ReleaseFile,
        SetAudioDevice,
        SetOverlayControls
    };

    struct OpenRequest
    {
        QString path_, displayName_, itemKey_;
        Purpose purpose_ = Purpose::QuickPreview;
        Start start_ = Start::Still;
        int posterPercent_ = 10;
        bool resume_ = true, hardware_ = true, temporary_ = false;
        qint64 startMs_ = -1; // explicit seek (including crash retry) takes priority over poster/resume
        QString subtitleLanguages_ = "ko,en", audioLanguage_;
        bool autoSubtitle_ = true;
    };

    struct AudioTrack
    {
        int id_ = 0;
        QString language_, codec_, channels_, title_;
        bool default_ = false;
    };
    struct SubtitleTrack
    {
        int id_ = 0;
        QString language_, format_, title_, path_;
        bool bitmap_ = false, default_ = false, forced_ = false;
        Source source_ = Source::Embedded;
    };
    struct Chapter
    {
        qint64 startMs_ = 0;
        QString title_;
    };
    struct MediaInfo
    {
        qint64 durationMs_ = 0; // 0 = unknown
        QSize size_{0, 0};
        double aspect_ = 0, fps_ = 0;
        int rotation_ = 0, bitDepth_ = 0;
        QString codec_, container_;
        Transfer transfer_ = Transfer::SDR;
        bool interlaced_ = false;
        qint64 bitRate_ = 0; // bits/s
        QList<AudioTrack> audio_;
        QList<SubtitleTrack> subtitles_;
        QList<Chapter> chapters_;
    };
    struct SubtitleStyle
    {
        QString font_, color_ = "#ffffff", background_ = "#00000000", encoding_ = "auto";
        bool bold_ = true, assNative_ = true;
        // Retain the wire scale (56 = 100%). Round only at the destination resolution.
        double size_ = 56, bottom_ = 64.8;
        int outline_ = 3; // pixels at 1080p
    };
    struct PlaybackSnapshot
    {
        State state_ = State::Idle;
        qint64 positionMs_ = 0, bufferedMs_ = 0;
        double rate_ = 1;
        int volume_ = 70;
        bool muted_ = false;
        int audio_ = -1, subtitle_ = -1, secondary_ = -1;
        qint64 subtitleDelayMs_ = 0, audioDelayMs_ = 0; // positive delays output
        qint64 loopA_ = -1, loopB_ = -1;
        Aspect aspect_ = Aspect::Auto;
        int rotation_ = 0; // user override in clockwise degrees
        Fit fit_ = Fit::Window;
        bool hardware_ = false;
        QString cpuReason_;
        qint64 dropped_ = 0, playSequence_ = 0;
        EndAction endAction_ = EndAction::Stop;
        Place place_ = Place::Panel;
        QString audioDevice_; // selected endpoint ID, empty follows the default render endpoint
        QString subtitleEncoding_;
    };
    // One notice per kind is shown at a time. active_ = false withdraws it (the network or the
    // audio device came back). A new Open or Close withdraws all of them without a message.
    struct Notice
    {
        NoticeKind kind_ = NoticeKind::Network;
        QString detail_;
        int seconds_ = 0, attempt_ = 0, total_ = 0;
        bool active_ = true;
    };
    struct Failure
    {
        FailureKind kind_ = FailureKind::Unreadable;
        QString detail_;
    };

    // Argument mapping is defined once by IVideoSession's typed methods. Only arguments
    // of the selected action are serialized. token_ is echoed in image replies.
    struct Command
    {
        Action action_ = Action::Close;
        OpenRequest request_;
        SubtitleStyle style_;
        qint64 positionMs_ = 0, endMs_ = -1, token_ = 0;
        int value_ = 0;
        double rate_ = 1, dpr_ = 1;
        bool enabled_ = false;
        QString text_;
        QSize size_{0, 0};
        SeekMode seekMode_ = SeekMode::Exact;
        Aspect aspect_ = Aspect::Auto;
        Fit fit_ = Fit::Window;
        EndAction endAction_ = EndAction::Stop;
        Place place_ = Place::Panel;
    };

    // Process-local HANDLE. Wrap it once with a CloseHandle deleter, never close get().
    // A copy keeps the surface alive while changing HWND. Null detaches the visual.
    using Surface = std::shared_ptr<void>;
    constexpr qint64 MaxTimeMs = 365LL * 86400000;
    constexpr int MaxAudioDeviceId = 1024;
    bool IsMediaPath(const QString &Path);
    QJsonObject ToJson(const OpenRequest &Value);
    bool FromJson(const QJsonObject &Json, OpenRequest &Value);
    QJsonObject ToJson(const MediaInfo &Value);
    bool FromJson(const QJsonObject &Json, MediaInfo &Value);
    QJsonObject ToJson(const SubtitleStyle &Value);
    bool FromJson(const QJsonObject &Json, SubtitleStyle &Value);
    QJsonObject ToJson(const PlaybackSnapshot &Value);
    bool FromJson(const QJsonObject &Json, PlaybackSnapshot &Value);
    QJsonObject ToJson(const Notice &Value);
    bool FromJson(const QJsonObject &Json, Notice &Value);
    QJsonObject ToJson(const Failure &Value);
    bool FromJson(const QJsonObject &Json, Failure &Value);
    QJsonObject ToJson(const Command &Value);
    bool FromJson(const QJsonObject &Json, Command &Value);
} // namespace hc::video
