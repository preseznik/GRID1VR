#pragma once
#include <d3d9.h>

// GRID draws its race HUD onto the finished picture, where nobody looks at the alpha that stays behind. In VR the
// HUD has an image of its own that lies over the race later, and there alpha has to say how much each part covers.
namespace grid1vr::hud_blend {

// Once, for the game's device; and after a device has been reset.
void HookDevice(IDirect3DDevice9* device) noexcept;
void Forget() noexcept;
// Around what the game draws into such an image. The colours in it are then multiplied by how much they cover
// (alpha); light that only adds to what is behind has colour without alpha.
void Begin(IDirect3DDevice9* device) noexcept;
void End(IDirect3DDevice9* device) noexcept;
// How GRID has Direct3D leave out what is seen from behind (D3DRS_CULLMODE): its device can't be asked. 0: not known.
DWORD Cull() noexcept;
// Around something that GRID draws solid: its colours at so many percent, whatever its shader makes of them.
void Shade(IDirect3DDevice9* device, unsigned percent) noexcept;
void Unshade(IDirect3DDevice9* device) noexcept;

} // namespace grid1vr::hud_blend
