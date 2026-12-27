#include "race_pause.h"
#include "race_task.h"
#include "scene.h"
#include "settings_panel.h"
#include "table_hook.h"
#include <algorithm>
#include <atomic>
#include <mutex>

// GRID pauses a race by a message: whoever wants it paused asks the "game broadcaster" to tell everyone
// BroadcastMessage_Pause with 1, and with 2 to go on. The pause menu does so as it opens and closes, but
// not in an online race. The mod does the same, in a race that runs, for two things: while the settings panel
// is open, and while nobody wears the headset. The picture is still drawn while a race is paused, so the
// cockpit stays around you.
//
// The broadcaster is found on the game's update thread, once a race runs. The message is only put into its
// queue, under a lock of its own, so any thread may send it.
//
// The race does not count who wants it paused: any 2 lets it go on. Behind GRID's own pause menu nobody else may
// say that. So a race waits for the headset only where that menu can be opened: GRID has a state for a race under
// way, from the start to the finish, which looks for the pause button in every frame. The mod looks after the
// headset in the same place. Once GRID leaves that state, for its pause menu or anything else, the race is GRID's
// again; and whoever goes on from that menu without the headset is not held up a second time.
namespace grid1vr::race_pause {
namespace {

using headset_worn::Now;
using scene::Read;

// Broadcaster lookup, thiscall(handle, name): a handle's first value is the object, of which it holds a share.
constexpr build::Site kLookup[build::Count] = {{0x866E90, "8b 44 24 04 56 50 8b f1 e8"}};
constexpr const char* kBroadcaster = "game broadcaster";
// Broadcaster::Send(pause message), thiscall: puts a copy into its queue.
constexpr build::Site kSend[build::Count] = {{0x55EDA0, "53 56 8b f1 57 8d be 98 00 00 00 8b cf e8"}};
// The message: its vtable, and the getter of its name there ("BroadcastMessage_Pause").
constexpr uintptr_t kMessage[build::Count] = {0xCB0BC8};
constexpr build::Site kMessageName[build::Count] = {{0x468CF0, "b8 d8 0b cb 00 c3"}};
// NetworkSession::Online, thiscall.
constexpr build::Site kOnline[build::Count] = {{0x6D9B40, "8b 81 48 10 00 00 85 c0 74 19 8b 80 58 10 00 00 85 c0 74 0f 83 b8 c0 01 00 00 00"}};
// The race: what runs of it (2: all of it), whether it is paused, the network session.
constexpr unsigned kRunning = 0x30, kPaused = 0x2030, kSession = 0x2284;
constexpr int kAll = 2;
// The state of a race under way, StateRaceTransitions::Update(next), thiscall, in its class's table: once a frame
// on the update thread. `next` gets the name of the way by which GRID leaves it ("pause", "post_race"), or null.
constexpr build::Slot kUnderWay[build::Count] = {{0xCD9F40, {0x59D870, "83 ec 08 55 56 8b f1 8b 46 28 a8 20 75 06 83 c8 20 89 46 28 8b 6c 24 14 c7 45 00 00 00 00 00 e8"}}};
constexpr const char* kToMenu = "pause";

enum : uint32_t { Pause = 1, Resume = 2 };
struct Message { uintptr_t vtable; uint32_t what; };

using LookupFn = void*(__fastcall*)(void** handle, void* edx, const char* name);
using SendFn = void(__fastcall*)(void* broadcaster, void* edx, const Message* message);
using OnlineFn = int(__fastcall*)(void* session, void* edx);
using UnderWayFn = const char**(__fastcall*)(BYTE* state, void* edx, const char** next);
LookupFn lookup{};
SendFn send{};
OnlineFn online{};
UnderWayFn realUnderWay{};
uintptr_t messageVtable = 0;

void* handle[2]{}; // kept for the session: the broadcaster lives as long as the game
std::atomic<void*> broadcaster{};
bool available = false;

// The race stands still for the panel, for the headset; the lock is for changes of these and what is sent for them.
std::mutex lock;
std::atomic<bool> forPanel{false}, forHeadset{false};
// The headset, as the render thread sees it, and the how many-th time it is off.
std::atomic<Now> headset{Now::On};
std::atomic<unsigned> absence{0};
std::atomic<bool> vrOver{false};
unsigned left = 0; // seconds until the race goes on (render thread)
std::atomic<ULONGLONG> underWay{0}; // when a race was last seen under way
std::atomic<ULONGLONG> menuOpens{0}; // when GRID's pause menu took over a race that waited

void OnRace(BYTE*, const double*) {
    static bool looked = false;
    if(looked) return;
    looked = true;
    lookup(handle, nullptr, kBroadcaster);
    broadcaster = handle[0];
    if(!handle[0]) Log("pause: GRID's broadcaster was not found; the race goes on while the settings panel is open or the headset off");
}

bool Send(uint32_t what) {
    void* to = broadcaster;
    if(!to) return false;
    const Message message{messageVtable, what};
    __try {
        send(to, nullptr, &message);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        broadcaster = nullptr;
        return false;
    }
}

enum class State { None, Runs, Waits, Paused, Online };

State RaceState() {
    const BYTE* r = race_task::Race();
    if(!r) return State::None;
    __try {
        if(Read<BYTE>(r, kPaused)) return State::Paused;
        if(void* session = Read<void*>(r, kSession); session && online(session, nullptr)) return State::Online;
        return Read<int>(r, kRunning) == kAll ? State::Runs : State::Waits;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return State::None;
    }
}

// For the headset. GRID may have left the race without a word: then there is nothing that waits.
bool Waits() { return forHeadset && GetTickCount64() - underWay < 1000; }

// ---- the headset, on the game's update thread
bool fromMenu = false; // GRID has gone into its pause menu, and is not back yet

// In every frame of a race under way.
void LookAtHeadset() {
    static unsigned spent = 0; // the absence for which a race has waited already, or in which the player goes on without the headset
    static int runs = 0;       // frames in which the race runs although it should wait
    const Now now = headset;
    const unsigned which = absence;
    if(fromMenu && now != Now::On) spent = which;
    fromMenu = false;
    std::lock_guard guard(lock);
    if(forHeadset) {
        runs = RaceState() == State::Runs ? runs + 1 : 0;
        if(now == Now::On) {
            if(!forPanel) Send(Resume);
            Log("pause: the headset is on again; the race %s", forPanel ? "waits for the settings panel" : "goes on");
        } else if(runs > 60) Log("pause: the race runs again without the headset"); // another one, or GRID had its reasons
        else return;
        forHeadset = false;
        return;
    }
    if(now != Now::Off || spent == which) return;
    if(!forPanel && (RaceState() != State::Runs || !Send(Pause))) return;
    forHeadset = true;
    spent = which;
    runs = 0;
    Log("pause: %s; the race waits", vrOver ? "VR has ended in the middle of a race" : "the headset is off");
}

// GRID goes on from a race under way: into its pause menu, a replay, the finish.
void Leaves(const char* next) {
    fromMenu = strcmp(next, kToMenu) == 0;
    std::lock_guard guard(lock);
    if(!forHeadset) return;
    if(fromMenu) menuOpens = GetTickCount64();
    else if(!forPanel) Send(Resume); // as it would be without the mod: GRID's own pause comes after it
    forHeadset = false;
    Log("pause: GRID goes on (\"%s\"); the race does not wait for the headset any more", next);
}

const char** __fastcall HookUnderWay(BYTE* state, void*, const char** next) {
    underWay = GetTickCount64();
    LookAtHeadset();
    const char** const result = realUnderWay(state, nullptr, next);
    if(*next) Leaves(*next);
    return result;
}

// ---- the sound, on the render thread
// GRID's sounds do not hear of a pause: the engine would go on at the one note it had. Before its own pause menu GRID
// silences them in another way. Here the listener of its sounds, which GRID leaves alone, hears nothing for as long.
constexpr int kGain = 0x100A; // AL_GAIN
constexpr float kFade = 150;  // milliseconds
constexpr ULONGLONG kMenuTakes = 400; // until GRID has silenced them for its menu
std::atomic<bool> soundStays{false}; // tests

void Quiet(bool quiet) {
    static float level = 1;
    static ULONGLONG last = 0;
    const ULONGLONG now = GetTickCount64();
    const float step = (std::min)(float(now - last) / kFade, 1.0f), wanted = quiet ? 0.0f : 1.0f;
    last = now;
    if(level == wanted) return;
    using ListenerFn = void(__cdecl*)(int what, float value);
    static const HMODULE sound = GetModuleHandleW(L"OpenAL32.dll");
    static const auto listener = sound ? reinterpret_cast<ListenerFn>(GetProcAddress(sound, "alListenerf")) : nullptr;
    level = wanted > level ? (std::min)(level + step, wanted) : (std::max)(level - step, wanted);
    if(listener) listener(kGain, level);
}

} // namespace

void Panel(bool open) noexcept {
    if(!available) return;
    std::lock_guard guard(lock);
    if(open) {
        const State state = RaceState();
        forPanel = Waits() || (state == State::Runs && Send(Pause));
        panel::SetPaused(forPanel);
        if(forPanel) Log("pause: the race stands still while the settings panel is open");
        else if(state != State::None)
            Log("pause: the settings panel opened; the race %s", state == State::Online ? "is online and goes on" : state == State::Paused ? "is paused already"
                                                                     : state == State::Waits ? "is not running" : "could not be paused");
    } else if(forPanel) {
        forPanel = false;
        panel::SetPaused(false);
        if(forHeadset) Log("pause: the settings panel has closed; the race waits for the headset");
        else Log(Send(Resume) ? "pause: the race goes on, the settings panel has closed" : "pause: the race could not be told to go on; GRID's own pause menu does");
    }
}

bool Held() noexcept { return forPanel || forHeadset; }

void Headset(Now now, unsigned seconds, bool over) noexcept {
    if(!available) return;
    left = seconds;
    vrOver = over;
    if(now == Now::Off && headset == Now::On) ++absence;
    headset = now;
    const ULONGLONG menu = menuOpens;
    Quiet(!soundStays && (forPanel || Waits() || menu && GetTickCount64() - menu < kMenuTakes));
}

panel::Sign Sign() noexcept {
    if(!Waits() || panel::IsOpen()) return {};
    if(vrOver) return {panel::Sign::Says::VrOver};
    const Now now = headset;
    if(now == Now::Back) return {panel::Sign::Says::GoesOn, left};
    return {now == Now::Off ? panel::Sign::Says::HeadsetOff : panel::Sign::Says::Nothing};
}

#ifdef GRID1VR_TEST_HOOKS
void TestSound(bool stays) noexcept { soundStays = stays; }
#endif

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.vr || !GetHost().supported) return;
    const build::Site parts[] = {*ForBuild(kLookup), *ForBuild(kSend), *ForBuild(kMessageName), *ForBuild(kOnline)};
    if(!build::MatchesAll("pause", parts)) {
        Log("pause: the race goes on while the settings panel is open or the headset off");
        return;
    }
    lookup = reinterpret_cast<LookupFn>(parts[0].at);
    send = reinterpret_cast<SendFn>(parts[1].at);
    online = reinterpret_cast<OnlineFn>(parts[3].at);
    messageVtable = *ForBuild(kMessage);
    available = race_task::Install();
    if(!available) return;
    race_task::Add(&OnRace);
    if(!config.headsetPause) Log("pause: the race goes on while the headset is off, as set");
    else SwapSlot(ForBuild(kUnderWay), "pause: a race under way", &HookUnderWay, &realUnderWay);
}

} // namespace grid1vr::race_pause
