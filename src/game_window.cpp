#include "game_window.h"
#include "common.h"
#include "quit_watch.h"
#include <algorithm>
#include <atomic>

// Two things GRID does with its window's messages are not wanted here:
//
// - It pauses when another window comes to the front, when its own is minimised and while that is moved: the
//   pause menu opens, and its main loop sleeps for 50 ms after every frame until the window is in front again.
//   With background play these messages end here, in a window and in VR. A fullscreen GRID on the monitor is
//   minimised by Windows and still pauses.
// - It takes a new size of its window for the size of its picture. In VR the picture has the headset's size,
//   which no monitor has room for: restored after it was minimised, GRID would draw into a part of it only.
//
// GRID makes its window as large as its picture, in VR most of it beyond the monitor's edges, title bar
// included. There it gets a handy size of the menus' shape, in the middle of the monitor.
namespace grid1vr::game_window {
namespace {

HWND gameWindow{};
DWORD owner{};
WNDPROC gameProcedure{};
std::atomic<bool> inWindow{false};

// What GRID's window procedure takes for "paused"; the messages that end it are its own.
const char* Pauses(UINT message, WPARAM w) {
    switch(message) {
    case WM_ACTIVATEAPP: return w ? nullptr : "another window is in front";
    case WM_SIZE: return w == SIZE_MINIMIZED || w == SIZE_MAXHIDE ? "its window is minimised" : nullptr;
    case WM_ENTERSIZEMOVE: return "its window is being moved";
    default: return nullptr;
    }
}

LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM w, LPARAM l) {
    if(quit_watch::Answering()) return DefWindowProcA(window, message, w, l); // GRID puts everything away: not for it any more
    if(const char* why = RunsOn() ? Pauses(message, w) : nullptr) {
        static std::atomic<unsigned> told{0};
        if(++told <= 5) Log("background play: %s; GRID is not told, so it does not pause", why);
        return DefWindowProcA(window, message, w, l);
    }
    if(message == WM_SIZE && (w == SIZE_RESTORED || w == SIZE_MAXIMIZED) && GetConfig().vr) {
        CallWindowProcA(gameProcedure, window, WM_ACTIVATEAPP, TRUE, 0); // ends a pause, as this message does
        return DefWindowProcA(window, message, w, l);
    }
    return CallWindowProcA(gameProcedure, window, message, w, l);
}

void Place(HWND window) {
    MONITORINFO monitor{sizeof monitor};
    if(!GetMonitorInfoA(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &monitor)) return;
    const RECT& room = monitor.rcWork;
    const LONG width = (std::min)(1280L, (room.right - room.left) * 6 / 10), height = width * 9 / 16;
    RECT outside{0, 0, width, height};
    AdjustWindowRectEx(&outside, DWORD(GetWindowLongA(window, GWL_STYLE)), FALSE, DWORD(GetWindowLongA(window, GWL_EXSTYLE)));
    const LONG w = outside.right - outside.left, h = outside.bottom - outside.top;
    // Asked for, not waited for: the window may belong to another thread.
    SetWindowPos(window, nullptr, room.left + (room.right - room.left - w) / 2, room.top + (room.bottom - room.top - h) / 2, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
    Log("window: %ldx%ld on the monitor", width, height);
}

} // namespace

HWND Get() noexcept { return gameWindow; }

void End(const char* why) noexcept {
    Log("GRID cannot draw any more: %s; it closes", why);
    LogFlush();
    PostMessageA(gameWindow, WM_CLOSE, 0, 0);
    // It takes seven seconds to put everything away.
    const HANDLE watch = CreateThread(nullptr, 0, [](void*) -> DWORD {
        Sleep(25000);
        Log("GRID has not closed in 25 seconds: ended");
        LogFlush();
        TerminateProcess(GetCurrentProcess(), 1);
        return 0;
    }, nullptr, 0, nullptr);
    if(watch) CloseHandle(watch);
}

bool Mine() noexcept { return owner && owner == GetCurrentThreadId(); }
bool RunsOn() noexcept { return inWindow && background_play::KeepsRunning(); }

void Set(HWND window, bool windowed) noexcept {
    const bool vr = GetConfig().vr, watched = vr || background_play::KeepsRunning();
    inWindow = windowed || vr;
    if(!window || window == gameWindow) return;
    gameWindow = window;
    owner = GetWindowThreadProcessId(window, nullptr);
    if(!watched) return;
    // Known before it is replaced: the window has a thread of its own.
    gameProcedure = reinterpret_cast<WNDPROC>(GetWindowLongPtrA(window, GWLP_WNDPROC));
    if(!gameProcedure || !SetWindowLongPtrA(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Procedure))) {
        Log("window: GRID's messages cannot be watched (error %lu)", GetLastError());
        return;
    }
    if(vr && windowed) Place(window);
    if(!background_play::KeepsRunning()) return;
    // Another window may have come to the front before this.
    PostMessageA(window, WM_ACTIVATEAPP, TRUE, 0);
    Log("background play: GRID runs on while its window is behind others or minimised%s", inWindow ? "" : " (not in fullscreen)");
}

} // namespace grid1vr::game_window
