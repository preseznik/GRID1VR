#include "quit_watch.h"
#include "code_check.h"
#include "game_window.h"
#include "race_task.h"
#include "scene.h"
#include "table_hook.h"
#include "vr_screen.h"
#include <atomic>

namespace grid1vr::quit_watch {
namespace {

// Where the update task asks GRID to quit: for the code check's finding, a byte in GRID's data, and for the
// cheating tools', a byte in the race's check object.
// And where WinMain sets a byte while the program itself runs: before its main loop, and off again after it.
struct Checks {
    build::Site all[4];
};
constexpr Checks kChecks[build::Count] = {{{
    {0x644C74, "38 1d ac df e6 00 74 3c"},
    {0x644D08, "8b b6 14 24 00 00 3b f3 74 44 38 9e 84 00 00 00 74 3c"},
    {0x5DAA76, "c6 05 44 1d ec 00 01"},
    {0x5DAA9E, "c6 05 44 1d ec 00 00"},
}}};
constexpr uintptr_t kCodeChanged[build::Count] = {0xE6DFAC}, kRuns[build::Count] = {0xEC1D44};
constexpr unsigned kRaceToolCheck = 0x2414, kToolFound = 0x84;
constexpr uintptr_t kToolCheckClass[build::Count] = {0xCFF8A0};
// WaitForMultipleObjects among the program's imports: how the thread that draws waits for its work.
constexpr uintptr_t kWaitImport[build::Count] = {0xC89090};

const volatile BYTE *codeChanged{}, *runs{};
std::atomic<bool> toolFound{false}, ran{false};

void OnRace(BYTE* race, const double*) {
    const BYTE* check = scene::Read<const BYTE*>(race, kRaceToolCheck);
    if(!check || scene::Read<uintptr_t>(check, 0) != *ForBuild(kToolCheckClass)) return;
    if(check[kToolFound]) toolFound = true;
#ifdef GRID1VR_TEST_HOOKS
    static bool told = false;
    if(!told) Log("quit: GRID's check for cheating tools is where it is looked for; found one: %d", check[kToolFound]);
    told = true;
#endif
}

using WaitFn = DWORD(WINAPI*)(DWORD count, const HANDLE* handles, BOOL all, DWORD timeout);
WaitFn realWait{};
thread_local bool answering = false;

// There is no further picture, while GRID needs up to eight seconds to put everything away.
void EndHeadset() {
    static bool ended = false;
    if(ended || !GetConfig().vr) return;
    ended = true;
    vr::Shutdown();
}

DWORD WINAPI HookWait(DWORD count, const HANDLE* handles, BOOL all, DWORD timeout) {
    if(timeout != INFINITE || !game_window::Mine()) return realWait(count, handles, all, timeout);
    if(Ending()) EndHeadset();
    // While GRID runs its work comes within a frame. It may wait already when GRID begins to end.
    DWORD result;
    while((result = realWait(count, handles, all, 100)) == WAIT_TIMEOUT) {
        if(!Ending()) continue;
        EndHeadset();
        MSG message;
        answering = true;
        PeekMessageA(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        answering = false;
    }
    return result;
}

} // namespace

void Install() noexcept {
    if(!GetHost().supported || !build::MatchesAll("quit", ForBuild(kChecks)->all)) return;
    codeChanged = reinterpret_cast<const volatile BYTE*>(*ForBuild(kCodeChanged));
    runs = reinterpret_cast<const volatile BYTE*>(*ForBuild(kRuns));
    if(race_task::Install()) race_task::Add(&OnRace);
#ifdef GRID1VR_TEST_HOOKS
    wchar_t off[4]{}; // GRID1VR_TEST_ANSWER=0: as in GRID alone
    if(GetEnvironmentVariableW(L"GRID1VR_TEST_ANSWER", off, 4) && off[0] == L'0') return;
#endif
    SwapImport(ForBuild(kWaitImport), "WaitForMultipleObjects", "quit: the drawing thread's waits", &HookWait, &realWait);
}

void Poll() noexcept {
    if(runs && *runs) ran = true;
    static std::atomic<bool> toldCode{false}, toldTool{false};
    if(codeChanged && *codeChanged && !toldCode.exchange(true)) {
        Log("quit: GRID quits, for its check of its own program code has found a change");
        code_check::Compare("as GRID's check found a change");
        LogFlush();
    }
    if(toolFound && !toldTool.exchange(true)) {
        Log("quit: GRID quits, for its check for cheating tools objects to a program or window that is open on this PC (\"Cheat Engine\", for one)");
        LogFlush();
    }
}

bool Ending() noexcept { return runs && ran && !*runs; }
bool Answering() noexcept { return answering; }

} // namespace grid1vr::quit_watch
