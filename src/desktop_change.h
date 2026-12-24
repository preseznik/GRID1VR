#pragma once
#include <windows.h>

// Windows counts the changes of the desktop: a monitor that goes to sleep, wakes or is switched off, another resolution, HDR.
// Direct3D 9 compares that count and takes its device for lost once it has moved, also for a window that nobody looks at. A
// game loads its picture anew then; in VR GRID's textures are on the graphics card only (graphics_memory.h) and would be gone.
// Somebody who races in a headset touches neither mouse nor keyboard, so the monitor does go to sleep. What the headset shows
// has nothing to do with the desktop: in VR Direct3D 9 reads the count it began with. Everything else in GRID's process,
// DXGI and the headset's runtime with it, still reads the real one.
namespace grid1vr::desktop_change {

void Start(HMODULE d3d9) noexcept; // Windows' own d3d9.dll, before it makes anything

#ifdef GRID1VR_TEST_HOOKS
void Test(int way) noexcept; // 1: the desktop changes now; 2: and Direct3D 9 gets to know of it
#endif

} // namespace grid1vr::desktop_change
