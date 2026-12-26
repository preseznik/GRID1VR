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
// The task that takes the listener along with the race's camera, thiscall(const double* step), in its table. It has the race's
// director of cameras at +8, and asks that for the camera's pose with the function here. The director has it at +30 when it
// says so at +12, with the place at +40 of that, and which camera it is at +24.
constexpr build::Slot kListens[build::Count] = {{0xCB0CF8, {0x421AA0, "55 8b ec 83 e4 f0 83 ec 4c 56 8b f1 8b 4e 08 e8 1c 5f 40 00 f3 0f 7e 40 40"}}};
// It hands the pose to all of GRID's sounds, at +4 of it. These have two listeners. In a replay the car that GRID films is heard
// from a quarter of its distance, in its own direction: louder, as on television. All else, the other cars too, is heard from as
// much further away as that quarter, behind the camera.
struct Poses {
    build::Site all[5];
};
constexpr Poses kPoses[build::Count] = {{{
    {0x8279D0, "55 8b ec 83 e4 f0 83 ec 2c 56 8b f1 80 7e 12 00 74 08 8d 46 30 5e 8b e5 5d c3"},
    {0x421B28, "8b 4e 08 8b 49 24 85 c9 74 28"},
    // when it does so, with the car's place at +34C90
    {0x43F58D, "80 be 5e 4d 03 00 00 8b f8 0f 84 ?? ?? ?? ?? 80 be 60 4d 03 00 00 0f 85 ?? ?? ?? ?? 8b 86 f8 16 00 00 83 f8 05 0f 84 ?? ?? ?? ?? 83 f8 06 "
               "0f 84 ?? ?? ?? ?? 8b 86 24 17 00 00 83 f8 03 74 09 83 f8 04 0f 85 ?? ?? ?? ?? 8b 86 88 4d 03 00 85 c0 0f 84 ?? ?? ?? ?? 8b 40 24 85 c0"},
    {0x43F600, "f3 0f 10 05 ac 01 cb 00 0f 28 8e 30 4c 03 00 f3 0f 11 44 24 10 0f 28 86 90 4c 03 00 0f 5c c8 0f 28 44 24 10 0f c6 c0 00 0f 59 c8"},
    // how far the listener has moved since the last frame, for the pitch: at +34C40, unless it is more than 8 m
    {0x4123F5, "0f 2f 0c 24 76 07 0f 29 81 40 4c 03 00 0f 28 02 0f 29 81 a0 4b 03 00"},
}}};
constexpr unsigned kDirector = 8, kPoseKnown = 0x12, kShownCamera = 0x24, kPose = 0x30, kPoseAt = 0x40, kPoseSize = 0x50;
constexpr unsigned kSounds = 4, kRuns = 0x34D5E, kStill = 0x34D60, kState = 0x16F8, kView = 0x1724, kFilmed = 0x34D88, kFilmedAt = 0x34C90, kMoved = 0x34C40;
constexpr float kNearer = 0.25f, kCut = 8;
constexpr unsigned kVoiceFlags = 0x334; // in the lowest 8 bits, a bit for each echo it goes into

using Source3fFn = void(*)(); // (unsigned source, int what, float x, float y, float z)
using EffectfvFn = void(__cdecl*)(unsigned effect, int what, const float* values);
using ListensFn = void(__fastcall*)(BYTE* task, void* edx, const double* step);
using PoseFn = const BYTE*(__fastcall*)(BYTE* director, void* edx);
ListensFn realListens{};
PoseFn cameraPose{};
Source3fFn realSource3f{};
EffectfvFn realEffectfv{};

// The pictures are drawn on one thread, the sounds updated on another.
SRWLOCK lock = SRWLOCK_INIT;
Turn turn;
ULONGLONG turnedAt = 0;
struct Yours { // where you are, while GRID's camera is somewhere else
    float at[3];
    bool stays; // you stand there, or go along as GRID's camera does
} yours{};
ULONGLONG yoursAt = 0;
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

// You stand somewhere else than GRID's camera: for a moment, or its frames would have gone on.
bool Elsewhere(Yours& now) {
    AcquireSRWLockShared(&lock);
    now = yours;
    const bool recent = yoursAt && GetTickCount64() - yoursAt < 250;
    ReleaseSRWLockShared(&lock);
    return recent;
}

int NumberAt(const BYTE* sounds, unsigned offset) { return *reinterpret_cast<const int*>(sounds + offset); }

// GRID hears a replay with its two listeners.
bool WithTwo(const BYTE* sounds) {
    const int state = NumberAt(sounds, kState), view = NumberAt(sounds, kView);
    const BYTE* filmed = *reinterpret_cast<BYTE* const*>(sounds + kFilmed);
    return sounds[kRuns] && !sounds[kStill] && state != 5 && state != 6 && (view == 3 || view == 4) && filmed && NumberAt(filmed, 0x24);
}

#ifdef GRID1VR_TEST_HOOKS
std::atomic<bool> tellWhere{false};

// Where both listeners were in the last frame, into the log. Test builds only.
void TellWhere(const BYTE* sounds, const float (&at)[3], bool two) {
    using ListenerFn = const float*(__thiscall*)(void*, int);
    void* engine = *reinterpret_cast<void**>(0xE50260);
    const auto listener = reinterpret_cast<ListenerFn>((*reinterpret_cast<void***>(engine))[1]);
    const float *car = reinterpret_cast<const float*>(sounds + kFilmedAt), *own = listener(engine, 1) + 21, *all = listener(engine, 2) + 21; // the last row of the matrix at +24
    const float* moved = reinterpret_cast<const float*>(sounds + kMoved);
    Log("sound %d: state %d view %d%s: you are %.1f m from the car (%.1f %.1f %.1f), which is heard from %.1f m (%.1f %.1f %.1f); all else from %.2f m off your place; "
        "you moved %.2f m since the frame before",
        tellList.load(), NumberAt(sounds, kState), NumberAt(sounds, kView), two ? ", two listeners" : "", std::hypot(at[0] - car[0], at[1] - car[1], at[2] - car[2]),
        at[0] - car[0], at[1] - car[1], at[2] - car[2], std::hypot(own[0], own[1], own[2]), own[0], own[1], own[2],
        std::hypot(all[0] - at[0], all[1] - at[1], all[2] - at[2]), std::hypot(moved[0], moved[1], moved[2]));
}
#endif

// The task gets a director of its own then, which has the same camera at your place. With two listeners it is a little nearer to the car,
// where all else is heard from your place. The car is at a fifth of its distance then.
void __fastcall HookListens(BYTE* task, void*, const double* step) {
    Yours you;
    BYTE *director = *reinterpret_cast<BYTE**>(task + kDirector), *sounds = *reinterpret_cast<BYTE**>(task + kSounds);
    const BYTE* pose = director && Elsewhere(you) ? cameraPose(director, nullptr) : nullptr;
    if(!pose) return realListens(task, nullptr, step);
    const bool two = WithTwo(sounds);
#ifdef GRID1VR_TEST_HOOKS
    if(tellWhere.exchange(false)) TellWhere(sounds, you.at, two);
#endif
    alignas(16) BYTE other[kPose + kPoseSize]{};
    BYTE own[kDirector + sizeof(void*)];
    memcpy(own, task, sizeof own);
    *reinterpret_cast<BYTE**>(own + kDirector) = other;
    other[kPoseKnown] = 1;
    memcpy(other + kShownCamera, director + kShownCamera, sizeof(void*));
    memcpy(other + kPose, pose, kPoseSize);
    const float *films = reinterpret_cast<const float*>(pose + kPoseAt), *car = reinterpret_cast<const float*>(sounds + kFilmedAt);
    float* listens = reinterpret_cast<float*>(other + kPose + kPoseAt);
    for(int i = 0; i < 3; ++i) listens[i] = two ? (you.at[i] + kNearer * car[i]) / (1 + kNearer) : you.at[i];
    realListens(own, nullptr, step);
    // The pitch is that of somebody who stands there, or goes along at the pace of GRID's camera: that has a new place in every frame here, yours
    // may come a little sooner or later.
    static float was[3], moved[3];
    const bool cut = std::hypot(films[0] - was[0], films[1] - was[1], films[2] - was[2]) >= kCut;
    for(int i = 0; i < 3; ++i) {
        if(you.stays) moved[i] = 0;
        else if(!cut) moved[i] = films[i] - was[i];
        was[i] = films[i];
        reinterpret_cast<float*>(sounds + kMoved)[i] = moved[i];
    }
}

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
    tellWhere = true;
}
void AllRight(bool on) noexcept { allRight = on; }
#endif

void Install() noexcept {
    const Config& config = GetConfig();
    if(!GetHost().supported || !config.vr) return;
    if(build::MatchesAll("sounds in place: the listener", ForBuild(kPoses)->all)) { // loudspeakers in the room need that too
        cameraPose = reinterpret_cast<PoseFn>(ForBuild(kPoses)->all[0].at);
        SwapSlot(ForBuild(kListens), "sounds in place: the listener goes along with the camera", &HookListens, &realListens);
    }
#ifndef GRID1VR_TEST_HOOKS
    if(!config.headSound) return; // in a test the option turns it on and off
#endif
    if(!build::MatchesAll("sounds in place", ForBuild(kCalls)->all)) return;
    SwapImport(ForBuild(kSource3f), "alSource3f", "sounds in place: where GRID's sounds come from", &HookSource3f, &realSource3f, L"OpenAL32.dll");
}

void Stand(const float* at, bool stays) noexcept {
    if(!realListens) return;
    AcquireSRWLockExclusive(&lock);
    if(at) memcpy(yours.at, at, sizeof yours.at);
    yours.stays = stays;
    yoursAt = at ? GetTickCount64() : 0;
    ReleaseSRWLockExclusive(&lock);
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
