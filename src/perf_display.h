#pragma once
// The frame rate display in the headset (Ctrl+F, or GRID1VR_FPS=1 / the launcher from the start):
// frames per second and frame times, painted on the CPU into a small head-fixed quad (vr_screen.cpp).
#include <windows.h>
#include <d3d9.h>

namespace grid1vr::perf {

constexpr unsigned kWidth = 512, kHeight = 248;

struct Stats {
    double frameMs{};   // between frames (xrWaitFrame to xrWaitFrame), averaged
    double worstMs{};   // the longest of them
    double workMs{};    // from xrWaitFrame to the frame's submission: the game's and the mod's work
    double eyePassMs{}; // both eyes' scene passes in the cockpit (the render thread's time)
    bool cockpit{};     // the frame was in stereo (in the cockpit)
    double gpuPercent{-1}; // the headset's graphics card, all programs (gpu_load.h); -1: unknown
    double gpuMs{-1};      // the GPU's time for the game's frame (D3D9 timestamps); -1: unknown
    double cpuPercent{-1};       // the game's CPU time over all cores, percent; -1: unknown
    double cpuThreadPercent{-1}; // its busiest thread, percent of one core
    unsigned version{};
};

// While the display is shown (Touch each frame): the GPU's load, sampled once a second on a
// thread of its own, and its time for each frame, measured with timestamp queries around the
// frame's commands (OnFrameEnd before Present, OnFrameStart after it, on the render thread).
void Touch() noexcept;
double CpuPercent() noexcept;
double CpuThreadPercent() noexcept;
// The GPU load sampled all the time (the VR session's performance summary, perf_summary.cpp).
void KeepWatching() noexcept;
double GpuPercent() noexcept;
// The graphics card the headset is on: the one whose load counts.
void HeadsetOn(const LUID& adapter) noexcept;
double GpuMs() noexcept;
void OnFrameEnd(IDirect3DDevice9* device) noexcept;
void OnFrameStart(IDirect3DDevice9* device) noexcept;

// Where a frame in 3D has got to: it begins with what GRID draws once for both eyes. The card's time for
// each part, measured with the whole frame's; false while there is none.
enum Part { Shared, FirstEye, SecondEye, After, kParts };
void Begin(Part part) noexcept;
bool GpuParts(double (&ms)[kParts]) noexcept;

// Paints the display into pixels (kWidth x kHeight, 32-bit premultiplied BGRA).
bool Paint(BYTE* pixels, const Stats& stats) noexcept;

} // namespace grid1vr::perf
