#include "view_detail.h"
#include "both_eyes.h"
#include "matrix.h"
#include "scene.h"
#include "stereo.h"
#include <algorithm>
#include <mutex>

// Once a frame, before the main view is drawn, the engine picks what the frame shows: the scene's
// objects against the frustum of the race's camera node, and how detailed each car is. Both eyes draw
// what that left. In 3D the node holds the head's view while it does (stereo.cpp): the game's camera
// turned as the head was in the last frame, wide enough for both eyes and for how far a head turns in
// one frame.
namespace grid1vr::detail {
namespace {

using scene::Read;
constexpr float kPi = 3.14159265f;
constexpr float kMargin = 12 * kPi / 180;

// CarManager::SelectLods ranks the cars by distance, those outside the picture last, and hands out the
// detail levels nearest first, a few cars to each. Both parts work from tables in the game's data, and in
// 3D those tables get other values:
//
// Outside the picture is a car beyond one of three planes of the frustum. Which three is in a small table:
// the near plane and both sides. With the far plane in all three places a car's rank follows from its
// distance alone, whichever way the head turns.
constexpr build::Site kPlaneUse[build::Count] = {{0x9F46F0, "8b 44 24 1c 8b 04 85 dc 00 e5 00 33 db c1 e0 04"}};
constexpr uintptr_t kPlanes[build::Count] = {0xE500DC};
constexpr uint32_t kGamePlanes[3] = {0, 2, 3}, kFarPlane = 1;
// How many cars get a level is in the car manager, for each kind of camera. In the cockpit two cars get
// the opponents' best model, however many are beside you: in 3D it is for every car near enough for it
// (30 m). Only the kinds of camera that give a level by distance: the others would give it to every car.
constexpr build::Site kCountUse[build::Count] = {{0x9F4B97, "8b 8a c4 1c 00 00 8d 04 cd 00 00 00 00 8b b4 82 84 1a 00 00"}};
constexpr unsigned kCounts = 0x1A84, kLevelsPerSet = 8, kSets = 4;
constexpr unsigned kOpponentsBest = 2; // 0 and 1 are the player's car's
constexpr int kEveryCar = 99;          // as the game writes it

uint32_t* planes{};
bool counts = false;
int gameCounts[kSets]{};

// ---- the head's view: written on the render thread, read on the update thread ----
std::mutex headLock;
struct Head {
    float pose[16]{};           // between the eyes, in the game camera's frame
    float upright[16]{};        // the same in an upright one's
    float fov = 0, aspect = 0;  // degrees high, width / height
    float reachX = 0, reachY = 0;
    bool valid = false;
    ULONGLONG tick = 0;
} head;
struct { bool taken = false; float world[16]{}; } stand; // of the update thread

#ifdef GRID1VR_TEST_HOOKS
// Test runs: every two seconds how far each car is and at which level it is shown (0 and 1: the player's,
// 2: the opponents' best), nearest first.
float gameEye[3]{};
void Tell() {
    constexpr unsigned kCount = 0x598, kCars = 0x12A0, kShown = 0x138, kMost = 24;
    static ULONGLONG last = 0;
    const ULONGLONG now = GetTickCount64();
    const BYTE* cars = scene::CarManager();
    if(!cars || now - last < 2000) return;
    last = now;
    std::pair<float, int> shown[kMost];
    unsigned count = 0;
    for(unsigned i = 0, all = (std::min)(Read<unsigned>(cars, kCount), kMost); i < all; ++i) {
        const BYTE* car = Read<const BYTE*>(cars, kCars + i * 4);
        if(!car) continue;
        const float* at = scene::Floats(car, scene::kWorld) + 12;
        shown[count++] = {std::hypot(at[0] - gameEye[0], at[1] - gameEye[1], at[2] - gameEye[2]), Read<int>(car, kShown)};
    }
    std::sort(shown, shown + count);
    char text[400]{};
    int used = 0;
    for(unsigned i = 0; i < count && used < int(sizeof text) - 24; ++i) used += sprintf_s(text + used, sizeof text - used, "%s%.0f m: %d", i ? ", " : "", shown[i].first, shown[i].second);
    Log("detail: cars %s", text);
}
#endif

} // namespace

void OnPrepared() noexcept {
    const bool stereo = GetConfig().carLod && stereo::Recent();
#ifdef GRID1VR_TEST_HOOKS
    __try {
        if(stereo::Recent()) Tell();
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
#endif
    if(planes)
        for(int i = 0; i < 3; ++i) planes[i] = stereo ? kFarPlane : kGamePlanes[i];
    BYTE* cars = counts ? scene::CarManager() : nullptr;
    for(unsigned set = 0; cars && set < kSets; ++set) {
        int& count = *reinterpret_cast<int*>(cars + kCounts + (set * kLevelsPerSet + kOpponentsBest) * 4);
        if(stereo && count != kEveryCar) {
            gameCounts[set] = count;
            count = kEveryCar;
        } else if(!stereo && count == kEveryCar && gameCounts[set]) {
            count = gameCounts[set];
        }
    }
    static bool told = false;
    if(stereo && !told) {
        told = true;
        Log("detail: the cars' detail follows their distance alone, and every car near you has its best model (GRID: %d of them)", gameCounts[1]);
    }
}

void Stand(const float (*place)[16]) noexcept {
    stand.taken = place != nullptr;
    if(place) memcpy(stand.world, *place, sizeof stand.world);
}

bool HeadView(const float (&gameWorld)[16], WideView& view) noexcept {
#ifdef GRID1VR_TEST_HOOKS
    memcpy(gameEye, gameWorld + 12, sizeof gameEye);
#endif
    if(!GetConfig().cullHead && !stand.taken) return false;
    std::lock_guard guard(headLock);
    if(!head.valid) return false;
    matrix::Multiply(stand.taken ? head.upright : head.pose, stand.taken ? stand.world : gameWorld, view.world);
    view.fov = head.fov;
    view.aspect = head.aspect;
    view.reachX = head.reachX;
    view.reachY = head.reachY;
    static bool told = false;
    if(!told) Log("detail: each frame is prepared for the head's view (%.0f degrees high, aspect %.2f)", view.fov, view.aspect);
    told = true;
    return true;
}

void OnStereoFrame(const vr::Eye (&eyes)[2], const float (&level)[16]) noexcept {
    float middle[16], tanX = 0, tanY = 0;
    const auto view = [](const vr::Eye& e) { return OneEye{e.eyePose, e.tanLeft, e.tanRight, e.tanUp, e.tanDown}; };
    Together(view(eyes[0]), view(eyes[1]), middle, tanX, tanY);
    if(tanX <= 0 || tanY <= 0) return;
    const float halfX = (std::min)(std::atan(tanX) + kMargin, 1.45f), halfY = (std::min)(std::atan(tanY) + kMargin, 1.45f);
    std::lock_guard guard(headLock);
    matrix::Multiply(middle, level, head.pose);
    memcpy(head.upright, middle, sizeof head.upright);
    head.fov = 2 * halfY * 180 / kPi;
    head.aspect = std::tan(halfX) / std::tan(halfY);
    head.reachX = tanX;
    head.reachY = tanY;
    head.valid = true;
    head.tick = GetTickCount64();
}

// The next frame most likely has eyes again: the head's view stays for half a second. Given up at once,
// the game's own view would choose the next frame and what is beside you would blink.
void OnMissedFrame() noexcept {
    std::lock_guard guard(headLock);
    if(GetTickCount64() - head.tick > 500) head.valid = false;
}

void OnFlatFrame() noexcept {
    std::lock_guard guard(headLock);
    head.valid = false;
}

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.cullHead) Log("detail: what is drawn follows GRID's own view (GRID1VR_CULL_HEAD=0)");
    if(!config.carLod) return;
    if(build::MatchesAll("detail: the cars' planes", ForBuild(kPlaneUse), 1)) {
        planes = reinterpret_cast<uint32_t*>(*ForBuild(kPlanes));
        if(memcmp(planes, kGamePlanes, sizeof kGamePlanes) != 0) {
            Log("detail: the cars' planes are %u, %u, %u, not as expected; they stay", planes[0], planes[1], planes[2]);
            planes = nullptr;
        }
    }
    counts = build::MatchesAll("detail: the cars' levels", ForBuild(kCountUse), 1);
}

} // namespace grid1vr::detail
