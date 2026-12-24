#include "input_filter.h"
#include "settings_panel.h"
#include "vr_screen.h"
#include <MinHook.h>
#include <atomic>
#include <cstdlib>
#include <iterator>
#include <mutex>

namespace grid1vr::input {
namespace {

using DeviceStateFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, DWORD, void*);
using DeviceDataFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, DWORD, DIDEVICEOBJECTDATA*, DWORD*, DWORD);
DeviceStateFn realDeviceState{};
DeviceDataFn realDeviceData{};
StateFilter testState{};
DataFilter testData{};

std::mutex lock;
IDirectInputDevice8A* keyboards[4]{};
IDirectInputDevice8A* others[8]{};

// The game's keyboard devices, told apart from its other DirectInput devices once each.
bool IsKeyboard(IDirectInputDevice8A* device) {
    std::lock_guard guard(lock);
    for(auto* known : keyboards) if(known == device) return true;
    for(auto* known : others) if(known == device) return false;
    DIDEVCAPS caps{sizeof caps};
    const bool keyboard = SUCCEEDED(device->GetCapabilities(&caps)) && GET_DIDEVICE_TYPE(caps.dwDevType) == DI8DEVTYPE_KEYBOARD;
    IDirectInputDevice8A** list = keyboard ? keyboards : others;
    const size_t slots = keyboard ? std::size(keyboards) : std::size(others);
    for(size_t i = 0; i < slots; ++i)
        if(!list[i]) { list[i] = device; break; }
    Log("input: DirectInput device %p is %s", static_cast<void*>(device), keyboard ? "a keyboard" : "not a keyboard");
    return keyboard;
}

unsigned HeldWithIt() {
    const auto down = [](int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; };
    return (down(VK_CONTROL) ? kCtrl : 0) | (down(VK_MENU) ? kAlt : 0) | (down(VK_SHIFT) ? kShift : 0);
}

// For each of the two ways to read the keyboard.
TakenKeys takenFromState, takenFromEvents;

bool Take(TakenKeys& from, unsigned dik, bool down, unsigned held) {
    static const Shortcut all[] = {{DikOf(GetConfig().recenterKey), GetConfig().recenterMods},
                                   {DikOf(GetConfig().vrKey), GetConfig().vrMods},
                                   {DikOf(GetConfig().fpsKey), GetConfig().fpsMods},
                                   {DikOf(GetConfig().shotKey), GetConfig().shotMods}};
    if(!from.Take(dik, down, down && IsShortcut(all, dik, held))) return false;
    static std::atomic<bool> told{false};
    if(!told.exchange(true)) Log("input: the keys of the mod's shortcuts do not reach the game while they are held (the first: %02x)", dik);
    return true;
}

HRESULT STDMETHODCALLTYPE HookDeviceState(IDirectInputDevice8A* device, DWORD size, void* data) {
    HRESULT hr = realDeviceState(device, size, data);
    if(SUCCEEDED(hr)) FilterWheel(size, data);
    if(!data || size != 256 || !IsKeyboard(device)) return hr;
    if(testState) hr = testState(device, data, hr);
    if(SUCCEEDED(hr) && vr::Live()) {
        BYTE* keys = static_cast<BYTE*>(data);
        const unsigned held = HeldWithIt();
        for(unsigned dik = 0; dik < 256; ++dik) {
            const bool taken = Take(takenFromState, dik, keys[dik] != 0, held);
            if(keys[dik] && (taken || panel::BlocksDik(dik))) keys[dik] = 0;
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookDeviceData(IDirectInputDevice8A* device, DWORD size, DIDEVICEOBJECTDATA* data, DWORD* count, DWORD flags) {
    const DWORD capacity = count ? *count : 0;
    HRESULT hr = realDeviceData(device, size, data, count, flags);
    if(!data || !count || size != sizeof(DIDEVICEOBJECTDATA) || (flags & DIGDD_PEEK) || !IsKeyboard(device)) return hr;
    if(testData) hr = testData(device, data, count, capacity, hr);
    if(SUCCEEDED(hr) && vr::Live()) {
        DWORD kept = 0;
        const unsigned held = *count ? HeldWithIt() : 0;
        for(DWORD i = 0; i < *count; ++i) {
            const bool down = (data[i].dwData & 0x80) != 0;
            // A key let go while the panel is open may have been down before it: GRID is told.
            if(!Take(takenFromEvents, data[i].dwOfs, down, held) && !(down && panel::BlocksDik(data[i].dwOfs))) data[kept++] = data[i];
        }
        *count = kept;
    }
    return hr;
}

using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
GetStateFn realGetState{};
PadSource testPad{};
PadObserver observer{};

DWORD RawState(DWORD user, XINPUT_STATE* state) {
    DWORD result = realGetState(user, state);
    if(testPad) result = testPad(user, state, result);
    return result;
}

DWORD WINAPI HookGetState(DWORD user, XINPUT_STATE* state) {
    const DWORD result = RawState(user, state);
    if(result != ERROR_SUCCESS || !state) return result;
    if(observer) observer(user, state->Gamepad);
    if(vr::Live()) panel::FilterPad(user, state->Gamepad); // there is no panel on the flat screen
    return result;
}

} // namespace

void SetTestPad(PadSource source) noexcept { testPad = source; }
void SetPadObserver(PadObserver watch) noexcept { observer = watch; }

bool InstallPad() noexcept {
    static bool done = false;
    if(done) return realGetState != nullptr;
    done = true;
    HMODULE xinput = GetModuleHandleW(L"xinput1_3.dll");
    if(!xinput) xinput = LoadLibraryW(L"xinput1_3.dll");
    void* target = xinput ? reinterpret_cast<void*>(GetProcAddress(xinput, "XInputGetState")) : nullptr;
    MH_STATUS status = target ? MH_CreateHook(target, reinterpret_cast<void*>(&HookGetState), reinterpret_cast<void**>(&realGetState))
                              : MH_ERROR_FUNCTION_NOT_FOUND;
    if(status == MH_OK) status = MH_EnableHook(target);
    if(status != MH_OK) realGetState = nullptr;
    Log("input: XInputGetState (xinput1_3) %s", MH_StatusToString(status));
    return realGetState != nullptr;
}

bool ReadPads(XINPUT_GAMEPAD& pad) noexcept {
    pad = {};
    if(!realGetState) return false;
    bool any = false;
    static ULONGLONG again[XUSER_MAX_COUNT]{}; // an empty place is asked every two seconds: Windows looks for a controller each time
    const ULONGLONG now = GetTickCount64();
    for(DWORD user = 0; user < XUSER_MAX_COUNT; ++user) {
        XINPUT_STATE state{};
        if(now < again[user]) continue;
        if(RawState(user, &state) != ERROR_SUCCESS) {
            again[user] = now + 2000;
            continue;
        }
        any = true;
        const XINPUT_GAMEPAD& g = state.Gamepad;
        pad.wButtons |= g.wButtons;
        if(std::abs(int(g.sThumbLX)) > std::abs(int(pad.sThumbLX))) pad.sThumbLX = g.sThumbLX;
        if(std::abs(int(g.sThumbLY)) > std::abs(int(pad.sThumbLY))) pad.sThumbLY = g.sThumbLY;
        if(std::abs(int(g.sThumbRX)) > std::abs(int(pad.sThumbRX))) pad.sThumbRX = g.sThumbRX;
        if(std::abs(int(g.sThumbRY)) > std::abs(int(pad.sThumbRY))) pad.sThumbRY = g.sThumbRY;
        pad.bLeftTrigger = (std::max)(pad.bLeftTrigger, g.bLeftTrigger);
        pad.bRightTrigger = (std::max)(pad.bRightTrigger, g.bRightTrigger);
    }
    return any;
}

void FilterWheel(DWORD size, void* state) noexcept {
    if(size != sizeof(DIJOYSTATE2) || !state || !panel::HoldsRace()) return;
    auto& wheel = *static_cast<DIJOYSTATE2*>(state);
    memset(wheel.rgbButtons, 0, sizeof wheel.rgbButtons);
    memset(wheel.rgdwPOV, 0xFF, sizeof wheel.rgdwPOV);
}

void SetTestFilters(StateFilter state, DataFilter data) noexcept {
    testState = state;
    testData = data;
}

bool Install() noexcept {
    static bool done = false, ok = false;
    if(done) return ok;
    done = true;
    HMODULE dinput = GetModuleHandleW(L"dinput8.dll");
    if(!dinput) dinput = LoadLibraryW(L"dinput8.dll");
    using CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);
    const auto create = dinput ? reinterpret_cast<CreateFn>(GetProcAddress(dinput, "DirectInput8Create")) : nullptr;
    IDirectInput8A* direct{};
    IDirectInputDevice8A* keyboard{};
    if(!create || FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8A, reinterpret_cast<void**>(&direct),
                                nullptr)) ||
       FAILED(direct->CreateDevice(GUID_SysKeyboard, &keyboard, nullptr))) {
        Log("input: no DirectInput keyboard to hook");
        if(direct) direct->Release();
        return false;
    }
    // Every keyboard device shares the vtable of this one; it stays alive so the functions do too.
    void** vtable = *reinterpret_cast<void***>(keyboard);
    MH_STATUS a = MH_CreateHook(vtable[9], reinterpret_cast<void*>(&HookDeviceState), reinterpret_cast<void**>(&realDeviceState));
    if(a == MH_OK) a = MH_EnableHook(vtable[9]);
    MH_STATUS b = MH_CreateHook(vtable[10], reinterpret_cast<void*>(&HookDeviceData), reinterpret_cast<void**>(&realDeviceData));
    if(b == MH_OK) b = MH_EnableHook(vtable[10]);
    Log("input: DirectInput keyboard GetDeviceState %s, GetDeviceData %s", MH_StatusToString(a), MH_StatusToString(b));
    ok = a == MH_OK && b == MH_OK;
    return ok;
}

} // namespace grid1vr::input
