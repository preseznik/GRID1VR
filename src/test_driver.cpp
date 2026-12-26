#include "race_task.h"
#include "scene.h"
#include "track_road.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

// Test-only driver (CMake option GRID1VR_TEST_HOOKS, never in a release build): drives the player's car
// round the track, so that a test can sit through a whole race. It follows the line and the speed of the
// computer's cars: the way each of them went is kept, and the car steers along one of them through the
// test pad's stick and triggers ("SEQUENCE d PERCENT" in pad.state: how fast, of their speed; 0 ends it).
// Alone on the track it takes the racing line out of the track's file, as fast as its bends allow.
namespace grid1vr::test_driver {
namespace {

using scene::Read;

struct Point {
    float x, z, speed;
};
constexpr unsigned kPlayers = 0x218C, kFirst = 0x4C, kEnd = 0x50, kPlayerCar = 0x24, kNotHuman = 0x6C;
constexpr unsigned kBody = 0xDB0, kBodyMotion = 8, kMatrix = 0x1D0, kVelocity = 0x220;
constexpr float kStep = 2.5f, kPi = 3.14159265f; // metres between two points of a way
constexpr unsigned kCars = 20, kLine = kCars; // the ways of the cars, and one for the racing line

std::atomic<int> percent{0};
std::atomic<float> steer{0}, throttle{0}, brake{0};
std::atomic<ULONGLONG> steeredAt{0};

struct Car {
    float x, z, leftX, leftZ, aheadX, aheadZ, speed;
};
std::vector<Point> ways[kCars + 1];
const BYTE* raceOf{};
int following = -1;
size_t at = 0;
float stuck = 0, backing = 0;
float fastest = 0; // metres a second, a moment ago
double toldAt = 0, clock_ = 0;

bool ReadCar(const BYTE* player, Car& car) {
    const BYTE* vehicle = player ? Read<const BYTE*>(player, kPlayerCar) : nullptr;
    const BYTE* body = vehicle ? Read<const BYTE*>(vehicle, kBody) : nullptr;
    const BYTE* motion = body ? Read<const BYTE*>(body, kBodyMotion) : nullptr;
    if(!motion) return false;
    const float *m = scene::Floats(motion, kMatrix), *v = scene::Floats(motion, kVelocity);
    car = {m[12], m[14], m[0], m[2], m[8], m[10], std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])};
    return std::isfinite(car.x) && std::isfinite(car.z) && std::isfinite(car.speed);
}

float Away(const Point& p, const Car& c) { return std::hypot(p.x - c.x, p.z - c.z); }

// The way to follow from here: the one that comes nearest and still goes on for a while.
void Choose(const Car& me) {
    float best = 1e9f;
    following = -1;
    for(unsigned i = 0; i <= kLine; ++i)
        for(size_t n = 0; n + 12 < ways[i].size(); ++n) {
            const Point &p = ways[i][n], &q = ways[i][n + 1];
            if((q.x - p.x) * me.aheadX + (q.z - p.z) * me.aheadZ < 0) continue; // the other way round
            const float away = Away(p, me) - 0.01f * float((std::min)(ways[i].size() - n, size_t(400)));
            if(away < best) {
                best = away;
                following = int(i);
                at = n;
            }
        }
}

// Three laps of the racing line.
void TakeLine() {
    constexpr float kGrip = 8, kFastest = 55; // metres a second, squared and not
    const Track* const track = track_road::Now();
    if(!track || !ways[kLine].empty()) return;
    std::vector<Point> lap;
    for(const Road::Gate& gate : track->road.Gates()) {
        const float across = (gate.lines[0] + gate.lines[1]) / 2, x = gate.at[0] + gate.across[0] * across, z = gate.at[2] + gate.across[1] * across;
        if(lap.empty() || std::hypot(x - lap.back().x, z - lap.back().z) > 1) lap.push_back({x, z, kFastest});
    }
    const size_t count = lap.size();
    if(count < 3) return;
    for(size_t i = 0; i < count; ++i) {
        const Point &p = lap[(i + count - 1) % count], &q = lap[(i + 1) % count];
        const float inX = lap[i].x - p.x, inZ = lap[i].z - p.z, outX = q.x - lap[i].x, outZ = q.z - lap[i].z;
        const float bends = std::fabs(std::atan2(inX * outZ - inZ * outX, inX * outX + inZ * outZ)), radius = (std::hypot(inX, inZ) + std::hypot(outX, outZ)) / 2 / (std::max)(bends, 1e-3f);
        lap[i].speed = std::clamp(std::sqrt(kGrip * radius), 9.0f, kFastest);
    }
    for(int laps = 0; laps < 3; ++laps)
        for(size_t i = 0; i < count; ++i) {
            const Point &from = lap[i], &to = lap[(i + 1) % count];
            const float length = std::hypot(to.x - from.x, to.z - from.z);
            if(length > 150) break; // no circuit: that is its end
            for(float along = 0; along < length; along += kStep) {
                const float t = along / length;
                ways[kLine].push_back({from.x + (to.x - from.x) * t, from.z + (to.z - from.z) * t, from.speed + (to.speed - from.speed) * t});
            }
        }
    Log("test driver: alone, along the racing line, %zu points", ways[kLine].size());
}

void Stop() { steer = throttle = brake = 0; }

void Drive(const Car& me, const Car* others, unsigned count, float dt) {
    if(!count) TakeLine();
    if(following < 0 || at + 6 >= ways[following].size()) Choose(me);
    if(following < 0) { // nobody has gone anywhere yet
        throttle = 0.3f;
        steer = brake = 0;
        return;
    }
    const auto& way = ways[following];
    // Where this car is along it: never back, and not far ahead at once.
    for(size_t n = at, end = (std::min)(at + 60, way.size()); n < end; ++n)
        if(Away(way[n], me) < Away(way[at], me)) at = n;
    const float off = Away(way[at], me);
    if(off > 25) following = -1;

    const float look = std::clamp(5 + 0.45f * me.speed, 7.0f, 45.0f);
    const size_t aim = (std::min)(at + size_t(look / kStep) + 1, way.size() - 1);
    const float dx = way[aim].x - me.x, dz = way[aim].z - me.z;
    const float left = dx * me.leftX + dz * me.leftZ, ahead = dx * me.aheadX + dz * me.aheadZ;
    const float angle = std::atan2(left, ahead);

    // As fast as the other was here, and slow enough for what comes (7 m/s2 of braking).
    float target = 90;
    for(size_t n = at; n < way.size() && n < at + 90; ++n) {
        const float distance = float(n - at) * kStep, there = way[n].speed * float(percent) / 100;
        target = (std::min)(target, std::sqrt(there * there + 14 * distance));
    }
    target = (std::max)(target, 9.0f);
    for(unsigned i = 0; i < count; ++i) { // not into the car in front
        const float ox = others[i].x - me.x, oz = others[i].z - me.z;
        const float oLeft = ox * me.leftX + oz * me.leftZ, oAhead = ox * me.aheadX + oz * me.aheadZ;
        if(oAhead > 0 && oAhead < 5 + 0.7f * me.speed && std::fabs(oLeft) < 1.9f) target = (std::min)(target, (std::max)(others[i].speed * 0.95f, 3.0f) + (oAhead - 5) * 0.5f);
    }

    float turn = std::clamp(angle * (me.speed > 20 ? 2.4f : 1.9f), -1.0f, 1.0f);
    float go = std::clamp((target - me.speed) * 0.35f + 0.25f, 0.0f, 1.0f), slow = std::clamp((me.speed - target) * 0.2f - 0.1f, 0.0f, 1.0f);
    fastest = (std::max)(me.speed, fastest - 30 * dt); // no brakes slow a car as much
    if(me.speed < fastest - 15) {
        Log("test driver: hits something, from %.0f to %.0f km/h", fastest * 3.6f, me.speed * 3.6f);
        fastest = me.speed;
    }
    stuck = me.speed < 1.5f ? stuck + dt : 0;
    if(stuck > 4) backing = 2.2f, stuck = 0;
    if(backing > 0) {
        backing -= dt;
        turn = -turn;
        go = 0;
        slow = 1;
        if(backing <= 0) following = -1;
    }
    steer = turn;
    throttle = go;
    brake = slow;
    if(clock_ - toldAt >= 3) {
        toldAt = clock_;
        Log("test driver: %.0f km/h (wants %.0f), %.1f m off the way of car %d, point %zu of %zu, steers %+.2f%s", me.speed * 3.6f, target * 3.6f, off, following, at, way.size(),
            turn, backing > 0 ? ", backs up" : "");
    }
}

void OnRace(BYTE* race, const double* step) {
    __try {
        [&] {
            const float dt = float(step ? *step : 0);
            const BYTE* players = Read<const BYTE*>(race, kPlayers);
            const BYTE* const* first = players ? Read<const BYTE* const*>(players, kFirst) : nullptr;
            const BYTE* const* end = players ? Read<const BYTE* const*>(players, kEnd) : nullptr;
            if(!first || dt <= 0) return;
            clock_ += dt;
            Car me{}, others[kCars];
            bool mine = false;
            unsigned count = 0;
            bool jumped = race != raceOf;
            for(unsigned i = 0; i < unsigned(end - first) && i < kCars; ++i) {
                Car car;
                if(!ReadCar(first[i], car)) continue;
                if(!Read<int>(first[i], kNotHuman)) {
                    me = car;
                    mine = true;
                    continue;
                }
                others[count++] = car;
                auto& way = ways[i];
                if(way.empty() || Away(way.back(), car) >= kStep) {
                    if(!way.empty() && Away(way.back(), car) > 60) jumped = true; // a new race, or a Flashback
                    if(way.size() < 12000) way.push_back({car.x, car.z, car.speed});
                }
            }
            if(jumped) {
                for(auto& way : ways) way.clear();
                raceOf = race;
                following = -1;
                stuck = backing = 0;
            }
            if(mine && percent > 0) {
                Drive(me, others, count, dt);
                steeredAt = GetTickCount64();
            }
        }();
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Stop();
    }
}

} // namespace

// From the test pad: how fast, in percent of the computer's cars; 0 lets go.
void Set(int speed) noexcept {
    static const bool ok = [] {
        if(!race_task::Install()) return false;
        race_task::Add(&OnRace);
        return true;
    }();
    percent = ok ? std::clamp(speed, 0, 150) : 0;
    if(!percent) Stop();
    Log("test driver: %s (%d %%)", !ok ? "cannot drive here" : percent ? "drives" : "lets go", percent.load());
}

// For the pad: false while it does not drive.
bool Pad(SHORT& stick, BYTE& go, BYTE& slow) noexcept {
    if(!percent || GetTickCount64() - steeredAt > 300) return false;
    stick = SHORT(-steer * 32000);
    go = BYTE(throttle * 255);
    slow = BYTE(brake * 255);
    return true;
}

} // namespace grid1vr::test_driver
