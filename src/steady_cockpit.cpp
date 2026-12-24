#include "steady_cockpit.h"
#include "matrix.h"
#include <algorithm>

namespace grid1vr::steady_cockpit {
namespace {

constexpr float kDegrees = 57.2957795f;
constexpr float kJump = 0.3f;         // metres away from the average: another camera
constexpr float kTurnCosine = 0.866f; // 30 degrees, likewise
constexpr double kSeconds = 1.0;      // the average's time constant
// Between two cameras on the car (bumper, bonnet) the game's own glides over. It has got there when it is
// slower than this, in metres and degrees a second; the eyes do not wait longer for it than kLongest.
constexpr double kStill = 1.3, kStillTurn = 90, kLongest = 0.6;

constexpr float kNone[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

float smooth[16]{}; // the camera in the car's axes
float level[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; // the axes of one that looks level from there, in its own
float before[16]{}; // the game's own in the last frame
bool have = false, moving = false;
LARGE_INTEGER last{}, moved{};

float Distance(const float* a, const float* b) {
    const float d[3] = {a[12] - b[12], a[13] - b[13], a[14] - b[14]};
    return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}
float Angle(const float* a, const float* b) { // between the back axes, degrees
    const float cosine = a[8] * b[8] + a[9] * b[9] + a[10] * b[10];
    return std::acos((std::max)(-1.0f, (std::min)(1.0f, cosine))) * kDegrees;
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

void Apply(const scene::Car& car, float (&world)[16], bool held) noexcept {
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
        memcpy(smooth, local, sizeof smooth);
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
            memcpy(smooth, local, sizeof smooth);
            moving = false;
        }
    } else {
        const float share = float(1 - std::exp(-elapsed / kSeconds));
        for(int i = 0; i < 15; ++i)
            if(i % 4 != 3) smooth[i] += (local[i] - smooth[i]) * share;
        matrix::Orthonormalize(smooth);
    }
    memcpy(before, local, sizeof before);
    if(!moving && !held && GetConfig().steadyCockpit) Report(local);

    float pose[16], turned[16];
    if(GetConfig().steadyCockpit) matrix::Multiply(smooth, body, pose);
    else memcpy(pose, world, sizeof pose);
    SetLevel();
    matrix::Multiply(level, pose, turned);
    for(int i = 0; i < 15; ++i)
        if(i % 4 != 3) world[i] = turned[i]; // the fourth column stays the game's
}

} // namespace grid1vr::steady_cockpit
