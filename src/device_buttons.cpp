#include "device_buttons.h"
#include "common.h"
#include <mmsystem.h>
#include <atomic>
#include <cwchar>

namespace grid1vr::device_buttons {
namespace {

// The joysticks of this product name, a bit for each. Windows gives most of them the same one ("Microsoft
// PC-joystick driver"), so a wheel's pedals or another controller may have it too: the button of any counts.
unsigned Find(const wchar_t* name) {
    unsigned found = 0;
    const UINT count = joyGetNumDevs();
    for(UINT id = 0; id < count && id < 16; ++id) {
        JOYCAPSW caps{};
        JOYINFOEX info{sizeof info, JOY_RETURNBUTTONS};
        if(joyGetDevCapsW(id, &caps, sizeof caps) == JOYERR_NOERROR && joyGetPosEx(id, &info) == JOYERR_NOERROR &&
           _wcsicmp(caps.szPname, name) == 0)
            found |= 1u << id;
    }
    return found;
}

struct Binding {
    const char* what;
    std::atomic<bool> held{false};
    unsigned devices = 0;     // those of the configured name
    ULONGLONG nextSearch = 0; // when to look for them again
    bool told = false;

    void Read(const wchar_t* device, unsigned button) {
        if(!button || !device[0]) return;
        const ULONGLONG now = GetTickCount64();
        if(!devices && now >= nextSearch) {
            nextSearch = now + 5000;
            devices = Find(device);
            if(!told || devices)
                Log("%s: %ls button %u %s", what, device, button, !devices ? "(device not found; looking again every 5 s)" : devices & (devices - 1) ? "found, on several devices of that name" : "found");
            told = true;
        }
        DWORD buttons = 0;
        for(UINT id = 0; id < 16; ++id) {
            JOYINFOEX info{sizeof info, JOY_RETURNBUTTONS};
            if(!(devices & 1u << id)) continue;
            if(joyGetPosEx(id, &info) == JOYERR_NOERROR) buttons |= info.dwButtons;
            else devices = 0; // one is unplugged: find them again
        }
        held = (buttons & (1u << (button - 1))) != 0;
    }
};
Binding recenter{"recentre button"}, vr{"3D / flat button"};
HANDLE stop{}, reader{};

// A thread of its own, not the one that draws: as long as a device is not plugged in, Windows takes some 45 ms to
// look through its joysticks, four pictures long.
DWORD WINAPI Read(void*) {
    const Config& config = GetConfig();
    do {
        recenter.Read(config.recenterDevice, config.recenterButton);
        vr.Read(config.vrDevice, config.vrButton);
    } while(WaitForSingleObject(stop, recenter.devices || vr.devices ? 10 : 500) == WAIT_TIMEOUT);
    return 0;
}

void Start() {
    static const bool started = [] {
        const Config& config = GetConfig();
        if(!(config.recenterButton && config.recenterDevice[0]) && !(config.vrButton && config.vrDevice[0])) return false;
        stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        reader = stop ? CreateThread(nullptr, 256 * 1024, &Read, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr) : nullptr;
        return reader != nullptr;
    }();
    (void)started;
}

bool Held(const Binding& binding) {
    Start();
    return binding.held;
}
} // namespace

bool RecenterHeld() noexcept { return Held(recenter); }
bool VrHeld() noexcept { return Held(vr); }
void Stop() noexcept {
    if(!reader) return;
    SetEvent(stop);
    WaitForSingleObject(reader, 500);
}

} // namespace grid1vr::device_buttons
