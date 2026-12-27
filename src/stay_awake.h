#pragma once
// Windows turns the monitor off, and sends the PC to sleep, once nobody has touched the mouse or the keyboard for a
// while. A wheel, its pedals and a controller do not count, and GRID does nothing about it: in the middle of a long
// race on the monitor the picture would go dark. So Windows is told when one of them moves, as it is of a key press.
// Left alone, the monitor goes off as ever.
namespace grid1vr::stay_awake {

// Once GRID is played on the monitor: from its start on, or from where VR has ended. In VR nobody looks at it. On the
// thread that draws; again it does nothing.
void Begin() noexcept;
// As GRID ends: its thread does not stop in the middle of one of Windows' functions.
void Stop() noexcept;

} // namespace grid1vr::stay_awake
