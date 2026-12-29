#include "common.h"
#include "desktop_change.h"
#include "exposure.h"
#include "front_end.h"
#include "head_sound.h"
#include "input_filter.h"
#include "memory_watch.h"
#include "race_pause.h"
#include "race_task.h"
#include "steady_cockpit.h"
#include "stereo.h"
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
//   "SEQUENCE d PERCENT"                                  the test driver takes the pad, or the test wheel (test_driver.cpp); 0 ends it
//   "SEQUENCE o NAME VALUE"                               a setting of the renderer from now on (kOptions), to compare with and without
// held for HOLD_MS (default 150), from when GRID first reads it: on a busy PC that can take a second or two, and
// the next input waits for it. The log says "sequence SEQUENCE" as soon as one is taken.
// Real devices keep working; their input is combined with the test's.
// This reaches the game's menus and races without SendInput, which would type into whatever window
// has the focus on the user's desktop.
namespace grid1vr::test_driver {
void Set(int speed) noexcept;
bool Pad(SHORT& stick, BYTE& go, BYTE& slow) noexcept;
}
namespace grid1vr::test_wheel {
bool Present() noexcept;
}
namespace grid1vr::test_career {
void Open() noexcept;
void Film(int number) noexcept;
}
namespace grid1vr::crash_watch {
void TestIn(int presents) noexcept;
}
namespace grid1vr::name_tags {
void TestNames(int how) noexcept;
}
namespace grid1vr {
Config& TestConfig() noexcept; // host.cpp
}
namespace grid1vr::test_pad {
namespace {

using GetCapabilitiesFn = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);
GetCapabilitiesFn realGetCapabilities{};

std::mutex lock;
wchar_t statePath[MAX_PATH]{};
ULONGLONG lastRead = 0;
ULONGLONG asked = 0;    // when the input came
unsigned holdFor = 0;   // and how long it is held, from when the last one to read it has seen it
enum Reader { kPad, kGridKeys, kOwnKeys, kReaders }; // the controller, GRID's keyboard, the mod's own keys
struct {
    bool needed;
    ULONGLONG since;
} readers[kReaders]{};
constexpr ULONGLONG kPatience = 4000; // for one that never reads it
long lastSequence = -1;
WORD buttons = 0;
BYTE rightTrigger = 0, leftTrigger = 0;
SHORT leftX = 0, rightX = 0;
DWORD packet = 0;
BYTE keys[8]{};
unsigned keyCount = 0;
bool keysDown = false;     // press events sent through GetDeviceData, release not yet
DWORD eventSequence = 0x40000000;
int vks[8]{};              // "v": keys held as on a real keyboard, for GetAsyncKeyState and DirectInput (and the game window in front)
unsigned vkCount = 0;
using AsyncKeyFn = SHORT(WINAPI*)(int);
using ForegroundFn = HWND(WINAPI*)();
AsyncKeyFn realAsyncKey{};
ForegroundFn realForeground{};

// The settings that the renderer looks at in every frame.
constexpr struct {
    const char* name;
    void (*set)(Config&, int);
} kOptions[] = {
    {"outside", [](Config& c, int v) { c.stereoOutside = v != 0; }},
    {"replays", [](Config& c, int v) { c.stereoReplays = v != 0; }},
    {"place", [](Config&, int v) { stereo::TestPlace(v); }}, // beside the track: the place of that number in the track's list
    {"place_cut", [](Config&, int v) { stereo::TestPlaceCut(v); }},
    {"menus", [](Config& c, int v) { c.stereoMenus = v != 0; }},
    {"eyes", [](Config&, int v) { stereo::TestEyes(v); }}, // in the menus' garage, centimetres above the floor
    {"soft", [](Config&, int v) { stereo::TestSoft(v != 0); }},
    {"career", [](Config&, int) { test_career::Open(); }}, // all of it, once the menus are there (test_career.cpp)
    {"film", [](Config&, int v) { test_career::Film(v); }}, // what "View car" shows: that, a new garage, the podium, the first sponsor, a licence
    {"flight", [](Config&, int v) { stereo::TellFlight(v != 0); }},
    {"stand", [](Config&, int v) { front_end::TestCamera(v); }}, // in the menus' garage: at that camera of it, whichever page is shown; -1 as usual
    {"pages", [](Config&, int v) { front_end::Tell(v != 0); }}, // the menus' camera in each frame, into the log
    {"steady", [](Config& c, int v) { c.steadyCockpit = v != 0; }},
    {"lean", [](Config&, int v) { steady_cockpit::TellLean(v != 0); }}, // how GRID moves the driver's head, and where the eyes stay
    {"near", [](Config& c, int v) { c.nearCm = unsigned(v); }},
    {"tilt", [](Config& c, int v) { c.levelCamera = v == 0; }}, // 1 as GRID has it
    {"panels", [](Config& c, int v) { c.cockpitPanels = unsigned(v); }},
    {"light", [](Config& c, int v) { c.exposure = v != 0; }},
    {"lift", [](Config&, int v) { exposure::Tell(v); }}, // how much GRID brightens the picture, so many times into the log
    {"mirror", [](Config& c, int v) { c.mirror = unsigned(v); }},
    {"lod", [](Config& c, int v) { c.carLod = unsigned(v); }},
    {"cull", [](Config& c, int v) { c.cullHead = v != 0; }},
    {"shadows", [](Config& c, int v) { c.shadows = unsigned(v); }}, // 1 or 2: 0 only from the start
    {"smoke", [](Config& c, int v) { c.particles = v != 0; }},
    {"leaves", [](Config& c, int v) { c.leaves = v != 0; }},
    {"sound", [](Config& c, int v) { c.headSound = v != 0; }},
    {"voices", [](Config&, int v) { head_sound::TellVoices(v); }}, // the sounds with a place, into the log with that number
    {"all_right", [](Config&, int v) { head_sound::AllRight(v != 0); }}, // every sound with a place comes from the right
    {"race_sound", [](Config&, int v) { race_pause::TestSound(v != 0); }}, // 1: a race that stands still is heard
    {"rumble", [](Config& c, int v) { c.rumble = unsigned(v); }},
    {"level", [](Config& c, int v) { c.levelHorizon = v != 0; }},
    {"follow", [](Config& c, int v) { c.screenFollow = v != 0; }},
    {"names", [](Config&, int v) { name_tags::TestNames(v); }}, // 0 none, 1 as GRID, from 2 on in Race Day too: the cars 1, 2 .. places from yours
    {"crash", [](Config&, int v) { crash_watch::TestIn(v); }}, // so many frames from now; below 0: in GRID's own code
    {"lost", [](Config&, int) { TestLost(); }}, // the graphics device, for good
    {"desktop", [](Config&, int v) { desktop_change::Test(v); }}, // 1 it changes, 2 and Direct3D 9 gets to know of it
};

ULONGLONG HeldUntil() {
    ULONGLONG from = asked;
    for(const auto& reader : readers) {
        if(!reader.needed) continue;
        if(!reader.since) return asked + kPatience;
        if(reader.since > from) from = reader.since;
    }
    return from + holdFor;
}
bool Held() { return GetTickCount64() < HeldUntil(); }
void Read(Reader reader) {
    if(readers[reader].needed && !readers[reader].since) readers[reader].since = GetTickCount64();
}
bool Unread() {
    if(GetTickCount64() >= asked + kPatience) return false;
    for(const auto& reader : readers)
        if(reader.needed && !reader.since) return true;
    return false;
}

void Poll() {
    const ULONGLONG now = GetTickCount64();
    if(now - lastRead < 30 || Unread()) return;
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
    if(strcmp(kind, "d") == 0) { // keys and buttons can still be pressed meanwhile
        int speed = 0;
        sscanf_s(text, "%*ld %*s %d", &speed);
        test_driver::Set(speed);
        return;
    }
    if(strcmp(kind, "o") == 0) {
        char name[16]{};
        int value = 0;
        sscanf_s(text, "%*ld %*s %15s %d", name, unsigned(sizeof name), &value);
        bool known = false;
        for(const auto& option : kOptions)
            if(strcmp(option.name, name) == 0) {
                option.set(TestConfig(), value);
                known = true;
            }
        Log("test: %s %s %d", known ? "option" : "NO SUCH OPTION", name, value);
        stereo::TimesFromNow();
        return;
    }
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
        for(unsigned i = 0; i < vkCount; ++i)
            if(const unsigned dik = input::DikOf(unsigned(vks[i]))) keys[keyCount++] = BYTE(dik);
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
    asked = now;
    holdFor = hold;
    readers[kPad] = {(buttons || rightTrigger || leftTrigger || leftX || rightX) != 0, 0};
    readers[kGridKeys] = {keyCount != 0, 0};
    readers[kOwnKeys] = {vkCount != 0, 0};
}

DWORD TestState(DWORD user, XINPUT_STATE* state, DWORD result) {
    if(user != 0 || !state) return result;
    if(result != ERROR_SUCCESS) *state = {};
    std::lock_guard guard(lock);
    Poll();
    SHORT stick;
    BYTE go, slow;
    if(!test_wheel::Present() && test_driver::Pad(stick, go, slow)) {
        state->Gamepad.sThumbLX = stick;
        state->Gamepad.bRightTrigger = go;
        state->Gamepad.bLeftTrigger = slow;
        state->dwPacketNumber = GetTickCount();
    }
    Read(kPad);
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
    Read(kGridKeys);
    if(Held())
        for(unsigned i = 0; i < keyCount; ++i) static_cast<BYTE*>(data)[keys[i]] = 0x80;
    // The release is told as well: after a failed read the game goes on with the keys it saw last.
    return keyCount && GetTickCount64() < HeldUntil() + 1000 ? DI_OK : hr;
}

HRESULT TestDeviceData(IDirectInputDevice8A*, DIDEVICEOBJECTDATA* data, DWORD* count, DWORD capacity, HRESULT hr) {
    std::lock_guard guard(lock);
    Poll();
    if(FAILED(hr)) *count = 0;
    Read(kGridKeys);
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
        for(unsigned i = 0; i < vkCount; ++i) {
            if(vks[i] != key) continue;
            Read(kOwnKeys);
            if(Held()) return static_cast<SHORT>(-32768);
        }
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

// How much address space each race leaves, four seconds into it.
void OnRace(BYTE*, const double*) {
    static unsigned number = 0;
    static bool noted = false;
    static ULONGLONG begun = 0, last = 0;
    const ULONGLONG now = GetTickCount64();
    if(now - last > 1000) {
        begun = now;
        noted = false;
    }
    last = now;
    if(noted || now - begun < 4000) return;
    noted = true;
    char when[24];
    sprintf_s(when, "race %u", ++number);
    memory_watch::Note(when);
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
    if(race_task::Install()) race_task::Add(&OnRace);
}

} // namespace grid1vr::test_pad
