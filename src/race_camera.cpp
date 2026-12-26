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
//
// A replay has a director of its own, with the cameras beside the track and those of the car it follows. What it
// shows is a stand-in, which gets the pose and the name of the camera it has chosen.
namespace grid1vr::race_camera {
namespace {

using scene::Read;

// Camera::Shown(int), thiscall: the view shown, 0 with looking back.
constexpr build::Site kShownView[build::Count] = {{0x82D190, "8b 44 24 04 50 e8 b6 62 ff ff 8b 00 c2 04 00"}};
// ReplayDirector::Chosen(), thiscall: the view it has chosen.
constexpr build::Site kChosenView[build::Count] = {{0x922900, "56 8b f1 8b 86 14 0d 00 00 8b 4e 04 57 50 e8"}};
// Where the game takes the camera from the race; where it compares a view's name; where the garage forbids
// the telemetry, with what that sets; and where it asks what runs of the race, with what that reads.
constexpr build::Site kPlaces[][10] = {{
    {0x607C16, "8b 88 50 22 00 00 85 c9 8b 7f 7c 89 7c 24 28 c7 44 24 14 00 00 00 00 74 07 8b 49 24"},
    {0x608067, "8b 7c 24 14 6a 00 8b cf e8 1c 51 22 00 83 c0 70 50 68 4c ee cc 00 e8"},
    {0x58EBAC, "6a 00 8d 8f 00 23 00 00 e8 a7 a9 09 00"},
    {0x629560, "8a 44 24 04 88 41 06 c2 04 00"},
    {0x656643, "8d 4e 20 e8 e5 1d 21 00 83 f8 02 75 25"}, // what runs: 2, all of it
    {0x868430, "8b 41 10 c3"},
    {0x607C49, "8b 80 54 22 00 00 85 c0 74 21 8b 48 14 85 c9"},          // where the replay's director is
    {0x92D49D, "8b 16 8b 42 20 68 18 55 ce 00 8b ce 89 74 24 20 ff d0"}, // it asks a view for its kind
    {0x59AD57, "8b 47 24 8d 88 f0 cd 00 00 e8 bb f9 3f 00 84 c0 75 6b"}, // the race asks whether your car is wrecked,
    {0x99A720, "33 c0 83 b9 44 04 00 00 07 0f 95 c0 c3"},                // and what of its damage that reads
}};
// That function of a view's class returns the kind's name. A class is told by which one it has: fixed to a car
// ("Mounted", and "Head" as the driver's head is), flying after it ("Chase"), or the stand-in ("null"). The others
// stand somewhere: "Zoom", "Static", "LookAt".
struct Kinds {
    build::Site all[4];
};
constexpr Kinds kKinds[build::Count] = {{{
    {0x7F4B50, "b8 70 ca ce 00 c3"},
    {0x7F3980, "b8 60 e9 cf 00 c3"},
    {0x7F31A0, "b8 90 1b cb 00 c3"},
    {0x7F4EE0, "b8 dc 9a cf 00 c3"},
}}};
enum : int { kMounted, kHead, kChase, kStandIn };
// A camera beside the track can have a way (GRID's "sourcePath"), in curves of four points each. Where the camera keeps it;
// where the way keeps that the camera goes along it level with the car ("useTargetProjection"); and what a class of ways has
// to say for a place on it, which tells one of curves: how many points, and where they are.
constexpr build::Site kWays[][4] = {{
    {0x7F16F0, "55 8b ec 83 e4 f0 8b 41 78 81 ec dc 00 00 00 85 c0 56 75 2d"},
    {0x7F173D, "8b 49 7c 72 23 c1 e0 04"},
    {0x7F69A0, "8b 44 24 04 89 81 e8 00 00 00 c2 04 00"},
    {0x81E8E4, "8a 44 24 13 88 47 71 8b c7"},
}};
constexpr unsigned kViewWay = 0xE8, kWayWithCar = 0x71, kWayCount = 0x78, kWayPoints = 0x7C, kWayPlace = 8;
static_assert(std::size(kPlaces) == build::Count && std::size(kWays) == build::Count);
constexpr unsigned kDirector = 0x2250, kDirectorCamera = 0x24, kViewName = 0x70, kViewKind = 0x20, kTelemetryAllowed = 0x2306, kRuns = 0x30;
constexpr unsigned kReplay = 0x2254, kReplayDirector = 0x14;
constexpr unsigned kWreck = 0xCDF0 + 0x444; // of a car: what has wrecked it
constexpr int kNoWreck = 7;
enum : int { kLoaded = 1, kAll = 2, kPaused = 4, kReplays = 8 };
constexpr const char* kNone = "Invalid"; // "Invalid Identifier": so the engine calls a camera that is not there

using ShownViewFn = const BYTE*(__fastcall*)(void* camera, void* edx, int which);
using ChosenViewFn = const BYTE*(__fastcall*)(void* director, void* edx);
ShownViewFn shownView{};
ChosenViewFn chosenView{};
const BYTE* filming{}; // the view that a replay shows in this frame

int KindOf(const BYTE* view) {
    const auto& kinds = ForBuild(kKinds)->all;
    const uintptr_t function = Read<uintptr_t>(Read<const BYTE*>(view, 0), kViewKind);
    for(int i = 0; i < int(std::size(kinds)); ++i)
        if(kinds[i].at == function) return i;
    return -1;
}

bool OnCar(const char* name) {
    static constexpr const char* kOnCar[] = {"head-cam", "dashboard", "bonnet", "bumper"};
    for(const char* view : kOnCar) {
        const size_t length = strlen(view);
        if(strncmp(name, view, length) == 0 && (!name[length] || strcmp(name + length, "_reverse") == 0)) return true;
    }
    return false;
}

// Your car is wrecked: GRID goes out of it, shows it from behind and from beside the track, and then the film of the crash.
bool Wrecked(const BYTE* race) {
    const BYTE* car = race_task::Vehicle(race);
    const bool wrecked = car && Read<int>(car, kWreck) != kNoWreck;
    static bool told = false;
    if(wrecked && !told) Log("camera: your car is wrecked");
    told = wrecked;
    return wrecked;
}

bool Look(Shown& shown) {
    filming = nullptr;
    __try {
        const BYTE* race = race_task::InFrame();
        if(!race) return true;
        const int runs = Read<int>(race, kRuns);
        shown.replay = runs == kReplays;
        shown.between = !shown.replay && (!Read<BYTE>(race, kTelemetryAllowed) || runs == kLoaded);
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
        shown.none = strcmp(shown.name, kNone) == 0;
        int kind = KindOf(view);
        const BYTE* replay = kind == kStandIn ? Read<const BYTE*>(race, kReplay) : nullptr;
        void* chooses = replay ? Read<void*>(replay, kReplayDirector) : nullptr;
        const BYTE* chosen = chooses ? chosenView(chooses, nullptr) : nullptr;
        if(chosen) kind = KindOf(chosen);
        filming = chosen ? chosen : view;
        shown.fixed = kind == kMounted || kind == kHead;
        shown.follows = kind == kChase;
        shown.onCar = OnCar(shown.name);
        shown.replay |= shown.race && (shown.fixed || shown.follows) && strncmp(shown.name, "replay_", 7) == 0; // after the finish
        shown.replay |= shown.race && !shown.paused && Wrecked(race) && !shown.onCar;
#ifdef GRID1VR_TEST_HOOKS
        const BYTE* of = Read<const BYTE*>(race, kReplay);
        const BYTE* chooser = of ? Read<const BYTE*>(of, kReplayDirector) : nullptr;
        const BYTE* cars = scene::CarManager();
        static int seen[8]{-1, -1, -1, -1, -1, -1, -1, -1};
        const int is[8] = {kind, Read<uintptr_t>(view, 0x60) != 0, Read<uintptr_t>(view, 0x64) != 0, of ? of[0x41] : -1, of ? of[0x42] : -1,
                           chooser ? chooser[0xD20] : -1, chooser ? Read<int>(chooser, 0xD14) : -1, cars ? Read<int>(cars, 0x1EA8) : -1};
        static unsigned lines = 0;
        if(memcmp(seen, is, sizeof is) != 0 && lines++ < 600) {
            memcpy(seen, is, sizeof seen);
            Log("camera: \"%s\" kind %d, on %d, looks at %d, replay %d %d, picked %d, follows %d, car %d", shown.name, is[0], is[1], is[2], is[3], is[4], is[5], is[6], is[7]);
        }
        const BYTE* next = chooses ? chosenView(chooses, nullptr) : nullptr;
        if(next && strncmp(reinterpret_cast<const char*>(next + kViewName), reinterpret_cast<const char*>(view + kViewName), 31) != 0 && lines++ < 600)
            Log("camera: \"%s\" is shown, \"%.31s\" is chosen", shown.name, reinterpret_cast<const char*>(next + kViewName));
#endif
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool Copy(const BYTE* view, replay_place::Way& way) {
    __try {
        const BYTE* along = Read<const BYTE*>(view, kViewWay);
        if(!along || !Read<BYTE>(along, kWayWithCar) || Read<uintptr_t>(Read<const BYTE*>(along, 0), kWayPlace) != kWays[GetHost().build][0].at) return false;
        const int count = Read<int>(along, kWayCount);
        const float* points = Read<const float*>(along, kWayPoints);
        if(!points || count < 4 || count > replay_place::Way::kMost) return false;
        for(int i = 0; i < count; ++i) memcpy(way.points[i], points + i * 4, sizeof way.points[i]);
        way.count = count;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

bool Install() noexcept {
    static const bool ok = [] {
        if(!GetHost().supported || !race_task::InstallFrames()) return false;
        shownView = GameFunction<ShownViewFn>(ForBuild(kShownView), "camera: the view shown");
        chosenView = GameFunction<ChosenViewFn>(ForBuild(kChosenView), "camera: the view a replay has chosen");
        if(!chosenView || !build::MatchesAll("camera", kPlaces[GetHost().build]) || !build::MatchesAll("camera: its kinds", ForBuild(kKinds)->all)) shownView = nullptr;
        return shownView != nullptr;
    }();
    return ok;
}

Shown Now() noexcept {
    Shown shown;
    if(!shownView || !Look(shown)) return {};
    static char told[sizeof shown.name + 1]{};
    static unsigned lines = 0;
    char now[sizeof told];
    sprintf_s(now, "%c%s", shown.race ? 'r' : 'g', shown.name);
    if(strcmp(now, told) != 0 && lines++ < 400)
        Log("camera: %s%s%s%s", shown.name[0] ? "\"" : "", shown.name[0] ? shown.name : "none", shown.name[0] ? "\"" : "", shown.race ? "" : ", not in a race");
    strcpy_s(told, now);
    return shown;
}

bool GoesAlong(replay_place::Way& way) noexcept {
    static const bool known = build::MatchesAll("camera: the ways beside the track", kWays[GetHost().build]);
    way.count = 0;
    return known && filming && Copy(filming, way);
}

} // namespace grid1vr::race_camera
