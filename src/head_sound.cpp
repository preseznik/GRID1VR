#include "head_sound.h"
#include "head_turn.h"
#include "table_hook.h"
#include <atomic>

namespace grid1vr::head_sound {
namespace {

// GRID's sound engine updates all its voices in one function, once a frame. It works out how loud each is and
// its pitch, from the distance and the speed, and gives OpenAL its place: x right, y up, z back, seen from the
// camera (OpenAL's own listener never moves). A sound without a place (music, menus, wind) takes another way
// through that function, with a call of its own.
// Each sound belongs to one of 21 groups, and two of these GRID hears with a listener it never moves or turns
// ("3D_Speech"): their places are around the player's own head, as with a radio in the helmet. A voice does not
// know its group, but which of the echoes (OpenAL's effect slots) it goes into, and these two go into none.
// The echoes from the walls beside the car are effects with a direction, the same for the first echoes and what
// comes after them.
struct Calls {
    build::Site all[5];
};
constexpr Calls kCalls[build::Count] = {{{
    // the voice is in esi: its place at +0, its OpenAL source at +328
    {0xA2CBB6, "d9 46 08 8b 96 28 03 00 00 83 ec 0c d9 5c 24 08 d9 46 04 d9 5c 24 04 d9 06 d9 1c 24 68 04 10 00 00 52 ff 15 44 93 c8 00 83 c4 14"},
    // the groups 15 and 10 (+10B4 is the first of them) get that listener as the sound starts
    {0x433D59, "8b 86 f0 10 00 00 8b 5c 24 34 8b 08 53 e8 ?? ?? ?? ?? 8b 8e dc 10 00 00 8b 09 53 e8"},
    {0xA26A65, "6a 0b d9 46 08 50 d9 5c 24 24 ff 15 68 ee eb 00 8b 14 ad f4 ed eb 00 8d 4c 24 1c 51 6a 0e 52 ff 15 68 ee eb 00"},
    // the groups 15 and 10 (and 14, 16 and 18, which have no places) go into no echo
    {0x428C67, "8b 0d b0 f9 eb 00 8b 96 f0 10 00 00 8d 44 24 14 50 51 8b 0a 89 6c 24 1c e8 ?? ?? ?? ?? 8b 0d b0 f9 eb 00 8b 96 f4 10 00 00"},
    // the voice's flags: that of its group (+18) in the lowest 8 bits
    {0xA2C7D5, "80 be 4c 03 00 00 00 75 0d a1 4c f4 eb 00 85 86 34 03 00 00 74 09 56 e8"},
}}};
constexpr uintptr_t kPlacedReturns[build::Count] = {0xA2CBDE}; // where alSource3f returns to for a sound with a place
constexpr uintptr_t kSource3f[build::Count] = {0xC89344};      // alSource3f among the program's imports
constexpr uintptr_t kEffectfv[build::Count] = {0xEBEE68};      // in its data: alEffectfv, which it asks OpenAL for as its sound starts
constexpr int kPosition = 0x1004, kEarlyPan = 0x0B, kLatePan = 0x0E;
constexpr unsigned kVoiceFlags = 0x334; // in the lowest 8 bits, a bit for each echo it goes into

using Source3fFn = void(*)(); // (unsigned source, int what, float x, float y, float z)
using EffectfvFn = void(__cdecl*)(unsigned effect, int what, const float* values);
Source3fFn realSource3f{};
EffectfvFn realEffectfv{};

// The pictures are drawn on one thread, the sounds updated on another.
SRWLOCK lock = SRWLOCK_INIT;
Turn turn;
ULONGLONG turnedAt = 0;
std::atomic<unsigned> places{0}, echoes{0};

// Without a picture in the headset for a second it is GRID's own direction again.
bool Now(Turn& now) {
    AcquireSRWLockShared(&lock);
    now = turn;
    const bool recent = turnedAt && GetTickCount64() - turnedAt < 1000;
    ReleaseSRWLockShared(&lock);
    return recent;
}

#ifdef GRID1VR_TEST_HOOKS
// The engine's voices, to tell in the log which sounds have a place. Test builds only.
constexpr uintptr_t kBanks = 0xE50254;
constexpr unsigned kVoiceBank = 0x338, kVoiceSample = 0x33C, kVoiceVolume = 0x330;
std::atomic<int> tell{0}, tellList{0};
std::atomic<bool> allRight{false}; // every sound with a place comes from the right, as far away as it is

void Tell(const BYTE* voice, const float (&from)[3], const float (&to)[3]) {
    const char *bank = "a file", *sample = "?";
    const float volume = *reinterpret_cast<const float*>(voice + kVoiceVolume);
    const int in = *reinterpret_cast<const int*>(voice + kVoiceBank), which = *reinterpret_cast<const int*>(voice + kVoiceSample);
    if(in != 0x2FED) { // not read from a file while it plays
        using BankFn = const char*(__thiscall*)(void*, int);
        using SampleFn = const char*(__thiscall*)(void*, int, int);
        void* banks = *reinterpret_cast<void**>(kBanks);
        void** table = *reinterpret_cast<void***>(banks);
        if(const char* found = reinterpret_cast<BankFn>(table[7])(banks, in)) bank = found + 8;
        if(const char* found = reinterpret_cast<SampleFn>(table[8])(banks, in, which)) sample = found + 8;
    }
    Log("sound %d: %.40s of %.40s, echoes %02x, %.0f dB: right %.1f up %.1f back %.1f m, heard at right %.1f up %.1f back %.1f", tellList.load(), sample, bank,
        *reinterpret_cast<const unsigned*>(voice + kVoiceFlags) & 0xFF, volume, from[0], from[1], from[2], to[0], to[1], to[2]);
}
#endif

void __cdecl HookEffectfv(unsigned effect, int what, const float* values) {
    Turn now;
    if(!values || what != kEarlyPan && what != kLatePan || !Now(now)) return realEffectfv(effect, what, values);
    float pan[3]{values[0], values[1], values[2]};
    now.ApplyAhead(pan);
    if(what == kEarlyPan) ++echoes;
    realEffectfv(effect, what, pan);
}

// What GRID hands to alSource3f, still on the stack.
struct Call {
    uintptr_t returns;
    unsigned source;
    int what;
    float at[3];
};

// Turns the place in the call, before it goes on to OpenAL.
void __cdecl Place(const BYTE* voice, Call* call) {
    // GRID may start its sound anew.
    void*& kept = *reinterpret_cast<void**>(*ForBuild(kEffectfv));
    if(kept && kept != reinterpret_cast<void*>(&HookEffectfv)) {
        realEffectfv = reinterpret_cast<EffectfvFn>(kept);
        kept = reinterpret_cast<void*>(&HookEffectfv);
    }
    if(call->what != kPosition || call->returns != *ForBuild(kPlacedReturns)) return;
    static AroundTheHead around; // GRID updates its sounds on one thread
    const bool stays = around(*reinterpret_cast<const unsigned*>(voice + kVoiceFlags) & 0xFF);
    Turn now;
    const bool turned = Now(now) && !stays;
#ifdef GRID1VR_TEST_HOOKS
    if(allRight && !stays) {
        call->at[0] = std::sqrt(call->at[0] * call->at[0] + call->at[1] * call->at[1] + call->at[2] * call->at[2]);
        call->at[1] = call->at[2] = 0;
    }
    const float from[3]{call->at[0], call->at[1], call->at[2]};
#endif
    if(turned) {
        now.Apply(call->at);
        ++places;
    }
#ifdef GRID1VR_TEST_HOOKS
    if(tell > 0) {
        --tell;
        Tell(voice, from, call->at);
    }
#endif
}

// In the call for a sound with a place, esi is its voice.
__declspec(naked) void HookSource3f() {
    __asm {
        mov eax, esp
        push eax
        push esi
        call Place
        add esp, 8
        jmp dword ptr [realSource3f]
    }
}

} // namespace

#ifdef GRID1VR_TEST_HOOKS
void TellVoices(int list) noexcept {
    tellList = list;
    tell = 64;
}
void AllRight(bool on) noexcept { allRight = on; }
#endif

void Install() noexcept {
    const Config& config = GetConfig();
#ifdef GRID1VR_TEST_HOOKS
    if(!GetHost().supported || !config.vr) return; // the test option turns it on and off
#else
    if(!GetHost().supported || !config.vr || !config.headSound) return;
#endif
    if(!build::MatchesAll("sounds in place", ForBuild(kCalls)->all)) return;
    SwapImport(ForBuild(kSource3f), "alSource3f", "sounds in place: where GRID's sounds come from", &HookSource3f, &realSource3f, L"OpenAL32.dll");
}

void Head(const float (&camera)[16], const float (&left)[16], const float (&right)[16]) noexcept {
    if(!realSource3f) return;
    const Turn now = Between(camera, left, right);
    AcquireSRWLockExclusive(&lock);
    turn = now;
    turnedAt = GetConfig().headSound ? GetTickCount64() : 0;
    ReleaseSRWLockExclusive(&lock);
    static ULONGLONG told = 0;
    if(!GetConfig().diagnostics || GetTickCount64() - told < 10000) return;
    told = GetTickCount64();
    Log("sounds in place: %u places and %u echoes turned since the last line; what is ahead of GRID's camera is heard at right %.2f up %.2f back %.2f",
        places.exchange(0), echoes.exchange(0), -now.row[2][0], -now.row[2][1], -now.row[2][2]);
}

} // namespace grid1vr::head_sound
