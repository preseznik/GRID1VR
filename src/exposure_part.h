#pragma once
#include <algorithm>
#include <cmath>

// Where the picture of GRID's own camera lies in an eye's (exposure.cpp).
namespace grid1vr::exposure {

// An eye's field of view: the tangents of its edges, left and down negative.
struct Edges {
    float left, right, up, down;
};

// The part of GRID's picture that lies in the eye's. A point of the part, u and v from 0 to 1 from its upper
// left corner, is in the eye's picture at (x / w, y / w), from 0 to 1 too, with
// (x, y, w) = place[0] + u * place[1] + v * place[2].
struct Part {
    float place[3][4]{};
    float seen = 0; // the share of GRID's picture it is
};

// game and eye: the cameras' worlds, rows right, up and back. Their places do not matter, the world is far
// away. tanX and tanY: the tangents of half of GRID's field of view.
inline Part Find(const float* game, float tanX, float tanY, const float* eye, const Edges& edges) {
    float to[3][3]; // GRID's right, up and ahead as (x, y, w)
    for(int axis = 0; axis < 3; ++axis) {
        const float* a = game + axis * 4;
        float along[3]; // the eye's right, up and back
        for(int i = 0; i < 3; ++i) along[i] = (axis == 2 ? -1.0f : 1.0f) * (a[0] * eye[i * 4] + a[1] * eye[i * 4 + 1] + a[2] * eye[i * 4 + 2]);
        const float w = -along[2];
        to[axis][0] = (along[0] - edges.left * w) / (edges.right - edges.left);
        to[axis][1] = (edges.up * w - along[1]) / (edges.up - edges.down);
        to[axis][2] = w;
    }
    constexpr int kAcross = 32, kDown = 18;
    int inside = 0, left = kAcross, right = -1, top = kDown, bottom = -1;
    for(int row = 0; row < kDown; ++row)
        for(int column = 0; column < kAcross; ++column) {
            const float x = ((column + 0.5f) / kAcross * 2 - 1) * tanX, y = (1 - (row + 0.5f) / kDown * 2) * tanY;
            float at[3];
            for(int i = 0; i < 3; ++i) at[i] = x * to[0][i] + y * to[1][i] + to[2][i];
            if(at[2] < 0.05f || at[0] < 0 || at[0] > at[2] || at[1] < 0 || at[1] > at[2]) continue;
            ++inside;
            left = (std::min)(left, column);
            right = (std::max)(right, column);
            top = (std::min)(top, row);
            bottom = (std::max)(bottom, row);
        }
    Part part;
    if(!inside) return part;
    part.seen = float(inside) / (kAcross * kDown);
    const float x = (float(left) / kAcross * 2 - 1) * tanX, width = float(right + 1 - left) / kAcross * 2 * tanX;
    const float y = (1 - float(top) / kDown * 2) * tanY, height = float(bottom + 1 - top) / kDown * 2 * tanY;
    for(int i = 0; i < 3; ++i) {
        part.place[0][i] = x * to[0][i] + y * to[1][i] + to[2][i];
        part.place[1][i] = width * to[0][i];
        part.place[2][i] = -height * to[1][i];
    }
    return part;
}

// In what share of the frames the brightness moves: in all of them while GRID's picture is in the eye's, in
// ever fewer when the head turns away from it, and in none once less than two fifths of it are there.
inline float Pace(float seen) {
    const float pace = std::clamp((seen - 0.4f) / 0.5f, 0.0f, 1.0f);
    return pace * pace;
}

} // namespace grid1vr::exposure
