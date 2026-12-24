#include "memory_watch.h"
#include "graphics_memory.h"
#include <MinHook.h>
#define PSAPI_VERSION 2 // from kernel32
#include <psapi.h>
#include <intrin.h>
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <vector>

// grid.exe has 2 GB of address space: SteamStub does not accept a changed header, so it cannot have
// more. The game's own arena, the graphics driver, Direct3D 12 and the headset's runtime fill most of it,
// and once there is no room for a buffer GRID crashes where it writes to it. So the log says how much
// is left.
//
// Test builds, GRID1VR_MEMORY_TRACE=1: <log folder>\memory.txt gets every reservation and mapping of
// 1 MB or more with the code that asked for it, and with each line of Note() the blocks that are new or gone.
// What the kernel maps for the graphics card shows only there.
namespace grid1vr::memory_watch {
namespace {

constexpr size_t kMB = 1024 * 1024;

struct Block { uintptr_t base; size_t size, committed; DWORD type, protect; };
struct Space { size_t free = 0, largest = 0; };

template <class T> Space Walk(T&& block) {
    Space space;
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    const auto last = reinterpret_cast<uintptr_t>(info.lpMaximumApplicationAddress);
    Block current{};
    MEMORY_BASIC_INFORMATION region{};
    for(uintptr_t at = reinterpret_cast<uintptr_t>(info.lpMinimumApplicationAddress); at < last && VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof region);) {
        const auto base = reinterpret_cast<uintptr_t>(region.BaseAddress);
        if(region.State == MEM_FREE) {
            const size_t size = (std::min)(size_t(region.RegionSize), size_t(last + 1 - base));
            space.free += size;
            space.largest = (std::max)(space.largest, size);
        } else {
            const auto owner = reinterpret_cast<uintptr_t>(region.AllocationBase);
            if(owner != current.base) {
                if(current.base) block(current);
                current = {owner, 0, 0, region.Type, region.AllocationProtect};
            }
            current.size += region.RegionSize;
            if(region.State == MEM_COMMIT) current.committed += region.RegionSize;
        }
        at = base + region.RegionSize;
        if(at < base) break;
    }
    if(current.base) block(current);
    return space;
}

size_t FreeNow() {
    MEMORYSTATUSEX memory{sizeof memory};
    return GlobalMemoryStatusEx(&memory) ? size_t(memory.ullAvailVirtual) : 0;
}

#ifdef GRID1VR_TEST_HOOKS
HANDLE trace = INVALID_HANDLE_VALUE;
std::mutex lock;
std::vector<Block> known;

void Write(const char* text, int length) {
    DWORD written;
    if(length > 0) WriteFile(trace, text, DWORD(length), &written, nullptr);
}

// The code addresses on this thread's stack, by module, from the newest on. Some are left over from earlier calls.
int Callers(char* out, int size) {
    int used = 0, found = 0;
    const auto tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const auto end = reinterpret_cast<uintptr_t>(tib->StackBase);
    for(auto at = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()); at + 4 <= end && found < 26 && used < size - 90; at += 4) {
        const uintptr_t value = *reinterpret_cast<const uintptr_t*>(at);
        MEMORY_BASIC_INFORMATION target{};
        if(value < 0x10000 || !VirtualQuery(reinterpret_cast<void*>(value), &target, sizeof target) || target.Type != MEM_IMAGE ||
           !(target.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            continue;
        char path[MAX_PATH]{};
        const auto module = reinterpret_cast<uintptr_t>(target.AllocationBase);
        GetModuleFileNameA(reinterpret_cast<HMODULE>(module), path, MAX_PATH);
        const char* name = strrchr(path, '\\');
        name = name ? name + 1 : path;
        if(_stricmp(name, "ntdll.dll") == 0) continue;
        used += sprintf_s(out + used, size_t(size - used), " %s+%X", name, unsigned(value - module));
        ++found;
    }
    return used;
}

void Taken(const char* how, uintptr_t base, size_t size, unsigned kind, unsigned protect) {
    static thread_local bool inside = false;
    if(inside || size < kMB) return;
    inside = true;
    char text[3000];
    int used = sprintf_s(text, "%9.3f %8lu %s %8.2f MB at %08x, type %x protect %x:", GetTickCount64() % 100000000 / 1000.0, GetCurrentThreadId(), how, double(size) / kMB, unsigned(base), kind, protect);
    used += Callers(text + used, int(sizeof text) - used - 2);
    text[used++] = '\r';
    text[used++] = '\n';
    Write(text, used);
    inside = false;
}

using AllocateFn = LONG(NTAPI*)(HANDLE, void**, ULONG_PTR, SIZE_T*, ULONG, ULONG);
using MapFn = LONG(NTAPI*)(HANDLE, HANDLE, void**, ULONG_PTR, SIZE_T, LARGE_INTEGER*, SIZE_T*, DWORD, ULONG, ULONG);
AllocateFn realAllocate{};
MapFn realMap{};

LONG NTAPI HookAllocate(HANDLE process, void** base, ULONG_PTR zeroBits, SIZE_T* size, ULONG type, ULONG protect) {
    const bool fresh = base && !*base;
    const LONG status = realAllocate(process, base, zeroBits, size, type, protect);
    if(fresh && size && process == GetCurrentProcess())
        Taken(status >= 0 ? "allocated" : "REFUSED", reinterpret_cast<uintptr_t>(*base), *size, type, protect);
    return status;
}

LONG NTAPI HookMap(HANDLE section, HANDLE process, void** base, ULONG_PTR zeroBits, SIZE_T commit, LARGE_INTEGER* offset, SIZE_T* size, DWORD inherit, ULONG type, ULONG protect) {
    const LONG status = realMap(section, process, base, zeroBits, commit, offset, size, inherit, type, protect);
    if(size && base && process == GetCurrentProcess()) Taken(status >= 0 ? "mapped   " : "NOT MAPPED", reinterpret_cast<uintptr_t>(*base), *size, type, protect);
    return status;
}

void Compare(const char* when) {
    std::lock_guard guard(lock);
    std::vector<Block> now;
    now.reserve(known.size() + 256);
    const Space space = Walk([&](const Block& b) { now.push_back(b); });
    char text[600];
    size_t used = 0, gone = 0;
    for(const Block& b : now) used += b.size;
    Write(text, sprintf_s(text, "=== %s: %zu MB taken, %zu MB free, largest %zu MB\r\n", when, used / kMB, space.free / kMB, space.largest / kMB));
    for(const Block& b : now) {
        const auto before = std::lower_bound(known.begin(), known.end(), b.base, [](const Block& a, uintptr_t base) { return a.base < base; });
        if(b.size < kMB || (before != known.end() && before->base == b.base && before->size == b.size)) continue;
        char path[MAX_PATH]{};
        if(b.type != MEM_PRIVATE) GetMappedFileNameA(GetCurrentProcess(), reinterpret_cast<void*>(b.base), path, MAX_PATH);
        const char* name = strrchr(path, '\\');
        Write(text, sprintf_s(text, "      new %08x %8.2f MB, %8.2f committed, %s protect %lx %s\r\n", unsigned(b.base), double(b.size) / kMB, double(b.committed) / kMB,
                              b.type == MEM_IMAGE ? "image" : b.type == MEM_MAPPED ? "mapped" : "private", b.protect, name ? name + 1 : ""));
    }
    for(const Block& b : known) {
        const auto after = std::lower_bound(now.begin(), now.end(), b.base, [](const Block& a, uintptr_t base) { return a.base < base; });
        if(after != now.end() && after->base == b.base) continue;
        gone += b.size;
        if(b.size >= kMB)
            Write(text, sprintf_s(text, "      gone %08x %8.2f MB, %8.2f committed, %s protect %lx \r\n", unsigned(b.base), double(b.size) / kMB, double(b.committed) / kMB,
                                  b.type == MEM_IMAGE ? "image" : b.type == MEM_MAPPED ? "mapped" : "private", b.protect));
    }
    if(gone >= kMB) Write(text, sprintf_s(text, "      %zu MB let go\r\n", gone / kMB));
    known.swap(now);
}
#endif

size_t told = 0; // free at the last line in the log

} // namespace

void Note(const char* when) noexcept {
    const Space space = Walk([](const Block&) {});
    Log("address space: %zu MB free, the largest piece %zu MB (%s)", space.free / kMB, space.largest / kMB, when);
    told = space.free;
    if(const auto card = graphics_memory::Now(); card.textures)
        Log("graphics memory: %u textures (%zu MB) and %u fixed buffers so far (%zu MB) on the graphics card only; with a copy here: %u of these textures (%zu MB), %u others so far (%zu MB)",
            card.textures, card.bytes / kMB, card.buffers, card.bufferBytes / kMB, card.kept, card.keptBytes / kMB, card.managed, card.managedBytes / kMB);
#ifdef GRID1VR_TEST_HOOKS
    if(trace != INVALID_HANDLE_VALUE) Compare(when);
#endif
}

void Poll() noexcept {
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if(now < next || !told) return;
    next = now + 5000;
    const size_t free = FreeNow();
    if(free + 50 * kMB < told) Note(free < 200 * kMB ? "GRID may run out of it" : "less than before");
    else if(free > told + 200 * kMB) told = free; // a race has ended: the next one is told again
}

#ifdef GRID1VR_TEST_HOOKS
void Step(const char* when) noexcept {
    if(trace != INVALID_HANDLE_VALUE) Compare(when);
}

void InstallTrace() noexcept {
    wchar_t on[4]{}, folder[MAX_PATH]{}, path[MAX_PATH]{};
    if(!GetEnvironmentVariableW(L"GRID1VR_MEMORY_TRACE", on, 4) || on[0] != L'1' || !GetEnvironmentVariableW(L"GRID1VR_LOG_DIR", folder, MAX_PATH - 12)) return;
    swprintf_s(path, L"%s\\memory.txt", folder);
    trace = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if(trace == INVALID_HANDLE_VALUE) return;
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto hook = [&](const char* name, void* detour, void** real) {
        void* target = reinterpret_cast<void*>(GetProcAddress(ntdll, name));
        return target && MH_CreateHook(target, detour, real) == MH_OK && MH_EnableHook(target) == MH_OK;
    };
    MH_Initialize();
    Compare("the renderer loads");
    hook("NtAllocateVirtualMemory", reinterpret_cast<void*>(&HookAllocate), reinterpret_cast<void**>(&realAllocate));
    hook("NtMapViewOfSection", reinterpret_cast<void*>(&HookMap), reinterpret_cast<void**>(&realMap));
}
#endif

} // namespace grid1vr::memory_watch
