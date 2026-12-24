#pragma once
#include "common.h"

// GRID's picture, right in each eye: in an eye pass some of the game's pixel shaders are swapped for
// versions of them (shader_rewrite.h).
// - Shadows, headlights and the shadows under the cars: these find positions from the picture's depth, and
//   an eye's field of view is off-centre.
// - The picture's exposure follows its brightness by a step in each picture. Two of them a frame would
//   follow it twice as fast, and give each eye an exposure of its own: the second eye has the first one's.
//   What the first one's goes by is in exposure.h.
// - The glow around bright things lags behind on some tracks: half of it is that of the picture before,
//   which is the other eye's, and lies elsewhere in it. An eye has only its own.
// - The corners are darkened around the picture's middle, which is not the same direction in both eyes.
//   There is none of that in an eye.
// - GRID1VR_NO_BLOOM: no glow, and none of the soft picture some tracks lay over the sharp one.
// Some vertex shaders are replaced for good, as GRID hands them to Direct3D:
// - Smoke and dust: GRID's only get pictures right that lie parallel to the camera's (particles.h).
// - The leaves of trees and the plants beside the road turn to where you are, not with your head.
namespace grid1vr::eye_shaders {

void HookDevice(IDirect3DDevice9* device) noexcept; // once the game's device exists
bool Hooked() noexcept;                             // it has the device's pixel shader functions
bool HookedVertex() noexcept;                       // and the one that makes vertex shaders
IDirect3DPixelShader9* Current() noexcept;          // the one the device draws with, on the game's drawing thread
void Viewer(IDirect3DDevice9* device, const float* place) noexcept; // where the next picture is seen from: x, y, z in the world

} // namespace grid1vr::eye_shaders
