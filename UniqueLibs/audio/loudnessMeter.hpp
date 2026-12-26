#pragma once
#include "loudness.hpp"
#include <functional>
#include <stop_token>

namespace hc::audio
{
    enum class MeasureMode { Full, Quick };

    struct LoudnessResult
    {
        bool   success_ = false, cancelled_ = false;
        double lufs_ = 0;
        bool   estimated_ = false;
        qint64 measuredMs_ = 0;
    };

    struct MeasureOptions
    {
        bool network_ = false;
        std::function<void( const LoudnessResult& )> interim_;
        std::function<void()> opened_;
        std::function<void( int )> read_;
        int bufferSize_ = 256 * 1024;
        int seekSize_ = 256 * 1024;
    };

    GainTags ReadGainTags( const QString& Path, std::stop_token Stop = {} );
    LoudnessResult MeasureLoudness( const QString& Path, qint64 BeginMs, qint64 EndMs, MeasureMode Mode,
                                    std::stop_token Stop = {}, const MeasureOptions& Options = {} );
}
