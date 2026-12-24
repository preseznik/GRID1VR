#include "stereo.h"
#include "cockpit_panels.h"
#include "exposure.h"
#include "eye_motion.h"
#include "eye_shaders.h"
#include "head_sound.h"
#include "hud_blend.h"
#include "matrix.h"
#include "name_tags.h"
#include "perf_display.h"
#include "race_camera.h"
#include "race_pause.h"
#include "scene.h"
#include "steady_cockpit.h"
#include "table_hook.h"
#include "view_detail.h"
#include "wheel_rotation.h"
#include <algorithm>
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
// Per eye, View::Draw runs in full with a pose moved to the eye. View::SetCamera, which it calls for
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

// ---- the camera ----
// What the update thread leaves with the frame it has prepared; the render thread draws it afterwards.
struct Prepared {
    race_camera::Shown shown; // the camera GRID shows
    bool haveCar = false;
    scene::Car car{};
    float aspect = 0;        // the game's own picture
    bool forHead = false;    // prepared for the head's view
    detail::WideView wide{}; // that view
    bool fit = false;        // the shadow maps are still to be fitted
    BYTE *view{}, *node{};
    scene::Pose* pose{};     // GRID's camera in this frame, kept in the view
    float gameFov = 0;       // its own field of view where that was changed for the shadows, else 0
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

// A race is a new one after the garage or a loading screen. After a replay, a Flashback or a restart the one
// of before goes on.
void NoteRace() {
    static bool known = false;
    prepared.shown = race_camera::Now();
    if(prepared.shown.between) known = false;
    if(!prepared.shown.race || known) return;
    known = prepared.newRace = prepared.starting = true;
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

// The update thread has the main view's camera for the next frame: `locals` are SetCamera's variables.
void OnPrepared(BYTE* view, BYTE* node, scene::Pose* pose, BYTE* locals) {
#ifdef GRID1VR_TEST_HOOKS
    if(drawingMain && InterlockedIncrement(&overlaps) <= 3) Log("stereo: a frame is prepared while one is drawn (%ld so far)", overlaps);
#endif
    if(prepared.shadows && prepared.shadows == scene::Read<BYTE*>(view, kViewShadows)) {
        float& casterDetail = *Floats(prepared.shadows, kShadowsCasterDetail);
        if(casterDetail == prepared.casterDetailPut) casterDetail = prepared.casterDetail;
    }
    prepared.shadows = nullptr;
    prepared.view = view;
    prepared.node = node;
    prepared.pose = pose;
    prepared.gameFov = 0;
    NoteRace();
    prepared.haveCar = scene::PlayerCar(prepared.car);
    NoteRestart();
    prepared.aspect = *Floats(node, scene::kAspect);
    float game[16], matrix[16];
    scene::ToWorld(view, *pose, game);
    detail::OnPrepared();
    wheel_rotation::OnPrepared();
    prepared.forHead = prepared.fit = detail::HeadView(game, prepared.wide);
    if(!prepared.forHead) return;
    const detail::WideView& wide = prepared.wide;
    scene::Projection(wide.fov, wide.aspect, *Floats(node, scene::kNear), *Floats(node, scene::kFar), matrix);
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
void WidenForShadows() {
    scene::Pose& pose = *prepared.pose;
    float& aspect = *Floats(prepared.node, scene::kAspect);
    const float gameTanY = std::tan(pose.fov / 2);
    const float tanY = (std::max)(prepared.wide.reachY, gameTanY); // never narrower than the game's own view
    constexpr float kWidest = 3; // 72 degrees to a side: farther, for a few headsets, every shadow would get coarse
    const float tanX = (std::max)((std::min)(prepared.wide.reachX, kWidest), gameTanY * prepared.aspect);
    static bool told = false;
    if(!told) Log("stereo: shadows fitted to GRID's camera, %.1f degrees high and %.3f wide for the eyes (GRID's %.1f, %.3f)", 2 * std::atan(tanY) * 180 / kPi, tanX / tanY, pose.fov * 180 / kPi, prepared.aspect);
    told = true;
    prepared.gameFov = pose.fov;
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

// ---- which camera the race shows ----
// In the car or on it (cockpit, dashboard, bonnet, bumper): GRID says that it shows such a view of the
// player's car, and its camera is there, not still on its way: inside the car's box, grown by kCarMargin.
// The menus' garage has the same car and view with a camera of its own, and is not a race. Everything
// else in a race, chase cameras, flybys, replays, is outside: on the flat screen, unless
// GRID1VR_STEREO_OUTSIDE=1.
//
// Changing its cameras GRID shows another one for a frame or two. So the last picture in 3D stays for a
// moment before the flat screen comes up, and none is drawn in between.
constexpr float kCarMargin = 0.75f, kCarMarginToLeave = 1.5f;
constexpr ULONGLONG kPassing = 60, kStays = 500, kBreak = 250; // milliseconds
enum class Show { Flat, Eyes, Last, Before }; // Last: the last picture in 3D; Before: the last one on the screen
enum class View { None, InCar, Outside };
View shownView = View::None;
bool PerEye(View view) { return view == View::InCar || (view == View::Outside && GetConfig().stereoOutside); }

View Classify(const scene::Car* car, const float* world, float (&local)[3], float (&box)[6]) {
    if(!prepared.shown.race || !car) return View::None;
    const float d[3] = {world[12] - car->world[12], world[13] - car->world[13], world[14] - car->world[14]};
    bool valid = true;
    for(int axis = 0; axis < 3; ++axis) {
        const float* row = car->world + axis * 4;
        const float length = std::sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
        local[axis] = length > 0 ? (d[0] * row[0] + d[1] * row[1] + d[2] * row[2]) / length : 0;
        box[axis] = car->boxMin[axis];
        box[3 + axis] = car->boxMax[axis];
        valid = valid && std::isfinite(box[axis]) && std::isfinite(box[3 + axis]) && box[axis] < box[3 + axis] && box[3 + axis] - box[axis] < 15;
    }
    if(!valid) { // a car-sized box around its origin
        constexpr float usual[6] = {-1.2f, -0.5f, -2.6f, 1.2f, 2.0f, 2.6f};
        memcpy(box, usual, sizeof usual);
    }
    if(!prepared.shown.onCar) return View::Outside;
    const float margin = shownView == View::InCar ? kCarMarginToLeave : kCarMargin;
    for(int axis = 0; axis < 3; ++axis)
        if(local[axis] < box[axis] - margin || local[axis] > box[3 + axis] + margin) return View::Outside;
    return View::InCar;
}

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

Show StereoView(const scene::Car* car, const float* world) {
    static ULONGLONG leaving = 0;
    float local[3]{}, box[6]{};
    const View view = Classify(car, world, local, box);
    if(prepared.starting && Starting(view)) return Show::Before;
    if(PerEye(shownView) && !PerEye(view)) {
        const ULONGLONG now = GetTickCount64();
        if(!leaving) leaving = now;
        if(now - leaving < kPassing) return Show::Last;
    }
    leaving = 0;
    if(view != shownView) {
        shownView = view;
        static unsigned lines = 0;
        if(view == View::None) Log("stereo: %s: flat screen", prepared.shown.race ? "no car" : "no race");
        else if(lines++ < 400)
            Log("stereo: camera \"%s\" %s the car (%.2f, %.2f up, %.2f along it; its box %.2f..%.2f, %.2f..%.2f, %.2f..%.2f; its body %s): %s", prepared.shown.name,
                view == View::InCar ? "in" : "outside", local[0], local[1], local[2], box[0], box[3], box[1], box[4], box[2], box[5],
                car->bodyShown ? "shown" : "left out", PerEye(view) ? "per eye" : "flat screen");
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
    if(menus) renderMenus(menus, nullptr);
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

// The game's own picture. The shadow maps' wider fit of a frame that was prepared for the eyes ends here.
uint32_t DrawFlat(BYTE* view, void* context, const scene::Pose* a, const scene::Pose* b, BYTE* node) {
    eye_motion::Forget();
    if(prepared.gameFov > 0 && a == prepared.pose) prepared.pose->fov = prepared.gameFov;
    return realDraw(view, nullptr, context, a, b, node);
}

#ifdef GRID1VR_TEST_HOOKS
struct DrawingMain {
    DrawingMain() { InterlockedIncrement(&drawingMain); }
    ~DrawingMain() { InterlockedDecrement(&drawingMain); }
};
#endif

uint32_t __fastcall HookDraw(BYTE* view, void*, void* context, const scene::Pose* a, const scene::Pose* b, BYTE* node) {
    IDirect3DDevice9* device = ObservedDevice();
    if(eye >= 0 || !device || !b || !IsMainView(view)) return realDraw(view, nullptr, context, a, b, node);
#ifdef GRID1VR_TEST_HOOKS
    const DrawingMain drawing;
#endif
    float head[16];
    scene::ToWorld(view, *b, head);
    eye_shaders::Viewer(device, head + 12);
    const Show show = !node || node != scene::CameraOf(view) ? Show::Flat : StereoView(prepared.haveCar ? &prepared.car : nullptr, head);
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
    if(!vr::GetStereoEyes(device, eyes)) {
        detail::OnMissedFrame();
        return DrawFlat(view, context, a, b, node);
    }
    drawThread = GetCurrentThreadId();
    float game[16];
    memcpy(game, head, sizeof game);
    if(shownView != View::InCar) steady_cockpit::Reset();
    else if(prepared.haveCar) steady_cockpit::Apply(prepared.car, head, race_pause::Held());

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
    const float nearPlane = *Floats(view, scene::kViewNear); // drawing the car's interior leaves its own there
    for(int index = 0; index < 2 && !result; ++index) {
        eye = index;
        perf::Begin(index ? perf::SecondEye : perf::FirstEye);
        *Floats(view, scene::kViewNear) = nearPlane;
        const vr::Eye& e = eyes[index];
        const float(&world)[16] = each[index];
        scene::Pose pose;
        memcpy(&pose, b, sizeof pose);
        scene::Place(view, world, pose);
        pose.fov = 2 * std::atan((e.tanUp - e.tanDown) / 2);
        eye_motion::Before(view, index);
        if(index == 0) exposure::Begin(game, prepared.gameFov > 0 ? prepared.gameFov : b->fov, world, e);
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
    setCamera(view, nullptr, node, b, *Floats(node, scene::kFar)); // as the game's own drawing leaves it
    float level[16];
    steady_cockpit::LevelTurn(level);
    detail::OnStereoFrame(eyes, level);
    name_tags::OnStereoFrame(eyes, game, prepared.gameFov > 0 ? prepared.gameFov : b->fov, head);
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
    vr::MarkStereoFrame();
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
void TimesFromNow() noexcept { passes = {}; }
#endif
const char* Unavailable() noexcept { return realDraw ? nullptr : unavailable; }
bool Drawing() noexcept { return eye >= 0; }
bool SecondEye() noexcept { return eye == 1 && OwnThread(); }
bool Recent() noexcept { return lastStereoTick && GetTickCount64() - lastStereoTick <= 1000; }
bool InCar() noexcept { return Recent() && shownView == View::InCar; }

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
}

void OnReset() noexcept {
    resolved.Reset();
}

} // namespace grid1vr::stereo
