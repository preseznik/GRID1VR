#pragma once
#include "common.h"
#include "headset_worn.h"
#include "panel_picture.h"

// The race stands still, without GRID's pause menu: while the settings panel is open, and while nobody wears
// the headset. Online races go on.
namespace grid1vr::race_pause {

void Install() noexcept; // at game code ready
// The panel has opened or closed (render thread).
void Panel(bool open) noexcept;
// The race stands still for one of the two now (any thread).
bool Held() noexcept;
// Once a frame (render thread): whether somebody wears the headset, the seconds until the race goes on once they
// do again, and whether VR is over: then nothing comes back.
void Headset(headset_worn::Now now, unsigned left, bool over) noexcept;
// What there is to say of a race that waits for the headset (render thread).
panel::Sign Sign() noexcept;
#ifdef GRID1VR_TEST_HOOKS
void TestSound(bool stays) noexcept; // of a race that stands still, to compare
#endif

} // namespace grid1vr::race_pause
