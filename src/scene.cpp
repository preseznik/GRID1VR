#include "scene.h"
#include "matrix.h"
#include <algorithm>

namespace grid1vr::scene {
namespace {

// Data addresses, per build: the camera node's table of functions, and VehicleManagerPlugin with the car
// manager.
constexpr uintptr_t kCameraVtable[build::Count] = {0xD46AF8};
constexpr Plugin kCarPlugin[build::Count] = {{0xE3B058, 0xCF29F8, 0x7C}};

// A car: its pose this frame and its body's box; the car manager: whether the player's body is drawn.
constexpr unsigned kCarWorld = 0x90, kCarBoxMin = 0xD0, kCarBoxMax = 0xE0;
constexpr unsigned kPlayerBodyShown = 0x1CD4;
// Which of its cars the camera shown is on or looks at, -1 none: where GRID puts it in every frame, before it
// prepares the main view.
constexpr build::Site kPutShownCar[build::Count] = {{0x6082F3, "89 b1 a8 1e 00 00"}};
constexpr unsigned kShownCar = 0x1EA8;

const BYTE* FirstPlayerCar(const BYTE* cars) {
    const int count = Read<int>(cars, kCarCount);
    if(count < 1 || count > kMostCars) return nullptr;
    for(int i = 0; i < count; ++i)
        if(cars[kPlayerFlags + i]) return Read<const BYTE*>(cars, kCars + i * 4);
    return nullptr;
}

const BYTE* CarShown(const BYTE* cars) {
    static const bool known = GetHost().supported && build::MatchesAll("scene: the car a camera is on", ForBuild(kPutShownCar), 1);
    const int count = Read<int>(cars, kCarCount), which = known ? Read<int>(cars, kShownCar) : -1;
    return which >= 0 && which < count && count <= kMostCars ? Read<const BYTE*>(cars, kCars + which * 4) : nullptr;
}

bool Get(Car& car, const BYTE* (*which)(const BYTE* cars)) {
    __try {
        const BYTE* cars = CarManager();
        const BYTE* from = cars ? which(cars) : nullptr;
        if(!from) return false;
        memcpy(car.world, from + kCarWorld, sizeof car.world);
        memcpy(car.boxMin, from + kCarBoxMin, sizeof car.boxMin);
        memcpy(car.boxMax, from + kCarBoxMax, sizeof car.boxMax);
        car.bodyShown = cars[kPlayerBodyShown] != 0;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return matrix::Finite(car.world);
}

} // namespace

void ToWorld(const BYTE* view, const Pose& pose, float (&world)[16]) noexcept {
    const float side = view[kViewUpright] ? -1.0f : 1.0f;
    for(int i = 0; i < 3; ++i) {
        world[i] = side * pose.left[i];
        world[4 + i] = pose.up[i];
        world[8 + i] = -pose.forward[i];
        world[12 + i] = pose.position[i];
    }
    world[3] = world[7] = world[11] = 0;
    world[15] = 1;
}

void Place(const BYTE* view, const float (&world)[16], Pose& pose) noexcept {
    const float side = view[kViewUpright] ? -1.0f : 1.0f;
    for(int i = 0; i < 3; ++i) {
        pose.left[i] = side * world[i];
        pose.up[i] = world[4 + i];
        pose.forward[i] = -world[8 + i];
        pose.position[i] = world[12 + i];
    }
}

void Projection(float fov, float aspect, float nearPlane, float farPlane, float (&out)[16]) noexcept {
    const float height = 1 / std::tan(fov * 0.5f * 3.14159265f / 180), depth = 1 / (nearPlane - farPlane);
    memset(out, 0, sizeof out);
    out[0] = height / aspect;
    out[5] = height;
    out[10] = (nearPlane + farPlane) * depth;
    out[11] = -1;
    out[14] = 2 * nearPlane * farPlane * depth;
}

BYTE* CameraOf(const BYTE* view) noexcept {
    const uintptr_t* vtable = ForBuild(kCameraVtable);
    if(!view || !vtable) return nullptr;
    __try {
        BYTE* node = Read<BYTE*>(view, kViewCamera);
        return node && Read<uintptr_t>(node, 0) == *vtable ? node : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

BYTE* Held(const Plugin* plugin) noexcept {
    if(!plugin) return nullptr;
    const BYTE* object = reinterpret_cast<const BYTE*>(plugin->object);
    return Read<uintptr_t>(object, 0) == plugin->vtable ? Read<BYTE*>(object, plugin->holds) : nullptr;
}

BYTE* CarManager() noexcept { return Held(ForBuild(kCarPlugin)); }

bool PlayerCar(Car& car) noexcept { return Get(car, &FirstPlayerCar); }
bool ShownCar(Car& car) noexcept { return Get(car, &CarShown); }

#ifdef GRID1VR_TEST_HOOKS
float NearestCar(const float* to) noexcept {
    float nearest = 1e9f;
    __try {
        const BYTE* cars = CarManager();
        const int count = cars ? Read<int>(cars, kCarCount) : 0;
        for(int i = 0; i < count && i < kMostCars; ++i) {
            const float* at = reinterpret_cast<const float*>(Read<const BYTE*>(cars, kCars + i * 4) + kCarWorld) + 12;
            nearest = (std::min)(nearest, std::hypot(at[0] - to[0], at[1] - to[1], at[2] - to[2]));
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return nearest;
}
#endif

} // namespace grid1vr::scene
