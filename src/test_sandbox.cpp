#include "common.h"
#include "game_files.h"
#include <MinHook.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>

// Test builds only (CMake option GRID1VR_TEST_HOOKS). Installed from DllMain, before the game's own
// code runs.
//   GRID1VR_TEST_DOCUMENTS=<folder>  the game's Documents folder: a test session keeps its settings
//                                    and saves there and never sees the player's own.
//   GRID1VR_TEST_QUIET=1             the game's window opens behind the others and never takes the
//                                    desktop's foreground; the game itself is told it is active. It
//                                    makes no sound (OpenAL's listener turned down here, the films in
//                                    startup_movies.cpp).
//   GRID1VR_TEST_GAIN=0.01           what is left of the sound then, for a recording of it (tests\runs.ps1 sound).
//   GRID1VR_FILE_TRACE=1             what GRID reads and writes from its first moment on (game_files.cpp).
namespace grid1vr::test_sandbox {
namespace {

char documents[MAX_PATH]{};
using FolderPathFn = HRESULT(WINAPI*)(HWND, int, HANDLE, DWORD, LPSTR);
FolderPathFn realFolderPath{};
HRESULT WINAPI HookFolderPath(HWND window, int folder, HANDLE token, DWORD flags, LPSTR path) {
    if((folder & 0xFF) == CSIDL_PERSONAL && path) return strcpy_s(path, MAX_PATH, documents) == 0 ? S_OK : E_FAIL;
    return realFolderPath(window, folder, token, flags, path);
}

using WindowBoolFn = BOOL(WINAPI*)(HWND);
using ShowFn = BOOL(WINAPI*)(HWND, int);
using CreateWindowFn = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
WindowBoolFn realForeground{}, realToTop{};
ShowFn realShow{};
CreateWindowFn realCreateWindow{};

void Behind(HWND window) {
    SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    PostMessageA(window, WM_ACTIVATEAPP, TRUE, 0);
    PostMessageA(window, WM_ACTIVATE, WA_ACTIVE, 0);
    PostMessageA(window, WM_SETFOCUS, 0, 0);
}
BOOL WINAPI HookForeground(HWND) { return TRUE; }
BOOL WINAPI HookToTop(HWND) { return TRUE; }
BOOL WINAPI HookShow(HWND window, int command) {
    const bool shows = command == SW_SHOW || command == SW_SHOWNORMAL || command == SW_SHOWDEFAULT || command == SW_RESTORE || command == SW_SHOWMAXIMIZED;
    const BOOL result = realShow(window, shows ? SW_SHOWNOACTIVATE : command);
    if(shows) Behind(window);
    return result;
}
HWND WINAPI HookCreateWindow(DWORD ex, LPCSTR name, LPCSTR title, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE instance, LPVOID data) {
    const bool top = !parent && !(style & WS_CHILD);
    const HWND window = realCreateWindow(top ? ex | WS_EX_NOACTIVATE : ex, name, title, top ? style & ~WS_VISIBLE : style, x, y, w, h, parent, menu, instance, data);
    if(top && window && (style & WS_VISIBLE)) {
        realShow(window, SW_SHOWNOACTIVATE);
        Behind(window);
    }
    return window;
}

// Sound: GRID plays through OpenAL, its films through Bink. (Muting the program in Windows instead
// would stay with the player's own grid.exe.)
constexpr int kGain = 0x100A; // AL_GAIN
using ListenerFn = void(__cdecl*)(int, float);
using MakeCurrentFn = char(__cdecl*)(void*);
ListenerFn realListener{};
MakeCurrentFn realMakeCurrent{};
float left = 0;
void __cdecl HookListener(int parameter, float value) { realListener(parameter, parameter == kGain ? value * left : value); }
char __cdecl HookMakeCurrent(void* context) {
    const char result = realMakeCurrent(context);
    if(result && context) realListener(kGain, left);
    return result;
}

template <class F> bool HookApi(const wchar_t* module, const char* name, F detour, F* real) {
    return MH_CreateHookApi(module, name, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(real)) == MH_OK &&
           MH_EnableHook(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(module), name))) == MH_OK;
}

} // namespace

void Install() noexcept {
    wchar_t flag[4]{};
    const bool folder = GetEnvironmentVariableA("GRID1VR_TEST_DOCUMENTS", documents, MAX_PATH) > 0;
    const bool quiet = GetEnvironmentVariableW(L"GRID1VR_TEST_QUIET", flag, 4) && flag[0] == L'1';
    if(!folder && !quiet) return;
    MH_Initialize();
    game_files::Trace();
    bool ok = !folder || HookApi(L"shell32.dll", "SHGetFolderPathA", &HookFolderPath, &realFolderPath);
    // Without its own Documents folder a test must not run: it would write into the player's saves.
    if(!ok) TerminateProcess(GetCurrentProcess(), 0x7E57);
    if(quiet)
        ok = HookApi(L"user32.dll", "SetForegroundWindow", &HookForeground, &realForeground) &
             HookApi(L"user32.dll", "BringWindowToTop", &HookToTop, &realToTop) & HookApi(L"user32.dll", "ShowWindow", &HookShow, &realShow) &
             HookApi(L"user32.dll", "CreateWindowExA", &HookCreateWindow, &realCreateWindow);
    wchar_t gain[16]{};
    if(GetEnvironmentVariableW(L"GRID1VR_TEST_GAIN", gain, 16)) left = std::clamp(float(_wtof(gain)), 0.0f, 0.05f);
    // Loaded with the game (one of its own imports); the stand-in has none.
    if(quiet && GetModuleHandleW(L"OpenAL32.dll") && HookApi(L"OpenAL32.dll", "alListenerf", &HookListener, &realListener))
        HookApi(L"OpenAL32.dll", "alcMakeContextCurrent", &HookMakeCurrent, &realMakeCurrent);
}

} // namespace grid1vr::test_sandbox
