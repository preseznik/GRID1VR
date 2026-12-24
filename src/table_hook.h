#pragma once
#include "common.h"

// How the mod takes part in the game's work. While it runs, GRID compares its own program code with a
// checksum taken at its start, a piece in every frame, and quits when a byte is different. The mod leaves
// that check alone and changes no code. The engine looks up most of what it calls in tables: those of its
// classes, and the list of the Windows functions the program imports. These are data, which the check does
// not cover. An entry is pointed at a function of the mod, which calls the game's own.
// code_check.cpp says in the log whether the code has stayed as it was.
namespace grid1vr {

// Points a table's entry at `detour` once it holds the function it should, with the expected bytes;
// *original gets that function. Logs what came of it, with `what` naming the part of the mod and the
// function.
bool SwapSlotRaw(const build::Slot* slot, const char* what, void* detour, void** original) noexcept;
template <class T> bool SwapSlot(const build::Slot* slot, const char* what, T detour, T* original) noexcept {
    return SwapSlotRaw(slot, what, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
}

// The same for a function the program imports from a DLL.
bool SwapImportRaw(uintptr_t entry, const char* function, const char* what, void* detour, void** original, const wchar_t* dll) noexcept;
template <class T>
bool SwapImport(const uintptr_t* entry, const char* function, const char* what, T detour, T* original, const wchar_t* dll = L"kernel32.dll") noexcept {
    return entry && SwapImportRaw(*entry, function, what, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original), dll);
}

// A function of the game that the mod only calls, once its bytes are as expected (else null, and a line
// in the log).
template <class T> T GameFunction(const build::Site* site, const char* what) noexcept {
    return site && build::MatchesAll(what, site, 1) ? reinterpret_cast<T>(site->at) : nullptr;
}

} // namespace grid1vr
