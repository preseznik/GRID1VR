#pragma once
#include <d3d9.h>

// The interiors of many of GRID's cars have panels that are made to be seen only from outside: beside the rear
// seats, over the doors, a part of the roof. GRID's own view ahead never shows the place where one is missing; in
// the headset you see the sky and the track through it. While the interior is drawn for an eye, the parts of the
// model that have such panels are drawn from their back as well. Not all of it: some have panels right before your
// eyes, a seat's wing say, that nobody is meant to see from there.
namespace grid1vr::cockpit_panels {

// Once, for the game's device, after hud_blend's.
void HookDevice(IDirect3DDevice9* device) noexcept;
// Around the drawing of the interior for an eye.
void Begin() noexcept;
void End() noexcept;

} // namespace grid1vr::cockpit_panels
