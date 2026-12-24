#include "race_camera.h"
#include "race_task.h"
#include "scene.h"
#include "table_hook.h"
#include <iterator>

// The race's camera director has the camera that is shown: the player's car's, with its views, or one of
// the cameras of the starting grid, a replay or the finish, each with views of its own. GRID asks it for
// the view shown and tells its views by their names, and so does the mod.
//
// Behind the menus runs a race too, with nobody driving: its garage. The race's telemetry, which the
// controller's rumble belongs to, is allowed as a race begins and forbidden as the garage comes up. The
// race itself says what of it runs: all of it, only the picture while it is paused, a replay.
namespace grid1vr::race_camera {
namespace {

using scene::Read;

// Camera::Shown(int), thiscall: the view shown, 0 with looking back.
constexpr build::Site kShownView[build::Count] = {{0x82D190, "8b 44 24 04 50 e8 b6 62 ff ff 8b 00 c2 04 00"}};
// Where the game takes the camera from the race; where it compares a view's name; where the garage forbids
// the telemetry, with what that sets; and where it asks what runs of the race, with what that reads.
constexpr build::Site kPlaces[][6] = {{
    {0x607C16, "8b 88 50 22 00 00 85 c9 8b 7f 7c 89 7c 24 28 c7 44 24 14 00 00 00 00 74 07 8b 49 24"},
    {0x608067, "8b 7c 24 14 6a 00 8b cf e8 1c 51 22 00 83 c0 70 50 68 4c ee cc 00 e8"},
    {0x58EBAC, "6a 00 8d 8f 00 23 00 00 e8 a7 a9 09 00"},
    {0x629560, "8a 44 24 04 88 41 06 c2 04 00"},
    {0x656643, "8d 4e 20 e8 e5 1d 21 00 83 f8 02 75 25"}, // what runs: 2, all of it
    {0x868430, "8b 41 10 c3"},
}};
static_assert(std::size(kPlaces) == build::Count);
constexpr unsigned kDirector = 0x2250, kDirectorCamera = 0x24, kViewName = 0x70, kTelemetryAllowed = 0x2306, kRuns = 0x30;
enum : int { kLoaded = 1, kAll = 2, kPaused = 4 };

using ShownViewFn = const BYTE*(__fastcall*)(void* camera, void* edx, int which);
ShownViewFn shownView{};

bool Look(Shown& shown) {
    __try {
        const BYTE* race = race_task::Race();
        if(!race) return true;
        const int runs = Read<int>(race, kRuns);
        shown.between = !Read<BYTE>(race, kTelemetryAllowed) || runs == kLoaded;
        shown.race = !shown.between && (runs == kAll || runs == kPaused);
        shown.paused = shown.race && runs == kPaused;
#ifdef GRID1VR_TEST_HOOKS
        static int told[4]{-1, -1, -1, -1}; // what else changes as a race begins, stands still and ends
        const int now[4] = {runs, Read<BYTE>(race, 0x2030), Read<BYTE>(race, 0x2304), Read<BYTE>(race, kTelemetryAllowed)};
        if(memcmp(told, now, sizeof now) != 0) {
            memcpy(told, now, sizeof told);
            Log("camera: the race runs %d, paused %d, telemetry on %d, allowed %d", now[0], now[1], now[2], now[3]);
        }
#endif
        const BYTE* director = Read<const BYTE*>(race, kDirector);
        void* camera = director ? Read<void*>(director, kDirectorCamera) : nullptr;
        const BYTE* view = camera ? shownView(camera, nullptr, 0) : nullptr;
        if(!view) return true;
        for(size_t i = 0; i + 1 < sizeof shown.name; ++i) {
            const char c = Read<char>(view, kViewName + unsigned(i));
            if(c <= ' ' || c > '~') break;
            shown.name[i] = c;
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool OnCar(const char* name) {
    static constexpr const char* kOnCar[] = {"head-cam", "dashboard", "bonnet", "bumper"};
    for(const char* view : kOnCar) {
        const size_t length = strlen(view);
        if(strncmp(name, view, length) == 0 && (!name[length] || strcmp(name + length, "_reverse") == 0)) return true;
    }
    return false;
}

} // namespace

bool Install() noexcept {
    static const bool ok = [] {
        if(!GetHost().supported || !race_task::Install()) return false;
        shownView = GameFunction<ShownViewFn>(ForBuild(kShownView), "camera: the view shown");
        if(shownView && !build::MatchesAll("camera", kPlaces[GetHost().build])) shownView = nullptr;
        return shownView != nullptr;
    }();
    return ok;
}

Shown Now() noexcept {
    Shown shown;
    if(!shownView || !Look(shown)) return {};
    shown.onCar = OnCar(shown.name);
    static char told[sizeof shown.name + 1]{};
    static unsigned lines = 0;
    char now[sizeof told];
    sprintf_s(now, "%c%s", shown.race ? 'r' : 'g', shown.name);
    if(strcmp(now, told) != 0 && lines++ < 400)
        Log("camera: %s%s%s%s", shown.name[0] ? "\"" : "", shown.name[0] ? shown.name : "none", shown.name[0] ? "\"" : "", shown.race ? "" : ", not in a race");
    strcpy_s(told, now);
    return shown;
}

} // namespace grid1vr::race_camera
