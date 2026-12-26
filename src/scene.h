#pragma once
#include "common.h"

// GRID's race scene as the renderer reads it: the pose the game gives its camera, the camera node the
// main view draws with, and the cars. The layouts are the engine's (Codemasters Neon); docs/render-map.md
// has how each was found.
namespace grid1vr::scene {

inline float* Floats(BYTE* object, unsigned offset) { return reinterpret_cast<float*>(object + offset); }
inline const float* Floats(const BYTE* object, unsigned offset) { return reinterpret_cast<const float*>(object + offset); }
template <class T> T Read(const BYTE* object, unsigned offset) { return *reinterpret_cast<const T*>(object + offset); }

// ---- the engine's plugins: static objects, told by their table of functions ----
struct Plugin {
    uintptr_t object, vtable;
    unsigned holds; // where the object it is there for is
};
BYTE* Held(const Plugin* plugin) noexcept; // null when it is not there

// ---- where the game puts a camera ----
struct alignas(16) Pose {
    BYTE unknown[0x10];
    float up[4], left[4], forward[4], position[4]; // metres; the fourth values are not used
    float fov;                                     // vertical field of view, radians
    float nearPlane, farPlane;
    BYTE rest[4];
};
static_assert(sizeof(Pose) == 0x60);

// The camera node's world for a pose of `view`: rows right, up, back, position.
void ToWorld(const BYTE* view, const Pose& pose, float (&world)[16]) noexcept;
// A pose at `world`; everything else in it stays as it is.
void Place(const BYTE* view, const float (&world)[16], Pose& pose) noexcept;

// ---- a camera node: row vectors, right-handed, -Z ahead, metres ----
constexpr unsigned kLocal = 0x50, kWorld = 0x90; // the same: the race's camera has no parent
constexpr unsigned kFov = 0xF4;                  // vertical field of view, degrees
constexpr unsigned kNear = 0xF8, kFar = 0xFC, kAspect = 0x100;
constexpr unsigned kProjection = 0x120;          // depth as in OpenGL: [10] -(f+n)/(f-n), [11] -1, [14] -2fn/(f-n)
constexpr unsigned kView = 0x160;                // inverse(world)
constexpr unsigned kViewProjection = 0x1A0;
constexpr unsigned kStateBegin = 0x50, kStateEnd = 0x1E0; // all of that: what drawing another view changes

// A camera's state set aside while it stands in for another view.
struct CameraState {
    BYTE bytes[kStateEnd - kStateBegin];
    void Take(const BYTE* camera) { memcpy(bytes, camera + kStateBegin, sizeof bytes); }
    void Put(BYTE* camera) const { memcpy(camera + kStateBegin, bytes, sizeof bytes); }
};

// The projection of a view `fov` degrees high, as the game makes it.
void Projection(float fov, float aspect, float nearPlane, float farPlane, float (&out)[16]) noexcept;
// What is nearer than this is cut away in it. GRID's depth runs from -1 as in OpenGL, and Direct3D only keeps
// what is above 0: that begins twice as far away as the near plane.
inline float CutAt(float nearPlane, float farPlane) { return 2 * nearPlane * farPlane / (nearPlane + farPlane); }
inline float NearFor(float cutAt, float farPlane) { return cutAt * farPlane / (2 * farPlane - cutAt); } // the other way

// ---- the main view ----
constexpr unsigned kViewUpright = 0x10; // byte; 0: the picture is mirrored
constexpr unsigned kViewNear = 0x40;    // the near plane its camera gets
constexpr unsigned kViewCamera = 0x380;

// The camera node a main view draws with; null when it has none or it is not a camera node.
BYTE* CameraOf(const BYTE* view) noexcept;

// ---- the cars ----
constexpr int kMostCars = 20;
constexpr unsigned kCarCount = 0x598, kPlayerFlags = 0x128C, kCars = 0x12A0; // in the car manager

// The engine's car manager; it has no cars outside a race. Null when it is not there.
BYTE* CarManager() noexcept;

struct Car {
    float world[16];              // three rows of axes, then its position
    float boxMin[3], boxMax[3];   // its body, in those axes
    bool bodyShown;               // false: the game leaves the body out, as it does for its cameras inside
};
bool PlayerCar(Car& car) noexcept; // false outside a race
// The car that the camera shown is on or looks at, in a replay the one it follows. False when there is none.
bool ShownCar(Car& car) noexcept;
#ifdef GRID1VR_TEST_HOOKS
float NearestCar(const float* to) noexcept; // how far the nearest of all cars is from there, in metres
#endif

} // namespace grid1vr::scene
