#include "table_hook.h"
#include <cstring>
#include <intrin.h>

// Races start in the driver's seat in VR (GRID1VR_COCKPIT_START, on by default).
//
// A car's views (cars\<id>\cameras.xml: chase_close, chase_far, bumper, bonnet, head-cam and the replay's)
// go by their names. As a race starts, GRID shows the one it keeps in the player's profile, the value
// "current_camera": there it is told head-cam, which every car has. As the race is left, GRID puts the view
// shown last into the profile; that is left out, so the one kept for the monitor stays as it is. The
// change-view button works as always.
namespace grid1vr::cockpit_start {
namespace {

// A text value of the profile: Get, thiscall() -> text, and Set, thiscall(text), in its class's table.
constexpr build::Slot kGet[build::Count] = {{0xCDBCC0, {0x47F950, "8d 41 4c 8b 49 48 50 e8 84 0e 40 00 85 c0 74 04 83 c0 08 c3 b8 94 56 cb"}}};
constexpr build::Slot kSet[build::Count] = {{0xCDBCC4, {0x47F970, "83 ec 50 8b 44 24 54 56 6a 40 8b f1 50 8d 4c 24 14 51 c6 44 24 10 04 e8"}}};
constexpr unsigned kName = 0x4C; // in the value: its name, as text
// Where the race's start reads the view, and where a race that is left keeps it, with one of three calls.
struct Calls {
    build::Site all[2];
};
constexpr Calls kCalls[build::Count] = {{{
    {0x5827A0, "c8 8b 42 18 53 ff d0 8b d8 85 db 74 59"},
    {0x584F48, "8b 55 00 8b 42 1c 83 c6 70 56 8b cd ff d0 c6 44 24 13 01 83 c7 01 3b 7c 24 18 72 ac eb 0e 8b 55 00 83 c0 70 50 8b 42 1c 8b cd ff d0 "
               "a1 00 e0 e6 00 85 c0 74 0b 8b 55 00 50 8b 42 1c 8b cd ff d0"},
}}};
constexpr unsigned kStartReturns = 7, kKeepReturns[] = {0x0E, 0x2C, 0x40};
constexpr const char* kSeat = "head-cam";

using GetFn = const char*(__fastcall*)(BYTE* value, void* edx);
using SetFn = uint32_t(__fastcall*)(BYTE* value, void* edx, const char* text);
GetFn realGet{};
SetFn realSet{};
uintptr_t startReturn = 0, keep = 0;

bool IsView(const BYTE* value) { return strncmp(reinterpret_cast<const char*>(value + kName), "current_camera", 15) == 0; }

const char* __fastcall HookGet(BYTE* value, void*) {
    const char* kept = realGet(value, nullptr);
    if(reinterpret_cast<uintptr_t>(_ReturnAddress()) != startReturn || !IsView(value)) return kept;
    static unsigned told = 0;
    if(told++ < 20) Log("cockpit start: the race starts in the driver's seat (GRID keeps \"%s\")", kept ? kept : "");
    return kSeat;
}

uint32_t __fastcall HookSet(BYTE* value, void*, const char* text) {
    const auto from = reinterpret_cast<uintptr_t>(_ReturnAddress());
    for(const unsigned at : kKeepReturns) {
        if(from != keep + at || !IsView(value)) continue;
        static bool told = false;
        if(!told) Log("cockpit start: GRID keeps the view you had on the monitor");
        told = true;
        return 0;
    }
    return realSet(value, nullptr, text);
}

} // namespace

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.vr || !GetHost().supported) return;
    if(!config.cockpitStart) {
        Log("cockpit start: off, races start in GRID's own view");
        return;
    }
    const auto& calls = ForBuild(kCalls)->all;
    if(!build::MatchesAll("cockpit start", calls)) return;
    startReturn = calls[0].at + kStartReturns;
    keep = calls[1].at;
    // Keeping the view first: races that start in the cockpit must not change what the profile holds.
    if(SwapSlot(ForBuild(kSet), "cockpit start: the profile's values, writing", &HookSet, &realSet))
        SwapSlot(ForBuild(kGet), "cockpit start: the profile's values, reading", &HookGet, &realGet);
}

} // namespace grid1vr::cockpit_start
