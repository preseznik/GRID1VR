#pragma once
#include <algorithm>
#include <cmath>

// Where the race HUD's panel stands, and which place on it has something in the world behind it.
namespace grid1vr {

struct HudPlace {
    float centre[3];  // right, up and back from the cockpit's middle, or from the eyes when it goes with them; metres
    float halfHeight; // metres
    bool follows;     // it goes with the eyes
    float up = 0;     // turned back by this much, to eyes that look up to it; radians
};

// How a race was last drawn: what it takes to find a place on the panel for something on GRID's flat screen.
struct ViewPlace {
    float toCockpit[16]; // from GRID's camera to the cockpit's middle, which the eyes and the panel are placed by
    float tangent;       // of half the height GRID's camera sees
    float head[16];      // from the middle between the eyes to the cockpit's middle
    HudPlace hud;
};

// `at`: a place on GRID's flat screen, from its middle to the right and up in halves of its height; becomes the
// place on the panel, measured the same way, that has the same thing behind it. `distance`: metres to that
// thing. False: it is nowhere on the panel.
inline bool OnHud(const ViewPlace& view, float distance, float (&at)[2]) noexcept {
    // Its place from GRID's camera, and from there in the cockpit: right, up, back.
    const float away = (std::max)(std::fabs(distance), 4.0f);
    const float from[3] = {at[0] * view.tangent * away, at[1] * view.tangent * away, -away};
    // From the middle between the eyes towards it, to the panel.
    const float* const m = view.toCockpit;
    const float* const head = view.head;
    float seen[3], direction[3], start[3];
    for(int i = 0; i < 3; ++i) seen[i] = from[0] * m[i] + from[1] * m[4 + i] + from[2] * m[8 + i] + m[12 + i] - head[12 + i];
    for(int i = 0; i < 3; ++i) {
        direction[i] = view.hud.follows ? seen[0] * head[i * 4] + seen[1] * head[i * 4 + 1] + seen[2] * head[i * 4 + 2] : seen[i];
        start[i] = view.hud.follows ? 0 : head[12 + i];
    }
    const float* const centre = view.hud.centre;
    if(direction[2] > -0.05f * away || start[2] <= centre[2]) return false; // it, or the panel, is beside you or behind
    const float along = (centre[2] - start[2]) / direction[2];
    for(int i = 0; i < 2; ++i) at[i] = (start[i] + along * direction[i] - centre[i]) / view.hud.halfHeight;
    return std::isfinite(at[0]) && std::isfinite(at[1]);
}

} // namespace grid1vr
