#include "common.h"
#include <MinHook.h>
#include <cstdlib>
#include <iterator>

// NVIDIA's driver keeps what it has compiled of a program's shaders in one file, and maps the whole file
// into the program. The file grows in steps, each once the one before is full: 1 MB, 16 MB, 256 MB. The
// last of these is room in GRID's 2 GB of address space that a race in VR needs, for contents that are
// little more than 16 MB. The launcher removes a file that has grown so far before a session starts
// (ShaderCache.cs); here the driver does not get one of that size while GRID runs, and goes on with what it
// has.
namespace grid1vr::driver_cache {
namespace {

constexpr ULONGLONG kMB = 1024 * 1024;
ULONGLONG most = 32 * kMB;

using CreateMappingFn = HANDLE(WINAPI*)(HANDLE file, LPSECURITY_ATTRIBUTES security, DWORD protection, DWORD sizeHigh, DWORD sizeLow, LPCWSTR name);
CreateMappingFn realCreateMapping{};

bool IsCache(HANDLE file) {
    wchar_t path[2 * MAX_PATH];
    const DWORD length = GetFinalPathNameByHandleW(file, path, DWORD(std::size(path)), VOLUME_NAME_NONE);
    return length > 5 && length < std::size(path) && _wcsicmp(path + length - 5, L".nvph") == 0;
}

HANDLE WINAPI HookCreateMapping(HANDLE file, LPSECURITY_ATTRIBUTES security, DWORD protection, DWORD sizeHigh, DWORD sizeLow, LPCWSTR name) {
    if(file && file != INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        ULONGLONG size = ULONGLONG(sizeHigh) << 32 | sizeLow;
        LARGE_INTEGER whole{};
        if(!size && GetFileSizeEx(file, &whole)) size = ULONGLONG(whole.QuadPart);
        if(size >= kMB && IsCache(file)) {
            const bool refused = size > most;
            static volatile LONG told = 0;
            if(InterlockedIncrement(&told) <= 12)
                Log("driver cache: %u MB for the shaders NVIDIA's driver has compiled%s", unsigned(size / kMB), refused ? ": not given, GRID has no room for it" : "");
            if(refused) {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return nullptr;
            }
        }
        SetLastError(error);
    }
    return realCreateMapping(file, security, protection, sizeHigh, sizeLow, name);
}

} // namespace

// Before Direct3D 12 starts, which loads the driver.
void Install() noexcept {
    if(!GetConfig().vr) return;
#ifdef GRID1VR_TEST_HOOKS
    // GRID1VR_TEST_DRIVER_CACHE=<MB>: the largest file it gets.
    char megabytes[8]{};
    if(GetEnvironmentVariableA("GRID1VR_TEST_DRIVER_CACHE", megabytes, sizeof megabytes)) most = ULONGLONG(atoi(megabytes)) * kMB;
#endif
    void* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CreateFileMappingW"));
    MH_STATUS status = target ? MH_CreateHook(target, reinterpret_cast<void*>(&HookCreateMapping), reinterpret_cast<void**>(&realCreateMapping)) : MH_ERROR_FUNCTION_NOT_FOUND;
    if(status == MH_OK) status = MH_EnableHook(target);
    if(status != MH_OK) Log("driver cache: not watched (%s)", MH_StatusToString(status));
}

} // namespace grid1vr::driver_cache
