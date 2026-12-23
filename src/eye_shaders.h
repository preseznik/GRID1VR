#pragma once
#include "common.h"

// Shadows, headlights and the shadows under the cars, right in each eye: in an eye pass the game's
// pixel shaders that find positions from the picture's depth are swapped for their versions for an
// off-centre field of view (shader_rewrite.h).
namespace grid1vr::eye_shaders {

void HookDevice(IDirect3DDevice9* device) noexcept; // once the game's device exists
bool Hooked() noexcept;                             // it has the device's pixel shader functions

} // namespace grid1vr::eye_shaders
