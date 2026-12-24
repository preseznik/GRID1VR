#include "diagnostics.h"
#include "common.h"
#include "perf_display.h"
#define PSAPI_VERSION 2 // from kernel32
#include <psapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cwchar>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace grid1vr::diagnostics {
namespace {

struct Sums {
    unsigned pictures = 0, frames = 0, in3d = 0;
    double longest = 0, waited = 0, longestWait = 0;
};
SRWLOCK lock = SRWLOCK_INIT;
Sums sums;

// What a loaded file says about itself: its version, and whether it is Microsoft's.
struct About {
    std::string version;
    bool microsoft = false;
};
About Read(HMODULE module) {
    About about;
    const HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16)) /* RT_VERSION */;
    const HGLOBAL loaded = found ? LoadResource(module, found) : nullptr;
    const auto text = static_cast<const wchar_t*>(loaded ? LockResource(loaded) : nullptr);
    if(!text) return about;
    const std::wstring_view all(text, SizeofResource(module, found) / sizeof *text);
    about.microsoft = all.find(L"Microsoft Corporation") != all.npos;
    constexpr wchar_t kFixed[] = {0x04BD, 0xFEEF}; // VS_FIXEDFILEINFO's signature; the file's version follows after one more number
    if(const size_t at = all.find(std::wstring_view(kFixed, 2)); at != all.npos && at + 8 <= all.size()) {
        char number[32];
        sprintf_s(number, "%u.%u.%u.%u", unsigned(all[at + 5]), unsigned(all[at + 4]), unsigned(all[at + 7]), unsigned(all[at + 6]));
        about.version = number;
    }
    return about;
}

// The files that have come into GRID since the last look. A log goes to other people: the player's own
// folder shows as ~.
void Files() {
    static std::vector<HMODULE> known;
    static const std::wstring home = [] {
        wchar_t path[MAX_PATH]{};
        return SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, 0, path)) ? std::wstring(path) : std::wstring();
    }();
    HMODULE loaded[1024];
    DWORD bytes = 0;
    if(!K32EnumProcessModules(GetCurrentProcess(), loaded, sizeof loaded, &bytes)) return;
    const size_t count = (std::min)(size_t(bytes) / sizeof *loaded, std::size(loaded));
    for(size_t i = 0; i < count; ++i) {
        if(std::find(known.begin(), known.end(), loaded[i]) != known.end()) continue;
        known.push_back(loaded[i]);
        HMODULE module{}; // kept while it is read: it may be let go at any time
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(loaded[i]), &module)) continue;
        wchar_t path[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
        const About about = Read(module);
        FreeLibrary(module);
        if(!length || about.microsoft) continue;
        const bool own = !home.empty() && _wcsnicmp(path, home.c_str(), home.size()) == 0 && path[home.size()] == L'\\';
        Log("diagnostics: in GRID: %s%ls %s", own ? "~" : "", own ? path + home.size() : path, about.version.empty() ? "(no version)" : about.version.c_str());
    }
}

std::string Percent(double value) {
    char text[16];
    if(value < 0) return "?";
    sprintf_s(text, "%.0f %%", value);
    return text;
}

} // namespace

void OnPicture(double ms) noexcept {
    if(!GetConfig().diagnostics) return;
    AcquireSRWLockExclusive(&lock);
    ++sums.pictures;
    sums.longest = (std::max)(sums.longest, ms);
    ReleaseSRWLockExclusive(&lock);
}

void OnHeadset(double waitedMs, bool in3d) noexcept {
    if(!GetConfig().diagnostics) return;
    AcquireSRWLockExclusive(&lock);
    ++sums.frames;
    sums.in3d += in3d;
    sums.waited += waitedMs;
    sums.longestWait = (std::max)(sums.longestWait, waitedMs);
    ReleaseSRWLockExclusive(&lock);
}

void Poll() noexcept {
    if(!GetConfig().diagnostics) return;
    static ULONGLONG since = 0;
    static unsigned round = 0;
    const ULONGLONG now = GetTickCount64();
    if(!since) {
        Log("diagnostics: on, a line a second");
        perf::KeepWatching();
        since = now;
    }
    if(now - since < 950) return;
    const double seconds = double(now - since) / 1000;
    since = now;
    AcquireSRWLockExclusive(&lock);
    const Sums s = std::exchange(sums, {});
    ReleaseSRWLockExclusive(&lock);
    char headset[96]{};
    if(s.frames) sprintf_s(headset, "; %u in 3D, waited %.1f ms a frame for the headset (at most %.1f)", s.in3d, s.waited / s.frames, s.longestWait);
    MEMORYSTATUSEX memory{sizeof memory};
    GlobalMemoryStatusEx(&memory);
    Log("diagnostics: %.0f pictures a second, the longest %.1f ms%s; graphics card %s, processor %s, GRID's busiest thread %s; %llu MB of address space free",
        s.pictures / seconds, s.longest, headset, Percent(perf::GpuPercent()).c_str(), Percent(perf::CpuPercent()).c_str(),
        Percent(perf::CpuThreadPercent()).c_str(), memory.ullAvailVirtual >> 20);
    if(round++ % 10 == 0) Files();
}

} // namespace grid1vr::diagnostics
