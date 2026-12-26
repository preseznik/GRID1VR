#pragma once
#include "vr_screen.h"

// What the game leaves out of a frame and how detailed the cars are, chosen in VR for the player's head
// instead of the game's own view, which only looks ahead: the scenery and the cars stay when you look to
// the side or behind.
namespace grid1vr::detail {

void Install() noexcept; // from stereo::Install, once the eye passes are in place

// ---- on the update thread, as the race's view is prepared for the next frame ----
void OnPrepared() noexcept; // once a frame, first: the cars' detail in the frame after it
// The view that holds all the player may see in this frame.
struct WideView {
    float world[16];      // rows right, up, back, position
    float fov, aspect;    // degrees high, width / height
    float reachX, reachY; // the eyes' own widest view to any side, as tangents
};
// It, from the game's camera and the head's last pose. False: prepare the frame for the game's own view.
bool HeadView(const float (&gameWorld)[16], WideView& view) noexcept;
// From now on you are at this place, an upright one, instead of the game's camera (null: where that is). The
// frames are prepared for it whatever GRID1VR_CULL_HEAD says: the game's camera looks elsewhere.
void Stand(const float (*place)[16]) noexcept;

// ---- on the render thread, from the main view's draw, once a frame ----
void OnStereoFrame(const vr::Eye (&eyes)[2], const float (&level)[16]) noexcept; // drawn per eye: the next frame is prepared for this head
void OnMissedFrame() noexcept;                         // a race frame the runtime gave no eyes for
void OnFlatFrame() noexcept;                           // drawn flat: the game's own choice again

} // namespace grid1vr::detail
