#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QtCore/qt_windows.h>
#include <QtGlobal>

namespace hc::remote::peer::view
{
// The parent passes one read handle and an anonymous bounded output mapping to the sandbox.
inline constexpr int Edge = 448, MaxGlyphs = 8192;
struct Glyph
{
    quint32 scalar_;
    qint32 left_, top_, right_, bottom_;
};
struct Packet
{
    qint32 width_, height_, x_, y_, page_, cropWidth_, cropHeight_;
    bool pdf_;
    qint32 originalWidth_, originalHeight_, pages_, count_;
    Glyph glyphs_[MaxGlyphs];
    char pixels_[Edge * Edge * 4];
};

// Only called inside the isolated decoder. No filename or network access is required.
int Render(HANDLE Mapping, HANDLE ReadOnly);
}
