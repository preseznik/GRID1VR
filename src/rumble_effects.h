#pragma once
#include <windows.h>
#include <cmath>

// Controller rumble arithmetic (pad_rumble.cpp).
namespace grid1vr::rumble {

// A motor's level at PERCENT of GRID's own. Up to 100: that share of it. Above: 1 - (1 - x)^(PERCENT / 100),
// so weak rumble is about PERCENT / 100 times as strong and strong rumble eases towards full. A motor
// GRID stops stays stopped.
inline WORD Level(WORD own, unsigned percent) {
    const double x = own / 65535.0, by = percent / 100.0;
    return WORD(std::lround((by <= 1 ? x * by : 1 - std::pow(1 - x, by)) * 65535.0));
}

} // namespace grid1vr::rumble
