#include "stdafx.h"
#include "videoTypes.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonArray>
#include <QDir>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    bool IsMediaPath(const QString &Path)
    {
        auto P = QDir::fromNativeSeparators(Path);
        if (P.isEmpty() || P.size() > 32767 || P.contains(QChar::Null))
            return false;
        if (P.startsWith("//?/UNC/", Qt::CaseInsensitive))
            P = "//" + P.mid(8);
        else if (P.startsWith("//?/"))
            P.remove(0, 4);
        if (P.startsWith("//"))
        {
            auto Host = P.section('/', 2, 2);
            return !Host.isEmpty() && Host != "." && Host != "?" && !P.section('/', 3, 3).isEmpty() &&
                   P.section('/', 3, 3).compare("pipe", Qt::CaseInsensitive) != 0 && !P.contains(':');
        }
        return P.size() > 3 && P[0].isLetter() && P.mid(1, 2) == ":/" && !P.mid(2).contains(':');
    }
    namespace
    {
        bool loop(qint64 A, qint64 B)
        {
            return B == -1 || (A >= 0 && B > A);
        }

        // A single field list governs both encoding and bounded decoding. Never
        // assign partially decoded objects, or narrow an integer before checking it.
        template <class Visitor> bool fields(Visitor &F, AudioTrack &V);
        template <class Visitor> bool fields(Visitor &F, SubtitleTrack &V);
        template <class Visitor> bool fields(Visitor &F, Chapter &V);
        struct Writer
        {
            QJsonObject json_;
            template <class T, class... Args> bool operator()(const char *Key, T &Value, Args...)
            {
                if constexpr (std::is_enum_v<T>)
                    json_.insert(Key, int(Value));
                else if constexpr (std::is_same_v<T, QSize>)
                    json_.insert(Key, QJsonArray{Value.width(), Value.height()});
                else if constexpr (std::is_same_v<T, OpenRequest> || std::is_same_v<T, SubtitleStyle>)
                    json_.insert(Key, ToJson(Value));
                else if constexpr (sizeof...(Args) == 1)
                {
                    QJsonArray Items;
                    for (auto &Item : Value)
                    {
                        Writer W;
                        fields(W, Item);
                        Items.append(W.json_);
                    }
                    json_.insert(Key, Items);
                }
                else
                    json_.insert(Key, Value);
                return true;
            }
        };
        struct Reader
        {
            QJsonObject json_;
            bool operator()(const char *K, bool &V)
            {
                auto J = json_.value(K);
                V = J.toBool();
                return J.isBool();
            }
            bool operator()(const char *K, QString &V)
            {
                auto J = json_.value(K);
                V = J.toString();
                return J.isString() &&
                       V.size() <=
                           ((!strcmp(K, "path") || !strcmp(K, "text") || !strcmp(K, "itemKey")) ? 32767 : 4096) &&
                       !V.contains(QChar::Null);
            }
            bool operator()(const char *K, QSize &V)
            {
                auto A = json_.value(K).toArray();
                if (A.size() != 2)
                    return false;
                auto W = A[0].toInt(-1), H = A[1].toInt(-1);
                V = QSize(W, H);
                return W >= 0 && H >= 0 && W <= 32768 && H <= 32768 && ((!W) == (!H));
            }
            template <class T> bool operator()(const char *K, T &V) { return FromJson(json_.value(K).toObject(), V); }
            template <class T>
            bool operator()(const char *K, T &V, T Max)
                requires std::is_enum_v<T>
            {
                int N = json_.value(K).toInt(-1);
                if (N < 0 || N > int(Max))
                    return false;
                V = T(N);
                return true;
            }
            template <class T>
            bool operator()(const char *K, T &V, qint64 Min, qint64 Max)
                requires std::is_integral_v<T>
            {
                auto N = json_.value(K).toInteger(INT64_MIN);
                if (N < Min || N > Max)
                    return false;
                V = T(N);
                return true;
            }
            bool operator()(const char *K, double &V, double Min, double Max)
            {
                V = json_.value(K).toDouble(-1);
                return V >= Min && V <= Max;
            }
            template <class T> bool operator()(const char *K, QList<T> &V, int Max)
            {
                auto J = json_.value(K);
                auto A = J.toArray();
                if (!J.isArray() || A.size() > Max)
                    return false;
                for (auto Item : A)
                {
                    Reader R{Item.toObject()};
                    T Row;
                    if (!fields(R, Row))
                        return false;
                    V.append(Row);
                }
                return true;
            }
        };
        template <class Visitor> bool fields(Visitor &F, OpenRequest &V)
        {
            return F("path", V.path_) && F("displayName", V.displayName_) && F("itemKey", V.itemKey_) &&
                   F("purpose", V.purpose_, Purpose::Viewer) && F("start", V.start_, Start::Play) &&
                   F("posterPercent", V.posterPercent_, 0, 100) && F("resume", V.resume_) &&
                   F("hardware", V.hardware_) && F("temporary", V.temporary_) &&
                   F("startMs", V.startMs_, -1, MaxTimeMs) && F("subtitleLanguages", V.subtitleLanguages_) &&
                   F("audioLanguage", V.audioLanguage_) && F("autoSubtitle", V.autoSubtitle_) && (IsMediaPath(V.path_));
        }
        template <class Visitor> bool fields(Visitor &F, AudioTrack &V)
        {
            return F("id", V.id_, 0, 65535) && F("language", V.language_) && F("codec", V.codec_) &&
                   F("channels", V.channels_) && F("title", V.title_) && F("default", V.default_);
        }
        template <class Visitor> bool fields(Visitor &F, SubtitleTrack &V)
        {
            return F("id", V.id_, 0, 65535) && F("language", V.language_) && F("format", V.format_) &&
                   F("title", V.title_) && F("path", V.path_) && F("bitmap", V.bitmap_) && F("default", V.default_) &&
                   F("forced", V.forced_) && F("source", V.source_, Source::Manual) &&
                   (V.path_.isEmpty() || IsMediaPath(V.path_));
        }
        template <class Visitor> bool fields(Visitor &F, Chapter &V)
        {
            return F("startMs", V.startMs_, 0, MaxTimeMs) && F("title", V.title_);
        }
        template <class Visitor> bool fields(Visitor &F, MediaInfo &V)
        {
            return F("durationMs", V.durationMs_, 0, MaxTimeMs) && F("size", V.size_) &&
                   F("aspect", V.aspect_, 0, 1000) && F("fps", V.fps_, 0, 10000) &&
                   F("rotation", V.rotation_, 0, 270) && F("bitDepth", V.bitDepth_, 0, 64) && F("codec", V.codec_) &&
                   F("container", V.container_) && F("transfer", V.transfer_, Transfer::HLG) &&
                   F("interlaced", V.interlaced_) && F("bitRate", V.bitRate_, 0, INT64_MAX) &&
                   F("audio", V.audio_, 256) && F("subtitles", V.subtitles_, 256) && F("chapters", V.chapters_, 4096) &&
                   (V.rotation_ % 90 == 0);
        }
        template <class Visitor> bool fields(Visitor &F, SubtitleStyle &V)
        {
            return F("font", V.font_) && F("color", V.color_) && F("background", V.background_) &&
                   F("encoding", V.encoding_) && F("bold", V.bold_) && F("assNative", V.assNative_) &&
                   F("size", V.size_, 1, 512) && F("bottom", V.bottom_, 0, 4096) && F("outline", V.outline_, 0, 64);
        }
        template <class Visitor> bool fields(Visitor &F, PlaybackSnapshot &V)
        {
            return F("state", V.state_, State::Failed) && F("positionMs", V.positionMs_, 0, MaxTimeMs) &&
                   F("bufferedMs", V.bufferedMs_, 0, MaxTimeMs) && F("rate", V.rate_, 0.5, 2) &&
                   F("volume", V.volume_, 0, 200) && F("muted", V.muted_) && F("audio", V.audio_, -1, 65535) &&
                   F("subtitle", V.subtitle_, -1, 65535) && F("secondary", V.secondary_, -1, 65535) &&
                   F("subtitleDelayMs", V.subtitleDelayMs_, -MaxTimeMs, MaxTimeMs) &&
                   F("audioDelayMs", V.audioDelayMs_, -MaxTimeMs, MaxTimeMs) && F("loopA", V.loopA_, -1, MaxTimeMs) &&
                   F("loopB", V.loopB_, -1, MaxTimeMs) && F("aspect", V.aspect_, Aspect::Stretch) &&
                   F("rotation", V.rotation_, 0, 270) && F("fit", V.fit_, Fit::Original) &&
                   F("hardware", V.hardware_) && F("cpuReason", V.cpuReason_) &&
                   F("dropped", V.dropped_, 0, INT64_MAX) && F("playSequence", V.playSequence_, 0, INT64_MAX) &&
                   F("endAction", V.endAction_, EndAction::Next) && F("audioDevice", V.audioDevice_) &&
                   V.audioDevice_.size() <= MaxAudioDeviceId && F("subtitleEncoding", V.subtitleEncoding_) &&
                   F("place", V.place_, Place::Pip) && (V.rotation_ % 90 == 0 && loop(V.loopA_, V.loopB_));
        }
        template <class Visitor> bool fields(Visitor &F, Notice &V)
        {
            return F("kind", V.kind_, NoticeKind::NoAudio) && F("detail", V.detail_) &&
                   F("seconds", V.seconds_, 0, 86400) && F("attempt", V.attempt_, 0, 100) &&
                   F("total", V.total_, 0, 100) && F("active", V.active_) && (V.attempt_ <= V.total_);
        }
        template <class Visitor> bool fields(Visitor &F, Failure &V)
        {
            return F("kind", V.kind_, FailureKind::MissingFfmpeg) && F("detail", V.detail_);
        }
        template <class Visitor> bool fields(Visitor &F, Command &V)
        {
            if (!F("action", V.action_, Action::SetOverlayControls))
                return false;
            switch (V.action_)
            {
            case Action::Open:
                return F("request", V.request_);
            case Action::Close:
                return true;
            case Action::Play:
                return true;
            case Action::Pause:
                return true;
            case Action::Toggle:
                return true;
            case Action::Stop:
                return true;
            case Action::SeekTo:
                return F("positionMs", V.positionMs_, 0, MaxTimeMs) && F("seekMode", V.seekMode_, SeekMode::Fast);
            case Action::SeekBy:
                return F("positionMs", V.positionMs_, -MaxTimeMs, MaxTimeMs) &&
                       F("seekMode", V.seekMode_, SeekMode::Fast);
            case Action::StepFrame:
                return F("value", V.value_, -1, 1) && V.value_ != 0;
            case Action::SetRate:
                return F("rate", V.rate_, .5, 2);
            case Action::SetVolume:
                return F("value", V.value_, 0, 200);
            case Action::SetAudioDevice:
                return F("text", V.text_) && V.text_.size() <= MaxAudioDeviceId;
            case Action::SetMuted:
            case Action::SetOverlayControls:
                return F("enabled", V.enabled_);
            case Action::SelectAudio:
                return F("value", V.value_, -1, 65535);
            case Action::SelectSubtitle:
                return F("value", V.value_, -1, 65535);
            case Action::SelectSecondarySubtitle:
                return F("value", V.value_, -1, 65535);
            case Action::AddSubtitleFile:
                return F("text", V.text_) && IsMediaPath(V.text_) && F("value", V.value_, 0, 1);
            case Action::SetSubtitleDelay:
                return F("positionMs", V.positionMs_, -MaxTimeMs, MaxTimeMs);
            case Action::SetAudioDelay:
                return F("positionMs", V.positionMs_, -MaxTimeMs, MaxTimeMs);
            case Action::SetLoop:
                return F("positionMs", V.positionMs_, -1, MaxTimeMs) && F("endMs", V.endMs_, -1, MaxTimeMs) &&
                       loop(V.positionMs_, V.endMs_);
            case Action::SetAspect:
                return F("aspect", V.aspect_, Aspect::Stretch);
            case Action::SetRotation:
                return F("value", V.value_, 0, 270) && V.value_ % 90 == 0;
            case Action::SetFit:
                return F("fit", V.fit_, Fit::Original);
            case Action::SetSubtitleStyle:
                return F("style", V.style_);
            case Action::SetEndAction:
                return F("endAction", V.endAction_, EndAction::Next);
            case Action::ShowOsd:
                return F("text", V.text_) && F("value", V.value_, 1, 60000);
            case Action::RequestThumbnail:
                return F("positionMs", V.positionMs_, 0, MaxTimeMs) && F("size", V.size_) &&
                       F("token", V.token_, 0, INT64_MAX) && !V.size_.isEmpty() && V.size_.width() <= 2048 &&
                       V.size_.height() <= 2048;
            case Action::CaptureScene:
                return F("enabled", V.enabled_) && F("token", V.token_, 0, INT64_MAX);
            case Action::SetViewport:
                return F("size", V.size_) && F("dpr", V.dpr_, .25, 16);
            case Action::SetPlace:
                return F("place", V.place_, Place::Pip);
            case Action::Retry:
                return true;
            case Action::ReleaseFile:
                return true;
            }
            return false;
        }
        template <class T> QJsonObject encode(T Value)
        {
            Writer F;
            fields(F, Value);
            return F.json_;
        }
        template <class T> bool decode(const QJsonObject &J, T &Out)
        {
            Reader F{J};
            T Value;
            if (!fields(F, Value))
                return false;
            Out = std::move(Value);
            return true;
        }
    } // namespace
    QJsonObject ToJson(const OpenRequest &Value)
    {
        return encode(Value);
    }
    bool FromJson(const QJsonObject &Json, OpenRequest &Value)
    {
        return decode(Json, Value);
    }
    QJsonObject ToJson(const MediaInfo &Value)
    {
        return encode(Value);
    }
    bool FromJson(const QJsonObject &Json, MediaInfo &Value)
    {
        return decode(Json, Value);
    }
    QJsonObject ToJson(const SubtitleStyle &Value)
    {
        return encode(Value);
    }
    bool FromJson(const QJsonObject &Json, SubtitleStyle &Value)
    {
        return decode(Json, Value);
    }
    QJsonObject ToJson(const PlaybackSnapshot &Value)
    {
        if (Value.audioDevice_.size() > MaxAudioDeviceId || Value.audioDevice_.contains(QChar::Null))
            return {};
        return encode(Value);
    }
    bool FromJson(const QJsonObject &Json, PlaybackSnapshot &Value)
    {
        return decode(Json, Value);
    }
    QJsonObject ToJson(const Notice &Value)
    {
        return encode(Value);
    }
    bool FromJson(const QJsonObject &Json, Notice &Value)
    {
        return decode(Json, Value);
    }
    QJsonObject ToJson(const Failure &Value)
    {
        return encode(Value);
    }
    bool FromJson(const QJsonObject &Json, Failure &Value)
    {
        return decode(Json, Value);
    }
    QJsonObject ToJson(const Command &Value)
    {
        if (Value.action_ == Action::SetAudioDevice &&
            (Value.text_.size() > MaxAudioDeviceId || Value.text_.contains(QChar::Null)))
            return {};
        return encode(Value);
    }
    bool FromJson(const QJsonObject &Json, Command &Value)
    {
        return decode(Json, Value);
    }
} // namespace hc::video
