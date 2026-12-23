#include "steady_cockpit.h"
#include "matrix.h"
#include <algorithm>

namespace grid1vr::steady_cockpit {
namespace {

constexpr float kDegrees = 57.2957795f;
constexpr float kJump = 0.3f;        // metres in the car from one frame to the next: another camera, taken as it is
constexpr float kTurnCosine = 0.866f; // 30 degrees, likewise
constexpr double kSeconds = 1.0;     // the average's time constant

float smooth[16]{}; // the camera in the car's axes
bool have = false;
LARGE_INTEGER last{};

float Distance(const float* a, const float* b) {
    const float d[3] = {a[12] - b[12], a[13] - b[13], a[14] - b[14]};
    return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}
float Angle(const float* a, const float* b) { // between the back axes, degrees
    const float cosine = a[8] * b[8] + a[9] * b[9] + a[10] * b[10];
    return std::acos((std::max)(-1.0f, (std::min)(1.0f, cosine))) * kDegrees;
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

void Reset() noexcept { have = false; }

void Apply(const scene::Car& car, float (&world)[16]) noexcept {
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
    if(!have || elapsed > 0.5 || Distance(local, smooth) > kJump || cosine < kTurnCosine) {
        static unsigned jumps = 0;
        static bool told = false;
        if(have && elapsed <= 0.5 && jumps++ < 10) Log("steady camera: another place in the car (%.2f m, %.0f degrees)", Distance(local, smooth), Angle(local, smooth));
        if(!told) Log("steady camera: on (GRID1VR_STEADY_COCKPIT=0 turns it off)");
        told = true;
        memcpy(smooth, local, sizeof smooth);
        have = true;
    } else {
        const float share = float(1 - std::exp(-elapsed / kSeconds));
        for(int i = 0; i < 15; ++i)
            if(i % 4 != 3) smooth[i] += (local[i] - smooth[i]) * share;
        matrix::Orthonormalize(smooth);
    }
    Report(local);

    float steady[16];
    matrix::Multiply(smooth, body, steady);
    for(int i = 0; i < 15; ++i)
        if(i % 4 != 3) world[i] = steady[i]; // the fourth column stays the game's
}

} // namespace grid1vr::steady_cockpit
