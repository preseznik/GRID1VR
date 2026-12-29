#pragma once
#include <algorithm>
#include <cmath>

// Whether the player's car brakes, speeds up or corners at the moment. GRID's camera leans in the car for as long as
// it does, so where that camera rests can only be told while it does not (steady_cockpit.h).
namespace grid1vr::car_forces {

enum class Forces {
    Unknown, // no race, or a replay: GRID does not tell
    None,    // the car stands or rolls along evenly, and has done so for long enough that the camera is back
    Some,
};

// From the car's velocity, frame by frame of the game's own time.
class Meter {
public:
    // Metres a second along the ground, and the seconds since the last one.
    void Add(double x, double z, double seconds) {
        if(!have) {
            slowX = x;
            slowZ = z;
            have = true;
        }
        // The velocity of about kBlur ago; how far it is from the one now tells the acceleration without the jitter of a frame.
        const double share = 1 - std::exp(-seconds / kBlur);
        pull = std::hypot(x - slowX, z - slowZ) / kBlur;
        slowX += (x - slowX) * share;
        slowZ += (z - slowZ) * share;
        calm = pull < kLeast ? (std::min)(calm + seconds, kBack) : 0;
    }
    bool Calm() const { return calm >= kBack; }
    double Pull() const { return pull; } // metres a second squared, about

private:
    static constexpr double kBlur = 0.15, kLeast = 1.5; // a car brakes with 10 and more
    static constexpr double kBack = 0.8;                // seconds that GRID's camera takes to come back
    double slowX = 0, slowZ = 0, pull = 0, calm = 0;
    bool have = false;
};

// At game code ready.
void Install() noexcept;
Forces Now() noexcept;
#ifdef GRID1VR_TEST_HOOKS
float Pull() noexcept; // metres a second squared
#endif

} // namespace grid1vr::car_forces
