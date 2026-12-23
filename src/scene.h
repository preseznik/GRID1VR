#pragma once
#include "common.h"

// GRID's race scene as the renderer reads it: the camera the main view draws with, and the cars.
// The object layouts are the engine's (Codemasters Neon); docs/render-map.md has how each was found.
namespace grid1vr::scene {

// ---- a camera node: row vectors, right-handed, -Z ahead, metres ----
constexpr unsigned kWorld = 0x80;          // rows right, up, back, position
constexpr unsigned kFov = 0xE4;            // vertical field of view, degrees
constexpr unsigned kNear = 0xE8, kFar = 0xEC, kAspect = 0xF0;
constexpr unsigned kProjection = 0x110;    // depth as in OpenGL: [10] -(f+n)/(f-n), [11] -1, [14] -2fn/(f-n)
constexpr unsigned kViewProjection = 0x190; // inverse(world) (+0x150) x projection
constexpr unsigned kStateBegin = 0x80, kStateEnd = 0x1D0; // all of that: what drawing another view changes

inline float* Floats(BYTE* object, unsigned offset) { return reinterpret_cast<float*>(object + offset); }
inline const float* Floats(const BYTE* object, unsigned offset) { return reinterpret_cast<const float*>(object + offset); }

// A camera's state set aside while it stands in for another view.
struct CameraState {
    BYTE bytes[kStateEnd - kStateBegin];
    void Take(const BYTE* camera) { memcpy(bytes, camera + kStateBegin, sizeof bytes); }
    void Put(BYTE* camera) const { memcpy(camera + kStateBegin, bytes, sizeof bytes); }
    float Value(unsigned offset) const { return *reinterpret_cast<const float*>(bytes + offset - kStateBegin); }
};

// The camera a main view draws with; null when it has none or it is not a camera node.
BYTE* CameraOf(const void* view) noexcept;

// ---- the cars ----
// The race's car manager, as its detail selection was last called on (view_detail.cpp).
void SetCarManager(BYTE* manager) noexcept;
BYTE* CarManager() noexcept;

struct Car {
    float world[16];              // rows right, up, forward, position
    float boxMin[3], boxMax[3];   // its body, in its own axes
};
bool PlayerCar(Car& car) noexcept; // false outside a race
// The player car's id, its folder under cars\ ("bmw"), else "". Looked up again about once a second.
const char* PlayerCarId() noexcept;

} // namespace grid1vr::scene
