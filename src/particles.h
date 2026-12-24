#pragma once
#include "common.h"

// Smoke, dust and sparks around you. They are flat pictures, and GRID places them once a frame for a view
// straight ahead: what is behind its camera is left out, and most lie parallel to its picture. In the
// headset the smoke would end in a straight edge beside you, with none behind the car. While a race is
// drawn per eye they are placed for your head instead: each is turned towards it, and thinned near it by
// how far it is, not by how far ahead, so the smoke stays where it is as you look around.
// Smoke is drawn at half size, by shaders that only get pictures right which lie parallel to the camera's:
// those are corrected as GRID hands them to Direct3D (eye_shaders.h).
namespace grid1vr::particles {

void Install() noexcept; // at game code ready

} // namespace grid1vr::particles
