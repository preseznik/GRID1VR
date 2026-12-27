#include "stay_awake.h"
#include "common.h"
#include <mmsystem.h>

namespace grid1vr::stay_awake {
namespace {

constexpr UINT kDevices = 16; // as many as Windows' joystick functions know: DirectInput wheels, pedals, Xbox controllers
constexpr DWORD kLook = 1000, kSearch = 30000, kAgain = 10000; // ms: between two looks; for new devices; between two words to Windows

// One of them, as it was when it last counted as moved.
struct Device {
    static constexpr DWORD kTremble = 65536 * 3 / 100; // a worn pedal is never quite still
    JOYINFOEX was{};

    bool Moved(const JOYINFOEX& now) {
        const auto turned = [](DWORD a, DWORD b) { return (a > b ? a - b : b - a) > kTremble; };
        const bool known = was.dwSize != 0;
        const bool moved = turned(now.dwXpos, was.dwXpos) || turned(now.dwYpos, was.dwYpos) || turned(now.dwZpos, was.dwZpos) || turned(now.dwRpos, was.dwRpos) ||
                           turned(now.dwUpos, was.dwUpos) || turned(now.dwVpos, was.dwVpos) || now.dwButtons != was.dwButtons || now.dwPOV != was.dwPOV;
        if(!known || moved) was = now;
        return known && moved;
    }
};

// As a key press does: the times until the monitor goes off and the PC sleeps begin anew.
void Tell() {
#ifdef GRID1VR_TEST_HOOKS
    Log("awake: a wheel or controller moves (a test: Windows is not told)"); // a test run must not turn a monitor on
#else
    SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
#endif
}

HANDLE stop{}, watcher{};

// A thread of its own: Windows takes some 45 ms to look for a device that is not there.
DWORD WINAPI Watch(void*) {
    Device devices[kDevices];
    unsigned there = 0;
    ULONGLONG search = 0, told = 0;
    do {
        const ULONGLONG now = GetTickCount64();
        const bool all = now >= search;
        if(all) search = now + kSearch;
        bool moved = false;
        for(UINT id = 0; id < kDevices; ++id) {
            if(!all && !(there & 1u << id)) continue;
            if(WaitForSingleObject(stop, 0) == WAIT_OBJECT_0) return 0; // GRID ends, and waits half a second at most
            JOYINFOEX info{sizeof info, JOY_RETURNALL};
            if(joyGetPosEx(id, &info) == JOYERR_NOERROR) {
                there |= 1u << id;
                moved |= devices[id].Moved(info);
            } else {
                there &= ~(1u << id);
                devices[id] = {};
            }
        }
        if(moved && (!told || now - told >= kAgain)) {
            if(!told) Log("awake: the monitor stays on as long as a wheel or controller moves");
            told = now;
            Tell();
        }
    } while(WaitForSingleObject(stop, kLook) == WAIT_TIMEOUT);
    return 0;
}

} // namespace

void Begin() noexcept {
    if(stop) return;
    stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    watcher = stop ? CreateThread(nullptr, 256 * 1024, &Watch, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr) : nullptr;
}

void Stop() noexcept {
    if(!watcher) return;
    SetEvent(stop);
    WaitForSingleObject(watcher, 500);
}

} // namespace grid1vr::stay_awake
