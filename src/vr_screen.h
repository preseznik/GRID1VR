#pragma once
#include "common.h"
#include "hud_place.h"

// OpenXR output for the game.
//
// The game renders through D3D9On12 on a D3D12 device this module creates on the OpenXR
// runtime's adapter. Every image the headset shows is a "plane": a D3D9 render-target texture
// on the game device, whose underlying D3D12 resource is copied into a shared texture, which a
// private D3D11 device (owner of the OpenXR session) blits into an OpenXR swapchain.
//
// Frame loop (all on the game thread, in the Present hook): end the frame begun at the previous
// Present (copy its planes, submit layers), then xrWaitFrame/xrBeginFrame the next one and locate
// its views, which the game's next frame renders with.
//   - Without stereo: the back buffer on a flat virtual screen (quad layer).
//   - With stereo (stereo.cpp, once the game's scene render is known): the scene is drawn once per
//     eye into this module's eye targets with the poses from GetStereoEyes, and MarkStereoFrame
//     submits them as a projection layer.
namespace grid1vr::vr {

// Before the D3D9 object exists: OpenXR instance, system, adapter, D3D12 device and queue,
// D3D11 device and session. On success returns AddRef'd D3D12 device and queue for D3D9On12.
bool Prepare(IUnknown** d3d12Device, IUnknown** d3d12Queue) noexcept;

// The width/height of the display the game draws for (its aspect setting), which differs from the
// image's when the game renders at the eye size: the flat screen and the HUD panel use it.
void SetDisplayAspect(float aspect) noexcept;

// The per-eye image size, once Prepare has succeeded (false before).
bool EyeSize(UINT& width, UINT& height) noexcept;

// Game thread, inside the Present hook, before the real Present.
void OnPresent(IDirect3DDevice9* device) noexcept;
// After OnPresent: what VR showed this frame, for the game's window (none of it antialiased; all null when
// it showed nothing, but for the shape). Valid until the next OnPresent.
struct Shown {
    IDirect3DTexture9* eyes[2]{};  // a race in 3D, or the menus: left, right
    float level{};                 // how far down their pictures looks straight ahead: 0 the top, 1 the bottom
    IDirect3DTexture9* hud{};      // the race HUD that lies over them, if there is one
    IDirect3DTexture9* screen{};   // or the menu screen's picture
    float shape{};                 // how much wider than high the HUD and the menu screen are meant to look
    bool menus{};                  // the eyes see the menus
    explicit operator bool() const noexcept { return eyes[0] || screen; }
};
const Shown& ShownNow() noexcept;
// The graphics card VR renders on (the runtime's adapter), empty before VR starts.
const wchar_t* AdapterName() noexcept;
// VR is set up and not ended (its images come, or will).
bool Live() noexcept;
// Somebody has the headset on their head and sees GRID in it, as far as its software tells (headset_worn.h). On any thread.
bool Worn() noexcept;

// After OnPresent: the headset sets the pace of the game's frames, by the wait for the one that begins now.
bool Paces() noexcept;

// One eye of the frame being rendered.
struct Eye {
    IDirect3DSurface9* target{};   // eye render target (owned by this module, valid until the next Present)
    UINT width{}, height{};
    float tanLeft{}, tanRight{}, tanUp{}, tanDown{}; // field of view tangents (left and down negative)
    // Eye relative to the recentred head reference, as a change to the game camera's view matrix:
    // V_eye = V_game * viewAdjust (row vectors, left-handed game camera space, metres).
    float viewAdjust[16]{};
    // The same eye as a right-handed (OpenXR and the engine's camera space: +X right, +Y up, -Z ahead)
    // row-vector transform from eye space to the recentred head space, metres:
    // W_eye = eyePose * W_head for a camera world matrix W (rows right, up, back, position).
    float eyePose[16]{};
};

// Game thread, before the main scene renders: true if this frame should be drawn in stereo, with
// both eyes filled in. `seated`: you sit in the car, with the seat where the player has moved it. `menus`: their garage
// is around you. What is ahead there is where the flat screen was, on which you have just looked at them, and the other way
// round once they are left.
bool GetStereoEyes(IDirect3DDevice9* device, Eye (&eyes)[2], bool seated, bool menus) noexcept;

// The next stereo frame puts the cockpit's middle where the head is then: for a new race. Back from the
// flat screen (a pause, another camera) the cockpit is where it was.
void RecenterNext() noexcept;

// Both eyes were drawn this frame: submit them as a projection layer at the next Present, with so much of their light (0 to 1).
// menus: it is the menus' garage, and their flat parts hang there, whatever the player has set for the race's HUD.
void MarkStereoFrame(float light = 1, const HudPlace* menus = nullptr) noexcept;
// In the place of drawing the eyes this frame: the last ones, which were shown in the frame before, are
// shown once more, where the head was then. False when they are not there any more.
bool RepeatStereoFrame() noexcept;
// The same for the flat screen: it stays as it is, whatever the game draws this frame.
void RepeatScreen() noexcept;

// The race HUD's own image (width x height, alpha kept), shown as a panel in the cockpit over the
// eyes of a stereo frame once MarkHudFrame is called for it. Null if it cannot be made.
IDirect3DSurface9* HudTarget(IDirect3DDevice9* device, UINT width, UINT height) noexcept;
// Its depth buffer: for the menus' flat parts, some of which lie behind others. Null when there is none.
IDirect3DSurface9* HudDepth(IDirect3DDevice9* device) noexcept;
void MarkHudFrame() noexcept;
// Where the race's panel is now.
HudPlace HudNow() noexcept;

// Before IDirect3DDevice9::Reset: releases the D3DPOOL_DEFAULT resources this module owns.
void OnReset() noexcept;

// At ExitProcess, while the runtime and graphics DLLs are still loaded: destroys the OpenXR
// swapchains, spaces, session and instance.
void Shutdown() noexcept;

} // namespace grid1vr::vr
