#pragma once
#include "common.h"
#include "vr_screen.h"

// Per-eye stereo for the 3D scene: the main view's draw runs once per eye with the eye's camera, in
// the car; outside it the game shows on the flat virtual screen.
namespace grid1vr::stereo {

void Install() noexcept; // at game code ready
void OnReset() noexcept; // before IDirect3DDevice9::Reset
// Before IDirect3DDevice9::Present: the game window (desktop mirror) gets the left eye, both eyes
// or the game's picture, made opaque.
void BeforePresent(IDirect3DDevice9* device) noexcept;
// The player car's id in a race (its folder under cars\, e.g. "bmw"), else "".
void PlayerCar(char (&id)[16]) noexcept;
// The last frame's two eye passes on the render thread, in milliseconds (0 outside the cockpit view).
double EyePassMs() noexcept;
// Why this session has no 3D (null when the eye passes are in place): for the VR key's log line.
const char* Unavailable() noexcept;

// ---- for the renderer's other parts (view_detail.cpp, post effects) ----
// The eye being drawn on this thread, 0 or 1; -1 outside the eye passes and on other threads.
int EyeOnThisThread() noexcept;
// Whether any thread is in an eye pass.
bool Drawing() noexcept;
// The race was drawn per eye within the last second.
bool Recent() noexcept;
// The race shows per eye in the view it has now (in the car, or outside it when the player wants that).
bool ViewIsStereo() noexcept;
// The race's camera node of the last frame drawn per eye, and that frame's eyes.
BYTE* RaceCamera() noexcept;
const vr::Eye* Eyes() noexcept;
// Rebuilds a camera node's projection from its field of view, aspect and planes, and its view matrices
// from its world and projection, with the game's own functions.
void UpdateCamera(BYTE* camera) noexcept;
// In an eye pass, on its thread: the eye's field of view as half-widths and centre offsets of its
// tangents (sx = (right - left) / 2, ox = (right + left) / 2; y alike). False outside the eye passes.
bool EyeFrustum(float& sx, float& sy, float& ox, float& oy) noexcept;

} // namespace grid1vr::stereo
