#include "scene.h"
#include "matrix.h"

namespace grid1vr::scene {
namespace {

// Data addresses, per build: the camera node's table of functions, and VehicleManagerPlugin with the car
// manager.
constexpr uintptr_t kCameraVtable[build::Count] = {0xD46AF8};
constexpr Plugin kCarPlugin[build::Count] = {{0xE3B058, 0xCF29F8, 0x7C}};

// A car: its pose this frame and its body's box; the car manager: whether the player's body is drawn.
constexpr unsigned kCarWorld = 0x90, kCarBoxMin = 0xD0, kCarBoxMax = 0xE0;
constexpr unsigned kPlayerBodyShown = 0x1CD4;

const BYTE* FirstPlayerCar(const BYTE* cars) {
    const int count = Read<int>(cars, kCarCount);
    if(count < 1 || count > kMostCars) return nullptr;
    for(int i = 0; i < count; ++i)
        if(cars[kPlayerFlags + i]) return Read<const BYTE*>(cars, kCars + i * 4);
    return nullptr;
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

bool PlayerCar(Car& car) noexcept {
    __try {
        const BYTE* cars = CarManager();
        const BYTE* player = cars ? FirstPlayerCar(cars) : nullptr;
        if(!player) return false;
        memcpy(car.world, player + kCarWorld, sizeof car.world);
        memcpy(car.boxMin, player + kCarBoxMin, sizeof car.boxMin);
        memcpy(car.boxMax, player + kCarBoxMax, sizeof car.boxMax);
        car.bodyShown = cars[kPlayerBodyShown] != 0;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return matrix::Finite(car.world);
}

} // namespace grid1vr::scene
