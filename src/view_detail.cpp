#include "view_detail.h"
#include "hook_site.h"
#include "matrix.h"
#include "scene.h"
#include "stereo.h"
#include <algorithm>

// Once a frame, before the main view is drawn, the engine picks what the frame shows: the scene's
// objects against the frustum of the race's camera, then a walk of the scene for the main pass in which
// the cars, the people and some trackside objects test their own bounds. Both eyes draw what that left.
// In 3D these steps get the head's view: the game camera turned as the head was in the last frame, wide
// enough for both eyes and for how far a head turns in one frame.
namespace grid1vr::detail {
namespace {

using scene::Floats;
constexpr float kPi = 3.14159265f;
constexpr float kMargin = 12 * kPi / 180;

// The frusta the scene's objects are chosen with, thiscall(scene, pass, out).
constexpr int kCullFunctions = 3;
constexpr build::Site kCullFrustum[kCullFunctions][build::Count] = {{{0, ""}}, {{0, ""}}, {{0, ""}}};
// The walk of the scene for a pass, thiscall(pass, scene, callback): copies the camera's view x
// projection into the pass and visits the scene's nodes.
constexpr build::Site kPassWalk[build::Count] = {{0, ""}};
// CarModel's own view test, thiscall(model, scene, pass): hides the car's model for the pass.
constexpr build::Site kCarViewTest[build::Count] = {{0, ""}};
// InCarCharacterModelNode's visit in a pass, thiscall(node, a, pass): draws the character when it is
// turned on and inside the pass's frustum.
constexpr build::Site kCharacterVisit[build::Count] = {{0, ""}};
// CarManager::SelectLods(viewProjection, fov, far, a, b), thiscall: ranks the cars by distance, those
// outside the frustum last, and hands out the detail levels, a few cars each, nearest first.
constexpr build::Site kSelectLods[build::Count] = {{0, ""}};
// CarManager::ApplyLods, thiscall: gives each car the level chosen for it.
constexpr build::Site kApplyLods[build::Count] = {{0, ""}};
// InCarCharacters' choice of detail, thiscall(characters, view), and a character's change of level,
// thiscall(node, level).
constexpr build::Site kCharacterLods[build::Count] = {{0, ""}};
constexpr build::Site kCharacterSetLevel[build::Count] = {{0, ""}};

// A pass: its camera node, what it is for, and the frustum (view x projection) nodes test against.
constexpr unsigned kPassCamera = 0x24, kPassKind = 0x28, kPassFrustum = 0x30;
constexpr int kMainPass = 0x400;
// The car manager: how many cars, the cars, where the camera is, the level chosen for each.
constexpr unsigned kCarCount = 0x38, kCars = 0x690, kCameraAt = 0xA90, kLevels = 0xAA4;
constexpr int kMostCars = 11;
// A car: its position, its coarsest and its best level.
constexpr unsigned kCarAt = 0x70, kCarWorst = 0x1E0, kCarBest = 0x1E4;
// The in-car characters: their list (begin, end) and the player's driver; an entry's node and level; a
// node's switch, position, models per level and level.
constexpr unsigned kCharacters = 0xC8, kDriver = 0xF4, kEntryNode = 0x14, kEntryLevel = 0x28;
constexpr unsigned kNodeOn = 0x3E, kNodeAt = 0xB0, kNodeModels = 0x140, kNodeLevel = 0x154;
constexpr int kNodeLevels = 5;
// Nearby cars and people keep their best model: from this close, until they are this far again (metres).
constexpr float kNearIn = 30, kNearOut = 40;

using CullFn = uint32_t(__fastcall*)(void* scene, void* edx, BYTE* pass, void* out);
using PassWalkFn = uint32_t(__fastcall*)(BYTE* pass, void* edx, void* scene, void* callback);
using VisitFn = uint32_t(__fastcall*)(BYTE* node, void* edx, void* a, BYTE* pass);
using SelectLodsFn = uint32_t(__fastcall*)(BYTE* manager, void* edx, const float* viewProjection, float fov, float farPlane, uint32_t a, uint32_t b);
using ApplyLodsFn = void(__fastcall*)(BYTE* manager, void* edx);
using CharacterLodsFn = uint32_t(__fastcall*)(BYTE* characters, void* edx, void* view);
using SetLevelFn = void(__fastcall*)(BYTE* node, void* edx, int level);
CullFn realCull[kCullFunctions]{};
PassWalkFn realPassWalk{};
VisitFn realCarViewTest{}, realCharacterVisit{};
SelectLodsFn realSelectLods{};
ApplyLodsFn realApplyLods{};
CharacterLodsFn realCharacterLods{};
SetLevelFn setCharacterLevel{};

template <class T> T Read(const BYTE* object, unsigned offset) { return *reinterpret_cast<const T*>(object + offset); }

// Sixteen floats of the game's, replaced while this is in scope.
class Replaced {
public:
    Replaced(float* place, const float* with) : at(place) {
        memcpy(was, at, sizeof was);
        memcpy(at, with, sizeof was);
    }
    ~Replaced() { memcpy(at, was, sizeof was); }
    Replaced(const Replaced&) = delete;
    Replaced& operator=(const Replaced&) = delete;

private:
    float* at;
    float was[16];
};

// ---- the head's view ----
BYTE* raceCamera{};             // the camera of the last frame drawn per eye
float headPose[16]{};           // the head, between the eyes, in that camera's frame
float headFov = 0, headAspect = 0;
volatile bool headValid = false; // set after the eye passes, read when the next frame is prepared
ULONGLONG headTick = 0;
// Its view x projection, as the scene's objects were last chosen with it.
alignas(16) float headViewProjection[16]{};
const BYTE* usedCamera{};
ULONGLONG usedTick = 0;

// A pass whose nodes are to be tested against the head's view: the race's main pass, in 3D.
bool ForHead(const BYTE* pass) {
    if(!pass || !usedCamera || Read<const BYTE*>(pass, kPassCamera) != usedCamera || Read<int>(pass, kPassKind) != kMainPass) return false;
    return GetTickCount64() - usedTick <= 500 && stereo::Recent();
}

// The race's camera when `pass` is its main pass. Its reflections are chosen in a pass of their own,
// with the game's view.
BYTE* RaceCamera(const BYTE* pass) {
    __try {
        BYTE* camera = Read<int>(pass, kPassKind) == kMainPass ? Read<BYTE*>(pass, kPassCamera) : nullptr;
        return camera == raceCamera ? camera : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

template <int N> uint32_t __fastcall HookCull(void* scene, void*, BYTE* pass, void* out) {
    BYTE* camera = headValid && !stereo::Drawing() && stereo::ViewIsStereo() ? RaceCamera(pass) : nullptr;
    if(!camera) return realCull[N](scene, nullptr, pass, out);
    scene::CameraState game;
    game.Take(camera);
    float world[16];
    matrix::Multiply(headPose, Floats(camera, scene::kWorld), world);
    memcpy(camera + scene::kWorld, world, sizeof world);
    *Floats(camera, scene::kFov) = headFov;
    *Floats(camera, scene::kAspect) = headAspect;
    stereo::UpdateCamera(camera);
    memcpy(headViewProjection, camera + scene::kViewProjection, sizeof headViewProjection);
    usedCamera = camera;
    usedTick = GetTickCount64();
    const uint32_t result = realCull[N](scene, nullptr, pass, out);
    game.Put(camera);
    static bool told = false;
    if(!told) Log("detail: the scene's objects are chosen for the head's view (%.0f degrees high, aspect %.2f)", headFov, headAspect);
    told = true;
    return result;
}

// The projection in the pass stays the game's: how large things are on screen, and the detail that
// follows from it.
uint32_t __fastcall HookPassWalk(BYTE* pass, void*, void* scene, void* callback) {
    if(stereo::Drawing() || !ForHead(pass)) return realPassWalk(pass, nullptr, scene, callback);
    static bool told = false;
    if(!told) Log("detail: the main pass walks the scene with the head's view");
    told = true;
    const Replaced view(Floats(Read<BYTE*>(pass, kPassCamera), scene::kViewProjection), headViewProjection);
    return realPassWalk(pass, nullptr, scene, callback);
}

uint32_t __fastcall HookCarViewTest(BYTE* model, void*, void* scene, BYTE* pass) {
    if(!ForHead(pass)) return realCarViewTest(model, nullptr, scene, pass);
    static bool told = false;
    if(!told) Log("detail: cars are shown or hidden for the head's view");
    told = true;
    const Replaced view(Floats(pass, kPassFrustum), headViewProjection);
    return realCarViewTest(model, nullptr, scene, pass);
}

// ---- the people in the cars ----
const BYTE* driverNode{}; // the player's own driver

uint32_t __fastcall HookCharacterVisit(BYTE* node, void*, void* a, BYTE* pass) {
    if(node == driverNode && node && GetConfig().hideDriver && stereo::Recent()) {
        // As the game turns the driver off in its own views without one, for this visit only.
        BYTE& on = node[kNodeOn];
        const BYTE was = on;
        on = 0;
        const uint32_t result = realCharacterVisit(node, nullptr, a, pass);
        on = was;
        static bool told = false;
        if(!told) Log("detail: your driver is hidden");
        told = true;
        return result;
    }
    if(!ForHead(pass)) return realCharacterVisit(node, nullptr, a, pass);
    const Replaced view(Floats(pass, kPassFrustum), headViewProjection);
    return realCharacterVisit(node, nullptr, a, pass);
}

float SquaredDistance(const float* a, const float* b) {
    const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2]; // NaN compares as not near
}
// `slot` remembers which object was near, so one on the edge does not flicker between two models.
bool Near(const BYTE*& slot, const BYTE* object, const float* at, const float* camera) {
    const float range = slot == object ? kNearOut : kNearIn;
    const bool stays = SquaredDistance(at, camera) <= range * range;
    slot = stays ? object : nullptr;
    return stays;
}

uint32_t __fastcall HookCharacterLods(BYTE* characters, void*, void* view) {
    const uint32_t result = realCharacterLods(characters, nullptr, view);
    const BYTE* driver = Read<const BYTE*>(characters, kDriver);
    driverNode = driver ? Read<const BYTE*>(driver, kEntryNode) : nullptr;
    BYTE** begin = Read<BYTE**>(characters, kCharacters);
    BYTE** end = Read<BYTE**>(characters, kCharacters + 4);
    static const BYTE* close[64]{};
    if(!GetConfig().carLod || !setCharacterLevel || !stereo::Recent() || !begin || end < begin || size_t(end - begin) > _countof(close)) return result;
    const BYTE* cars = scene::CarManager();
    for(int i = 0; begin + i < end; ++i) {
        BYTE* entry = begin[i];
        BYTE* node = entry ? Read<BYTE*>(entry, kEntryNode) : nullptr;
        if(!node || (entry != driver && !(cars && Near(close[i], entry, Floats(node, kNodeAt), Floats(cars, kCameraAt))))) continue;
        int best = 0;
        while(best < kNodeLevels && !Read<const void*>(node, kNodeModels + best * 4)) ++best;
        if(best == kNodeLevels || Read<int>(node, kNodeLevel) == best) continue;
        setCharacterLevel(node, nullptr, best);
        *reinterpret_cast<int*>(entry + kEntryLevel) = best;
        static bool told = false;
        if(!told) Log("detail: your driver, and people within %.0f m, keep their best model", kNearIn);
        told = true;
    }
    return result;
}

// ---- the cars' detail ----
uint32_t __fastcall HookSelectLods(BYTE* manager, void*, const float* viewProjection, float fov, float farPlane, uint32_t a, uint32_t b) {
    scene::SetCarManager(manager);
    if(!GetConfig().carLod || !viewProjection || !stereo::Recent()) return realSelectLods(manager, nullptr, viewProjection, fov, farPlane, a, b);
    // An orthographic box 200 km wide around the world's origin, its depth against world z as in the
    // game's own matrices: every car is inside it, so its detail follows from its distance alone,
    // whichever way the head turns.
    constexpr float kScale = 1e-5f; // 1 / 100 km
    alignas(16) static const float box[16] = {kScale, 0, 0, 0, 0, kScale, 0, 0, 0, 0, -0.5f * kScale, 0, 0, 0, 0.5f, 1};
    static bool told = false;
    if(!told) Log("detail: the cars' detail follows their distance alone");
    told = true;
    return realSelectLods(manager, nullptr, box, fov, farPlane, a, b);
}

void __fastcall HookApplyLods(BYTE* manager, void*) {
    if(GetConfig().carLod && stereo::Recent()) {
        static const BYTE* close[kMostCars]{};
        const int count = (std::min)(Read<int>(manager, kCarCount), kMostCars);
        for(int i = 0; i < count; ++i) {
            const BYTE* car = Read<const BYTE*>(manager, kCars + i * 4);
            if(!car || !Near(close[i], car, Floats(car, kCarAt), Floats(manager, kCameraAt))) continue;
            const int best = Read<int>(car, kCarBest), worst = Read<int>(car, kCarWorst);
            int& level = *reinterpret_cast<int*>(manager + kLevels + i * 4);
            if(best < 0 || level <= best || level > worst) continue;
            level = best;
            static bool told = false;
            if(!told) Log("detail: cars within %.0f m keep their best model", kNearIn);
            told = true;
        }
    }
    realApplyLods(manager, nullptr);
}

} // namespace

void OnStereoFrame(BYTE* camera, const vr::Eye (&eyes)[2]) noexcept {
    if(!GetConfig().cullHead) return;
    float tanX = 0, tanY = 0;
    for(const vr::Eye& e : eyes) {
        tanX = (std::max)({tanX, std::fabs(e.tanLeft), std::fabs(e.tanRight)});
        tanY = (std::max)({tanY, std::fabs(e.tanUp), std::fabs(e.tanDown)});
    }
    if(tanX <= 0 || tanY <= 0) return;
    const float halfX = (std::min)(std::atan(tanX) + kMargin, 1.45f), halfY = (std::min)(std::atan(tanY) + kMargin, 1.45f);
    memcpy(headPose, eyes[0].eyePose, sizeof headPose);
    for(int i = 12; i < 15; ++i) headPose[i] = (eyes[0].eyePose[i] + eyes[1].eyePose[i]) / 2;
    headFov = 2 * halfY * 180 / kPi;
    headAspect = std::tan(halfX) / std::tan(halfY);
    raceCamera = camera;
    headValid = true;
    headTick = GetTickCount64();
}

// The next frame most likely has eyes again: the head's view stays for half a second. Given up at once,
// the game's own view would choose the next frame and the cars beside you would blink.
void OnMissedFrame() noexcept {
    if(GetTickCount64() - headTick > 500) headValid = false;
}

void OnFlatFrame() noexcept { headValid = false; }

void Install() noexcept {
    const Config& config = GetConfig();
    // Always: this is how the cars are found (scene.h), and with them whether the camera is in one.
    if(!HookSite(ForBuild(kSelectLods), "detail: CarManager::SelectLods", reinterpret_cast<void*>(&HookSelectLods), &realSelectLods)) realSelectLods = nullptr;
    if(config.carLod && realSelectLods && !HookSite(ForBuild(kApplyLods), "detail: CarManager::ApplyLods", reinterpret_cast<void*>(&HookApplyLods), &realApplyLods)) realApplyLods = nullptr;
    if(const build::Site* site = ForBuild(kCharacterSetLevel); site && build::Matches(*site)) setCharacterLevel = reinterpret_cast<SetLevelFn>(site->at);
    if(!HookSite(ForBuild(kCharacterLods), "detail: InCarCharacters' detail", reinterpret_cast<void*>(&HookCharacterLods), &realCharacterLods)) realCharacterLods = nullptr;
    if(!HookSite(ForBuild(kCharacterVisit), "detail: InCarCharacterModelNode's visit", reinterpret_cast<void*>(&HookCharacterVisit), &realCharacterVisit)) realCharacterVisit = nullptr;
    if(!config.cullHead) {
        Log("detail: what is drawn follows GRID's own view (GRID1VR_CULL_HEAD=0)");
        return;
    }
    if(!HookSite(ForBuild(kPassWalk), "detail: the pass's walk", reinterpret_cast<void*>(&HookPassWalk), &realPassWalk)) realPassWalk = nullptr;
    if(!HookSite(ForBuild(kCarViewTest), "detail: CarModel's view test", reinterpret_cast<void*>(&HookCarViewTest), &realCarViewTest)) realCarViewTest = nullptr;
    if(!HookSite(ForBuild(kCullFrustum[0]), "detail: scene frustum 1", reinterpret_cast<void*>(&HookCull<0>), &realCull[0])) realCull[0] = nullptr;
    if(!HookSite(ForBuild(kCullFrustum[1]), "detail: scene frustum 2", reinterpret_cast<void*>(&HookCull<1>), &realCull[1])) realCull[1] = nullptr;
    if(!HookSite(ForBuild(kCullFrustum[2]), "detail: scene frustum 3", reinterpret_cast<void*>(&HookCull<2>), &realCull[2])) realCull[2] = nullptr;
}

} // namespace grid1vr::detail
