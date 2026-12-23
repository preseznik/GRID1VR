#pragma once
#include <cmath>
#include <cstring>

// 4x4 matrices as GRID keeps them: 16 floats, row vectors (v * M), a pose's rows are its right, up and
// back axes and its position.
namespace grid1vr::matrix {

inline void Multiply(const float* a, const float* b, float* out) {
    for(int r = 0; r < 4; ++r)
        for(int c = 0; c < 4; ++c) out[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + a[r * 4 + 3] * b[12 + c];
}

inline float Dot(const float* m, int a, int b) { return m[a * 4] * m[b * 4] + m[a * 4 + 1] * m[b * 4 + 1] + m[a * 4 + 2] * m[b * 4 + 2]; }

// Rows 0 to 2 made orthonormal (row 2 kept, then row 1, then row 0), each keeping its direction.
inline void Orthonormalize(float* m) {
    auto scale = [&](int a) {
        const float length = std::sqrt(Dot(m, a, a));
        for(int i = 0; i < 3; ++i) m[a * 4 + i] /= length > 1e-6f ? length : 1;
    };
    auto remove = [&](int a, int b) {
        const float d = Dot(m, a, b);
        for(int i = 0; i < 3; ++i) m[a * 4 + i] -= d * m[b * 4 + i];
    };
    scale(2);
    remove(1, 2);
    scale(1);
    remove(0, 2);
    remove(0, 1);
    scale(0);
}

// The inverse of a pose with orthonormal axes.
inline void InvertRigid(const float* pose, float* out) {
    memset(out, 0, 16 * sizeof(float));
    for(int r = 0; r < 3; ++r)
        for(int c = 0; c < 3; ++c) out[r * 4 + c] = pose[c * 4 + r];
    for(int c = 0; c < 3; ++c) out[12 + c] = -(pose[12] * pose[c * 4] + pose[13] * pose[c * 4 + 1] + pose[14] * pose[c * 4 + 2]);
    out[15] = 1;
}

inline bool Finite(const float* m, int count = 16) {
    for(int i = 0; i < count; ++i)
        if(!std::isfinite(m[i])) return false;
    return true;
}

} // namespace grid1vr::matrix
