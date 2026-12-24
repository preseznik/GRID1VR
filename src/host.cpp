#include "common.h"
#include "game_build.h"
#include <bcrypt.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <iterator>
#include <locale.h>
#include <mutex>

namespace grid1vr {
namespace {

bool EnvFlag(const wchar_t* name) {
    wchar_t value[8]{};
    const DWORD n = GetEnvironmentVariableW(name, value, 8);
    return n == 1 && value[0] == L'1';
}

unsigned EnvNumber(const wchar_t* name, unsigned fallback) {
    wchar_t value[16]{};
    const DWORD n = GetEnvironmentVariableW(name, value, 16);
    if(!n || n >= 16) return fallback;
    wchar_t* end{};
    const unsigned long parsed = wcstoul(value, &end, 10);
    return end && *end == 0 ? static_cast<unsigned>(parsed) : fallback;
}

// "a,b,c" decimal numbers (invariant: '.' decimal point); false unless all `count` parse.
bool EnvFloats(const wchar_t* name, float* out, int count) {
    wchar_t text[96]{};
    const DWORD n = GetEnvironmentVariableW(name, text, 96);
    if(!n || n >= 96) return false;
    float values[5]{};
    if(count > 5) return false;
    wchar_t* cursor = text;
    for(int i = 0; i < count; ++i) {
        wchar_t* end{};
        values[i] = wcstof(cursor, &end);
        if(end == cursor || !std::isfinite(values[i])) return false;
        if(i + 1 < count) {
            if(*end != L',') return false;
            cursor = end + 1;
        } else if(*end) {
            return false;
        }
    }
    for(int i = 0; i < count; ++i) out[i] = values[i];
    return true;
}

Config LoadConfig() {
    Config c{};
    c.active = EnvFlag(L"GRID1VR_ACTIVE");
    if(!c.active) return c;
    c.on12 = EnvFlag(L"GRID1VR_D3D9ON12");
    c.vr = EnvFlag(L"GRID1VR_VR");
    if(c.vr) c.on12 = true;
#ifdef GRID1VR_TEST_HOOKS
    c.probe = EnvFlag(L"GRID1VR_PROBE");
#endif
    wchar_t stereo[4]{};
    c.stereo = !(GetEnvironmentVariableW(L"GRID1VR_STEREO", stereo, 4) == 1 && stereo[0] == L'0');
    c.stereoOutside = EnvNumber(L"GRID1VR_STEREO_OUTSIDE", 0) != 0;
    c.steadyCockpit = EnvNumber(L"GRID1VR_STEADY_COCKPIT", 1) != 0;
    c.cockpitStart = EnvNumber(L"GRID1VR_COCKPIT_START", 1) != 0;
    c.carLod = (std::min)(EnvNumber(L"GRID1VR_CAR_LOD", 1), 1u);
    c.cullHead = EnvNumber(L"GRID1VR_CULL_HEAD", 1) != 0;
    c.particles = EnvNumber(L"GRID1VR_PARTICLES", 1) != 0;
    c.leaves = EnvNumber(L"GRID1VR_LEAVES", 1) != 0;
    c.headSound = EnvNumber(L"GRID1VR_HEAD_SOUND", 1) != 0;
    c.hideDriver = EnvNumber(L"GRID1VR_HIDE_DRIVER", 0) != 0;
    c.wheelRotation = EnvNumber(L"GRID1VR_WHEEL_ROTATION", 0);
    if(c.wheelRotation) c.wheelRotation = std::clamp(c.wheelRotation, 20u, 2520u);
    c.levelCamera = EnvNumber(L"GRID1VR_LEVEL_CAMERA", 1) != 0;
    c.exposure = EnvNumber(L"GRID1VR_EXPOSURE", 1) != 0;
    c.cockpitPanels = EnvNumber(L"GRID1VR_COCKPIT_PANELS", 1) != 0;
    c.nearCm = (std::min)(EnvNumber(L"GRID1VR_NEAR_CM", 0), 9u);
    c.shadows = (std::min)(EnvNumber(L"GRID1VR_SHADOWS", 1), 1u);
    c.fpsDisplay = EnvNumber(L"GRID1VR_FPS", 0) != 0;
    c.eyePercent = std::clamp(EnvNumber(L"GRID1VR_EYE_PERCENT", 100), 50u, 150u);
    c.fovPercent = std::clamp(EnvNumber(L"GRID1VR_FOV_PERCENT", 100), 70u, 100u);
    c.fovFullWidth = EnvNumber(L"GRID1VR_FOV_FULL_WIDTH", 0) != 0;
    c.recenterKey = EnvNumber(L"GRID1VR_RECENTER_KEY", VK_DELETE) & 0xFF;
    c.recenterMods = EnvNumber(L"GRID1VR_RECENTER_MODS", 1) & 7;
    c.vrKey = EnvNumber(L"GRID1VR_VR_KEY", VK_F9) & 0xFF;
    c.vrMods = EnvNumber(L"GRID1VR_VR_MODS", 0) & 7;
    c.fpsKey = EnvNumber(L"GRID1VR_FPS_KEY", 'F') & 0xFF;
    c.fpsMods = EnvNumber(L"GRID1VR_FPS_MODS", 1) & 7;
    c.shotKey = EnvNumber(L"GRID1VR_SHOT_KEY", VK_F12) & 0xFF;
    c.shotMods = EnvNumber(L"GRID1VR_SHOT_MODS", 1) & 7;
    c.shotAfter = EnvNumber(L"GRID1VR_SHOT_AFTER", 0);
    // "<device name>|<button 1..32>" settings (the recentre and 3D / flat buttons).
    auto deviceButton = [](const wchar_t* name, wchar_t (&device)[64], unsigned& number) {
        wchar_t button[96]{};
        const DWORD length = GetEnvironmentVariableW(name, button, DWORD(std::size(button)));
        if(length > 0 && length < std::size(button)) {
            if(wchar_t* bar = wcsrchr(button, L'|')) {
                *bar = 0;
                const unsigned n = unsigned(_wtoi(bar + 1));
                if(n >= 1 && n <= 32 && button[0]) {
                    wcsncpy_s(device, button, _TRUNCATE);
                    number = n;
                }
            }
        }
    };
    deviceButton(L"GRID1VR_RECENTER_BUTTON", c.recenterDevice, c.recenterButton);
    deviceButton(L"GRID1VR_VR_BUTTON", c.vrDevice, c.vrButton);
    c.levelHorizon = EnvNumber(L"GRID1VR_LEVEL_HORIZON", 1) != 0;
    c.noPostBlur = EnvNumber(L"GRID1VR_NO_POST_BLUR", 0) != 0;
    c.noBloom = EnvNumber(L"GRID1VR_NO_BLOOM", 0) != 0;
    c.mirror = (std::min)(EnvNumber(L"GRID1VR_MIRROR", 1), 3u);
    c.windowPresent = EnvNumber(L"GRID1VR_WINDOW_PRESENT", 1) != 0;
    c.panelKey = EnvNumber(L"GRID1VR_PANEL_KEY", VK_TAB) & 0xFF;
    c.panelPad = EnvNumber(L"GRID1VR_PANEL_PAD", 0x0080) & 0xFFFF & ~0xF00Fu; // not the buttons the panel uses
    float screen[4]{};
    if(EnvFloats(L"GRID1VR_SCREEN_CM", screen, 4) || EnvFloats(L"GRID1VR_SCREEN_CM", screen, 3) || EnvFloats(L"GRID1VR_SCREEN_CM", screen, 2)) {
        c.screenDistance = std::clamp(screen[0], 50.0f, 1000.0f) / 100;
        c.screenWidth = std::clamp(screen[1], 50.0f, 1000.0f) / 100;
        c.screenHeight = std::clamp(screen[2], -200.0f, 200.0f) / 100;
        c.screenCurve = std::clamp(screen[3], 0.0f, 100.0f) / 100;
    }
    c.screenFollow = EnvNumber(L"GRID1VR_SCREEN_FOLLOW", 0) != 0;
    float hud[4]{};
    if(EnvFloats(L"GRID1VR_HUD_CM", hud, 4) || EnvFloats(L"GRID1VR_HUD_CM", hud, 3)) {
        c.hudDistance = std::clamp(hud[0], 30.0f, 1000.0f) / 100;
        c.hudWidth = std::clamp(hud[1], 10.0f, 1000.0f) / 100;
        c.hudDrop = -std::clamp(hud[2], -100.0f, 100.0f) / 100;
        c.hudSide = std::clamp(hud[3], -100.0f, 100.0f) / 100;
    }
    c.hudFollow = EnvNumber(L"GRID1VR_HUD_FOLLOW", 0) != 0;
    c.fpsFixed = EnvNumber(L"GRID1VR_FPS_FIXED", 1) != 0;
    if(const DWORD n = GetEnvironmentVariableA("GRID1VR_HUD_HIDE", c.hudHide, DWORD(sizeof c.hudHide)); n >= sizeof c.hudHide) c.hudHide[0] = 0;
    c.ffbWeight = (std::min)(EnvNumber(L"GRID1VR_FFB_WEIGHT", 100), 200u);
    c.ffbEffects = (std::min)(EnvNumber(L"GRID1VR_FFB_EFFECTS", 100), 200u);
    c.rumble = (std::min)(EnvNumber(L"GRID1VR_RUMBLE", 100), 400u);
    c.rumbleEngine = (std::min)(EnvNumber(L"GRID1VR_RUMBLE_ENGINE", 0), 100u);
    c.rumbleBraking = (std::min)(EnvNumber(L"GRID1VR_RUMBLE_BRAKING", 0), 100u);
    c.diagnostics = EnvNumber(L"GRID1VR_DIAGNOSTICS", 0) != 0;
    if(GetEnvironmentVariableW(L"GRID1VR_FILES", c.files, MAX_PATH) >= MAX_PATH) c.files[0] = 0;
    const DWORD dirLength = GetEnvironmentVariableW(L"GRID1VR_LOG_DIR", c.logDir, MAX_PATH);
    if(!dirLength || dirLength >= MAX_PATH) {
        c.logDir[0] = 0;
        PWSTR local{};
        if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
            SYSTEMTIME t{}; GetLocalTime(&t);
            swprintf_s(c.logDir, L"%s\\GRID1VR\\logs\\proxy-%04u%02u%02u-%02u%02u%02u", local,
                       t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            CoTaskMemFree(local);
        }
    }
    if(c.logDir[0]) SHCreateDirectoryExW(nullptr, c.logDir, nullptr);
    return c;
}

std::mutex logLock;
HANDLE logFile = INVALID_HANDLE_VALUE;
LARGE_INTEGER logStart{}, logFrequency{};

bool Sha256File(const wchar_t* path, char (&hex)[65]) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if(file == INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    bool ok = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
              BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    static unsigned char buffer[1 << 16];
    DWORD read = 0;
    while(ok && ReadFile(file, buffer, sizeof buffer, &read, nullptr) && read)
        ok = BCryptHashData(hash, buffer, read, 0) >= 0;
    unsigned char digest[32]{};
    ok = ok && BCryptFinishHash(hash, digest, 32, 0) >= 0;
    if(hash) BCryptDestroyHash(hash);
    if(algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    CloseHandle(file);
    if(!ok) return false;
    for(int i = 0; i < 32; ++i) sprintf_s(hex + i * 2, 3, "%02x", digest[i]);
    return true;
}

Host LoadHost() {
    Host h{};
    GetModuleFileNameW(nullptr, h.path, MAX_PATH);
    const wchar_t* name = wcsrchr(h.path, L'\\');
    name = name ? name + 1 : h.path;
    h.isGame = _wcsicmp(name, L"grid.exe") == 0;
    if(Sha256File(h.path, h.sha256)) {
        for(int i = 0; i < build::Count; ++i)
            if(strcmp(build::kKnownBuilds[i].sha256, h.sha256) == 0 && h.isGame) {
                h.supported = true;
                h.build = i;
            }
    }
    const auto base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    h.imageBase = reinterpret_cast<uintptr_t>(base);
    h.imageEnd = h.imageBase + nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for(unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if(memcmp(section->Name, ".text", 6) == 0) {
            h.textBegin = h.imageBase + section->VirtualAddress;
            h.textEnd = h.textBegin + section->Misc.VirtualSize;
        }
    }
    return h;
}

} // namespace

#ifdef GRID1VR_TEST_HOOKS
Config& TestConfig() noexcept { // a test changes some of it while GRID runs (test_pad.cpp)
    static Config config = LoadConfig();
    return config;
}
const Config& GetConfig() noexcept { return TestConfig(); }
#else
const Config& GetConfig() noexcept {
    static const Config config = LoadConfig();
    return config;
}
#endif

const Host& GetHost() noexcept {
    static const Host host = LoadHost();
    return host;
}

bool DataFile(const wchar_t* name, wchar_t (&path)[MAX_PATH]) noexcept {
    wchar_t folder[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"GRID1VR_DATA_DIR", folder, MAX_PATH);
    if(!length || length >= MAX_PATH) {
        PWSTR local{};
        if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return false;
        const bool ok = _snwprintf_s(folder, _TRUNCATE, L"%s\\GRID1VR", local) > 0;
        CoTaskMemFree(local);
        if(!ok) return false;
    }
    SHCreateDirectoryExW(nullptr, folder, nullptr);
    return _snwprintf_s(path, _TRUNCATE, L"%s\\%s", folder, name) > 0;
}

Counters& GetCounters() noexcept {
    static Counters counters{};
    return counters;
}

void Log(const char* format, ...) noexcept {
    const Config& config = GetConfig();
    if(!config.active || !config.logDir[0]) return;
    std::lock_guard lock(logLock);
    if(logFile == INVALID_HANDLE_VALUE) {
        wchar_t path[MAX_PATH]{};
        swprintf_s(path, L"%s\\proxy.log", config.logDir);
        // GRID ends and starts itself again after some changes to its graphics options. Each copy has a
        // log of its own: the newest is proxy.log, the ones before it proxy-1.log, proxy-2.log...
        for(int n = 1; n < 100 && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; ++n) {
            wchar_t earlier[MAX_PATH]{};
            swprintf_s(earlier, L"%s\\proxy-%d.log", config.logDir, n);
            if(MoveFileExW(path, earlier, 0) || (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS)) break;
        }
        logFile = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
        QueryPerformanceFrequency(&logFrequency);
        QueryPerformanceCounter(&logStart);
        if(logFile == INVALID_HANDLE_VALUE) return;
    }
    char line[4400];
    LARGE_INTEGER now{}; QueryPerformanceCounter(&now);
    const double seconds = double(now.QuadPart - logStart.QuadPart) / double(logFrequency.QuadPart);
    int length = sprintf_s(line, "%9.3f [%5lu] ", seconds, GetCurrentThreadId());
    // A folder's name can have any letters: they are written as UTF-8, which the launcher reads the log as.
    static const _locale_t utf8 = _create_locale(LC_CTYPE, ".UTF-8");
    char* const text = line + length;
    const size_t room = sizeof line - length - 2;
    va_list args;
    va_start(args, format);
    _vsnprintf_s_l(text, room, _TRUNCATE, format, utf8, args); // a line that is too long is cut
    va_end(args);
    if(!*text) strncpy_s(text, room, format, _TRUNCATE); // a letter that cannot be written
    length += int(strlen(text));
    line[length++] = '\r';
    line[length++] = '\n';
    DWORD written = 0;
    WriteFile(logFile, line, length, &written, nullptr);
}

void LogFlush() noexcept {
    std::lock_guard lock(logLock);
    if(logFile != INVALID_HANDLE_VALUE) FlushFileBuffers(logFile);
}

namespace {
int HexDigit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
} // namespace

bool build::Matches(const Site& site) noexcept {
    const Host& h = GetHost();
    if(!site.at || !site.bytes || site.at < h.imageBase || site.at >= h.imageEnd) return false;
    auto p = reinterpret_cast<const BYTE*>(site.at);
    for(const char* c = site.bytes; *c;) {
        if(*c == ' ') { ++c; continue; }
        if(reinterpret_cast<uintptr_t>(p) >= h.imageEnd) return false;
        if(c[0] == '?' && c[1] == '?') { ++p; c += 2; continue; }
        const int high = HexDigit(c[0]), low = high < 0 ? -1 : HexDigit(c[1]);
        if(low < 0 || *p++ != BYTE(high << 4 | low)) return false;
        c += 2;
    }
    return true;
}

bool build::MatchesAll(const char* what, const Site* sites, unsigned count) noexcept {
    for(unsigned i = 0; i < count; ++i)
        if(!Matches(sites[i])) {
            if(sites[i].at) Log("%s: the game's code at %08x is not as expected", what, unsigned(sites[i].at));
            else Log("%s: not known for %s", what, GetHost().supported ? kKnownBuilds[GetHost().build].name : "this build");
            return false;
        }
    return true;
}

} // namespace grid1vr
