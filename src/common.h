#pragma once
#include <windows.h>
#include <d3d9.h>
#include <cstdint>
#include "game_build.h"

// Shared declarations for the GRID1VR d3d9.dll proxy.
//
// The proxy changes nothing in the game unless GRID1VR_ACTIVE=1 (the launcher sets it). With it, it
// logs, and with GRID1VR_VR=1 it creates the game's Direct3D 9 through D3D9On12 on the OpenXR
// adapter and shows the back buffer in the headset on a flat virtual screen (vr_screen.cpp).
// In a race (the main view), stereo.cpp draws the scene once per eye with head tracking.

namespace grid1vr {

struct Config {
    bool active{};            // GRID1VR_ACTIVE=1: the proxy does anything at all
    bool on12{};              // GRID1VR_D3D9ON12=1: create the D3D9 object through Direct3DCreate9On12
    bool vr{};                // GRID1VR_VR=1: OpenXR output; implies on12
    bool stereo{true};        // GRID1VR_STEREO=0: VR shows the flat virtual screen even in the car
    // GRID1VR_STEREO_OUTSIDE=1: also per eye when the race camera is outside the car (chase,
    // flybys, replays); by default those are on the flat virtual screen.
    bool stereoOutside{};
    bool steadyCockpit{true}; // GRID1VR_STEADY_COCKPIT=0: the game's head and body movement in the cockpit stays
    bool cockpitStart{true};  // GRID1VR_COCKPIT_START=0: races start in the game's saved view, not the cockpit view
    // GRID1VR_SHADOWS: 1 (default) fits the sun's shadow maps once per frame to the game's own
    // camera, widened to both eyes' field of view, so they hold still when the head moves;
    // 0 lets each eye fit them to its head-tracked view.
    unsigned shadows{1};
    bool shadowsOnce{true};   // GRID1VR_SHADOWS_ONCE=0: each eye draws the shadow maps again
    bool fpsDisplay{};        // GRID1VR_FPS=1: frame rate display in the headset from the start (its key toggles it)
    // GRID1VR_CAR_LOD: 1 (default) picks the cars' level of detail by distance alone in VR; 0 keeps
    // the game's choice, which drops cars outside its own (forward) view to the lowest detail.
    unsigned carLod{1};
    // GRID1VR_CULL_HEAD: 1 (default) trackside objects are chosen for where the head looks in VR,
    // not the game's forward view; 0 the game's.
    bool cullHead{true};
    bool hideDriver{};        // GRID1VR_HIDE_DRIVER=1: the player's own body is not drawn while the race is in stereo
    unsigned wheelRotation{}; // GRID1VR_WHEEL_ROTATION (90..2520): the cockpit's steering wheel turns as the player's own of this rotation; 0 the game's
    unsigned nearCm{};        // GRID1VR_NEAR_CM (1..9): the car interior's near plane in VR; 0 the game's
    bool probe{};             // GRID1VR_PROBE=1, test builds only: log the game's render targets, cameras and passes
    unsigned eyePercent{100}; // GRID1VR_EYE_PERCENT (50..150): eye images at this share of the runtime's size
    unsigned fovPercent{100}; // GRID1VR_FOV_PERCENT (70..100): field of view drawn, as a share of each view's tangents
    unsigned recenterKey{};   // GRID1VR_RECENTER_KEY: virtual-key code that recentres (default VK_DELETE, 0 none)
    unsigned recenterMods{1}; // GRID1VR_RECENTER_MODS: modifiers held with it, exactly: Ctrl 1, Alt 2, Shift 4
    unsigned vrKey{};         // GRID1VR_VR_KEY: virtual-key code that switches the race between 3D and the flat screen (default F9, 0 none)
    unsigned vrMods{};        // GRID1VR_VR_MODS: modifiers held with it, exactly (as the recentre's)
    unsigned fpsKey{};        // GRID1VR_FPS_KEY: virtual-key code of the frame rate display (default 'F', 0 none)
    unsigned fpsMods{1};      // GRID1VR_FPS_MODS: its modifiers (default Ctrl)
    unsigned shotKey{};       // GRID1VR_SHOT_KEY: virtual-key code of the 3D screenshot (default F12, 0 none)
    unsigned shotMods{1};     // GRID1VR_SHOT_MODS: its modifiers (default Ctrl)
    unsigned shotAfter{};     // GRID1VR_SHOT_AFTER: a screenshot at this cockpit frame (tests)
    wchar_t recenterDevice[64]{}; // GRID1VR_RECENTER_BUTTON="<device name>|<button 1..32>": a pad or wheel button recentres too
    unsigned recenterButton{};
    wchar_t vrDevice[64]{};       // GRID1VR_VR_BUTTON="<device name>|<button 1..32>": switches the race between 3D and flat, as the VR key
    unsigned vrButton{};
    bool levelHorizon{true};  // GRID1VR_LEVEL_HORIZON=0: recentring also takes the head's pitch and roll
    bool noBloom{};           // GRID1VR_NO_BLOOM=1: VR without the game's bloom
    bool noPostBlur{};        // GRID1VR_NO_POST_BLUR=1: VR without the game's depth of field and motion blur
    unsigned mirror{1};       // GRID1VR_MIRROR: the game window in 3D shows 0 the last eye drawn (right), 1 the left eye, 2 both
    bool windowPresent{true}; // GRID1VR_WINDOW_PRESENT=0: the game's own Present to its window (black on D3D9On12)
    unsigned panelKey{VK_TAB}; // GRID1VR_PANEL_KEY: virtual-key code that opens the settings panel (0 none)
    unsigned panelPad{0x0020}; // GRID1VR_PANEL_PAD: Xbox controller button(s) (XINPUT_GAMEPAD_* mask) that open it (0 none; Back)
    float screenDistance{2.2f}, screenWidth{2.8f}; // GRID1VR_SCREEN_CM=distance,width[,height[,curve %]] (virtual screen, centimetres)
    float screenHeight{}, screenCurve{}; // height above eye level (m); curve 0 flat .. 1 (centred on you)
    bool screenFollow{};      // GRID1VR_SCREEN_FOLLOW: the menu screen turns after you when you look well away from it
    // GRID1VR_HUD_CM=distance,width,drop: the race HUD's panel in the cockpit, ahead of the recentred
    // eyepoint (drop: how far below eye level its centre is). hudDrop here is the height of its
    // centre (negative: below eye level). The settings panel changes all three live.
    float hudDistance{2.0f}, hudWidth{2.0f}, hudDrop{-0.10f};
    bool hudFollow{};         // GRID1VR_HUD_FOLLOW=1: the race HUD follows your view (else fixed in the cockpit)
    bool fpsFixed{true};      // GRID1VR_FPS_FIXED=0: the frame rate display follows your view (else fixed in place)
    char hudHide[160]{};      // GRID1VR_HUD_HIDE: the race HUD's parts left out, comma separated (hud_parts.cpp)
    unsigned ffbWeight{100};  // GRID1VR_FFB_WEIGHT (0..200): a wheel's steering forces and friction, percent of the game's own (ffb_scale.cpp)
    unsigned ffbEffects{100}; // GRID1VR_FFB_EFFECTS (0..200): a wheel's bumps, surfaces and impacts
    unsigned rumble{100};     // GRID1VR_RUMBLE (0..400): a controller's rumble (pad_rumble.cpp)
    wchar_t logDir[MAX_PATH]{}; // GRID1VR_LOG_DIR, else %LOCALAPPDATA%\GRID1VR\logs\proxy-<time>
};
const Config& GetConfig() noexcept;

void Log(const char* format, ...) noexcept;
void LogFlush() noexcept;

// session_file.cpp, from DllMain: the launcher's settings for a game that Steam started itself.
void LoadSessionFile() noexcept;
bool SessionFromFile() noexcept;

// The process this DLL was loaded into.
struct Host {
    bool isGame{};          // main module is named grid.exe
    bool supported{};       // its SHA-256 is a build listed in game_build.h
    int build = -1;         // which one (build::Id), -1 none
    char sha256[65]{};
    uintptr_t imageBase{}, imageEnd{};
    uintptr_t textBegin{}, textEnd{};
    wchar_t path[MAX_PATH]{};
};
const Host& GetHost() noexcept;
// The running build's entry of a per-build table (null when the build is unknown or not the game).
template <class T> const T* ForBuild(const T (&table)[build::Count]) noexcept {
    const Host& host = GetHost();
    return host.supported ? &table[host.build] : nullptr;
}

IDirect3D9* ObserveDirect3D(IDirect3D9* d3d, bool on12) noexcept; // device_hooks.cpp
IDirect3DDevice9* ObservedDevice() noexcept;                       // the game's device, once created

struct Counters {
    volatile LONG direct3dCreates;
    volatile LONG deviceCreates;
    volatile LONG presents;
    volatile LONG resets;
    volatile LONG on12Active;
};
Counters& GetCounters() noexcept;

} // namespace grid1vr

// Versioned status for local diagnostics (exported as GRID1VRGetStatus).
struct GRID1VRStatus {
    uint32_t size = sizeof(GRID1VRStatus);
    uint32_t version = 1;
    uint32_t active{};
    uint32_t supportedHost{};
    uint32_t on12{};
    uint32_t direct3dCreates{};
    uint32_t deviceCreates{};
    uint32_t presents{};
    uint32_t resets{};
};
