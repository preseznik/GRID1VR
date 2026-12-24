#pragma once

// The cockpit's steering wheel turns as far as the player's own (GRID1VR_WHEEL_ROTATION), and the player's
// own body can be left out of the cockpit (GRID1VR_HIDE_DRIVER=1).
namespace grid1vr::wheel_rotation {

void Install() noexcept; // at game code ready
// On the update thread, as the race's view is prepared for the next frame.
void OnPrepared() noexcept;

} // namespace grid1vr::wheel_rotation
