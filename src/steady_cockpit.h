#pragma once
#include "scene.h"

// Steady camera (GRID1VR_STEADY_COCKPIT, on by default). In the car the game moves the camera with the
// driver's body and head: it leans with the G-forces, shakes, nods over kerbs. In a headset only the
// player's own head may do that.
namespace grid1vr::steady_cockpit {

// `world`: the game camera's pose for this frame, in the player's car. Replaced by where the camera
// sits in the car, averaged over about a second, in the car's pose of this frame.
void Apply(const scene::Car& car, float (&world)[16]) noexcept;
// Outside the car: the next Apply starts afresh.
void Reset() noexcept;

} // namespace grid1vr::steady_cockpit
