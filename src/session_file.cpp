#include "common.h"
#include <cwchar>

// The launcher's settings for a game that Steam started. SteamStub can refuse a direct start and
// have Steam start GRID again by itself; that copy has none of the launcher's environment. So the
// launcher also writes the session's GRID1VR_*, XR_RUNTIME_JSON and DISABLE_* values to GRID1VR_Session.env
// next to grid.exe (UTF-16 lines NAME=VALUE, removed when the session ends), and when the
// environment has no GRID1VR_ACTIVE they are taken from there: only while the launcher process that
// wrote it (GRID1VR_SUPERVISOR) is still running, so a file left behind by a crash never turns VR on
// by itself. Called from DllMain: kernel32 only. From rFactor1VR's session_file.cpp.

namespace grid1vr {
namespace {

bool fromFile = false;

bool Allowed(const wchar_t* name) {
#ifdef GRID1VR_TEST_HOOKS
    if(wcsncmp(name, L"XRSIM_", 6) == 0) return true; // the simulated headset: its folder, and what it can do
#endif
    return wcsncmp(name, L"GRID1VR_", 8) == 0 || wcscmp(name, L"XR_RUNTIME_JSON") == 0 ||
           wcsncmp(name, L"DISABLE_", 8) == 0; // OpenXR API layers the player turned off for GRID
}

bool LauncherRunning(const wchar_t* pidText) {
    wchar_t* end{};
    const unsigned long pid = wcstoul(pidText, &end, 10);
    if(!pid || end == pidText || *end) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if(!process) return false;
    DWORD code = 0;
    wchar_t image[MAX_PATH]{};
    DWORD size = MAX_PATH;
    const bool alive = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE && QueryFullProcessImageNameW(process, 0, image, &size);
    CloseHandle(process);
#ifdef GRID1VR_TEST_HOOKS
    if(alive) return true; // a test script (dev-run.ps1) stands in for the launcher
#endif
    const wchar_t* name = alive ? wcsrchr(image, L'\\') : nullptr;
    return name && _wcsicmp(name + 1, L"GRID1VR.exe") == 0;
}

// Lines NAME=VALUE of a UTF-16 file, in memory that stays.
struct Lines {
    static constexpr int kMost = 96;
    wchar_t text[8192];
    wchar_t* names[kMost];
    wchar_t* values[kMost];
    int count = 0;

    bool Read(const wchar_t* path) {
        HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if(file == INVALID_HANDLE_VALUE) return false;
        DWORD read = 0;
        const BOOL ok = ReadFile(file, text, sizeof text - sizeof(wchar_t), &read, nullptr);
        CloseHandle(file);
        if(!ok || read < 2 || read % 2 || read >= sizeof text - sizeof(wchar_t)) return false; // unreadable or too long
        text[read / 2] = 0;
        wchar_t* cursor = text[0] == 0xFEFF ? text + 1 : text;
        while(*cursor && count < kMost) { // split in place
            wchar_t* line = cursor;
            wchar_t* next = wcschr(cursor, L'\n');
            if(next) { *next = 0; cursor = next + 1; }
            else cursor += wcslen(cursor);
            if(wchar_t* cr = wcschr(line, L'\r')) *cr = 0;
            wchar_t* equals = wcschr(line, L'=');
            if(!equals || equals == line) continue;
            *equals = 0;
            if(!Allowed(line)) continue;
            names[count] = line;
            values[count++] = equals + 1;
        }
        return true;
    }
    void Set() const {
        for(int i = 0; i < count; ++i) SetEnvironmentVariableW(names[i], values[i]);
    }
};

void LoadSession() {
    wchar_t probe[4]{};
    if(GetEnvironmentVariableW(L"GRID1VR_ACTIVE", probe, 4)) return; // started by the launcher itself
    wchar_t path[MAX_PATH + 32]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* slash = length && length < MAX_PATH ? wcsrchr(path, L'\\') : nullptr;
    if(!slash) return;
    wcscpy_s(slash + 1, _countof(path) - static_cast<size_t>(slash + 1 - path), L"GRID1VR_Session.env");
    static Lines lines;
    if(!lines.Read(path)) return;
    bool launcher = false; // the one that wrote them must still be running
    for(int i = 0; i < lines.count; ++i)
        if(wcscmp(lines.names[i], L"GRID1VR_SUPERVISOR") == 0) launcher = LauncherRunning(lines.values[i]);
    if(!launcher) return;
    lines.Set();
    fromFile = true;
}

} // namespace

bool SessionFromFile() noexcept { return fromFile; }

void LoadSessionFile() noexcept {
    LoadSession();
#ifdef GRID1VR_TEST_HOOKS
    // A test with the real launcher, which knows nothing of the test's settings: test.env in its data folder.
    wchar_t path[MAX_PATH + 16]{};
    const DWORD length = GetEnvironmentVariableW(L"GRID1VR_DATA_DIR", path, MAX_PATH);
    static Lines test;
    if(length && length < MAX_PATH && wcscat_s(path, L"\\test.env") == 0 && test.Read(path)) test.Set();
#endif
}

} // namespace grid1vr
