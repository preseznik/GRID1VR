#pragma once
#include "vr_screen.h"

// The names GRID shows over the cars around you, in VR (name_tags.cpp).
namespace grid1vr::name_tags {

void Install() noexcept; // when GRID's code is ready

// On the render thread, a frame drawn per eye: `game` is GRID's camera (`fov` its height in radians), `cockpit`
// the steadied one that the eyes were placed by. The names of the next frame go by it.
void OnStereoFrame(const vr::Eye (&eyes)[2], const float (&game)[16], float fov, const float (&cockpit)[16]) noexcept;

} // namespace grid1vr::name_tags
