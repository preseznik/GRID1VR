#include "race_start.h"
#include "game_files.h"
#include "game_window.h"
#include "menu_flow.h"
#include "table_hook.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

// A race straight from the launcher: GRID1VR_RACE="discipline=8 car=5 livery=61 route=17 pool=120 laps=3",
// the numbers its database (database\database.bin) has for them, and if wanted cars=6 (all of them on the
// track, the player's included) and difficulty=1..6. Races against the clock have minutes=10 for the laps.
//
// Set up as GRID's own Race Day screens do it, without showing one and without a key pressed:
// 1. The way from screen to screen is data (menu_flow.h). A changed copy goes from the loaded profile on
//    to Race Day's race where GRID loads its garage, and closes GRID after the race where it would load the
//    garage again. Loading the profile, the race with its pause menu, Flashbacks and results, and saving are
//    GRID's own. The steps used for it are those of a way past the menus that GRID has but never takes.
// 2. The step that makes Race Day the current career then gives that career its race, the way the screen
//    does as its RACE button is pressed.
// Races are what Race Day has: the launcher offers what the player has there, and GRID counts and saves the
// race like any other of them. Without GRID1VR_RACE, or if anything is not as expected, GRID starts at its
// menus as always.
// In test builds it can hold several races ("...;..."): one after another in one GRID, which then closes.
namespace grid1vr::race_start {
namespace {

// The state "set_career_free_race", entered: thiscall(). Makes Race Day the current career.
constexpr build::Slot kEnter[build::Count] = {{0xCDA398, {0x57ED50, "56 8b f1 e8 08 b2 ef ff 8b 46 04 8b 48 48 8b 11 8b 42 0c c7 40 50 05 00 00 00"}}};
// The same state's way on, asked for once a frame: thiscall(name of the link; none: it stays).
constexpr build::Slot kNext[build::Count] = {{0xCDA3A8, {0x479FF0, "56 8b f1 8b 46 28 a8 20 75 06 83 c8 20 89 46 28 e8 8b 4c 2b 00 84 c0 74 13 80 7e 4c"}}};
// What GRID does with Race Day's choice (0x67B790), step by step, for the number of cars to be ours.
struct Steps {
    build::Site all[9];
};
enum Step { kClearEvent, kDiscipline, kRoute, kPool, kTeams, kCars, kFind, kDifficultyNames, kSounds };
constexpr Steps kSteps[build::Count] = {{{
    {0x65D030, "51 53 56 57 8b f9 33 db 53 8d 8f 9c 00 00 00 e8 4c 27"},                  // event: thiscall()
    {0x637670, "83 ec 24 53 56 57 8b f1 8b 4e 40 68 44 ff cb 00 e8 7b"},                  // career: thiscall(discipline)
    {0x646B70, "83 ec 44 53 55 56 33 db 38 5c 24 54 57 8b f9 0f 84 92"},                  // career: thiscall(timed, laps or minutes, route)
    {0x62A5F0, "8b 44 24 04 83 ec 1c 53 56 8b f1 8b 4e 40 57 68 04 ff cb 00 89 86 38 02 00 00"}, // career: thiscall(pool)
    {0x65FE40, "83 ec 40 53 55 56 8b e9 8b 85 2c 02 00 00 8d b5 28 02 00 00"},            // career: thiscall()
    {0x676F50, "83 ec 1c 55 56 8b f1 8b 46 60 85 c0 57 8d 7e 5c 74 29"},                  // career: thiscall(car, livery, discipline)
    {0x494FC0, "83 ec 24 8b 44 24 2c 53 8b 5c 24 2c 55 56 57 8b f9 50"},                  // front end's values: thiscall(kind, name) -> value
    {0x4CC4AB, "68 04 10 cc 00 68 38 b5 e5 00 33 db e8 04 8b fc ff"},                     // asks for "difficulty" as a number that can be set
    {0x5F25A0, "56 8b f1 8b 46 04 8b 48 20 6a 00 68 ec eb e5 00 e8 0b 2a ea ff"},         // loader: thiscall(), sees whether the sounds are loaded
}}};
constexpr uintptr_t kNumber = 0xE5B538;                      // the kind asked for there
constexpr unsigned kSetNumber = 0x18;                        // in its table: thiscall(value)
#ifdef GRID1VR_TEST_HOOKS
constexpr uintptr_t kNumberRead = 0xE5BA58;                  // the kind a race asks for as it takes its difficulty (0x580120)
constexpr unsigned kGetNumber = 0x14;                        // in its table: thiscall()
#endif
constexpr uintptr_t kLoader = 0xE5EA6C;                      // the kind of the loader of cars, sounds and tracks
constexpr unsigned kSoundsLoading = 0xA;                     // in it
constexpr unsigned kContext = 4, kValues = 0x20, kProfile = 0x48;       // in a state; in the front end's context
constexpr unsigned kManager = 0xC, kCurrent = 0x50, kCareers = 0x34;    // in the profile; in the careers' manager
constexpr unsigned kEvent = 0x80, kClear = 8, kCarCount = 0x23C;        // in a career: two entries of its table, and the pool's cars

struct Race {
    int discipline, car, livery, route, pool, laps, minutes, cars, difficulty;
} race{};
bool served = false; // GRID goes this way
#ifdef GRID1VR_TEST_HOOKS
constexpr size_t kLongest = 7000;
const char* rest = nullptr; // the races after this one
int number = 1;
#else
constexpr size_t kLongest = 200;
#endif

using EnterFn = void(__fastcall*)(BYTE* state, void* edx);
using NextFn = void(__fastcall*)(BYTE* state, void* edx, const char** link);
EnterFn realEnter{};
NextFn realNext{};

template <class T> T& At(BYTE* object, unsigned offset) { return *reinterpret_cast<T*>(object + offset); }
template <class... A> uintptr_t Call(uintptr_t function, BYTE* object, A... arguments) {
    return reinterpret_cast<uintptr_t(__thiscall*)(BYTE*, A...)>(function)(object, arguments...);
}
template <class... A> uintptr_t CallEntry(BYTE* object, unsigned entry, A... arguments) {
    return Call(At<uintptr_t>(At<BYTE*>(object, 0), entry), object, arguments...);
}
bool Read(const char* text);
uintptr_t Of(Step step) { return ForBuild(kSteps)->all[step].at; }
BYTE* Find(BYTE* state, uintptr_t kind, const char* name) {
    return reinterpret_cast<BYTE*>(Call(Of(kFind), At<BYTE*>(At<BYTE*>(state, kContext), kValues), kind, name));
}

void SetUp(BYTE* state) {
    BYTE* const context = At<BYTE*>(state, kContext);
    BYTE* const manager = At<BYTE*>(At<BYTE*>(At<BYTE*>(context, kProfile), 0), kManager);
    BYTE* const career = At<BYTE*>(manager, kCareers + 4 * At<unsigned>(manager, kCurrent));
    if(!career) {
        Log("race start: GRID has no Race Day career");
        return;
    }
    if(BYTE* const value = race.difficulty ? Find(state, kNumber, "difficulty") : nullptr) CallEntry(value, kSetNumber, race.difficulty - 1);
    BYTE* event = nullptr; // counted
    CallEntry(career, kEvent, &event);
    if(event) Call(Of(kClearEvent), event);
    CallEntry(career, kClear);
    Call(Of(kDiscipline), career, race.discipline);
    Call(Of(kRoute), career, race.minutes ? 1 : 0, race.minutes ? race.minutes : race.laps, race.route);
    Call(Of(kPool), career, race.pool);
    Call(Of(kTeams), career);
    int& cars = At<int>(career, kCarCount);
    const int most = cars;
    if(race.cars) cars = std::clamp(race.cars, 1, most);
    Call(Of(kCars), career, race.car, race.livery, race.discipline);
    Log("race start: Race Day is set up, %d of %d cars", cars, most);
#ifdef GRID1VR_TEST_HOOKS
    if(BYTE* const value = Find(state, kNumberRead, "difficulty")) Log("race start: difficulty %d", int(CallEntry(value, kGetNumber)) + 1);
#endif
    if(event && InterlockedDecrement(reinterpret_cast<volatile LONG*>(event + 4)) == 0) CallEntry(event, 4);
}

void __fastcall HookEnter(BYTE* state, void*) {
    realEnter(state, nullptr);
    if(!served) return;
#ifdef GRID1VR_TEST_HOOKS
    if(rest) {
        static bool first = true;
        const char* const text = rest;
        if(!first) {
            rest = strchr(rest, ';');
            if(rest) ++rest;
            Log("race start: race %d: %.*s", ++number, int(strcspn(text, ";")), text);
            if(!Read(text)) Log("race start: not a race");
        }
        first = false;
    } else if(number > 1) {
        Log("race start: that was the last race; GRID closes");
        PostMessageA(game_window::Get(), WM_CLOSE, 0, 0);
    }
#endif
    SetUp(state);
}

// The sounds of the menus, which the race's build on, are still loading as the profile is there, and it is the
// garage that waits for them. Without that GRID would take them for the race's, load none for the race and
// wait for those for good.
void __fastcall HookNext(BYTE* state, void*, const char** link) {
    realNext(state, nullptr, link);
    if(!served || !*link) return;
    BYTE* const loader = Find(state, kLoader, nullptr);
    if(!loader || !loader[kSoundsLoading]) return;
    Call(Of(kSounds), loader);
    if(loader[kSoundsLoading]) *link = nullptr;
    else Log("race start: the menus' sounds are loaded; on to the race");
}

bool Changed(std::string& file) {
    MenuFlow flow(file);
    if(!flow.Valid()) {
        Log("race start: system\\flow.bin cannot be read");
        return false;
    }
    // Two steps on the way in and one on the way out, from GRID's unused way past its menus.
    constexpr const char *kIn = "skipfe_prepare_pre_fe_load_audio", *kLeave = "skipfe_via_garage_prepare_pre_fe_load_audio", *kOut = "skipfe_to_race_enumerate_dlc";
    const char* out = kOut;
#ifdef GRID1VR_TEST_HOOKS
    if(rest) out = kIn; // the next race
#endif
    return flow.SetLink("initial_legal", "NEXT", "press_start_handle_signin") // no "press start"
        && flow.SetLink("profileloadcomplete", "NEXT", kIn)
        && flow.SetState(kIn, "set_career_free_race") && flow.SetLink(kIn, "NEXT", kLeave)
        && flow.SetState(kLeave, "garage_audio_release") && flow.SetLink(kLeave, "NEXT", "f_enter")
        && flow.SetLink("f_exit_post_race_skipfe", "racedriver", out) && flow.SetState(kOut, "exit_program");
}

int Number(const char* text, const char* name) {
    const size_t length = strlen(name);
    const char* const end = text + strcspn(text, ";");
    for(const char* at = text; (at = strstr(at, name)) != nullptr && at < end; at += length)
        if((at == text || at[-1] == ' ') && at[length] == '=') return atoi(at + length + 1);
    return 0;
}

bool Read(const char* text) {
    race = {Number(text, "discipline"), Number(text, "car"), Number(text, "livery"), Number(text, "route"), Number(text, "pool"),
            Number(text, "laps"), Number(text, "minutes"), Number(text, "cars"), Number(text, "difficulty")};
    return race.discipline > 0 && race.car > 0 && race.livery > 0 && race.route > 0 && race.pool > 0 && (race.laps <= 0) != (race.minutes <= 0) &&
           race.cars >= 0 && race.difficulty >= 0 && race.difficulty <= 6;
}

} // namespace

void Install() noexcept {
    static char text[kLongest]{};
    const DWORD length = GetEnvironmentVariableA("GRID1VR_RACE", text, sizeof text);
    if(!length || length >= sizeof text) return;
    Log("race start: %.*s", int(strcspn(text, ";")), text);
    if(!Read(text)) {
        Log("race start: not a race; GRID starts at its menus");
        return;
    }
#ifdef GRID1VR_TEST_HOOKS
    if(const char* const next = strchr(text, ';')) rest = next + 1;
#endif
    if(!GetHost().supported || !build::MatchesAll("race start", ForBuild(kSteps)->all) || !SwapSlot(ForBuild(kEnter), "race start: Race Day's career", &HookEnter, &realEnter) ||
       !SwapSlot(ForBuild(kNext), "race start: the way on from it", &HookNext, &realNext)) {
        Log("race start: not with this grid.exe; GRID starts at its menus");
        return;
    }
    served = game_files::Serve(L"system\\flow.bin", game_files::Changed(L"system\\flow.bin", &Changed));
    if(!served) Log("race start: GRID starts at its menus");
}

} // namespace grid1vr::race_start
