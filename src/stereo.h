#pragma once
#include "common.h"
#include "vr_screen.h"

// Per-eye stereo for the 3D scene: the main view's draw runs once per eye with the eye's camera, in
// the car and in replays; everything else is on the flat virtual screen.
namespace grid1vr::stereo {

void Install() noexcept; // at game code ready
void OnReset() noexcept; // before IDirect3DDevice9::Reset
// The last frame's two eye passes on the render thread, in milliseconds (0 outside the cockpit view).
double EyePassMs() noexcept;
#ifdef GRID1VR_TEST_HOOKS
void TimesFromNow() noexcept; // the next average in the log begins here
void TestPlace(int number) noexcept; // in a replay you stand at that place of a list (GRID1VR_TEST_PLACES: the folder with a list for each track); 0 as usual
void TestPlaceCut(int centimetres) noexcept; // from where on you see what is before you there
void TestEyes(int centimetres) noexcept;     // in the menus' garage: how high your eyes are
void TestSoft(bool soft) noexcept;           // with GRID's soft picture there
void TellFlight(bool tell) noexcept;         // flying after a car: where it, GRID's camera and you are in each picture, into the log
#endif
// Why this session has no 3D (null when the eye passes are in place): for the VR key's log line.
const char* Unavailable() noexcept;

// ---- for the renderer's other parts (eye_shaders.cpp, view_detail.cpp) ----
// Whether any thread is in an eye pass; whether this one is in the second eye's.
bool Drawing() noexcept;
bool SecondEye() noexcept;
// The race was drawn per eye within the last second; and with the camera in the player's car.
bool Recent() noexcept;
bool InCar() noexcept;
// The picture being drawn is the menus' garage.
bool InGarage() noexcept;
// In an eye pass, on its thread: the eye's field of view as half-widths and centre offsets of its
// tangents (sx = (right - left) / 2, ox = (right + left) / 2; y alike). False outside the eye passes.
bool EyeFrustum(float& sx, float& sy, float& ox, float& oy) noexcept;

} // namespace grid1vr::stereo
