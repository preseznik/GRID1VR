#include "common.h"
#include "input_filter.h"
#include <MinHook.h>
#include <xinput.h>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>

// Test-only virtual gamepad and keyboard (CMake option GRID1VR_TEST_HOOKS, never in a release build).
//
// With GRID1VR_TEST_PAD=1 a test script drives the game by writing one line to
// <log folder>\pad.state; each new SEQUENCE number is one input:
//   "SEQUENCE BUTTONS [HOLD_MS [RIGHT_TRIGGER [LEFT_X [LEFT_TRIGGER [RIGHT_X]]]]]"  XInput pad 0 (always connected): BUTTONS
//                                                         is an XINPUT_GAMEPAD_* mask, decimal or 0x hex
//   "SEQUENCE k KEY[,KEY...] [HOLD_MS]"                   DirectInput keyboard: DIK_* scan codes
// held for HOLD_MS (default 150). Real devices keep working; their input is combined with the test's.
// This reaches the game's menus and races without SendInput, which would type into whatever window
// has the focus on the user's desktop.
namespace grid1vr::test_pad {
namespace {

using GetCapabilitiesFn = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);
GetCapabilitiesFn realGetCapabilities{};

std::mutex lock;
wchar_t statePath[MAX_PATH]{};
ULONGLONG lastRead = 0, holdUntil = 0;
long lastSequence = -1;
WORD buttons = 0;
BYTE rightTrigger = 0, leftTrigger = 0;
SHORT leftX = 0, rightX = 0;
DWORD packet = 0;
BYTE keys[8]{};
unsigned keyCount = 0;
bool keysDown = false;     // press events sent through GetDeviceData, release not yet
DWORD eventSequence = 0x40000000;
int vks[8]{};              // "v": virtual keys GetAsyncKeyState reports held (and the game window in front)
unsigned vkCount = 0;
using AsyncKeyFn = SHORT(WINAPI*)(int);
using ForegroundFn = HWND(WINAPI*)();
AsyncKeyFn realAsyncKey{};
ForegroundFn realForeground{};

void Poll() {
    const ULONGLONG now = GetTickCount64();
    if(now - lastRead < 30) return;
    lastRead = now;
    FILE* file{};
    if(_wfopen_s(&file, statePath, L"rb") || !file) return;
    char text[160]{};
    const size_t length = fread(text, 1, sizeof text - 1, file);
    fclose(file);
    text[length] = 0;
    long sequence = -1;
    char kind[8]{};
    if(sscanf_s(text, "%ld %7s", &sequence, kind, unsigned(sizeof kind)) < 2 || sequence == lastSequence) return;
    lastSequence = sequence;
    unsigned hold = 150;
    if(strcmp(kind, "v") == 0) {
        char list[96]{};
        sscanf_s(text, "%*ld %*s %95s %u", list, unsigned(sizeof list), &hold);
        vkCount = 0;
        for(char* token = list; *token && vkCount < std::size(vks);) {
            char* end{};
            const unsigned long code = strtoul(token, &end, 0);
            if(end == token) break;
            vks[vkCount++] = int(code);
            token = *end == ',' ? end + 1 : end;
        }
        keyCount = 0;
        buttons = 0;
        rightTrigger = leftTrigger = 0;
        leftX = rightX = 0;
        Log("test pad: sequence %ld virtual keys %s for %u ms", sequence, list, hold);
    } else if(strcmp(kind, "k") == 0) {
        char list[96]{};
        sscanf_s(text, "%*ld %*s %95s %u", list, unsigned(sizeof list), &hold);
        keyCount = 0;
        for(char* token = list; *token && keyCount < std::size(keys);) {
            char* end{};
            const unsigned long code = strtoul(token, &end, 0);
            if(end == token) break;
            keys[keyCount++] = BYTE(code);
            token = *end == ',' ? end + 1 : end;
        }
        buttons = 0;
        rightTrigger = leftTrigger = 0;
        leftX = rightX = 0;
        vkCount = 0;
        Log("test pad: sequence %ld keys %s for %u ms", sequence, list, hold);
    } else {
        unsigned mask = 0, trigger = 0, left = 0;
        int x = 0, rx = 0;
        sscanf_s(text, "%*ld %i %u %u %d %u %d", &mask, &hold, &trigger, &x, &left, &rx);
        rightX = SHORT(rx < -32768 ? -32768 : rx > 32767 ? 32767 : rx);
        leftTrigger = BYTE(left > 255 ? 255 : left);
        buttons = WORD(mask);
        rightTrigger = BYTE(trigger > 255 ? 255 : trigger);
        leftX = SHORT(x < -32768 ? -32768 : x > 32767 ? 32767 : x);
        keyCount = 0;
        vkCount = 0;
        ++packet;
        Log("test pad: sequence %ld buttons %04x for %u ms, right trigger %u, left x %d, left trigger %u", sequence, mask, hold, trigger, x, left);
    }
    holdUntil = now + hold;
}

bool Held() { return GetTickCount64() < holdUntil; }

DWORD TestState(DWORD user, XINPUT_STATE* state, DWORD result) {
    if(user != 0 || !state) return result;
    if(result != ERROR_SUCCESS) *state = {};
    std::lock_guard guard(lock);
    Poll();
    if(Held()) {
        state->Gamepad.wButtons |= buttons;
        if(rightTrigger) state->Gamepad.bRightTrigger = rightTrigger;
        if(leftTrigger) state->Gamepad.bLeftTrigger = leftTrigger;
        if(leftX) state->Gamepad.sThumbLX = leftX;
        if(rightX) state->Gamepad.sThumbRX = rightX;
    }
    state->dwPacketNumber += packet * 2 + (Held() ? 1 : 0);
    return ERROR_SUCCESS;
}

DWORD WINAPI HookGetCapabilities(DWORD user, DWORD flags, XINPUT_CAPABILITIES* caps) {
    const DWORD result = realGetCapabilities(user, flags, caps);
    if(user != 0 || !caps || result == ERROR_SUCCESS) return result;
    *caps = {};
    caps->Type = XINPUT_DEVTYPE_GAMEPAD;
    caps->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    return ERROR_SUCCESS;
}

// Added to the game's keyboard by input_filter.cpp (which owns the DirectInput hooks).
HRESULT TestDeviceState(IDirectInputDevice8A*, void* data, HRESULT hr) {
    std::lock_guard guard(lock);
    Poll();
    if(FAILED(hr)) memset(data, 0, 256); // not acquired (no focus): the test still types
    if(Held())
        for(unsigned i = 0; i < keyCount; ++i) static_cast<BYTE*>(data)[keys[i]] = 0x80;
    return keyCount && Held() ? DI_OK : hr;
}

HRESULT TestDeviceData(IDirectInputDevice8A*, DIDEVICEOBJECTDATA* data, DWORD* count, DWORD capacity, HRESULT hr) {
    std::lock_guard guard(lock);
    Poll();
    if(FAILED(hr)) *count = 0;
    const bool held = Held() && keyCount;
    if(held == keysDown) return FAILED(hr) && keysDown ? DI_OK : hr;
    if(*count + keyCount > capacity) return hr; // next call
    for(unsigned i = 0; i < keyCount; ++i) {
        DIDEVICEOBJECTDATA& event = data[(*count)++];
        event = {};
        event.dwOfs = keys[i];
        event.dwData = held ? 0x80 : 0;
        event.dwTimeStamp = GetTickCount();
        event.dwSequence = ++eventSequence;
    }
    keysDown = held;
    return DI_OK;
}

SHORT WINAPI HookAsyncKey(int key) {
    {
        std::lock_guard guard(lock);
        Poll();
        if(Held())
            for(unsigned i = 0; i < vkCount; ++i)
                if(vks[i] == key) return static_cast<SHORT>(-32768); // held
    }
    return realAsyncKey(key);
}

BOOL CALLBACK FindOwnWindow(HWND window, LPARAM result) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if(process != GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
    *reinterpret_cast<HWND*>(result) = window;
    return FALSE;
}

HWND WINAPI HookForeground() {
    bool injecting = false;
    {
        std::lock_guard guard(lock);
        injecting = vkCount && Held();
    }
    if(injecting) {
        HWND own{};
        EnumWindows(&FindOwnWindow, reinterpret_cast<LPARAM>(&own));
        if(own) return own;
    }
    return realForeground();
}

} // namespace

void Install() noexcept {
    wchar_t flag[4]{};
    if(GetEnvironmentVariableW(L"GRID1VR_TEST_PAD", flag, 4) != 1 || flag[0] != L'1') return;
    swprintf_s(statePath, L"%s\\pad.state", GetConfig().logDir);
    HMODULE xinput = GetModuleHandleW(L"xinput1_3.dll");
    if(!xinput) xinput = LoadLibraryW(L"xinput1_3.dll");
    void* getCaps = xinput ? reinterpret_cast<void*>(GetProcAddress(xinput, "XInputGetCapabilities")) : nullptr;
    input::SetTestPad(&TestState);
    const bool a = input::InstallPad();
    MH_STATUS b = getCaps ? MH_CreateHook(getCaps, reinterpret_cast<void*>(&HookGetCapabilities),
                                          reinterpret_cast<void**>(&realGetCapabilities))
                          : MH_ERROR_FUNCTION_NOT_FOUND;
    if(b == MH_OK) b = MH_EnableHook(getCaps);
    Log("test pad: XInputGetState %s, XInputGetCapabilities %s; driven by %ls", a ? "MH_OK" : "failed", MH_StatusToString(b),
        statePath);
    input::SetTestFilters(&TestDeviceState, &TestDeviceData);
    input::Install();
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    void* asyncKey = user32 ? reinterpret_cast<void*>(GetProcAddress(user32, "GetAsyncKeyState")) : nullptr;
    void* foreground = user32 ? reinterpret_cast<void*>(GetProcAddress(user32, "GetForegroundWindow")) : nullptr;
    MH_STATUS c = asyncKey ? MH_CreateHook(asyncKey, reinterpret_cast<void*>(&HookAsyncKey), reinterpret_cast<void**>(&realAsyncKey))
                           : MH_ERROR_FUNCTION_NOT_FOUND;
    if(c == MH_OK) c = MH_EnableHook(asyncKey);
    MH_STATUS d = foreground ? MH_CreateHook(foreground, reinterpret_cast<void*>(&HookForeground), reinterpret_cast<void**>(&realForeground))
                             : MH_ERROR_FUNCTION_NOT_FOUND;
    if(d == MH_OK) d = MH_EnableHook(foreground);
    Log("test pad: GetAsyncKeyState %s, GetForegroundWindow %s", MH_StatusToString(c), MH_StatusToString(d));
}

} // namespace grid1vr::test_pad
