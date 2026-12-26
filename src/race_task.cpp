#include "race_task.h"
#include "scene.h"
#include "table_hook.h"
#include <atomic>

namespace grid1vr::race_task {
namespace {

using scene::Read;

// The race's telemetry task, thiscall(const double* step), in the task's table; the race is at +0x14.
constexpr build::Slot kTask[build::Count] = {{0xCE7854, {0x63DB00, "55 8b ec 83 e4 f0 81 ec a4 00 00 00 53 56 8b f1 8b 4e 14 85 c9 57 74 30"}}};
constexpr unsigned kTaskRace = 0x14;
// The task that makes a race's frame, thiscall(const double* step), in the task's table; the race is at +8. It
// settles which view of the cars and the track is shown and prepares the main view.
constexpr build::Slot kFrame[build::Count] = {{0xCE54FC, {0x608940, "55 8b ec 83 e4 f0 83 ec 54 53 56 8b f1 8b 46 08 57 50 b9 c8 e5 e5 00 e8"}}};
constexpr unsigned kFrameRace = 8;
// Players::Human, thiscall(int which); and where the game reads a player's car and its id.
constexpr build::Site kPlayer[][2] = {{{0x9EE3D0, "e9 ab ff ff ff"}, {0x82A29B, "8b 50 24 8d 88 a1 00 00 00"}}};
static_assert(sizeof kPlayer / sizeof kPlayer[0] == build::Count);
constexpr unsigned kPlayers = 0x218C, kPlayerCar = 0x24, kPlayerCarId = 0xA1;

using TaskFn = void(__fastcall*)(BYTE* task, void* edx, const double* step);
using PlayerFn = BYTE*(__fastcall*)(void* players, void* edx, int which);
TaskFn realTask{}, realFrame{};
PlayerFn humanPlayer{};
Observer observers[8]{};
unsigned count = 0;
std::atomic<BYTE*> race{};
std::atomic<ULONGLONG> tick{};
BYTE* inFrame{}; // of the update thread
SRWLOCK idLock = SRWLOCK_INIT;
char carId[16]{};

BYTE* Player(const BYTE* of) {
    __try {
        void* players = Read<void*>(of, kPlayers);
        return players && humanPlayer ? humanPlayer(players, nullptr, 0) : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

// A folder's name: letters, digits and the like, and an end.
bool ReadId(const BYTE* player, char (&id)[16]) {
    __try {
        memcpy(id, player + kPlayerCarId, sizeof id);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    char* const end = static_cast<char*>(memchr(id, 0, sizeof id));
    if(!end || end == id) return false;
    for(const char* c = id; *c; ++c)
        if(*c <= ' ' || *c > '~') return false;
    memset(end, 0, id + sizeof id - end); // what was there before
    return true;
}

void __fastcall HookTask(BYTE* task, void*, const double* step) {
    realTask(task, nullptr, step);
    BYTE* running = Read<BYTE*>(task, kTaskRace);
    if(!running) return;
    race = running;
    tick = GetTickCount64();
    char id[16];
    if(const BYTE* player = Player(running); player && ReadId(player, id) && strcmp(id, carId) != 0) {
        AcquireSRWLockExclusive(&idLock);
        strcpy_s(carId, id);
        ReleaseSRWLockExclusive(&idLock);
        Log("race: you drive the car \"%s\"", id);
    }
    for(unsigned i = 0; i < count; ++i) observers[i](running, step);
}

void __fastcall HookFrame(BYTE* task, void*, const double* step) {
    inFrame = Read<BYTE*>(task, kFrameRace);
    realFrame(task, nullptr, step);
    inFrame = nullptr;
}

} // namespace

bool Install() noexcept {
    static const bool ok = [] {
        if(!GetHost().supported) return false;
        const auto& player = kPlayer[GetHost().build];
        if(build::MatchesAll("race: the player's car", player)) humanPlayer = reinterpret_cast<PlayerFn>(player[0].at);
        return SwapSlot(ForBuild(kTask), "race: its telemetry task", &HookTask, &realTask);
    }();
    return ok;
}

bool InstallFrames() noexcept {
    static const bool ok = GetHost().supported && SwapSlot(ForBuild(kFrame), "race: the task that makes its frames", &HookFrame, &realFrame);
    return ok;
}

BYTE* InFrame() noexcept { return inFrame; }

void Add(Observer observer) noexcept {
    if(count < sizeof observers / sizeof observers[0]) observers[count++] = observer;
}

BYTE* Race() noexcept {
    return GetTickCount64() - tick > 1000 ? nullptr : race.load();
}

BYTE* Vehicle(const BYTE* of) noexcept {
    const BYTE* player = of ? Player(of) : nullptr;
    return player ? Read<BYTE*>(player, kPlayerCar) : nullptr;
}

void CarId(char (&id)[16]) noexcept {
    AcquireSRWLockShared(&idLock);
    strcpy_s(id, carId);
    ReleaseSRWLockShared(&idLock);
}

} // namespace grid1vr::race_task
