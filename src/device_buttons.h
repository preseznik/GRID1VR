#pragma once
// A game controller's or wheel's button as a VR shortcut (the recentre button, the 3D / flat
// button): the device by its name (winmm joystick API, which sees DirectInput wheels and pads,
// Xbox controllers included), the button 1..32.
namespace grid1vr::device_buttons {

// Whether the configured recentre button is held (false when none is set or the device is absent).
bool RecenterHeld() noexcept;
// Whether the configured 3D / flat button (GRID1VR_VR_BUTTON) is held.
bool VrHeld() noexcept;
// As GRID ends: the thread that reads them does not stop in the middle of one of Windows' functions.
void Stop() noexcept;

} // namespace grid1vr::device_buttons
