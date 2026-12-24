#pragma once
#include "matrix.h"
#include <algorithm>
#include <cmath>

// Both eyes' views as one: from between them, looking as they do together, and wide enough for each. Some
// headsets turn each eye outwards.
namespace grid1vr {

struct OneEye {
    const float* pose;           // rows right, up, back, position
    float left, right, up, down; // the edges of its picture, as tangents (left and down negative)
};

// pose: as theirs. reachX, reachY: the farthest an eye sees to either side, and up or down, as tangents.
inline void Together(const OneEye& a, const OneEye& b, float (&pose)[16], float& reachX, float& reachY) noexcept {
    constexpr float kWidest = 20; // 87 degrees
    for(int i = 0; i < 16; ++i) pose[i] = (a.pose[i] + b.pose[i]) / 2;
    matrix::Orthonormalize(pose);
    reachX = reachY = 0;
    for(const OneEye* eye : {&a, &b})
        for(const float x : {eye->left, eye->right})
            for(const float y : {eye->up, eye->down}) {
                float corner[3]{}; // of its picture, along the axes of both
                for(int axis = 0; axis < 3; ++axis)
                    for(int i = 0; i < 3; ++i) corner[axis] += (x * eye->pose[i] + y * eye->pose[4 + i] - eye->pose[8 + i]) * pose[axis * 4 + i];
                const float ahead = (std::max)(-corner[2], 0.01f);
                reachX = (std::max)(reachX, (std::min)(std::fabs(corner[0]) / ahead, kWidest));
                reachY = (std::max)(reachY, (std::min)(std::fabs(corner[1]) / ahead, kWidest));
            }
}

} // namespace grid1vr
