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
    // flybys); by default those are on the flat virtual screen.
    bool stereoOutside{};
    bool stereoReplays{true}; // GRID1VR_STEREO_REPLAYS=0: instant replays, Flashback and the replay after a race are on the flat screen
    bool stereoMenus{};       // GRID1VR_STEREO_MENUS=1: the menus are around you in their garage; else on the flat screen
    bool steadyCockpit{true}; // GRID1VR_STEADY_COCKPIT=0: the game's head and body movement in the cockpit stays
    bool cockpitStart{true};  // GRID1VR_COCKPIT_START=0: races start in the game's saved view, not the cockpit view
    bool headsetPause{true};  // GRID1VR_HEADSET_PAUSE=0: a race goes on while nobody wears the headset
    // GRID1VR_SHADOWS: 1 (default) fits the sun's shadow maps to the game's own camera, widened to both
    // eyes' field of view, so they hold still when the head moves (beside the track they turn after it in
    // steps; not with 2); 0 leaves them to the game.
    unsigned shadows{1};
    bool fpsDisplay{};        // GRID1VR_FPS=1: frame rate display in the headset from the start (its key toggles it)
    // GRID1VR_CAR_LOD: 1 (default) picks the cars' level of detail by distance alone in VR; 0 keeps
    // the game's choice, which drops cars outside its own (forward) view to the lowest detail.
    unsigned carLod{1};
    // GRID1VR_CULL_HEAD: 1 (default) what a frame shows is chosen for where the head looks in VR, not
    // for the game's forward view; 0 the game's.
    bool cullHead{true};
    bool particles{true};     // GRID1VR_PARTICLES=0: smoke, dust and sparks are placed for the game's forward view, not for your head
    bool leaves{true};        // GRID1VR_LEAVES=0: the leaves of trees and the plants turn with your head, as GRID turns them with its camera
    bool headSound{true};     // GRID1VR_HEAD_SOUND=0: GRID's sounds turn with your head, as for loudspeakers in the room
    bool hideDriver{};        // GRID1VR_HIDE_DRIVER=1: the player's own body is not drawn while the race is in stereo
    unsigned wheelRotation{}; // GRID1VR_WHEEL_ROTATION (20..2520): how far the player's own wheel turns from one end to the other, in degrees; the cockpit's turns with it; 0 the game's
    bool levelCamera{true};   // GRID1VR_LEVEL_CAMERA=0: the cockpit's camera looks down as GRID's does, 3 to 10 degrees
    bool exposure{true};      // GRID1VR_EXPOSURE=0: the brightness goes by all an eye sees, not by what GRID's own camera shows
    unsigned cockpitPanels{25}; // GRID1VR_COCKPIT_PANELS (0..100): how bright a car interior's panels that are made to be seen from outside only are from their back; 0: they stay open
    unsigned nearCm{};        // GRID1VR_NEAR_CM (1..9): the car interior's near plane in VR; 0 the game's
    bool probe{};             // GRID1VR_PROBE=1, test builds only: log the game's render targets, cameras and passes
    unsigned eyePercent{100}; // GRID1VR_EYE_PERCENT (50..150): eye images at this share of the runtime's size
    unsigned fovPercent{100}; // GRID1VR_FOV_PERCENT (70..100): field of view drawn, as a share of each view's tangents
    bool fovFullWidth{};      // GRID1VR_FOV_FULL_WIDTH=1: that share only up and down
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
    bool noPostBlur{};        // GRID1VR_NO_POST_BLUR=1: VR without the game's motion blur
    unsigned mirror{1};       // GRID1VR_MIRROR: the game window in 3D shows 0 the right eye, 1 the left eye, 2 both, 3 nothing
    bool windowPresent{true}; // GRID1VR_WINDOW_PRESENT=0: the game's own Present to its window (black on D3D9On12)
    unsigned panelKey{VK_TAB}; // GRID1VR_PANEL_KEY: virtual-key code that opens the settings panel (0 none)
    unsigned panelPad{0x0080}; // GRID1VR_PANEL_PAD: Xbox controller button(s) (XINPUT_GAMEPAD_* mask) that open it (0 none; the right stick pressed)
    float screenDistance{2.2f}, screenWidth{2.8f}; // GRID1VR_SCREEN_CM=distance,width[,height[,curve %]] (virtual screen, centimetres)
    float screenHeight{}, screenCurve{}; // height above eye level (m); curve 0 flat .. 1 (centred on you)
    bool screenFollow{};      // GRID1VR_SCREEN_FOLLOW: the menu screen turns after you when you look well away from it
    // GRID1VR_HUD_CM=distance,width,drop: the race HUD's panel in the cockpit, ahead of the recentred
    // eyepoint (drop: how far below eye level its centre is). hudDrop here is the height of its
    // centre (negative: below eye level). The settings panel changes all three live.
    float hudDistance{2.0f}, hudWidth{2.0f}, hudDrop{-0.10f}, hudSide{};
    bool hudFollow{};         // GRID1VR_HUD_FOLLOW=1: the race HUD follows your view (else fixed in the cockpit)
    bool fpsFixed{true};      // GRID1VR_FPS_FIXED=0: the frame rate display follows your view (else fixed in place)
    char hudHide[160]{};      // GRID1VR_HUD_HIDE: the race HUD's parts left out, comma separated (hud_parts.cpp)
    unsigned ffbWeight{100};  // GRID1VR_FFB_WEIGHT (0..200): a wheel's steering forces and friction, percent of the game's own (ffb_scale.cpp)
    unsigned ffbEffects{100}; // GRID1VR_FFB_EFFECTS (0..200): a wheel's bumps, surfaces and impacts
    unsigned rumble{100};     // GRID1VR_RUMBLE (0..400): a controller's rumble (pad_rumble.cpp)
    unsigned rumbleEngine{};  // GRID1VR_RUMBLE_ENGINE (0..100): rumble from the engine on top of GRID's own
    unsigned rumbleBraking{}; // GRID1VR_RUMBLE_BRAKING (0..100): and from the brakes
    bool diagnostics{};       // GRID1VR_DIAGNOSTICS=1: more in the log (diagnostics.cpp); nothing else asks for it
    wchar_t files[MAX_PATH]{}; // GRID1VR_FILES: a folder with files GRID reads in the place of its own (game_files.cpp)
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
    bool supported{};       // it is a build listed in game_build.h
    int build = -1;         // which one (build::Id), -1 none
    bool knownFile{};       // told by the file's SHA-256; else by its program (RecogniseGame)
    unsigned sameSamples{}; // then: as many samples of that are a known build's (game_code.h)
    char sha256[65]{};
    uintptr_t imageBase{}, imageEnd{};
    uintptr_t textBegin{}, textEnd{};
    wchar_t path[MAX_PATH]{};
};
const Host& GetHost() noexcept;
// Looks at the program itself when the file is not a known one: where its code can first be read, before
// any part of the mod asks what is supported.
void RecogniseGame() noexcept;
// No VR after all, as if the player had not asked for it: decided before the game has its Direct3D.
void StayOnMonitor() noexcept;
// A file in the folder the launcher keeps its settings in (GRID1VR_DATA_DIR, else
// %LOCALAPPDATA%\GRID1VR), which is made when it is not there. False if there is none.
bool DataFile(const wchar_t* name, wchar_t (&path)[MAX_PATH]) noexcept;
// The running build's entry of a per-build table (null when the build is unknown or not the game).
template <class T> const T* ForBuild(const T (&table)[build::Count]) noexcept {
    const Host& host = GetHost();
    return host.supported ? &table[host.build] : nullptr;
}

IDirect3D9* ObserveDirect3D(IDirect3D9* d3d, bool on12) noexcept; // device_hooks.cpp
IDirect3DDevice9* ObservedDevice() noexcept;                       // the game's device, once created
#ifdef GRID1VR_TEST_HOOKS
void TestLost() noexcept;                                           // from now on it is lost
#endif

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
