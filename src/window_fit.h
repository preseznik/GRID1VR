#pragma once
// Where a picture goes in GRID's window: rectangles only, checked in tests\native\checks.cpp.
#include <windows.h>
#include <algorithm>
#include <cmath>

namespace grid1vr::window_fit {

struct Fit {
    RECT source, target;
};

// Fills the target, whose pixels are square; what sticks out of it is cut off. `level` is the height in the
// picture (0 top, 1 bottom) that comes to the target's middle, as far as the picture reaches.
inline Fit Fill(UINT width, UINT height, const RECT& target, float level = 0.5f) {
    const double shape = double(target.right - target.left) / (std::max)(1L, target.bottom - target.top);
    const double w = (std::min)(double(width), height * shape), h = (std::min)(double(height), width / shape);
    const double left = (width - w) / 2, top = (std::clamp)(level * height - h / 2, 0.0, height - h);
    return {{std::lround(left), std::lround(top), std::lround(left + w), std::lround(top + h)}, target};
}

// Shows all of a picture that is meant to look `shape` times as wide as high; bars fill the rest.
inline Fit Whole(UINT width, UINT height, float shape, const RECT& target) {
    const double across = target.right - target.left, down = target.bottom - target.top;
    const double w = (std::min)(across, down * shape), h = (std::min)(down, across / shape);
    const double left = target.left + (across - w) / 2, top = target.top + (down - h) / 2;
    return {{0, 0, LONG(width), LONG(height)}, {std::lround(left), std::lround(top), std::lround(left + w), std::lround(top + h)}};
}

} // namespace grid1vr::window_fit
