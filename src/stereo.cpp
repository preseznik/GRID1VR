#include "stereo.h"
#include "desktop_mirror.h"
#include "hook_site.h"
#include "matrix.h"
#include "scene.h"
#include "steady_cockpit.h"
#include "view_detail.h"
#include <algorithm>
#include <cstdio>
#include <intrin.h>
#include <iterator>

// Per-eye stereo for GRID's race.
//
// The render thread draws the world once per frame through the main view's View::Draw: the shadow
// maps, the world, the effects chain, and the finished picture into the back buffer, the race HUD and
// the menus over it. The view's camera is a camera node (scene.h) whose matrices do not change while
// the world is drawn.
//
// Per eye, View::Draw runs in full with the camera moved to the eye and given the eye's own field of
// view, and its result is copied into the eye's image. The camera is put back when both eyes are
// drawn. The game's frame before it (the simulation, the sounds, the choice of what to draw) runs
// once, so both eyes show the same moment. The race HUD and the menus are held back from the eyes and
// drawn once into their own image, a panel in the cockpit (DrawHud).
//
// Camera::UpdateProjection rebuilds a camera's projection from its field of view, aspect and planes;
// Camera::UpdateViewMatrices its view matrices from its world and projection. The game calls both while
// it draws, so the eye's values are put in again there.
namespace grid1vr::stereo {
namespace {

using scene::Floats;
constexpr float kPi = 3.14159265f;

constexpr build::Site kDraw[build::Count] = {{0, ""}};              // View::Draw, thiscall(view, a, b, c)
constexpr uintptr_t kMainViewVtable[build::Count] = {0};
constexpr build::Site kUpdateView[build::Count] = {{0, ""}};        // Camera::UpdateViewMatrices, thiscall
constexpr build::Site kUpdateProjection[build::Count] = {{0, ""}};  // Camera::UpdateProjection, thiscall
// WaitOnSyncObjects(objects, count, timeout, waitAll, index), stdcall: waits on the handles of the
// engine's sync objects (an object's vtable slot 3 returns its handle); throws on a timeout.
constexpr build::Site kWait[build::Count] = {{0, ""}};
// PluginManager::Render(plugin), thiscall: a plugin's render stage when it is running. The overlay
// pass calls it for the race HUD (OSDPlugin); the call returns to kOsdReturn.
constexpr build::Site kRenderPlugin[build::Count] = {{0, ""}};
constexpr uintptr_t kOsdReturn[build::Count] = {0};
// FERenderer::Render, thiscall: the front end's screens (pause, start and results menus in a race),
// called by the same overlay pass.
constexpr build::Site kMenuRender[build::Count] = {{0, ""}};
constexpr uintptr_t kMenuReturn[build::Count] = {0};
// Shadows::Render(frame, camera, viewData, scene), thiscall, called by View::Draw: fits the sun's
// cascades to the camera's frustum and draws them.
constexpr build::Site kShadows[build::Count] = {{0, ""}};
// Inside it, once the cascades are drawn: the camera's world, view, field of view and aspect are read
// for the receivers' matrices (view space to each cascade) of the main pass. Those are the eye's.
constexpr build::Site kShadowReceivers[build::Count] = {{0, ""}};
// Shadows::DrawCascade, thiscall with 8 arguments, once per cascade; 0: done.
constexpr build::Site kShadowCascade[build::Count] = {{0, ""}};

using DrawFn = uint32_t(__fastcall*)(void* view, void* edx, uint32_t a, uint32_t b, uint32_t c);
using CameraFn = uint32_t(__fastcall*)(BYTE* camera, void* edx);
using WaitFn = uint32_t(__stdcall*)(void** objects, uint32_t count, uint32_t timeout, uint32_t waitAll, uint32_t* index);
using RenderPluginFn = uint32_t(__fastcall*)(void* manager, void* edx, void* plugin);
using MenuRenderFn = uint32_t(__fastcall*)(void* renderer, void* edx);
using ShadowsFn = uint32_t(__fastcall*)(void* self, void* edx, uint32_t frame, BYTE* camera, uint32_t data, uint32_t scene);
using CascadeFn = uint32_t(__fastcall*)(void* self, void* edx, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
DrawFn realDraw{};
CameraFn realUpdateView{}, realUpdateProjection{};
WaitFn realWait{};
RenderPluginFn realRenderPlugin{};
MenuRenderFn realMenuRender{};
ShadowsFn realShadows{};
CascadeFn realCascade{};
void* realShadowReceivers{};
uintptr_t mainViewVtable = 0, osdReturn = 0, menuReturn = 0;
const char* unavailable = "the renderer has not set up 3D";

// ---- the frame being drawn per eye ----
int eye = -1;               // the eye being drawn, -1 outside the eye passes
DWORD drawThread = 0;       // the thread that draws it
BYTE* camera{};             // the race's camera node during the eye passes
BYTE* raceCamera{};         // the same, kept after them
float eyeWorld[16]{};       // the pose of the eye being drawn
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
bool shadowFit = false;     // the camera holds the shadows' camera (below), not the eye's

void EyeProjection() {
    const vr::Eye& e = eyes[eye];
    float* m = Floats(camera, scene::kProjection);
    m[0] = 2 / (e.tanRight - e.tanLeft);
    m[5] = 2 / (e.tanUp - e.tanDown);
    m[8] = (e.tanRight + e.tanLeft) / (e.tanRight - e.tanLeft);
    m[9] = (e.tanUp + e.tanDown) / (e.tanUp - e.tanDown);
    // The cockpit's near plane (GRID1VR_NEAR_CM): leaning towards a pillar or the door cuts into it.
    // Closer for the car's interior only, which the game draws with a near plane of its own.
    const float nearPlane = *Floats(camera, scene::kNear), farPlane = *Floats(camera, scene::kFar);
    const float want = GetConfig().nearCm / 100.0f;
    if(want > 0 && nearPlane <= 0.15f && want < nearPlane && farPlane > nearPlane) {
        m[10] = -(farPlane + want) / (farPlane - want);
        m[14] = -2 * farPlane * want / (farPlane - want);
        static bool told = false;
        if(!told) Log("stereo: the cockpit's near plane at %.1f cm (GRID's %.1f cm)", want * 100, nearPlane * 100);
        told = true;
    }
}

uint32_t __fastcall HookUpdateView(BYTE* node, void*) {
    if(eye >= 0 && !shadowFit && node == camera) memcpy(camera + scene::kWorld, eyeWorld, sizeof eyeWorld); // in case the game wrote its own
    return realUpdateView(node, nullptr);
}

uint32_t __fastcall HookUpdateProjection(BYTE* node, void*) {
    const uint32_t result = realUpdateProjection(node, nullptr);
    if(eye >= 0 && !shadowFit && node == camera) {
        EyeProjection();
        HookUpdateView(camera, nullptr); // view x projection with the eye's projection
    }
    return result;
}

// ---- jobs that run once a frame ----
// The second eye draws the frame again, and some of the engine's render stages wait on a job that is
// signalled once per frame: the first eye used it up, so the second would wait for ever. In the second
// eye pass, a wait on the render thread only takes what is signalled already.
uint32_t __stdcall HookWait(void** objects, uint32_t count, uint32_t timeout, uint32_t waitAll, uint32_t* index) {
    if(eye != 1 || !OwnThread() || !count || count > MAXIMUM_WAIT_OBJECTS) return realWait(objects, count, timeout, waitAll, index);
    HANDLE handles[MAXIMUM_WAIT_OBJECTS];
    for(uint32_t i = 0; i < count; ++i)
        handles[i] = reinterpret_cast<HANDLE(__fastcall*)(void*, void*)>((*static_cast<void***>(objects[i]))[3])(objects[i], nullptr);
    const BOOL all = (waitAll & 0xFF) != 0;
    const DWORD result = WaitForMultipleObjects(count, handles, all, 0);
    if(result == WAIT_TIMEOUT) {
        static uintptr_t told[16]{};
        const auto from = reinterpret_cast<uintptr_t>(_ReturnAddress());
        for(uintptr_t& seen : told) {
            if(seen == from) break;
            if(seen) continue;
            seen = from;
            Log("stereo: the second eye skips a once-per-frame wait (called from %08x, %u objects)", unsigned(from), count);
            break;
        }
    }
    if(!all && index) *index = result < WAIT_OBJECT_0 + count ? result - WAIT_OBJECT_0 : 0;
    return 0;
}

// ---- shadows ----
// Fitted per eye, the sun's shadow maps would crawl as the head turns and differ between the eyes. They
// are fitted once a frame to the game's own camera, its field of view widened to both eyes', and the
// second eye uses the maps the first one drew. The receivers' matrices are the eye's.
scene::CameraState shadowCamera, eyeCamera; // the fit's camera; the eye's while the fit's stands in for it
bool shadowCameraReady = false;
double shadowMs[2]{};

void BuildShadowCamera() {
    shadowCameraReady = false;
    if(!realShadows) return;
    float tanX = 0, tanY = 0;
    for(const vr::Eye& e : eyes) {
        tanX = (std::max)({tanX, std::fabs(e.tanLeft), std::fabs(e.tanRight)});
        tanY = (std::max)({tanY, std::fabs(e.tanUp), std::fabs(e.tanDown)});
    }
    if(tanX <= 0 || tanY <= 0) return;
    float& fov = *Floats(camera, scene::kFov);
    float& aspect = *Floats(camera, scene::kAspect);
    const float gameFov = fov, gameAspect = aspect, gameTanY = std::tan(fov * 0.5f * kPi / 180);
    tanY = (std::max)(tanY, gameTanY); // never narrower than the game's own view
    tanX = (std::max)(tanX, gameTanY * gameAspect);
    fov = 2 * std::atan(tanY) * 180 / kPi;
    aspect = tanX / tanY;
    realUpdateProjection(camera, nullptr);
    realUpdateView(camera, nullptr);
    shadowCamera.Take(camera);
    fov = gameFov;
    aspect = gameAspect;
    shadowCameraReady = true;
}

// From ShadowReceiverStub, inside Shadows::Render: the maps are done, the receivers follow.
void __stdcall OnShadowReceivers() {
    if(!shadowFit || !OwnThread()) return;
    eyeCamera.Put(camera);
    shadowFit = false;
}

__declspec(naked) void ShadowReceiverStub() {
    __asm {
        pushad
        pushfd
        call OnShadowReceivers
        popfd
        popad
        jmp dword ptr [realShadowReceivers]
    }
}

uint32_t __fastcall HookCascade(void* self, void*, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t h) {
    if(eye == 1 && shadowFit && OwnThread()) {
        static bool told = false;
        if(!told) Log("stereo: the second eye uses the first eye's shadow maps (GRID1VR_SHADOWS_ONCE=0 draws them per eye)");
        told = true;
        return 0;
    }
    return realCascade(self, nullptr, a, b, c, d, e, f, g, h);
}

uint32_t __fastcall HookShadows(void* self, void*, uint32_t frame, BYTE* node, uint32_t data, uint32_t scene) {
    if(eye < 0 || node != camera || !shadowCameraReady || !realShadowReceivers || !OwnThread()) return realShadows(self, nullptr, frame, node, data, scene);
    eyeCamera.Take(camera);
    shadowCamera.Put(camera);
    shadowFit = true;
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    const uint32_t result = realShadows(self, nullptr, frame, node, data, scene);
    shadowMs[eye] += Milliseconds(start);
    shadowFit = false;
    eyeCamera.Put(camera);
    static bool told = false;
    if(!told) Log("stereo: shadows fitted to GRID's camera (%.1f degrees high, aspect %.3f), not the eyes", shadowCamera.Value(scene::kFov), shadowCamera.Value(scene::kAspect));
    told = true;
    return result;
}

// ---- which camera the race shows ----
// In the car (cockpit, dashboard, bonnet, bumper): the camera is inside the player's car's box, grown by
// kCarMargin. Chase cameras, flybys and replays are outside it: on the flat screen, unless
// GRID1VR_STEREO_OUTSIDE=1. A change counts once it has held for kSettle frames, so a trackside camera
// the car passes stays flat.
constexpr float kCarMargin = 0.25f;
constexpr unsigned kSettle = 30;
enum class View { Unknown, InCar, Outside };
View shownView = View::Unknown, nextView = View::Unknown;
unsigned nextFrames = 0;
bool PerEye(View view) { return view == View::InCar || GetConfig().stereoOutside; }

View Classify(const scene::Car* car, const float* world, float (&local)[3], float (&box)[6]) {
    if(!car) return View::Unknown;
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
    for(int axis = 0; axis < 3; ++axis)
        if(local[axis] < box[axis] - kCarMargin || local[axis] > box[3 + axis] + kCarMargin) return View::Outside;
    return View::InCar;
}

bool StereoView(const scene::Car* car, const BYTE* node) {
    float local[3]{}, box[6]{};
    const View view = Classify(car, Floats(node, scene::kWorld), local, box);
    if(view != nextView) {
        nextView = view;
        nextFrames = 0;
    }
    if(view != shownView && ++nextFrames >= kSettle) {
        shownView = view;
        Log("stereo: camera %s (%.2f right, %.2f up, %.2f ahead of the car; its box %.2f..%.2f, %.2f..%.2f, %.2f..%.2f): %s",
            view == View::InCar ? "in the car" : view == View::Outside ? "outside the car" : "not known (no car)", local[0], local[1], local[2], box[0], box[3],
            box[1], box[4], box[2], box[5], PerEye(view) ? "per eye" : "flat screen");
    }
    return PerEye(shownView);
}

// ---- the race HUD and the menus: held back from the eyes, drawn once into their own image ----
void *hudManager{}, *hudPlugin{}, *menuRenderer{}; // held back this frame (null: none)

uint32_t __fastcall HookRenderPlugin(void* manager, void*, void* plugin) {
    if(eye >= 0 && OwnThread() && reinterpret_cast<uintptr_t>(_ReturnAddress()) == osdReturn) {
        hudManager = manager;
        hudPlugin = plugin;
        return 0;
    }
    return realRenderPlugin(manager, nullptr, plugin);
}

uint32_t __fastcall HookMenuRender(void* renderer, void*) {
    if(eye >= 0 && OwnThread() && reinterpret_cast<uintptr_t>(_ReturnAddress()) == menuReturn) {
        menuRenderer = renderer;
        return 0;
    }
    return realMenuRender(renderer, nullptr);
}

void DrawHud(IDirect3DDevice9* device) {
    void *manager = hudManager, *plugin = hudPlugin, *menus = menuRenderer;
    hudManager = hudPlugin = menuRenderer = nullptr;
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
    if(plugin) realRenderPlugin(manager, nullptr, plugin);
    if(menus) realMenuRender(menus, nullptr);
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
Microsoft::WRL::ComPtr<IDirect3DStateBlock9> mirrorState;
bool mirrorPending = false; // this frame's eyes wait to be shown in the game's window

void ReportTimes(double ms) {
    static double total = 0;
    static unsigned count = 0;
    lastPassMs = ms;
    total += ms;
    if(++count < 600) return;
    Log("stereo: eye passes %.2f ms a frame (shadows %.2f ms in the first eye, %.2f ms in the second)", total / count, shadowMs[0] / count, shadowMs[1] / count);
    total = shadowMs[0] = shadowMs[1] = 0;
    count = 0;
}

uint32_t __fastcall HookDraw(void* view, void*, uint32_t a, uint32_t b, uint32_t c) {
    IDirect3DDevice9* device = ObservedDevice();
    if(eye >= 0 || !device || *static_cast<const uintptr_t*>(view) != mainViewVtable) return realDraw(view, nullptr, a, b, c);
    BYTE* node = scene::CameraOf(view);
    scene::Car car;
    const bool haveCar = scene::PlayerCar(car);
    scene::PlayerCarId();
    if(!node || !StereoView(haveCar ? &car : nullptr, node)) {
        detail::OnFlatFrame();
        steady_cockpit::Reset();
        return realDraw(view, nullptr, a, b, c);
    }
    if(!vr::GetStereoEyes(device, eyes)) {
        detail::OnMissedFrame();
        return realDraw(view, nullptr, a, b, c);
    }
    drawThread = GetCurrentThreadId();
    camera = raceCamera = node;
    scene::CameraState game;
    game.Take(camera);
    float head[16];
    memcpy(head, camera + scene::kWorld, sizeof head);
    if(GetConfig().steadyCockpit && shownView == View::InCar && haveCar) steady_cockpit::Apply(car, head);
    if(GetConfig().shadows) BuildShadowCamera();
    game.Put(camera);

    uint32_t result = 0;
    bool copied = true;
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    for(int index = 0; index < 2; ++index) {
        eye = index;
        matrix::Multiply(eyes[index].eyePose, head, eyeWorld);
        HookUpdateProjection(camera, nullptr); // the eye's projection and, with it, its view matrices
        result = realDraw(view, nullptr, a, b, c);
        copied &= CopyToEye(device, eyes[index]);
    }
    eye = -1;
    ReportTimes(Milliseconds(start));
    game.Put(camera);
    detail::OnStereoFrame(camera, eyes);
    camera = nullptr;
    mirrorPending = copied;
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
const char* Unavailable() noexcept { return realDraw ? nullptr : unavailable; }
void PlayerCar(char (&id)[16]) noexcept { strcpy_s(id, scene::PlayerCarId()); }
int EyeOnThisThread() noexcept { return eye >= 0 && OwnThread() ? eye : -1; }
bool Drawing() noexcept { return eye >= 0; }
bool Recent() noexcept { return lastStereoTick && GetTickCount64() - lastStereoTick <= 1000; }
bool ViewIsStereo() noexcept { return PerEye(shownView); }
BYTE* RaceCamera() noexcept { return raceCamera; }
const vr::Eye* Eyes() noexcept { return eyes; }

void UpdateCamera(BYTE* node) noexcept {
    realUpdateProjection(node, nullptr);
    realUpdateView(node, nullptr);
}

bool EyeFrustum(float& sx, float& sy, float& ox, float& oy) noexcept {
    if(eye < 0 || shadowFit || !OwnThread()) return false;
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
    mainViewVtable = *ForBuild(kMainViewVtable);
    osdReturn = *ForBuild(kOsdReturn);
    menuReturn = *ForBuild(kMenuReturn);
    // The camera's functions first: View::Draw is only hooked once the rest it needs is in place.
    if(!mainViewVtable || !HookSite(ForBuild(kUpdateView), "stereo: Camera::UpdateViewMatrices", reinterpret_cast<void*>(&HookUpdateView), &realUpdateView) ||
       !HookSite(ForBuild(kUpdateProjection), "stereo: Camera::UpdateProjection", reinterpret_cast<void*>(&HookUpdateProjection), &realUpdateProjection) ||
       !HookSite(ForBuild(kWait), "stereo: WaitOnSyncObjects", reinterpret_cast<void*>(&HookWait), &realWait) ||
       !HookSite(ForBuild(kDraw), "stereo: View::Draw", reinterpret_cast<void*>(&HookDraw), &realDraw)) {
        realDraw = nullptr;
        unavailable = "GRID's race drawing could not be taken over";
        Log("stereo: not available; VR uses the virtual screen");
        return;
    }
    // Without these the HUD and the menus stay in the eyes.
    if(!osdReturn || !HookSite(ForBuild(kRenderPlugin), "stereo: PluginManager::Render", reinterpret_cast<void*>(&HookRenderPlugin), &realRenderPlugin)) realRenderPlugin = nullptr;
    if(!menuReturn || !HookSite(ForBuild(kMenuRender), "stereo: FERenderer::Render", reinterpret_cast<void*>(&HookMenuRender), &realMenuRender)) realMenuRender = nullptr;
    // The receivers' hook before the fit's: without it the fit's camera would misplace every shadow.
    if(!config.shadows) Log("stereo: shadows fitted per eye (GRID1VR_SHADOWS=0)");
    else if(!HookSite(ForBuild(kShadowReceivers), "stereo: Shadows::Render's receivers", reinterpret_cast<void*>(&ShadowReceiverStub), &realShadowReceivers) ||
            !HookSite(ForBuild(kShadows), "stereo: Shadows::Render", reinterpret_cast<void*>(&HookShadows), &realShadows))
        realShadows = nullptr;
    if(realShadows && config.shadowsOnce && !HookSite(ForBuild(kShadowCascade), "stereo: Shadows::DrawCascade", reinterpret_cast<void*>(&HookCascade), &realCascade))
        realCascade = nullptr;
    detail::Install();
}

// The game's window: in 3D, mirror 1 shows the left eye, 2 both side by side, 0 what the game drew last
// (the right eye); outside 3D the game's picture. window_present.cpp puts the back buffer in the window.
void BeforePresent(IDirect3DDevice9* device) noexcept {
    const bool stereoFrame = mirrorPending;
    mirrorPending = false;
    if(!device || !GetConfig().vr) return;
    const unsigned mode = GetConfig().mirror;
    const bool shown = stereoFrame && mode != 0;
    HRESULT result = S_OK;
    if(shown) {
        Microsoft::WRL::ComPtr<IDirect3DSurface9> back;
        if(FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) return;
        D3DSURFACE_DESC size{};
        back->GetDesc(&size);
        for(int i = 0; i < (mode == 1 ? 1 : 2) && SUCCEEDED(result); ++i) {
            Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
            result = eyes[i].target->GetContainer(IID_PPV_ARGS(&texture));
            const RECT source{0, 0, LONG(eyes[i].width), LONG(eyes[i].height)};
            const RECT half{i == 0 ? 0 : LONG(size.Width / 2), 0, i == 0 ? LONG(size.Width / 2) : LONG(size.Width), LONG(size.Height)};
            if(SUCCEEDED(result))
                result = vr::DrawDesktopMirror(device, back.Get(), size, texture.Get(), eyes[i].width, eyes[i].height, source, mirrorState, mode == 1 ? nullptr : &half);
        }
    }
    static unsigned told = 0;
    const unsigned what = shown ? mode : 3;
    if(told & (1u << what)) return;
    told |= 1u << what;
    Log("stereo: the game's window shows %s (%s)", what == 1 ? "the left eye" : what == 2 ? "both eyes" : "GRID's picture", SUCCEEDED(result) ? "ok" : "FAILED");
}

void OnReset() noexcept {
    mirrorState.Reset();
    resolved.Reset();
}

} // namespace grid1vr::stereo
