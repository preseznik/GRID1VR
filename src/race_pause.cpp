#include "race_pause.h"
#include "common.h"
#include "race_task.h"
#include "scene.h"
#include "settings_panel.h"
#include <atomic>

// GRID pauses a race by a message: whoever wants it paused asks the "game broadcaster" to tell everyone
// BroadcastMessage_Pause with 1, and with 2 to go on. The pause menu does so as it opens and closes, but
// not in an online race. The settings panel does the same, in a race that runs, and lets it go on when it
// closes. The picture is still drawn while a race is paused, so the cockpit stays around you.
//
// The broadcaster is found on the game's update thread, once a race runs. The message is only put into its
// queue, under a lock of its own, so any thread may send it.
namespace grid1vr::race_pause {
namespace {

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

enum : uint32_t { Pause = 1, Resume = 2 };
struct Message { uintptr_t vtable; uint32_t what; };

using LookupFn = void*(__fastcall*)(void** handle, void* edx, const char* name);
using SendFn = void(__fastcall*)(void* broadcaster, void* edx, const Message* message);
using OnlineFn = int(__fastcall*)(void* session, void* edx);
LookupFn lookup{};
SendFn send{};
OnlineFn online{};
uintptr_t messageVtable = 0;

void* handle[2]{}; // kept for the session: the broadcaster lives as long as the game
std::atomic<void*> broadcaster{};
bool available = false;
bool ours = false; // paused for the panel, and not let go again yet

void OnRace(BYTE*, const double*) {
    static bool looked = false;
    if(looked) return;
    looked = true;
    lookup(handle, nullptr, kBroadcaster);
    broadcaster = handle[0];
    if(!handle[0]) Log("pause: GRID's broadcaster was not found; the race goes on while the settings panel is open");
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

} // namespace

void Panel(bool open) noexcept {
    if(!available) return;
    if(open) {
        const State state = RaceState();
        ours = state == State::Runs && Send(Pause);
        panel::SetPaused(ours);
        if(ours) Log("pause: the race stands still while the settings panel is open");
        else if(state != State::None)
            Log("pause: the settings panel opened; the race %s", state == State::Online ? "is online and goes on" : state == State::Paused ? "is paused already"
                                                                     : state == State::Waits ? "is not running" : "could not be paused");
    } else if(ours) {
        ours = false;
        panel::SetPaused(false);
        Log(Send(Resume) ? "pause: the race goes on, the settings panel has closed" : "pause: the race could not be told to go on; GRID's own pause menu does");
    }
}

bool Held() noexcept { return ours; }

void Install() noexcept {
    if(!GetConfig().vr || !GetHost().supported) return;
    const build::Site parts[] = {*ForBuild(kLookup), *ForBuild(kSend), *ForBuild(kMessageName), *ForBuild(kOnline)};
    if(!build::MatchesAll("pause", parts)) {
        Log("pause: the race goes on while the settings panel is open");
        return;
    }
    lookup = reinterpret_cast<LookupFn>(parts[0].at);
    send = reinterpret_cast<SendFn>(parts[1].at);
    online = reinterpret_cast<OnlineFn>(parts[3].at);
    messageVtable = *ForBuild(kMessage);
    available = race_task::Install();
    if(available) race_task::Add(&OnRace);
}

} // namespace grid1vr::race_pause
