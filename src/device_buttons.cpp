#include "device_buttons.h"
#include "common.h"
#include <mmsystem.h>
#include <cwchar>

namespace grid1vr::device_buttons {
namespace {

// The joystick id whose product name is name, or ~0u.
UINT Find(const wchar_t* name) {
    const UINT count = joyGetNumDevs();
    for(UINT id = 0; id < count && id < 16; ++id) {
        JOYCAPSW caps{};
        JOYINFOEX info{sizeof info, JOY_RETURNBUTTONS};
        if(joyGetDevCapsW(id, &caps, sizeof caps) == JOYERR_NOERROR && joyGetPosEx(id, &info) == JOYERR_NOERROR &&
           _wcsicmp(caps.szPname, name) == 0)
            return id;
    }
    return ~0u;
}

struct Binding {
    const char* what;
    UINT deviceId = ~0u;     // the joystick id the configured name was found at
    ULONGLONG nextSearch = 0; // when to look for the device again
    bool told = false;

    bool Held(const wchar_t* device, unsigned button) {
        if(!button || !device[0]) return false;
        const ULONGLONG now = GetTickCount64();
        if(deviceId == ~0u) {
            if(now < nextSearch) return false;
            nextSearch = now + 2000;
            deviceId = Find(device);
            if(!told || deviceId != ~0u) {
                Log("%s: %ls button %u %s", what, device, button, deviceId == ~0u ? "(device not found; looking again every 2 s)" : "found");
                told = true;
            }
            if(deviceId == ~0u) return false;
        }
        JOYINFOEX info{sizeof info, JOY_RETURNBUTTONS};
        if(joyGetPosEx(deviceId, &info) != JOYERR_NOERROR) {
            deviceId = ~0u; // unplugged: find it again
            return false;
        }
        return (info.dwButtons & (1u << (button - 1))) != 0;
    }
};
Binding recenter{"recentre button"}, vr{"3D / flat button"};
} // namespace

bool RecenterHeld() noexcept { return recenter.Held(GetConfig().recenterDevice, GetConfig().recenterButton); }
bool VrHeld() noexcept { return vr.Held(GetConfig().vrDevice, GetConfig().vrButton); }

} // namespace grid1vr::device_buttons
