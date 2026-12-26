#pragma once

#include <QString>
#include <algorithm>
#include <cmath>
#include <optional>

namespace hc::audio
{
    enum class NormalizeMethod { TagFirst, TagOnly, Measure };
    enum class NormalizeScope { Auto, Track, Album };

    struct NormalizeSettings
    {
        bool            enabled_ = true;
        NormalizeMethod method_ = NormalizeMethod::Measure;
        int             target_ = -16;
        NormalizeScope  scope_ = NormalizeScope::Auto;
        bool            network_ = true;
        bool operator==( const NormalizeSettings& ) const = default;
    };

    inline QString NormalizeMethodName( NormalizeMethod Method )
    {
        return Method == NormalizeMethod::TagFirst ? QStringLiteral( "tagFirst" ) :
               Method == NormalizeMethod::TagOnly ? QStringLiteral( "tagOnly" ) : QStringLiteral( "measure" );
    }
    inline NormalizeMethod NormalizeMethodFromName( const QString& Name )
    {
        return Name == "tagFirst" ? NormalizeMethod::TagFirst : Name == "tagOnly" ? NormalizeMethod::TagOnly : NormalizeMethod::Measure;
    }
    inline QString NormalizeScopeName( NormalizeScope Scope )
    {
        return Scope == NormalizeScope::Track ? QStringLiteral( "track" ) :
               Scope == NormalizeScope::Album ? QStringLiteral( "album" ) : QStringLiteral( "auto" );
    }
    inline NormalizeScope NormalizeScopeFromName( const QString& Name )
    {
        return Name == "track" ? NormalizeScope::Track : Name == "album" ? NormalizeScope::Album : NormalizeScope::Auto;
    }

    enum class GainSource { Off, Pending, TagTrack, TagAlbum, Measured, Estimated, NoTag, NetworkSkipped, Failed };

    struct GainDecision
    {
        GainSource source_ = GainSource::Off;
        double     gainDb_ = 0;
    };

    struct GainTags
    {
        std::optional<double> track_, album_;
    };

    inline GainDecision LimitedGain( GainSource Source, double Db )
    {
        if( !std::isfinite( Db ) ) return { GainSource::Failed };
        return { Source, std::clamp( Db, -24.0, 12.0 ) };
    }

    inline GainDecision MeasuredGain( int Target, double Lufs, bool Estimated = false )
    {
        return LimitedGain( Estimated ? GainSource::Estimated : GainSource::Measured, Target - Lufs );
    }

    // 이웃은 무작위 재생 순서가 아닌 대기열의 화면 순서로 받는다.
    inline GainDecision TagGain( int Target, NormalizeScope Scope, const GainTags& Tags, bool Shuffle = false,
                                 std::optional<double> PreviousAlbum = {}, std::optional<double> NextAlbum = {} )
    {
        const auto Matches = [&]( std::optional<double> Other ) {
            return Other && Tags.album_ && std::abs( *Other - *Tags.album_ ) <= 0.01 + 1e-12;
        };
        const bool Album = Scope == NormalizeScope::Album || ( Scope == NormalizeScope::Track && !Tags.track_ ) ||
            ( Scope == NormalizeScope::Auto && !Shuffle && ( Matches( PreviousAlbum ) || Matches( NextAlbum ) ) );
        if( Album && Tags.album_ ) return LimitedGain( GainSource::TagAlbum, *Tags.album_ + Target + 18.0 );
        if( Tags.track_ ) return LimitedGain( GainSource::TagTrack, *Tags.track_ + Target + 18.0 );
        return { GainSource::NoTag };
    }

    struct VolumeResult
    {
        double volume_ = 0, gainDb_ = 0;
        bool   limited_ = false;
    };

    inline VolumeResult AppliedVolume( double Volume, double GainDb )
    {
        if( !( Volume > 0 ) ) return {};
        if( !std::isfinite( GainDb ) ) GainDb = 0;
        const double Linear = Volume * std::pow( 10.0, GainDb / 20.0 );
        if( Linear > 1 ) return { 1, -20 * std::log10( Volume ), true };
        return { Linear, GainDb, false };
    }
}
