#include "steady_cockpit.h"
#include "matrix.h"
#include <algorithm>
#include <atomic>
#include <iterator>

namespace grid1vr::steady_cockpit {

using car_forces::Forces;

namespace {

constexpr float kDegrees = 57.2957795f;
constexpr float kJump = 0.3f;         // metres away from the average: another camera
constexpr float kTurnCosine = 0.866f; // 30 degrees, likewise
constexpr double kSeconds = 1.0;      // the average's time constant
constexpr double kLongMemory = 30;    // seconds: a place the camera rests at is the average over as many, so it hardly moves any more
constexpr float kSamePlace = 0.15f, kSameTurn = 15; // metres and degrees: further GRID's camera does not lean from where it rests
// Between two cameras on the car (bumper, bonnet) the game's own glides over. It has got there when it is
// slower than this, in metres and degrees a second; the eyes do not wait longer for it than kLongest.
constexpr double kStill = 1.3, kStillTurn = 90, kLongest = 0.6;

constexpr float kNone[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

float smooth[16]{}; // the camera in the car's axes
float level[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; // the axes of one that looks level from there, in its own
float before[16]{}; // the game's own in the last frame
bool have = false, moving = false;
LARGE_INTEGER last{}, moved{};

// Where the camera rests, for each car (told by its body's size) and each of its places. After a look back, a replay or
// the pause menu the eyes are there again at once, also when GRID's camera leans at that moment.
struct Rest {
    float box[6];
    float place[16];
    double calm; // seconds it was seen at rest
};
Rest rests[12]{};
unsigned known = 0;
int rest = -1;   // the one that `smooth` is
double calm = 0; // and how long it was seen
#ifdef GRID1VR_TEST_HOOKS
std::atomic<bool> tellLean{false};
#endif

float Distance(const float* a, const float* b) {
    const float d[3] = {a[12] - b[12], a[13] - b[13], a[14] - b[14]};
    return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}
float Angle(const float* a, const float* b) { // between the back axes, degrees
    const float cosine = a[8] * b[8] + a[9] * b[9] + a[10] * b[10];
    return std::acos((std::max)(-1.0f, (std::min)(1.0f, cosine))) * kDegrees;
}

bool SameCar(const Rest& of, const scene::Car& car) {
    for(int i = 0; i < 3; ++i)
        if(std::fabs(of.box[i] - car.boxMin[i]) > 0.005f || std::fabs(of.box[3 + i] - car.boxMax[i]) > 0.005f) return false;
    return true;
}

// The game's camera has come to a place in the car.
void Arrive(const scene::Car& car, const float* local) {
    memcpy(smooth, local, sizeof smooth);
    rest = -1;
    calm = 0;
    for(unsigned i = 0; i < (std::min)(known, unsigned(std::size(rests))); ++i) {
        if(!SameCar(rests[i], car) || Distance(rests[i].place, local) > kSamePlace || Angle(rests[i].place, local) > kSameTurn) continue;
        memcpy(smooth, rests[i].place, sizeof smooth);
        calm = rests[i].calm;
        rest = int(i);
        return;
    }
}

void Follow(const float* local, float share) {
    for(int i = 0; i < 15; ++i)
        if(i % 4 != 3) smooth[i] += (local[i] - smooth[i]) * share;
    matrix::Orthonormalize(smooth);
}

// It rests there: the average of all the time it was seen to.
void Learn(const scene::Car& car, const float* local, double elapsed) {
    calm = (std::min)(calm + elapsed, kLongMemory);
    Follow(local, float((std::min)(1.0, elapsed / (std::max)(calm, kSeconds))));
    if(calm < kSeconds) return;
    if(rest < 0) {
        rest = int(known++ % std::size(rests)); // the oldest goes
        memcpy(rests[rest].box, car.boxMin, sizeof car.boxMin);
        memcpy(rests[rest].box + 3, car.boxMax, sizeof car.boxMax);
    }
    memcpy(rests[rest].place, smooth, sizeof smooth);
    rests[rest].calm = calm;
}

// A camera at the same place that looks the same way along the car's floor.
void SetLevel() {
    memcpy(level, kNone, sizeof level);
    if(!GetConfig().levelCamera || std::hypot(smooth[8], smooth[10]) < 0.5f) return; // or it looks up or down
    float upright[16];
    memcpy(upright, smooth, sizeof upright);
    upright[9] = upright[4] = upright[6] = 0;
    upright[5] = 1;
    matrix::Orthonormalize(upright);
    for(int i = 0; i < 3; ++i)
        for(int k = 0; k < 3; ++k) level[i * 4 + k] = upright[i * 4] * smooth[k * 4] + upright[i * 4 + 1] * smooth[k * 4 + 1] + upright[i * 4 + 2] * smooth[k * 4 + 2];
    const float down = std::asin(std::clamp(smooth[9], -1.0f, 1.0f)) * kDegrees;
    static bool told = false;
    if(told || std::fabs(down) < 1) return; // the bonnet's and the bumper's look level already
    told = true;
    Log("level camera: GRID's looks %.1f degrees down in the car, the eyes look level (GRID1VR_LEVEL_CAMERA=0 turns it off)", down);
}

// What was taken out, every 600 frames.
void Report(const float* local) {
    static float most = 0, mostTurn = 0;
    static unsigned frames = 0;
    most = (std::max)(most, Distance(local, smooth));
    mostTurn = (std::max)(mostTurn, Angle(local, smooth));
    if(++frames < 600) return;
    Log("steady camera: the game moved it in the car by up to %.1f cm and %.1f degrees in the last 600 frames; the eyes stayed with the car", most * 100,
        mostTurn);
    frames = 0;
    most = mostTurn = 0;
}

} // namespace

void Reset() noexcept {
    have = false;
    memcpy(level, kNone, sizeof level);
}

void LevelTurn(float (&turn)[16]) noexcept { memcpy(turn, level, sizeof turn); }

void Apply(const scene::Car& car, float (&world)[16], bool held, Forces forces) noexcept {
    if(!matrix::Finite(car.world) || !matrix::Finite(world)) return;
    float body[16], toBody[16], local[16];
    memcpy(body, car.world, sizeof body);
    // The car's rows are right, up, forward: with the last two axes as they are its frame is left-handed;
    // only the way in and out of it matters here, and that is the same whichever hand it has.
    matrix::Orthonormalize(body);
    matrix::InvertRigid(body, toBody);
    matrix::Multiply(world, toBody, local);

    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const double elapsed = have ? double(now.QuadPart - last.QuadPart) / double(frequency.QuadPart) : 1e9;
    last = now;
    const float cosine = local[8] * smooth[8] + local[9] * smooth[9] + local[10] * smooth[10];
    if(!have || elapsed > 0.5) {
        static bool told = false;
        if(!told) Log("steady camera: %s", GetConfig().steadyCockpit ? "on (GRID1VR_STEADY_COCKPIT=0 turns it off)" : "off, GRID moves it");
        told = true;
        Arrive(car, local);
        have = true;
        moving = false;
    } else if(held) {
        // The game's camera has stopped wherever the car's last move had it: no place to go to.
    } else if(moving || Distance(local, smooth) > kJump || cosine < kTurnCosine) {
        if(!moving) moved = now;
        moving = true;
        const double waited = double(now.QuadPart - moved.QuadPart) / double(frequency.QuadPart);
        if((Distance(local, before) < kStill * elapsed && Angle(local, before) < kStillTurn * elapsed) || waited > kLongest) {
            static unsigned jumps = 0;
            if(jumps++ < 20) Log("steady camera: another place in the car (%.2f m, %.0f degrees, there after %.0f ms)", Distance(local, smooth), Angle(local, smooth), waited * 1000);
            Arrive(car, local);
            moving = false;
        }
    } else if(forces == Forces::None) {
        Learn(car, local, elapsed);
    } else if(forces == Forces::Unknown && rest < 0) {
        Follow(local, float(1 - std::exp(-elapsed / kSeconds)));
    } // else it leans, and the eyes stay
    memcpy(before, local, sizeof before);
    if(!moving && !held && GetConfig().steadyCockpit) Report(local);

    float pose[16], turned[16];
    if(GetConfig().steadyCockpit) matrix::Multiply(smooth, body, pose);
    else memcpy(pose, world, sizeof pose);
    SetLevel();
    matrix::Multiply(level, pose, turned);
    for(int i = 0; i < 15; ++i)
        if(i % 4 != 3) world[i] = turned[i]; // the fourth column stays the game's
#ifdef GRID1VR_TEST_HOOKS
    if(tellLean) {
        float eyes[16];
        matrix::Multiply(world, toBody, eyes);
        const auto up = [](const float* m) { return std::asin(std::clamp(m[9], -1.0f, 1.0f)) * kDegrees; };
        const auto side = [](const float* m) { return std::atan2(m[8], m[10]) * kDegrees; };
        Log("lean: %.4f %d %.2f  %.4f %.4f %.4f %.2f %.2f  %.4f %.4f %.4f %.2f %.2f  %.2f", elapsed, int(forces), car_forces::Pull(), local[12], local[13], local[14], up(local), side(local),
            eyes[12], eyes[13], eyes[14], up(eyes), side(eyes), std::asin(std::clamp(body[9], -1.0f, 1.0f)) * kDegrees);
    }
#endif
}

#ifdef GRID1VR_TEST_HOOKS
void TellLean(bool tell) noexcept { tellLean = tell; }
#endif

} // namespace grid1vr::steady_cockpit
