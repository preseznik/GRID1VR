#pragma once
#include "matrix.h"

// How a sound's direction turns against the player's head (head_sound.cpp).
namespace grid1vr::head_sound {

// The turn from one camera's axes to another's: x right, y up, z back, for OpenAL as for the headset.
struct Turn {
    float row[3][3]{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

    // Where something at v for the first camera is for the second. Its distance stays the same.
    void Apply(float (&v)[3]) const {
        const float x = v[0], y = v[1], z = v[2];
        for(int i = 0; i < 3; ++i) v[i] = x * row[0][i] + y * row[1][i] + z * row[2][i];
    }
    // The same for OpenAL's echoes, where z is ahead.
    void ApplyAhead(float (&v)[3]) const {
        v[2] = -v[2];
        Apply(v);
        v[2] = -v[2];
    }
};

// The race engineer and the race's own music GRID places around the player's head already (head_sound.cpp). Of all
// sounds with a place they alone go into none of its echoes; without echoes nothing tells them apart.
struct AroundTheHead {
    bool echoes = false; // some sound went into one
    bool operator()(unsigned into) {
        echoes |= into != 0;
        return echoes && !into;
    }
};

// Worlds: rows right, up and back. The second camera looks as both eyes do together: some headsets turn each
// eye outwards.
inline Turn Between(const float* camera, const float* left, const float* right) {
    float head[16]{};
    for(int i = 0; i < 12; ++i) head[i] = left[i] + right[i];
    matrix::Orthonormalize(head);
    Turn turn;
    for(int a = 0; a < 3; ++a)
        for(int b = 0; b < 3; ++b) turn.row[a][b] = camera[a * 4] * head[b * 4] + camera[a * 4 + 1] * head[b * 4 + 1] + camera[a * 4 + 2] * head[b * 4 + 2];
    return turn;
}

} // namespace grid1vr::head_sound
