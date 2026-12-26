#include "name_tags.h"
#include "matrix.h"
#include "scene.h"
#include "table_hook.h"
#include <mutex>
#include <string>

// GRID shows names over cars up to 60 metres away: in the career the leader's and your rival's, online those of
// the cars around you, in Race Day none. It finds their places on its flat screen with its own camera, and they
// are drawn with the race HUD. In VR that is a panel in the cockpit, smaller than what GRID's camera sees, and
// you look past it from where your head is: a name in its flat place is not over its car. So each one is moved
// to where the panel has the car behind it, seen from the middle between the eyes.
//
// The race HUD's parts talk in messages. The one that gives a name its place is changed on its way: its entry
// in GRID's table points here.
namespace grid1vr::name_tags {
namespace {

// The message's Deliver, thiscall. It carries at kPlace the place on the screen (two floats), at kDistance how
// far off the car is along the track (metres), at kName the driver's name.
constexpr build::Slot kDeliver[build::Count] = {{0xCEC634, {0x6C1B50, "8b c1 8b 48 50 85 c9 74 09 83 c0 10 50 e8 3e 65 fe ff c3"}}};
constexpr unsigned kPlace = 0x10, kDistance = 0x28, kName = 0x2C;
constexpr float kBehind = -2;   // GRID's place for a car behind its camera, beside the screen
constexpr float kNowhere = -4;  // the same here, beside a screen of any shape
constexpr float kTooFar = 1000; // metres: GRID itself leaves such a name out
constexpr ULONGLONG kOld = 250; // milliseconds: after that the race is not drawn per eye any more
#ifdef GRID1VR_TEST_HOOKS
constexpr ULONGLONG kTellEvery = 1000;
#else
constexpr ULONGLONG kTellEvery = 60 * 60 * 1000;
#endif
using DeliverFn = void(__fastcall*)(BYTE* message, void* edx);
DeliverFn realDeliver{};
bool leaveOut = false;

std::mutex lastLock;
ViewPlace last{};
ULONGLONG lastTick = 0;
bool lastElsewhere = false; // you were not where GRID's camera was: it knows nothing of the cars' places in your view

void Move(float* at, float distance, const char* name) {
    ViewPlace view;
    bool elsewhere;
    {
        std::lock_guard guard(lastLock);
        if(!lastTick || GetTickCount64() - lastTick > kOld) return;
        view = last;
        elsewhere = lastElsewhere;
    }
    float moved[2] = {at[0], at[1]};
    if(elsewhere || !OnHud(view, distance, moved)) moved[0] = moved[1] = kNowhere;
    static ULONGLONG told = 0;
    if(!told || GetTickCount64() - told >= kTellEvery) {
        told = GetTickCount64();
        Log("names: \"%.32s\", %.0f m away, at %.2f, %.2f on the race HUD (GRID: %.2f, %.2f)", name, std::fabs(distance), moved[0], moved[1], at[0], at[1]);
    }
    at[0] = moved[0];
    at[1] = moved[1];
}

void __fastcall HookDeliver(BYTE* message, void*) {
    float* const at = scene::Floats(message, kPlace);
    float& distance = *scene::Floats(message, kDistance);
    if(leaveOut) distance = kTooFar;
    else if(at[0] != kBehind || at[1] != kBehind) Move(at, distance, reinterpret_cast<const char*>(message + kName));
    realDeliver(message, nullptr);
}

} // namespace

#ifdef GRID1VR_TEST_HOOKS
// Race Day has no names over cars. A test can have them all the same: a car before yours and one after it are put
// where the race HUD keeps the leader and your rival, and GRID does the rest.
namespace {

constexpr build::Slot kUpdate[build::Count] = {{0xCEB5C8, {0x6BF070, "83 ec 10 56 8b f1 80 be a8 02 00 00 01 0f 85 0b 01 00 00"}}};
constexpr unsigned kDrivers = 0x214, kLeader = 0x284, kRival = 0x288;                 // in the race HUD
constexpr unsigned kCount = 0x2C / 4, kDriver = 0x30 / 4, kOwn = 0x34 / 4, kAt = 0x40 / 4; // the drivers' functions
using UpdateFn = void(__fastcall*)(BYTE* hud, void* edx, void* step);
UpdateFn realUpdate{};
int places = 0; // so many before and after yours; 0 as GRID has it

void __fastcall HookUpdate(BYTE* hud, void*, void* step) {
    BYTE* const drivers = places ? scene::Read<BYTE*>(hud, kDrivers) : nullptr;
    if(drivers) {
        void* const* const own = *reinterpret_cast<void***>(drivers);
        const auto number = [&](unsigned function) { return reinterpret_cast<int(__thiscall*)(void*)>(own[function])(drivers); };
        const auto driver = [&](unsigned function, int i) { return reinterpret_cast<void*(__thiscall*)(void*, int)>(own[function])(drivers, i); };
        const int count = number(kCount);
        void* const you = driver(kDriver, number(kOwn));
        for(int i = 0; i < count; ++i) {
            if(driver(kAt, i) != you) continue;
            if(i >= places) *reinterpret_cast<void**>(hud + kLeader) = driver(kAt, i - places);
            if(i + places < count) *reinterpret_cast<void**>(hud + kRival) = driver(kAt, i + places);
        }
    }
    realUpdate(hud, nullptr, step);
}

} // namespace

void TestNames(int how) noexcept {
    leaveOut = how == 0;
    places = how > 1 ? how - 1 : 0;
}
#endif

void OnStereoFrame(const vr::Eye (&eyes)[2], const float (&game)[16], float fov, const float (&cockpit)[16]) noexcept {
    if(!realDeliver) return;
    ViewPlace view;
    float inverse[16];
    matrix::InvertRigid(cockpit, inverse);
    matrix::Multiply(game, inverse, view.toCockpit);
    view.tangent = std::tan(fov / 2);
    memcpy(view.head, eyes[0].eyePose, sizeof view.head);
    for(int i = 12; i < 15; ++i) view.head[i] = (eyes[0].eyePose[i] + eyes[1].eyePose[i]) / 2;
    view.hud = vr::HudNow();
    std::lock_guard guard(lastLock);
    last = view;
    lastElsewhere = std::hypot(game[12] - cockpit[12], game[13] - cockpit[13], game[14] - cockpit[14]) > 2;
    lastTick = GetTickCount64();
}

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.vr) return;
    leaveOut = (std::string(",") + config.hudHide + ",").find(",names,") != std::string::npos;
    if(!SwapSlot(ForBuild(kDeliver), "names over the cars", &HookDeliver, &realDeliver)) realDeliver = nullptr;
    else if(leaveOut) Log("race HUD: the names over the cars are left out");
#ifdef GRID1VR_TEST_HOOKS
    SwapSlot(ForBuild(kUpdate), "names over the cars: the race HUD's update, for a test", &HookUpdate, &realUpdate);
#endif
}

} // namespace grid1vr::name_tags
