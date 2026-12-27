#pragma once
#include "panel_values.h"
#include <windows.h>

// The settings panel's picture (settings_panel.cpp says what it shows): kWidth x kHeight
// premultiplied BGRA, drawn with GDI+ in the launcher's style. Nothing of the game or VR in here:
// tests/native/panel_picture_tool.cpp draws the same pictures into files.
namespace grid1vr::panel {

constexpr unsigned kWidth = 768, kHeight = 1024;

struct Picture {
    Page page = Page::Seat;
    Values values{};
    wchar_t car[64]{};      // whose seat it is; empty: every car's
    wchar_t openKey[24]{};  // opens the panel, and saves and closes it
    wchar_t openPad[24]{};  // the same on a controller; empty: none
    bool sideways = false;  // Shift is held: left and right move sideways (the screen's: curve)
    bool controller = false; // the last input came from a controller: its buttons are explained
    bool paused = false;    // the race stands still behind the panel
};

bool Paint(const Picture& picture, BYTE* pixels) noexcept;

// The sign of a race that waits for the headset (race_pause.cpp), in the headset and in GRID's window.
constexpr unsigned kSignWidth = 960, kSignHeight = 256;

struct Sign {
    enum class Says { Nothing, HeadsetOff, GoesOn, VrOver } says = Says::Nothing;
    unsigned seconds = 0; // until it goes on
    explicit operator bool() const noexcept { return says != Says::Nothing; }
    unsigned Version() const noexcept { return unsigned(says) << 8 | seconds; } // of its picture
};

bool Paint(const Sign& sign, BYTE* pixels) noexcept; // kSignWidth x kSignHeight, as above

} // namespace grid1vr::panel
