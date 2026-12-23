#include "scene.h"
#include "matrix.h"
#include <cctype>

namespace grid1vr::scene {
namespace {

// Data addresses, per build (0: not known for it).
constexpr uintptr_t kCameraVtable[build::Count] = {0};

// A main view: its camera plugin, and that plugin's camera node.
constexpr unsigned kViewCameraPlugin = 0x24, kPluginCamera = 0x54;

// The car manager: how many cars, and the cars.
constexpr unsigned kCarCount = 0x38, kCars = 0x690;
// A car: its pose, its body's box, and the list of its resources, whose names tell its folder.
constexpr unsigned kCarWorld = 0x40, kCarBoxMin = 0xC0, kCarBoxMax = 0xD0, kCarResources = 0xE0;
constexpr char kCarFolder[] = "neon:/data/cars/";

BYTE* manager{};
char playerId[16]{};

const BYTE* FirstCar() {
    if(!manager || *reinterpret_cast<const int*>(manager + kCarCount) < 1) return nullptr;
    return *reinterpret_cast<const BYTE* const*>(manager + kCars);
}

void FindId(char (&id)[16]) {
    id[0] = 0;
    __try {
        const BYTE* car = FirstCar();
        const BYTE* list = car ? *reinterpret_cast<const BYTE* const*>(car + kCarResources) : nullptr;
        for(int at = 0; list && at < 0x400 && !id[0]; at += 4) {
            const BYTE* entry = *reinterpret_cast<const BYTE* const*>(list + at);
            if(reinterpret_cast<uintptr_t>(entry) < 0x10000 || IsBadReadPtr(entry, 8)) continue;
            const char* path = *reinterpret_cast<const char* const*>(entry + 4);
            if(reinterpret_cast<uintptr_t>(path) < 0x10000 || IsBadReadPtr(path, 32) || strncmp(path, kCarFolder, sizeof kCarFolder - 1) != 0) continue;
            const char* name = path + sizeof kCarFolder - 1;
            size_t length = 0;
            while(length < sizeof id - 1 && (isalnum(static_cast<unsigned char>(name[length])) || name[length] == '_')) ++length;
            if(length > 0 && (name[length] == 0 || name[length] == '/')) {
                memcpy(id, name, length);
                id[length] = 0;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        id[0] = 0;
    }
}

} // namespace

BYTE* CameraOf(const void* view) noexcept {
    const uintptr_t* vtable = ForBuild(kCameraVtable);
    if(!view || !vtable || !*vtable) return nullptr;
    __try {
        const BYTE* plugin = *reinterpret_cast<const BYTE* const*>(static_cast<const BYTE*>(view) + kViewCameraPlugin);
        BYTE* node = plugin ? *reinterpret_cast<BYTE* const*>(plugin + kPluginCamera) : nullptr;
        return node && *reinterpret_cast<const uintptr_t*>(node) == *vtable ? node : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void SetCarManager(BYTE* now) noexcept { manager = now; }
BYTE* CarManager() noexcept { return manager; }

bool PlayerCar(Car& car) noexcept {
    __try {
        const BYTE* first = FirstCar();
        if(!first) return false;
        memcpy(car.world, first + kCarWorld, sizeof car.world);
        memcpy(car.boxMin, first + kCarBoxMin, sizeof car.boxMin);
        memcpy(car.boxMax, first + kCarBoxMax, sizeof car.boxMax);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return matrix::Finite(car.world);
}

const char* PlayerCarId() noexcept {
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if(now >= next) {
        next = now + 1000;
        char id[16];
        FindId(id);
        if(strcmp(id, playerId) != 0) {
            Log("player car: %s", id[0] ? id : "(none)");
            strcpy_s(playerId, id);
        }
    }
    return playerId;
}

} // namespace grid1vr::scene
