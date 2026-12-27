#include "front_end.h"
#include "matrix.h"
#include "replay_place.h"
#include "scene.h"
#include "table_hook.h"
#include <atomic>

namespace grid1vr::front_end {
namespace {

using scene::Read;

// FERenderPlugin with its renderer, and what of its scenes that shows.
constexpr scene::Plugin kPlugin[build::Count] = {{0xE3ACD8, 0xCF2F24, 0x78}};
constexpr unsigned kGarage = 0x6D, kPause = 0x6E;
constexpr unsigned kNoCamera = 0x11C; // it is shown, but GRID's picture is not taken with its camera
// The garage's scene, and the node on which all of it hangs, its cameras too: those GRID has read before a frame is prepared. The places of
// what is drawn it works out afterwards, from that node down.
constexpr unsigned kGarageScene = 0x34, kSceneRoot = 0x8C, kNodeParent = 0x24;

// A scene's camera is moved by a list of parts, each for one purpose. This one flies it from page to page: it holds the camera it is at or comes
// from, and up to eight more it goes to, one after the other.
constexpr unsigned kMovers = 0x9C, kFirstMover = 0x14, kNextMover = 0x08;
constexpr uintptr_t kFlies[build::Count] = {0xCBE714}; // its table of functions
constexpr unsigned kFrom = 0x20, kNow = 0xA0, kQueue = 0x110, kQueued = 0x590, kMostQueued = 8;
struct Stop { // a camera there, worked out anew in each frame; the one between two of them, that GRID sees with, begins like them
    float at[4], to[4]; // in centimetres, as the garage's files are
    BYTE unknown[0x14];
    float lens; // in degrees, for a picture of another shape than GRID's
    BYTE more[0x38];
    const BYTE *node, *unused, *target; // the camera itself and what it looks at
    BYTE last[4];
    float passed, takes, eases[2]; // seconds of the flight there
};
static_assert(sizeof(Stop) == 0x90 && offsetof(Stop, lens) == 0x34 && offsetof(Stop, node) == 0x70 && offsetof(Stop, passed) == 0x80);
// Those are nodes of the scene that have a name: they all are on one other. What a camera looks at is called as it is itself.
constexpr unsigned kNamed = 0x84, kFirstOn = 0x10, kNextOn = 0x14, kIsOn = 0x18, kPlace = 0x30, kName = 0xD0, kText = 0x08;
constexpr const char *kTours[] = {"camera=tourcam_", "camera=ppan_"}, *kAroundCar = "camera=car_unlock_", *kLookedAt = "target="; // tours; around a car

BYTE* carried{};            // that node, while it is elsewhere than GRID has it,
float was[16]{}, is[16]{}; // from here to there

// In the workshops, where you paint a car and choose its sponsors, a button puts the menu away and lets you go around the car: a screen of
// its own, which GRID enters and leaves by these, thiscall(argument).
constexpr build::Slot kPaintEntered[build::Count] = {{0xCC9484, {0x535C90, "8b 44 24 04 53 56 57 50 8b d9 e8 d1 d9 ff ff 8b bb e8 01 00 00"}}};
constexpr build::Slot kPaintLeft[build::Count] = {{0xCC948C, {0x514530, "8b 44 24 04 56 50 8b f1 e8 03 c6 fe ff 8b 8e e8 01 00 00 6a 00"}}};
constexpr build::Slot kSponsorsEntered[build::Count] = {{0xCCBC94, {0x539130, "83 ec 34 8b 44 24 38 56 57 50 8b f1 e8 2f a5 ff ff"}}};
constexpr build::Slot kSponsorsLeft[build::Count] = {{0xCCBC9C, {0x522AA0, "83 ec 34 8b 44 24 38 56 57 50 8b f1 e8 8f e0 fd ff"}}};
using ScreenFn = void(__fastcall*)(BYTE* screen, void* edx, void* argument);
ScreenFn realEntered[2]{}, realLeft[2]{};
std::atomic<bool> steered{false};

template <int Workshop> void __fastcall HookEntered(BYTE* screen, void*, void* argument) {
    steered = true;
    realEntered[Workshop](screen, nullptr, argument);
}
template <int Workshop> void __fastcall HookLeft(BYTE* screen, void*, void* argument) {
    steered = false;
    realLeft[Workshop](screen, nullptr, argument);
}

BYTE* Garage() {
    BYTE* renderer = scene::Held(ForBuild(kPlugin));
    return renderer ? Read<BYTE*>(renderer, kGarageScene) : nullptr;
}
const BYTE* Flying() { // the part that flies its camera
    const uintptr_t* flies = ForBuild(kFlies);
    const BYTE *garage = flies ? Garage() : nullptr, *movers = garage ? Read<BYTE*>(garage, kMovers) : nullptr;
    const BYTE* mover = movers ? Read<BYTE*>(movers, kFirstMover) : nullptr;
    for(int i = 0; mover && Read<uintptr_t>(mover, 0) != *flies; ++i) mover = i < 16 ? Read<BYTE*>(mover, kNextMover) : nullptr;
    return mover;
}
const Stop* Shows() { // the camera it is at; null on its way
    const BYTE* mover = Flying();
    const auto* stop = mover && !Read<unsigned>(mover, kQueued) ? reinterpret_cast<const Stop*>(mover + kFrom) : nullptr;
    return stop && stop->node && stop->target ? stop : nullptr;
}
const char* Name(const BYTE* node) {
    const BYTE* name = node ? Read<BYTE*>(node, kName) : nullptr;
    const char* text = name ? Read<const char*>(name, kText) : nullptr;
    return text ? text : "";
}
bool Begins(const char* text, const char* with) { return !strncmp(text, with, strlen(with)); }
void Where(const BYTE* node, float (&at)[3]) { // in metres, as GRID works it out for its cameras
    memcpy(at, scene::Floats(node, kPlace) + 12, sizeof at);
    while((node = Read<BYTE*>(node, kIsOn)) != nullptr) {
        const float* on = scene::Floats(node, kPlace);
        const float in[3] = {at[0], at[1], at[2]};
        for(int i = 0; i < 3; ++i) at[i] = in[0] * on[i] + in[1] * on[4 + i] + in[2] * on[8 + i] + on[12 + i];
    }
    for(float& v : at) v /= 100;
}
template <class Do> void EachNamed(Do&& what) {
    const BYTE *garage = Garage(), *all = garage ? Read<BYTE*>(garage, kNamed) : nullptr;
    for(const BYTE* node = all ? Read<BYTE*>(all, kFirstOn) : nullptr; node; node = Read<BYTE*>(node, kNextOn)) what(node, Name(node));
}
constexpr float kRoof = 2.3f; // metres: no camera around a car that is higher stands on the floor
bool NearestAroundCar(const float (&you)[3], float (&at)[3], float (&to)[3]) {
    const char* called = nullptr;
    float nearest = 1e9f, stands[3];
    EachNamed([&](const BYTE* node, const char* name) {
        if(!Begins(name, kAroundCar)) return;
        Where(node, stands);
        const float away = std::hypot(stands[0] - you[0], stands[2] - you[2]);
        if(stands[1] > kRoof || away >= nearest) return;
        nearest = away;
        called = strchr(name, '=') + 1;
        memcpy(at, stands, sizeof at);
    });
    bool looks = false;
    EachNamed([&](const BYTE* node, const char* name) {
        if(looks || !called || !Begins(name, kLookedAt) || strcmp(name + strlen(kLookedAt), called)) return;
        Where(node, to);
        looks = true;
    });
    return looks;
}
BYTE* GarageRoot() {
    BYTE* garage = Garage();
    return garage ? Read<BYTE*>(garage, kSceneRoot) : nullptr;
}

} // namespace

Shown Now() noexcept {
    Shown shown;
    const BYTE* renderer = scene::Held(ForBuild(kPlugin));
    if(!renderer) return shown;
    shown.garage = Read<BYTE>(renderer, kGarage) && !Read<BYTE>(renderer, kPause) && !Read<BYTE>(renderer, kNoCamera);
    shown.tour = shown.garage && std::any_of(std::begin(kTours), std::end(kTours), [at = Shows()](const char* tour) { return at && Begins(Name(at->node), tour); });
    return shown;
}

#ifdef GRID1VR_TEST_HOOKS
namespace {
std::atomic<int> testCamera{-1};

// The garage's camera of that number, but for those of its tours and where there already is another: as if GRID went there.
bool TestPage(int number, PageCamera& page) {
    static int told = -1;
    const char* called = nullptr;
    int at = 0;
    float places[64][3];
    EachNamed([&](const BYTE* node, const char* name) {
        if(!Begins(name, "camera=") || Begins(name, kTours[0]) || Begins(name, kTours[1]) || at >= 64) return;
        float (&here)[3] = places[at];
        Where(node, here);
        for(int i = 0; i < at; ++i)
            if(std::hypot(places[i][0] - here[0], places[i][1] - here[1], places[i][2] - here[2]) < 0.1f) return;
        if(at++ != number) return;
        memcpy(page.at, here, sizeof here);
        called = strchr(name, '=') + 1;
    });
    if(!called) return false;
    EachNamed([&](const BYTE* node, const char* name) {
        if(Begins(name, kLookedAt) && !strcmp(name + strlen(kLookedAt), called)) Where(node, page.to);
    });
    page.lens = 1;
    page.flights = 1;
    if(told != number) Log("menus: test camera %d of %d is \"%s\", at %.2f, %.2f up, %.2f", number, at, called, page.at[0], page.at[1], page.at[2]);
    told = number;
    return true;
}
}

void TestCamera(int number) noexcept { testCamera = number; }
#endif

bool Page(PageCamera& page) noexcept {
#ifdef GRID1VR_TEST_HOOKS
    if(const int number = testCamera; number >= 0 && TestPage(number, page)) return true;
#endif
    const BYTE* mover = Flying();
    if(!mover) return false;
    const auto* stop = reinterpret_cast<const Stop*>(mover + kFrom);
    const auto* queue = reinterpret_cast<const Stop*>(mover + kQueue);
    page.flights = (std::min)(Read<unsigned>(mover, kQueued), kMostQueued);
    for(unsigned i = 0; i < page.flights; ++i)
        if(queue[i].passed > 0) stop = queue + i; // else it has only just come, and is not worked out yet
    for(int i = 0; i < 3; ++i) {
        page.at[i] = stop->at[i] / 100;
        page.to[i] = stop->to[i] / 100;
    }
    const auto sees = [](float lens) { return std::tan(std::clamp(lens, 5.0f, 150.0f) * replay_place::kDegree / 2); };
    page.lens = sees(stop->lens) / sees(reinterpret_cast<const Stop*>(mover + kNow)->lens);
    return true;
}

bool OnFloor(PageCamera& page, const float (&you)[3]) noexcept {
    static const BYTE* films = nullptr;
    static bool high = false;      // as this shot began: the camera may come down while it films, and all of them move all the time
    static float at[3]{}, to[3]{}; // where you see it from
    const Stop* shows = Shows();
    const BYTE* camera = shows && Begins(Name(shows->node), kAroundCar) ? shows->node : nullptr;
    if(camera && camera != films) {
        float begins[3];
        Where(camera, begins);
        high = begins[1] > kRoof;
        if(!high) {
            memcpy(at, begins, sizeof at);
            Where(shows->target, to);
        } else if(!films) high = NearestAroundCar(you, at, to); // you come from a page; else you stay where you are
    }
    films = camera;
    if(!films || !high) return false;
    memcpy(page.at, at, sizeof at);
    memcpy(page.to, to, sizeof to);
    return true;
}

bool Steered() noexcept { return steered; }

void Install() noexcept {
    if(!GetConfig().vr || !GetConfig().stereoMenus) return;
    if(SwapSlot(ForBuild(kPaintLeft), "menus: around a car in the paint shop, left", &HookLeft<0>, &realLeft[0]))
        SwapSlot(ForBuild(kPaintEntered), "menus: around a car in the paint shop", &HookEntered<0>, &realEntered[0]);
    if(SwapSlot(ForBuild(kSponsorsLeft), "menus: around a car at its sponsors, left", &HookLeft<1>, &realLeft[1]))
        SwapSlot(ForBuild(kSponsorsEntered), "menus: around a car at its sponsors", &HookEntered<1>, &realEntered[1]);
}

void Carry(const float (&carry)[16]) noexcept {
    PutBack();
    BYTE* root = GarageRoot();
    static bool told = false;
    if(root && !told) {
        told = true;
        const float* at = scene::Floats(root, scene::kLocal);
        Log("menus: they hang on %p%s, at %.2f %.2f %.2f, as large as %.3f", root, Read<BYTE*>(root, kNodeParent) ? ", which hangs on another: they stay where they are" : "", at[12], at[13], at[14], at[5]);
    }
    if(!root || Read<BYTE*>(root, kNodeParent) || !matrix::Finite(carry)) return;
    float* place = scene::Floats(root, scene::kLocal);
    memcpy(was, place, sizeof was);
    matrix::Multiply(was, carry, is);
    memcpy(place, is, sizeof is);
    carried = root;
}

void PutBack() noexcept {
    if(!carried) return;
    if(carried == GarageRoot()) // else the garage has gone, and it with it
        if(float* place = scene::Floats(carried, scene::kLocal); memcmp(place, is, sizeof is) == 0) memcpy(place, was, sizeof was);
    carried = nullptr;
}

#ifdef GRID1VR_TEST_HOOKS
namespace {
std::atomic<bool> telling{false};
}

void Tell(bool tell) noexcept { telling = tell; }

// Seconds since the frame before; the renderer's flags; then the camera's place, where it looks (heading, up, leaning), its field of
// view and its planes.
void TellFrame(const float (&camera)[16], float fov, float nearPlane, float farPlane) noexcept {
    static LARGE_INTEGER before{};
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const double passed = double(now.QuadPart - before.QuadPart) / double(frequency.QuadPart);
    before = now;
    if(!telling) return;
    const BYTE* renderer = scene::Held(ForBuild(kPlugin));
    if(!renderer) return;
    char flags[64]{};
    for(unsigned i = 0; i < 15; ++i) sprintf_s(flags + i, sizeof flags - i, "%x", Read<BYTE>(renderer, 0x6C + i) & 15);
    constexpr float kDegree = replay_place::kDegree;
    const float up = std::asin(-camera[9]), lean = std::atan2(camera[1], camera[5]);
    PageCamera page{};
    const bool known = Page(page);
    Log("menus: %.4f %s %x%x%x%x %.2f  %.4f %.4f %.4f  %.3f %.3f %.3f  %.3f %.3f %.0f  %d %u  %.3f %.3f %.3f  %.3f %.3f %.3f  %.4f", passed, flags, Read<BYTE>(renderer, 0x11C), Read<BYTE>(renderer, 0x11D), Read<BYTE>(renderer, 0x180),
        Read<BYTE>(renderer, 0x1E8), *scene::Floats(renderer, 0x48), camera[12], camera[13], camera[14], replay_place::Heading(camera) / kDegree, up / kDegree, lean / kDegree, fov / kDegree, nearPlane, farPlane,
        known, page.flights, page.at[0], page.at[1], page.at[2], page.to[0], page.to[1], page.to[2], page.lens);
}
#endif

} // namespace grid1vr::front_end
