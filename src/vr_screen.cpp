#include "vr_screen.h"
#include "blit_shader.h"
#include "head_sound.h"
#include "settings_panel.h"
#include "player_files.h"
#include "panel_picture.h"
#include "race_pause.h"
#include "race_task.h"
#include "stay_awake.h"
#include "stereo.h"
#include "perf_display.h"
#include "diagnostics.h"
#include "memory_watch.h"
#include "device_buttons.h"
#include "d3d9_queue.h"
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3d11_4.h>
#include <d3d11sdklayers.h>
#include <dxgi1_6.h>
#include <d3d9on12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>
#include <cstdio>
#include <shlobj.h>

// Ported from DiRT1VR src/vr_screen.cpp (the same engine). The settings panel is settings_panel.cpp.

using Microsoft::WRL::ComPtr;

namespace grid1vr::perf_summary { void OnXrFrame(long long periodNs, bool stereoFrame, double waitedMs, unsigned width, unsigned height) noexcept; }
namespace grid1vr::screenshot { bool Take(ID3D11Device*, ID3D11DeviceContext*, ID3D11Texture2D*, ID3D11Texture2D*) noexcept; }

namespace grid1vr::vr {
namespace {

constexpr UINT kMaxDimension = 4096;

// One image the headset shows. The D3D9 texture lives on the game device (a stage the back
// buffer is stretched into, or an eye target the game draws into); its D3D12 resource is copied
// into shared12, which the D3D11 device sees as shared11 and blits into the OpenXR swapchain.
struct Plane {
    const char* name{};
    UINT width{}, height{};
    ComPtr<IDirect3DTexture9> texture;
    ComPtr<IDirect3DSurface9> surface;
    ComPtr<IDirect3DSurface9> depth;   // the HUD's, once the menus need one
    bool noDepth{};                    // it cannot be made
    ComPtr<ID3D12Resource> shared12;
    ComPtr<ID3D11Texture2D> shared11;
    ComPtr<ID3D11ShaderResourceView> view;
    XrSwapchain swapchain{XR_NULL_HANDLE};
    std::vector<XrSwapchainImageD3D11KHR> images;
    std::vector<ComPtr<ID3D11RenderTargetView>> targets; // one per swapchain image
    bool decodeSrgb{};                 // swapchain textures are fixed sRGB: the shader decodes, the view re-encodes
    bool keepAlpha{};                  // the HUD: its alpha is passed on (other planes are made opaque)
};

// A quad layer whose picture is painted on the CPU (32-bit premultiplied BGRA), with its own
// swapchain; copied into it when the picture changes.
struct CpuQuad {
    uint32_t width, height;
    const char* name;
    XrSwapchain swapchain{XR_NULL_HANDLE};
    std::vector<XrSwapchainImageD3D11KHR> images;
    ComPtr<ID3D11Texture2D> source;
    std::vector<BYTE> pixels;
    unsigned version{~0u};
    bool failed{};
};

struct State {
    bool prepared{}, failed{}, running{}, exiting{};
    XrInstance instance{XR_NULL_HANDLE};
    XrSystemId system{XR_NULL_SYSTEM_ID};
    XrSession session{XR_NULL_HANDLE};
    XrSpace space{XR_NULL_HANDLE};
    XrSpace view{XR_NULL_HANDLE};
    // The menu screen faces screenAnchor (a head pose, yaw only) from the live screen distance.
    XrPosef screenAnchor{{0, 0, 0, 1}, {0, 0, 0}};
    bool screenPlaced{};
    bool headTracked{};
    Shown shown{};                     // this frame's finished pictures, for the monitor (window_present.cpp)
    unsigned stereoRun{}, flatRun{};    // frames in a row drawn per eye / on the menu screen
    bool cylinder{};    // XR_KHR_composition_layer_cylinder: the curved menu screen
    bool curvedTold{};
    bool following{};   // the menu screen is turning after the head (GRID1VR_SCREEN_FOLLOW)
    UINT eyeWidth{}, eyeHeight{};      // per-eye image size
    ComPtr<ID3D11VertexShader> blitVs;
    ComPtr<ID3D11PixelShader> blitPs, blitPsSrgb, blitPsAlpha, blitPsAlphaSrgb;
    ComPtr<ID3D11BlendState> dim;       // the picture times the blend factor
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<ID3D12Device> d3d12;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence12;
    UINT64 fenceValue{};
    HANDLE fenceEvent{};
    ComPtr<ID3D11Device5> d3d11;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Fence> fence11;
    ComPtr<IDirect3DDevice9On12> on12;
    Plane screen{"screen"};
    Plane eyes[2]{{"left eye"}, {"right eye"}};
    Plane hud{"hud"};
    bool hudFrame{};                   // the HUD plane was drawn for this frame
    float displayAspect{};             // the game's display shape (0: the image's)
    // The frame begun at the last Present, which the game is rendering now.
    bool frameBegun{}, shouldRender{}, viewsValid{}, headValid{}, stereoFrame{};
    bool wasStereo{};                  // the last frame ended was drawn per eye
    XrTime displayTime{};
    XrView views[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    XrView drawn[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}; // the views the eyes' images were drawn for
    bool drawnHud{}, repeated{};       // the HUD was among them; this frame shows them once more
    float light{1}, drawnLight{1};     // how much of their light this frame's images show; and those
    bool menus{}, drawnMenus{};        // it is the menus' garage, not a race; and those
    HudPlace menusAt{}, drawnMenusAt{}; // where their flat parts hang there
    bool repeatScreen{};               // this frame shows the screen's last picture once more
    XrPosef head{{0, 0, 0, 1}, {0, 0, 0}};
    XrPosef reference{{0, 0, 0, 1}, {0, 0, 0}}; // recentred head pose (yaw only) in LOCAL
    unsigned frames{}, lastStereo{}, copied{}, stereoFrames{};
    bool recenterHeld{}, recenterRequested{true}; // asked for: done with the next 3D frame
    bool spaceChanges{};        // the runtime moves LOCAL, from this time on
    XrTime spaceChangeTime{};
    // Seat: the eyepoint's offset from the game camera, in the recentred head frame (OpenXR axes:
    // +X right, +Y up, +Z back; metres). Kept per car in %LOCALAPPDATA%\GRID1VR\seats.txt (car "*":
    // the universal seat, for cars without their own).
    // With the HUD and menu screen, all changed live by the settings panel (settings_panel.cpp).
    panel::Values live{};
    bool seatLoaded{}, seatDirty{};
    float seatSaved[3]{}; // cm, as in seats.txt
    char seatCar[16]{}; // the car the seat belongs to ("" before the first race: the universal seat)
    // Whether somebody wears the headset: the session's state, and what the runtime says of it by itself.
    XrSessionState state{XR_SESSION_STATE_UNKNOWN};
    bool tellsWorn{}, worn{true};
    bool putOn{}; // just now
    // The settings panel's and the frame rate display's quads, painted on the CPU.
    CpuQuad panel{panel::kWidth, panel::kHeight, "settings panel"};
    CpuQuad sign{panel::kSignWidth, panel::kSignHeight, "waiting race's sign"};
    CpuQuad perf{perf::kWidth, perf::kHeight, "frame rate display"};
    XrPosef panelPose{{0, 0, 0, 1}, {0, 0, 0}};
    bool perfShown{}, perfKeyHeld{};
    bool shotKeyHeld{}, shotRequested{};
    bool flatOnly{}, vrKeyHeld{}; // the VR key switched the race to the flat screen
    bool seated{true};            // the last picture in 3D was from your seat, with where you have moved it
    LARGE_INTEGER lastWait{};   // when the last xrWaitFrame returned
    double frameMsSum{}, frameMsMax{}, workMsSum{};
    unsigned frameCount{};
    LARGE_INTEGER perfUpdated{};
    perf::Stats stats{};
    unsigned seatHeldFrames{}, seatIdleFrames{};
};
// Never destroyed: at process exit d3d12/d3d11 and the runtime may already be gone, so releasing
// these objects from a static destructor would crash. The OS reclaims everything.
State& s = *new State;

// How much wider than high a picture GRID draws for its display is meant to look (the image may be eye-shaped).
float Shape(const Plane& plane) {
    return s.displayAspect > 0 ? s.displayAspect : float(plane.width) / float((std::max)(1u, plane.height));
}

bool Check(XrResult result, const char* what) {
    if(XR_SUCCEEDED(result)) return true;
    char name[XR_MAX_RESULT_STRING_SIZE]{};
    if(s.instance) xrResultToString(s.instance, result, name);
    Log("XR %s failed: %d %s", what, result, name);
    return false;
}

bool CheckHr(HRESULT hr, const char* what) {
    if(SUCCEEDED(hr)) return true;
    Log("VR: %s failed: %08lx", what, hr);
    return false;
}

// Waits for the acquired image, which has to happen before it is let go: a timeout is no error for OpenXR, and
// it is to be waited for again.
bool ImageReady(XrSwapchain swapchain, const char* what) {
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = 100'000'000;
    XrResult result = XR_TIMEOUT_EXPIRED;
    for(int tries = 0; tries < 20 && result == XR_TIMEOUT_EXPIRED; ++tries) result = xrWaitSwapchainImage(swapchain, &wait);
    if(result == XR_TIMEOUT_EXPIRED) Log("XR %s: none in two seconds", what);
    return result != XR_TIMEOUT_EXPIRED && Check(result, what);
}

void Fail(const char* why) {
    if(!s.failed) Log("VR disabled: %s", why);
    s.failed = true;
}

// ---- pose math (OpenXR: right-handed, -Z forward; game camera: left-handed, +Z forward) ----
XrQuaternionf Conjugate(XrQuaternionf q) { return {-q.x, -q.y, -q.z, q.w}; }
XrQuaternionf Multiply(XrQuaternionf a, XrQuaternionf b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
XrVector3f Rotate(XrQuaternionf q, XrVector3f v) {
    const XrVector3f t{2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x)};
    return {v.x + q.w * t.x + (q.y * t.z - q.z * t.y), v.y + q.w * t.y + (q.z * t.x - q.x * t.z),
            v.z + q.w * t.z + (q.x * t.y - q.y * t.x)};
}
float Yaw(XrQuaternionf q) {
    // Head forward is -Z rotated by q; its heading around +Y.
    const float fx = -(2 * (q.x * q.z + q.w * q.y)), fz = -(1 - 2 * (q.x * q.x + q.y * q.y));
    return std::atan2(-fx, -fz);
}

// viewAdjust for an eye pose given relative to the reference (OpenXR axes). Mirroring Z maps a
// pose to the game's axes: p -> (x, y, -z), q -> (-x, -y, z, w). With the eye's rotation R
// (column vectors) and position p in camera space, the eye's world matrix is L * W_camera with
// L = [R^T 0; p 1] (row vectors), so V_eye = V * L^-1 and L^-1 = [R 0; -p R 1].
void ViewAdjust(const XrPosef& relative, float (&m)[16]) {
    const float x = -relative.orientation.x, y = -relative.orientation.y, z = relative.orientation.z,
                w = relative.orientation.w;
    const float p[3] = {relative.position.x, relative.position.y, -relative.position.z};
    const float r[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                           {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                           {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    for(int row = 0; row < 3; ++row) {
        for(int col = 0; col < 3; ++col) m[row * 4 + col] = r[row][col];
        m[row * 4 + 3] = 0;
    }
    for(int col = 0; col < 3; ++col) m[12 + col] = -(p[0] * r[0][col] + p[1] * r[1][col] + p[2] * r[2][col]);
    m[15] = 1;
}

void EyePose(const XrPosef& relative, float (&m)[16]) {
    const XrVector3f axes[3] = {Rotate(relative.orientation, {1, 0, 0}), Rotate(relative.orientation, {0, 1, 0}),
                                Rotate(relative.orientation, {0, 0, 1})};
    for(int row = 0; row < 3; ++row) {
        m[row * 4] = axes[row].x;
        m[row * 4 + 1] = axes[row].y;
        m[row * 4 + 2] = axes[row].z;
        m[row * 4 + 3] = 0;
    }
    m[12] = relative.position.x;
    m[13] = relative.position.y;
    m[14] = relative.position.z;
    m[15] = 1;
}

// ---- setup ----
bool metaRuntime = false; // the OpenXR runtime is Meta's (runtime name "Oculus")
std::atomic<bool> headsetSits{false}; // on somebody's head
bool PrepareViews();

bool PrepareXr() {
    const char* extensions[3] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    uint32_t extensionCount = 1, available = 0;
    if(XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(nullptr, 0, &available, nullptr)) && available) {
        std::vector<XrExtensionProperties> properties(available, {XR_TYPE_EXTENSION_PROPERTIES});
        if(XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(nullptr, available, &available, properties.data())))
            for(const auto& p : properties) {
                s.cylinder |= strcmp(p.extensionName, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME) == 0;
                s.tellsWorn |= GetConfig().headsetPause && strcmp(p.extensionName, XR_EXT_USER_PRESENCE_EXTENSION_NAME) == 0;
            }
    }
    uint32_t layerCount = 0;
    if(XR_SUCCEEDED(xrEnumerateApiLayerProperties(0, &layerCount, nullptr)) && layerCount) {
        std::vector<XrApiLayerProperties> layers(layerCount, {XR_TYPE_API_LAYER_PROPERTIES});
        if(XR_SUCCEEDED(xrEnumerateApiLayerProperties(layerCount, &layerCount, layers.data())))
            for(const auto& layer : layers) Log("XR API layer available: %s (%s)", layer.layerName, layer.description);
    }
    if(s.cylinder) extensions[extensionCount++] = XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME;
    if(s.tellsWorn) extensions[extensionCount++] = XR_EXT_USER_PRESENCE_EXTENSION_NAME;
    Log("XR: curved menu screen %s; whether the headset is worn %s", s.cylinder ? "available" : "not offered by the runtime (flat only)",
        s.tellsWorn ? "is told" : "shows in the session's state");
    XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(create.applicationInfo.applicationName, "GRID1VR");
    strcpy_s(create.applicationInfo.engineName, "Neon");
    create.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    create.enabledExtensionCount = extensionCount;
    create.enabledExtensionNames = extensions;
    XrResult made = xrCreateInstance(&create, &s.instance);
    if(XR_FAILED(made) && s.tellsWorn) { // VR does not fail for that
        Log("XR: no instance with %s (%d); once more without", XR_EXT_USER_PRESENCE_EXTENSION_NAME, made);
        s.tellsWorn = false;
        create.enabledExtensionCount = --extensionCount;
        made = xrCreateInstance(&create, &s.instance);
    }
    if(!Check(made, "create instance")) return false;
    XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES};
    if(XR_SUCCEEDED(xrGetInstanceProperties(s.instance, &properties))) {
        metaRuntime = _strnicmp(properties.runtimeName, "Oculus", 6) == 0;
        Log("XR runtime %s %u.%u.%u", properties.runtimeName, unsigned(XR_VERSION_MAJOR(properties.runtimeVersion)),
            unsigned(XR_VERSION_MINOR(properties.runtimeVersion)), unsigned(XR_VERSION_PATCH(properties.runtimeVersion)));
    }
    XrSystemGetInfo get{XR_TYPE_SYSTEM_GET_INFO};
    get.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    const XrResult system = xrGetSystem(s.instance, &get, &s.system);
    if(system == XR_ERROR_FORM_FACTOR_UNAVAILABLE) { Log("XR: no headset connected to the runtime"); return false; }
    if(!Check(system, "get system")) return false;
    return metaRuntime || PrepareViews();
}

// The eye size. With Meta's runtime (Meta Horizon Link) it is asked for once the session exists: its
// 32-bit runtime (Link 210) crashed in xrCreateSession for 32-bit games that asked before, and games
// that ask after are not known to crash. Other runtimes keep the order they were tested with.
bool PrepareViews() {
    XrViewConfigurationView configs[2]{{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    uint32_t count = 0;
    if(!Check(xrEnumerateViewConfigurationViews(s.instance, s.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &count, configs),
              "stereo view configuration") || count != 2)
        return false;
    // GRID1VR_EYE_PERCENT (the launcher's VR resolution): a share of the runtime's size, per side.
    // GRID1VR_FOV_PERCENT crops the view's tangents, so the images shrink by the same share (same
    // pixels per degree in the middle); with GRID1VR_FOV_FULL_WIDTH in height only.
    const Config& config = GetConfig();
    const unsigned tall = config.eyePercent * config.fovPercent / 100, wide = config.fovFullWidth ? config.eyePercent : tall;
    const auto scaled = [](unsigned percent, uint32_t recommended, uint32_t maximum) {
        const uint32_t cap = (std::min)(maximum ? maximum : kMaxDimension, kMaxDimension);
        if(percent == 100) return (std::min)(recommended, cap);
        const uint32_t size = uint32_t(std::lround(double(recommended) * percent / 100.0)) & ~1u;
        return (std::clamp)(size, (std::min)(256u, recommended), (std::max)(cap, (std::min)(256u, recommended)));
    };
    s.eyeWidth = scaled(wide, configs[0].recommendedImageRectWidth, configs[0].maxImageRectWidth);
    s.eyeHeight = scaled(tall, configs[0].recommendedImageRectHeight, configs[0].maxImageRectHeight);
    Log("XR recommended eye size %ux%u (max %ux%u)", configs[0].recommendedImageRectWidth, configs[0].recommendedImageRectHeight,
        configs[0].maxImageRectWidth, configs[0].maxImageRectHeight);
    if(s.eyeWidth != configs[0].recommendedImageRectWidth || s.eyeHeight != configs[0].recommendedImageRectHeight)
        Log("XR eye size %ux%u (VR resolution %u%%, field of view %u%%%s)", s.eyeWidth, s.eyeHeight, config.eyePercent, config.fovPercent,
            wide != tall ? " up and down" : "");
    return s.eyeWidth && s.eyeHeight;
}

wchar_t adapterName[128]{};

bool PrepareDevices() {
    PFN_xrGetD3D11GraphicsRequirementsKHR requirementsFn{};
    if(!Check(xrGetInstanceProcAddr(s.instance, "xrGetD3D11GraphicsRequirementsKHR",
                                    reinterpret_cast<PFN_xrVoidFunction*>(&requirementsFn)), "requirements function"))
        return false;
    XrGraphicsRequirementsD3D11KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    if(!Check(requirementsFn(s.instance, s.system, &requirements), "graphics requirements")) return false;
    ComPtr<IDXGIFactory4> factory;
    if(!CheckHr(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2")) return false;
    const LUID luid = requirements.adapterLuid;
    if(luid.LowPart || luid.HighPart) {
        if(!CheckHr(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&s.adapter)), "adapter by LUID")) return false;
    } else if(!CheckHr(factory->EnumAdapters1(0, &s.adapter), "default adapter")) {
        return false;
    }
    DXGI_ADAPTER_DESC1 desc{};
    s.adapter->GetDesc1(&desc);
    wcsncpy_s(adapterName, desc.Description, _TRUNCATE);
    perf::HeadsetOn(desc.AdapterLuid);
    Log("VR adapter: %ls (LUID %08lx:%08lx), runtime minimum feature level %x", desc.Description,
        desc.AdapterLuid.HighPart, desc.AdapterLuid.LowPart, requirements.minFeatureLevel);
#ifdef GRID1VR_TEST_HOOKS
    // Test only: GRID1VR_TEST_D3D12_DEBUG=1 the D3D12 debug layer (D3D9On12 runs on this device), 2 with
    // GPU-based validation; its errors go to the log (TestDebugMessage).
    wchar_t debugText[8]{};
    const int debugLevel = GetEnvironmentVariableW(L"GRID1VR_TEST_D3D12_DEBUG", debugText, 8) ? _wtoi(debugText) : 0;
    if(debugLevel > 0) {
        ComPtr<ID3D12Debug1> debug;
        if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
            if(debugLevel > 1) debug->SetEnableGPUBasedValidation(TRUE);
            Log("test: D3D12 debug layer on%s", debugLevel > 1 ? " with GPU-based validation" : "");
        } else {
            Log("test: the D3D12 debug layer is not installed (Graphics Tools)");
        }
    }
#endif
    if(!CheckHr(D3D12CreateDevice(s.adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&s.d3d12)), "D3D12CreateDevice"))
        return false;
#ifdef GRID1VR_TEST_HOOKS
    if(debugLevel > 0) {
        ComPtr<ID3D12InfoQueue1> queue1;
        DWORD cookie = 0;
        if(SUCCEEDED(s.d3d12.As(&queue1)))
            queue1->RegisterMessageCallback([](D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id,
                                               LPCSTR text, void*) {
                static LONG count = 0, each[1024]{}; // the first few of every kind
                if(severity > D3D12_MESSAGE_SEVERITY_WARNING || InterlockedIncrement(&each[unsigned(id) % 1024]) > 6 || InterlockedIncrement(&count) > 400) return;
                Log("D3D12 %s #%d: %s", severity == D3D12_MESSAGE_SEVERITY_CORRUPTION ? "CORRUPTION" :
                    severity == D3D12_MESSAGE_SEVERITY_ERROR ? "ERROR" : "WARNING", int(id), text);
            }, D3D12_MESSAGE_CALLBACK_FLAG_NONE, nullptr, &cookie);
        Log("test: D3D12 messages %s", cookie ? "logged" : "not available (no ID3D12InfoQueue1)");
    }
#endif
    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if(!CheckHr(s.d3d12->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&s.queue)), "CreateCommandQueue") ||
       !CheckHr(s.d3d12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)), "CreateCommandAllocator") ||
       !CheckHr(s.d3d12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator.Get(), nullptr, IID_PPV_ARGS(&s.list)), "CreateCommandList") ||
       !CheckHr(s.list->Close(), "close command list") ||
       !CheckHr(s.d3d12->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&s.fence12)), "CreateFence"))
        return false;
    s.fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    ComPtr<ID3D11Device> device11;
    ComPtr<ID3D11DeviceContext> context11;
    // It only copies finished pictures, so the driver need not start threads for it: each takes 1 MB of
    // the game's 2 GB of address space.
    if(!CheckHr(D3D11CreateDevice(s.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                  D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,
                                  levels, 2, D3D11_SDK_VERSION, &device11, nullptr, &context11), "D3D11CreateDevice") ||
       !CheckHr(device11.As(&s.d3d11), "ID3D11Device5") || !CheckHr(context11.As(&s.context), "ID3D11DeviceContext4"))
        return false;
    // A debug layer forced on (DirectX Control Panel, "Graphics Tools") slows every call on the game thread.
    ComPtr<ID3D12InfoQueue> info12;
    ComPtr<ID3D11Debug> debug11;
    const bool debug12On = SUCCEEDED(s.d3d12.As(&info12)), debug11On = SUCCEEDED(device11.As(&debug11));
    Log("VR devices: D3D12 debug layer %s, D3D11 debug layer %s%s", debug12On ? "ON" : "off", debug11On ? "ON" : "off",
        debug12On || debug11On ? " (forced on outside GRID 1 VR: every graphics call is slower)" : "");
    HANDLE fenceHandle{};
    if(!CheckHr(s.d3d12->CreateSharedHandle(s.fence12.Get(), nullptr, GENERIC_ALL, nullptr, &fenceHandle), "share fence"))
        return false;
    const HRESULT opened = s.d3d11->OpenSharedFence(fenceHandle, IID_PPV_ARGS(&s.fence11));
    CloseHandle(fenceHandle);
    return CheckHr(opened, "open shared fence");
}

bool CompileBlit() {
    auto compile = [](const char* entry, const char* target, ComPtr<ID3DBlob>& code) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = D3DCompile(kBlitHlsl, sizeof kBlitHlsl - 1, "grid1vr_blit", nullptr, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
        if(FAILED(hr)) Log("VR: shader %s failed: %s", entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
        return SUCCEEDED(hr);
    };
    ComPtr<ID3DBlob> vs, ps, psSrgb, psAlpha, psAlphaSrgb;
    if(!compile("vs", "vs_5_0", vs) || !compile("ps", "ps_5_0", ps) || !compile("psSrgb", "ps_5_0", psSrgb) ||
       !compile("psAlpha", "ps_5_0", psAlpha) || !compile("psAlphaSrgb", "ps_5_0", psAlphaSrgb))
        return false;
    if(!CheckHr(s.d3d11->CreatePixelShader(psAlpha->GetBufferPointer(), psAlpha->GetBufferSize(), nullptr, &s.blitPsAlpha), "blit PS alpha") ||
       !CheckHr(s.d3d11->CreatePixelShader(psAlphaSrgb->GetBufferPointer(), psAlphaSrgb->GetBufferSize(), nullptr, &s.blitPsAlphaSrgb),
                "blit PS alpha sRGB"))
        return false;
    D3D11_BLEND_DESC dim{};
    dim.RenderTarget[0] = {TRUE, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    if(!CheckHr(s.d3d11->CreateBlendState(&dim, &s.dim), "blend state")) return false;
    return CheckHr(s.d3d11->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &s.blitVs), "blit VS") &&
           CheckHr(s.d3d11->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &s.blitPs), "blit PS") &&
           CheckHr(s.d3d11->CreatePixelShader(psSrgb->GetBufferPointer(), psSrgb->GetBufferSize(), nullptr, &s.blitPsSrgb), "blit PS sRGB");
}

bool PrepareSession() {
    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    binding.device = s.d3d11.Get();
    XrSessionCreateInfo create{XR_TYPE_SESSION_CREATE_INFO};
    create.next = &binding;
    create.systemId = s.system;
    if(metaRuntime) Log("XR: Meta's runtime: the session is created before the eye size is asked for");
    if(!Check(xrCreateSession(s.instance, &create, &s.session), "create session")) return false;
    XrReferenceSpaceCreateInfo reference{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    reference.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    reference.poseInReferenceSpace.orientation.w = 1;
    if(!Check(xrCreateReferenceSpace(s.session, &reference, &s.space), "create LOCAL space")) return false;
    reference.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    if(!Check(xrCreateReferenceSpace(s.session, &reference, &s.view), "create VIEW space")) return false;
    uint32_t count = 0;
    if(!Check(xrEnumerateSwapchainFormats(s.session, 0, &count, nullptr), "format count") || !count || count > 256) return false;
    std::vector<int64_t> formats(count);
    if(!Check(xrEnumerateSwapchainFormats(s.session, count, &count, formats.data()), "formats")) return false;
    // The game's pixels are already gamma encoded, so they are copied as-is into an sRGB swapchain.
    for(const DXGI_FORMAT candidate : {DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM})
        if(std::find(formats.begin(), formats.end(), candidate) != formats.end()) { s.format = candidate; break; }
    if(s.format == DXGI_FORMAT_UNKNOWN) { Log("XR runtime offers no BGRA swapchain format"); return false; }
    Log("XR session created; swapchain format %d", s.format);
    return true;
}

// ---- planes ----
void ReleasePlane(Plane& plane) {
    FlushQueue(plane.texture.Get());
    plane.depth.Reset();
    plane.noDepth = false;
    plane.surface.Reset();
    plane.texture.Reset();
    plane.view.Reset();
    plane.targets.clear();
    plane.shared11.Reset();
    plane.shared12.Reset();
    if(plane.swapchain) xrDestroySwapchain(plane.swapchain);
    plane.swapchain = XR_NULL_HANDLE;
    plane.images.clear();
    plane.width = plane.height = 0;
}

bool CreatePlane(IDirect3DDevice9* device, Plane& plane, UINT width, UINT height) {
    ReleasePlane(plane);
    if(!CheckHr(device->CreateTexture(width, height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                      &plane.texture, nullptr), "plane texture") ||
       !CheckHr(plane.texture->GetSurfaceLevel(0, &plane.surface), "plane surface"))
        return false;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    if(!CheckHr(s.d3d12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                 IID_PPV_ARGS(&plane.shared12)), "shared texture"))
        return false;
    HANDLE handle{};
    if(!CheckHr(s.d3d12->CreateSharedHandle(plane.shared12.Get(), nullptr, GENERIC_ALL, nullptr, &handle), "share texture"))
        return false;
    const HRESULT opened = s.d3d11->OpenSharedResource1(handle, IID_PPV_ARGS(&plane.shared11));
    CloseHandle(handle);
    if(!CheckHr(opened, "open shared texture")) return false;
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    info.format = s.format;
    info.sampleCount = 1;
    info.width = width;
    info.height = height;
    info.faceCount = info.arraySize = info.mipCount = 1;
    if(!Check(xrCreateSwapchain(s.session, &info, &plane.swapchain), "create swapchain")) return false;
    uint32_t count = 0;
    if(!Check(xrEnumerateSwapchainImages(plane.swapchain, 0, &count, nullptr), "image count") || !count || count > 8) return false;
    plane.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
    if(!Check(xrEnumerateSwapchainImages(plane.swapchain, count, &count,
                                         reinterpret_cast<XrSwapchainImageBaseHeader*>(plane.images.data())), "images"))
        return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipLevels = 1;
    if(!CheckHr(s.d3d11->CreateShaderResourceView(plane.shared11.Get(), &view, &plane.view), "shared texture view")) return false;
    // A typeless swapchain texture gets a UNORM view, so the gamma-encoded game pixels pass through
    // unchanged; a texture fixed to sRGB gets an sRGB view and the shader decodes first.
    D3D11_TEXTURE2D_DESC imageDesc{};
    plane.images[0].texture->GetDesc(&imageDesc);
    const bool typeless = imageDesc.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
    plane.decodeSrgb = !typeless && imageDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    for(const auto& image : plane.images) {
        D3D11_RENDER_TARGET_VIEW_DESC target{};
        target.Format = typeless ? DXGI_FORMAT_B8G8R8A8_UNORM : imageDesc.Format;
        target.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        ComPtr<ID3D11RenderTargetView> rtv;
        if(!CheckHr(s.d3d11->CreateRenderTargetView(image.texture, &target, &rtv), "swapchain target view")) return false;
        plane.targets.push_back(rtv);
    }
    plane.width = width;
    plane.height = height;
    memory_watch::Step(plane.name);
    Log("VR %s plane %ux%u, %u swapchain images (texture format %d, %s)", plane.name, width, height, count, imageDesc.Format,
        typeless ? "UNORM view" : plane.decodeSrgb ? "sRGB view, decoded in shader" : "direct view");
    return true;
}

void WaitForGpu() {
    if(s.fence12->GetCompletedValue() < s.fenceValue) {
        s.fence12->SetEventOnCompletion(s.fenceValue, s.fenceEvent);
        WaitForSingleObject(s.fenceEvent, 2000);
    }
}

void Blit(Plane& plane, uint32_t index, ID3D11ShaderResourceView* hud) {
    ID3D11RenderTargetView* target = plane.targets[index].Get();
    const D3D11_VIEWPORT viewport{0, 0, float(plane.width), float(plane.height), 0, 1};
    s.context->OMSetRenderTargets(1, &target, nullptr);
    const bool dimmed = &plane != &s.screen && s.drawnLight < 1;
    const float light = s.drawnLight * s.drawnLight, factor[4] = {light, light, light, plane.keepAlpha ? light : 1}; // even to the eye
    s.context->OMSetBlendState(dimmed ? s.dim.Get() : nullptr, factor, 0xffffffff);
    s.context->RSSetViewports(1, &viewport);
    s.context->RSSetState(nullptr);
    s.context->IASetInputLayout(nullptr);
    s.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    s.context->VSSetShader(s.blitVs.Get(), nullptr, 0);
    const auto& shader = plane.keepAlpha ? (plane.decodeSrgb ? s.blitPsAlphaSrgb : s.blitPsAlpha) : (plane.decodeSrgb ? s.blitPsSrgb : s.blitPs);
    s.context->PSSetShader(shader.Get(), nullptr, 0);
    ID3D11ShaderResourceView* view = plane.view.Get();
    s.context->PSSetShaderResources(0, 1, &view);
    s.context->VSSetShaderResources(1, 1, &hud);
    s.context->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    s.context->PSSetShaderResources(0, 1, &none); // the shared textures are written again next frame
    s.context->VSSetShaderResources(1, 1, &none);
    s.context->OMSetRenderTargets(0, nullptr, nullptr);
}

// Copies the planes' D3D9 textures (already drawn) into their swapchains: one D3D12 command list
// for all copies, one fence, then one D3D11 blit per plane. True if every plane got an image.
bool CopyPlanes(Plane* const* planes, unsigned count) {
    WaitForGpu(); // the allocator and the shared textures are reused every frame
    ComPtr<ID3D12Resource> sources[3];
    if(count > std::size(sources)) return false;
    for(unsigned i = 0; i < count; ++i) {
        if(!CheckHr(s.on12->UnwrapUnderlyingResource(planes[i]->texture.Get(), s.queue.Get(), IID_PPV_ARGS(&sources[i])),
                    "unwrap plane texture")) {
            for(unsigned j = 0; j < i; ++j) s.on12->ReturnUnderlyingResource(planes[j]->texture.Get(), 0, nullptr, nullptr);
            Fail("D3D9On12 refused to unwrap a plane texture");
            return false;
        }
    }
    s.allocator->Reset();
    s.list->Reset(s.allocator.Get(), nullptr);
    for(unsigned i = 0; i < count; ++i) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = planes[i]->shared12.Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        s.list->ResourceBarrier(1, &barrier);
        // The unwrapped resource is in COMMON; COMMON -> COPY_SOURCE is an implicit promotion that
        // decays back to COMMON when the list completes, which is what ReturnUnderlyingResource expects.
        D3D12_TEXTURE_COPY_LOCATION destination{planes[i]->shared12.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
        D3D12_TEXTURE_COPY_LOCATION from{sources[i].Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
        D3D12_BOX box{0, 0, 0, planes[i]->width, planes[i]->height, 1};
        s.list->CopyTextureRegion(&destination, 0, 0, 0, &from, &box);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        s.list->ResourceBarrier(1, &barrier);
    }
    s.list->Close();
    ID3D12CommandList* lists[] = {s.list.Get()};
    s.queue->ExecuteCommandLists(1, lists);
    ++s.fenceValue;
    s.queue->Signal(s.fence12.Get(), s.fenceValue);
    UINT64 value = s.fenceValue;
    ID3D12Fence* fences[] = {s.fence12.Get()};
    for(unsigned i = 0; i < count; ++i) s.on12->ReturnUnderlyingResource(planes[i]->texture.Get(), 1, &value, fences);

    ID3D11ShaderResourceView* hud = nullptr;
    for(unsigned i = 0; i < count; ++i) if(planes[i]->keepAlpha) hud = planes[i]->view.Get();
    bool all = true, waited = false;
    for(unsigned i = 0; i < count; ++i) {
        uint32_t index = 0;
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if(!Check(xrAcquireSwapchainImage(planes[i]->swapchain, &acquire, &index), "acquire image")) { all = false; continue; }
        const bool ready = ImageReady(planes[i]->swapchain, "wait image");
        if(ready) {
            if(!waited) s.context->Wait(s.fence11.Get(), value);
            waited = true;
            Blit(*planes[i], index, hud);
        }
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        Check(xrReleaseSwapchainImage(planes[i]->swapchain, &release), "release image");
        all = all && ready;
    }
    return all;
}

bool EnsureOn12(IDirect3DDevice9* device) {
    if(s.on12) return true;
    if(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&s.on12)))) return true;
    Fail("game device is not D3D9On12");
    return false;
}

// The finished back buffer into a plane of its size (the flat screen).
bool StageBackBuffer(IDirect3DDevice9* device, Plane& plane) {
    ComPtr<IDirect3DSurface9> back;
    if(FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) return false;
    D3DSURFACE_DESC desc{};
    back->GetDesc(&desc);
    const UINT width = (std::min)(desc.Width, kMaxDimension), height = (std::min)(desc.Height, kMaxDimension);
    if((width != plane.width || height != plane.height) && !CreatePlane(device, plane, width, height)) {
        Fail("could not create a back buffer plane");
        return false;
    }
    return EnsureOn12(device) &&
           SUCCEEDED(device->StretchRect(back.Get(), nullptr, plane.surface.Get(), nullptr, D3DTEXF_LINEAR));
}

bool CopyScreen(IDirect3DDevice9* device, bool again) {
    if(!(again && s.screen.texture) && !StageBackBuffer(device, s.screen)) return false;
    Plane* planes[] = {&s.screen};
    return CopyPlanes(planes, 1);
}

// The eyes get the game's finished back buffer (stereo.cpp), so they need no depth buffer of their
// own (two eye-sized ones were made and never used).
bool EnsureEyes(IDirect3DDevice9* device) {
    if(s.eyes[0].width == s.eyeWidth && s.eyes[1].width == s.eyeWidth && s.eyes[0].texture && s.eyes[1].texture) return true;
    for(Plane& eye : s.eyes)
        if(!CreatePlane(device, eye, s.eyeWidth, s.eyeHeight)) {
            Fail("could not create the eye planes");
            return false;
        }
    return EnsureOn12(device);
}

bool stopRequested = false; // the launcher's Stop VR (PollRequests)

// The runtime is closing, or took VR away: it does not come back in this session.
void Ended() {
    if(!stopRequested && !s.exiting) Log("VR ended: the headset's software closed it; GRID goes on on the monitor"); // the launcher reads it
    s.exiting = true;
}

// A headset without a sensor for it may be taken for an empty one while the head is still.
bool SensesWorn() {
    XrSystemUserPresencePropertiesEXT presence{XR_TYPE_SYSTEM_USER_PRESENCE_PROPERTIES_EXT};
    XrSystemProperties system{XR_TYPE_SYSTEM_PROPERTIES, &presence};
    return XR_SUCCEEDED(xrGetSystemProperties(s.instance, s.system, &system)) && presence.supportsUserPresence;
}

void PollEvents() {
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    for(unsigned i = 0; i < 64 && xrPollEvent(s.instance, &event) == XR_SUCCESS; ++i) {
        if(event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const auto& changed = *reinterpret_cast<const XrEventDataSessionStateChanged*>(&event);
            Log("XR session state %d", changed.state);
            s.state = changed.state;
            if(changed.state == XR_SESSION_STATE_READY && !s.running && !stopRequested) {
                XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                s.running = Check(xrBeginSession(s.session, &begin), "begin session");
            } else if(changed.state == XR_SESSION_STATE_STOPPING) {
                if(s.running) Check(xrEndSession(s.session), "end session");
                s.running = false;
                s.frameBegun = false;
                if(stopRequested) s.exiting = true; // Stop VR: not again when the runtime offers READY
            } else if(changed.state == XR_SESSION_STATE_EXITING || changed.state == XR_SESSION_STATE_LOSS_PENDING) {
                Ended();
            }
        } else if(event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            Ended();
        } else if(event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            const auto& change = *reinterpret_cast<const XrEventDataReferenceSpaceChangePending*>(&event);
            if(change.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
                s.spaceChanges = true;
                s.spaceChangeTime = change.changeTime;
            }
        } else if(event.type == XR_TYPE_EVENT_DATA_USER_PRESENCE_CHANGED_EXT) {
            static const bool senses = SensesWorn();
            const bool worn = reinterpret_cast<const XrEventDataUserPresenceChangedEXT*>(&event)->isUserPresent != XR_FALSE;
            Log("XR: the headset is %s%s", worn ? "worn" : "not worn", senses ? "" : " (it has no sensor for that: this does not count)");
            s.worn = worn || !senses;
        }
        event = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

// Somebody wears the headset and sees GRID in it. SteamVR says whether it is worn, and Meta's software ends the session
// while it is not; there a game that is visible without the focus has a dashboard before it, and the race goes on behind
// that. Virtual Desktop takes the focus from a game whose headset is not worn.
bool Seen() {
    if(!s.running || !s.shouldRender || !s.worn) return false;
    return s.state == XR_SESSION_STATE_FOCUSED || s.state == XR_SESSION_STATE_VISIBLE && (s.tellsWorn || metaRuntime);
}

// For a race that waits until somebody looks again (race_pause.cpp). Once VR has ended by itself nobody will. After Stop VR
// the player sits at the monitor: what waits then waits for them there, and nothing else does.
void LookAtHeadset() {
    static headset_worn::Watch watch;
    static headset_worn::Sits sits;
    const bool over = s.failed || s.exiting, seen = !over && Seen();
    const ULONGLONG now = GetTickCount64();
    if(sits.Look(seen, now) != headsetSits) s.putOn = headsetSits = !headsetSits;
    if(GetConfig().headsetPause && !stopRequested) watch.Look(seen, now);
    race_pause::Headset(watch.Is(), watch.Left(), over || stopRequested);
}

// Puts the screen ahead of the head's current pose (GRID1VR_SCREEN_CM), level and facing it.
void PlaceScreen() {
    if(!s.headValid) return;
    const float yaw = Yaw(s.head.orientation);
    s.screenAnchor.orientation = {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
    s.screenAnchor.position = s.head.position;
    s.screenPlaced = true;
    Log("VR screen placed %.0f cm ahead of (%.2f, %.2f, %.2f), heading %.1f deg", s.live.screenDistance * 100, s.head.position.x,
        s.head.position.y, s.head.position.z, yaw * 57.2958f);
}

// The menu screen's pose now: the live distance ahead of where it was placed, the live height above
// it. Curved, the pose is the cylinder's axis: radius (distance / curve) behind the screen's middle.
float ScreenRadius() { return s.live.screenDistance / (std::max)(s.live.screenCurve, 0.05f); }
bool ScreenCurved() { return s.cylinder && s.live.screenCurve >= 0.05f; }
XrPosef ScreenPose() {
    const float ahead = s.live.screenDistance - (ScreenCurved() ? ScreenRadius() : 0.0f);
    const XrVector3f offset = Rotate(s.screenAnchor.orientation, {0, s.live.screenHeight, -ahead});
    return {s.screenAnchor.orientation, {s.screenAnchor.position.x + offset.x, s.screenAnchor.position.y + offset.y,
                                         s.screenAnchor.position.z + offset.z}};
}

// GRID1VR_SCREEN_FOLLOW: while the head looks more than 30 degrees away from the menu screen, the
// screen turns after it (and moves with the head) until it is in front again.
void FollowScreen() {
    if(!GetConfig().screenFollow || !s.headValid || !s.screenPlaced || panel::IsOpen() || s.lastStereo + 1 == s.frames) return;
    constexpr float kPi = 3.14159265f, kStart = 30 * kPi / 180, kStop = 3 * kPi / 180;
    const float anchorYaw = Yaw(s.screenAnchor.orientation);
    float off = Yaw(s.head.orientation) - anchorYaw;
    while(off > kPi) off -= 2 * kPi;
    while(off < -kPi) off += 2 * kPi;
    if(!s.following && std::fabs(off) > kStart) {
        s.following = true;
        Log("VR: the menu screen follows the view (head %.0f deg, screen %.0f deg)", Yaw(s.head.orientation) * 57.2958f, anchorYaw * 57.2958f);
    }
    if(!s.following) return;
    if(std::fabs(off) < kStop) {
        s.following = false;
        Log("VR: the menu screen is in front again (%.0f deg)", anchorYaw * 57.2958f);
        return;
    }
    const float yaw = anchorYaw + off * 0.08f;
    s.screenAnchor.orientation = {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
    const XrVector3f& to = s.head.position;
    XrVector3f& at = s.screenAnchor.position;
    at = {at.x + (to.x - at.x) * 0.08f, at.y + (to.y - at.y) * 0.08f, at.z + (to.z - at.z) * 0.08f};
}

// The frame before showed the menus' garage around you.
bool InMenus() { return s.wasStereo && s.drawnMenus; }

// The head pose (yaw only, full position) becomes the cockpit eyepoint; with levelHorizon off, its
// pitch and roll too, but for the menus: their garage has a floor.
void Recenter(bool menus) {
    const float yaw = Yaw(s.head.orientation);
    s.reference.orientation = {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
    if(!GetConfig().levelHorizon && !menus) s.reference.orientation = s.head.orientation;
    s.reference.position = s.head.position;
    Log("VR recentred at (%.3f, %.3f, %.3f), heading %.1f deg (frame %u)", s.head.position.x, s.head.position.y,
        s.head.position.z, yaw * 57.2958f, s.frames);
}

// ---- seat ----
// The seats the player saved (player_files.h). False: they cannot be read now.
bool ReadSeats(std::vector<player_files::Seat>& seats) {
    wchar_t path[MAX_PATH]{}, older[MAX_PATH]{};
    return DataFile(L"seats.txt", path) && DataFile(L"seat.txt", older) && player_files::ReadSeats(path, older, seats);
}

// The seat for s.seatCar: its own, else the universal one, else none (the game camera).
void LoadSeat() {
    s.seatLoaded = true;
    s.seatDirty = false;
    std::vector<player_files::Seat> seats;
    const bool read = ReadSeats(seats);
    const player_files::Seat* found = player_files::SeatOf(seats, s.seatCar);
    if(found) memcpy(s.seatSaved, found->cm, sizeof s.seatSaved);
    else memset(s.seatSaved, 0, sizeof s.seatSaved);
    s.live.seatX = s.seatSaved[0] / 100;
    s.live.seatY = s.seatSaved[1] / 100;
    s.live.seatZ = s.seatSaved[2] / 100;
    panel::SetSeat(s.seatCar, s.live);
    Log("VR seat for %s: %.1f cm right, %.1f cm up, %.1f cm back (%s)", s.seatCar[0] ? s.seatCar : "all cars", s.seatSaved[0], s.seatSaved[1], s.seatSaved[2],
        !read ? "seats.txt cannot be read" : !found ? "no saved seat" : found->car[0] == '*' ? "the seat for all cars" : "this car's seat");
}

// Saves the live seat for s.seatCar (the universal seat before the first race), if it is another than the
// saved one: the panel also saves when only the HUD or the screen was moved.
void SaveSeat() {
    const float cm[3] = {s.live.seatX * 100, s.live.seatY * 100, s.live.seatZ * 100};
    s.seatDirty = player_files::Differ(cm, s.seatSaved);
    if(!s.seatDirty) return;
    std::vector<player_files::Seat> seats;
    wchar_t path[MAX_PATH]{};
    bool saved = ReadSeats(seats) && DataFile(L"seats.txt", path);
    if(saved) {
        player_files::SetSeat(seats, s.seatCar[0] ? s.seatCar : "*", cm);
        saved = player_files::WriteSeats(path, seats);
    }
    // Not saved: again after the next change, in another car and at the end of the session.
    static bool told{};
    if(saved || !told) Log("VR seat %s for %s: %.1f cm right, %.1f cm up, %.1f cm back", saved ? "saved" : "NOT saved yet (seats.txt cannot be read or written)", s.seatCar[0] ? s.seatCar : "all cars", cm[0], cm[1], cm[2]);
    told = !saved;
    s.seatDirty = !saved;
    if(saved) memcpy(s.seatSaved, cm, sizeof cm);
}

// A race with another car: its own seat (or the universal one); unsaved changes go to the car they were made in.
void PollSeatCar() {
    char car[16];
    race_task::CarId(car);
    if(!car[0] || _stricmp(car, s.seatCar) == 0) return;
    if(s.seatDirty) SaveSeat();
    strcpy_s(s.seatCar, car);
    LoadSeat();
}

// Ctrl + numpad while the game window has focus: 8/2 forward/back, 4/6 left/right, 9/3 up/down,
// 5 back to the game camera. One centimetre a press, faster while held; saved a second after the
// last change.
void PollSeatKeys() {
    if(!s.seatLoaded) LoadSeat();
    DWORD process = 0;
    if(const HWND foreground = GetForegroundWindow()) GetWindowThreadProcessId(foreground, &process);
    const auto down = [](int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; };
    XrVector3f move{};
    bool reset = false;
    if(process == GetCurrentProcessId() && down(VK_CONTROL) && !down(VK_MENU) && !down(VK_SHIFT)) {
        move.z = (down(VK_NUMPAD2) ? 1.0f : 0.0f) - (down(VK_NUMPAD8) ? 1.0f : 0.0f);
        move.x = (down(VK_NUMPAD6) ? 1.0f : 0.0f) - (down(VK_NUMPAD4) ? 1.0f : 0.0f);
        move.y = (down(VK_NUMPAD9) ? 1.0f : 0.0f) - (down(VK_NUMPAD3) ? 1.0f : 0.0f);
        reset = down(VK_NUMPAD5);
    }
    const bool held = move.x != 0 || move.y != 0 || move.z != 0;
    if(reset && (s.live.seatX != 0 || s.live.seatY != 0 || s.live.seatZ != 0)) {
        s.live.seatX = s.live.seatY = s.live.seatZ = 0;
        s.seatDirty = true;
        s.seatIdleFrames = 0;
        Log("VR seat: back to the game camera");
    } else if(held) {
        // A step on the first frame, then after a short pause a steady glide (about 10 cm/s at 90 Hz).
        const unsigned frame = s.seatHeldFrames++;
        const float step = frame == 0 ? 0.01f : frame > 30 ? 0.0011f : 0.0f;
        if(step > 0) {
            s.live.seatX = std::clamp(s.live.seatX + move.x * step, -1.0f, 1.0f);
            s.live.seatY = std::clamp(s.live.seatY + move.y * step, -1.0f, 1.0f);
            s.live.seatZ = std::clamp(s.live.seatZ + move.z * step, -1.0f, 1.0f);
            s.seatDirty = true;
        }
        s.seatIdleFrames = 0;
    } else {
        s.seatHeldFrames = 0;
        if(s.seatDirty && ++s.seatIdleFrames == 90) SaveSeat();
    }
}

// ---- settings panel (settings_panel.cpp: keys, values, picture) ----
// Level, facing the head, a little below eye height and within arm's reach.
void PlacePanel() {
    const XrPosef from = s.headValid ? s.head : s.screenAnchor;
    const float yaw = Yaw(from.orientation);
    s.panelPose.orientation = {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
    s.panelPose.position = {from.position.x - std::sin(yaw) * 0.8f, from.position.y - 0.06f, from.position.z - std::cos(yaw) * 0.8f};
}

void PollPanel() {
    if(!s.seatLoaded) LoadSeat();
    switch(panel::Poll(s.live, s.lastStereo && s.lastStereo + 2 >= s.frames && !s.drawnMenus, s.seated)) {
    case panel::Event::Opened:
        PlacePanel();
        race_pause::Panel(true);
        break;
    case panel::Event::Saved:
        SaveSeat();
        race_pause::Panel(false);
        break;
    case panel::Event::Cancelled: race_pause::Panel(false); break;
    default: break;
    }
}

bool PrepareQuad(CpuQuad& q) {
    if(q.failed) return false;
    if(q.swapchain) return true;
    q.failed = true; // until it all succeeds
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    info.format = s.format;
    info.sampleCount = 1;
    info.width = q.width;
    info.height = q.height;
    info.faceCount = info.arraySize = info.mipCount = 1;
    if(!Check(xrCreateSwapchain(s.session, &info, &q.swapchain), "create quad swapchain")) return false;
    uint32_t count = 0;
    if(!Check(xrEnumerateSwapchainImages(q.swapchain, 0, &count, nullptr), "quad image count") || !count || count > 8) return false;
    q.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
    if(!Check(xrEnumerateSwapchainImages(q.swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(q.images.data())),
              "quad images"))
        return false;
    // The painted pixels are gamma encoded, as the swapchain's bytes are read: copied unchanged.
    D3D11_TEXTURE2D_DESC desc{};
    q.images[0].texture->GetDesc(&desc);
    desc.MipLevels = desc.ArraySize = 1;
    desc.SampleDesc = {1, 0};
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;
    if(!CheckHr(s.d3d11->CreateTexture2D(&desc, nullptr, &q.source), "quad texture")) return false;
    q.pixels.assign(size_t(q.width) * q.height * 4, 0);
    q.failed = false;
    Log("VR %s plane %ux%u, %u swapchain images (texture format %d)", q.name, q.width, q.height, count, desc.Format);
    return true;
}

// Repaints the quad's picture when its version changed (paint fills the pixels) and copies it into
// the next swapchain image; then the quad layer shows it.
template <class Paint> bool QuadLayer(CpuQuad& q, unsigned version, Paint paint, XrCompositionLayerQuad& quad) {
    if(!PrepareQuad(q)) return false;
    if(q.version != version) {
        q.version = version;
        std::fill(q.pixels.begin(), q.pixels.end(), BYTE(0));
        if(!paint(q.pixels.data())) Log("VR: %s picture failed", q.name);
        s.context->UpdateSubresource(q.source.Get(), 0, nullptr, q.pixels.data(), q.width * 4, 0);
    }
    uint32_t index = 0;
    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if(!Check(xrAcquireSwapchainImage(q.swapchain, &acquire, &index), "acquire quad image")) return false;
    const bool ready = ImageReady(q.swapchain, "wait quad image");
    if(ready) s.context->CopyResource(q.images[index].texture, q.source.Get());
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    Check(xrReleaseSwapchainImage(q.swapchain, &release), "release quad image");
    if(!ready) return false;
    quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    quad.subImage.swapchain = q.swapchain;
    quad.subImage.imageRect = {{0, 0}, {int32_t(q.width), int32_t(q.height)}};
    return true;
}

// The settings panel as a quad layer, while it is open.
bool PanelLayer(XrCompositionLayerQuad& quad) {
    if(!panel::IsOpen() || !QuadLayer(s.panel, panel::Version(), [](BYTE* pixels) { return panel::Paint(pixels); }, quad)) return false;
    quad.space = s.space;
    quad.pose = s.panelPose;
    quad.size = {0.42f, 0.42f * panel::kHeight / panel::kWidth};
    return true;
}

// The sign of a race that waits for the headset, before your eyes wherever you look.
bool SignLayer(XrCompositionLayerQuad& quad) {
    const panel::Sign sign = race_pause::Sign();
    if(!sign || !QuadLayer(s.sign, sign.Version(), [&](BYTE* pixels) { return panel::Paint(sign, pixels); }, quad)) return false;
    quad.space = s.view;
    quad.pose = {{0, 0, 0, 1}, {0, -0.1f, -1}};
    quad.size = {0.5f, 0.5f * panel::kSignHeight / panel::kSignWidth};
    return true;
}

double Ms(LARGE_INTEGER from, LARGE_INTEGER to) {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    return double(to.QuadPart - from.QuadPart) * 1000.0 / double(frequency.QuadPart);
}

bool ShortcutHeld(unsigned key, unsigned mods);

// The VR key (F9 by default, no modifiers; game window in front) switches the race between 3D and
// the flat screen.
void PollVrKey() {
    const bool held = ShortcutHeld(GetConfig().vrKey, GetConfig().vrMods) || device_buttons::VrHeld();
    if(held && !s.vrKeyHeld && stereo::Unavailable()) Log("VR: VR key: no 3D in this session (%s)", stereo::Unavailable());
    else if(held && !s.vrKeyHeld) {
        s.flatOnly = !s.flatOnly;
        Log("VR: %s (VR key)", s.flatOnly ? "the race on the flat screen" : "the race in 3D again");
    }
    s.vrKeyHeld = held;
}

// The launcher's requests while the game runs, as files in the session's log folder (checked four
// times a second): vr-toggle.request switches the race between 3D and the flat screen (as the VR
// key); vr-stop.request ends VR (the headset is let go) and GRID goes on on the monitor.
void PollRequests() {
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if(now < next || !GetConfig().logDir[0]) return;
    next = now + 250;
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\vr-toggle.request", GetConfig().logDir);
    if(DeleteFileW(path)) {
        if(stereo::Unavailable()) Log("VR: 3D / flat from the launcher: no 3D in this session (%s)", stereo::Unavailable());
        else {
            s.flatOnly = !s.flatOnly;
            Log("VR: %s (from the launcher)", s.flatOnly ? "the race on the flat screen" : "the race in 3D again");
        }
    }
    swprintf_s(path, L"%s\\vr-stop.request", GetConfig().logDir);
    if(DeleteFileW(path) && !stopRequested) {
        stopRequested = true;
        Log("VR: Stop VR from the launcher: the headset is let go, GRID goes on on the monitor");
        if(!s.running || !Check(xrRequestExitSession(s.session), "request exit session")) s.exiting = true;
    }
}

// Ctrl+F (game window in front) shows or hides the frame rate display.
void PollPerfKey() {
    const bool held = ShortcutHeld(GetConfig().fpsKey, GetConfig().fpsMods);
    if(held && !s.perfKeyHeld) {
        s.perfShown = !s.perfShown;
        Log("VR: frame rate display %s (its key)", s.perfShown ? "on" : "off");
    }
    s.perfKeyHeld = held;
}

// Ctrl+F12 (game window in front): a 3D screenshot of the next cockpit frame.
void PollShotKey() {
    const bool held = ShortcutHeld(GetConfig().shotKey, GetConfig().shotMods);
    if(held && !s.shotKeyHeld) s.shotRequested = true;
    s.shotKeyHeld = held;
}

// The frame rate display: up and to the left, fixed in place (default) or following the view.
// Updated twice a second from the frames in between.
bool PerfLayer(XrCompositionLayerQuad& quad) {
    if(!s.perfShown) return false;
    perf::Touch();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if(s.frameCount && (!s.perfUpdated.QuadPart || Ms(s.perfUpdated, now) >= 500)) {
        s.stats.frameMs = s.frameMsSum / s.frameCount;
        s.stats.worstMs = s.frameMsMax;
        s.stats.workMs = s.workMsSum / s.frameCount;
        s.stats.eyePassMs = stereo::EyePassMs();
        s.stats.cockpit = s.wasStereo;
        s.stats.gpuPercent = perf::GpuPercent();
        s.stats.gpuMs = perf::GpuMs();
        s.stats.cpuPercent = perf::CpuPercent();
        s.stats.cpuThreadPercent = perf::CpuThreadPercent();
        ++s.stats.version;
        s.frameMsSum = s.frameMsMax = s.workMsSum = 0;
        s.frameCount = 0;
        s.perfUpdated = now;
    }
    const perf::Stats stats = s.stats;
    if(!QuadLayer(s.perf, stats.version, [&](BYTE* pixels) { return perf::Paint(pixels, stats); }, quad)) return false;
    // Up and to the left, just above the race HUD's lap times where that usually is and beside the settings
    // panel, 70 cm ahead: of the recentred eyepoint (fixed in place: the cockpit in a race), or of the eyes
    // (following the view).
    constexpr XrVector3f kAt{-0.29f, 0.18f, -0.7f};
    if(s.live.fpsFixed > 0.5f) {
        quad.space = s.space;
        quad.pose.orientation = s.reference.orientation;
        const XrVector3f offset = Rotate(s.reference.orientation, kAt);
        quad.pose.position = {s.reference.position.x + offset.x, s.reference.position.y + offset.y, s.reference.position.z + offset.z};
    } else {
        quad.space = s.view;
        quad.pose = {{0, 0, 0, 1}, kAt};
    }
    static int placed = -1;
    if(placed != int(s.live.fpsFixed > 0.5f)) {
        placed = int(s.live.fpsFixed > 0.5f);
        Log("VR: frame rate display %s", placed ? "fixed in place" : "follows your view");
    }
    quad.size = {0.2f, 0.2f * perf::kHeight / perf::kWidth};
    return true;
}

// A shortcut: key held with exactly mods (Ctrl 1, Alt 2, Shift 4) while the game window has focus.
bool ShortcutHeld(unsigned key, unsigned mods) {
    if(!key) return false;
    DWORD process = 0;
    const HWND foreground = GetForegroundWindow();
    if(foreground) GetWindowThreadProcessId(foreground, &process);
    const auto down = [](int k) { return (GetAsyncKeyState(k) & 0x8000) != 0; };
    const unsigned held = (down(VK_CONTROL) ? 1u : 0u) | (down(VK_MENU) ? 2u : 0u) | (down(VK_SHIFT) ? 4u : 0u);
    return process == GetCurrentProcessId() && down(int(key)) && held == mods;
}

// The recentre shortcut (GRID1VR_RECENTER_KEY with exactly the GRID1VR_RECENTER_MODS modifiers, or
// the pad / wheel button): recentre the cockpit (next stereo frame) or the flat screen (now), and an open panel.
void PollRecenterKey() {
    const Config& config = GetConfig();
    const bool key = ShortcutHeld(config.recenterKey, config.recenterMods);
    const bool held = key || device_buttons::RecenterHeld();
    if(held && !s.recenterHeld) {
        Log("VR: recentre %s", key ? "key" : "button");
        s.recenterRequested = true;
        if(s.lastStereo + 1 != s.frames) PlaceScreen(); // not in the cockpit
        if(panel::IsOpen()) PlacePanel();
    }
    s.recenterHeld = held;
}

// GRID may well be at its menus, started at the monitor, before the headset is put on. The screen, which came up around the desk, then
// comes to the head, and the menus' garage comes up there. A race stays: you sit in its car.
void ComeToHead() {
    if(!GetConfig().stereoMenus || !s.screenPlaced || s.wasStereo) return;
    constexpr float kTurn = 2 * 3.14159265f, kElsewhere = 0.5f, kTurned = kTurn / 6; // metres
    const XrVector3f &a = s.screenAnchor.position, &h = s.head.position;
    const float away = std::hypot(h.x - a.x, h.y - a.y, h.z - a.z), turned = std::fabs(std::remainder(Yaw(s.head.orientation) - Yaw(s.screenAnchor.orientation), kTurn));
    if(away <= kElsewhere && turned <= kTurned) return;
    Log("VR: the headset was put on %.2f m and %.0f degrees from where the screen is: it comes to it", away, turned * 57.2958f);
    PlaceScreen();
    if(panel::IsOpen()) PlacePanel();
}

void EndFrame(IDirect3DDevice9* device) {
    const bool stereo = s.stereoFrame && s.viewsValid && s.eyes[0].texture;
    s.stereoFrame = false;
    // Leaving the cockpit for a camera outside the car (or the menus): the screen ahead of the head. Leaving the menus' garage it is
    // where that was ahead: they may be left while you look around in it.
    if(s.wasStereo && !stereo) {
        if(s.drawnMenus) s.screenAnchor = s.reference;
        else PlaceScreen();
    }
    s.wasStereo = stereo;
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerCylinderKHR cylinder{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
    XrCompositionLayerProjectionView projected[2]{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                  {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerQuad hudQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad panelQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad perfQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad signQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    const XrCompositionLayerBaseHeader* layers[5]{};
    uint32_t layerCount = 0;
    if(stereo && !s.repeated) {
        s.drawn[0] = s.views[0];
        s.drawn[1] = s.views[1];
        s.drawnHud = s.hudFrame;
        s.drawnLight = s.light;
        s.drawnMenus = s.menus;
        s.drawnMenusAt = s.menusAt;
    }
    const bool hud = stereo && s.drawnHud && s.hud.texture;
    const bool again = s.repeatScreen;
    s.hudFrame = s.repeated = s.repeatScreen = false;
    if(s.shouldRender && stereo) {
        Plane* planes[] = {&s.eyes[0], &s.eyes[1], &s.hud};
        if(CopyPlanes(planes, hud ? 3 : 2)) {
            for(int i = 0; i < 2; ++i) {
                projected[i].pose = s.drawn[i].pose;
                projected[i].fov = s.drawn[i].fov;
                projected[i].subImage.swapchain = s.eyes[i].swapchain;
                projected[i].subImage.imageRect = {{0, 0}, {int32_t(s.eyes[i].width), int32_t(s.eyes[i].height)}};
            }
            projection.space = s.space;
            projection.viewCount = 2;
            projection.views = projected;
            layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
            if(hud) {
                // In the cockpit, ahead of the recentred eyepoint and a little below it. In the menus' garage before their letters.
                const HudPlace& menus = s.drawnMenusAt;
                const float width = s.drawnMenus ? 2 * menus.halfHeight * Shape(s.hud) : s.live.hudWidth;
                hudQuad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                hudQuad.space = s.space;
                hudQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                hudQuad.subImage.swapchain = s.hud.swapchain;
                hudQuad.subImage.imageRect = {{0, 0}, {int32_t(s.hud.width), int32_t(s.hud.height)}};
                if(s.drawnMenus) {
                    const XrVector3f offset = Rotate(s.reference.orientation, {menus.centre[0], menus.centre[1], menus.centre[2]});
                    const XrQuaternionf turned = Multiply(s.reference.orientation, {std::sin(menus.up / 2), 0, 0, std::cos(menus.up / 2)});
                    hudQuad.pose = {turned, {s.reference.position.x + offset.x, s.reference.position.y + offset.y, s.reference.position.z + offset.z}};
                } else if(s.live.hudFollow > 0.5f) {
                    // Following the view: the same place ahead of the eyes wherever you look.
                    hudQuad.space = s.view;
                    hudQuad.pose = {{0, 0, 0, 1}, {s.live.hudSide, s.live.hudHeight, -s.live.hudDistance}};
                } else {
                    hudQuad.pose.orientation = s.reference.orientation;
                    const XrVector3f offset = Rotate(s.reference.orientation, {s.live.hudSide, s.live.hudHeight, -s.live.hudDistance});
                    hudQuad.pose.position = {s.reference.position.x + offset.x, s.reference.position.y + offset.y,
                                             s.reference.position.z + offset.z};
                }
                static int placed = -1;
                if(!s.drawnMenus && placed != int(s.live.hudFollow > 0.5f)) {
                    placed = int(s.live.hudFollow > 0.5f);
                    Log("VR: race HUD %s", placed ? "follows your view" : "fixed in the cockpit");
                }
                hudQuad.size = {width, width / Shape(s.hud)};
                layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hudQuad);
            }
            if(!s.stereoFrames++) Log("VR: first stereo frame submitted%s", hud ? " with the HUD layer" : "");
            const float up = std::tan(s.drawn[0].fov.angleUp), down = std::tan(s.drawn[0].fov.angleDown);
            s.shown = {{s.eyes[0].texture.Get(), s.eyes[1].texture.Get()}, up / (up - down), hud ? s.hud.texture.Get() : nullptr};
            s.shown.shape = Shape(s.hud);
            s.shown.menus = s.drawnMenus;
            // Video memory: the menu screen's images (eye-sized) are let go a few seconds into the
            // race and made again when the menus come back.
            s.flatRun = 0;
            if(++s.stereoRun == 300 && s.screen.swapchain) {
                ReleasePlane(s.screen);
                Log("VR: menu screen images released while in the race (video memory)");
            }
            if(s.shotRequested || (GetConfig().shotAfter && s.stereoFrames == GetConfig().shotAfter)) {
                s.shotRequested = false;
                screenshot::Take(s.d3d11.Get(), s.context.Get(), s.eyes[0].shared11.Get(), s.eyes[1].shared11.Get());
            }
            ++s.copied;
        }
    } else if(s.shouldRender && CopyScreen(device, again)) {
        if(ScreenCurved()) {
            cylinder.space = s.space;
            cylinder.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            cylinder.subImage.swapchain = s.screen.swapchain;
            cylinder.subImage.imageRect = {{0, 0}, {int32_t(s.screen.width), int32_t(s.screen.height)}};
            cylinder.pose = ScreenPose();
            cylinder.radius = ScreenRadius();
            cylinder.centralAngle = (std::min)(s.live.screenWidth / cylinder.radius, 6.2f);
            cylinder.aspectRatio = Shape(s.screen);
            layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cylinder);
            if(!s.copied++ || !s.curvedTold) Log("VR: curved screen frame submitted (radius %.2f m)", cylinder.radius);
            s.curvedTold = true;
        } else {
            const float width = s.live.screenWidth;
            quad.space = s.space;
            quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            quad.subImage.swapchain = s.screen.swapchain;
            quad.subImage.imageRect = {{0, 0}, {int32_t(s.screen.width), int32_t(s.screen.height)}};
            quad.pose = ScreenPose();
            quad.size = {width, width / Shape(s.screen)};
            layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
            if(!s.copied++) Log("VR: first screen frame submitted");
        }
        s.shown.screen = s.screen.texture.Get();
        s.shown.shape = Shape(s.screen);
        // Likewise the eye and HUD images in the menus (the next track loads there).
        s.stereoRun = 0;
        if(++s.flatRun == 600 && (s.eyes[0].swapchain || s.hud.swapchain)) {
            for(Plane* plane : {&s.eyes[0], &s.eyes[1], &s.hud}) ReleasePlane(*plane);
            Log("VR: eye and HUD images released while in the menus (video memory)");
        }
    }
    if(layerCount && PanelLayer(panelQuad)) layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&panelQuad);
    if(layerCount && PerfLayer(perfQuad)) layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&perfQuad);
    if(layerCount && SignLayer(signQuad)) layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&signQuad);
    if(s.lastWait.QuadPart) { // the game's and the mod's work this frame, up to its submission
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        s.workMsSum += Ms(s.lastWait, now);
    }
    XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
    end.displayTime = s.displayTime;
    end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    end.layerCount = layerCount;
    end.layers = layers;
    if(!Check(xrEndFrame(s.session, &end), "end frame")) Fail("xrEndFrame failed");
    s.frameBegun = false;
}

void BeginFrame() {
    XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState state{XR_TYPE_FRAME_STATE};
    LARGE_INTEGER waiting;
    QueryPerformanceCounter(&waiting);
    if(!Check(xrWaitFrame(s.session, &waitInfo, &state), "wait frame")) { Fail("xrWaitFrame failed"); return; }
    LARGE_INTEGER waited;
    QueryPerformanceCounter(&waited);
    static unsigned stereoBefore = 0;
    perf_summary::OnXrFrame(state.predictedDisplayPeriod, s.stereoFrames != stereoBefore && !s.drawnMenus, Ms(waiting, waited), s.eyeWidth, s.eyeHeight);
    diagnostics::OnHeadset(Ms(waiting, waited), s.stereoFrames != stereoBefore);
    stereoBefore = s.stereoFrames;
    if(s.lastWait.QuadPart) {
        const double ms = Ms(s.lastWait, waited);
        s.frameMsSum += ms;
        s.frameMsMax = (std::max)(s.frameMsMax, ms);
        ++s.frameCount;
    }
    s.lastWait = waited;
    XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
    if(!Check(xrBeginFrame(s.session, &beginInfo), "begin frame")) { Fail("xrBeginFrame failed"); return; }
    s.frameBegun = true;
    ++s.frames;
    s.displayTime = state.predictedDisplayTime;
    s.shouldRender = state.shouldRender != XR_FALSE;
    XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
    const XrSpaceLocationFlags valid = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    s.headValid = XR_SUCCEEDED(xrLocateSpace(s.view, s.space, s.displayTime, &head)) && (head.locationFlags & valid) == valid;
    if(s.headValid) s.head = head.pose;
    s.headTracked = s.headValid && (head.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT);
    if(s.spaceChanges && s.headValid && s.displayTime >= s.spaceChangeTime) {
        // Recentred in the headset's own way (or its room has moved): the places kept in the old space are
        // elsewhere now. The cockpit, the menu screen and an open panel come to where the head is, as with our own key.
        s.spaceChanges = false;
        Log("VR: the headset has moved its room; what is around you is put in front of you again");
        s.recenterRequested = true;
        PlaceScreen();
        if(panel::IsOpen()) PlacePanel();
    }
    XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
    locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    locate.displayTime = s.displayTime;
    locate.space = s.space;
    XrViewState viewState{XR_TYPE_VIEW_STATE};
    uint32_t count = 0;
    s.views[0] = s.views[1] = {XR_TYPE_VIEW};
    const XrViewStateFlags viewValid = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
    s.viewsValid = XR_SUCCEEDED(xrLocateViews(s.session, &locate, &viewState, 2, &count, s.views)) && count == 2 &&
                   (viewState.viewStateFlags & viewValid) == viewValid;
    if(s.viewsValid && GetConfig().fovPercent < 100) { // the field of view crop: each tangent scaled
        const float crop = float(GetConfig().fovPercent) / 100;
        for(XrView& view : s.views) {
            view.fov.angleUp = std::atan(std::tan(view.fov.angleUp) * crop);
            view.fov.angleDown = std::atan(std::tan(view.fov.angleDown) * crop);
            if(GetConfig().fovFullWidth) continue;
            view.fov.angleLeft = std::atan(std::tan(view.fov.angleLeft) * crop);
            view.fov.angleRight = std::atan(std::tan(view.fov.angleRight) * crop);
        }
    }
    // The menu screen goes where the head is once it is tracked: some runtimes (Virtual Desktop)
    // first report a placeholder pose (1.44 m below the head), and the menus stayed that low until
    // the first race. Placed before the head moved there, it is placed again (until the first race).
    if(!s.screenPlaced && (s.headTracked || s.headValid && s.frames > 300)) PlaceScreen();
    else if(s.screenPlaced && s.headTracked && !s.wasStereo && !s.stereoFrames) {
        const XrVector3f& a = s.screenAnchor.position;
        const XrVector3f& h = s.head.position;
        const float dx = h.x - a.x, dy = h.y - a.y, dz = h.z - a.z;
        if(dx * dx + dy * dy + dz * dz > 0.5f * 0.5f) PlaceScreen();
    }
    if(s.headValid && s.screenPlaced && !s.wasStereo) {
        float screen[16], seenFrom[16];
        EyePose({s.screenAnchor.orientation, {}}, screen);
        EyePose(s.head, seenFrom);
        head_sound::Head(screen, seenFrom, seenFrom);
    }
    if(std::exchange(s.putOn, false)) ComeToHead();
    FollowScreen();
    PollRecenterKey();
    PollSeatCar();
    PollSeatKeys();
    PollPanel();
    PollPerfKey();
    PollVrKey();
    PollShotKey();
}

// VR is over while GRID goes on: the headset is let go, and the images that were made for it (some hundred
// megabytes on the graphics card).
void LetGo(IDirect3DDevice9* device) {
    if(!s.instance) return;
    if(s.fence12) WaitForGpu();
    if(device->TestCooperativeLevel() == D3D_OK) // a lost device carries nothing out any more (d3d9_queue.h), and GRID closes
        for(Plane* plane : {&s.screen, &s.eyes[0], &s.eyes[1], &s.hud}) ReleasePlane(*plane);
    Shutdown();
}

} // namespace

IDirect3DSurface9* HudTarget(IDirect3DDevice9* device, UINT width, UINT height) noexcept {
    if(!s.prepared || s.failed || !device || !width || !height || width > kMaxDimension || height > kMaxDimension) return nullptr;
    s.hud.keepAlpha = true;
    if((s.hud.width != width || s.hud.height != height || !s.hud.texture) &&
       (!CreatePlane(device, s.hud, width, height) || !EnsureOn12(device))) {
        ReleasePlane(s.hud);
        return nullptr;
    }
    return s.hud.surface.Get();
}

IDirect3DSurface9* HudDepth(IDirect3DDevice9* device) noexcept {
    Plane& hud = s.hud;
    if(device && hud.surface && !hud.depth && !hud.noDepth)
        hud.noDepth = !CheckHr(device->CreateDepthStencilSurface(hud.width, hud.height, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &hud.depth, nullptr), "HUD depth buffer");
    return hud.depth.Get();
}

void MarkHudFrame() noexcept { s.hudFrame = true; }

HudPlace HudNow() noexcept {
    HudPlace place{{s.live.hudSide, s.live.hudHeight, -s.live.hudDistance}, s.live.hudWidth / Shape(s.hud) / 2, s.live.hudFollow > 0.5f};
    if(!place.follows && s.seated) { // it stands before the recentred eyes, and those are in the seat
        place.centre[0] += s.live.seatX;
        place.centre[1] += s.live.seatY;
        place.centre[2] += s.live.seatZ;
    }
    return place;
}

void SetDisplayAspect(float aspect) noexcept { s.displayAspect = aspect; }

bool EyeSize(UINT& width, UINT& height) noexcept {
    if(!s.prepared || s.failed) return false;
    width = s.eyeWidth;
    height = s.eyeHeight;
    return width && height;
}

bool Prepare(IUnknown** d3d12Device, IUnknown** d3d12Queue) noexcept {
    if(s.failed) return false;
    // The engine creates its IDirect3D9 twice (the second, on the render thread, makes the device):
    // both run on the VR module's D3D12 device and queue.
    if(s.prepared) {
        s.d3d12.CopyTo(reinterpret_cast<ID3D12Device**>(d3d12Device));
        s.queue.CopyTo(reinterpret_cast<ID3D12CommandQueue**>(d3d12Queue));
        return true;
    }
    memory_watch::Step("VR starts");
    const bool runtime = PrepareXr();
    if(runtime) memory_watch::Step("the OpenXR runtime is loaded");
    const bool devices = runtime && PrepareDevices();
    if(devices) memory_watch::Step("VR has its graphics devices");
    if(!devices || !CompileBlit() || !PrepareSession() || (metaRuntime && !PrepareViews())) {
        Fail("OpenXR or device setup failed");
        Shutdown(); // whatever is made of it already: the headset does not wait for pictures from GRID
        return false;
    }
    memory_watch::Note("VR is set up");
    s.prepared = true;
    const Config& config = GetConfig();
    s.perfShown = config.fpsDisplay;
    s.live.hudDistance = config.hudDistance;
    s.live.hudWidth = config.hudWidth;
    s.live.hudHeight = config.hudDrop;
    s.live.hudSide = config.hudSide;
    s.live.screenDistance = config.screenDistance;
    s.live.screenWidth = config.screenWidth;
    s.live.screenHeight = config.screenHeight;
    s.live.screenCurve = config.screenCurve;
    s.live.hudFollow = config.hudFollow ? 1.0f : 0.0f;
    s.live.fpsFixed = config.fpsFixed ? 1.0f : 0.0f;
    s.d3d12.CopyTo(reinterpret_cast<ID3D12Device**>(d3d12Device));
    s.queue.CopyTo(reinterpret_cast<ID3D12CommandQueue**>(d3d12Queue));
    LogFlush();
    return true;
}

const wchar_t* AdapterName() noexcept {
    return adapterName;
}

const Shown& ShownNow() noexcept {
    return s.shown;
}

bool Live() noexcept {
    return s.prepared && !s.failed && !s.exiting;
}

bool Worn() noexcept { return headsetSits; }

bool Paces() noexcept {
    return s.frameBegun && !s.failed && !s.exiting;
}

void RecenterNext() noexcept {
    s.recenterRequested = true;
}

void OnPresent(IDirect3DDevice9* device) noexcept {
    s.shown = {};
    s.shown.shape = s.displayAspect;
    if(panel::IsOpen() && (!s.prepared || s.failed || s.exiting || !s.running)) {
        panel::Leave();
        race_pause::Panel(false);
    }
    if(s.failed || s.exiting) stay_awake::Begin();
    if(!s.prepared) return;
    LookAtHeadset();
    if(s.failed || s.exiting) {
        // Failed: the headset does not wait for pictures that will not come. Stop VR, or the headset's software is
        // closing: GRID goes on flat; SteamVR ends a program that holds on to the headset for some seconds more.
        LetGo(device);
        return;
    }
    PollRequests();
    PollEvents();
    if(!s.running) return;
    if(s.frameBegun) EndFrame(device);
    if(!s.failed) BeginFrame();
    if(s.frames && s.frames % 600 == 0)
        Log("VR: %u XR frames, %u submitted (%u stereo)", s.frames, s.copied, s.stereoFrames);
}

bool GetStereoEyes(IDirect3DDevice9* device, Eye (&eyes)[2], bool seated, bool menus) noexcept {
    if(!s.prepared || s.failed || s.exiting || !s.running || !s.frameBegun || !s.shouldRender || !s.viewsValid || s.flatOnly) return false;
    if(!EnsureEyes(device)) return false;
    s.seated = seated;
    if(menus && !InMenus()) {
        if(s.screenPlaced) s.reference = s.screenAnchor;
        s.recenterRequested = !s.screenPlaced;
    }
    if(s.recenterRequested && s.headValid) {
        Recenter(menus);
        s.recenterRequested = false;
    }
    s.lastStereo = s.frames;
    const XrQuaternionf inverse = Conjugate(s.reference.orientation);
    for(int i = 0; i < 2; ++i) {
        const XrView& view = s.views[i];
        const XrVector3f offset{view.pose.position.x - s.reference.position.x, view.pose.position.y - s.reference.position.y,
                                view.pose.position.z - s.reference.position.z};
        XrPosef relative{Multiply(inverse, view.pose.orientation), Rotate(inverse, offset)};
        if(seated) relative.position = {relative.position.x + s.live.seatX, relative.position.y + s.live.seatY, relative.position.z + s.live.seatZ};
        Eye& eye = eyes[i];
        eye.target = s.eyes[i].surface.Get();
        eye.width = s.eyes[i].width;
        eye.height = s.eyes[i].height;
        eye.tanLeft = std::tan(view.fov.angleLeft);
        eye.tanRight = std::tan(view.fov.angleRight);
        eye.tanUp = std::tan(view.fov.angleUp);
        eye.tanDown = std::tan(view.fov.angleDown);
        ViewAdjust(relative, eye.viewAdjust);
        EyePose(relative, eye.eyePose);
    }
#ifdef GRID1VR_TEST_HOOKS
    // GRID1VR_EYE_TEST: 1 = both eyes at the head's centre, 2 = the eyes' projections swapped,
    // 3 = both projections symmetric (the widest). Finds what an eye-dependent fault follows.
    static const int eyeTest = [] { wchar_t v[4]{}; return GetEnvironmentVariableW(L"GRID1VR_EYE_TEST", v, 4) ? _wtoi(v) : 0; }();
    if(eyeTest == 1)
        for(Eye& e : eyes) e.eyePose[12] = e.eyePose[13] = e.eyePose[14] = 0;
    if(eyeTest == 2) {
        std::swap(eyes[0].tanLeft, eyes[1].tanLeft);
        std::swap(eyes[0].tanRight, eyes[1].tanRight);
    }
    if(eyeTest == 3)
        for(Eye& e : eyes) {
            const float x = (std::max)(std::fabs(e.tanLeft), std::fabs(e.tanRight));
            e.tanLeft = -x;
            e.tanRight = x;
        }
#endif
    return true;
}

void MarkStereoFrame(float light, const HudPlace* menus) noexcept {
    s.stereoFrame = true;
    s.light = light;
    s.menus = menus != nullptr;
    if(!menus) return;
    s.menusAt = *menus;
    const XrVector3f& at = s.reference.position;
    if(!InMenus()) Log("VR: the menus are where the flat screen was, at (%.2f, %.2f, %.2f), heading %.1f deg", at.x, at.y, at.z, Yaw(s.reference.orientation) * 57.2958f);
}

bool RepeatStereoFrame() noexcept {
    if(!s.prepared || s.failed || !s.wasStereo || !s.viewsValid || !s.eyes[0].texture || !s.eyes[1].texture) return false;
    s.lastStereo = s.frames;
    s.stereoFrame = s.repeated = true;
    return true;
}

void RepeatScreen() noexcept { s.repeatScreen = true; }

void Shutdown() noexcept {
    static std::atomic<bool> begun{false}, done{false};
    if(!s.instance) return;
    if(begun.exchange(true)) { // on the thread that draws, and GRID ends on another: not in the middle of it
        for(int i = 0; i < 300 && !done; ++i) Sleep(10);
        return;
    }
    s.failed = true; // no further frames
    if(s.fence12) WaitForGpu();
    if(s.seatDirty) SaveSeat();
    for(Plane* plane : {&s.screen, &s.eyes[0], &s.eyes[1], &s.hud}) {
        if(plane->swapchain) xrDestroySwapchain(plane->swapchain);
        plane->swapchain = XR_NULL_HANDLE;
    }
    for(CpuQuad* q : {&s.panel, &s.perf, &s.sign}) {
        if(q->swapchain) xrDestroySwapchain(q->swapchain);
        q->swapchain = XR_NULL_HANDLE;
    }
    if(s.view) xrDestroySpace(s.view);
    if(s.space) xrDestroySpace(s.space);
    if(s.session) xrDestroySession(s.session);
    xrDestroyInstance(s.instance);
    s.view = s.space = XR_NULL_HANDLE;
    s.session = XR_NULL_HANDLE;
    s.instance = XR_NULL_HANDLE;
    Log("VR: OpenXR shut down after %u frames (%u stereo)", s.frames, s.stereoFrames);
    LogFlush();
    done = true;
}

void OnReset() noexcept {
    if(!s.prepared) return;
    if(s.fence12) WaitForGpu();
    for(Plane* plane : {&s.screen, &s.eyes[0], &s.eyes[1], &s.hud}) ReleasePlane(*plane);
    Log("VR: released device resources before Reset");
}

} // namespace grid1vr::vr
