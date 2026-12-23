#pragma once
// The game window in VR: windowed D3D9On12 Present succeeds
// but the window stays black, so the finished back buffer goes to a flip-model DXGI swap chain on
// the same D3D12 device instead (no vsync: it never holds up the headset's frames).
#include <d3d9.h>

namespace grid1vr::window_present {

void SetWindow(HWND window) noexcept;               // the device's window, from CreateDevice
bool Present(IDirect3DDevice9* device) noexcept;    // false: use the game's own Present
void OnReset() noexcept;                            // before IDirect3DDevice9::Reset

} // namespace grid1vr::window_present
