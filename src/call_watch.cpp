#include "call_watch.h"
#include "game_probe.h"
#include <MinHook.h>
#include <cstdio>
#include <mutex>

namespace grid1vr::call_watch {
namespace {

constexpr unsigned kMost = 512, kArguments = 8;
struct Caller { uintptr_t from; DWORD thread; unsigned count; };
struct Watched {
    uintptr_t at{};
    char name[72]{};
    unsigned arguments = 2;
    unsigned hits = 0, noted = 0, trace = 0;
    Caller callers[16]{};
    uintptr_t objects[8]{};          // the first different values of ecx
    uint32_t first[kArguments]{}, last[kArguments]{};
};
Watched watched[kMost];
void* originals[kMost]{};
unsigned watchedCount = 0, frames = 0, reports = 0;
std::mutex lock;
BYTE* stubs{};

// What the stub left on the stack: the registers (pushfd, pushad), its index, then the call's own.
struct Frame { uint32_t flags, edi, esi, ebp, esp, ebx, edx, ecx, eax, index, from, arguments[kArguments]; };

uintptr_t Peek(uintptr_t at) {
    __try {
        return at >= 0x10000 && !(at & 3) ? *reinterpret_cast<const uintptr_t*>(at) : 0;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void __cdecl OnCall(const Frame* frame) {
    std::lock_guard guard(lock);
    Watched& w = watched[frame->index];
    const DWORD thread = GetCurrentThreadId();
    for(Caller& c : w.callers) {
        if(c.count && (c.from != frame->from || c.thread != thread)) continue;
        c.from = frame->from;
        c.thread = thread;
        ++c.count;
        break;
    }
    for(uintptr_t& object : w.objects) {
        if(object == frame->ecx) break;
        if(object) continue;
        object = frame->ecx;
        break;
    }
    if(!w.hits++) memcpy(w.first, frame->arguments, sizeof w.first);
    memcpy(w.last, frame->arguments, sizeof w.last);
    if(!probe::Tracing()) {
        w.noted = 0;
        return;
    }
    if(++w.noted > 60) return;
    char text[256];
    int length = sprintf_s(text, "CALL %s (%08x) from %08x, ecx %08x [%08x], edx %08x, eax %08x, esi %08x, edi %08x:", w.name, unsigned(w.at), frame->from, frame->ecx,
                           unsigned(Peek(frame->ecx)), frame->edx, frame->eax, frame->esi, frame->edi);
    for(unsigned i = 0; i < w.arguments && length < 230; ++i) length += sprintf_s(text + length, sizeof text - length, " %08x", frame->arguments[i]);
    probe::Note("%s", text);
}

__declspec(naked) void Common() {
    __asm {
        pushad
        pushfd
        cld
        mov ebp, esp
        sub esp, 528
        and esp, -16
        fxsave [esp]
        push ebp
        call OnCall
        add esp, 4
        fxrstor [esp]
        mov esp, ebp
        popfd
        popad
        push eax
        mov eax, [esp + 4]
        mov eax, [originals + eax * 4]
        mov [esp + 4], eax
        pop eax
        ret
    }
}

void Add(uintptr_t at, const char* name, unsigned arguments) {
    const Host& host = GetHost();
    if(watchedCount == kMost || at < host.textBegin || at >= host.textEnd) {
        Log("call watch: %08x %s is not in the game's code", unsigned(at), name);
        return;
    }
    for(unsigned i = 0; i < watchedCount; ++i)
        if(watched[i].at == at) return;
    if(!stubs) stubs = static_cast<BYTE*>(VirtualAlloc(nullptr, kMost * 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if(!stubs) return;
    const unsigned index = watchedCount;
    BYTE* stub = stubs + index * 16;
    stub[0] = 0x68; // push index
    memcpy(stub + 1, &index, 4);
    stub[5] = 0xE9; // jmp Common
    const auto relative = int32_t(reinterpret_cast<uintptr_t>(&Common) - reinterpret_cast<uintptr_t>(stub + 10));
    memcpy(stub + 6, &relative, 4);
    Watched& w = watched[index];
    w = {};
    w.at = at;
    strncpy_s(w.name, name, _TRUNCATE);
    w.arguments = arguments < kArguments ? arguments : kArguments;
    MH_STATUS status = MH_CreateHook(reinterpret_cast<void*>(at), stub, &originals[index]);
    if(status != MH_OK) {
        Log("call watch: %08x %s: %s", unsigned(at), name, MH_StatusToString(status));
        return;
    }
    ++watchedCount;
    status = MH_EnableHook(reinterpret_cast<void*>(at));
    if(status != MH_OK) Log("call watch: %08x %s: %s", unsigned(at), name, MH_StatusToString(status));
}

void TakeList() {
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\watch.txt", GetConfig().logDir);
    FILE* file = _wfopen(path, L"rb");
    if(!file) return;
    char line[200];
    const unsigned before = watchedCount;
    while(fgets(line, sizeof line, file)) {
        unsigned at = 0, arguments = 2;
        char name[72]{};
        if(sscanf_s(line, "%x %71s %u", &at, name, unsigned(sizeof name), &arguments) >= 2) Add(at, name, arguments);
    }
    fclose(file);
    DeleteFileW(path);
    Log("call watch: %u functions added, %u watched", watchedCount - before, watchedCount);
}

void Report() {
    wchar_t path[MAX_PATH], temporary[MAX_PATH];
    swprintf_s(path, L"%s\\watch-%u.txt", GetConfig().logDir, ++reports);
    swprintf_s(temporary, L"%s.tmp", path);
    FILE* file = _wfopen(temporary, L"wb");
    if(!file) return;
    std::lock_guard guard(lock);
    fprintf(file, "%u frames; the render thread is %lu\n", frames, GetCurrentThreadId());
    for(unsigned i = 0; i < watchedCount; ++i) {
        Watched& w = watched[i];
        fprintf(file, "%08x %s: %u calls (%.2f a frame)\n", unsigned(w.at), w.name, w.hits, frames ? double(w.hits) / frames : 0.0);
        for(const Caller& c : w.callers)
            if(c.count) fprintf(file, "    from %08x on %lu%s: %u\n", unsigned(c.from), c.thread, c.thread == GetCurrentThreadId() ? " (render)" : "", c.count);
        if(w.hits) {
            fprintf(file, "    ecx:");
            for(uintptr_t object : w.objects)
                if(object) fprintf(file, " %08x[%08x]", unsigned(object), unsigned(Peek(object)));
            fprintf(file, "\n    first:");
            for(unsigned k = 0; k < w.arguments; ++k) fprintf(file, " %08x", w.first[k]);
            fprintf(file, "   last:");
            for(unsigned k = 0; k < w.arguments; ++k) fprintf(file, " %08x", w.last[k]);
            fprintf(file, "\n");
        }
        w.hits = 0;
        memset(w.callers, 0, sizeof w.callers);
        memset(w.objects, 0, sizeof w.objects);
    }
    frames = 0;
    fclose(file);
    MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING);
}

} // namespace

void OnPresent() noexcept {
    if(!GetConfig().probe) return;
    ++frames;
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if(now < next) return;
    next = now + 200;
    TakeList();
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\watch.request", GetConfig().logDir);
    if(DeleteFileW(path)) Report();
}

} // namespace grid1vr::call_watch
