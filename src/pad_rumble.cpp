#include "common.h"
#include "input_filter.h"
#include "race_task.h"
#include "rumble_effects.h"
#include "scene.h"
#include <MinHook.h>
#include <atomic>

// Controller rumble. GRID1VR_RUMBLE=PERCENT (0-400; unset or 100: GRID's own) is its strength: GRID drives
// an Xbox controller's two motors itself, through XInputSetState (xinput1_3), from its force feedback
// effects (forcefeedback\effectsetup.xml: surfaces, impacts, gear changes, skids), mostly weak on a
// controller. GRID1VR_RUMBLE_ENGINE and GRID1VR_RUMBLE_BRAKING (0-100) add the engine and the brakes, which
// GRID leaves out, read from the player's car on the game's update thread. A motor gets the stronger of
// the two.
//
// No lock is held around XInput: the engine calls it under its own. The added rumble goes with GRID's own
// commands; while they pause, the update thread sends it, and when that stops (the race left or paused) a
// thread of ours gives the controller back what GRID last asked for.
namespace grid1vr::pad_rumble {
namespace {

using scene::Read;
using SetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);
SetStateFn realSetState{};
double engineShare = 0, brakeShare = 0;

// ---- the player's car
// Where the game reads the same values: the shift light, and the telemetry's packet (gear, throttle, a wheel's speed, the car's).
constexpr build::Site kReads[][5] = {{
    {0x8EE0F0, "8b 01 f3 0f 10 80 94 18 00 00 f3 0f 5e 80 a4 17 00 00"},
    {0x997E6E, "f3 0f 2a 86 6c 19 00 00"},
    {0x997E22, "f3 0f 10 86 1c 0e 00 00"},
    {0x997DAF, "f3 0f 10 86 94 1a 00 00 f3 0f 59 86 70 1a 00 00"},
    {0xA69800, "55 8b ec 83 e4 f0 8b 41 08 8b 4d 08 0f 28 80 20 02 00 00"},
}};
static_assert(sizeof kReads / sizeof kReads[0] == build::Count);
constexpr unsigned kThrottle = 0xE1C, kBrake = 0xE20, kEngineTop = 0x17A4, kEngine = 0x1894, kGear = 0x196C;
constexpr unsigned kWheelTurn = 0x1A94, kWheelRadius = 0x1A70, kWheelSize = 0x150;
constexpr unsigned kBody = 0xDB0, kBodyMotion = 8, kVelocity = 0x220;

bool ReadCar(const BYTE* race, rumble::Car& car) {
    __try {
        const BYTE* v = race_task::Vehicle(race);
        const BYTE* body = v ? Read<const BYTE*>(v, kBody) : nullptr;
        const BYTE* motion = body ? Read<const BYTE*>(body, kBodyMotion) : nullptr;
        if(!motion) return false;
        car.rpm = Read<float>(v, kEngine);
        car.rpmMax = Read<float>(v, kEngineTop);
        car.gear = Read<int>(v, kGear);
        car.throttle = Read<float>(v, kThrottle);
        car.brake = Read<float>(v, kBrake);
        const float* velocity = scene::Floats(motion, kVelocity);
        car.speed = std::sqrt(velocity[0] * velocity[0] + velocity[1] * velocity[1] + velocity[2] * velocity[2]);
        for(unsigned wheel = 0; wheel < 4; ++wheel)
            car.wheel[wheel] = Read<float>(v, kWheelTurn + kWheelSize * wheel) * Read<float>(v, kWheelRadius + kWheelSize * wheel);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return std::isfinite(car.rpm) && std::isfinite(car.rpmMax) && std::isfinite(car.speed) && std::isfinite(car.throttle) && std::isfinite(car.brake);
}

// ---- what goes to the controller
std::atomic<float> addedHeavy{0}, addedLight{0};
std::atomic<ULONGLONG> addedAt{0};
std::atomic<DWORD> user{0};         // the controller GRID rumbles
std::atomic<ULONGLONG> inputAt{0};  // when it was last touched
std::atomic<WORD> own[2]{};         // GRID's last command, after the strength
std::atomic<WORD> last[2]{};
std::atomic<ULONGLONG> lastAt{0}, ownAt{0};
bool watching = true;

struct Tally {
    WORD own[2]{}, sent[2]{};
    double engine = 0, brake = 0, speed = 0, rpm = 0;
    unsigned locks = 0, spins = 0, shifts = 0;
} tally;
ULONGLONG talliedAt = 0;
constexpr double kPerMinute = 60 / (2 * 3.14159265358979);

void Told(ULONGLONG now) {
    if(now - talliedAt < 10000) return;
    if(tally.own[0] || tally.own[1] || tally.sent[0] || tally.sent[1])
        Log("rumble: strongest in the last 10 s: GRID %u/%u, sent %u/%u (heavy/light motor, of 65535); engine %.2f, braking %.2f, %u wheel locks, %u wheelspins, %u gear changes, %.0f rpm, %.0f km/h",
            tally.own[0], tally.own[1], tally.sent[0], tally.sent[1], tally.engine, tally.brake, tally.locks, tally.spins, tally.shifts, tally.rpm * kPerMinute, tally.speed * 3.6);
    tally = {};
    talliedAt = now;
}

void Send(DWORD controller, bool fromGame) {
    const ULONGLONG now = GetTickCount64();
    const bool added = now - addedAt <= 200 && (!watching || rumble::InUse(inputAt, now));
    XINPUT_VIBRATION v{rumble::Mixed(own[0], added ? addedHeavy.load() : 0), rumble::Mixed(own[1], added ? addedLight.load() : 0)};
    if(!fromGame && v.wLeftMotorSpeed == last[0] && v.wRightMotorSpeed == last[1] && now - lastAt < 250) return;
    last[0] = v.wLeftMotorSpeed;
    last[1] = v.wRightMotorSpeed;
    lastAt = now;
    realSetState(controller, &v);
    tally.sent[0] = (std::max)(tally.sent[0], v.wLeftMotorSpeed);
    tally.sent[1] = (std::max)(tally.sent[1], v.wRightMotorSpeed);
}

DWORD WINAPI HookSetState(DWORD controller, XINPUT_VIBRATION* vibration) {
    if(!vibration) return realSetState(controller, vibration);
    XINPUT_VIBRATION level{rumble::Level(vibration->wLeftMotorSpeed, GetConfig().rumble), rumble::Level(vibration->wRightMotorSpeed, GetConfig().rumble)};
    tally.own[0] = (std::max)(tally.own[0], vibration->wLeftMotorSpeed);
    tally.own[1] = (std::max)(tally.own[1], vibration->wRightMotorSpeed);
    if(!engineShare && !brakeShare) {
        tally.sent[0] = (std::max)(tally.sent[0], level.wLeftMotorSpeed);
        tally.sent[1] = (std::max)(tally.sent[1], level.wRightMotorSpeed);
        Told(GetTickCount64());
        return realSetState(controller, &level);
    }
    if(controller != user) {
        if(!level.wLeftMotorSpeed && !level.wRightMotorSpeed) return realSetState(controller, &level);
        // The player took another controller: let go of the one before it.
        XINPUT_VIBRATION stop{};
        realSetState(user, &stop);
        user = controller;
        inputAt = 0;
    }
    own[0] = level.wLeftMotorSpeed;
    own[1] = level.wRightMotorSpeed;
    ownAt = GetTickCount64();
    Send(controller, true);
    return ERROR_SUCCESS;
}

DWORD WINAPI Watchdog(void*) {
    for(;;) {
        Sleep(100);
        const ULONGLONG now = GetTickCount64();
        if(now - addedAt > 300 && now - lastAt > 300 && (last[0] != own[0] || last[1] != own[1])) Send(user, false);
    }
}

void OnInput(DWORD controller, const XINPUT_GAMEPAD& pad) {
    if(controller == user && rumble::Moved(pad)) inputAt = GetTickCount64();
}

// Once a frame on the game's update thread.
void OnRace(BYTE* race, const double* step) {
    static rumble::EngineRange range;
    static bool found = false, spun = false, locked = false;
    static int gear = 0;
    static ULONGLONG shiftAt = 0, movedAt = 0;
    rumble::Car car{};
    if(!ReadCar(race, car)) return;
    if(!found) {
        found = true;
        Log("rumble: your car's engine turns at %.0f rpm (top %.0f), gear %d, %.1f km/h", car.rpm * kPerMinute, car.rpmMax * kPerMinute, car.gear, car.speed * 3.6);
    }
    const ULONGLONG now = GetTickCount64();
    static float before = 0; // a paused race's engine stands still
    if(step && *step > 0 && car.rpm != before) movedAt = now;
    before = car.rpm;
    range.Observe(car);
    rumble::Extra extra = rumble::Compute(car, range.Idle(), range.Max(), engineShare, brakeShare, now);
    if(car.gear != gear) {
        if(gear && car.gear && car.speed > 1) shiftAt = now, ++tally.shifts;
        gear = car.gear;
    }
    if(engineShare > 0 && shiftAt && now - shiftAt < 120) { // a short kick
        const double kick = 0.3 + 0.7 * engineShare;
        extra.heavy = (std::max)(extra.heavy, kick);
        extra.light = (std::max)(extra.light, kick * 0.6);
    }
    const bool runs = now - movedAt <= 250;
    addedHeavy = runs ? float(extra.heavy) : 0.0f;
    addedLight = runs ? float(extra.light) : 0.0f;
    addedAt = now;
    if(now - ownAt > 30) Send(user, false);
    if(!runs) return;
    tally.engine = (std::max)(tally.engine, extra.engine);
    tally.brake = (std::max)(tally.brake, extra.brake);
    tally.rpm = (std::max)(tally.rpm, double(car.rpm));
    tally.speed = (std::max)(tally.speed, double(car.speed));
    if(extra.locked && !locked) ++tally.locks;
    if(extra.spin && !spun) ++tally.spins;
    locked = extra.locked;
    spun = extra.spin;
    Told(now);
}

} // namespace

void Install() noexcept {
    const Config& config = GetConfig();
    if(config.rumble == 100 && !config.rumbleEngine && !config.rumbleBraking) return;
    const HMODULE xinput = GetModuleHandleW(L"xinput1_3.dll");
    void* target = xinput ? reinterpret_cast<void*>(GetProcAddress(xinput, "XInputSetState")) : nullptr;
    MH_STATUS status = target ? MH_CreateHook(target, reinterpret_cast<void*>(&HookSetState), reinterpret_cast<void**>(&realSetState)) : MH_ERROR_FUNCTION_NOT_FOUND;
    if(status == MH_OK) status = MH_EnableHook(target);
    Log("rumble: controller rumble at %u%% of GRID's own, engine %u%%, braking %u%% (XInputSetState hook %s)", config.rumble, config.rumbleEngine, config.rumbleBraking,
        MH_StatusToString(status));
    if(status != MH_OK || (!config.rumbleEngine && !config.rumbleBraking) || !GetHost().supported) return;
    if(!build::MatchesAll("rumble", kReads[GetHost().build]) || !race_task::Install()) {
        Log("rumble: no rumble from the engine and the brakes; GRID's own only");
        return;
    }
    if(!input::InstallPad()) watching = false; // then every controller counts as in use
    engineShare = config.rumbleEngine / 100.0;
    brakeShare = config.rumbleBraking / 100.0;
    race_task::Add(&OnRace);
    input::SetPadObserver(&OnInput);
    if(HANDLE thread = CreateThread(nullptr, 64 * 1024, &Watchdog, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)) CloseHandle(thread);
}

} // namespace grid1vr::pad_rumble
