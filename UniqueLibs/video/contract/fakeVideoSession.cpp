#include "stdafx.h"
#include "fakeVideoSession.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    FakeVideoSession::FakeVideoSession(QObject *Parent) : IVideoSession(Parent)
    {
        media_.durationMs_ = 504000;
        media_.size_ = {1280, 720};
        media_.fps_ = 25;
        timer_.setTimerType(Qt::PreciseTimer);
        timer_.setInterval(100);
        connect(&timer_, &QTimer::timeout, this, &FakeVideoSession::tick);
    }
    void FakeVideoSession::Submit(const Command &C)
    {
        QMetaObject::invokeMethod(this, [this, C] { apply(C); }, Qt::QueuedConnection);
    }
    void FakeVideoSession::Fail(const Failure &Error)
    {
        auto S = Snapshot();
        S.state_ = State::Failed;
        update(S);
        emit Failed(Error);
    }
    void FakeVideoSession::update(PlaybackSnapshot S)
    {
        S.subtitleEncoding_.clear();
        for (const auto &Track : Info().subtitles_)
            if (Track.id_ == S.subtitle_ && !Track.bitmap_)
                S.subtitleEncoding_ = encoding_;
        if (S.state_ == State::Playing)
        {
            if (!timer_.isActive())
            {
                S.playSequence_ = ++sequence_;
                clock_.start();
                timer_.start();
            }
        }
        else
            timer_.stop();
        publishSnapshot(S);
    }
    void FakeVideoSession::tick()
    {
        auto S = Snapshot();
        auto P = S.positionMs_ + qRound64(clock_.restart() * S.rate_);
        if (S.loopB_ >= 0 && P >= S.loopB_)
            P = S.loopA_;
        if (P >= Info().durationMs_ && Info().durationMs_ > 0)
        {
            if (S.endAction_ == EndAction::Repeat)
                P = 0;
            else
            {
                S.positionMs_ = Info().durationMs_;
                S.state_ = State::Ended;
                update(S);
                emit Ended();
                return;
            }
        }
        publishPosition(P, bufferedMs_ < 0 ? Info().durationMs_ : qMax(P, qMin(bufferedMs_, Info().durationMs_)));
    }
    void FakeVideoSession::apply(Command C)
    {
        auto S = Snapshot();
        switch (C.action_)
        {
        case Action::Retry:
            C.request_ = request_;
            C.request_.startMs_ = S.positionMs_;
            [[fallthrough]];
        case Action::Open:
            request_ = C.request_;
            S = {};
            S.rate_ = Snapshot().rate_;
            S.volume_ = Snapshot().volume_;
            S.audioDevice_ = Snapshot().audioDevice_;
            S.endAction_ = Snapshot().endAction_;
            S.muted_ = Snapshot().muted_ || request_.start_ == Start::MutedPlay;
            S.state_ = State::Opening;
            S.place_ = request_.purpose_ == Purpose::Viewer ? Place::Viewer : Place::Panel;
            update(S);
            if (failure_)
            {
                Fail(*failure_);
                return;
            }
            publishInfo(media_);
            S.hardware_ = request_.hardware_;
            S.positionMs_ =
                request_.startMs_ >= 0
                    ? qMin(request_.startMs_, media_.durationMs_)
                    : (request_.start_ == Start::Still ? media_.durationMs_ * request_.posterPercent_ / 100 : 0);
            S.state_ = request_.start_ == Start::Still ? State::Ready : State::Playing;
            S.bufferedMs_ = bufferedMs_ < 0 ? media_.durationMs_ : qMax(S.positionMs_, qMin(bufferedMs_, media_.durationMs_));
            for (const auto &T : std::as_const(media_.audio_))
                if (T.default_ || S.audio_ < 0)
                    S.audio_ = T.id_;
            for (const auto &T : std::as_const(media_.subtitles_))
                if (T.default_ && request_.autoSubtitle_)
                    S.subtitle_ = T.id_;
            break;
        case Action::Close:
        case Action::ReleaseFile:
            publishSurface({});
            publishInfo({});
            update({});
            emit FileReleased();
            return;
        case Action::Play:
            if (S.state_ == State::Ended)
                S.positionMs_ = 0;
            S.state_ = State::Playing;
            break;
        case Action::Pause:
            S.state_ = State::Paused;
            break;
        case Action::Toggle:
            apply({S.state_ == State::Playing ? Action::Pause : Action::Play});
            return;
        case Action::Stop:
            S.state_ = State::Ready;
            S.positionMs_ = 0;
            break;
        case Action::StepFrame:
            S.state_ = State::Paused;
            C.positionMs_ = qRound64(1000 * C.value_ / qMax(1., Info().fps_));
            [[fallthrough]];
        case Action::SeekBy:
            C.positionMs_ += S.positionMs_;
            [[fallthrough]];
        case Action::SeekTo:
            S.positionMs_ = qBound<qint64>(0, C.positionMs_, Info().durationMs_);
            break;
        case Action::SetRate:
            S.rate_ = C.rate_;
            break;
        case Action::SetVolume:
            S.volume_ = C.value_;
            break;
        case Action::SetAudioDevice:
            if (C.text_.size() > MaxAudioDeviceId || C.text_.contains(QChar::Null))
                return;
            S.audioDevice_ = C.text_;
            break;
        case Action::SetMuted:
            S.muted_ = C.enabled_;
            break;
        case Action::SelectAudio:
            S.audio_ = C.value_;
            break;
        case Action::SelectSubtitle:
            S.subtitle_ = C.value_;
            break;
        case Action::SelectSecondarySubtitle:
            S.secondary_ = C.value_;
            break;
        case Action::AddSubtitleFile: {
            auto M = Info();
            int Id = 0;
            for (const auto &T : std::as_const(M.subtitles_))
                Id = qMax(Id, T.id_ + 1);
            SubtitleTrack T;
            T.id_ = Id;
            T.path_ = C.text_;
            T.source_ = Source::Manual;
            T.title_ = QFileInfo(C.text_).fileName();
            M.subtitles_.append(T);
            if (!C.value_)
                S.subtitle_ = Id;
            publishInfo(M);
            break;
        }
        case Action::SetSubtitleDelay:
            S.subtitleDelayMs_ = C.positionMs_;
            break;
        case Action::SetAudioDelay:
            S.audioDelayMs_ = C.positionMs_;
            break;
        case Action::SetLoop:
            S.loopA_ = C.positionMs_;
            S.loopB_ = C.endMs_;
            break;
        case Action::SetAspect:
            S.aspect_ = C.aspect_;
            break;
        case Action::SetRotation:
            S.rotation_ = C.value_;
            break;
        case Action::SetFit:
            S.fit_ = C.fit_;
            break;
        case Action::SetPlace:
            S.place_ = C.place_;
            break;
        case Action::SetEndAction:
            S.endAction_ = C.endAction_;
            break;
        case Action::RequestThumbnail:
            emit ThumbnailReady(C.token_, C.positionMs_,
                                thumbnail_.isNull() ? QImage() : thumbnail_.scaled(C.size_, Qt::KeepAspectRatio));
            return;
        case Action::CaptureScene:
            emit SceneReady(C.token_, scene_);
            return;
        default:
            return;
        }
        update(S);
    }
} // namespace hc::video
