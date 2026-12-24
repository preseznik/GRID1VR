#include "desktop_change.h"
#include "table_hook.h"
#include <atomic>
#include <cstring>

namespace grid1vr::desktop_change {
namespace {

// DdQueryDisplaySettingsUniqueness; gdi32.dll has it under this name.
constexpr char kCount[] = "GdiEntry13";
using CountFn = UINT(WINAPI*)();
CountFn realCount{};
UINT atStart{};
std::atomic<UINT> seen{}, changes{};
#ifdef GRID1VR_TEST_HOOKS
std::atomic<int> test{};
#endif

UINT WINAPI Count() {
    UINT now = realCount();
#ifdef GRID1VR_TEST_HOOKS
    now += test != 0;
#endif
    if(seen.exchange(now) != now && ++changes <= 20)
        Log("the desktop has changed (its resolution, or a monitor that sleeps, wakes, comes or goes), the %u. time: GRID's picture stays as it is", changes.load());
#ifdef GRID1VR_TEST_HOOKS
    if(test == 2) return now;
#endif
    return atStart;
}

// Where a module keeps the address of a function that it imports.
void** Entry(HMODULE module, const char* function) {
    const auto base = reinterpret_cast<BYTE*>(module);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const DWORD imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    for(auto dll = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imports); imports && dll->Name; ++dll) {
        if(!dll->OriginalFirstThunk) continue;
        auto name = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + dll->OriginalFirstThunk);
        for(auto entry = reinterpret_cast<void**>(base + dll->FirstThunk); name->u1.AddressOfData; ++name, ++entry)
            if(!IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal) && !strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData)->Name, function)) return entry;
    }
    return nullptr;
}

} // namespace

void Start(HMODULE d3d9) noexcept {
    if(realCount || !d3d9) return;
    void** entry = Entry(d3d9, kCount);
    if(!entry || !*entry) {
        Log("desktop: Direct3D 9 does not ask for its changes as expected; GRID may lose its picture when a monitor goes to sleep");
        return;
    }
    atStart = seen = reinterpret_cast<CountFn>(*entry)();
    SwapImportRaw(reinterpret_cast<uintptr_t>(entry), kCount, "desktop: its changes, for Direct3D 9", reinterpret_cast<void*>(&Count), reinterpret_cast<void**>(&realCount), L"gdi32.dll");
}

#ifdef GRID1VR_TEST_HOOKS
void Test(int way) noexcept { test = way; }
#endif

} // namespace grid1vr::desktop_change
