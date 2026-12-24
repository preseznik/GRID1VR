#pragma once
#include "matrix.h"
#include <algorithm>

// How a car's steering wheel turns in GRID, measured on the game's own animation of it, and the same
// wheel turned by any angle. Arithmetic only: tests\native\checks.cpp checks it without the game.
namespace grid1vr::wheel {

constexpr int kSamples = 17; // evenly spread over the steering, -1 to 1; the middle one is 0
constexpr float SteeringOf(int sample) { return sample * 2.0f / (kSamples - 1) - 1; }

struct Turn {
    float axis[3]{};         // the column, in the wheel's own axes; the wheel turns about it as the steering rises
    float rest[16]{};        // the wheel in its column, steering straight ahead
    float angle[kSamples]{}; // radians from there, at each sample
    float error = 0;         // the largest difference between the poses and turns about that axis

    // From the wheel's local matrix at each sample. False when they are not one wheel turning about
    // one axis, the same way all along.
    bool Measure(const float (&poses)[kSamples][16]) noexcept {
        memcpy(rest, poses[kSamples / 2], sizeof rest);
        float turns[kSamples][16], most = 0;
        for(int i = 0; i < kSamples; ++i) {
            if(!matrix::Finite(poses[i])) return false;
            Between(rest, poses[i], turns[i]);
            // A turn by a about an axis: these three are 2 sin a times the axis.
            const float v[3] = {turns[i][6] - turns[i][9], turns[i][8] - turns[i][2], turns[i][1] - turns[i][4]};
            const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if(length <= most) continue;
            most = length;
            for(int k = 0; k < 3; ++k) axis[k] = v[k] / length;
        }
        if(most < 0.1f) return false; // it hardly turns at all
        // From the middle to both ends: a full turn more or less belongs to the pose nearest the one before.
        constexpr float kWhole = 6.28318531f;
        const int middle = kSamples / 2;
        angle[middle] = 0;
        for(const int step : {1, -1})
            for(int i = middle + step; i >= 0 && i < kSamples; i += step) {
                const float a = About(turns[i]);
                angle[i] = a + kWhole * std::round((angle[i - step] - a) / kWhole);
            }
        if(angle[kSamples - 1] < angle[0]) {
            for(float& k : axis) k = -k;
            for(float& a : angle) a = -a;
        }
        error = 0;
        for(int i = 0; i < kSamples; ++i) {
            if(i && angle[i] < angle[i - 1] - 0.01f) return false;
            float turned[16];
            memcpy(turned, poses[i], sizeof turned);
            Put(angle[i], turned);
            for(int k = 0; k < 12; ++k) error = (std::max)(error, std::fabs(turned[k] - poses[i][k]));
        }
        return error < 0.05f && angle[0] < 0 && angle[kSamples - 1] > 0;
    }

    // How far the game turns the wheel to the side it turns less.
    float Lock() const noexcept { return (std::min)(-angle[0], angle[kSamples - 1]); }

    // The steering at which the game shows the wheel turned by `wanted`; -1 or 1 when it never does.
    float SteeringFor(float wanted) const noexcept {
        if(!(wanted > angle[0])) return -1;
        for(int i = 1; i < kSamples; ++i) {
            if(wanted > angle[i]) continue;
            const float step = angle[i] - angle[i - 1];
            return SteeringOf(i - 1) + (step > 1e-6f ? (wanted - angle[i - 1]) / step : 1) * 2.0f / (kSamples - 1);
        }
        return 1;
    }

    // Turns the wheel by `a`: rows 0 to 2 of its local matrix, where it sits stays as it is.
    void Put(float a, float* local) const noexcept {
        const float c = std::cos(a), s = std::sin(a), t = 1 - c, x = axis[0], y = axis[1], z = axis[2];
        const float turn[3][3] = {{t * x * x + c, t * x * y + s * z, t * x * z - s * y},
                                  {t * x * y - s * z, t * y * y + c, t * y * z + s * x},
                                  {t * x * z + s * y, t * y * z - s * x, t * z * z + c}};
        for(int r = 0; r < 3; ++r)
            for(int k = 0; k < 3; ++k) local[r * 4 + k] = turn[r][0] * rest[k] + turn[r][1] * rest[4 + k] + turn[r][2] * rest[8 + k];
    }

    // How far a pose of the wheel is turned; of the angles a whole turn apart, the one next to `nearest`.
    float AngleOf(const float* pose, float nearest) const noexcept {
        constexpr float kWhole = 6.28318531f;
        float turn[16];
        Between(rest, pose, turn);
        const float a = About(turn);
        return a + kWhole * std::round((nearest - a) / kWhole);
    }

private:
    // pose = out * from, of the axes alone.
    static void Between(const float* from, const float* pose, float* out) noexcept {
        float inverse[16];
        matrix::InvertRigid(from, inverse);
        for(int k = 12; k < 15; ++k) inverse[k] = 0;
        float axes[16];
        memcpy(axes, pose, sizeof axes);
        for(int k = 12; k < 15; ++k) axes[k] = 0;
        matrix::Multiply(axes, inverse, out);
    }
    float About(const float* turn) const noexcept {
        const float s = (turn[6] - turn[9]) * axis[0] + (turn[8] - turn[2]) * axis[1] + (turn[1] - turn[4]) * axis[2];
        return std::atan2(s, turn[0] + turn[5] + turn[10] - 1);
    }
};

} // namespace grid1vr::wheel
