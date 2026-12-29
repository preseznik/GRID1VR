#include "car_forces.h"
#include "common.h"
#include "race_task.h"
#include "scene.h"
#include <atomic>

namespace grid1vr::car_forces {
namespace {

using scene::Read;

// Where the game reads a body's velocity (pad_rumble.cpp has the rest of the car).
constexpr build::Site kReads[][1] = {{{0xA69800, "55 8b ec 83 e4 f0 8b 41 08 8b 4d 08 0f 28 80 20 02 00 00"}}};
static_assert(sizeof kReads / sizeof kReads[0] == build::Count);
constexpr unsigned kBody = 0xDB0, kBodyMotion = 8, kVelocity = 0x220;
constexpr ULONGLONG kOld = 300; // ms: the race's task comes with every frame

std::atomic<Forces> now{Forces::Unknown};
std::atomic<float> pull{0};
std::atomic<ULONGLONG> at{0};

bool Velocity(const BYTE* race, float& x, float& z) {
    __try {
        const BYTE* vehicle = race_task::Vehicle(race);
        const BYTE* body = vehicle ? Read<const BYTE*>(vehicle, kBody) : nullptr;
        const BYTE* motion = body ? Read<const BYTE*>(body, kBodyMotion) : nullptr;
        if(!motion) return false;
        const float* velocity = scene::Floats(motion, kVelocity);
        x = velocity[0];
        z = velocity[2];
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return std::isfinite(x) && std::isfinite(z);
}

// On the game's update thread.
void OnRace(BYTE* race, const double* step) {
    static Meter meter;
    static const BYTE* of = nullptr;
    const double seconds = step ? *step : 0;
    float x, z;
    if(!(seconds > 0) || !Velocity(race, x, z)) return; // it stands still for a menu
    if(race != of) meter = {};
    of = race;
    meter.Add(x, z, seconds);
    pull = float(meter.Pull());
    now = meter.Calm() ? Forces::None : Forces::Some;
    at = GetTickCount64();
}

} // namespace

void Install() noexcept {
    if(!GetHost().supported || !GetConfig().vr || !GetConfig().steadyCockpit) return;
    if(!build::MatchesAll("steady camera: the car's velocity", kReads[GetHost().build]) || !race_task::Install()) {
        Log("steady camera: it cannot tell when the car brakes; the eyes follow GRID's camera slowly");
        return;
    }
    race_task::Add(&OnRace);
}

Forces Now() noexcept { return GetTickCount64() - at > kOld ? Forces::Unknown : now.load(); }

#ifdef GRID1VR_TEST_HOOKS
float Pull() noexcept { return pull; }
#endif

} // namespace grid1vr::car_forces
