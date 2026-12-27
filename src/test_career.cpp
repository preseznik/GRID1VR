#include "common.h"
#include "scene.h"
#include "table_hook.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <iterator>

// Test builds only (CMake option GRID1VR_TEST_HOOKS): a career in which everything is open, to see its pages: the bigger garages,
// the team, its sponsors, the used cars, Le Mans. GRID still has a function for that from its makers' own tests, which nothing
// calls any more. Only in a test's own profile, never in the player's.
namespace grid1vr::test_career {
namespace {

// The state of the menus' garage, Update, thiscall(const char** next), in its class's table: on the game's update thread, for as
// long as the garage is there. What it works with is at +4.
constexpr build::Slot kGarage[build::Count] = {{0xCDAB2C, {0x57A1F0, "8b 41 28 a8 20 75 06 83 c8 20 89 41 28 8b 44 24 04 c7 00 00 00 00 00 c2 04 00"}}};
constexpr unsigned kWith = 4;
// The state that has a garage loaded, Enter, thiscall(), with the same at +4: the building with its cars, then its menus' cameras and letters.
constexpr build::Slot kLoads[build::Count] = {{0xCD856C, {0x58EFB0, "83 ec 0c 53 55 56 8b f1 8b 46 28 a8 02 57 75 06 83 c8 02 89 46 28 e8 55 a1 ff ff 8b 46 04"}}};
// thiscall(), of an object with the same at +8, the only thing it reads there.
constexpr build::Site kOpenAll[build::Count] = {{0x4DD090, "55 8b ec 83 e4 f8 83 ec 68 53 55 56 8b f1 8b 46 08 c6 44 24 13 00 8b 88 90 00 00 00 8b 89 dc 23"}};

// The player's career, thiscall(BYTE** career), counted for the one who asks, of the object at its place +kCareers from what +0x48 of that has.
// Its rank says which of the three garages it has, when that is loaded the next time (0x4DA640): 3 and less the largest, 4 to 6 the second.
constexpr build::Site kCareer[build::Count] = {{0x4D4410, "51 8b 49 0c 85 c9 0f 84 ca 00 00 00 53 56 57 6a 00 8d 44 24 10 50 e8"}};
constexpr unsigned kProfiles = 0x48, kCareers = 0x128, kRank = 0x1694;

using UpdateFn = const char**(__fastcall*)(BYTE* state, void* edx, const char** next);
using OpenAllFn = void(__fastcall*)(void** of, void* edx);
using CareerFn = BYTE**(__fastcall*)(void* careers, void* edx, BYTE** career);
using LoadFn = void(__fastcall*)(BYTE* state, void* edx);
UpdateFn realUpdate{};
LoadFn realLoad{};
OpenAllFn openAll{};
CareerFn careerOf{};
std::atomic<bool> asked{false};
int garage = 0; // the one to load in place of the career's (GRID1VR_TEST_GARAGE)

// "View car" is one of the films GRID's camera makes in its garage, in shots one after the other. The others are shown once in a career: a
// new garage, the podium, the first sponsor. The screens that show it, Enter, thiscall(), have the film's name in 32 bytes at +0x78 (first
// the one that prepares it, whose name ends so): with a number set they show another one.
constexpr build::Slot kPrepares[build::Count] = {{0xCDAC34, {0x580D00, "83 ec 34 56 8b f1 8b 46 28 a8 02 75 06 83 c8 02 89 46 28 8b 46 04 8b 48 20"}}};
constexpr build::Slot kShows[build::Count] = {{0xCDC00C, {0x581840, "56 8b f1 e8 b8 f4 ff ff c6 86 a0 00 00 00 00 5e c3"}}};
constexpr unsigned kFilm = 0x78;
constexpr const char* kFilms[] = {"car_unlock", "introduction", "second_arc", "first_sponsor", "pan_01"};
using EnterFn = void(__fastcall*)(BYTE* state, void* edx);
EnterFn realPrepares{}, realShows{};
std::atomic<int> film{0};

void PutFilm(BYTE* state) {
    char* name = reinterpret_cast<char*>(state + kFilm);
    for(const char* is : kFilms) {
        if(strncmp(name, is, strlen(is))) continue;
        char with[32]{};
        sprintf_s(with, "%s%s", kFilms[film], name + strlen(is));
        memcpy(name, with, sizeof with);
        Log("career: GRID's camera films \"%s\"", with);
        return;
    }
}
void __fastcall HookPrepares(BYTE* state, void*) {
    PutFilm(state);
    realPrepares(state, nullptr);
}
void __fastcall HookShows(BYTE* state, void*) {
    PutFilm(state);
    realShows(state, nullptr);
}

bool OpenAll(BYTE* state) {
    __try {
        void* of[4] = {nullptr, nullptr, scene::Read<void*>(state, kWith), nullptr};
        openAll(of, nullptr);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void PutGarage(BYTE* state) {
    __try {
        BYTE* career = nullptr;
        void* careers = scene::Read<void*>(scene::Read<BYTE*>(scene::Read<BYTE*>(state, kWith), kProfiles), kCareers);
        careerOf(careers, nullptr, &career);
        if(!career) return;
        auto& rank = *reinterpret_cast<unsigned*>(career + kRank);
        const unsigned was = rank;
        rank = garage == 3 ? 3 : garage == 2 ? 5 : 9;
        Log("career: garage %d: rank %u, not %u", garage, rank, was);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("career: no rank found");
    }
}

const char** __fastcall HookUpdate(BYTE* state, void*, const char** next) {
    if(asked.exchange(false)) Log("career: %s", OpenAll(state) ? "everything is open" : "could not be opened");
    return realUpdate(state, nullptr, next);
}
void __fastcall HookLoad(BYTE* state, void*) {
    if(garage && careerOf) PutGarage(state);
    realLoad(state, nullptr);
}

} // namespace

void Install() noexcept {
    char folder[4]{};
    if(!GetHost().supported || !GetEnvironmentVariableA("GRID1VR_TEST_DOCUMENTS", folder, sizeof folder)) return;
    SwapSlot(ForBuild(kPrepares), "career: a film is prepared", &HookPrepares, &realPrepares);
    SwapSlot(ForBuild(kShows), "career: a film is shown", &HookShows, &realShows);
    careerOf = GameFunction<CareerFn>(ForBuild(kCareer), "career: the player's");
    openAll = GameFunction<OpenAllFn>(ForBuild(kOpenAll), "career: open all of it");
    if(openAll) SwapSlot(ForBuild(kGarage), "career: the garage's state", &HookUpdate, &realUpdate);
    char number[4]{};
    if(GetEnvironmentVariableA("GRID1VR_TEST_GARAGE", number, sizeof number)) garage = atoi(number);
    if(garage) SwapSlot(ForBuild(kLoads), "career: the garage is loaded", &HookLoad, &realLoad);
}

void Open() noexcept {
    if(realUpdate) asked = true;
}
void Film(int number) noexcept { film = std::clamp(number, 0, int(std::size(kFilms)) - 1); }

} // namespace grid1vr::test_career
