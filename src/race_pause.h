#pragma once
#include "common.h"

// The race stands still while the settings panel is open, without GRID's pause menu. Online races go on.
namespace grid1vr::race_pause {

void Install() noexcept; // at game code ready
// The panel has opened or closed (render thread).
void Panel(bool open) noexcept;
// The race stands still for the panel now (render thread).
bool Held() noexcept;

} // namespace grid1vr::race_pause
