#pragma once
#include "common.h"
#include "shortcut_keys.h"
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <xinput.h>

// The game's keyboard, as GRID reads it: DirectInput 8 (GetDeviceState for the 256-byte key
// state, GetDeviceData for buffered key events). Every DirectInput keyboard shares one vtable, so
// those two functions are hooked once, where they live, and their results pass through:
//   1. the test pad (test builds only), which adds the keys a test script holds;
//   2. the settings panel (settings_panel.cpp), which takes away the keys it uses while open;
//   3. the mod's shortcuts: GRID has actions of its own on some of their keys (Delete looks to the left, and
//      Ctrl+Delete recentres), so a key pressed as one of them is taken away until it is let go.
namespace grid1vr::input {

// Test pad filters (test_pad.cpp): add to what the real call returned.
using StateFilter = HRESULT (*)(IDirectInputDevice8A* device, void* state, HRESULT hr);
using DataFilter = HRESULT (*)(IDirectInputDevice8A* device, DIDEVICEOBJECTDATA* data, DWORD* count, DWORD capacity, HRESULT hr);
void SetTestFilters(StateFilter state, DataFilter data) noexcept;

// Hooks the keyboard once (any thread, before the game makes its devices). False if it cannot.
bool Install() noexcept;

// The game's Xbox controllers, as GRID reads them: XInputGetState of xinput1_3.dll, hooked once
// (InstallPad). What the game gets passes through the test pad (test builds), then the settings
// panel, which takes away every button while open (and its open button always).
using PadSource = DWORD (*)(DWORD user, XINPUT_STATE* state, DWORD result);
void SetTestPad(PadSource source) noexcept;
// The controller rumble (pad_rumble.cpp) watches what each controller reads, before the panel's filter.
using PadObserver = void (*)(DWORD user, const XINPUT_GAMEPAD& pad);
void SetPadObserver(PadObserver observer) noexcept;
bool InstallPad() noexcept;
// The settings panel's view: every connected controller combined (buttons or-ed, the strongest
// stick), before the panel's own filter. False when none is connected.
bool ReadPads(XINPUT_GAMEPAD& pad) noexcept;

// Wheels, pedals and shifters, as GRID reads them (DIJOYSTATE2): their buttons and D-pads are let go while the
// race stands still for the settings panel. The pause button would open GRID's menu behind it.
void FilterWheel(DWORD size, void* state) noexcept;

} // namespace grid1vr::input
