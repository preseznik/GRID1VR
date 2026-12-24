#pragma once

// The launcher's "Diagnostic logging" (GRID1VR_DIAGNOSTICS=1): a line a second about the pictures, the load
// and the memory, and every file that is loaded into GRID and is not Microsoft's, with its version. For a
// problem that leaves no crash report: a low frame rate, short hangs, another program's overlay.
// It only counts and writes. Nothing else asks whether it is on, so VR is the same with it and without.
namespace grid1vr::diagnostics {

void OnPicture(double ms) noexcept;                  // after each picture: how long it took
void OnHeadset(double waitedMs, bool in3d) noexcept; // each of the headset's frames: how long GRID waited for it
void Poll() noexcept;                                // twice a second, on the watcher's thread

} // namespace grid1vr::diagnostics
