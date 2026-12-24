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
BinkOpenFn realBinkOpen{};
bool skip = false;
unsigned logged = 0;

#ifdef GRID1VR_TEST_HOOKS
// The sound plays on, without volume: a film keeps time by it.
using BinkVolumeFn = void(__stdcall*)(void* film, unsigned track, int volume);
BinkVolumeFn realBinkVolume{};
void __stdcall HookBinkVolume(void* film, unsigned track, int) { realBinkVolume(film, track, 0); }
void Silence(void* film) {
    if(film && realBinkVolume)
        for(unsigned track = 0; track < 16; ++track) realBinkVolume(film, track, 0);
}
#else
void Silence(void*) {}
#endif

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
    Silence(film);
    return film;
}

bool Flag(const wchar_t* name) {
    wchar_t value[4]{};
    return GetEnvironmentVariableW(name, value, 4) == 1 && value[0] == L'1';
}

} // namespace

void Install() noexcept {
    skip = Flag(L"GRID1VR_SKIP_INTRO");
    bool quiet = false;
    const HMODULE bink = GetModuleHandleW(L"binkw32.dll");
#ifdef GRID1VR_TEST_HOOKS
    quiet = Flag(L"GRID1VR_TEST_QUIET");
    void* volume = quiet && bink ? reinterpret_cast<void*>(GetProcAddress(bink, "_BinkSetVolume@12")) : nullptr;
    if(volume && (MH_CreateHook(volume, reinterpret_cast<void*>(&HookBinkVolume), reinterpret_cast<void**>(&realBinkVolume)) != MH_OK || MH_EnableHook(volume) != MH_OK))
        realBinkVolume = nullptr;
#endif
    if(!skip && !quiet) return;
    void* target = bink ? reinterpret_cast<void*>(GetProcAddress(bink, "_BinkOpen@8")) : nullptr;
    MH_STATUS status = target ? MH_CreateHook(target, reinterpret_cast<void*>(&HookBinkOpen), reinterpret_cast<void**>(&realBinkOpen))
                              : MH_ERROR_FUNCTION_NOT_FOUND;
    if(status == MH_OK) status = MH_EnableHook(target);
    Log("films: %s (BinkOpen hook %s)", skip ? "the intro is skipped" : "played without sound", MH_StatusToString(status));
}

} // namespace grid1vr::startup_movies
