#include "stereo.h"
#include "cockpit_panels.h"
#include "exposure.h"
#include "eye_motion.h"
#include "eye_shaders.h"
#include "front_end.h"
#include "head_sound.h"
#include "hud_blend.h"
#include "matrix.h"
#include "menu_place.h"
#include "name_tags.h"
#include "perf_display.h"
#include "race_camera.h"
#include "race_pause.h"
#include "replay_place.h"
#include "scene.h"
#include "settings_panel.h"
#include "steady_cockpit.h"
#include "table_hook.h"
#include "track_road.h"
#include "view_detail.h"
#include "wheel_rotation.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <intrin.h>
#include <iterator>
#include <wrl/client.h>

// Per-eye stereo for GRID's race.
//
// A frame has two halves. On the game's update thread, once the simulation has moved the cars and the
// camera, the main view is prepared: it takes the camera's pose, sets its camera node (scene.h), and
// starts the jobs that choose what the frame shows and fit the sun's shadow maps. Then the render
// thread draws that view: View::Draw sets the camera node from the pose it is given, draws the depth of
// the world, the shadow maps, the world, the car's interior, and runs the effects chain, which leaves
// the finished picture in the back buffer with the race HUD and the menus over it.
//
// Per eye, View::Draw runs in full with a pose moved to the eye. In the car that is GRID's camera, with your head
// where the driver's is; in a replay you are where its cameras are (Place). View::SetCamera, which it calls for
// each part of the picture, turns the pose into the camera's matrices; the eye's own field of view,
// which is not centred, is put among them before they reach the camera node. The picture is copied into
// the eye's image. The simulation, the sounds and the choice of what to draw run once, so both eyes show
// the same moment. The race HUD and the menus are held back from the eyes and drawn once into their own
// image, a panel in the cockpit (DrawHud).
//
// All of it goes through the engine's function tables: the game's program code stays as it is
// (table_hook.h).
namespace grid1vr::stereo {
namespace {

using scene::Floats;
constexpr float kPi = 3.14159265f;

// View::Draw(context, poseA, poseB, camera), thiscall, in the main view's table; not 0: GRID says the
// video memory ran out, and ends.
constexpr uintptr_t kMainViewVtable[build::Count] = {0xCE088C};
constexpr build::Slot kDraw[build::Count] = {{0xCE089C, {0x6430A0, "53 8b 5c 24 10 55 56 57 8b 7c 24 20 8b f1 d9 46 44 51 d9 1c 24 53 57 e8"}}};
// View::SetCamera(camera, pose, far), thiscall: a camera node's matrices from a pose, the view's shape
// and its near plane. Called to prepare the main view, that call returns to kPreparedReturn; called for the
// car's interior, which View::Draw draws last and with a near plane of its own, to kCockpitReturn.
constexpr build::Site kSetCamera[build::Count] = {{0x63A370, "55 8b ec 83 e4 f0 81 ec f4 00 00 00 53 56 8b 75 0c f3 0f 7e 46 20"}};
constexpr uintptr_t kPreparedReturn[build::Count] = {0x5E09C1};
constexpr uintptr_t kCockpitReturn[build::Count] = {0x63B015};
// The camera node's UpdateProjection, thiscall, in the node's table. SetCamera calls it after each value
// it gives the node. At the last of those calls, for the far plane, its matrices are ready in its own
// variables, from where it writes them into the node (kCameraWrites).
constexpr build::Slot kUpdateProjection[build::Count] = {{0xD46B44, {0xBAAFD0, "55 8b ec 83 e4 f0 83 ec 6c 56 8b f1 80 be f0 00 00 00 00 b9 01 00 00 00"}}};
constexpr build::Site kCameraLast[build::Count] = {{0x63A944, "8b 06 f3 0f 10 45 10 8b 50 4c 8b ce f3 0f 11 86 fc 00 00 00 ff d2 84 1d 20 bc e5 00"}};
constexpr unsigned kCameraLastReturns = 0x16;
constexpr build::Site kCameraWrites[build::Count] = {{0x63ACD9,
    "0f 28 74 24 60 0f 28 c1 0f 28 e0 0f 59 a4 24 80 00 00 00 0f 59 ca 0f 29 8e 90 00 00 00 0f 28 8c 24 d0 00 00 00 0f 28 d0 0f 59 c3 0f 28 9c 24 90 00 00 00 "
    "0f 59 d5 0f 29 96 a0 00 00 00 0f 29 a6 b0 00 00 00 0f 28 64 24 70 0f 28 94 24 e0 00 00 00"}};
// Where those variables are, from the place above the call's return address: a matrix's four rows.
constexpr unsigned kRowsProjection[4] = {0x70, 0x90, 0x60, 0x40}, kRowsView[4] = {0xB0, 0xC0, 0xD0, 0xE0};
// A function in a camera node's table that asks it something, thiscall(node, type). The sun's shadows do it
// at two places that matter here, and go on without its answer.
constexpr build::Slot kNodeAsk[build::Count] = {{0xD46B0C, {0xBAB9A0, "53 8b 5c 24 08 56 57 8b 7c 24 14 57 53 8b f1 e8 dc 4c ff ff 85 c0 75 16"}}};
// The first is the fit of the shadow maps to a pose's view: it has the view's place by then, and reads the
// pose's axes and field of view and the shape of the picture afterwards.
constexpr build::Site kFit[build::Count] = {{0x5DAC69, "8b 86 34 06 00 00 68 54 47 e5 00 50 0f 29 84 24 18 04 00 00 ff d2"}};
constexpr unsigned kFitReturns = 0x16;
// The second is Shadows::Render(context, camera, ...), just before it draws the maps by a call that returns
// 0 when it could. After that (kMapsDrawn), with the camera in edi, it draws what they put in shadow.
constexpr build::Site kMaps[build::Count] = {{0x5CD65B,
    "ff d2 8b 86 34 06 00 00 8b 7d 0c 50 8b 45 08 57 50 8b ce e8 4d f7 ff ff 85 c0 0f 85 a8 24 00 00 f6 05 60 e1 e5 00 01 0f 28 87 90 00 00 00"}};
constexpr unsigned kMapsReturns = 2, kMapsDrawn = 0x20;
// How soon what throws a shadow into the second map is left out for its distance: a factor to the
// tangent of half the field of view, in the shadows' object.
constexpr build::Site kCasterDetail[build::Count] = {{0x5E0832, "d9 87 44 0e 00 00 d9 9e 20 01 00 00"}};
constexpr unsigned kViewShadows = 0x34, kShadowsCasterDetail = 0xE44;
// WaitForMultipleObjects among the program's imports, and the engine's call of it on its sync objects.
constexpr uintptr_t kWaitImport[build::Count] = {0xC89090};
constexpr build::Site kWait[build::Count] = {{0xA7D5A9, "ff 15 90 90 c8 00 3d 02 01 00 00"}};
constexpr unsigned kWaitReturns = 6;
// OSDPlugin's render stage, thiscall: the race HUD, called by the overlay pass after the effects.
constexpr build::Slot kHudRender[build::Count] = {{0xCF2BEC, {0x72E590, "56 8b f1 83 7e 7c 00 74 2d 83 be 80 00 00 00 00 74 19"}}};
constexpr uintptr_t kHudReturn[build::Count] = {0x5C84FD};
// The front end's screens (pause, start and results menus in a race), drawn next by the same pass: it
// asks FERenderPlugin for its type (thiscall, a pointer) and, when it is the one it looks for, calls
// FERenderer::Render (thiscall) on what the plugin has at +0x78.
constexpr build::Slot kMenuType[build::Count] = {{0xCF2F24, {0x7431A0, "b8 64 e9 e6 00 c3"}}};
constexpr build::Site kMenus[build::Count] = {{0x5C850C, "8b f0 85 f6 74 20 8b 06 8b 10 68 64 e9 e6 00 8b ce ff d2 8b c8 e8 1a b2 29 00 84 c0 74 08 8b 4e 78 e8 6e 46 f0 ff"}};
constexpr unsigned kMenuTypeReturns = 0x13, kPluginRenderer = 0x78;
constexpr build::Site kMenuRender[build::Count] = {{0x4CCBA0, "56 8b f1 80 7e 7a 00 74 46 8b 4e 0c 8b 01 8b 50 3c 6a 02 ff d2"}};

using DrawFn = uint32_t(__fastcall*)(BYTE* view, void* edx, void* context, const scene::Pose* a, const scene::Pose* b, BYTE* node);
using SetCameraFn = void(__fastcall*)(BYTE* view, void* edx, BYTE* node, const scene::Pose* pose, float farPlane);
using UpdateProjectionFn = void(__fastcall*)(BYTE* node, void* edx);
using NodeAskFn = uint32_t(__fastcall*)(BYTE* node, void* edx, BYTE* other, const void* type);
using WaitFn = DWORD(WINAPI*)(DWORD count, const HANDLE* handles, BOOL all, DWORD timeout);
using RenderFn = uint32_t(__fastcall*)(void* self, void* edx);
using TypeFn = const void*(__fastcall*)(BYTE* plugin, void* edx);
DrawFn realDraw{};
SetCameraFn setCamera{};
UpdateProjectionFn realUpdateProjection{};
NodeAskFn realNodeAsk{};
WaitFn realWait{};
RenderFn realHudRender{}, renderMenus{};
TypeFn realMenuType{};
uintptr_t mainViewVtable = 0, preparedReturn = 0, cockpitReturn = 0, cameraReturn = 0, fitReturn = 0, mapsReturn = 0, mapsDrawn = 0, waitReturn = 0, hudReturn = 0, menuReturn = 0;
const char* unavailable = "the renderer has not set up 3D";

bool IsMainView(const BYTE* view) { return scene::Read<uintptr_t>(view, 0) == mainViewVtable; }

// ---- the frame being drawn per eye ----
int eye = -1;               // the eye being drawn, -1 outside the eye passes
DWORD drawThread = 0;       // the thread that draws it
BYTE* camera{};             // the race's camera node during the eye passes
vr::Eye eyes[2];
unsigned stereoFrames = 0;
ULONGLONG lastStereoTick = 0;
double lastPassMs = 0;
bool OwnThread() { return GetCurrentThreadId() == drawThread; }

double Milliseconds(const LARGE_INTEGER& from) {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return double(now.QuadPart - from.QuadPart) * 1000.0 / double(frequency.QuadPart);
}

// ---- which camera the race shows ----
// InCar: in the car or on it (cockpit, dashboard, bonnet, bumper): GRID says that it shows such a view of the
// player's car, and its camera is there, not still on its way: inside the car's box, grown by kCarMargin.
// The menus' garage has the same car and view with a camera of its own, and is not a race (front_end.h).
// Outside: any other camera of a race, chase cameras and flybys: on the flat screen, unless GRID1VR_STEREO_OUTSIDE=1.
// The others are a replay's, unless GRID1VR_STEREO_REPLAYS=0: beside the track, on a car, and flying after one.
// Garage: the menus, with GRID1VR_STEREO_MENUS=1.
enum class View { None, InCar, Outside, Beside, Riding, Following, Garage };
View shownView = View::None; // as the last picture was
bool seated = false;         // in it you sat in your own car: while you drive, and in a replay with such a view of that car
bool PerEye(View view) {
    const Config& config = GetConfig();
    if(view == View::Garage) return config.stereoMenus;
    return view == View::InCar || (view == View::Outside && config.stereoOutside) || (view >= View::Beside && config.stereoReplays);
}

// ---- the camera ----
// What the update thread leaves with the frame it has prepared; the render thread draws it afterwards.
struct Prepared {
    race_camera::Shown shown; // the camera GRID shows
    bool haveCar = false;
    scene::Car car{};         // yours; in a replay the one it follows
    bool yours = false;       // which is yours too
    View sees = View::None;
    float at[3]{}, box[6]{};  // where the camera is in the car's axes, and its box (for the log)
    float aspect = 0;         // the game's own picture
    bool forHead = false;     // prepared for the head's view
    detail::WideView wide{};  // that view
    bool fit = false;         // the shadow maps are still to be fitted
    BYTE *view{}, *node{};
    bool drawn = false;       // it has been, and GRID prepares no other: a film is over it
    float game[16]{}, gameFov = 0; // GRID's camera in this frame, and its field of view
    scene::Pose* poses{};     // that, kept in the view, twice the same
    bool changed = false;     // they are not as it had them
    bool placed = false;      // you are not where that is, but at
    float place[16]{};        // this place,
    bool cut = false;         // which is another than in the frame before
    float light = 1;          // how much of its light this picture has
    HudPlace menus{};         // where the menus' flat parts hang there
    BYTE* shadows{};
    float casterDetail = 0, casterDetailPut = 0; // GRID's, and the one in its place
    bool newRace = false;    // a race has begun that has not been shown in 3D yet
    bool starting = false;   // it has begun, or was restarted, and GRID has not settled on a camera for it
} prepared;
#ifdef GRID1VR_TEST_HOOKS
volatile LONG drawingMain = 0, overlaps = 0; // frames prepared while one was drawn
#endif

void PutRows(BYTE* locals, const unsigned (&at)[4], const float (&matrix)[16]) {
    for(int row = 0; row < 4; ++row) memcpy(locals + at[row], matrix + row * 4, 4 * sizeof(float));
}

// A race is a new one after the garage or a loading screen, and so is a replay that is watched from the menus.
// After a replay, a Flashback or a restart the one of before goes on.
void NoteRace() {
    static bool known = false;
    prepared.shown = race_camera::Now();
    if(prepared.shown.between) known = false;
    if(known || !(prepared.shown.race || prepared.shown.replay)) return;
    known = prepared.newRace = true;
    prepared.starting = prepared.shown.race;
}

// Restarted from the pause menu, a race goes on with the cars back on the grid, and begins as a new one does:
// a touge with its introduction from outside.
void NoteRestart() {
    constexpr float kElsewhere = 5, kFastest = 120; // metres and metres a second: farther than a car gets in these few frames
    static float stood[3];
    static ULONGLONG paused = 0; // when it last was
    static int frames = 0; // still to look at after the pause
    if(!prepared.shown.race || !prepared.haveCar) frames = 0;
    else if(prepared.shown.paused) {
        memcpy(stood, prepared.car.world + 12, sizeof stood);
        paused = GetTickCount64();
        frames = 3;
    } else if(frames > 0) {
        --frames;
        const float* at = prepared.car.world + 12;
        const float seconds = (std::min)(float(GetTickCount64() - paused) / 1000, 0.25f);
        if(std::hypot(at[0] - stood[0], at[1] - stood[1], at[2] - stood[2]) < kElsewhere + kFastest * seconds) return;
        frames = 0;
        prepared.starting = true;
        Log("stereo: the race is restarted");
    }
}

constexpr float kCarMargin = 0.75f, kCarMarginToLeave = 1.5f;

#ifdef GRID1VR_TEST_HOOKS
std::atomic<float> testEyes{menu_place::kEyes};
std::atomic<bool> testSoft{false}; // the menus' garage with the soft picture GRID lays over it
std::atomic<int> testPlace{0};

// The place of that number in the track's list: "x y z heading name" in each line. True as you come there.
bool ToTestPlace(float (&at)[3], float& heading) {
    static int there = 0;
    static float place[4];
    const int wanted = testPlace;
    const bool cut = wanted != there;
    if(cut) {
        there = wanted;
        wchar_t folder[MAX_PATH]{};
        GetEnvironmentVariableW(L"GRID1VR_TEST_PLACES", folder, MAX_PATH);
        const std::wstring name = std::wstring(folder) + L"\\" + track_road::Name() + L".txt";
        char line[256] = "";
        if(FILE* list = _wfopen(name.c_str(), L"r")) {
            for(int i = 0; i < wanted; ++i)
                if(!fgets(line, sizeof line, list)) line[0] = 0;
            fclose(list);
        }
        if(sscanf_s(line, "%f %f %f %f", place, place + 1, place + 2, place + 3) != 4) there = 0;
        Log("replay: place %d of %ls: %s", wanted, name.c_str(), there ? line : "not there");
    }
    if(!there) return cut;
    memcpy(at, place, sizeof at);
    heading = place[3] * replay_place::kDegree;
    return cut;
}
#endif

View Classify() {
    const race_camera::Shown& shown = prepared.shown;
    if(!matrix::Finite(prepared.game)) return View::None;
    // While the settings panel is open they are on the flat screen: that is what it sets there. And GRID's tours, as its films are. While
    // nobody wears the headset, the monitor shows them as GRID does, not what it sees from the desk.
    if(GetConfig().stereoMenus)
        if(const front_end::Shown menus = front_end::Now(); menus.garage) return panel::IsOpen() || menus.tour || !vr::Worn() ? View::None : View::Garage;
    if(shown.none) return View::None;
#ifdef GRID1VR_TEST_HOOKS
    if(testPlace && shown.replay) return View::Beside;
#endif
    const scene::Car& car = prepared.car;
    if(!prepared.haveCar) return shown.replay ? shown.follows ? View::Following : View::Beside : View::None;
    const float d[3] = {prepared.game[12] - car.world[12], prepared.game[13] - car.world[13], prepared.game[14] - car.world[14]};
    bool valid = true;
    float* const box = prepared.box;
    for(int axis = 0; axis < 3; ++axis) {
        const float* row = car.world + axis * 4;
        const float length = std::sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
        prepared.at[axis] = length > 0 ? (d[0] * row[0] + d[1] * row[1] + d[2] * row[2]) / length : 0;
        box[axis] = car.boxMin[axis];
        box[3 + axis] = car.boxMax[axis];
        valid = valid && std::isfinite(box[axis]) && std::isfinite(box[3 + axis]) && box[axis] < box[3 + axis] && box[3 + axis] - box[axis] < 15;
    }
    if(!valid) { // a car-sized box around its origin
        constexpr float usual[6] = {-1.2f, -0.5f, -2.6f, 1.2f, 2.0f, 2.6f};
        memcpy(box, usual, sizeof usual);
    }
    if(shown.replay) return shown.fixed ? View::Riding : shown.follows ? View::Following : View::Beside;
    if(!shown.race) return View::None;
    if(!shown.onCar) return View::Outside;
    const float margin = shownView == View::InCar ? kCarMarginToLeave : kCarMargin;
    for(int axis = 0; axis < 3; ++axis)
        if(prepared.at[axis] < box[axis] - margin || prepared.at[axis] > box[3 + axis] + margin) return View::Outside;
    return View::InCar;
}

// With a camera in a car or on it you go where that goes (steady_cockpit.h). Of the others only the place is yours
// (replay_place.h): beside the track you stand still, also where the camera drives along, after a car you fly along and turn
// as it does.
constexpr float kPlaceFov = 1; // radians: GRID's lens there has as little as 5 degrees, for cars far away
// GRID cuts away what is nearer than 40 cm there, or up to 1.6 m the more its lens zooms in: some of these cameras are right
// behind a fence. You would be the one to look through a hole in the ground at your feet then, so for you it is always 40 cm. After
// a car you may fly as low as 30 cm above the road: there it is 10 cm, as with GRID's cameras on a car.
#ifdef GRID1VR_TEST_HOOKS
std::atomic<float> kPlaceCut{0.4f};
#else
constexpr float kPlaceCut = 0.4f; // metres
#endif
constexpr float kFlightCut = 0.1f; // and in the menus' garage, where you may bend over to the letters
float PlaceNear(float nearPlane, float farPlane) {
    if(prepared.sees == View::Following || prepared.sees == View::Garage) return (std::min)(nearPlane, scene::NearFor(kFlightCut, farPlane));
    return prepared.placed ? (std::min)(nearPlane, scene::NearFor(kPlaceCut, farPlane)) : nearPlane;
}

#ifdef GRID1VR_TEST_HOOKS
std::atomic<bool> tellFlight{false};

// Each frame behind a car: the seconds since the one before, then where the car, GRID's camera and you are and which way each looks.
void TellFlight(float passed, const float* at, float heading) {
    if(!tellFlight || !prepared.haveCar) return;
    const float *car = prepared.car.world, *films = prepared.game;
    Log("flight: %.4f %.4f %.4f %.4f %.3f  %.4f %.4f %.4f %.3f  %.4f %.4f %.4f %.3f", passed, car[12], car[13], car[14], replay_place::Heading(car[8], car[10]) / replay_place::kDegree,
        films[12], films[13], films[14], replay_place::Heading(prepared.game) / replay_place::kDegree, at[0], at[1], at[2], heading / replay_place::kDegree);
}

// How fast a shot turned GRID's camera and you, over a tenth of a second each, and in how many pictures you shook as you fly
// after a car, as seen from there (on a car you go with it: steady_cockpit.h). Told as the next shot begins.
void NoteTurns(const char* name, bool cut, float game, float yours, const float (&at)[3]) {
    static char shot[32]{};
    static float from[2]{}, fastest[2]{}, turned[2]{}, was[2][3]{}, went[2][3]{}, shook = 0, you = 0;
    static unsigned frames = 0, shaken = 0;
    static LARGE_INTEGER since{}, began{};
    static double most = 0; // when you shook most, in seconds
    const double passed = Milliseconds(since);
    const float now[2] = {game, yours};
    if(cut || passed > 500) {
        if(fastest[0] > 45 || shook > 0.02f)
            Log("replay: \"%s\" turned GRID's camera by up to %.0f degrees a second, %.0f in all, and you by up to %.0f, %.0f in all; "
                "it shook you in %u of %u pictures, by up to %.1f cm after %.1f s (%.1f of them you, the others the car)",
                shot, fastest[0], turned[0], fastest[1], turned[1], shaken, frames, shook * 100, most, you * 100);
        strcpy_s(shot, name);
        memset(fastest, 0, sizeof fastest);
        memset(turned, 0, sizeof turned);
        frames = shaken = 0;
        shook = 0;
        QueryPerformanceCounter(&began);
    }
    const float* car = prepared.car.world + 12;
    const float is[3] = {at[0] - car[0], at[1] - car[1], at[2] - car[2]};
    if(++frames > 2 && prepared.sees != View::Riding) {
        const auto jolt = [](const float (&here)[3], const float (&old)[2][3]) {
            return std::hypot(here[0] - 2 * old[0][0] + old[1][0], here[1] - 2 * old[0][1] + old[1][1], here[2] - 2 * old[0][2] + old[1][2]);
        };
        const float by = jolt(is, was);
        if(by > 0.02f) ++shaken;
        if(by > shook) {
            shook = by;
            you = jolt(at, went);
            most = Milliseconds(began) / 1000;
        }
    }
    memcpy(was[1], was[0], sizeof was[1]);
    memcpy(was[0], is, sizeof is);
    memcpy(went[1], went[0], sizeof went[1]);
    memcpy(went[0], at, sizeof went[0]);
    if(frames == 1) {
    } else if(passed < 100) return;
    else
        for(int i = 0; i < 2; ++i) {
            const float by = std::fabs(std::remainder(now[i] - from[i], replay_place::kTurn)) / replay_place::kDegree;
            turned[i] += by;
            fastest[i] = (std::max)(fastest[i], by * 1000 / float(passed));
        }
    memcpy(from, now, sizeof from);
    QueryPerformanceCounter(&since);
}
#endif

// In the menus' garage you go from page to page, or their letters come to you (menu_place.h). Its flat parts, what the keys do and its
// questions, hang in front of them, as large as they are on GRID's own picture of the page.
void PlaceInGarage(bool entered, float seconds) {
    static menu_place::Visit visit;
#ifdef GRID1VR_TEST_HOOKS
    if(visit.eyes != testEyes) entered = true;
    visit.eyes = testEyes;
#endif
    menu_place::Page is(prepared.game);
    is.sees = std::tan(prepared.gameFov / 2);
    menu_place::Camera does = menu_place::Camera::Flies;
    if(front_end::PageCamera its; front_end::Page(its)) { // where that is going, or, but for its swaying, is
        menu_place::Page page(its.at, its.to);
        if(its.flights || page.Near(is)) {
            if(front_end::OnFloor(its, visit.at)) page = menu_place::Page(its.at, its.to);
            const float sees = is.sees * its.lens;
            is = page;
            is.sees = sees;
            does = front_end::Steered() ? menu_place::Camera::Steered : menu_place::Camera::Page;
        }
    }
    visit.Next(is, entered ? 0 : seconds, does);
    replay_place::Stand(visit.at, visit.heading, prepared.place);
    prepared.placed = true;
    prepared.cut = visit.cut;
    prepared.light = visit.light;
    const menu_place::Letters& letters = visit.letters;
    float carry[16];
    letters.Carry(visit.at, visit.heading, carry);
    front_end::Carry(carry);
    constexpr float kLeast = 0.6f, kMost = 1.4f; // metres: how near the flat parts come, and no farther away than that
    const float up = letters.Shown(), away = std::clamp(0.84f * letters.away, kLeast, kMost);
    prepared.menus = {{0, away * std::sin(up), -away * std::cos(up)}, away * letters.sees, false, up};
#ifdef GRID1VR_TEST_HOOKS
    static menu_place::Page told = is; // where the letters were going when that was last said
    static unsigned came = 0;
    if(does == menu_place::Camera::Page && !visit.cut && !(is.Near(told) && std::fabs(is.at[1] - told.at[1]) < 0.25f) && came++ < 400)
        Log("menus: a page comes to you from %.2f, %.2f up, %.2f, heading %.0f, looking %.0f up at %.2f m, seeing %.1f: %.2f m and %.0f degrees from yours", is.at[0], is.at[1], is.at[2], is.heading / replay_place::kDegree,
            is.up / replay_place::kDegree, is.away, 2 * std::atan(is.sees) / replay_place::kDegree, std::hypot(is.at[0] - visit.at[0], is.at[2] - visit.at[2]), std::remainder(is.heading - visit.heading, replay_place::kTurn) / replay_place::kDegree);
    if(visit.cut || does == menu_place::Camera::Page) told = is;
#endif
    if(!visit.cut) return;
    static unsigned lines = 0;
    if(lines++ < 200)
        Log("menus: you are at %.2f, %.2f up, %.2f and face %.0f degrees; the page's camera is %.2f up, looks %.0f degrees up and sees %.1f%s", visit.at[0], visit.at[1], visit.at[2],
            visit.heading / replay_place::kDegree, is.at[1], is.up / replay_place::kDegree, 2 * std::atan(is.sees) / replay_place::kDegree,
            does == menu_place::Camera::Page ? "" : does == menu_place::Camera::Steered ? ", as you go around a car" : ", as it flies there");
}

// How high the road is under a car.
float RoadUnder(const scene::Car& car) { return car.world[13] + std::clamp(car.boxMin[1], -1.5f, 0.0f) * car.world[5]; }

#ifdef GRID1VR_TEST_HOOKS
// Where you stand beside the track, and how near the cars came to the place before.
void NoteStand(bool cut, bool along, float length, const float (&films)[3], const float (&stood)[3], float heading, const replay_place::Passing& passing, const Track* track) {
    static float nearest = 1e9f, any = 1e9f;
    static bool past = false;
    const float* car = prepared.car.world;
    const float x = car[12] - stood[0], z = car[14] - stood[2], away = std::hypot(x, car[13] - stood[1], z);
    if(cut) {
        if(nearest < 1e8f) Log("replay: the car came as near as %.1f m, any car %.1f m", nearest, any);
        nearest = any = 1e9f;
        past = false;
        Log("replay: you stand %.0f m from the car, %.1f m above its road, %.0f m from GRID's camera%s, whose way is %.0f m long; you face %.0f degrees, the car is at %.0f, faces %.0f and goes to %.0f, %.0f m a second",
            away, stood[1] - RoadUnder(prepared.car), std::hypot(films[0] - stood[0], films[1] - stood[1], films[2] - stood[2]), along ? " that drives along" : "", along ? length : 0,
            heading / replay_place::kDegree, replay_place::Heading(x, z) / replay_place::kDegree, replay_place::Heading(car[8], car[10]) / replay_place::kDegree, passing.goes / replay_place::kDegree, passing.speed);
        if(track) {
            const Road::Spot you = track->road.Find(stood), its = track->road.Find(car + 12);
            const float under = RoadUnder(prepared.car);
            float yours[3] = {stood[0], stood[1] - replay_place::kEyes, stood[2]}, at[3] = {car[12], under, car[14]};
            const bool known = track->ground.Height(yours, yours[1]), hasCar = track->ground.Height(at, at[1]);
            Log("replay: that is %.1f m beside the road, %.2f m above %s; the car is at %.0f m of %.0f, %.1f m beside the road; its wheels are %.2f m above %s and %.2f m above the road's file",
                you.beside, stood[1] - (known ? yours[1] : you.height), known ? "the ground" : "the road's file, there is no ground", its.along, track->road.Length(), its.beside,
                under - at[1], hasCar ? "the ground" : "(no ground)", under - its.height);
        }
    }
    if(!past && away > nearest + 1) {
        past = true;
        Log("replay: the car goes away again, it came as near as %.1f m", nearest);
    }
    nearest = (std::min)(nearest, away);
    any = (std::min)(any, scene::NearestCar(stood));
}
#endif

void Place() {
    static replay_place::Shots shots;
    static replay_place::Flight flight;
    static replay_place::Stands stands;
    static replay_place::Way way;
    static replay_place::Motion motion;
    static bool along = false; // GRID's camera drives along with the car
    static float heading = 0, stood[3]{};
    static LARGE_INTEGER before{};
    prepared.placed = prepared.cut = false;
    prepared.light = 1;
    const float since = float(Milliseconds(before) / 1000), passed = (std::min)(since, 0.1f);
    QueryPerformanceCounter(&before);
    static bool inGarage = false;
    const bool entered = !inGarage;
    inGarage = prepared.sees == View::Garage;
    if(inGarage) return PlaceInGarage(entered, since);
    replay_place::Passing passing{};
    if(prepared.haveCar) passing = motion.Next(prepared.car.world, passed); // in every frame: the next shot begins with it
    if(prepared.sees == View::InCar || !PerEye(prepared.sees)) return;
    float at[3];
    memcpy(at, prepared.game + 12, sizeof at);
    const float looks = replay_place::Heading(prepared.game);
    prepared.cut = shots.Cut(prepared.shown.name, at, GetTickCount64());
    const float seconds = prepared.cut ? 0 : passed;
#ifdef GRID1VR_TEST_HOOKS
    if(prepared.cut && prepared.haveCar) {
        const float* car = prepared.car.world;
        const float to[2] = {car[12] - at[0], car[14] - at[2]};
        Log("replay: \"%s\" (%d) %.0f m from the car, %.1f m above it, looks %.0f degrees, the car is at %.0f and drives to %.0f, its lens %.1f, cut at %.2f m", prepared.shown.name, int(prepared.sees),
            std::hypot(to[0], to[1]), at[1] - car[13], looks / replay_place::kDegree, replay_place::Heading(to[0], to[1]) / replay_place::kDegree,
            replay_place::Heading(car[8], car[10]) / replay_place::kDegree, prepared.gameFov / replay_place::kDegree,
            scene::CutAt(*Floats(prepared.node, scene::kNear), *Floats(prepared.node, scene::kFar)));
    }
    if(prepared.sees == View::Riding) NoteTurns(prepared.shown.name, prepared.cut, looks, looks, at);
#endif
    if(prepared.sees == View::Riding || (prepared.sees != View::Beside && !GetConfig().levelCamera)) return;
    if(prepared.sees != View::Beside) { // behind a car in a replay or a race, or the flight past the cars before one
        const float* const car = prepared.haveCar ? prepared.car.world + 12 : nullptr;
        if(prepared.shown.follows) flight.Behind(car, seconds, at);
        heading = looks;
        if(prepared.sees == View::Following) {
            heading = flight.Turn(looks, seconds, car, at);
            flight.AboveGround(heading == looks ? nullptr : track_road::Now(), seconds, at);
        }
#ifdef GRID1VR_TEST_HOOKS
        NoteTurns(prepared.shown.name, prepared.cut, looks, heading, at);
        TellFlight(passed, at, heading);
#endif
    } else {
        const Track* const track = track_road::Now();
        if(prepared.cut) {
            memcpy(stood, at, sizeof stood);
            if(track) replay_place::OnFeet(*track, prepared.haveCar ? passing.at : nullptr, stood);
            const auto seen = [&](const float (&from)[3]) { return replay_place::Heading(passing.at[0] - from[0], passing.at[2] - from[2]); };
            heading = prepared.haveCar ? replay_place::Facing(looks, seen(at), seen(stood), passing.goes) : looks;
            along = track && prepared.haveCar && race_camera::GoesAlong(way) && stands.Begin(way, at);
        }
        if(along && track && prepared.haveCar && stands.Move(*track, passing)) {
            heading = stands.heading;
            memcpy(stood, stands.at, sizeof stood);
            prepared.cut = true;
        }
#ifdef GRID1VR_TEST_HOOKS
        NoteStand(prepared.cut, along, stands.Length(), at, stood, heading, passing, track);
#endif
        memcpy(at, stood, sizeof at);
#ifdef GRID1VR_TEST_HOOKS
        if(testPlace && ToTestPlace(at, heading)) prepared.cut = true;
#endif
    }
    replay_place::Stand(at, heading, prepared.place);
    prepared.placed = true;
}

// The update thread has the main view's camera for the next frame: `locals` are SetCamera's variables.
void OnPrepared(BYTE* view, BYTE* node, scene::Pose* poses, BYTE* locals) {
#ifdef GRID1VR_TEST_HOOKS
    if(drawingMain && InterlockedIncrement(&overlaps) <= 3) Log("stereo: a frame is prepared while one is drawn (%ld so far)", overlaps);
#endif
    if(prepared.shadows && prepared.shadows == scene::Read<BYTE*>(view, kViewShadows)) {
        float& casterDetail = *Floats(prepared.shadows, kShadowsCasterDetail);
        if(casterDetail == prepared.casterDetailPut) casterDetail = prepared.casterDetail;
    }
    prepared.shadows = nullptr;
    front_end::PutBack(); // from a frame that was not drawn
    prepared.view = view;
    prepared.node = node;
    prepared.poses = poses;
    prepared.drawn = false;
    prepared.changed = false;
    scene::ToWorld(view, *poses, prepared.game);
    prepared.gameFov = poses->fov;
#ifdef GRID1VR_TEST_HOOKS
    front_end::TellFrame(prepared.game, prepared.gameFov, *Floats(node, scene::kNear), *Floats(node, scene::kFar));
#endif
    NoteRace();
    scene::Car yours;
    const bool haveYours = scene::PlayerCar(yours), follows = prepared.shown.replay && scene::ShownCar(prepared.car);
    prepared.haveCar = follows || haveYours;
    prepared.yours = haveYours && (!follows || memcmp(prepared.car.world, yours.world, sizeof yours.world) == 0);
    if(prepared.yours) prepared.car = yours;
    NoteRestart();
    prepared.aspect = *Floats(node, scene::kAspect);
    prepared.sees = Classify();
    Place();
    detail::Stand(prepared.placed ? &prepared.place : nullptr);
    detail::OnPrepared();
    wheel_rotation::OnPrepared();
    prepared.forHead = prepared.fit = detail::HeadView(prepared.game, prepared.wide);
    if(!prepared.forHead) front_end::PutBack(); // this one is seen with GRID's own camera
    head_sound::Stand(prepared.placed && prepared.forHead ? prepared.place + 12 : nullptr, prepared.sees == View::Beside);
    if(!prepared.forHead) return;
    if(prepared.placed) { // what GRID works out from its camera after this, it does for you
        prepared.changed = true;
        for(int i = 0; i < 2; ++i) {
            scene::Place(view, prepared.place, poses[i]);
            poses[i].fov = kPlaceFov;
        }
        *Floats(node, scene::kFov) = kPlaceFov * 180 / kPi;
    }
    const detail::WideView& wide = prepared.wide;
    const float farPlane = *Floats(node, scene::kFar);
    float matrix[16];
    scene::Projection(wide.fov, wide.aspect, PlaceNear(*Floats(node, scene::kNear), farPlane), farPlane, matrix);
    PutRows(locals, kRowsProjection, matrix);
    matrix::InvertRigid(wide.world, matrix);
    PutRows(locals, kRowsView, matrix);
}

void EyeProjection(BYTE* locals, bool cockpit) {
    const vr::Eye& e = eyes[eye];
    const float width = e.tanRight - e.tanLeft, height = e.tanUp - e.tanDown;
    float nearPlane = *Floats(camera, scene::kNear);
    const float farPlane = *Floats(camera, scene::kFar), cutAt = scene::CutAt(nearPlane, farPlane);
    // The nearest you can see of the cockpit (GRID1VR_NEAR_CM). GRID cuts it 10 cm before the eyes, which its own
    // view ahead never shows; in the headset the roof and the pillars beside you end there, and a door as you lean
    // to it.
    const float want = GetConfig().nearCm / 100.0f;
    if(cockpit && want > 0 && want < cutAt) {
        nearPlane = scene::NearFor(want, farPlane);
        static bool told = false;
        if(!told) Log("stereo: the cockpit is drawn from %.1f cm on (GRID: from %.1f cm)", want * 100, cutAt * 100);
        told = true;
    }
    const float fov = 2 * std::atan(height / 2) * 180 / kPi, aspect = width / height;
    float m[16];
    scene::Projection(fov, aspect, nearPlane, farPlane, m);
    m[8] = (e.tanRight + e.tanLeft) / width;
    m[9] = (e.tanUp + e.tanDown) / height;
    PutRows(locals, kRowsProjection, m);
    // What the node says of its view to the parts of the game that measure sizes on the screen.
    *Floats(camera, scene::kFov) = fov;
    *Floats(camera, scene::kAspect) = aspect;
}

// Each call of a camera node's UpdateProjection: `returns` is where the call's return address is, `view`
// and `frame` are the caller's edi and ebp, which only mean something in the callers known here: in
// SetCamera the view, and its stack frame {.., return address, camera, pose, far}.
void __cdecl OnUpdateProjection(BYTE* node, uintptr_t* returns, BYTE* view, uintptr_t* frame) {
    if(*returns != cameraReturn) return;
    BYTE* locals = reinterpret_cast<BYTE*>(returns + 1);
    if(eye >= 0 && node == camera && OwnThread()) {
        const bool cockpit = frame[1] == cockpitReturn;
        EyeProjection(locals, cockpit);
        if(cockpit) cockpit_panels::Begin();
    } else if(frame[1] == preparedReturn && IsMainView(view)) OnPrepared(view, node, reinterpret_cast<scene::Pose*>(frame[3]), locals);
}

__declspec(naked) void HookUpdateProjection() {
    __asm {
        push ecx
        lea eax, [esp + 4]
        push ebp
        push edi
        push eax
        push ecx
        call OnUpdateProjection
        add esp, 16
        pop ecx
        jmp dword ptr [realUpdateProjection]
    }
}

// ---- jobs that run once a frame ----
// The second eye draws the frame again, and some of the engine's render stages wait on a job that is
// signalled once per frame: the first eye used it up, so the second would wait for ever. In the second
// eye pass, a wait on the render thread only takes what is signalled already.
DWORD WINAPI HookWait(DWORD count, const HANDLE* handles, BOOL all, DWORD timeout) {
    if(eye != 1 || reinterpret_cast<uintptr_t>(_ReturnAddress()) != waitReturn || !OwnThread()) return realWait(count, handles, all, timeout);
    const DWORD result = realWait(count, handles, all, 0);
    if(result != WAIT_TIMEOUT) return result;
    static uintptr_t told[16]{};
    void* stack[8]{};
    uintptr_t from = 0; // who called the engine's own waiting function
    for(int i = CaptureStackBackTrace(0, 8, stack, nullptr) - 1; i >= 0; --i)
        if(const auto at = reinterpret_cast<uintptr_t>(stack[i]); at != waitReturn && at >= GetHost().textBegin && at < GetHost().textEnd) from = at;
    for(uintptr_t& seen : told) {
        if(seen == from) break;
        if(seen) continue;
        seen = from;
        Log("stereo: the second eye skips a once-per-frame wait (called from %08x, %lu objects)", unsigned(from), count);
        break;
    }
    return WAIT_OBJECT_0;
}

// ---- shadows ----
// The sun's shadow maps are fitted once a frame, to the game's own view: they hold still when the head
// moves. That view is widened here to both eyes', and the second eye uses the maps the first one drew.
//
// Beside the track you turn far around after a car, to where the maps do not reach any more. There they turn
// after you, but only when you look this far to a side of them.
constexpr float kShadowsTurn = 25 * replay_place::kDegree;
void TurnShadows(scene::Pose& pose) {
    static float turned = 0; // from the way you stand
    const float stands = replay_place::Heading(prepared.place);
    const float looks = std::remainder(replay_place::Heading(prepared.wide.world) - stands, replay_place::kTurn);
    if(std::fabs(std::remainder(looks - turned, replay_place::kTurn)) > kShadowsTurn) turned = looks;
    float world[16];
    replay_place::Stand(prepared.place + 12, stands + turned, world);
    scene::Place(prepared.view, world, pose);
}

void WidenForShadows() {
    scene::Pose& pose = *prepared.poses;
    if(prepared.placed && GetConfig().shadows == 1) TurnShadows(pose);
    float& aspect = *Floats(prepared.node, scene::kAspect);
    const float gameTanY = std::tan(pose.fov / 2);
    const float tanY = (std::max)(prepared.wide.reachY, gameTanY); // never narrower than the game's own view
    constexpr float kWidest = 3; // 72 degrees to a side: farther, for a few headsets, every shadow would get coarse
    const float tanX = (std::max)((std::min)(prepared.wide.reachX, kWidest), gameTanY * prepared.aspect);
    static bool told = false;
    if(!told) Log("stereo: shadows fitted to GRID's camera, %.1f degrees high and %.3f wide for the eyes (GRID's %.1f, %.3f)", 2 * std::atan(tanY) * 180 / kPi, tanX / tanY, pose.fov * 180 / kPi, prepared.aspect);
    told = true;
    prepared.changed = true;
    pose.fov = 2 * std::atan(tanY);
    aspect = tanX / tanY;
    // What throws a shadow keeps the distance GRID gives it, whatever the field of view.
    prepared.shadows = scene::Read<BYTE*>(prepared.view, kViewShadows);
    if(!prepared.shadows) return;
    float& casterDetail = *Floats(prepared.shadows, kShadowsCasterDetail);
    prepared.casterDetail = casterDetail;
    casterDetail = prepared.casterDetailPut = casterDetail * gameTanY / tanY;
}

// What is drawn into the maps is chosen once a frame and used up by drawing it. In the second eye
// Shadows::Render goes on here in the place of drawing them again, as if that had returned 0.
__declspec(naked) void MapsDrawn() {
    __asm {
        mov edi, dword ptr [ebp + 0x0C]
        xor eax, eax
        jmp dword ptr [mapsDrawn]
    }
}

uint32_t __fastcall HookNodeAsk(BYTE* node, void*, BYTE* other, const void* type) {
    const uint32_t result = realNodeAsk(node, nullptr, other, type);
    volatile auto returns = static_cast<volatile uintptr_t*>(_AddressOfReturnAddress());
    const uintptr_t from = *returns;
    if(from == mapsReturn && eye == 1 && OwnThread()) *returns = reinterpret_cast<uintptr_t>(&MapsDrawn);
    else if(from == fitReturn && prepared.fit) {
        prepared.fit = false;
        WidenForShadows();
    }
    return result;
}

// ---- what is shown ----
// Changing its cameras GRID shows another one for a frame or two, and none while it loads a replay. So the last
// picture in 3D stays for a moment before the flat screen comes up, and none is drawn in between.
constexpr ULONGLONG kPassing = 60, kChanging = 2000, kStays = 500, kBreak = 250; // milliseconds
enum class Show { Flat, Eyes, Last, Before }; // Last: the last picture in 3D; Before: the last one on the screen

// Every race begins with some frames from the cockpit, also where an introduction from outside or a film
// comes next: up to a third of a second of them. Until GRID stays with a camera, the loading screen stays.
bool Starting(View view) {
    static struct { View view; ULONGLONG since, seen; } last{};
    const ULONGLONG now = GetTickCount64();
    if(view != last.view || now - last.seen > kBreak) last = {view, now, now};
    last.seen = now;
    if(view == View::None || now - last.since >= (view == View::InCar ? kStays : kPassing)) prepared.starting = false;
    return prepared.starting;
}

Show StereoView() {
    static ULONGLONG leaving = 0;
    const race_camera::Shown& shown = prepared.shown;
    // Its credits and the like GRID plays over the garage, which it goes on drawing as it was.
    const bool film = prepared.sees == View::Garage && prepared.drawn;
    const View view = film ? View::None : prepared.sees;
    prepared.drawn = true;
    if(prepared.starting && Starting(view)) return Show::Before;
    if(PerEye(shownView) && !PerEye(view)) {
        const ULONGLONG now = GetTickCount64();
        if(!leaving) leaving = now;
        const bool changing = shownView != View::Garage && shown.none && !shown.between && GetConfig().stereoReplays;
        if(now - leaving < (changing ? kChanging : kPassing)) return Show::Last;
    }
    leaving = 0;
    if(view != shownView) {
        shownView = view;
        static constexpr const char* kSeen[] = {"none", "in the car", "outside the car", "beside the track", "on a car", "flying after a car", "in the garage"};
        const float *at = prepared.at, *box = prepared.box;
        static unsigned lines = 0;
        if(view == View::None) Log("stereo: %s: flat screen", film ? "a film over the menus" : shown.none ? "no camera" : shown.race ? "no car" : "no race");
        else if(view == View::Garage) Log("stereo: the menus' garage: per eye");
        else if(lines++ < 400)
            Log("stereo: camera \"%s\" %s (%.2f, %.2f up, %.2f along it; its box %.2f..%.2f, %.2f..%.2f, %.2f..%.2f; its body %s): %s", shown.name, kSeen[int(view)],
                at[0], at[1], at[2], box[0], box[3], box[1], box[4], box[2], box[5], prepared.car.bodyShown ? "shown" : "left out", PerEye(view) ? "per eye" : "flat screen");
    }
    return PerEye(shownView) ? Show::Eyes : Show::Flat;
}

// ---- the race HUD and the menus: held back from the eyes, drawn once into their own image ----
void *hudPlugin{}, *menuRenderer{}; // held back this frame (null: none)

uint32_t __fastcall HookHudRender(void* plugin, void*) {
    if(eye >= 0 && OwnThread() && reinterpret_cast<uintptr_t>(_ReturnAddress()) == hudReturn) {
        hudPlugin = plugin;
        return 0;
    }
    return realHudRender(plugin, nullptr);
}

// Not the plugin the overlay pass looks for: it goes on without the menus.
const void* __fastcall HookMenuType(BYTE* plugin, void*) {
    if(eye >= 0 && OwnThread() && reinterpret_cast<uintptr_t>(_ReturnAddress()) == menuReturn) {
        menuRenderer = scene::Read<void*>(plugin, kPluginRenderer);
        return nullptr;
    }
    return realMenuType(plugin, nullptr);
}

void DrawHud(IDirect3DDevice9* device) {
    void *plugin = hudPlugin, *menus = menuRenderer;
    hudPlugin = menuRenderer = nullptr;
    if(!plugin && !menus) return;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> back, target, depth;
    D3DSURFACE_DESC size{};
    if(SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) back->GetDesc(&size);
    IDirect3DSurface9* hud = vr::HudTarget(device, size.Width, size.Height);
    if(!hud) {
        static unsigned failures = 0;
        if(++failures <= 3) Log("stereo: no HUD image (%ux%u); the HUD is not shown", size.Width, size.Height);
        return;
    }
    D3DVIEWPORT9 viewport{};
    device->GetRenderTarget(0, &target);
    device->GetDepthStencilSurface(&depth);
    device->GetViewport(&viewport);
    device->SetRenderTarget(0, hud);
    device->SetDepthStencilSurface(nullptr);
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1, 0);
    const bool opened = SUCCEEDED(device->BeginScene()); // fails while the game's own scene is still open
    hud_blend::Begin(device);
    if(plugin) realHudRender(plugin, nullptr);
    if(menus) {
        device->SetDepthStencilSurface(vr::HudDepth(device));
        renderMenus(menus, nullptr);
    }
    hud_blend::End(device);
    if(opened) device->EndScene();
    device->SetRenderTarget(0, target.Get());
    device->SetDepthStencilSurface(depth.Get());
    device->SetViewport(&viewport);
    vr::MarkHudFrame();
    static bool told[2]{};
    if(plugin && !told[0]) told[0] = true, Log("stereo: the race HUD drawn into its own %ux%u image", size.Width, size.Height);
    if(menus && !told[1]) told[1] = true, Log("stereo: the race's menus drawn into the HUD's image");
}

// ---- the pictures ----
Microsoft::WRL::ComPtr<IDirect3DSurface9> resolved; // the back buffer without antialiasing, at its own size
D3DSURFACE_DESC resolvedSize{};

bool CopyToEye(IDirect3DDevice9* device, const vr::Eye& e) {
    Microsoft::WRL::ComPtr<IDirect3DSurface9> back;
    if(FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) return false;
    D3DSURFACE_DESC size{};
    back->GetDesc(&size);
    if(size.MultiSampleType == D3DMULTISAMPLE_NONE) return SUCCEEDED(device->StretchRect(back.Get(), nullptr, e.target, nullptr, D3DTEXF_LINEAR));
    // Antialiased at the eye's size and format: straight into the eye's image. Otherwise through one of
    // the back buffer's own size.
    if(size.Width == e.width && size.Height == e.height && size.Format == D3DFMT_A8R8G8B8) {
        resolved.Reset();
        return SUCCEEDED(device->StretchRect(back.Get(), nullptr, e.target, nullptr, D3DTEXF_NONE));
    }
    if(resolved && (resolvedSize.Width != size.Width || resolvedSize.Height != size.Height || resolvedSize.Format != size.Format)) resolved.Reset();
    if(!resolved) {
        const HRESULT made = device->CreateRenderTarget(size.Width, size.Height, size.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved, nullptr);
        Log("stereo: resolve image %ux%u format %d: %s", size.Width, size.Height, size.Format, SUCCEEDED(made) ? "ok" : "FAILED");
        if(FAILED(made)) return false;
        resolved->GetDesc(&resolvedSize);
    }
    return SUCCEEDED(device->StretchRect(back.Get(), nullptr, resolved.Get(), nullptr, D3DTEXF_NONE)) &&
           SUCCEEDED(device->StretchRect(resolved.Get(), nullptr, e.target, nullptr, D3DTEXF_LINEAR));
}

// ---- View::Draw ----
struct { double total, first; unsigned count; } passes{};
void ReportTimes(double ms, double first) {
    lastPassMs = ms;
    passes.total += ms;
    passes.first += first;
    if(++passes.count < 600) return;
    const double each = passes.total / passes.count, one = passes.first / passes.count, gpu = perf::GpuMs(); // the last while the frame rate is shown
    char card[48]{};
    if(gpu >= 0) sprintf_s(card, ", the graphics card %.2f ms", gpu);
    Log("stereo: eye passes %.2f ms a frame%s (the first %.2f with the shadow maps, the second %.2f)", each, card, one, each - one);
    double parts[perf::kParts];
    if(perf::GpuParts(parts))
        Log("stereo: the graphics card's time: %.2f ms once for both eyes (reflections, mirrors), %.2f the first eye with the shadow maps, %.2f the second, %.2f after them",
            parts[perf::Shared], parts[perf::FirstEye], parts[perf::SecondEye], parts[perf::After]);
    passes = {};
}

// The game's own picture, with its own camera also where the frame was prepared for the eyes.
uint32_t DrawFlat(BYTE* view, void* context, const scene::Pose* a, const scene::Pose* b, BYTE* node) {
    eye_motion::Forget();
    front_end::PutBack();
    if(prepared.changed && a == prepared.poses)
        for(int i = 0; i < 2; ++i) {
            scene::Place(view, prepared.game, prepared.poses[i]);
            prepared.poses[i].fov = prepared.gameFov;
        }
    return realDraw(view, nullptr, context, a, b, node);
}

#ifdef GRID1VR_TEST_HOOKS
struct DrawingMain {
    DrawingMain() { InterlockedIncrement(&drawingMain); }
    ~DrawingMain() { InterlockedDecrement(&drawingMain); }
};
#endif

struct MenusCarried { // for as long as a frame is drawn
    ~MenusCarried() { front_end::PutBack(); }
};

uint32_t __fastcall HookDraw(BYTE* view, void*, void* context, const scene::Pose* a, const scene::Pose* b, BYTE* node) {
    IDirect3DDevice9* device = ObservedDevice();
    if(eye >= 0 || !device || !b || !IsMainView(view)) return realDraw(view, nullptr, context, a, b, node);
    const MenusCarried menus;
#ifdef GRID1VR_TEST_HOOKS
    const DrawingMain drawing;
#endif
    const bool known = view == prepared.view && a == prepared.poses; // else a view that was not prepared
    if(!known) scene::ToWorld(view, *b, prepared.game);
    eye_shaders::Viewer(device, prepared.game + 12);
    const Show show = !known || !node || node != scene::CameraOf(view) ? Show::Flat : StereoView();
    if(show == Show::Last && vr::RepeatStereoFrame()) {
        detail::OnMissedFrame();
        return DrawFlat(view, context, a, b, node);
    }
    if(show != Show::Eyes) {
        if(show == Show::Before) vr::RepeatScreen();
        detail::OnFlatFrame();
        steady_cockpit::Reset();
        return DrawFlat(view, context, a, b, node);
    }
    if(prepared.newRace) vr::RecenterNext();
    prepared.newRace = false;
    const bool garage = shownView == View::Garage;
    seated = shownView == View::InCar || (shownView == View::Riding && prepared.shown.onCar && prepared.yours);
    if(!vr::GetStereoEyes(device, eyes, seated, garage)) {
        detail::OnMissedFrame();
        return DrawFlat(view, context, a, b, node);
    }
    drawThread = GetCurrentThreadId();
    static View before = View::None;
    if(prepared.cut || shownView != before) {
        steady_cockpit::Reset();
        eye_motion::Forget();
        before = shownView;
    }
    const float(&game)[16] = prepared.game;
    float head[16];
    memcpy(head, prepared.placed ? prepared.place : game, sizeof head);
    if(shownView == View::InCar || shownView == View::Riding)
        steady_cockpit::Apply(prepared.car, head, race_pause::Held() || prepared.shown.paused, car_forces::Now());
    float level[16];
    steady_cockpit::LevelTurn(level);
    // The first frame in 3D was still prepared for GRID's own view: that is much less than you see, and beside the
    // track only what its lens shows. It is left out, and the next one is for your head.
    static bool leftOut = false;
    if(prepared.forHead || (!GetConfig().cullHead && !prepared.placed)) leftOut = false;
    else if(!leftOut) {
        leftOut = true;
        detail::OnStereoFrame(eyes, level);
        if(!vr::RepeatStereoFrame()) vr::RepeatScreen();
        return DrawFlat(view, context, a, b, node);
    }

    float each[2][16], middle[3];
    for(int index = 0; index < 2; ++index) matrix::Multiply(eyes[index].eyePose, head, each[index]);
    for(int axis = 0; axis < 3; ++axis) middle[axis] = (each[0][12 + axis] + each[1][12 + axis]) / 2;
    eye_shaders::Viewer(device, middle); // one place for both eyes, so a leaf is the same thing in both
    head_sound::Head(game, each[0], each[1]);

    uint32_t result = 0;
    bool copied = true;
    double first = 0;
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    camera = node;
    float& viewNear = *Floats(view, scene::kViewNear); // drawing the car's interior leaves its own there
    const float gameNear = viewNear, nearPlane = PlaceNear(gameNear, *Floats(node, scene::kFar));
    for(int index = 0; index < 2 && !result; ++index) {
        eye = index;
        perf::Begin(index ? perf::SecondEye : perf::FirstEye);
        viewNear = nearPlane;
        const vr::Eye& e = eyes[index];
        const float(&world)[16] = each[index];
        scene::Pose pose;
        memcpy(&pose, b, sizeof pose);
        scene::Place(view, world, pose);
        pose.fov = 2 * std::atan((e.tanUp - e.tanDown) / 2);
        eye_motion::Before(view, index);
        // Beside the track there is no dark cockpit around you: as bright as what you look at asks for. In the garage as bright as
        // ahead of you, where GRID has its lights and its letters.
        if(index == 0 && garage) exposure::Begin(prepared.place, prepared.gameFov, world, e);
        else if(index == 0) exposure::Begin(prepared.placed ? world : game, prepared.placed ? kPlaceFov : prepared.gameFov, world, e);
        result = realDraw(view, nullptr, context, &pose, &pose, node); // sets the camera itself, through HookUpdateProjection
        cockpit_panels::End();
        exposure::End();
        eye_motion::After(view, index);
        copied &= CopyToEye(device, e);
        if(index == 0) first = Milliseconds(start);
    }
    eye = -1;
    camera = nullptr;
    perf::Begin(perf::After);
    ReportTimes(Milliseconds(start), first);
    if(prepared.placed) viewNear = gameNear;
    setCamera(view, nullptr, node, b, *Floats(node, scene::kFar)); // as the game's own drawing leaves it
    detail::OnStereoFrame(eyes, level);
    name_tags::OnStereoFrame(eyes, game, prepared.gameFov, head);
    if(result) {
        Log("stereo: GRID could not draw an eye (%u)", result);
        return result;
    }
    DrawHud(device);
    if(!copied) {
        static unsigned failures = 0;
        if(++failures <= 3) Log("stereo: copying an eye's image failed");
        return result;
    }
    vr::MarkStereoFrame(prepared.light, garage ? &prepared.menus : nullptr);
    lastStereoTick = GetTickCount64();
    if(++stereoFrames == 1) {
        const vr::Eye& e = eyes[0];
        Log("stereo: first VR frame (%ux%u eyes, left eye's tangents left %.3f right %.3f up %.3f down %.3f, %.4f m from the middle)", e.width, e.height, e.tanLeft,
            e.tanRight, e.tanUp, e.tanDown, e.eyePose[12]);
    }
    return result;
}

} // namespace

double EyePassMs() noexcept { return lastPassMs; }
#ifdef GRID1VR_TEST_HOOKS
void TestPlace(int number) noexcept { testPlace = number; }
void TestPlaceCut(int centimetres) noexcept { kPlaceCut = centimetres / 100.0f; }
void TestEyes(int centimetres) noexcept { testEyes = centimetres / 100.0f; }
void TestSoft(bool soft) noexcept { testSoft = soft; }
void TellFlight(bool tell) noexcept { tellFlight = tell; }
void TimesFromNow() noexcept { passes = {}; }
#endif
const char* Unavailable() noexcept { return realDraw ? nullptr : unavailable; }
bool Drawing() noexcept { return eye >= 0; }
bool SecondEye() noexcept { return eye == 1 && OwnThread(); }
bool Recent() noexcept { return lastStereoTick && GetTickCount64() - lastStereoTick <= 1000; }
bool InCar() noexcept { return Recent() && PerEye(shownView) && seated; }
#ifdef GRID1VR_TEST_HOOKS
bool InGarage() noexcept { return shownView == View::Garage && !testSoft; }
#else
bool InGarage() noexcept { return shownView == View::Garage; }
#endif

bool EyeFrustum(float& sx, float& sy, float& ox, float& oy) noexcept {
    if(eye < 0 || !OwnThread()) return false;
    const vr::Eye& e = eyes[eye];
    sx = (e.tanRight - e.tanLeft) / 2;
    sy = (e.tanUp - e.tanDown) / 2;
    ox = (e.tanRight + e.tanLeft) / 2;
    oy = (e.tanUp + e.tanDown) / 2;
    return sx > 0 && sy > 0;
}

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.vr) return;
    if(!GetHost().supported) {
        unavailable = "this grid.exe is not known";
        return;
    }
    if(!config.stereo) {
        Log("stereo: off (GRID1VR_STEREO=0); VR uses the virtual screen");
        unavailable = "GRID1VR_STEREO=0";
        return;
    }
    if(!race_camera::Install()) {
        unavailable = "GRID's race camera could not be told";
        Log("stereo: not available; VR uses the virtual screen");
        return;
    }
    const build::Site parts[] = {*ForBuild(kSetCamera), *ForBuild(kCameraLast), *ForBuild(kCameraWrites), *ForBuild(kMaps), *ForBuild(kWait)};
    mainViewVtable = *ForBuild(kMainViewVtable);
    preparedReturn = *ForBuild(kPreparedReturn);
    cockpitReturn = *ForBuild(kCockpitReturn);
    cameraReturn = parts[1].at + kCameraLastReturns;
    mapsReturn = parts[3].at + kMapsReturns;
    mapsDrawn = parts[3].at + kMapsDrawn;
    waitReturn = parts[4].at + kWaitReturns;
    // View::Draw last: it is only attached to once what it needs is in place.
    if(build::MatchesAll("stereo", parts)) {
        setCamera = reinterpret_cast<SetCameraFn>(parts[0].at);
        if(!SwapSlotRaw(ForBuild(kUpdateProjection), "stereo: Camera::UpdateProjection", reinterpret_cast<void*>(&HookUpdateProjection), reinterpret_cast<void**>(&realUpdateProjection)) ||
           !SwapSlot(ForBuild(kNodeAsk), "stereo: the shadows", &HookNodeAsk, &realNodeAsk) ||
           !SwapImport(ForBuild(kWaitImport), "WaitForMultipleObjects", "stereo: the engine's waits", &HookWait, &realWait) ||
           !SwapSlot(ForBuild(kDraw), "stereo: View::Draw", &HookDraw, &realDraw))
            realDraw = nullptr;
    }
    if(!realDraw) {
        unavailable = "GRID's race drawing could not be taken over";
        Log("stereo: not available; VR uses the virtual screen");
        return;
    }
    // Without these the HUD and the menus stay in the eyes.
    hudReturn = *ForBuild(kHudReturn);
    if(!SwapSlot(ForBuild(kHudRender), "stereo: OSDPlugin::Render", &HookHudRender, &realHudRender)) realHudRender = nullptr;
    menuReturn = ForBuild(kMenus)->at + kMenuTypeReturns;
    renderMenus = GameFunction<RenderFn>(ForBuild(kMenuRender), "stereo: FERenderer::Render");
    if(renderMenus && build::MatchesAll("stereo: the menus over a race", ForBuild(kMenus), 1)) SwapSlot(ForBuild(kMenuType), "stereo: FERenderPlugin's type", &HookMenuType, &realMenuType);
    const build::Site fit[] = {*ForBuild(kFit), *ForBuild(kCasterDetail)};
    if(!config.shadows) Log("stereo: the sun's shadows stay fitted to GRID's own view (GRID1VR_SHADOWS=0)");
    else if(build::MatchesAll("stereo: the shadows' fit", fit)) fitReturn = fit[0].at + kFitReturns;
    eye_motion::Install();
    detail::Install();
    if(config.stereoReplays) track_road::Install();
}

void OnReset() noexcept {
    resolved.Reset();
}

} // namespace grid1vr::stereo
