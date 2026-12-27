#pragma once
#include "subtitleText.hpp"

namespace hc::video::subtitle
{
    SubtitleLayer Paint(const QList<const Cue *> &Cues, QSize Size, const SubtitleStyle &Style, bool Secondary,
                        bool Pip, double Dpr = 1.);
}
