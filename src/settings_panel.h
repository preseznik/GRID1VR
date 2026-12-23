#pragma once
#include "common.h"

// The in-game VR settings panel. In VR, the panel key
// (GRID1VR_PANEL_KEY, Tab) shows a panel in front of you, in a race or in the menus:
//   Up / Down      choose a setting          Left / Right   change it (hold to go faster)
//   Backspace      back to its default       Enter or Tab   save and close
//   Esc            put everything back and close
// The settings: the seat (sideways, height, forward), the race HUD (distance, width, height, follows
// your view), the menu screen (distance, width, height, curve) and the frame rate display (fixed). They change live. Saving writes %LOCALAPPDATA%\GRID1VR\panel.txt
// (HUD and screen; the launcher reads it back) and seats.txt (vr_screen.cpp: one seat per car).
// On an Xbox controller: the panel button (GRID1VR_PANEL_PAD, Back) opens it and saves; D-pad or
// left stick up/down choose, left/right change (hold to go faster), A saves, B cancels, X or Y puts
// the setting back to its default.
// While the panel is open the game does not see the keys and buttons it uses (input_filter.cpp),
// nor ever the panel key or button itself; held ones stay hidden until they are let go.
namespace grid1vr::panel {

// Metres. The seat is in the recentred head frame (OpenXR axes: +X right, +Y up, +Z back);
// hudHeight is the HUD centre's height relative to the eyes (negative: below).
struct Values {
    float seatX, seatY, seatZ;
    float hudDistance, hudWidth, hudHeight;
    float screenDistance, screenWidth, screenHeight, screenCurve;
    float hudFollow;  // 1: the race HUD follows your view (else fixed in the cockpit)
    float fpsFixed;   // 1: the frame rate display stays fixed in place (else it follows your view)
};

enum class Event { None, Opened, Changed, Saved, Cancelled };

// Game thread, once per XR frame: reads the keys while the game window has the focus and edits
// values live (Cancelled: values are back to what they were when the panel opened).
Event Poll(Values& values) noexcept;
bool IsOpen() noexcept;

// The panel's picture: kWidth x kHeight premultiplied BGRA, which changes when Version does.
constexpr unsigned kWidth = 768, kHeight = 1024;
unsigned Version() noexcept;
bool Paint(BYTE* pixels) noexcept;

// The car the seat rows belong to ("" or null: the universal seat), shown in the Seat heading.
void SetSeatCar(const char* car) noexcept;

// Input thread: whether the game must not see this DirectInput key now.
bool BlocksDik(unsigned dik) noexcept;
// Controller thread (input_filter.cpp): of the buttons held, those the game must not see now; and
// whether it must not see the left stick (it chooses and changes the panel's settings).
WORD BlockedPadButtons(WORD held) noexcept;
bool BlocksPadStick() noexcept;

} // namespace grid1vr::panel
