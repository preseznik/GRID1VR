#include "wheel_rotation.h"
#include "scene.h"
#include "stereo.h"
#include "table_hook.h"
#include "wheel_angle.h"
#include "wheel_input.h"
#include <mutex>

// GRID1VR_WHEEL_ROTATION is the rotation of the player's wheel in degrees, from one end of its way to the
// other. Where it stands comes from the wheel itself (wheel_input.cpp), for GRID's steering does not say it.
//
// GRID poses a car's interior with clips. The steering, -1 to 1, is a moment of the clip "Steering", which
// turns the wheel by a fixed angle to each side, and the arms of the driver are posed by the same number.
// With a controller or the keyboard it stays at that.
// Once per car the wheel is looked at along that whole clip (wheel_angle.h). From then on the car is
// posed with the steering at which GRID's own wheel stands as the player's does, the hands on it. At
// the clip's end it stops, for the hands go no further. Without the driver there are no hands, and the
// wheel itself is turned on as far as the player's.
//
// Each car's interior and the people in it are posed by a job of the engine, on one of its worker threads.
// The mod takes part before and after the job of the player's own car.
//
// Only the picture changes: how the car steers, force feedback and replays do not read any of this.
namespace grid1vr::wheel_rotation {
namespace {

using scene::Floats;
using scene::Read;
constexpr float kDegree = 3.14159265f / 180;

// The job, thiscall(), in its class's table; and the interior in it (null for a car without).
constexpr build::Slot kJob[build::Count] = {{0xD02CD8, {0x85E440, "53 56 8b f1 8b 46 20 8b 50 18 8d 5e 20 57 8b cb ff d2 8b 4e 1c 85 c9 74 0c d9 46 08 51 d9 1c 24 e8 5b bb ff ff 8b 7e 10"}}};
constexpr unsigned kJobInterior = 0x1C;
// Driver::SetSteering(steering), thiscall: the clip's moment and the arms' pose for it.
constexpr build::Site kSetSteering[build::Count] = {{0x851730, "83 ec 18 56 8b f1 83 7e 2c 02 0f 8d cb 03 00 00 80 be fc 0d 00 00 00 0f 85 be 03 00 00 8b 8e f8 01 00 00 85 c9 0f 84 b0"}};
// Interior::Pose(seconds), thiscall: writes the matrices of a car's wheel, levers and pedals.
constexpr build::Site kPose[build::Count] = {{0x859FC0, "55 8b ec 83 e4 f0 f3 0f 10 45 08 f3 0f 10 0d"}};
// ClipTime::Set(seconds), thiscall: the moment a clip shows.
constexpr build::Site kSetTime[build::Count] = {{0xACA930, "8b 51 40 f3 0f 10 54 24 04 83 ec 08 85 d2 f3 0f 11 51 2c"}};
// Interior::UpdateBelow(node), thiscall: the world matrices of everything below a node.
constexpr build::Site kUpdateBelow[build::Count] = {{0x84D090, "55 8b ec 83 e4 f0 83 ec 0c 56 8b 75 08 8b 46 30"}};
// Characters::ApplyView(view), thiscall: what the camera's view shows of the player's driver. GRID calls it
// in every frame. The view says it in three bytes: two are kept in the driver's node, the last one leaves the
// driver out.
constexpr build::Site kApplyView[build::Count] = {{0x84E440, "51 56 8b f1 8b 46 44 85 c0 74 60 8b 4e 48 2b c8 c1 f9 02 74"}};
constexpr unsigned kViewParts = 0xFC, kViewHead = 0xFD, kViewNoDriver = 0xFE;
constexpr unsigned kNodeHead = 0x170, kNodeNoParts = 0x171;

// InCarCharactersPlugin has the people in the cars, among them the player's driver.
constexpr scene::Plugin kCharacters[build::Count] = {{0xE6F568, 0xD0C06C, 0x78}};
constexpr unsigned kPlayersDriver = 0x68;
// A driver: its node, the interior it sits in, the steering it was last posed with.
constexpr unsigned kDriverNode = 0x14, kDriverInterior = 0x20, kDriverSteering = 0x31C;
// An interior: which of its models shows (0 the cockpit's own, then the car's), how detailed (0 and 1 have a
// moving wheel), whether there is a wheel, each model's wheel node, the clip's time.
constexpr unsigned kModel = 0x28, kDetail = 0x2C, kHasWheel = 0x31, kWheelNodes = 0x38, kWheelClip = 0x1D0;
constexpr int kModels = 4;
// A clip's time: the moment set, the clip's length, and what is worked out from them.
constexpr unsigned kTime = 0x2C, kLength = 0x30, kTimeEnd = 0x40;
constexpr unsigned kParent = 0x24; // in a scene node

using JobFn = void(__fastcall*)(BYTE* job, void* edx);
using SetSteeringFn = void(__fastcall*)(BYTE* driver, void* edx, float steering);
using PoseFn = void(__fastcall*)(BYTE* interior, void* edx, float seconds);
using SetTimeFn = void(__fastcall*)(BYTE* time, void* edx, float seconds);
using UpdateBelowFn = void(__fastcall*)(BYTE* interior, void* edx, BYTE* node);
using ApplyViewFn = void(__fastcall*)(void* characters, void* edx, const BYTE* view);
JobFn realJob{};
SetSteeringFn setSteering{};
PoseFn pose{};
SetTimeFn setTime{};
UpdateBelowFn updateBelow{};
ApplyViewFn applyView{};
float half = 0; // the player's wheel, radians from the middle to an end

// The wheel in front of the player.
std::mutex lock;
struct Wheel {
    BYTE *interior{}, *node{}, *clip{};
    float length = 0;       // the clip's
    bool measured = false;  // looked at; `known` says with what result
    bool known = false;
    wheel::Turn turn;
    ULONGLONG tick = 0;
} player;

BYTE* PlayersDriver() {
    const BYTE* characters = scene::Held(ForBuild(kCharacters));
    return characters ? Read<BYTE*>(characters, kPlayersDriver) : nullptr;
}

// Whether this interior shows a wheel that moves; `player` is about it then.
bool Follow(const BYTE* interior) {
    const int model = Read<int>(interior, kModel);
    if(!Read<BYTE>(interior, kHasWheel) || Read<int>(interior, kDetail) >= 2 || model < 0 || model >= kModels) return false;
    BYTE *node = Read<BYTE*>(interior, kWheelNodes + model * 4), *clip = Read<BYTE*>(interior, kWheelClip);
    const float length = clip ? *Floats(clip, kLength) : 0;
    if(!node || !(length > 0)) return false;
    const ULONGLONG now = GetTickCount64();
    if(interior != player.interior || node != player.node || clip != player.clip || length != player.length || now - player.tick > 1000) {
        player = {};
        player.interior = const_cast<BYTE*>(interior);
        player.node = node;
        player.clip = clip;
        player.length = length;
    }
    player.tick = now;
    return true;
}

// Looks at the wheel along its whole clip, and leaves the clip and the interior as they were.
void Measure() {
    player.measured = true;
    BYTE before[kTimeEnd - kTime];
    memcpy(before, player.clip + kTime, sizeof before);
    alignas(16) static float poses[wheel::kSamples][16];
    for(int i = 0; i < wheel::kSamples; ++i) {
        setTime(player.clip, nullptr, (wheel::SteeringOf(i) + 1) / 2 * player.length);
        pose(player.interior, nullptr, 0);
        memcpy(poses[i], player.node + scene::kLocal, sizeof poses[i]);
    }
    memcpy(player.clip + kTime, before, sizeof before);
    pose(player.interior, nullptr, 0);
    player.known = player.turn.Measure(poses);
    const wheel::Turn& t = player.turn;
    if(player.known)
        Log("wheel: GRID turns this car's wheel from %.1f to %.1f degrees (axis %.2f %.2f %.2f, off by %.4f at most); yours turns %.0f to each side: %s",
            t.angle[0] / kDegree, t.angle[wheel::kSamples - 1] / kDegree, t.axis[0], t.axis[1], t.axis[2], t.error, half / kDegree,
            GetConfig().hideDriver ? "it follows all the way" : half <= t.Lock() ? "the hands follow all the way" : "it follows as far as the hands go");
    else
        Log("wheel: this car's wheel does not turn about one axis (%.1f to %.1f degrees, off by %.4f); it turns as GRID turns it", t.angle[0] / kDegree,
            t.angle[wheel::kSamples - 1] / kDegree, t.error);
}

// The wheel itself, and what is on it, turned by an angle.
void Turned(float angle) {
    const BYTE* parent = Read<const BYTE*>(player.node, kParent);
    if(!parent) return;
    alignas(16) float world[16];
    player.turn.Put(angle, Floats(player.node, scene::kLocal));
    matrix::Multiply(Floats(player.node, scene::kLocal), Floats(parent, scene::kWorld), world);
    memcpy(player.node + scene::kWorld, world, sizeof world);
    updateBelow(player.interior, nullptr, player.node);
}

#ifdef GRID1VR_TEST_HOOKS
// Test runs: once a second, what GRID is steered by and how the wheel stands, and between what both were in
// that second. A straight's second shows whether it shakes. Its angle is told from a picture of it, which is the
// same a whole turn on: `hands` says whether it stops where they do.
void Tell(float steering, float wanted, bool hands) {
    static struct { ULONGLONG since; float least[2], most[2]; } second{};
    const float at = hands ? std::clamp(wanted, player.turn.angle[0], player.turn.angle[wheel::kSamples - 1]) : wanted;
    const float now[2] = {wanted / kDegree, player.turn.AngleOf(Floats(player.node, scene::kLocal), at) / kDegree};
    const ULONGLONG tick = GetTickCount64();
    for(int i = 0; i < 2; ++i) {
        second.least[i] = second.since ? (std::min)(second.least[i], now[i]) : now[i];
        second.most[i] = second.since ? (std::max)(second.most[i], now[i]) : now[i];
    }
    if(!second.since) second.since = tick;
    if(tick - second.since < 1000) return;
    Log("wheel: steering %.3f, yours stands at %.1f degrees (%.1f to %.1f), the car's at %.1f (%.1f to %.1f)", steering, now[0], second.least[0], second.most[0], now[1],
        second.least[1], second.most[1]);
    second = {};
}
#endif

void __fastcall HookJob(BYTE* job, void*) {
    BYTE* interior = Read<BYTE*>(job, kJobInterior);
    BYTE* driver = interior ? PlayersDriver() : nullptr;
    if(!driver || Read<BYTE*>(driver, kDriverInterior) != interior) return realJob(job, nullptr);
    std::lock_guard guard(lock);
    float& steering = *Floats(driver, kDriverSteering);
    const float game = steering;
    float stands = 0;
    const bool follows = Follow(interior) && std::isfinite(game) && wheel_input::Stands(game, stands);
    const float wanted = stands * half;
    if(follows && player.known) setSteering(driver, nullptr, player.turn.SteeringFor(wanted));
    realJob(job, nullptr);
    if(!follows) return;
    if(!player.measured) Measure(); // the wheel follows from the next frame on
    steering = game;                // GRID works out the next one from it when it smooths the steering
    if(!player.known) return;
    const bool hands = !GetConfig().hideDriver || !stereo::InCar();
    if(!hands) Turned(wanted);
#ifdef GRID1VR_TEST_HOOKS
    Tell(game, wanted, hands);
#endif
}

} // namespace

void OnPrepared() noexcept {
    if(!applyView || !stereo::InCar()) return;
    BYTE* characters = scene::Held(ForBuild(kCharacters));
    const BYTE* driver = characters ? Read<const BYTE*>(characters, kPlayersDriver) : nullptr;
    const BYTE* node = driver ? Read<const BYTE*>(driver, kDriverNode) : nullptr;
    if(!node) return;
    BYTE view[kViewNoDriver + 2]{};
    view[kViewHead] = node[kNodeHead];
    view[kViewParts] = !node[kNodeNoParts];
    view[kViewNoDriver] = 1;
    applyView(characters, nullptr, view);
    static bool told = false;
    if(!told) Log("wheel: your driver is left out of the cockpit");
    told = true;
}

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.vr || !config.stereo || !GetHost().supported) return;
    if(config.hideDriver) applyView = GameFunction<ApplyViewFn>(ForBuild(kApplyView), "wheel: leaving your driver out");
    if(!config.wheelRotation) return;
    const build::Site parts[] = {*ForBuild(kSetSteering), *ForBuild(kPose), *ForBuild(kSetTime), *ForBuild(kUpdateBelow)};
    if(!build::MatchesAll("wheel", parts)) {
        Log("wheel: the cockpit's wheel turns as GRID turns it");
        return;
    }
    half = config.wheelRotation * kDegree / 2;
    setSteering = reinterpret_cast<SetSteeringFn>(parts[0].at);
    pose = reinterpret_cast<PoseFn>(parts[1].at);
    setTime = reinterpret_cast<SetTimeFn>(parts[2].at);
    updateBelow = reinterpret_cast<UpdateBelowFn>(parts[3].at);
    SwapSlot(ForBuild(kJob), "wheel: the interiors' job", &HookJob, &realJob);
}

} // namespace grid1vr::wheel_rotation
