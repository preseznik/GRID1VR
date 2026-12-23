#pragma once
#include "vr_screen.h"

// What the game leaves out of a frame and how detailed the cars are, chosen in VR for the player's head
// instead of the game's own view, which only looks ahead: the scenery, the cars and the people in them
// stay when you look to the side or behind.
namespace grid1vr::detail {

void Install() noexcept; // from stereo::Install, once the eye passes are in place

// From the main view's draw, once a frame:
void OnStereoFrame(BYTE* camera, const vr::Eye (&eyes)[2]) noexcept; // drawn per eye: the next frame is culled for this head
void OnMissedFrame() noexcept;                                       // a race frame the runtime gave no eyes for
void OnFlatFrame() noexcept;                                         // drawn flat: the game's own choice again

} // namespace grid1vr::detail
