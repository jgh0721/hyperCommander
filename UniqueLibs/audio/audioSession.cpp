#include "stdafx.h"
#include "audioSession.hpp"
#include "UniqueLibs/productDefaults.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "loudnessStore.hpp"
#include "UniqueLibs/nativeMaterializer.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/media/cueSheet.hpp"

/// 공통 라이브러리
#include "commonLibs/storage/materializedContent.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtConcurrent/QtConcurrentRun>
#include <QDir>
#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QSemaphore>
#include <QScopeGuard>
#include <QThread>
#include <QTimeZone>
#include <atomic>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::audio
{
    namespace
    {
        Q_LOGGING_CATEGORY( sessionLog, "hc.audio.session" )

        constexpr int QuickWaitMs = 1000;
        constexpr int StartLimitMs = 2000;
        constexpr int RampMs = 3000;
        constexpr int PrefetchDelayMs = 2000;
        constexpr int ReleaseLimitMs = 2000;

        // 실체화 결과. QFuture가 기본 생성·복사할 수 있도록 Result를 풀어 담는다.
        struct Resolved
        {
            std::shared_ptr<hc::storage::IMaterializedFileLease> lease_;
            QString error_;
            bool cancelled_ = false;
        };

        struct CueAlbum
        {
            std::vector<AudioTrack> tracks_;
            QString error_;
        };

        qint64 CueMilliseconds( qint64 Frames ) { return Frames < 0 ? -1 : ( Frames * 1000 + 37 ) / 75; }

        QString TemporaryBase() { return QDir( QDir::tempPath() ).filePath( "hc-audio-preview" ); }

        QString NativeKey( const QString& Path ) { return QDir::toNativeSeparators( QDir::cleanPath( Path ) ).toLower(); }

        void LogCleanup( const char* Stage, const hc::storage::MaterializationCleanup& Report )
        {
            if( !Report.removed_ && !Report.busy_ && Report.errors_.empty() ) return;
            qCInfo( sessionLog ).noquote() << Stage << "removed" << Report.removed_ << "busy" << Report.busy_ << "errors" << Report.errors_.size();
            // 모르는 항목이 든 임대는 지우지 않고 경로만 남긴다(unexpected-lease-entry).
            for( const auto& Error : Report.errors_ )
                qCWarning( sessionLog ).noquote() << Stage << QString::fromStdString( Error.code_ ) << QString::fromStdString( Error.userAction_ );
        }
    }

    // 창이 먼저 닫혀도 작업 스레드는 복사한 입력과 임대만 사용한다.
    class GainProbe final : public QThread
    {
        Q_OBJECT
    public:
        AudioTrack track_;
        QString path_;
        QStringList neighbors_;
        NormalizeSettings settings_;
        AudioSession::Meter measure_;
        bool prefetch_ = false, shuffle_ = false, updating_ = false;
        std::shared_ptr<void> reading_;
        std::shared_ptr<hc::storage::IMaterializedFileLease> lease_;
        std::vector<std::shared_ptr<void>> neighborLeases_;
        std::stop_source stop_, neighborStop_;
        std::atomic_bool checkingNeighbors_ = true;
        QSemaphore neighborsClosed_;

        void Cancel()
        {
            stop_.request_stop();
            neighborStop_.request_stop();
        }

    signals:
        void sigPartial( hc::audio::GainDecision Decision );
        void sigResult( hc::audio::GainDecision Decision, bool Interim );

    private:
        void run() override
        {
            resolve();
            closeNeighbors();
            reading_.reset();
            lease_.reset();
        }

        void closeNeighbors()
        {
            if( !checkingNeighbors_ ) return;
            neighborLeases_.clear();
            checkingNeighbors_ = false;
            neighborsClosed_.release();
        }

        GainDecision readTags()
        {
            auto Tags = ReadGainTags( path_, stop_.get_token() );
            if( track_.cue_ )
            {
                Tags.track_.reset();
                if( settings_.scope_ == NormalizeScope::Track ) Tags.album_.reset();
            }
            auto Decision = TagGain( settings_.target_, settings_.scope_, Tags, shuffle_ );
            if( Tags.album_ && !shuffle_ && settings_.scope_ == NormalizeScope::Auto )
            {
                for( const auto& Other : neighbors_ )
                {
                    if( neighborStop_.stop_requested() ) break;
                    const auto Album = Other == path_ ? Tags.album_ : ReadGainTags( Other, neighborStop_.get_token() ).album_;
                    Decision = TagGain( settings_.target_, settings_.scope_, Tags, false, Album );
                    if( Decision.source_ == GainSource::TagAlbum ) break;
                }
            }
            return Decision;
        }

        void resolve()
        {
            const auto Stop = stop_.get_token();
            if( Stop.stop_requested() ) return;
            const auto Key = track_.localPath_.isEmpty() ? track_.path_ : path_;
            const bool Network = track_.network_ || storage::native::NetworkLocation( { storage::LocatorKind::Local, Key.toStdString() } );
            // 취소된 곡의 동기 읽기가 아직 돌아오지 않았을 때에도 네트워크를 겹쳐 읽지 않는다.
            static QSemaphore NetworkSlot( 1 );
            if( Network )
                while( !NetworkSlot.tryAcquire( 1, 25 ) )
                    if( Stop.stop_requested() ) return;
            const auto Release = qScopeGuard( [Network] { if( Network ) NetworkSlot.release(); } );
            if( Stop.stop_requested() ) return;
            const bool Skip = Network && !settings_.network_;
            if( Skip || settings_.method_ != NormalizeMethod::Measure )
            {
                if( Skip && prefetch_ ) return;
                auto Decision = readTags();
                if( Decision.source_ != GainSource::NoTag || Skip || settings_.method_ == NormalizeMethod::TagOnly )
                {
                    if( Skip && Decision.source_ == GainSource::NoTag ) Decision.source_ = GainSource::NetworkSkipped;
                    emit sigResult( Decision, false );
                    return;
                }
            }
            closeNeighbors();
            if( Stop.stop_requested() ) return;

            const auto Begin = track_.cue_ ? track_.cue_->beginMs_ : 0;
            const auto End = track_.cue_ ? track_.cue_->endMs_ : -1;
            qint64 Size = qint64( track_.size_ ), Modified = track_.modifiedUtcMs_;
            if( !track_.localPath_.isEmpty() )
            {
                const QFileInfo Info( path_ );
                Size = Info.size();
                Modified = Info.lastModified( QTimeZone::UTC ).toMSecsSinceEpoch();
            }
            const bool Cacheable = !Key.isEmpty() && Modified != 0;
            LoudnessStore Store;
            if( Cacheable && !Stop.stop_requested() )
            {
                if( const auto Hit = Store.Find( Key, Begin, End, Size, Modified ) )
                {
                    emit sigResult( MeasuredGain( settings_.target_, Hit->lufs_, Hit->estimated_ ), false );
                    return;
                }
            }
            const auto Save = [&]( const LoudnessResult& Result ) {
                if( Cacheable && Result.success_ && !Stop.stop_requested() )
                    Store.Put( Key, Begin, End, Size, Modified, { Result.lufs_, Result.estimated_ } );
            };
            const auto Gain = [&]( const LoudnessResult& Result ) {
                return MeasuredGain( settings_.target_, Result.lufs_, Result.estimated_ );
            };
            if( Stop.stop_requested() ) return;
            MeasureOptions Options;
            Options.network_ = Network;
            if( !updating_ && !prefetch_ )
                Options.interim_ = [&]( const LoudnessResult& Partial ) { emit sigPartial( Gain( Partial ) ); };
            LoudnessResult Quick;
            // 40초 이하는 Quick 자체가 전체 측정이다. 로컬 미리 재기는 시간 제한이 없다.
            if( Network || !prefetch_ )
            {
                Quick = measure_( path_, Begin, End, MeasureMode::Quick, Stop, Options );
                if( Stop.stop_requested() ) return;
                if( Quick.success_ && ( Network || !Quick.estimated_ ) )
                {
                    emit sigResult( Gain( Quick ), false );
                    Save( Quick );
                    return;
                }
                if( Quick.success_ && !updating_ ) emit sigResult( Gain( Quick ), true );
            }
            // 길이가 불명확해 빠른 추정에 실패해도 전체 측정은 계속한다.
            const auto Full = measure_( path_, Begin, End, MeasureMode::Full, Stop, Options );
            if( Stop.stop_requested() ) return;
            emit sigResult( Full.success_ ? Gain( Full ) : Quick.success_ ? Gain( Quick ) : GainDecision{ GainSource::Failed }, false );
            Save( Full );
        }
    };

    AudioSession::AudioSession( QObject* Parent, EngineFactory Factory, Meter Measure )
        : QObject( Parent ), measure_( std::move( Measure ) ), factory_( Factory ? std::move( Factory ) : EngineFactory( [] { return MakeQtAudioEngine(); } ) )
    {
        gainTimer_.setSingleShot( true );
        gainTimer_.setTimerType( Qt::PreciseTimer );
        connect( &gainTimer_, &QTimer::timeout, this, [ this ] { applyGain( fallback_ ); } );
        rampTimer_.setInterval( 30 );
        connect( &rampTimer_, &QTimer::timeout, this, &AudioSession::advanceGain );
        prefetchTimer_.setSingleShot( true );
        connect( &prefetchTimer_, &QTimer::timeout, this, &AudioSession::prefetch );
        saveTimer_.setSingleShot( true ); saveTimer_.setInterval( 1000 );
        connect( &saveTimer_, &QTimer::timeout, this, &AudioSession::save );
        ReloadSettings();
    }

    AudioSession::~AudioSession() { Shutdown(); }

    void AudioSession::ReloadSettings()
    {
        const auto Settings = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject().value( "audioPreview" ).toObject();
        const auto Previous = normalization_;
        const NormalizeSettings Defaults;
        normalization_.enabled_ = Settings.value( "normalize" ).toBool( Defaults.enabled_ );
        normalization_.method_ = NormalizeMethodFromName( Settings.value( "normalizeMethod" ).toString() );
        normalization_.target_ = Settings.value( "normalizeTarget" ).toInt( Defaults.target_ );
        normalization_.scope_ = NormalizeScopeFromName( Settings.value( "normalizeScope" ).toString() );
        normalization_.network_ = Settings.value( "normalizeNetwork" ).toBool( Defaults.network_ );
        extensions_ = ParseExtensions( Settings.value( "extensions" ).toString(hc::defaults::DefaultValue("general/audioPreview/extensions").toString()) );
        if( extensions_.isEmpty() ) extensions_ = DefaultExtensions();
        volume_ = std::clamp( Settings.value( "volume" ).toInt(hc::defaults::DefaultValue("general/audioPreview/volume").toInt()), 0, 100 );
        muted_ = Settings.value( "muted" ).toBool(hc::defaults::DefaultValue("general/audioPreview/muted").toBool());
        autoNext_ = Settings.value( "autoNext" ).toBool(hc::defaults::DefaultValue("general/audioPreview/autoNext").toBool());
        animateNowPlaying_ = Settings.value( "animateNowPlaying" ).toBool(hc::defaults::DefaultValue("general/audioPreview/animateNowPlaying").toBool());
        materializeLimitBytes_ = qint64( std::clamp( Settings.value( "materializeLimitMiB" ).toInt(hc::defaults::DefaultValue("general/audioPreview/materializeLimitMiB").toInt()), 16, 8192 ) ) * 1024 * 1024;
        queue_.SetRepeat( RepeatModeFromName( Settings.value( "repeat" ).toString(hc::defaults::DefaultValue("general/audioPreview/repeat").toString()) ) );
        if( queue_.Shuffle() != Settings.value( "shuffle" ).toBool(hc::defaults::DefaultValue("general/audioPreview/shuffle").toBool()) ) queue_.SetShuffle( !queue_.Shuffle(), QRandomGenerator::global()->generate() );
        if( engine_ ) { engine_->SetVolume( volume_ ); engine_->SetMuted( muted_ ); }
        if( Previous != normalization_ ) refreshGain();
        else emit sigModeChanged();
    }

    bool AudioSession::OpenInternally() const
    {
        return hc::settings::AppSettings().Read( hc::settings::Section::Options ).toObject().value( "audioOpenInternally" ).toBool(hc::defaults::DefaultValue("options/audioOpenInternally").toBool());
    }

    bool AudioSession::CanPlay( const hc::storage::EntrySnapshot& Entry ) const
    {
        using hc::storage::LocatorKind;
        return !Entry.directory_ && IsPlayable( QString::fromStdString( Entry.name_ ), extensions_,
            Entry.locator_.kind_ == LocatorKind::Local || Entry.locator_.kind_ == LocatorKind::Smb );
    }

    bool AudioSession::IsAvailable() { return engine() != nullptr; }

    IAudioEngine* AudioSession::engine()
    {
        if( engineChecked_ ) return engine_.get();
        engineChecked_ = true;
        auto Engine = factory_();
        if( !Engine || !Engine->IsAvailable() )
        {
            unavailable_ = Engine && !Engine->UnavailableReason().isEmpty() ? Engine->UnavailableReason() : tr( "이 시스템에서는 오디오를 재생할 수 없습니다." );
            qCWarning( sessionLog ).noquote() << "engine unavailable:" << unavailable_;
            return nullptr;
        }
        engine_ = std::move( Engine );
        engine_->SetVolume( volume_ ); engine_->SetMuted( muted_ );
        connect( engine_.get(), &IAudioEngine::sigStateChanged, this, [ this ]( EngineState State ) {
            if( state_ == SessionState::Idle || state_ == SessionState::Failed ) return;
            switch( State )
            {
                case EngineState::Loading: setState( SessionState::Loading ); break;
                case EngineState::Playing: setState( SessionState::Playing ); break;
                case EngineState::Paused: setState( SessionState::Paused ); break;
                case EngineState::Ended: finishTrack(); break;
                default: break;
            }
        } );
        connect( engine_.get(), &IAudioEngine::sigPositionChanged, this, [ this ]( qint64 Position ) {
            if( state_ == SessionState::Idle ) return;
            position_ = Position; emit sigPositionChanged( position_ );
        } );
        connect( engine_.get(), &IAudioEngine::sigDurationChanged, this, [ this ]( qint64 Duration ) {
            duration_ = Duration > 0 ? Duration : -1; emit sigPositionChanged( position_ );
        } );
        connect( engine_.get(), &IAudioEngine::sigMetadataChanged, this, [ this ]( const AudioMetadata& Metadata ) {
            metadata_ = Metadata;
            if( const auto* Track = Current(); Track && Track->cue_ )
            {
                metadata_.title_ = Track->cue_->title_;
                if( !Track->cue_->artist_.isEmpty() ) metadata_.artist_ = Track->cue_->artist_;
                if( !Track->cue_->album_.isEmpty() ) metadata_.album_ = Track->cue_->album_;
            }
            emit sigTrackChanged();
        } );
        connect( engine_.get(), &IAudioEngine::sigFailed, this, [ this ]( ErrorKind Kind, const QString& Detail ) {
            if( state_ != SessionState::Idle ) fail( Kind, Detail );
        } );
        return engine_.get();
    }

    void AudioSession::Start( std::vector<AudioTrack> Tracks, qsizetype Start )
    {
        if( Tracks.empty() ) return;
        queue_.Reset( std::move( Tracks ), Start );
        if( queue_.Shuffle() ) queue_.SetShuffle( true, QRandomGenerator::global()->generate() );
        emit sigModeChanged();
        openCurrent();
    }

    void AudioSession::openCurrent()
    {
        const auto* Track = queue_.Current();
        if( !Track ) { Stop(); return; }
        releaseCurrent();
        ++generation_;
        position_ = 0; duration_ = -1; metadata_ = {}; error_.clear();
        if( Track->cue_ )
        {
            const auto& Cue = *Track->cue_;
            metadata_.title_ = Cue.title_; metadata_.artist_ = Cue.artist_; metadata_.album_ = Cue.album_;
            if( Cue.endMs_ >= 0 ) duration_ = Cue.endMs_ - Cue.beginMs_;
        }
        // 엔진 상태 신호보다 먼저 세션 상태를 둔다. Idle에서는 엔진 신호를 무시한다.
        state_ = SessionState::Loading;
        emit sigTrackChanged(); emit sigPositionChanged( 0 );
        if( !engine() ) { fail( ErrorKind::Unavailable, unavailable_ ); return; }
        if( !Track->cue_ && IsCueSheet( Track->name_ ) ) { resolveCue( *Track ); return; }
        if( !Track->localPath_.isEmpty() ) { playLocal( Track->localPath_ ); return; }
        if( !Track->source_ ) { fail( ErrorKind::Io, {} ); return; }
        if( Track->size_ > quint64( materializeLimitBytes_ ) ) { fail( ErrorKind::TooLarge, {} ); return; }
        auto Store = materializer();
        if( !Store ) { fail( ErrorKind::Io, error_ ); return; }
        setState( SessionState::Resolving );
        resolving_ = std::stop_source();
        const auto Generation = generation_;
        auto* Watcher = new QFutureWatcher<Resolved>( this );
        connect( Watcher, &QFutureWatcher<Resolved>::finished, this, [ this, Watcher, Generation ] {
            const auto Value = Watcher->result(); Watcher->deleteLater();
            // 늦게 끝난 실체화는 버린다. 임대가 여기서 풀리면 저장소가 임시 파일을 지운다.
            if( Generation != generation_ ) return;
            if( Value.cancelled_ ) return;
            if( !Value.lease_ ) { fail( ErrorKind::Io, Value.error_ ); return; }
            lease_ = Value.lease_;
            playLocal( QString::fromStdString( lease_->LocalPath() ) );
        } );
        Watcher->setFuture( QtConcurrent::run( [ Store, Source = Track->source_, Token = resolving_.get_token() ] {
            hc::storage::OperationContext Context; Context.stopToken_ = Token;
            auto Lease = Store->Materialize( { Source }, Context ).get();
            Resolved Result;
            if( Lease.HasValue() ) Result.lease_ = Lease.Value();
            else { Result.error_ = QString::fromStdString( Lease.Failure().code_ ); Result.cancelled_ = Token.stop_requested(); }
            return Result;
        } ) );
    }

    void AudioSession::resolveCue( const AudioTrack& Sheet )
    {
        setState( SessionState::Resolving );
        const auto Generation = generation_;
        auto* Watcher = new QFutureWatcher<CueAlbum>( this );
        connect( Watcher, &QFutureWatcher<CueAlbum>::finished, this, [ this, Watcher, Generation ] {
            auto Album = Watcher->result(); Watcher->deleteLater();
            if( Generation != generation_ ) return;
            if( Album.tracks_.empty() ) { fail( ErrorKind::Cue, Album.error_ ); return; }
            queue_.Reset( std::move( Album.tracks_ ), 0 );
            openCurrent();
        } );
        Watcher->setFuture( QtConcurrent::run( [ Sheet ] {
            CueAlbum Album;
            std::vector<hc::media::CueTrack> Parsed;
            if( !hc::media::ReadCue( Sheet.localPath_, Parsed, Album.error_, hc::media::CueFilePaths::WithinSheetDirectory ) ) return Album;
            Album.tracks_.reserve( Parsed.size() );
            for( const auto& Entry : Parsed )
            {
                auto Track = Sheet;
                Track.localPath_ = Entry.source_;
                Track.size_ = 0;
                Track.cue_ = CueTrackInfo{ Entry.number_, Entry.title_, Entry.artist_, Entry.album_,
                    CueMilliseconds( Entry.beginCd_ ), CueMilliseconds( Entry.endCd_ ) };
                Album.tracks_.push_back( std::move( Track ) );
            }
            return Album;
        } ) );
    }

    void AudioSession::playLocal( const QString& Path )
    {
        auto* Engine = engine();
        if( !Engine ) { fail( ErrorKind::Unavailable, unavailable_ ); return; }
        if( playbackLease_ && !( reading_ = playbackLease_( Path ) ) ) { fail( ErrorKind::Io, {} ); return; }
        setState( SessionState::Loading );
        const auto* Track = Current();
        const auto* Cue = Track && Track->cue_ ? &*Track->cue_ : nullptr;
        Engine->Open( Path, Cue ? Cue->beginMs_ : 0, Cue ? Cue->endMs_ : -1 );
        if( state_ == SessionState::Failed ) return;
        openedPath_ = Path;
        playPending_ = true;
        refreshGain();
    }

    void AudioSession::refreshGain()
    {
        cancelProbes();
        if( openedPath_.isEmpty() ) { emit sigModeChanged(); return; }
        if( !normalization_.enabled_ ) { applyGain( {} ); return; }
        gain_.source_ = GainSource::Pending;
        fallback_ = { GainSource::Pending };
        if( playPending_ )
        {
            gainElapsed_.start();
            gainTimer_.start( StartLimitMs );
        }
        startProbe( queue_.CurrentIndex(), false );
        schedulePrefetch();
        emit sigModeChanged();
    }

    void AudioSession::applyGain( GainDecision Decision )
    {
        // 값 없이 출발한 경우만 이번 곡에서 첫 결과를 받는다. 추정값으로 시작하면 끝까지 고정한다.
        const bool Starting = std::exchange( playPending_, false );
        const bool Late = !Starting && currentProbe_ && !currentProbe_->updating_;
        if( Starting && currentProbe_ && currentProbe_->isRunning() )
            currentProbe_->setPriority( QThread::LowPriority );
        if( Decision.source_ != GainSource::Pending ) currentProbe_ = nullptr;
        gainTimer_.stop();
        gain_ = Decision;
        if( Late && state_ != SessionState::Paused && !muted_ && volume_ && Decision.gainDb_ != 0 )
        {
            gainElapsed_.start();
            rampTimer_.start();
        }
        else
        {
            appliedDb_ = Decision.gainDb_;
            engine_->SetGain( appliedDb_ );
        }
        if( Starting ) engine_->Play();
        emit sigModeChanged();
    }

    void AudioSession::advanceGain()
    {
        if( !rampTimer_.isActive() ) return;
        const auto Elapsed = gainElapsed_.elapsed();
        const bool Done = Elapsed >= RampMs || state_ == SessionState::Paused || muted_ || !volume_;
        if( Done ) rampTimer_.stop();
        appliedDb_ = Done ? gain_.gainDb_ : gain_.gainDb_ * Elapsed / RampMs;
        engine_->SetGain( appliedDb_ );
    }

    void AudioSession::startProbe( qsizetype Index, bool Prefetch )
    {
        const auto& Track = *queue_.At( Index );
        auto Reading = Prefetch && playbackLease_ ? playbackLease_( Track.localPath_ ) : reading_;
        if( Prefetch && playbackLease_ && !Reading ) return;
        auto* Probe = new GainProbe;
        Probe->reading_ = std::move( Reading );
        Probe->track_ = Track;
        Probe->path_ = Prefetch ? Track.localPath_ : openedPath_;
        Probe->settings_ = normalization_;
        Probe->measure_ = measure_;
        Probe->prefetch_ = Prefetch;
        Probe->shuffle_ = queue_.Shuffle();
        if( Prefetch ) prefetchProbe_ = Probe;
        else
        {
            currentProbe_ = Probe;
            Probe->updating_ = !playPending_;
            Probe->lease_ = lease_;
            connect( Probe, &GainProbe::sigPartial, this, [ this, Probe, Generation = generation_ ]( GainDecision Decision ) {
                if( generation_ != Generation || Probe != currentProbe_ ) return;
                if( playPending_ ) fallback_ = Decision;
                else applyGain( Decision );
            }, Qt::QueuedConnection );
            connect( Probe, &GainProbe::sigResult, this, [ this, Probe, Generation = generation_ ]( GainDecision Decision, bool Interim ) {
                if( generation_ != Generation || Probe != currentProbe_ ) return;
                if( Interim && playPending_ )
                {
                    fallback_ = Decision;
                    const auto Left = QuickWaitMs - gainElapsed_.elapsed();
                    if( Left > 0 ) { gainTimer_.start( int( Left ) ); return; }
                }
                applyGain( Decision );
            }, Qt::QueuedConnection );
        }
        // 자동 앨범 판정은 화면에서 바로 이웃한 원본만 읽는다. 임시 파일을 새로 꺼내지 않는다.
        if( normalization_.scope_ == NormalizeScope::Auto && !Probe->shuffle_ &&
            ( normalization_.method_ != NormalizeMethod::Measure || !normalization_.network_ ) )
        {
            for( const auto At : { Index - 1, Index + 1 } )
            {
                const auto* Other = queue_.At( At );
                if( !Other || Other->localPath_.isEmpty() || ( !Other->cue_ && IsCueSheet( Other->name_ ) ) ) continue;
                if( playbackLease_ && Other->localPath_ != Probe->path_ )
                {
                    auto Lease = playbackLease_( Other->localPath_ );
                    if( !Lease ) continue;
                    Probe->neighborLeases_.push_back( std::move( Lease ) );
                }
                Probe->neighbors_.append( Other->localPath_ );
            }
        }
        probes_.push_back( Probe );
        connect( Probe, &QThread::finished, this, [ this, Probe ] {
            std::erase( probes_, Probe );
            if( Probe == prefetchProbe_ ) prefetchProbe_ = nullptr;
            if( probes_.empty() && prefetchDue_ ) prefetch();
        } );
        connect( Probe, &QThread::finished, Probe, &QObject::deleteLater );
        Probe->start( Prefetch || !playPending_ ? QThread::LowPriority : QThread::NormalPriority );
    }

    void AudioSession::schedulePrefetch()
    {
        prefetchTimer_.stop();
        prefetchDue_ = false;
        if( prefetchProbe_ ) { prefetchProbe_->Cancel(); prefetchProbe_ = nullptr; }
        if( state_ == SessionState::Playing && normalization_.enabled_ && normalization_.method_ != NormalizeMethod::TagOnly )
            prefetchTimer_.start( PrefetchDelayMs );
    }

    void AudioSession::prefetch()
    {
        prefetchDue_ = !probes_.empty();
        if( prefetchDue_ || state_ != SessionState::Playing ) return;
        const auto Index = autoNext_ || queue_.Repeat() == RepeatMode::One ? queue_.NextAfterEnd() : queue_.Next();
        if( !Index || *Index == queue_.CurrentIndex() ) return;
        const auto* Track = queue_.At( *Index );
        if( !Track || Track->localPath_.isEmpty() || ( !Track->cue_ && IsCueSheet( Track->name_ ) ) ) return;
        startProbe( *Index, true );
    }

    void AudioSession::cancelProbes()
    {
        gainTimer_.stop();
        prefetchTimer_.stop();
        prefetchDue_ = false;
        rampTimer_.stop();
        currentProbe_ = prefetchProbe_ = nullptr;
        for( auto* Probe : probes_ ) Probe->Cancel();
    }

    void AudioSession::finishTrack()
    {
        const auto Next = autoNext_ || queue_.Repeat() == RepeatMode::One ? queue_.NextAfterEnd() : std::nullopt;
        if( !Next ) { Stop(); return; }
        queue_.Select( *Next );
        openCurrent();
    }

    void AudioSession::fail( ErrorKind Kind, const QString& Detail )
    {
        releaseCurrent();
        if( Kind == ErrorKind::Cancelled ) { Stop(); return; }
        switch( Kind )
        {
            case ErrorKind::Unavailable: error_ = Detail.isEmpty() ? unavailable_ : Detail; break;
            case ErrorKind::Unsupported: error_ = tr( "재생할 수 없는 형식입니다" ); break;
            case ErrorKind::Cue: error_ = Detail; break;
            case ErrorKind::TooLarge: error_ = tr( "%1 MiB보다 큰 파일은 꺼내서 재생하지 않습니다" ).arg( materializeLimitBytes_ / 1024 / 1024 ); break;
            default: error_ = tr( "파일을 읽을 수 없습니다" ); break;
        }
        if( ( Kind == ErrorKind::Io || Kind == ErrorKind::Unsupported ) && Current() && Current()->cue_ )
            error_ = tr( "%1 · %2" ).arg( QFileInfo( Current()->localPath_ ).fileName(), error_ );
        qCWarning( sessionLog ).noquote() << "playback failed:" << error_ << Detail;
        setState( SessionState::Failed );
    }

    void AudioSession::releaseCurrent()
    {
        resolving_.request_stop();
        cancelProbes();
        openedPath_.clear();
        playPending_ = false;
        gain_ = {};
        appliedDb_ = 0;
        // 엔진이 파일을 먼저 놓아야 임시 파일 삭제가 성공한다.
        if( engine_ ) engine_->Stop();
        reading_.reset();
        lease_.reset();
    }

    void AudioSession::setState( SessionState State )
    {
        const auto Changed = state_ != State;
        state_ = State;
        if( State == SessionState::Paused ) advanceGain();
        const auto Key = State == SessionState::Idle ? QString() : Current() ? Current()->key_ : QString();
        if( Changed && State == SessionState::Playing ) schedulePrefetch();
        if( Changed ) emit sigStateChanged();
        if( Key != nowPlayingKey_ || Changed ) { nowPlayingKey_ = Key; emit sigNowPlayingChanged( nowPlayingKey_, NowPlayingState() ); }
    }

    int AudioSession::NowPlayingState() const
    {
        switch( state_ )
        {
            case SessionState::Idle: return 0;
            case SessionState::Paused: case SessionState::Failed: return 2;
            default: return 1;
        }
    }

    void AudioSession::PlayPause()
    {
        if( state_ == SessionState::Playing ) { if( engine_ ) engine_->Pause(); }
        else if( state_ == SessionState::Paused ) { if( engine_ ) engine_->Play(); }
        else if( state_ == SessionState::Failed ) openCurrent();
    }

    void AudioSession::Stop()
    {
        ++generation_;
        releaseCurrent();
        queue_.Clear(); metadata_ = {}; error_.clear(); position_ = 0; duration_ = -1;
        setState( SessionState::Idle );
        emit sigTrackChanged();
    }

    void AudioSession::Next()
    {
        if( const auto Index = queue_.Next() ) { queue_.Select( *Index ); openCurrent(); }
    }

    void AudioSession::Previous()
    {
        const auto Index = queue_.Previous( position_ );
        if( !Index ) return;
        if( *Index == queue_.CurrentIndex() && ( state_ == SessionState::Playing || state_ == SessionState::Paused ) ) { Seek( 0 ); return; }
        queue_.Select( *Index ); openCurrent();
    }

    void AudioSession::SelectTrack( qsizetype Index )
    {
        if( !queue_.At( Index ) ) return;
        queue_.Select( Index ); openCurrent();
    }

    void AudioSession::Seek( qint64 PositionMs )
    {
        if( !engine_ || ( state_ != SessionState::Playing && state_ != SessionState::Paused ) ) return;
        const auto Target = std::max<qint64>( 0, PositionMs );
        position_ = duration_ > 0 ? std::min( Target, duration_ ) : Target;
        engine_->Seek( position_ ); emit sigPositionChanged( position_ );
    }

    void AudioSession::SeekBy( qint64 DeltaMs ) { Seek( position_ + DeltaMs ); }

    void AudioSession::SetVolume( int Percent )
    {
        volume_ = std::clamp( Percent, 0, 100 );
        if( engine_ ) engine_->SetVolume( volume_ );
        if( !volume_ ) advanceGain();
        emit sigModeChanged(); scheduleSave();
    }

    void AudioSession::SetNormalize( bool Enabled )
    {
        if( normalization_.enabled_ == Enabled ) return;
        normalization_.enabled_ = Enabled;
        refreshGain();
        scheduleSave();
    }

    void AudioSession::SetMuted( bool Muted )
    {
        muted_ = Muted;
        if( engine_ ) engine_->SetMuted( muted_ );
        if( muted_ ) advanceGain();
        emit sigModeChanged(); scheduleSave();
    }

    void AudioSession::SetRepeat( RepeatMode Mode ) { queue_.SetRepeat( Mode ); schedulePrefetch(); emit sigModeChanged(); scheduleSave(); }

    void AudioSession::SetShuffle( bool Enabled )
    {
        queue_.SetShuffle( Enabled, QRandomGenerator::global()->generate() );
        schedulePrefetch();
        emit sigModeChanged(); scheduleSave();
    }

    void AudioSession::SetAutoNext( bool Enabled ) { autoNext_ = Enabled; schedulePrefetch(); emit sigModeChanged(); scheduleSave(); }

    bool AudioSession::ReleaseIfTarget( const QStringList& Paths )
    {
        QStringList Targets;
        for( const auto& Path : Paths ) if( !Path.isEmpty() ) Targets.append( NativeKey( Path ) );
        const auto Matches = [&]( const QString& Candidate ) {
            if( Candidate.isEmpty() ) return false;
            const auto Key = NativeKey( Candidate );
            for( const auto& Target : Targets )
                if( Key == Target || Key.startsWith( Target.endsWith( '\\' ) ? Target : Target + '\\' ) ) return true;
            return false;
        };
        const auto* Track = Current();
        const bool Playing = Track && IsActive() && ( Matches( Track->path_ ) || Matches( Track->localPath_ ) );
        if( Playing ) Stop();
        // 방금 넘긴 곡도 디코더가 아직 닫히는 중일 수 있다. 곡 수와 무관하게 한 번만 기다린다.
        std::vector<GainProbe*> Closing, Neighbors;
        for( auto* Probe : probes_ )
        {
            if( Matches( Probe->path_ ) || Matches( Probe->track_.path_ ) ) Probe->Cancel();
            else if( Probe->checkingNeighbors_ && std::ranges::any_of( Probe->neighbors_, Matches ) )
            {
                // 이웃의 태그 핸들만 기다린다. 현재 곡 전체의 디코딩은 계속할 수 있다.
                Probe->neighborStop_.request_stop();
                Neighbors.push_back( Probe );
                continue;
            }
            else continue;
            Closing.push_back( Probe );
        }
        const QDeadlineTimer Deadline( ReleaseLimitMs );
        for( auto* Probe : Closing ) Probe->wait( Deadline );
        for( auto* Probe : Neighbors ) Probe->neighborsClosed_.tryAcquire( 1, Deadline );
        return Playing;
    }

    std::shared_ptr<hc::storage::IMaterializer> AudioSession::materializer()
    {
        if( materializer_ ) return materializer_;
        const auto Base = TemporaryBase();
        if( !QDir().mkpath( Base ) ) { error_ = tr( "임시 폴더를 만들 수 없습니다: %1" ).arg( Base ); return {}; }
        // 크기 상한은 설정이 바뀌어도 같은 저장소를 쓰도록 세션이 직접 검사한다.
        hc::storage::MaterializationLimits Limits; Limits.maxActiveFiles_ = 4;
        auto Store = hc::storage::MakeNativeMaterializer( QDir::toNativeSeparators( Base ).toStdString(), Limits );
        if( !Store.HasValue() ) { error_ = QString::fromStdString( Store.Failure().code_ ); qCWarning( sessionLog ).noquote() << "materializer:" << error_; return {}; }
        materializer_ = Store.Value();
        return materializer_;
    }

    void AudioSession::RecoverTemporaryFiles()
    {
        // 없으면 만들지 않는다. 남은 것이 있을 때만 저장소를 열어 잠금이 풀린 임대를 지운다.
        if( !QDir( TemporaryBase() ).exists( "hc-materialized-v1" ) ) return;
        auto Store = materializer();
        if( !Store ) return;
        (void)QtConcurrent::run( [ Store ] { LogCleanup( "recover", Store->Recover() ); } );
    }

    void AudioSession::Shutdown()
    {
        ++generation_;
        releaseCurrent();
        const QDeadlineTimer Deadline( ReleaseLimitMs );
        for( auto* Probe : probes_ ) Probe->wait( Deadline );
        if( saveTimer_.isActive() ) { saveTimer_.stop(); save(); }
        if( !materializer_ ) return;
        auto Store = std::move( materializer_ );
        QtConcurrent::run( [ Store ] { LogCleanup( "shutdown", Store->DrainCleanup() ); } ).waitForFinished();
    }

    void AudioSession::scheduleSave() { saveTimer_.start(); }

    void AudioSession::save()
    {
        auto& Settings = hc::settings::AppSettings();
        // 환경 설정 대화상자가 편집 중이면 그 초안을 건드리지 않는다. 다음 변경 때 다시 저장한다.
        if( Settings.Editing() ) { saveTimer_.start(); return; }
        auto General = Settings.Read( hc::settings::Section::General ).toObject();
        auto Audio = General.value( "audioPreview" ).toObject();
        Audio[ "volume" ] = volume_; Audio[ "muted" ] = muted_; Audio[ "autoNext" ] = autoNext_;
        Audio[ "repeat" ] = RepeatModeName( queue_.Repeat() ); Audio[ "shuffle" ] = queue_.Shuffle();
        Audio[ "normalize" ] = normalization_.enabled_;
        General[ "audioPreview" ] = Audio;
        if( !Settings.Put( hc::settings::Section::General, General ) ) qCWarning( sessionLog ) << "saving playback settings failed";
    }
}

#include "audioSession.moc"
