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
Served served[8];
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

using CreateWFn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateAFn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
CreateWFn realCreateW{};
CreateAFn realCreateA{};

HANDLE WINAPI HookCreateW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD flags, HANDLE like) {
    if(!(access & GENERIC_WRITE))
        if(const wchar_t* copy = CopyFor(name)) name = copy;
    return realCreateW(name, access, share, security, disposition, flags, like);
}

HANDLE WINAPI HookCreateA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD flags, HANDLE like) {
    if(name && !(access & GENERIC_WRITE)) {
        wchar_t wide[MAX_PATH]{};
        MultiByteToWideChar(CP_ACP, 0, name, -1, wide, MAX_PATH - 1);
        if(const wchar_t* copy = CopyFor(wide)) return realCreateW(copy, access, share, security, disposition, flags, like);
    }
    return realCreateA(name, access, share, security, disposition, flags, like);
}

bool Hooked() {
    static const bool ok = [] {
        const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        void* w = reinterpret_cast<void*>(GetProcAddress(kernel, "CreateFileW"));
        void* a = reinterpret_cast<void*>(GetProcAddress(kernel, "CreateFileA"));
        MH_STATUS status = MH_CreateHook(w, reinterpret_cast<void*>(&HookCreateW), reinterpret_cast<void**>(&realCreateW));
        if(status == MH_OK) status = MH_CreateHook(a, reinterpret_cast<void*>(&HookCreateA), reinterpret_cast<void**>(&realCreateA));
        if(status == MH_OK) status = MH_EnableHook(w);
        if(status == MH_OK) status = MH_EnableHook(a);
        if(status != MH_OK) Log("game files: CreateFile could not be hooked: %s", MH_StatusToString(status));
        return status == MH_OK;
    }();
    return ok;
}

} // namespace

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

} // namespace grid1vr::game_files
