#pragma once
// GRID's window: which of its messages GRID gets, and in VR its size on the monitor.
#include <windows.h>

namespace grid1vr::background_play {
bool KeepsRunning() noexcept; // GRID goes on behind other windows
} // namespace grid1vr::background_play

namespace grid1vr::game_window {

// From CreateDevice and Reset, with the window GRID draws in.
void Set(HWND window, bool windowed) noexcept;
HWND Get() noexcept;
bool Mine() noexcept; // it belongs to the thread that asks
// GRID cannot go on (the launcher tells the player by this line of the log): its window is asked to close.
void End(const char* why) noexcept;
// Behind other windows, GRID runs on.
bool RunsOn() noexcept;

} // namespace grid1vr::game_window
