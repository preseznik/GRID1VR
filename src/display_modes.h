#pragma once
#include "common.h"

// The screen sizes and refresh rates GRID is offered (display_modes.cpp).
namespace grid1vr::display_modes {

// Once, with the first Direct3D 9 object, before GRID gets to ask it anything.
void Install(IDirect3D9* d3d) noexcept;

} // namespace grid1vr::display_modes
