#include "table_hook.h"

namespace grid1vr {
namespace {

// Test runs without the mod in the game's work: GRID1VR_TEST_NO_HOOKS=1.
bool Off(const char* what) {
#ifdef GRID1VR_TEST_HOOKS
    static const bool off = GetEnvironmentVariableA("GRID1VR_TEST_NO_HOOKS", nullptr, 0) != 0;
    if(off) Log("%s: not attached (GRID1VR_TEST_NO_HOOKS)", what);
    return off;
#else
    static_cast<void>(what);
    return false;
#endif
}

// The game may call through the entry at any time, so *original is there before the detour is.
bool Point(uintptr_t at, void* detour, void** original) {
    auto entry = reinterpret_cast<void**>(at);
    DWORD before = 0, unused = 0;
    if(!VirtualProtect(entry, sizeof *entry, PAGE_READWRITE, &before)) return false;
    *original = *entry;
    InterlockedExchangePointer(entry, detour);
    VirtualProtect(entry, sizeof *entry, before, &unused);
    return true;
}

} // namespace

bool SwapSlotRaw(const build::Slot* slot, const char* what, void* detour, void** original) noexcept {
    if(Off(what)) return false;
    if(!slot || !slot->at) {
        Log("%s: not known for this build", what);
        return false;
    }
    const uintptr_t holds = *reinterpret_cast<const uintptr_t*>(slot->at);
    if(holds != slot->function.at || !build::Matches(slot->function)) {
        Log("%s: the table entry at %08x holds %08x, not the function expected there; not attached", what, unsigned(slot->at), unsigned(holds));
        return false;
    }
    const bool ok = Point(slot->at, detour, original);
    Log("%s at %08x: %s", what, unsigned(holds), ok ? "attached" : "its table cannot be written");
    return ok;
}

bool SwapImportRaw(uintptr_t entry, const char* function, const char* what, void* detour, void** original, const wchar_t* dll) noexcept {
    if(Off(what)) return false;
    // Windows may have put a function of its own there (a compatibility setting): that one is called on.
    const HMODULE from = GetModuleHandleW(dll);
    const auto usual = reinterpret_cast<uintptr_t>(from ? GetProcAddress(from, function) : nullptr);
    const uintptr_t holds = *reinterpret_cast<const uintptr_t*>(entry);
    // Or none at all: a copy of the game that keeps its imports elsewhere has only the old list here.
    constexpr DWORD kRuns = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    MEMORY_BASIC_INFORMATION there{};
    if(!VirtualQuery(reinterpret_cast<const void*>(holds), &there, sizeof there) || there.State != MEM_COMMIT || !(there.Protect & kRuns)) {
        Log("%s: the import of %s holds no function (%08x); not attached", what, function, unsigned(holds));
        return false;
    }
    HMODULE theirs{}, mine{}; // or another part of the mod has
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(holds), &theirs);
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&SwapImportRaw), &mine);
    const bool ok = Point(entry, detour, original);
    Log("%s: %s%s", what, ok ? "attached" : "the imports cannot be written", holds == usual || theirs == mine ? "" : " (it was another function than usual)");
    return ok;
}

} // namespace grid1vr
