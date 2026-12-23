#include "common.h"
#include <MinHook.h>
#include <cstring>

// GRID1VR_SKIP_INTRO=1: the intro film (video\intro.bik, intro_us.bik) does not play at start. GRID
// opens its films through binkw32.dll's BinkOpen; a null answer for the intro is what the game sees
// when the file is missing. No game file is changed. The other films (the career's and the events'
// introductions, the credits) play as before.
// Test builds: GRID1VR_TEST_QUIET=1 plays every film without its sound (test_sandbox.cpp).
namespace grid1vr::startup_movies {
namespace {

using BinkOpenFn = void*(__stdcall*)(const char* name, unsigned flags);
using BinkSoundFn = int(__stdcall*)(void* film, int on);
BinkOpenFn realBinkOpen{};
bool skip = false, quiet = false;
unsigned logged = 0;

void* __stdcall HookBinkOpen(const char* name, unsigned flags) {
    char text[MAX_PATH]{};
    __try {
        if(name) strncpy_s(text, name, _TRUNCATE);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        text[0] = 0; // an open file's handle instead of a name (a Bink flag)
    }
    const char* leaf = strrchr(text, '\\');
    if(const char* slash = strrchr(text, '/'); slash > leaf) leaf = slash;
    leaf = leaf ? leaf + 1 : text;
    const bool intro = skip && _strnicmp(leaf, "intro", 5) == 0;
    if(logged++ < 10) Log("films: %s %s", intro ? "skipped" : "playing", text[0] ? text : "(an open file)");
    if(intro) return nullptr;
    void* film = realBinkOpen(name, flags);
    if(film && quiet)
        if(const auto sound = reinterpret_cast<BinkSoundFn>(GetProcAddress(GetModuleHandleW(L"binkw32.dll"), "_BinkSetSoundOnOff@8"))) sound(film, 0);
    return film;
}

bool Flag(const wchar_t* name) {
    wchar_t value[4]{};
    return GetEnvironmentVariableW(name, value, 4) == 1 && value[0] == L'1';
}

} // namespace

void Install() noexcept {
    skip = Flag(L"GRID1VR_SKIP_INTRO");
#ifdef GRID1VR_TEST_HOOKS
    quiet = Flag(L"GRID1VR_TEST_QUIET");
#endif
    if(!skip && !quiet) return;
    const HMODULE bink = GetModuleHandleW(L"binkw32.dll");
    void* target = bink ? reinterpret_cast<void*>(GetProcAddress(bink, "_BinkOpen@8")) : nullptr;
    MH_STATUS status = target ? MH_CreateHook(target, reinterpret_cast<void*>(&HookBinkOpen), reinterpret_cast<void**>(&realBinkOpen))
                              : MH_ERROR_FUNCTION_NOT_FOUND;
    if(status == MH_OK) status = MH_EnableHook(target);
    Log("films: %s (BinkOpen hook %s)", skip ? "the intro is skipped" : "played without sound", MH_StatusToString(status));
}

} // namespace grid1vr::startup_movies
