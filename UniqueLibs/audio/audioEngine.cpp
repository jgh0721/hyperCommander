#include "stdafx.h"
#include "audioEngine.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "UniqueLibs/media/mediaConversion.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAudioDevice>
#include <QAudioOutput>
#include <QCoreApplication>
#include <QDir>
#include <QLoggingCategory>
#include <QMediaDevices>
#include <QMediaMetaData>
#include <QMediaPlayer>
#include <QUrl>
#include <QtMultimedia/qtaudio.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::audio
{
    namespace
    {
        Q_LOGGING_CATEGORY( engineLog, "hc.audio.engine" )

        QString MetaText( const QMediaMetaData& Meta, QMediaMetaData::Key Key )
        {
            const auto Text = Meta.stringValue( Key ).trimmed();
            // FFmpeg 백엔드는 QMediaFormat에 없는 코덱을 "Unspecified"로 알린다(실측: aiff·amr·dts·mp2·wma·wv).
            return Text.compare( "Unspecified", Qt::CaseInsensitive ) == 0 ? QString() : Text;
        }

        class QtAudioEngine final : public IAudioEngine
        {
        public:
            bool IsAvailable() override { ensure(); return player_ && player_->isAvailable(); }
            QString UnavailableReason() const override { return unavailable_; }
            void Open( const QString& LocalPath, qint64 BeginMs, qint64 EndMs ) override
            {
                if( !IsAvailable() ) { emit sigFailed( ErrorKind::Unavailable, unavailable_ ); return; }
                ++sourceGeneration_;
                beginMs_ = BeginMs; endMs_ = EndMs;
                rangePending_ = beginMs_ > 0 || endMs_ >= 0;
                playWhenReady_ = false;
                ended_ = false; emit sigStateChanged( EngineState::Loading );
                player_->setSource( QUrl::fromLocalFile( LocalPath ) );
            }
            void Play() override
            {
                if( !player_ ) return;
                if( rangePending_ ) playWhenReady_ = true;
                else player_->play();
            }
            void Pause() override { if( player_ ) player_->pause(); }
            void Stop() override
            {
                if( !player_ ) return;
                ++sourceGeneration_;
                rangePending_ = false;
                // stop()만으로는 FFmpeg가 연 파일 핸들이 남는다(실측 S03). 소스를 비워야 놓는다.
                stopping_ = true; player_->stop(); player_->setSource( QUrl() ); stopping_ = false;
            }
            void Seek( qint64 PositionMs ) override
            {
                if( !player_ || !player_->isSeekable() || rangePending_ || ended_ ) return;
                auto Target = beginMs_ + std::max<qint64>( 0, PositionMs );
                if( endMs_ >= 0 ) Target = std::min( Target, endMs_ - 1 );
                player_->setPosition( Target );
            }
            void SetVolume( int Percent ) override
            {
                volume_ = std::clamp( Percent, 0, 100 );
                updateVolume();
            }
            void SetGain( double GainDb ) override { gainDb_ = GainDb; updateVolume(); }
            void SetMuted( bool Muted ) override { muted_ = Muted; if( output_ ) output_->setMuted( Muted ); }

        private:
            void updateVolume()
            {
                if( output_ ) output_->setVolume( float( PlaybackVolume( volume_, gainDb_ ).volume_ ) );
            }

            qint64 trackDuration( qint64 SourceDuration ) const
            {
                const auto End = endMs_ < 0 ? SourceDuration : SourceDuration > 0 ? std::min( endMs_, SourceDuration ) : endMs_;
                return End > beginMs_ ? End - beginMs_ : -1;
            }

            void prepareRange()
            {
                rangePending_ = false;
                const auto Duration = player_->duration();
                if( ( Duration > 0 && beginMs_ >= Duration ) || ( beginMs_ > 0 && !player_->isSeekable() ) )
                {
                    emit sigFailed( ErrorKind::Cue, QObject::tr( "CUE 트랙의 시작 위치로 이동할 수 없습니다." ) );
                    return;
                }
                if( beginMs_ > 0 ) player_->setPosition( beginMs_ );
                emit sigDurationChanged( trackDuration( Duration ) );
                if( playWhenReady_ ) player_->play();
            }

            void reportPosition( qint64 Position )
            {
                if( stopping_ || rangePending_ || ended_ ) return;
                const auto Relative = std::max<qint64>( 0, Position - beginMs_ );
                emit sigPositionChanged( endMs_ < 0 ? Relative : std::min( Relative, endMs_ - beginMs_ ) );
                if( endMs_ < 0 || Position < endMs_ || player_->playbackState() != QMediaPlayer::PlayingState ) return;
                ended_ = true;
                // 위치 신호 처리 중에 플레이어 소스를 교체하지 않는다. 곡이 바뀌면 예약 신호도 폐기한다.
                QMetaObject::invokeMethod( this, [ this, Generation = sourceGeneration_ ] {
                    if( Generation == sourceGeneration_ ) emit sigStateChanged( EngineState::Ended );
                }, Qt::QueuedConnection );
            }

            void ensure()
            {
                if( attempted_ ) return;
                attempted_ = true;
                if( !PreloadFfmpeg( &unavailable_ ) ) { qCWarning( engineLog ).noquote() << unavailable_; return; }
                player_ = new QMediaPlayer( this ); output_ = new QAudioOutput( this ); devices_ = new QMediaDevices( this );
                player_->setAudioOutput( output_ );
                SetVolume( volume_ ); SetMuted( muted_ );
                if( !player_->isAvailable() )
                {
                    // ffmpegmediaplugin.dll은 Media Foundation을 정적으로 쓴다. Media Feature Pack이 없는 N 에디션이 여기로 온다.
                    unavailable_ = QObject::tr( "이 Windows에는 미디어 기능이 없어 재생할 수 없습니다. Media Feature Pack을 설치하십시오." );
                    qCWarning( engineLog ).noquote() << "media backend unavailable";
                    return;
                }
                connect( devices_, &QMediaDevices::audioOutputsChanged, this, [ this ] {
                    // 시스템 기본 장치를 따른다(계획 D18).
                    output_->setDevice( QMediaDevices::defaultAudioOutput() );
                } );
                connect( player_, &QMediaPlayer::mediaStatusChanged, this, [ this ]( QMediaPlayer::MediaStatus Status ) {
                    if( stopping_ ) return;
                    if( Status == QMediaPlayer::LoadedMedia && rangePending_ ) prepareRange();
                    else if( Status == QMediaPlayer::EndOfMedia && !ended_ ) { ended_ = true; emit sigStateChanged( EngineState::Ended ); }
                    else if( Status == QMediaPlayer::InvalidMedia ) emit sigFailed( ErrorKind::Unsupported, player_->errorString() );
                } );
                connect( player_, &QMediaPlayer::playbackStateChanged, this, [ this ]( QMediaPlayer::PlaybackState State ) {
                    if( stopping_ ) return;
                    if( State == QMediaPlayer::PlayingState ) emit sigStateChanged( EngineState::Playing );
                    else if( State == QMediaPlayer::PausedState ) emit sigStateChanged( EngineState::Paused );
                } );
                connect( player_, &QMediaPlayer::errorOccurred, this, [ this ]( QMediaPlayer::Error Error, const QString& Text ) {
                    if( stopping_ || Error == QMediaPlayer::NoError ) return;
                    qCWarning( engineLog ).noquote() << "player error" << int( Error ) << Text;
                    emit sigFailed( Error == QMediaPlayer::FormatError ? ErrorKind::Unsupported : ErrorKind::Io, Text );
                } );
                connect( player_, &QMediaPlayer::positionChanged, this, &QtAudioEngine::reportPosition );
                connect( player_, &QMediaPlayer::durationChanged, this, [ this ]( qint64 Duration ) {
                    if( !stopping_ && !rangePending_ ) emit sigDurationChanged( trackDuration( Duration ) );
                } );
                connect( player_, &QMediaPlayer::metaDataChanged, this, [ this ] {
                    if( stopping_ ) return;
                    const auto Meta = player_->metaData();
                    AudioMetadata Value;
                    Value.title_ = MetaText( Meta, QMediaMetaData::Title );
                    Value.artist_ = MetaText( Meta, QMediaMetaData::ContributingArtist );
                    if( Value.artist_.isEmpty() ) Value.artist_ = MetaText( Meta, QMediaMetaData::AlbumArtist );
                    Value.album_ = MetaText( Meta, QMediaMetaData::AlbumTitle );
                    Value.codec_ = MetaText( Meta, QMediaMetaData::AudioCodec );
                    Value.bitRate_ = Meta.value( QMediaMetaData::AudioBitRate ).toInt();
                    Value.cover_ = Meta.value( QMediaMetaData::CoverArtImage ).value<QImage>();
                    if( Value.cover_.isNull() ) Value.cover_ = Meta.value( QMediaMetaData::ThumbnailImage ).value<QImage>();
                    emit sigMetadataChanged( Value );
                } );
            }

            QMediaPlayer*       player_ = nullptr;
            QAudioOutput*       output_ = nullptr;
            QMediaDevices*      devices_ = nullptr;
            QString             unavailable_;
            int                 volume_ = 70;
            double              gainDb_ = 0;
            bool                muted_ = false;
            bool                attempted_ = false;
            bool                stopping_ = false;
            bool                ended_ = false;
            bool                rangePending_ = false, playWhenReady_ = false;
            quint64             sourceGeneration_ = 0;
            qint64              beginMs_ = 0, endMs_ = -1;
        };
    }

    VolumeResult PlaybackVolume( int Percent, double GainDb )
    {
        const auto Linear = QtAudio::convertVolume( Percent / 100.0f, QtAudio::LogarithmicVolumeScale, QtAudio::LinearVolumeScale );
        return AppliedVolume( Linear, GainDb );
    }

    bool PreloadFfmpeg( QString* Error )
    {
        QString Failure;
        const bool Ready = hc::media::LoadRuntime(Failure);
        if (Error && !Ready) *Error = Failure;
        return Ready;
    }

    std::unique_ptr<IAudioEngine> MakeQtAudioEngine() { return std::make_unique<QtAudioEngine>(); }
}
