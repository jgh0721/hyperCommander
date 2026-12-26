#include "stdafx.h"
#include "UniqueLibs/audio/audioQueue.hpp"
#include "UniqueLibs/audio/audioSession.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "commonLibs/storage/materializedContent.hpp"
#include "commonLibs/operations/jobScheduler.hpp"
#include "memoryStorage.hpp"
#include "UniqueLibs/audio/loudnessMeter.hpp"
#include "UniqueLibs/audio/loudnessStore.hpp"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <future>
#include <numbers>
#include <thread>
#include <QtTest>
#include <set>

using namespace hc::audio;

namespace {
const QString Ffmpeg = QStringLiteral( "D:/Utils/ffmpeg/bin/ffmpeg.exe" );

bool RunFfmpeg( QStringList Arguments, QByteArray* Log = nullptr )
{
    QProcess Process;
    Process.start( Ffmpeg, QStringList{ "-nostdin", "-hide_banner", "-nostats", "-y" } + Arguments );
    if( !Process.waitForFinished( 20000 ) || Process.exitStatus() != QProcess::NormalExit || Process.exitCode() ) return false;
    if( Log ) *Log = Process.readAllStandardError();
    return true;
}

// 각 구간은 같은 위상의 1 kHz 스테레오 신호다. 부동소수점 WAV로 비정상 표본도 그대로 보낸다.
bool Tone( const QString& Path, std::initializer_list<std::pair<int, double>> Parts, int Rate = 48000 )
{
    QFile File( Path );
    if( !File.open( QIODevice::WriteOnly ) ) return false;
    int Total = 0;
    for( const auto& [Ms, Db] : Parts ) Total += Ms * ( Rate / 100 ) / 10;
    QDataStream Header( &File );
    Header.setByteOrder( QDataStream::LittleEndian );
    File.write( "RIFF", 4 );
    Header << quint32( 36 + Total * 8 );
    File.write( "WAVEfmt ", 8 );
    Header << quint32( 16 ) << quint16( 3 ) << quint16( 2 ) << quint32( Rate ) << quint32( Rate * 8 ) << quint16( 8 ) << quint16( 32 );
    File.write( "data", 4 );
    Header << quint32( Total * 8 );
    for( const auto& [Ms, Db] : Parts )
    {
        std::vector<float> Samples( 2 * Rate );
        const double Amplitude = std::pow( 10.0, Db / 20.0 );
        for( int I = 0; I < Rate; ++I )
            Samples[I * 2] = Samples[I * 2 + 1] = float( Amplitude * std::sin( 2 * std::numbers::pi * 1000 * I / Rate ) );
        for( int Left = Ms * ( Rate / 100 ) / 10; Left > 0; Left -= Rate )
        {
            const int Bytes = std::min( Left, Rate ) * 8;
            if( File.write( reinterpret_cast<const char*>( Samples.data() ), Bytes ) != Bytes ) return false;
        }
    }
    return File.flush();
}

void CompareReference( const QString& Path, double Measured, double Tolerance = 0.1 )
{
    QByteArray Log;
    QVERIFY( RunFfmpeg( { "-i", Path, "-af", "ebur128=framelog=verbose", "-f", "null", "-" }, &Log ) );
    const auto Match = QRegularExpression( R"(I:\s*(-?\d+\.\d+) LUFS)" ).match( QString::fromUtf8( Log ) );
    QVERIFY( Match.hasMatch() );
    const double Reference = Match.captured( 1 ).toDouble();
    qInfo() << "LUFS" << Measured << "FFmpeg" << Reference;
    QVERIFY( std::abs( Measured - Reference ) <= Tolerance );
}

class FakeEngine final : public IAudioEngine
{
public:
    QStringList calls_;
    QString path_;
    double gain_ = 0;
    QList<double> gains_;
    int volume_ = 0, plays_ = 0;
    qint64 begin_ = 0, end_ = -1;
    bool IsAvailable() override { return true; }
    QString UnavailableReason() const override { return {}; }
    void Open( const QString& Path, qint64 Begin, qint64 End ) override
    {
        path_ = Path;
        calls_ = { "open" };
        begin_ = Begin; end_ = End;
        emit sigStateChanged( EngineState::Loading );
    }
    void Play() override { calls_.append( "play" ); ++plays_; emit sigStateChanged( EngineState::Playing ); }
    void Pause() override { emit sigStateChanged( EngineState::Paused ); }
    void Stop() override { calls_.append( "stop" ); }
    void Seek( qint64 ) override {}
    void SetVolume( int Percent ) override { volume_ = Percent; }
    void SetGain( double Db ) override { calls_.append( "gain" ); gain_ = Db; gains_.append( Db ); }
    void SetMuted( bool ) override {}
};

AudioTrack Local( const QString& Path, bool Network = false )
{
    AudioTrack Track;
    Track.localPath_ = Track.path_ = Path;
    Track.name_ = QFileInfo( Path ).fileName();
    Track.network_ = Network;
    return Track;
}

bool Configure( const char* Method = "measure", bool Network = true, const char* Scope = "auto", int Target = -16 )
{
    auto& Settings = hc::settings::AppSettings();
    auto General = Settings.Read( hc::settings::Section::General ).toObject();
    auto Audio = hc::defaults::AudioPreview();
    Audio["normalizeMethod"] = Method;
    Audio["normalizeNetwork"] = Network;
    Audio["normalizeScope"] = Scope;
    Audio["normalizeTarget"] = Target;
    General["audioPreview"] = Audio;
    return Settings.Put( hc::settings::Section::General, General );
}

auto Recorded( const QString& Path, qint64 Begin = 0, qint64 End = -1 )
{
    return std::async( std::launch::async, [=] {
        const QFileInfo Info( Path );
        return LoudnessStore().Find( Path, Begin, End, Info.size(), Info.lastModified().toMSecsSinceEpoch() );
    } ).get();
}

std::vector<AudioTrack> Tracks(int Count)
{
    std::vector<AudioTrack> Result;
    for (int Index = 0; Index < Count; ++Index) { AudioTrack Track; Track.name_ = QString("%1.flac").arg(Index); Result.push_back(Track); }
    return Result;
}
}

// 스피커를 열지 않고 대기열, 음량 측정, 기록을 검증한다.
class AudioTests final : public QObject
{
    Q_OBJECT
private slots:
    void sessionGainOrder()
    {
        QVERIFY( Configure() );
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "session.wav" );
        QVERIFY( Tone( Path, { { 2000, -23 } } ) );
        std::atomic_int Calls = 0;
        auto* Engine = new FakeEngine;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); },
            [&]( const QString& File, qint64 Begin, qint64 End, MeasureMode Mode, std::stop_token Stop, const MeasureOptions& ) {
                ++Calls;
                return MeasureLoudness( File, Begin, End, Mode, Stop );
            } );
        const QStringList Order{ "open", "gain", "play" };
        Session.SetNormalize( false );
        Session.Start( { Local( Path ) }, 0 );
        QCOMPARE( Engine->calls_, Order );
        QCOMPARE( Session.Gain().source_, GainSource::Off );
        QCOMPARE( Calls.load(), 0 );
        Session.SetNormalize( true );
        QCOMPARE( Session.State(), SessionState::Playing );
        QTRY_COMPARE( Session.Gain().source_, GainSource::Measured );
        QVERIFY( std::abs( Engine->gain_ - 7 ) < 0.1 );
        QCOMPARE( Engine->plays_, 1 );
        QTRY_VERIFY( Recorded( Path ) );
        Session.Start( { Local( Path ) }, 0 );
        QCOMPARE( Engine->calls_, QStringList{ "open" } );
        QTRY_COMPARE( Engine->calls_, Order );
        QCOMPARE( Calls.load(), 1 );
        Session.SetVolume( 100 );
        QCOMPARE( Engine->volume_, 100 );
        QVERIFY( Session.AppliedGain().limited_ );
        QCOMPARE( Session.AppliedGain().gainDb_, 0.0 );
        Session.SetVolume( 50 );
        QVERIFY( !Session.AppliedGain().limited_ );
        QCOMPARE( Session.AppliedGain().gainDb_, Engine->gain_ );
        Session.SetMuted( true );
        QCOMPARE( Session.AppliedGain().gainDb_, 0.0 );
        QCOMPARE( Session.DisplayGain().gainDb_, Engine->gain_ );
        QVERIFY( !Session.DisplayGain().limited_ );
        Session.SetVolume( 0 );
        Session.SetMuted( false );
        QCOMPARE( Session.DisplayGain().gainDb_, Engine->gain_ );
        QVERIFY( !Session.DisplayGain().limited_ );
        const auto Linear = PlaybackVolume( 70, 0 ).volume_;
        QVERIFY( std::abs( 20 * std::log10( PlaybackVolume( 70, -4.5 ).volume_ / Linear ) + 4.5 ) < 1e-9 );
        QCOMPARE( PlaybackVolume( 100, 5 ).volume_, 1.0 );
        QVERIFY( Configure( "tagFirst", false, "album", -14 ) );
        Session.ReloadSettings();
        QTRY_COMPARE( Session.Gain().source_, GainSource::Measured );
        QVERIFY( std::abs( Engine->gain_ - 9 ) < 0.1 );
        QCOMPARE( Engine->plays_, 2 );
        Session.SetNormalize( false );
        QCOMPARE( Engine->gain_, 0.0 );
        QCOMPARE( Session.State(), SessionState::Playing );
        Session.Shutdown();
        const auto Saved = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject()["audioPreview"].toObject();
        QCOMPARE( Saved["normalize"], QJsonValue( false ) );
        QCOMPARE( Saved["normalizeTarget"], QJsonValue( -14 ) );
        QCOMPARE( Saved["normalizeMethod"], QJsonValue( "tagFirst" ) );
        QCOMPARE( Saved["normalizeScope"], QJsonValue( "album" ) );
        QCOMPARE( Saved["normalizeNetwork"], QJsonValue( false ) );
    }

    void sessionTagCueNetwork()
    {
        QVERIFY( Configure( "tagFirst" ) );
        QTemporaryDir Dir;
        const auto Wave = Dir.filePath( "image.wav" ), Flac = Dir.filePath( "image.flac" );
        QVERIFY( Tone( Wave, { { 2000, -12 }, { 2000, -23 } } ) );
        QVERIFY( RunFfmpeg( { "-i", Wave, "-metadata", "REPLAYGAIN_TRACK_GAIN=-6.5 dB",
                               "-metadata", "REPLAYGAIN_ALBUM_GAIN=-4 dB", Flac } ) );
        auto* Engine = new FakeEngine;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); } );
        Session.Start( { Local( Flac ) }, 0 );
        QTRY_COMPARE( Session.Gain().source_, GainSource::TagTrack );
        QCOMPARE( Engine->gain_, -4.5 );
        QCOMPARE( Engine->calls_, QStringList( { "open", "gain", "play" } ) );
        QVERIFY( !Recorded( Flac ) );
        Session.Start( { Local( Flac ), Local( Flac ) }, 0 );
        QTRY_COMPARE( Session.Gain().source_, GainSource::TagAlbum );
        auto Cue = Local( Flac );
        Cue.name_ = "image.cue";
        Cue.path_ = Dir.filePath( Cue.name_ );
        Cue.cue_ = CueTrackInfo{ "02", {}, {}, {}, 2000, 4000 };
        Session.Start( { Cue }, 0 );
        QTRY_COMPARE( Session.Gain().source_, GainSource::Measured );
        QCOMPARE( Engine->begin_, 2000 );
        QCOMPARE( Engine->end_, 4000 );
        QVERIFY( std::abs( Engine->gain_ - 7 ) < 0.1 );
        QTRY_VERIFY( Recorded( Flac, 2000, 4000 ) );
        QVERIFY( !Recorded( Flac ) );
        QVERIFY( Configure( "tagOnly", true, "track" ) );
        Session.ReloadSettings();
        QTRY_COMPARE( Session.Gain().source_, GainSource::NoTag );
        QVERIFY( Configure( "tagOnly", true, "album" ) );
        Session.ReloadSettings();
        QTRY_COMPARE( Session.Gain().source_, GainSource::TagAlbum );
        Session.Stop();
        QVERIFY( Configure( "measure", false ) );
        Session.ReloadSettings();
        Session.Start( { Local( Wave, true ) }, 0 );
        QTRY_COMPARE( Session.Gain().source_, GainSource::NetworkSkipped );
        QCOMPARE( Engine->gain_, 0.0 );
        QVERIFY( !Recorded( Wave ) );
        Session.Start( { Local( Flac, true ) }, 0 );
        QTRY_COMPARE( Session.Gain().source_, GainSource::TagTrack );
        QVERIFY( Configure() );
        Session.ReloadSettings();
        QTRY_COMPARE( Session.Gain().source_, GainSource::Measured );
        QVERIFY( Engine->gain_ < 0 );
        QVERIFY( Configure( "tagFirst" ) );
        Session.ReloadSettings();
        QTRY_COMPARE( Session.Gain().source_, GainSource::TagTrack );
    }

    void sessionDeadline_data()
    {
        QTest::addColumn<bool>( "Network" );
        QTest::addColumn<bool>( "QuickOk" );
        QTest::addColumn<int>( "Wait" );
        QTest::newRow( "local-estimate" ) << false << true << 1000;
        QTest::newRow( "local-unknown-length" ) << false << false << 2000;
        QTest::newRow( "network-timeout" ) << true << true << 2000;
        QTest::newRow( "network-unknown-length" ) << true << false << 2000;
    }

    void sessionDeadline()
    {
        QFETCH( bool, Network );
        QFETCH( bool, QuickOk );
        QFETCH( int, Wait );
        QVERIFY( Configure() );
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "slow.wav" );
        QVERIFY( Tone( Path, { { 500, -23 } } ) );
        QSemaphore Continue;
        std::atomic_int QuickCalls = 0, FullCalls = 0;
        auto* Engine = new FakeEngine;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); },
            [&]( const QString&, qint64, qint64, MeasureMode Mode, std::stop_token Stop, const MeasureOptions& ) {
                const bool Quick = Mode == MeasureMode::Quick;
                if( Quick ) ++QuickCalls; else ++FullCalls;
                if( !Quick || ( Network && QuickOk ) )
                    while( !Stop.stop_requested() && !Continue.tryAcquire( 1, 5 ) ) {}
                return Quick ? LoudnessResult{ QuickOk, false, -20, true } : LoudnessResult{ true, false, -22 };
            } );
        QElapsedTimer Time; Time.start();
        Session.Start( { Local( Path, Network ) }, 0 );
        QTRY_COMPARE( Engine->plays_, 1 );
        qInfo() << "play ms" << Time.elapsed();
        QVERIFY( Time.elapsed() >= Wait - 20 && Time.elapsed() < Wait + 750 );
        const bool Estimated = !Network && QuickOk;
        QCOMPARE( Engine->gain_, Estimated ? 4.0 : 0.0 );
        QCOMPARE( Session.Gain().source_, Estimated ? GainSource::Estimated : GainSource::Pending );
        QCOMPARE( Engine->calls_, QStringList( { "open", "gain", "play" } ) );
        Time.restart();
        Continue.release();
        QTRY_VERIFY( Recorded( Path ) );
        if( Estimated )
        {
            QCOMPARE( Engine->calls_, QStringList( { "open", "gain", "play" } ) );
            QCOMPARE( Engine->gain_, 4.0 );
        }
        else
        {
            const double Target = Network && QuickOk ? 4.0 : 6.0;
            QTRY_COMPARE( Session.DisplayGain().gainDb_, Target );
            QTRY_VERIFY( Engine->gain_ > 0 );
            QVERIFY( Engine->gain_ < Target );
            QCOMPARE( Session.DisplayGain().gainDb_, Target );
            QTRY_COMPARE( Engine->gain_, Target );
            qInfo() << "ramp ms" << Time.elapsed() << "steps" << Engine->gains_.size() - 1;
            QVERIFY( Time.elapsed() >= 3000 && Time.elapsed() < 3800 );
            QVERIFY( Engine->gains_.size() > 30 );
            for( int I = 1; I < Engine->gains_.size(); ++I )
            {
                const auto Delta = Engine->gains_[I] - Engine->gains_[I - 1];
                QVERIFY( Delta >= 0 && Delta < 0.5 );
            }
        }
        Session.Start( { Local( Path, Network ) }, 0 );
        QTRY_COMPARE( Engine->plays_, 2 );
        QCOMPARE( Engine->gain_, Network && QuickOk ? 4.0 : 6.0 );
        QCOMPARE( QuickCalls.load(), 1 );
        QCOMPARE( FullCalls.load(), Network && QuickOk ? 0 : 1 );
    }

    void sessionLateValue_data()
    {
        QTest::addColumn<QString>( "Action" );
        for( const auto* Name : { "partial", "pause", "mute", "off", "next", "failure", "prefetch" } )
            QTest::newRow( Name ) << QString( Name );
    }

    void sessionLateValue()
    {
        QFETCH( QString, Action );
        QVERIFY( Configure() );
        QTemporaryDir Dir;
        const auto First = Dir.filePath( "late.wav" ), Next = Dir.filePath( "next.wav" );
        for( const auto& Path : { First, Next } ) QVERIFY( Tone( Path, { { 500, -18 } } ) );
        QSemaphore Continue, Finish;
        std::atomic_bool Low = false, NextStarted = false, Network = false;
        auto* Engine = new FakeEngine;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); },
            [&]( const QString& Path, qint64, qint64, MeasureMode Mode, std::stop_token Stop, const MeasureOptions& Options ) {
                if( Path == Next ) { NextStarted = true; return LoudnessResult{ true, false, -17 }; }
                if( Mode == MeasureMode::Full ) return LoudnessResult{};
                Network = Options.network_;
                if( Action == "partial" ) Options.interim_( { true, false, -10, true, 15000 } );
                while( !Stop.stop_requested() && !Continue.tryAcquire( 1, 5 ) ) {}
                Low = QThread::currentThread()->priority() == QThread::LowPriority;
                if( Action == "failure" ) return LoudnessResult{};
                if( Action != "partial" ) Options.interim_( { true, false, -10, true, 15000 } );
                while( !Stop.stop_requested() && !Finish.tryAcquire( 1, 5 ) ) {}
                return LoudnessResult{ true, false, -13, true, 30000 };
            } );
        QElapsedTimer Time; Time.start();
        Session.Start( { Local( First, true ), Local( Next, true ) }, 0 );
        QTRY_COMPARE( Engine->plays_, 1 );
        QVERIFY( Network && Time.elapsed() >= 1980 && Time.elapsed() < 2750 );
        QCOMPARE( Engine->gain_, Action == "partial" ? -6.0 : 0.0 );
        Continue.release();
        if( Action == "failure" )
        {
            QTRY_COMPARE( Session.Gain().source_, GainSource::Failed );
            QCOMPARE( Engine->gain_, 0.0 );
            return;
        }
        QTRY_COMPARE( Session.Gain().source_, GainSource::Estimated );
        if( Action != "partial" ) QTRY_VERIFY( Engine->gain_ < 0 && Engine->gain_ > -6 );
        QTRY_VERIFY( Low.load() );
        if( Action == "prefetch" )
        {
            QTest::qWait( 2200 );
            QVERIFY( !NextStarted );
            Finish.release();
            QTRY_VERIFY( NextStarted.load() );
            QTRY_COMPARE( Engine->gain_, -6.0 );
            return;
        }
        if( Action == "partial" )
        {
            Finish.release();
            QTRY_VERIFY( Recorded( First ) );
            QCOMPARE( Engine->gains_, QList<double>{ -6.0 } );
            return;
        }
        if( Action == "pause" ) Session.PlayPause();
        if( Action == "mute" ) Session.SetMuted( true );
        if( Action == "off" ) Session.SetNormalize( false );
        if( Action == "next" ) { Session.Next(); QTRY_COMPARE( Engine->plays_, 2 ); }
        QCOMPARE( Engine->gain_, Action == "off" ? 0.0 : Action == "next" ? 1.0 : -6.0 );
        const auto Calls = Engine->gains_.size();
        Finish.release();
        QTest::qWait( 120 );
        QCOMPARE( Engine->gains_.size(), Calls );
    }

    void sessionNetworkSerialization()
    {
        QVERIFY( Configure() );
        QTemporaryDir Dir;
        const auto First = Dir.filePath( "first.wav" ), Next = Dir.filePath( "next.wav" );
        for( const auto& Path : { First, Next } ) QVERIFY( Tone( Path, { { 500, -18 } } ) );
        QSemaphore Reading, Release, Second;
        auto* Engine = new FakeEngine;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); },
            [&]( const QString& Path, qint64, qint64, MeasureMode, std::stop_token, const MeasureOptions& ) {
                if( Path == First )
                {
                    Reading.release();
                    // 취소 요청 뒤에도 동기 읽기가 잠시 끝나지 않는 경우.
                    Release.tryAcquire( 1, 1500 );
                }
                else Second.release();
                return LoudnessResult{ true, false, -19 };
            } );
        Session.Start( { Local( First, true ), Local( Next, true ) }, 0 );
        QVERIFY( Reading.tryAcquire( 1, 3000 ) );
        Session.Next();
        QVERIFY( !Second.tryAcquire( 1, 150 ) );
        Release.release();
        QVERIFY( Second.tryAcquire( 1, 3000 ) );
        QTRY_COMPARE( Engine->plays_, 1 );
        QCOMPARE( Engine->path_, Next );
    }

    void sessionSkipReleaseAndShutdown()
    {
        QVERIFY( Configure() );
        QTemporaryDir Dir;
        const auto Old = Dir.filePath( "old.wav" ), Next = Dir.filePath( "next.wav" );
        QVERIFY( Tone( Old, { { 500, -18 } } ) );
        QVERIFY( Tone( Next, { { 500, -18 } } ) );
        std::atomic_int Started = 0, Stopped = 0;
        auto* Engine = new FakeEngine;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); },
            [&]( const QString& Path, qint64, qint64, MeasureMode, std::stop_token Stop, const MeasureOptions& ) {
                if( Path == Next ) return LoudnessResult{ true, false, -19 };
                QFile File( Path );
                if( !File.open( QIODevice::ReadOnly ) ) return LoudnessResult{};
                ++Started;
                while( !Stop.stop_requested() ) QThread::msleep( 1 );
                QThread::msleep( 40 );
                ++Stopped;
                return LoudnessResult{ true, false, -25 };
            } );
        Session.Start( { Local( Old ), Local( Next ) }, 0 );
        QTRY_COMPARE( Started.load(), 1 );
        Session.Next();
        QTRY_COMPARE( Engine->plays_, 1 );
        QVERIFY( !Session.ReleaseIfTarget( { Old } ) );
        QCOMPARE( Stopped.load(), 1 );
        QCOMPARE( Session.State(), SessionState::Playing );
        QCOMPARE( Engine->gain_, 3.0 );
        Session.Previous();
        QTRY_COMPARE( Started.load(), 2 );
        QVERIFY( Session.ReleaseIfTarget( { Dir.path() } ) );
        QCOMPARE( Stopped.load(), 2 );
        QCOMPARE( Session.State(), SessionState::Idle );
        QVERIFY( QFile::rename( Old, Old + ".tmp" ) );
        QVERIFY( QFile::rename( Old + ".tmp", Old ) );
        Session.Start( { Local( Old ) }, 0 );
        QTRY_COMPARE( Started.load(), 3 );
        QElapsedTimer Timer; Timer.start();
        Session.Shutdown();
        qInfo() << "shutdown ms" << Timer.elapsed();
        QVERIFY( Timer.elapsed() < 2000 );
        QCOMPARE( Stopped.load(), 3 );
        QVERIFY( QFile::remove( Old ) );
        QCOMPARE( Engine->plays_, 1 );
    }

    void sessionMaterializedSource()
    {
        QVERIFY( Configure() );
        auto Provider = std::make_shared<hc::storage::test::MemoryProvider>();
        const auto Id = Provider->Add( Provider->Root(), "archived.wav", std::vector<std::byte>( 1024 ) );
        AudioTrack Track;
        Track.path_ = "memory:archive/archived.wav";
        Track.name_ = "archived.wav";
        Track.size_ = 1024;
        Track.source_ = std::make_shared<hc::storage::ProviderContentSource>( Provider, Provider->Stat( Id, {} ).get().Value() );
        const auto Hit = [&] {
            return std::async( std::launch::async, [&] {
                return LoudnessStore().Find( Track.path_, 0, -1, Track.size_, Track.modifiedUtcMs_ );
            } ).get();
        };
        auto* Engine = new FakeEngine;
        std::atomic_int Calls = 0;
        std::atomic_bool Reading = false;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); },
            [&]( const QString& File, qint64, qint64, MeasureMode, std::stop_token Stop, const MeasureOptions& ) {
                QFile Input( File );
                if( !Input.open( QIODevice::ReadOnly ) ) return LoudnessResult{};
                if( ++Calls == 3 )
                {
                    Reading = true;
                    while( !Stop.stop_requested() ) QThread::msleep( 1 );
                }
                return LoudnessResult{ true, false, -22 };
            } );
        Session.Start( { Track }, 0 );
        // 임시 파일 생성이 실패한 뒤에는 재생 신호가 오지 않는다.
        QTRY_VERIFY( Engine->plays_ || Session.State() == SessionState::Failed );
        QCOMPARE( Engine->plays_, 1 );
        const auto Temporary = Engine->path_;
        QVERIFY( QFileInfo::exists( Temporary ) );
        QVERIFY( !Hit() && !Recorded( Temporary ) );
        Track.modifiedUtcMs_ = 123;
        Session.Start( { Track }, 0 );
        QTRY_COMPARE( Engine->plays_, 2 );
        QTRY_VERIFY( Hit() );
        QTRY_VERIFY( !QFileInfo::exists( Temporary ) );
        Session.Start( { Track }, 0 );
        QTRY_COMPARE( Engine->plays_, 3 );
        QCOMPARE( Calls.load(), 2 );
        Track.modifiedUtcMs_ = 456;
        Session.Start( { Track }, 0 );
        QTRY_VERIFY( Reading.load() );
        const auto Busy = Engine->path_;
        QVERIFY( Session.ReleaseIfTarget( { Track.path_ } ) );
        QTRY_VERIFY( !QFileInfo::exists( Busy ) );
        QVERIFY( !Hit() );
    }

    void sessionQueuedResultAndFullFallback()
    {
        QVERIFY( Configure() );
        QTemporaryDir Dir;
        const auto First = Dir.filePath( "previous.wav" ), Next = Dir.filePath( "current.wav" );
        for( const auto& Path : { First, Next } ) QVERIFY( Tone( Path, { { 500, -18 } } ) );
        auto* Engine = new FakeEngine;
        QSemaphore Measured;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); },
            [&]( const QString& Path, qint64, qint64, MeasureMode Mode, std::stop_token, const MeasureOptions& ) {
                if( Path == First ) { Measured.release(); return LoudnessResult{ true, false, -30 }; }
                if( Mode == MeasureMode::Quick ) return LoudnessResult{};
                return LoudnessResult{ true, false, -20 };
            } );
        Session.Start( { Local( First ), Local( Next ) }, 0 );
        // GUI 이벤트를 처리하지 않고 기록 완료까지 기다려 이전 곡 결과를 큐에 남긴다.
        QVERIFY( Measured.tryAcquire( 1, 3000 ) );
        QElapsedTimer Timer; Timer.start();
        while( !Recorded( First ) && Timer.elapsed() < 3000 ) QThread::msleep( 10 );
        QVERIFY( Recorded( First ) );
        Session.Next();
        QTRY_COMPARE( Engine->plays_, 1 );
        QCOMPARE( Engine->gain_, 4.0 );
        QCOMPARE( Session.Gain().source_, GainSource::Measured );
        QCOMPARE( Engine->calls_, QStringList( { "open", "gain", "play" } ) );
        const auto Manual = Dir.filePath( "manual.wav" );
        QVERIFY( Tone( Manual, { { 500, -18 } } ) );
        Session.SetNormalize( false );
        Session.Start( { Local( Manual, true ) }, 0 );
        QCOMPARE( Engine->plays_, 2 );
        Session.PlayPause();
        Session.SetNormalize( true );
        QTRY_COMPARE( Session.Gain().source_, GainSource::Measured );
        QCOMPARE( Engine->gain_, 4.0 );
        QCOMPARE( Engine->plays_, 2 );
        QCOMPARE( Session.State(), SessionState::Paused );
    }

    void sessionPrefetch()
    {
        QVERIFY( Configure() );
        QTemporaryDir Dir;
        const auto First = Dir.filePath( "first.wav" ), Next = Dir.filePath( "next.wav" ), Last = Dir.filePath( "last.wav" );
        for( const auto& Path : { First, Next, Last } ) QVERIFY( Tone( Path, { { 500, -18 } } ) );
        std::atomic_int Quick = 0, Full = 0;
        std::atomic_bool Started = false, Closed = false;
        auto* Engine = new FakeEngine;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); },
            [&]( const QString& Path, qint64, qint64, MeasureMode Mode, std::stop_token Stop, const MeasureOptions& ) {
                if( Path == Next )
                {
                    if( Mode == MeasureMode::Quick ) { ++Quick; return LoudnessResult{}; }
                    ++Full;
                }
                if( Path == Last )
                {
                    QFile File( Path );
                    if( !File.open( QIODevice::ReadOnly ) ) return LoudnessResult{};
                    Started = true;
                    while( !Stop.stop_requested() ) QThread::msleep( 1 );
                    File.close();
                    Closed = true;
                }
                return LoudnessResult{ true, false, -18 };
            } );
        Session.SetPlaybackLease( [&]( const QString& Path ) -> std::shared_ptr<void> {
            if( Path == Last && Closed ) return {};
            return std::make_shared<int>( 0 );
        } );
        Session.SetAutoNext( false );
        Session.Start( { Local( First ), Local( Next, true ), Local( Last ) }, 0 );
        QTRY_COMPARE( Engine->plays_, 1 );
        QCOMPARE( Quick.load(), 0 );
        // 미리 재기가 시작되기 전에는 반복해서 스레드를 만들어 DB를 열지 않는다.
        QTRY_COMPARE( Full.load(), 1 );
        QTRY_VERIFY( Recorded( Next ) );
        QCOMPARE( Quick.load(), 1 );
        QCOMPARE( Full.load(), 1 );
        Session.Next();
        QTRY_COMPARE( Engine->plays_, 2 );
        QCOMPARE( Quick.load(), 1 );
        QTRY_VERIFY( Started.load() );
        QVERIFY( !Session.ReleaseIfTarget( { Last } ) );
        QVERIFY( Closed.load() );
        QVERIFY( QFile::remove( Last ) );
        QCOMPARE( Session.State(), SessionState::Playing );
        Session.Next();
        QCOMPARE( Session.State(), SessionState::Failed );
        QCOMPARE( Engine->plays_, 2 );
    }

    void sessionCuePrefetch()
    {
        QVERIFY( Configure() );
        QTemporaryDir Dir;
        const auto Image = Dir.filePath( "album.wav" );
        QVERIFY( Tone( Image, { { 4000, -12 }, { 2000, -23 } } ) );
        QFile Sheet( Dir.filePath( "album.cue" ) );
        QVERIFY( Sheet.open( QIODevice::WriteOnly ) );
        Sheet.write( R"(FILE "album.wav" WAVE
  TRACK 01 AUDIO
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    INDEX 01 00:04:00
)" );
        Sheet.close();
        hc::operations::JobScheduler Scheduler( std::make_shared<hc::commands::EventHub>() );
        auto* Engine = new FakeEngine;
        std::atomic_int Calls = 0;
        AudioSession Session( nullptr, [=] { return std::unique_ptr<FakeEngine>( Engine ); },
            [&]( const QString& File, qint64 Begin, qint64 End, MeasureMode Mode, std::stop_token Stop, const MeasureOptions& ) {
                ++Calls;
                return MeasureLoudness( File, Begin, End, Mode, Stop );
            } );
        Session.SetPlaybackLease( [&]( const QString& Path ) { return Scheduler.TryReadPath( Path.toStdString() ); } );
        Session.Start( { Local( Sheet.fileName() ) }, 0 );
        QTRY_COMPARE( Engine->plays_, 1 );
        QCOMPARE( Engine->end_, 4000 );
        QVERIFY( std::abs( Engine->gain_ + 4 ) < 0.1 );
        QTRY_COMPARE( Calls.load(), 2 );
        QTRY_VERIFY( Recorded( Image, 4000 ) );
        QCOMPARE( Engine->plays_, 1 );
        emit Engine->sigStateChanged( EngineState::Ended );
        QTRY_COMPARE( Engine->plays_, 2 );
        QCOMPARE( Engine->begin_, 4000 );
        QCOMPARE( Calls.load(), 2 );
        QVERIFY( std::abs( Engine->gain_ - 7 ) < 0.1 );
    }

    void normalization()
    {
        const NormalizeSettings Defaults;
        QVERIFY( Defaults.enabled_ && Defaults.network_ );
        QCOMPARE( Defaults.target_, -16 );
        QCOMPARE( NormalizeMethodFromName( "?" ), Defaults.method_ );
        QCOMPARE( NormalizeScopeFromName( "?" ), Defaults.scope_ );
        for( auto Method : { NormalizeMethod::TagFirst, NormalizeMethod::TagOnly, NormalizeMethod::Measure } )
            QCOMPARE( NormalizeMethodFromName( NormalizeMethodName( Method ) ), Method );
        for( auto Scope : { NormalizeScope::Auto, NormalizeScope::Track, NormalizeScope::Album } )
            QCOMPARE( NormalizeScopeFromName( NormalizeScopeName( Scope ) ), Scope );
        QCOMPARE( MeasuredGain( -16, -23 ).gainDb_, 7.0 );
        QCOMPARE( MeasuredGain( -16, -65, true ).source_, GainSource::Estimated );
        QCOMPARE( MeasuredGain( -16, -65 ).gainDb_, 12.0 );
        QCOMPARE( MeasuredGain( -18, 10 ).gainDb_, -24.0 );
        QCOMPARE( MeasuredGain( -16, qQNaN() ).source_, GainSource::Failed );
        QCOMPARE( MeasuredGain( -16, qInf() ).source_, GainSource::Failed );
        const GainTags Tags{ -6.5, -4 };
        using Scope = NormalizeScope;
        QCOMPARE( TagGain( -16, Scope::Auto, Tags ).gainDb_, -4.5 );
        QCOMPARE( TagGain( -16, Scope::Auto, Tags, false, -4.01 ).gainDb_, -2.0 );
        QCOMPARE( TagGain( -16, Scope::Auto, Tags, false, {}, -4 ).source_, GainSource::TagAlbum );
        QCOMPARE( TagGain( -16, Scope::Auto, Tags, true, -4 ).source_, GainSource::TagTrack );
        QCOMPARE( TagGain( -16, Scope::Auto, Tags, false, -4.011 ).source_, GainSource::TagTrack );
        QCOMPARE( TagGain( -16, Scope::Auto, { {}, -4 } ).source_, GainSource::NoTag );
        QCOMPARE( TagGain( -16, Scope::Track, { {}, -4 } ).source_, GainSource::TagAlbum );
        QCOMPARE( TagGain( -16, Scope::Album, { -5, {} } ).source_, GainSource::TagTrack );
        QCOMPARE( TagGain( -16, Scope::Album, Tags ).source_, GainSource::TagAlbum );
        QCOMPARE( TagGain( -16, Scope::Album, { -5, qInf() } ).source_, GainSource::Failed );
        QCOMPARE( TagGain( -16, Scope::Track, {} ).source_, GainSource::NoTag );
        QCOMPARE( AppliedVolume( 0, 12 ).volume_, 0.0 );
        const auto Capped = AppliedVolume( 0.5, 12 );
        QVERIFY( Capped.limited_ );
        QCOMPARE( Capped.volume_, 1.0 );
        QCOMPARE( Capped.gainDb_, 20 * std::log10( 2.0 ) );
        const auto Reduced = AppliedVolume( 0.5, -6 );
        QVERIFY( !Reduced.limited_ );
        QCOMPARE( Reduced.volume_, 0.5 * std::pow( 10.0, -0.3 ) );
        QCOMPARE( Reduced.gainDb_, -6.0 );
    }

    void cancelledBeforeOpen()
    {
        std::stop_source Stop;
        Stop.request_stop();
        const auto Result = MeasureLoudness( {}, 0, -1, MeasureMode::Full, Stop.get_token() );
        QVERIFY( Result.cancelled_ && !Result.success_ );
        const auto Tags = ReadGainTags( {}, Stop.get_token() );
        QVERIFY( !Tags.track_ && !Tags.album_ );
    }

    void levels()
    {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "levels.wav" );
        for( const int Rate : { 44100, 48000, 96000 } )
            for( const double Level : { -23.0, -33.0 } )
            {
                QVERIFY( Tone( Path, { { 3000, Level } }, Rate ) );
                const auto Result = MeasureLoudness( Path, 0, -1, MeasureMode::Full );
                QVERIFY( Result.success_ && !Result.estimated_ );
                QCOMPARE( Result.measuredMs_, 3000 );
                QVERIFY( std::abs( Result.lufs_ - Level ) <= 0.1 );
            }
        QVERIFY( Tone( Path, { { 10000, -43 }, { 10000, -23 }, { 10000, -43 } } ) );
        const auto Gated = MeasureLoudness( Path, 0, -1, MeasureMode::Full );
        QVERIFY( Gated.success_ && std::abs( Gated.lufs_ + 23 ) <= 0.1 );
    }

    void reference_data()
    {
        QTest::addColumn<QString>( "Extension" );
        QTest::addColumn<QStringList>( "Options" );
        QTest::newRow( "-23" ) << "wav" << QStringList{};
        QTest::newRow( "-33" ) << "wav" << QStringList{};
        QTest::newRow( "stereo" ) << "wav" << QStringList{};
        QTest::newRow( "mono" ) << "wav" << QStringList{ "-ac", "1" };
        QTest::newRow( "5.1" ) << "wav" << QStringList{ "-af", "pan=5.1|FL=c0|FR=c1|FC=c0|LFE=8*c1|BL=c0|BR=c1" };
        QTest::newRow( "flac" ) << "flac" << QStringList{ "-ar", "96000" };
        QTest::newRow( "mp3" ) << "mp3" << QStringList{ "-ar", "44100" };
        QTest::newRow( "aac" ) << "m4a" << QStringList{};
        QTest::newRow( "opus" ) << "opus" << QStringList{};
    }

    void reference()
    {
        if( !QFileInfo::exists( Ffmpeg ) ) QSKIP( "FFmpeg unavailable" );
        QFETCH( QString, Extension );
        QFETCH( QStringList, Options );
        QTemporaryDir Dir;
        const auto Source = Dir.filePath( "source.wav" ), Path = Dir.filePath( "result." + Extension );
        const QByteArray Row = QTest::currentDataTag();
        if( Row.startsWith( '-' ) )
            QVERIFY( Tone( Source, { { 3000, Row.toDouble() } } ) );
        else
            QVERIFY( Tone( Source, { { 4000, -23 }, { 3000, -33 }, { 2000, -53 } } ) );
        QVERIFY( RunFfmpeg( QStringList{ "-i", Source } + Options + QStringList{ Path } ) );
        const auto Result = MeasureLoudness( Path, 0, -1, MeasureMode::Full );
        QVERIFY( Result.success_ );
        CompareReference( Path, Result.lufs_ );
    }

    void gainTags_data()
    {
        QTest::addColumn<QString>( "Extension" );
        QTest::addColumn<QStringList>( "Options" );
        QTest::newRow( "FLAC" ) << "flac" << QStringList{};
        QTest::newRow( "ID3" ) << "mp3" << QStringList{};
        QTest::newRow( "MP4" ) << "m4a" << QStringList{ "-movflags", "use_metadata_tags" };
        QTest::newRow( "Opus" ) << "opus" << QStringList{};
        QTest::newRow( "invalid" ) << "flac" << QStringList{};
    }

    void gainTags()
    {
        if( !QFileInfo::exists( Ffmpeg ) ) QSKIP( "FFmpeg unavailable" );
        QFETCH( QString, Extension );
        QFETCH( QStringList, Options );
        QTemporaryDir Dir;
        const auto Source = Dir.filePath( "source.wav" ), Path = Dir.filePath( "result." + Extension );
        QVERIFY( Tone( Source, { { 1000, -23 } } ) );
        const bool Opus = Extension == "opus", Invalid = QByteArray( QTest::currentDataTag() ) == "invalid";
        const QString Track = Opus ? "R128_TRACK_GAIN=-1536" : Invalid ? "ReplayGain_Track_Gain=52 dB" : "ReplayGain_Track_Gain=  -6,48 dB  ";
        const QString Album = Opus ? "R128_ALBUM_GAIN=128" : Invalid ? "REPLAYGAIN_ALBUM_GAIN=-52" : "REPLAYGAIN_ALBUM_GAIN=+3.25";
        QVERIFY( RunFfmpeg( QStringList{ "-i", Source, "-metadata", Track, "-metadata", Album } + Options + QStringList{ Path } ) );
        const auto Tags = ReadGainTags( Path );
        if( Invalid )
        {
            QVERIFY( !Tags.track_ && !Tags.album_ );
            return;
        }
        QVERIFY( Tags.track_ && Tags.album_ );
        QCOMPARE( *Tags.track_, Opus ? -1.0 : -6.48 );
        QCOMPARE( *Tags.album_, Opus ? 5.5 : 3.25 );
    }

    void sections()
    {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "parts.wav" );
        QVERIFY( Tone( Path, { { 12000, -14 }, { 42000, -33 }, { 2000, -9 } } ) );
        const auto Full = MeasureLoudness( Path, 12000, 54000, MeasureMode::Full );
        QVERIFY( Full.success_ && std::abs( Full.lufs_ + 33 ) <= 0.1 );
        QCOMPARE( Full.measuredMs_, 42000 );
        const auto Quick = MeasureLoudness( Path, 12000, 54000, MeasureMode::Quick );
        QVERIFY( Quick.success_ && Quick.estimated_ );
        QCOMPARE( Quick.measuredMs_, 30000 );
        QVERIFY( std::abs( Quick.lufs_ - Full.lufs_ ) <= 0.1 );
        const auto Short = MeasureLoudness( Path, 12000, 52000, MeasureMode::Quick );
        QVERIFY( Short.success_ && !Short.estimated_ );
        QCOMPARE( Short.measuredMs_, 40000 );
        const auto Last = MeasureLoudness( Path, 54000, -1, MeasureMode::Full );
        QVERIFY( Last.success_ && std::abs( Last.lufs_ + 9 ) <= 0.1 );
        QVERIFY( !MeasureLoudness( Path, 0, 399, MeasureMode::Full ).success_ );
        QVERIFY( MeasureLoudness( Path, 0, 400, MeasureMode::Full ).success_ );
        QVERIFY( !MeasureLoudness( Path, 500, 400, MeasureMode::Full ).success_ );
    }

    void approximateDuration_data()
    {
        QTest::addColumn<QString>( "Extension" );
        QTest::addColumn<QStringList>( "Options" );
        QTest::newRow( "VBR MP3" ) << "mp3" << QStringList{ "-c:a", "libmp3lame", "-q:a", "2", "-write_xing", "0" };
        QTest::newRow( "ADTS" ) << "aac" << QStringList{ "-c:a", "aac", "-f", "adts" };
        QTest::newRow( "truncated FLAC" ) << "flac" << QStringList{};
    }

    void approximateDuration()
    {
        if( !QFileInfo::exists( Ffmpeg ) ) QSKIP( "FFmpeg unavailable" );
        QFETCH( QString, Extension );
        QFETCH( QStringList, Options );
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "estimated." + Extension );
        QVERIFY( RunFfmpeg( QStringList{ "-f", "lavfi", "-i", "sine=frequency=1000:sample_rate=44100:duration=84", "-ac", "2" }
                            + Options + QStringList{ Path } ) );
        if( Extension == "flac" )
            QVERIFY( QFile::resize( Path, QFileInfo( Path ).size() / 2 ) );
        const auto Result = MeasureLoudness( Path, 0, -1, MeasureMode::Quick );
        qInfo() << "header duration, measured ms" << Result.measuredMs_;
        QVERIFY( Result.success_ && Result.estimated_ && Result.measuredMs_ >= 15000 && Result.measuredMs_ <= 30000 );
        QVERIFY( std::abs( Result.lufs_ + 21 ) < 1 );
        if( Extension == "flac" )
        {
            QCOMPARE( Result.measuredMs_, 15000 );
            QVERIFY( QFile::resize( Path, QFileInfo( Path ).size() / 2 ) );
            QVERIFY( !MeasureLoudness( Path, 0, -1, MeasureMode::Quick ).success_ );
        }
        else
        {
            // CUE 끝을 실제보다 뒤로 잡아 추정 길이 오차와 구간 중간 EOF를 재현한다.
            const auto Partial = MeasureLoudness( Path, 0, 144000, MeasureMode::Quick );
            qInfo() << "overestimated duration, measured ms" << Partial.measuredMs_;
            QVERIFY( Partial.success_ && Partial.estimated_ && Partial.measuredMs_ >= 15000 && Partial.measuredMs_ < 25000 );
            QVERIFY( !MeasureLoudness( Path, 0, 300000, MeasureMode::Quick ).success_ );
        }
    }

    void partialQuickWindow()
    {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "partial.wav" );
        // 100초로 알려진 구간의 네 번째 표본은 55~60초다. 그 중 2초만 남아 있다.
        QVERIFY( Tone( Path, { { 57000, -23 } } ) );
        const auto Partial = MeasureLoudness( Path, 0, 100000, MeasureMode::Quick );
        QVERIFY( Partial.success_ && Partial.estimated_ );
        QCOMPARE( Partial.measuredMs_, 17000 );
        QVERIFY( Tone( Path, { { 44999, -23 } } ) );
        QVERIFY( !MeasureLoudness( Path, 0, 100000, MeasureMode::Quick ).success_ );
    }

    void changingFormat()
    {
        if( !QFileInfo::exists( Ffmpeg ) ) QSKIP( "FFmpeg unavailable" );
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "joined.aac" );
        QFile Joined( Path );
        QVERIFY( Joined.open( QIODevice::WriteOnly ) );
        for( const auto Rate : { 44100, 48000 } )
        {
            const auto Part = Dir.filePath( "part.aac" );
            QVERIFY( RunFfmpeg( { "-f", "lavfi", "-i", QString( "sine=frequency=1000:sample_rate=%1:duration=6" ).arg( Rate ),
                                  "-ac", Rate == 44100 ? "2" : "1", "-c:a", "aac", "-f", "adts", Part } ) );
            QFile Input( Part );
            QVERIFY( Input.open( QIODevice::ReadOnly ) );
            QCOMPARE( Joined.write( Input.readAll() ), Input.size() );
        }
        Joined.close();
        const auto Full = MeasureLoudness( Path, 0, -1, MeasureMode::Full );
        qInfo() << "format change, measured ms" << Full.measuredMs_;
        QVERIFY( Full.success_ && Full.measuredMs_ >= 12000 && Full.measuredMs_ <= 12100 );
        CompareReference( Path, Full.lufs_, 0.5 );
        const auto Section = MeasureLoudness( Path, 4500, 8500, MeasureMode::Full );
        QVERIFY( Section.success_ && !Section.estimated_ );
        QCOMPARE( Section.measuredMs_, 4000 );
    }

    void damaged()
    {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "bad.wav" );
        for( const double Bad : { 10.0, double( qQNaN() ), double( qInf() ) } )
        {
            QVERIFY( Tone( Path, { { 10000, -23 }, { 10000, Bad }, { 10000, -23 } } ) );
            const auto Result = MeasureLoudness( Path, 0, -1, MeasureMode::Full );
            QVERIFY( Result.success_ && std::abs( Result.lufs_ + 23 ) <= 0.1 );
            QCOMPARE( Result.measuredMs_, 20000 );
        }
        QVERIFY( Tone( Path, { { 20000, 10 }, { 10000, -23 } } ) );
        QVERIFY( !MeasureLoudness( Path, 0, -1, MeasureMode::Full ).success_ );
        QVERIFY( Tone( Path, { { 1000, -85 } } ) );
        QVERIFY( !MeasureLoudness( Path, 0, -1, MeasureMode::Full ).success_ );
    }

    void cancelAndParallel()
    {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "interrupt.wav" );
        QVERIFY( Tone( Path, { { 120000, -23 } } ) );
        auto Full = std::async( std::launch::async, [&] { return MeasureLoudness( Path, 0, -1, MeasureMode::Full ); } );
        const auto Quick = MeasureLoudness( Path, 0, -1, MeasureMode::Quick );
        const auto Other = Full.get();
        QVERIFY( Quick.success_ && Other.success_ && std::abs( Quick.lufs_ - Other.lufs_ ) < 0.1 );
        LoudnessResult Result;
        std::jthread Task( [&]( std::stop_token Token ) { Result = MeasureLoudness( Path, 0, -1, MeasureMode::Full, Token ); } );
        QThread::msleep( 10 );
        QElapsedTimer Timer;
        Timer.start();
        Task.request_stop();
        Task.join();
        const auto Elapsed = Timer.nsecsElapsed();
        qInfo() << "cancel ms" << Elapsed / 1e6;
        QVERIFY( !Result.success_ && Result.cancelled_ && Elapsed < 2000000000 );
        QVERIFY( QFile::remove( Path ) );
    }

    void store()
    {
        QTemporaryDir Dir;
        const auto Database = Dir.filePath( "cache/loudness.db" );
        const LoudnessStore Store( Database );
        const QString Path = "C:/SecretFolder/song.wav";
        QVERIFY( Store.Put( Path, 0, -1, 10, 20, { -23, false } ) );
        QVERIFY( Store.Put( Path, 0, -1, 10, 20, { -20, true } ) );
        const auto Match = Store.Find( "c:\\secretfolder\\.\\SONG.WAV", 0, -1, 10, 20 );
        QVERIFY( Match && !Match->estimated_ && Match->lufs_ == -23 );
        QVERIFY( !Store.Find( Path, 0, -1, 11, 20 ) );
        QVERIFY( !Store.Find( Path, 0, -1, 10, 21 ) );
        QVERIFY( !Store.Find( Path, 0, 3000, 10, 20 ) );
        QVERIFY( !Store.Find( Path, 1, -1, 10, 20 ) );
        QVERIFY( Store.Put( Path, 0, -1, 11, 21, { -22, true } ) );
        const auto Changed = Store.Find( Path, 0, -1, 11, 21 );
        QVERIFY( Changed && Changed->estimated_ && Changed->lufs_ == -22 );
        QVERIFY( Store.Put( Path, 0, 3000, 11, 21, { -20, false } ) );
        QCOMPARE( Store.Count(), 2 );
        QFile File( Database );
        QVERIFY( File.open( QIODevice::ReadOnly ) );
        QVERIFY( !File.readAll().toLower().contains( "secretfolder" ) );
        File.close();
        QVERIFY( Store.Clear() );
        QCOMPARE( Store.Count(), 0 );
        QVERIFY( File.open( QIODevice::WriteOnly | QIODevice::Truncate ) );
        File.write( "broken database" );
        File.close();
        QVERIFY( Store.Put( Path, 0, -1, 10, 20, { -23, false } ) );
        QCOMPARE( Store.Count(), 1 );
        QVERIFY( !LoudnessStore( Database + "/invalid.db" ).Put( Path, 0, -1, 10, 20, { -23, false } ) );
    }

    void storeLimit()
    {
        QTemporaryDir Dir;
        const auto Database = Dir.filePath( "loudness.db" );
        const LoudnessStore Store( Database );
        QVERIFY( Store.Put( "old", 0, -1, 1, 1, { -23 } ) );
        QVERIFY( Store.Put( "recent", 0, -1, 2, 1, { -20 } ) );
        QVERIFY( Store.Put( "version", 0, -1, 3, 1, { -30 } ) );
        {
            auto Db = QSqlDatabase::addDatabase( "QSQLITE", "audio-fixture" );
            Db.setDatabaseName( Database );
            QVERIFY( Db.open() );
            QSqlQuery Query( Db );
            QVERIFY( Query.exec( "UPDATE loudness SET used=0,revision=CASE size WHEN 3 THEN 0 ELSE revision END" ) );
            QVERIFY( Query.exec( "WITH RECURSIVE seq(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM seq WHERE n<99997) "
                                 "INSERT INTO loudness SELECT randomblob(32),1,1,1,-23,0,n FROM seq" ) );
        }
        QSqlDatabase::removeDatabase( "audio-fixture" );
        QCOMPARE( Store.Count(), 100000 );
        QVERIFY( Store.Find( "recent", 0, -1, 2, 1 ) );
        QVERIFY( !Store.Find( "version", 0, -1, 3, 1 ) );
        QVERIFY( Store.Put( "new", 0, -1, 1, 1, { -22 } ) );
        QCOMPARE( Store.Count(), 100000 );
        QVERIFY( !Store.Find( "old", 0, -1, 1, 1 ) );
        QVERIFY( Store.Find( "recent", 0, -1, 2, 1 ) );
        QVERIFY( Store.Find( "new", 0, -1, 1, 1 ) );
    }

    void storeParallel()
    {
        QTemporaryDir Dir;
        const LoudnessStore Store( Dir.filePath( "shared.db" ) );
        QVERIFY( Store.Clear() );
        const auto Write = [&]( bool Estimate ) {
            for( int I = 0; I < 30; ++I )
            {
                const auto Path = QString::number( I );
                if( !Store.Put( Path, 0, -1, 123, 456, { Estimate ? -17.0 : -23.0, Estimate } ) ) return false;
            }
            return true;
        };
        auto Other = std::async( std::launch::async, Write, true );
        QVERIFY( Write( false ) );
        QVERIFY( Other.get() );
        QCOMPARE( Store.Count(), 30 );
        for( int I = 0; I < 30; ++I )
        {
            const auto Match = Store.Find( QString::number( I ), 0, -1, 123, 456 );
            QVERIFY( Match && !Match->estimated_ && Match->lufs_ == -23 );
        }
    }

    void fourMinutes_data()
    {
        QTest::addColumn<QString>( "Extension" );
        QTest::newRow( "FLAC" ) << "flac";
        QTest::newRow( "MP3" ) << "mp3";
    }

    void fourMinutes()
    {
        if( !QFileInfo::exists( Ffmpeg ) ) QSKIP( "FFmpeg unavailable" );
        QFETCH( QString, Extension );
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "four." + Extension );
        QVERIFY( RunFfmpeg( { "-f", "lavfi", "-i", "sine=frequency=1000:sample_rate=44100:duration=240", "-ac", "2", Path } ) );
        QElapsedTimer Timer;
        Timer.start();
        const auto Full = MeasureLoudness( Path, 0, -1, MeasureMode::Full );
        const auto FullMs = Timer.nsecsElapsed() / 1e6;
        Timer.restart();
        const auto Quick = MeasureLoudness( Path, 0, -1, MeasureMode::Quick );
        qInfo() << "Full ms" << FullMs << "Quick ms" << Timer.nsecsElapsed() / 1e6 << "LUFS" << Full.lufs_ << Quick.lufs_;
        QVERIFY( Full.success_ && Quick.success_ && Quick.estimated_ );
        QCOMPARE( Quick.measuredMs_, 30000 );
        QVERIFY( std::abs( Full.lufs_ - Quick.lufs_ ) <= 0.1 );
    }

    void quickProgress()
    {
        QTemporaryDir Dir;
        const auto Path = Dir.filePath( "order.wav" );
        // 100초의 여섯 구간은 10, 25, 40, 55, 70, 85초에서 시작한다. 짝수 번째 구간만 작다.
        QVERIFY( Tone( Path, { { 25000, -12 }, { 5000, -28 }, { 25000, -12 }, { 5000, -28 },
                               { 25000, -12 }, { 5000, -28 }, { 10000, -12 } } ) );
        int Reports = 0;
        LoudnessResult Interim;
        MeasureOptions Options;
        Options.interim_ = [&]( const LoudnessResult& Value ) { Interim = Value; ++Reports; };
        const auto Result = MeasureLoudness( Path, 0, -1, MeasureMode::Quick, {}, Options );
        QVERIFY( Result.success_ && Result.estimated_ );
        QCOMPARE( Result.measuredMs_, 30000 );
        QCOMPARE( Reports, 1 );
        QVERIFY( Interim.success_ && Interim.estimated_ );
        QCOMPARE( Interim.measuredMs_, 15000 );
        QVERIFY( std::abs( Interim.lufs_ + 28 ) < 0.1 );
        QVERIFY( Result.lufs_ > Interim.lufs_ + 10 );
        Reports = 0;
        const auto Short = MeasureLoudness( Path, 0, 24000, MeasureMode::Quick, {}, Options );
        QVERIFY( Short.success_ && !Short.estimated_ );
        QCOMPARE( Reports, 1 );
        QCOMPARE( Interim.measuredMs_, 15000 );
        QVERIFY( std::abs( Interim.lufs_ - Short.lufs_ ) < 0.1 );
    }

    void networkReads()
    {
        if( !QFileInfo::exists( Ffmpeg ) ) QSKIP( "FFmpeg unavailable" );
        QTemporaryDir Dir;
        const auto Folder = Dir.filePath( QString( "긴경로/" ).repeated( 65 ) );
        QVERIFY( QDir().mkpath( Folder ) );
        for( const auto* Extension : { ".flac", ".mp3" } )
        {
            const auto Temp = Dir.filePath( QString( "noise" ) + Extension );
            const auto Path = Folder + "시험" + Extension;
            QVERIFY( RunFfmpeg( { "-f", "lavfi", "-i", "anoisesrc=d=120:r=44100:a=0.1:seed=42", "-ac", "2", "-sample_fmt",
                                  QString( Extension ) == ".flac" ? "s16" : "fltp", Temp } ) );
            const auto LocalResult = MeasureLoudness( Temp, 0, -1, MeasureMode::Quick );
            QVERIFY( LocalResult.success_ );
            QVERIFY( QFile::rename( Temp, Path ) );
            MeasureOptions Options;
            Options.network_ = true;
            for( int Size : { 32, 256, 0 } )
            {
                Options.bufferSize_ = ( Size ? Size : 256 ) * 1024;
                Options.seekSize_ = ( Size ? Size : 32 ) * 1024;
                int Reads = 0, Bytes = 0;
                QElapsedTimer Clock; Clock.start();
                qint64 Interim = -1, Accepted = 0;
                Options.interim_ = [&]( const LoudnessResult& Part ) { Interim = Clock.elapsed(); Accepted = Part.measuredMs_; };
                Options.read_ = [&]( int Count ) {
                    ++Reads; Bytes += Count;
                    QThread::usleep( 17000 + Count / 10 );
                };
                const auto Quick = MeasureLoudness( Path, 0, -1, MeasureMode::Quick, {}, Options );
                qInfo() << Extension << Size << "reads" << Reads << "bytes" << Bytes << "interim" << Interim << "ms" << Clock.elapsed();
                QVERIFY( Quick.success_ && Quick.estimated_ && Interim >= 0 );
                QCOMPARE( Accepted, 15000 );
                QCOMPARE( Quick.measuredMs_, 30000 );
                QVERIFY( std::abs( Quick.lufs_ - LocalResult.lufs_ ) < 0.01 );
            }
            std::stop_source Cancel;
            Options.interim_ = {};
            Options.read_ = [&]( int ) { Cancel.request_stop(); };
            QVERIFY( MeasureLoudness( Path, 0, -1, MeasureMode::Quick, Cancel.get_token(), Options ).cancelled_ );
            QVERIFY( QFile::remove( Path ) );
        }
    }

    void loudnessReport()
    {
        const auto Files = qEnvironmentVariable( "HC_LOUDNESS_FILES" ).split( ';', Qt::SkipEmptyParts );
        if( Files.isEmpty() ) QSKIP( "HC_LOUDNESS_FILES unset" );
        const auto Destination = qEnvironmentVariable( "HC_LOUDNESS_REPORT" );
        QVERIFY( !Destination.isEmpty() );
        QJsonArray Report;
        for( const auto& Path : Files )
        {
            QVERIFY( QFileInfo( Path ) != QFileInfo( Destination ) );
            QElapsedTimer Timer;
            Timer.start();
            if( qEnvironmentVariable( "HC_LOUDNESS_MODE" ) == "quick" )
            {
                QJsonObject Row{ { "index", int( Report.size() ) + 1 }, { "openMs", QJsonValue::Null }, { "interimMs", QJsonValue::Null } };
                MeasureOptions Options;
                Options.network_ = true;
                Options.opened_ = [&] { Row["openMs"] = Timer.nsecsElapsed() / 1e6; };
                Options.interim_ = [&]( const LoudnessResult& Partial ) {
                    Row["interimMs"] = Timer.nsecsElapsed() / 1e6;
                    Row["interimLufs"] = Partial.lufs_;
                };
                const auto Result = MeasureLoudness( Path, 0, -1, MeasureMode::Quick, {}, Options );
                Row["quickMs"] = Timer.nsecsElapsed() / 1e6;
                Row["quickLufs"] = Result.success_ ? QJsonValue( Result.lufs_ ) : QJsonValue::Null;
                Row["quickMeasuredMs"] = Result.measuredMs_;
                Row["quickEstimated"] = Result.estimated_;
                Report.append( Row );
                continue;
            }
            const auto Tags = ReadGainTags( Path );
            QJsonObject Row{ { "index", int( Report.size() ) + 1 }, { "tagMs", Timer.nsecsElapsed() / 1e6 },
                             { "trackDb", Tags.track_ ? QJsonValue( *Tags.track_ ) : QJsonValue::Null },
                             { "albumDb", Tags.album_ ? QJsonValue( *Tags.album_ ) : QJsonValue::Null } };
            for( const auto Mode : { MeasureMode::Full, MeasureMode::Quick } )
            {
                const QString Name = Mode == MeasureMode::Full ? "full" : "quick";
                Timer.restart();
                const auto Result = MeasureLoudness( Path, 0, -1, Mode );
                Row[Name + "Ms"] = Timer.nsecsElapsed() / 1e6;
                Row[Name + "Lufs"] = Result.success_ ? QJsonValue( Result.lufs_ ) : QJsonValue::Null;
                Row[Name + "MeasuredMs"] = Result.measuredMs_;
                Row[Name + "Estimated"] = Result.estimated_;
            }
            Report.append( Row );
        }
        QSaveFile File( Destination );
        QVERIFY( File.open( QIODevice::WriteOnly ) );
        const auto Bytes = QJsonDocument( Report ).toJson();
        QCOMPARE( File.write( Bytes ), Bytes.size() );
        QVERIFY( File.commit() );
    }

    void extensions()
    {
        QCOMPARE(ParseExtensions(" .MP3, flac;*.Opus  wav,,mp3 "), (QStringList{"mp3", "flac", "opus", "wav"}));
        const auto Defaults = DefaultExtensions();
        QVERIFY(Defaults.contains("flac") && Defaults.contains("dsf") && !Defaults.contains("mid") && !Defaults.contains("xm"));
        QVERIFY(IsPlayable("a.b.FLAC", Defaults));
        QVERIFY(IsPlayable("track.TAK", Defaults));
        QVERIFY(IsPlayable("album.CUE", Defaults));
        QVERIFY(!IsPlayable("album.CUE", Defaults, false));
        QVERIFY(!IsPlayable("flac", Defaults));
        QVERIFY(!IsPlayable(".flac", Defaults));
        QVERIFY(!IsPlayable("song.", Defaults));
        QVERIFY(!IsPlayable("song.mid", Defaults));
    }
    void cueExtensionMigration()
    {
        auto Old = hc::defaults::AudioPreview();
        Old["version"] = 2;
        Old["extensions"] = DefaultExtensionText().chopped(4);
        QCOMPARE(hc::defaults::MigrateAudioPreview(Old)["extensions"].toString(), DefaultExtensionText());
        Old["extensions"] = "flac,wav";
        QCOMPARE(hc::defaults::MigrateAudioPreview(Old)["extensions"].toString(), QString("flac,wav"));
    }
    void durations()
    {
        QCOMPARE(FormatDuration(0), QString("0:00"));
        QCOMPARE(FormatDuration(59999), QString("0:59"));
        QCOMPARE(FormatDuration(296000), QString("4:56"));
        QCOMPARE(FormatDuration(3600000), QString("1:00:00"));
        QCOMPARE(FormatDuration(3725000), QString("1:02:05"));
        QCOMPARE(FormatDuration(-1), QString("-:--"));
    }
    void nextAndPrevious()
    {
        AudioQueue Queue; Queue.Reset(Tracks(3), 1);
        QCOMPARE(Queue.CurrentIndex(), qsizetype(1));
        QCOMPARE(Queue.Next(), std::optional<qsizetype>(2));
        QCOMPARE(Queue.Previous(1000), std::optional<qsizetype>(0));
        // 3초가 지나면 같은 곡을 처음부터.
        QCOMPARE(Queue.Previous(3500), std::optional<qsizetype>(1));
        Queue.Select(2);
        QCOMPARE(Queue.Next(), std::nullopt);
        QCOMPARE(Queue.NextAfterEnd(), std::nullopt);
        Queue.SetRepeat(RepeatMode::Folder);
        QCOMPARE(Queue.Next(), std::optional<qsizetype>(0));
        Queue.SetRepeat(RepeatMode::One);
        QCOMPARE(Queue.NextAfterEnd(), std::optional<qsizetype>(2));
        QCOMPARE(Queue.Next(), std::nullopt);
        Queue.Select(0); Queue.SetRepeat(RepeatMode::Off);
        QCOMPARE(Queue.Previous(0), std::optional<qsizetype>(0));
        Queue.SetRepeat(RepeatMode::Folder);
        QCOMPARE(Queue.Previous(0), std::optional<qsizetype>(2));
        QCOMPARE(RepeatModeFromName(RepeatModeName(RepeatMode::One)), RepeatMode::One);
        QCOMPARE(RepeatModeFromName("bogus"), RepeatMode::Off);
    }
    void shuffle()
    {
        AudioQueue Queue; Queue.Reset(Tracks(12), 5);
        Queue.SetShuffle(true, 42);
        const auto Order = Queue.Order();
        QCOMPARE(Order.size(), size_t(12));
        QCOMPARE(Order.front(), qsizetype(5));
        QCOMPARE(std::set<qsizetype>(Order.begin(), Order.end()).size(), size_t(12));
        AudioQueue Same; Same.Reset(Tracks(12), 5); Same.SetShuffle(true, 42);
        QCOMPARE(Same.Order(), Order);
        // 다음 곡은 섞인 순서를 따른다.
        QCOMPARE(Queue.Next(), std::optional<qsizetype>(Order[1]));
        Queue.SetShuffle(false, 0);
        QCOMPARE(Queue.CurrentIndex(), qsizetype(5));
        QCOMPARE(Queue.Next(), std::optional<qsizetype>(6));
    }
    void emptyQueue()
    {
        AudioQueue Queue; Queue.Reset({}, 0);
        QVERIFY(Queue.IsEmpty()); QVERIFY(!Queue.Current());
        QCOMPARE(Queue.Next(), std::nullopt); QCOMPARE(Queue.Previous(0), std::nullopt);
        Queue.Reset(Tracks(2), 9);
        QCOMPARE(Queue.CurrentIndex(), qsizetype(1));
    }
};

int main( int Argc, char** Argv )
{
    QStandardPaths::setTestModeEnabled( true );
    QTemporaryDir Config;
    if( !Config.isValid() ) return 91;
    qputenv( "HC_AUDIO_LOUDNESS_DIR", Config.filePath( "loudness" ).toUtf8() );
    auto Option = QByteArray( "--config-dir" ), Path = Config.path().toUtf8();
    char* Args[]{ Argv[0], Option.data(), Path.data(), nullptr };
    int Count = 3;
    QCoreApplication App( Count, Args );
    if( hc::settings::Paths().directory_ != Config.path() ) return 92;
    AudioTests Tests;
    return QTest::qExec( &Tests, Argc, Argv );
}
#include "tstAudio.moc"
