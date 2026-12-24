#pragma once
#include "common.h"

// GRID is a 32-bit game that Windows gives 2 GB of address space, and VR has to share it.
namespace grid1vr::memory_watch {

// Logs what is free now, and in a memory trace what has come since the last line.
void Note(const char* when) noexcept;
// Every few seconds, on a thread of its own: logs when the room gets short.
void Poll() noexcept;

#ifdef GRID1VR_TEST_HOOKS
void InstallTrace() noexcept; // from DllMain
void Step(const char* when) noexcept; // a line in the memory trace only
#else
inline void Step(const char*) noexcept {}
#endif

} // namespace grid1vr::memory_watch
