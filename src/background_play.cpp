#include "common.h"
#include "game_window.h"
#include <MinHook.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <mmsystem.h>
#include <dsound.h>
#include <atomic>
#include <cstdio>
#include <cstring>

// Background play (GRID1VR_BACKGROUND_PLAY=1): GRID keeps racing while another window is in front
// (a VR dashboard, a chat app, the launcher).
//
// What GRID does when its window loses the foreground, and what changes here:
// - DirectInput devices are made with DISCL_FOREGROUND: a wheel stops reporting (and its force
//   feedback stops) while GRID is behind. Wheels, pedals and other game controllers are asked for
//   with DISCL_BACKGROUND instead (exclusive access, which force feedback needs, is kept). The
//   keyboard and the mouse stay foreground-only, so typing elsewhere never drives the car.
// - DirectSound buffers without DSBCAPS_GLOBALFOCUS go silent behind another window: they get it.
// - Its window's messages pause it: they don't reach it (game_window.cpp).
// XInput controllers (and their rumble) work in the background already.
// The mod also logs each change of the foreground ("focus: ...").
namespace grid1vr::background_play {
namespace {

bool on = false, keepsRunning = false;
std::atomic<unsigned> devicesMoved{0}, keptForeground{0}, buffers{0};

using CooperativeFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8W*, HWND, DWORD);
CooperativeFn realCooperativeA{}, realCooperativeW{};

DWORD DeviceKind(IDirectInputDevice8W* device) {
    DIDEVCAPS caps{};
    caps.dwSize = sizeof caps;
    // GetCapabilities is the 4th method in both the A and W interfaces, with the same structure.
    return SUCCEEDED(device->GetCapabilities(&caps)) ? GET_DIDEVICE_TYPE(caps.dwDevType) : 0;
}

DWORD Background(IDirectInputDevice8W* device, DWORD flags) {
    if(!(flags & DISCL_FOREGROUND)) return flags;
    const DWORD kind = DeviceKind(device);
    if(kind == DI8DEVTYPE_KEYBOARD || kind == DI8DEVTYPE_MOUSE || kind == 0) {
        if(++keptForeground == 1) Log("background play: the keyboard still only reaches GRID while it is in front");
        return flags;
    }
    const unsigned n = ++devicesMoved;
    if(n <= 8) Log("background play: a game controller (DirectInput type %02x) keeps its input and force feedback behind other windows", unsigned(kind));
    return (flags & ~DWORD(DISCL_FOREGROUND)) | DISCL_BACKGROUND;
}

HRESULT STDMETHODCALLTYPE HookCooperativeA(IDirectInputDevice8W* device, HWND window, DWORD flags) {
    return realCooperativeA(device, window, Background(device, flags));
}
HRESULT STDMETHODCALLTYPE HookCooperativeW(IDirectInputDevice8W* device, HWND window, DWORD flags) {
    return realCooperativeW(device, window, Background(device, flags));
}

using CreateBufferFn = HRESULT(STDMETHODCALLTYPE*)(IDirectSound*, LPCDSBUFFERDESC, LPDIRECTSOUNDBUFFER*, LPUNKNOWN);
CreateBufferFn realCreateBuffer{}, realCreateBuffer8{};

HRESULT Create(CreateBufferFn real, IDirectSound* sound, LPCDSBUFFERDESC description, LPDIRECTSOUNDBUFFER* buffer, LPUNKNOWN outer) {
    static std::atomic<unsigned> seen{0};
    if(description && ++seen <= 3)
        Log("background play: a sound buffer with flags %08x%s", unsigned(description->dwFlags),
            description->dwFlags & DSBCAPS_PRIMARYBUFFER ? " (primary)" : description->dwFlags & DSBCAPS_GLOBALFOCUS ? " (plays behind other windows already)" : "");
    if(!description || (description->dwFlags & (DSBCAPS_PRIMARYBUFFER | DSBCAPS_GLOBALFOCUS)))
        return real(sound, description, buffer, outer);
    DSBUFFERDESC changed = *description;
    changed.dwFlags = (changed.dwFlags & ~DWORD(DSBCAPS_STICKYFOCUS)) | DSBCAPS_GLOBALFOCUS;
    const HRESULT result = real(sound, &changed, buffer, outer);
    if(SUCCEEDED(result) && ++buffers == 1) Log("background play: GRID's sound plays on behind other windows");
    return result;
}
HRESULT STDMETHODCALLTYPE HookCreateBuffer(IDirectSound* s, LPCDSBUFFERDESC d, LPDIRECTSOUNDBUFFER* b, LPUNKNOWN o) {
    return Create(realCreateBuffer, s, d, b, o);
}
HRESULT STDMETHODCALLTYPE HookCreateBuffer8(IDirectSound* s, LPCDSBUFFERDESC d, LPDIRECTSOUNDBUFFER* b, LPUNKNOWN o) {
    return Create(realCreateBuffer8, s, d, b, o);
}

MH_STATUS Hook(void* target, void* hook, void** real) {
    MH_STATUS status = MH_CreateHook(target, hook, real);
    if(status == MH_OK) status = MH_EnableHook(target);
    return status;
}

const char* HookInput() {
    HMODULE dinput = LoadLibraryW(L"dinput8.dll");
    using CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);
    const auto create = dinput ? reinterpret_cast<CreateFn>(GetProcAddress(dinput, "DirectInput8Create")) : nullptr;
    if(!create) return "no dinput8";
    void* methods[2]{};
    const IID* interfaces[2] = {&IID_IDirectInput8A, &IID_IDirectInput8W};
    for(int i = 0; i < 2; ++i) {
        IDirectInput8W* direct{};
        IDirectInputDevice8W* keyboard{};
        if(FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, *interfaces[i], reinterpret_cast<void**>(&direct), nullptr))) continue;
        // These stay alive: dinput8 stays loaded and the hooked functions with it.
        if(SUCCEEDED(direct->CreateDevice(GUID_SysKeyboard, &keyboard, nullptr)))
            methods[i] = (*reinterpret_cast<void***>(keyboard))[13]; // SetCooperativeLevel
    }
    MH_STATUS a = methods[0] ? Hook(methods[0], reinterpret_cast<void*>(&HookCooperativeA), reinterpret_cast<void**>(&realCooperativeA))
                             : MH_ERROR_FUNCTION_NOT_FOUND;
    MH_STATUS w = !methods[1] ? MH_ERROR_FUNCTION_NOT_FOUND
                  : methods[1] == methods[0] ? MH_ERROR_ALREADY_CREATED
                                             : Hook(methods[1], reinterpret_cast<void*>(&HookCooperativeW), reinterpret_cast<void**>(&realCooperativeW));
    static char text[96];
    snprintf(text, sizeof text, "DirectInput SetCooperativeLevel A %s, W %s", MH_StatusToString(a), MH_StatusToString(w));
    return text;
}

const char* HookSound() {
    HMODULE dsound = LoadLibraryW(L"dsound.dll");
    using Create8Fn = HRESULT(WINAPI*)(LPCGUID, IDirectSound8**, LPUNKNOWN);
    using CreateFn = HRESULT(WINAPI*)(LPCGUID, IDirectSound**, LPUNKNOWN);
    const auto create8 = dsound ? reinterpret_cast<Create8Fn>(GetProcAddress(dsound, "DirectSoundCreate8")) : nullptr;
    const auto create = dsound ? reinterpret_cast<CreateFn>(GetProcAddress(dsound, "DirectSoundCreate")) : nullptr;
    void* methods[2]{};
    IDirectSound* sound{};
    IDirectSound8* sound8{};
    // Made on the default device: none (no audio device) only leaves GRID's own behaviour.
    if(create && SUCCEEDED(create(nullptr, &sound, nullptr))) methods[0] = (*reinterpret_cast<void***>(sound))[3];
    if(create8 && SUCCEEDED(create8(nullptr, &sound8, nullptr))) methods[1] = (*reinterpret_cast<void***>(sound8))[3];
    MH_STATUS a = methods[0] ? Hook(methods[0], reinterpret_cast<void*>(&HookCreateBuffer), reinterpret_cast<void**>(&realCreateBuffer))
                             : MH_ERROR_FUNCTION_NOT_FOUND;
    MH_STATUS b = !methods[1] ? MH_ERROR_FUNCTION_NOT_FOUND
                  : methods[1] == methods[0] ? MH_ERROR_ALREADY_CREATED
                                             : Hook(methods[1], reinterpret_cast<void*>(&HookCreateBuffer8), reinterpret_cast<void**>(&realCreateBuffer8));
    if(sound) sound->Release();
    if(sound8) sound8->Release();
    static char text[96];
    snprintf(text, sizeof text, "DirectSound CreateSoundBuffer %s, 8: %s", MH_StatusToString(a), MH_StatusToString(b));
    return text;
}

// Logs each change of the foreground between GRID and another window (for the tests and reports).
DWORD WINAPI Watch(void*) {
    int front = -1;
    for(;;) {
        DWORD process = 0;
        if(const HWND window = GetForegroundWindow()) GetWindowThreadProcessId(window, &process);
        const int now = process == GetCurrentProcessId();
        if(now != front) {
            // The other window's program (for reports: keys go to it, not to GRID).
            char program[MAX_PATH] = "";
            if(!now && process)
                if(HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process)) {
                    char path[MAX_PATH];
                    DWORD size = MAX_PATH;
                    if(QueryFullProcessImageNameA(h, 0, path, &size)) {
                        const char* leaf = strrchr(path, '\\');
                        snprintf(program, sizeof program, " (%s)", leaf ? leaf + 1 : path);
                    }
                    CloseHandle(h);
                }
            if(front != -1)
                Log("focus: %s%s", now ? "GRID is in front again" : game_window::RunsOn() ? "another window is in front; GRID keeps running (background play)"
                                                                                               : "another window is in front",
                    program);
            front = now;
        }
        Sleep(250);
    }
}

} // namespace

bool KeepsRunning() noexcept { return keepsRunning; }

void Install() noexcept {
    if(!GetConfig().active) return;
    wchar_t value[4]{};
    const DWORD given = GetEnvironmentVariableW(L"GRID1VR_BACKGROUND_PLAY", value, 4);
    keepsRunning = on = given == 1 && value[0] == L'1';
#ifdef GRID1VR_TEST_HOOKS
    // A test's window stays behind the others; a click elsewhere must not end the test.
    wchar_t quiet[4]{};
    if(!given && GetEnvironmentVariableW(L"GRID1VR_TEST_QUIET", quiet, 4) && quiet[0] == L'1') keepsRunning = true;
#endif
    if(HANDLE thread = CreateThread(nullptr, 0, &Watch, nullptr, 0, nullptr)) CloseHandle(thread);
    if(!on) {
        Log("background play: off");
        return;
    }
    const char* input = HookInput();
    const char* sound = HookSound();
    Log("background play: on (%s; %s)", input, sound);
}

} // namespace grid1vr::background_play
