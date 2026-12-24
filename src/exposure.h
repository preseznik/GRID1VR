#pragma once
#include "common.h"
#include "vr_screen.h"

// How bright the picture is, in an eye. GRID takes the average of its whole picture and lifts a dark one by
// a quarter divided by that average. On the monitor its cockpit camera shows the windscreen and what is
// around it. An eye sees far more, most of that the dark inside of the car: everything outside was about one
// and a half times as bright as on the monitor, in the darkest cars twice, and changed with every turn of the
// head.
//
// So the average is taken only where GRID's own camera looks, out of the first eye's picture. That gives the
// brightness it has on the monitor. When the head turns away from there it follows more slowly, and then
// stays as it is until you look ahead again.
namespace grid1vr::exposure {

void HookDevice(IDirect3DDevice9* device) noexcept; // once the game's device exists, after eye_shaders
// Around the drawing of the first eye: GRID's camera (its world, its field of view in radians), the eye's world.
void Begin(const float (&game)[16], float fov, const float (&eyeWorld)[16], const vr::Eye& eye) noexcept;
void End() noexcept;
// In this picture the brightness stays as it is.
bool Held() noexcept;

#ifdef GRID1VR_TEST_HOOKS
void Tell(int times) noexcept; // how much GRID lifts the picture, so many times, into the log
#endif

} // namespace grid1vr::exposure
