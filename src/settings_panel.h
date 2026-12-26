#pragma once
#include "common.h"
#include "panel_values.h"
#include <xinput.h>

// The in-game VR settings panel, worked like the seat panels of the other mods in this family. In VR,
// the panel key (GRID1VR_PANEL_KEY, Tab) or button (GRID1VR_PANEL_PAD, the right stick pressed) shows a panel in front
// of you, in a race or in the menus, with three pages: the seat, the race HUD and the menu screen.
//   Up / Down        height                     Left / Right     back and forward, or the distance
//   Shift + these    sideways, or the curve     - / +            size
//   H                the next page              Space            the HUD follows your view, or not
//   Backspace        the page's defaults        Enter or Tab     save and close
//   Esc              put everything back and close
// On an Xbox controller: D-pad or left stick, LB and RB sideways, LT and RT size, X the next page, the
// left stick pressed for Space, Y the defaults, A or the button that opened it saves, B cancels.
// Everything changes live. Saving writes %LOCALAPPDATA%\GRID1VR\panel.txt (HUD and screen; the
// launcher reads it back) and seats.txt (vr_screen.cpp: one seat per car).
// While the panel is open the game does not see the keys it uses nor a controller's buttons (input_filter.cpp),
// nor ever the panel key or button itself; held ones stay hidden until they are let go, and what is held as it opens
// changes nothing until it is pressed anew. With Alt, Ctrl or Shift the panel key is not the panel's. While the race stands
// still for it, no key and no button of a wheel either: GRID's pause menu, or a Flashback, would start behind it.
// What one press changes is in panel_values.h, the picture in panel_picture.cpp.
namespace grid1vr::panel {

enum class Event { None, Opened, Changed, Saved, Cancelled };

// Game thread, once per XR frame: reads the keys while the game window has the focus and edits
// values live (Cancelled: values are back to what they were when the panel opened). race: a race is
// in front of you, not the menus, `seated`: you sit in your car, not beside the track. The panel opens on a page that shows there.
Event Poll(Values& values, bool race, bool seated) noexcept;
bool IsOpen() noexcept;
// VR has stopped: closes the panel, which nobody can see any more. What was changed stays, unsaved.
void Leave() noexcept;

// The panel's picture (panel_picture.h: its size), which changes when Version does.
unsigned Version() noexcept;
bool Paint(BYTE* pixels) noexcept;

// Another car's seat is in use: the car by its folder's name ("" or null: every car's), its seat in values.
void SetSeat(const char* car, const Values& values) noexcept;
// The race stands still while the panel is open; the panel says so.
void SetPaused(bool paused) noexcept;
// Any thread: it is open, and the race stands still for it.
bool HoldsRace() noexcept;

// Input thread: whether the game must not see this DirectInput key now.
bool BlocksDik(unsigned dik) noexcept;
// Controller thread (input_filter.cpp): takes what the panel uses out of what the game gets.
void FilterPad(DWORD user, XINPUT_GAMEPAD& pad) noexcept;

} // namespace grid1vr::panel
