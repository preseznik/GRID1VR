#pragma once
#include "common.h"

// GRID's motion blur in the eyes (it stays on without GRID1VR_NO_POST_BLUR): each eye compared with its own
// picture of the frame before.
namespace grid1vr::eye_motion {

void Install() noexcept;
// Around the drawing of the main view for an eye, on the render thread.
void Before(BYTE* view, int eye) noexcept;
void After(BYTE* view, int eye) noexcept;
// A frame that is not drawn per eye: what an eye showed before it does not count any more.
void Forget() noexcept;

} // namespace grid1vr::eye_motion
