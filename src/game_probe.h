#pragma once
#include "common.h"

// Development probe (test builds only, GRID1VR_PROBE=1): what the game draws and from where.
//
// A frame trace starts at the next Present after <log folder>\probe.request appears, or at the
// seconds after the first Present that GRID1VR_PROBE_AT names ("30,75"). It covers one frame, from
// that Present to the next, and is written to <log folder>\trace-<n>.txt: every render target, depth
// surface, viewport, clear, copy and draw, each with the game's call chain (return addresses into
// grid.exe on the stack). GRID1VR_PROBE_TARGETS=1 also saves every colour target as it is left
// (trace-<n>-<nn>.bmp). It changes nothing in the game.
namespace grid1vr::probe {

void HookDevice(IDirect3DDevice9* device) noexcept;
void OnPresent(IDirect3DDevice9* device) noexcept; // before each real Present
bool Tracing() noexcept;
// The game's shaders, from the module that hooks those device functions (eye_shaders.cpp).
void PixelShaderCreated(void* shader, const DWORD* code) noexcept;
void PixelShaderSet(void* shader) noexcept;
void VertexShaderCreated(void* shader, const DWORD* code) noexcept;
// A line in the running trace, from another module's hook (nothing without a trace).
void Note(const char* format, ...) noexcept;

} // namespace grid1vr::probe
