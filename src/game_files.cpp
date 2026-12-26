#include "game_files.h"
#include "common.h"
#include <MinHook.h>
#include <cstdio>
#include <iterator>

namespace grid1vr::game_files {
namespace {

struct Served {
    std::wstring name; // under the game folder
    std::wstring copy;
    volatile LONG opened;
};
Served served[32];
volatile LONG servedCount = 0; // entries below it do not change any more

bool EndsWith(const wchar_t* path, const std::wstring& tail) {
    const size_t n = wcslen(path), t = tail.size();
    if(n < t) return false;
    for(size_t i = 0; i < t; ++i) {
        const wchar_t c = path[n - t + i];
        if(towlower(c == L'/' ? L'\\' : c) != towlower(tail[i])) return false;
    }
    return n == t || path[n - t - 1] == L'\\' || path[n - t - 1] == L'/';
}

// The copy to open for this path; null: the file itself.
const wchar_t* CopyFor(const wchar_t* path) {
    for(LONG i = 0; path && i < servedCount; ++i) {
        if(!EndsWith(path, served[i].name)) continue;
        if(!InterlockedExchange(&served[i].opened, 1)) Log("game files: GRID reads %ls from the changed copy", served[i].name.c_str());
        return served[i].copy.c_str();
    }
    return nullptr;
}

#ifdef GRID1VR_TEST_HOOKS
// Each file once for each thing done to it: seconds since the DLL was loaded, "asks", "lists", "reads"
// or "writes", whether it worked, and the path.
HANDLE trace = INVALID_HANDLE_VALUE;
SRWLOCK traceLock = SRWLOCK_INIT;
uint64_t traced[16384];
size_t tracedCount = 0;
LARGE_INTEGER traceStart{}, traceFrequency{};

void Traced(const char* what, const char* path, bool worked) {
    if(trace == INVALID_HANDLE_VALUE || !path) return;
    const DWORD error = GetLastError();
    uint64_t hash = 14695981039346656037ull ^ uint64_t(what[0]) ^ (worked ? 256 : 0);
    for(const char* c = path; *c; ++c) hash = (hash ^ uint8_t(tolower(uint8_t(*c)))) * 1099511628211ull;
    AcquireSRWLockExclusive(&traceLock);
    bool known = tracedCount == std::size(traced);
    for(size_t i = 0; i < tracedCount && !known; ++i) known = traced[i] == hash;
    if(!known) {
        traced[tracedCount++] = hash;
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        char line[MAX_PATH + 64];
        const int length = _snprintf_s(line, _TRUNCATE, "%9.3f [%5lu] %-6s %s %s\r\n", double(now.QuadPart - traceStart.QuadPart) / double(traceFrequency.QuadPart),
                                       GetCurrentThreadId(), what, worked ? "ok     " : "missing", path);
        DWORD written = 0;
        if(length > 0) WriteFile(trace, line, DWORD(length), &written, nullptr);
    }
    ReleaseSRWLockExclusive(&traceLock);
    SetLastError(error);
}

#else
void Traced(const char*, const char*, bool) {}
#endif

struct {
    std::wstring name;
    void (*opened)(const wchar_t* path);
} watched;
volatile LONG watches = 0; // that does not change any more

void Opened(const wchar_t* path) {
    if(!EndsWith(path, watched.name)) return;
    const DWORD error = GetLastError();
    wchar_t full[MAX_PATH]{}; // GRID may have it from its own folder on
    if(const DWORD length = GetFullPathNameW(path, MAX_PATH, full, nullptr); length && length < MAX_PATH) watched.opened(full);
    SetLastError(error);
}

using CreateWFn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateAFn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
CreateWFn realCreateW{};
CreateAFn realCreateA{};

HANDLE WINAPI HookCreateW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD flags, HANDLE like) {
    if(!(access & GENERIC_WRITE))
        if(const wchar_t* copy = CopyFor(name)) name = copy;
    const HANDLE file = realCreateW(name, access, share, security, disposition, flags, like);
    if(watches && name && file != INVALID_HANDLE_VALUE && !(access & GENERIC_WRITE)) Opened(name);
#ifdef GRID1VR_TEST_HOOKS
    if(name && trace != INVALID_HANDLE_VALUE) {
        char narrow[MAX_PATH]{};
        WideCharToMultiByte(CP_ACP, 0, name, -1, narrow, MAX_PATH - 1, nullptr, nullptr);
        Traced(access & GENERIC_WRITE ? "writes" : "reads", narrow, file != INVALID_HANDLE_VALUE);
    }
#endif
    return file;
}

const wchar_t* CopyFor(const char* path) {
    if(!path || !servedCount) return nullptr;
    wchar_t wide[MAX_PATH]{};
    MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH - 1);
    return CopyFor(wide);
}

HANDLE WINAPI HookCreateA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD flags, HANDLE like) {
    if(const wchar_t* copy = access & GENERIC_WRITE ? nullptr : CopyFor(name)) return realCreateW(copy, access, share, security, disposition, flags, like);
    const HANDLE file = realCreateA(name, access, share, security, disposition, flags, like);
    if(watches && name && file != INVALID_HANDLE_VALUE && !(access & GENERIC_WRITE)) {
        wchar_t wide[MAX_PATH]{};
        MultiByteToWideChar(CP_ACP, 0, name, -1, wide, MAX_PATH - 1);
        Opened(wide);
    }
    Traced(access & GENERIC_WRITE ? "writes" : "reads", name, file != INVALID_HANDLE_VALUE);
    return file;
}

// Before it opens a file GRID asks whether it is there and how long it is.
using AttributesFn = DWORD(WINAPI*)(LPCSTR);
using AttributesExFn = BOOL(WINAPI*)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
using FindFn = HANDLE(WINAPI*)(LPCSTR, LPWIN32_FIND_DATAA);
AttributesFn realAttributes{};
AttributesExFn realAttributesEx{};
FindFn realFind{};

DWORD WINAPI HookAttributes(LPCSTR name) {
    const wchar_t* copy = CopyFor(name);
    const DWORD result = copy ? GetFileAttributesW(copy) : realAttributes(name);
    Traced("asks", name, result != INVALID_FILE_ATTRIBUTES);
    return result;
}

BOOL WINAPI HookAttributesEx(LPCSTR name, GET_FILEEX_INFO_LEVELS level, LPVOID out) {
    const wchar_t* copy = CopyFor(name);
    const BOOL ok = copy ? GetFileAttributesExW(copy, level, out) : realAttributesEx(name, level, out);
    Traced("asks", name, ok != FALSE);
    return ok;
}

HANDLE WINAPI HookFind(LPCSTR name, LPWIN32_FIND_DATAA out) {
    HANDLE found;
    if(const wchar_t* copy = out ? CopyFor(name) : nullptr) {
        WIN32_FIND_DATAW data{};
        found = FindFirstFileW(copy, &data);
        *out = {data.dwFileAttributes, data.ftCreationTime, data.ftLastAccessTime, data.ftLastWriteTime, data.nFileSizeHigh, data.nFileSizeLow};
        const char* leaf = name + strlen(name);
        while(leaf > name && leaf[-1] != '\\' && leaf[-1] != '/') --leaf;
        strncpy_s(out->cFileName, leaf, _TRUNCATE); // under its own name
    } else found = realFind(name, out);
    Traced("lists", name, found != INVALID_HANDLE_VALUE);
    return found;
}

bool Hooked() {
    static const bool ok = [] {
        const struct { const char* name; void* detour; void** real; } hooks[] = {
            {"CreateFileW", reinterpret_cast<void*>(&HookCreateW), reinterpret_cast<void**>(&realCreateW)},
            {"CreateFileA", reinterpret_cast<void*>(&HookCreateA), reinterpret_cast<void**>(&realCreateA)},
            {"GetFileAttributesA", reinterpret_cast<void*>(&HookAttributes), reinterpret_cast<void**>(&realAttributes)},
            {"GetFileAttributesExA", reinterpret_cast<void*>(&HookAttributesEx), reinterpret_cast<void**>(&realAttributesEx)},
            {"FindFirstFileA", reinterpret_cast<void*>(&HookFind), reinterpret_cast<void**>(&realFind)},
        };
        for(const auto& hook : hooks) {
            void* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), hook.name));
            MH_STATUS status = MH_CreateHook(target, hook.detour, hook.real);
            if(status == MH_OK) status = MH_EnableHook(target);
            if(status == MH_OK) continue;
            Log("game files: %s could not be hooked: %s", hook.name, MH_StatusToString(status));
            return false;
        }
        return true;
    }();
    return ok;
}

} // namespace

#ifdef GRID1VR_TEST_HOOKS
void Trace() noexcept {
    wchar_t path[MAX_PATH]{}, on[4]{};
    if(!GetEnvironmentVariableW(L"GRID1VR_FILE_TRACE", on, 4) || on[0] != L'1' || !GetEnvironmentVariableW(L"GRID1VR_LOG_DIR", path, MAX_PATH - 16)) return;
    wcscat_s(path, L"\\files.txt");
    QueryPerformanceFrequency(&traceFrequency);
    QueryPerformanceCounter(&traceStart);
    const HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if(file != INVALID_HANDLE_VALUE && Hooked()) trace = file;
}
#endif

bool Fit(std::string& text, size_t size) noexcept {
    if(text.size() == size) return true;
    const size_t open = text.find("<!--");
    const size_t close = open == std::string::npos ? open : text.find("-->", open + 4);
    if(close == std::string::npos) return false;
    const size_t inside = close - open - 4, others = text.size() - inside;
    if(others > size) return false;
    text.replace(open + 4, inside, size - others, ' ');
    return true;
}

std::wstring Changed(const wchar_t* name, bool (*change)(std::string& text)) noexcept {
    std::wstring path = GetHost().path;
    path = path.substr(0, path.find_last_of(L"\\/") + 1) + name;
    FILE* f = _wfopen(path.c_str(), L"rb");
    if(!f) {
        Log("game files: %ls cannot be read", path.c_str());
        return {};
    }
    std::string text;
    char buffer[16384];
    for(size_t n; (n = fread(buffer, 1, sizeof buffer, f)) > 0;) text.append(buffer, n);
    fclose(f);
    const size_t size = text.size();
    if(!change(text)) return {};
    if(!Fit(text, size)) {
        Log("game files: the changed %ls does not fit the size of GRID's (%zu, %zu)", name, text.size(), size);
        return {};
    }
    const wchar_t* leaf = wcsrchr(name, L'\\');
    const std::wstring copy = std::wstring(GetConfig().logDir) + L"\\changed-" + (leaf ? leaf + 1 : name);
    f = _wfopen(copy.c_str(), L"wb");
    const bool written = f && fwrite(text.data(), 1, size, f) == size;
    if(f) fclose(f);
    if(!written) Log("game files: %ls cannot be written", copy.c_str());
    return written ? copy : std::wstring();
}

bool Serve(const wchar_t* name, const std::wstring& copy) noexcept {
    if(copy.empty() || servedCount == LONG(std::size(served)) || !Hooked()) return false;
    served[servedCount].name = name;
    served[servedCount].copy = copy;
    InterlockedIncrement(&servedCount);
    return true;
}

void Watch(const wchar_t* name, void (*opened)(const wchar_t* path)) noexcept {
    if(watches || !Hooked()) return;
    watched.name = name;
    watched.opened = opened;
    InterlockedExchange(&watches, 1);
}

static void ServeBelow(const std::wstring& root, const std::wstring& below) {
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileW((root + below + L"*").c_str(), &found);
    if(search == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = below + found.cFileName;
        if(found.cFileName[0] == L'.') continue;
        if(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ServeBelow(root, name + L"\\");
        else if(!Serve(name.c_str(), root + name)) Log("game files: %ls is left out", name.c_str());
    } while(FindNextFileW(search, &found));
    FindClose(search);
}

void ServeFolder(const wchar_t* folder) noexcept {
    if(!folder[0]) return;
    ServeBelow(std::wstring(folder) + L"\\", L"");
    Log("game files: %ld from %ls", servedCount, folder);
}

} // namespace grid1vr::game_files
