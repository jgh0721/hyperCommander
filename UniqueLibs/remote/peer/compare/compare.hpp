#pragma once

/// 모듈
#include "../jobs/jobs.hpp"

namespace hc::remote::peer
{
    // Call after Browse::Bind and Jobs::Bind, before starting the receiver.
    // Only a verified product image or the isolated transport fixture may serve comparisons.
    bool EnableCompare(Options &Config, Lookup Find);
}
