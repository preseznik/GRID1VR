#pragma once
// The game window in VR: windowed D3D9On12 Present succeeds but the window stays black, so its picture goes
// to a flip-model DXGI swap chain on the same D3D12 device instead. It shows what VR shows: the menu screen's
// picture, and of a race in 3D the eyes the player chose, with the race HUD; and GRID's own picture while the
// headset shows none (nobody wears it, or its software has paused GRID). The monitor's own refreshes never
// hold up the headset's frames: the window leaves a picture out when it has no room for it.
#include <d3d9.h>

namespace grid1vr::window_present {

bool Present(IDirect3DDevice9* device) noexcept;    // false: use the game's own Present
void OnReset() noexcept;                            // before IDirect3DDevice9::Reset

} // namespace grid1vr::window_present
