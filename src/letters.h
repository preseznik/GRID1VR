#pragma once
#include <algorithm>
#include <windows.h>
#include <objidl.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

// Text for the pictures in the headset (panel_picture.cpp, perf_display.cpp): its outlines come from GDI
// and GDI+ fills them. For fonts of its own GDI+ loads DirectWrite, which maps Windows' font cache: tens
// of megabytes of GRID's 2 GB.
namespace grid1vr::letters {

enum class Face { Body, Heading, Bold };

// size: the font's em in pixels.
float Width(const wchar_t* text, float size, Face face) noexcept;
// From x on, standing on the line at base.
void Draw(Gdiplus::Graphics& g, const wchar_t* text, float x, float base, float size, Face face, const Gdiplus::Color& color, float stretch = 1) noexcept;

} // namespace grid1vr::letters
