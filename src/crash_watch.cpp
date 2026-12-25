#include "common.h"
#include "memory_watch.h"
#include <MinHook.h>
#include <dbghelp.h>
#include <atomic>
#include <cstdio>
#include <cwchar>

// When GRID crashes (an exception nothing handled: the top-level exception filter), the session's
// log folder gets the crash in proxy.log (code, faulting module and offset, the registers, grid.exe
// return addresses on the stack) and a minidump, GRID-<pid>.dmp: the threads' stacks, the game's
// data and ours, some 4 MB (GRID1VR_FULL_DUMP=1: all memory, for the hardest cases). The
// launcher tells the player where it is. Our filter stays first: SetUnhandledExceptionFilter calls
// the game makes later (its CRT) are kept and called after ours, so Windows Error Reporting still
// runs as before.
namespace grid1vr::crash_watch {
namespace {

LPTOP_LEVEL_EXCEPTION_FILTER chained{};
using SetFilterFn = LPTOP_LEVEL_EXCEPTION_FILTER(WINAPI*)(LPTOP_LEVEL_EXCEPTION_FILTER);
SetFilterFn realSetFilter{};
using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
MiniDumpWriteDumpFn writeDump{};
volatile LONG crashHandled = 0;
HANDLE crashDone{};
bool fullDump = false;

struct CrashWork {
    EXCEPTION_POINTERS* info;
    DWORD thread;
};

void Where(const void* address, char (&out)[MAX_PATH + 16]) {
    HMODULE module{};
    char name[MAX_PATH]{};
    if(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCSTR>(address), &module) &&
       GetModuleFileNameA(module, name, MAX_PATH)) {
        const char* leaf = strrchr(name, '\\');
        sprintf_s(out, "%s+%x", leaf ? leaf + 1 : name, unsigned(uintptr_t(address) - uintptr_t(module)));
    } else {
        strcpy_s(out, "no module");
    }
}

// How far the list of the memory left out has got.
struct LeftOut {
    bool game = false;
    const BYTE* next = nullptr;
};

// What goes into a small dump. Data only of GRID and of this renderer: the graphics driver's alone is 15 MB.
// And not the code around where each thread stands and where it crashed, as Windows has it: GRID's is encrypted
// on disk, and does not belong into a file that players pass on. Nor does code that belongs to no file, such as
// what Steam's wrapper around GRID puts into memory.
BOOL CALLBACK Choose(void* parameter, PMINIDUMP_CALLBACK_INPUT input, PMINIDUMP_CALLBACK_OUTPUT output) {
    if(!input || !output) return FALSE;
    switch(input->CallbackType) {
    case ModuleCallback: {
        HMODULE own{};
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&Choose), &own);
        const auto base = uintptr_t(input->Module.BaseOfImage);
        if(base != uintptr_t(GetModuleHandleW(nullptr)) && base != uintptr_t(own)) output->ModuleWriteFlags &= ~ULONG(ModuleWriteDataSeg);
        return TRUE;
    }
    case ThreadCallback:
    case ThreadExCallback:
        output->ThreadWriteFlags &= ~ULONG(ThreadWriteInstructionWindow);
        return TRUE;
    case RemoveMemoryCallback: { // asked until there is no more to leave out
        LeftOut& leftOut = *static_cast<LeftOut*>(parameter);
        const Host& host = GetHost();
        if(!leftOut.game && host.textEnd > host.textBegin) {
            leftOut.game = true;
            output->MemoryBase = host.textBegin;
            output->MemorySize = ULONG(host.textEnd - host.textBegin);
            return TRUE;
        }
        constexpr DWORD kCode = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        for(MEMORY_BASIC_INFORMATION m; VirtualQuery(leftOut.next, &m, sizeof m);) {
            const auto begin = static_cast<const BYTE*>(m.BaseAddress);
            if(uintptr_t(begin) + m.RegionSize <= uintptr_t(leftOut.next)) break; // the end of the address space
            leftOut.next = begin + m.RegionSize;
            if(m.State != MEM_COMMIT || m.Type == MEM_IMAGE || !(m.Protect & kCode)) continue;
            output->MemoryBase = uintptr_t(begin);
            output->MemorySize = ULONG(m.RegionSize);
            return TRUE;
        }
        return FALSE;
    }
    case IncludeModuleCallback:
    case IncludeThreadCallback:
        return TRUE;
    default:
        return FALSE;
    }
}

void WriteDump(const CrashWork& work) {
    const Config& config = GetConfig();
    if(!writeDump || !config.logDir[0]) {
        Log("crash dump: not written (%s)", writeDump ? "no log folder" : "dbghelp.dll unavailable");
        return;
    }
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\GRID-%lu.dmp", config.logDir, GetCurrentProcessId());
    LogFlush();
    const HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if(file == INVALID_HANDLE_VALUE) {
        Log("crash dump: could not create %ls: error %lu", path, GetLastError());
        return;
    }
    MINIDUMP_EXCEPTION_INFORMATION exception{work.thread, work.info, FALSE};
    const auto type = static_cast<MINIDUMP_TYPE>(
        (fullDump ? MiniDumpWithFullMemory | MiniDumpWithFullMemoryInfo | MiniDumpWithHandleData
                  : MiniDumpWithDataSegs | MiniDumpWithIndirectlyReferencedMemory) |
        MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
    const ULONGLONG started = GetTickCount64();
    LeftOut leftOut;
    MINIDUMP_CALLBACK_INFORMATION choose{&Choose, &leftOut};
    const BOOL ok = writeDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, &exception, nullptr, fullDump ? nullptr : &choose);
    const DWORD error = ok ? 0 : GetLastError();
    LARGE_INTEGER size{};
    GetFileSizeEx(file, &size);
    CloseHandle(file);
    if(ok)
        Log("crash dump: %ls (%s, %.1f MB, %.1f s)", path, fullDump ? "all memory" : "stacks and game data", double(size.QuadPart) / 1048576.0,
            double(GetTickCount64() - started) / 1000.0);
    else {
        Log("crash dump: MiniDumpWriteDump failed: error %08lx", error);
        DeleteFileW(path);
    }
}

// On its own thread: the crashing thread may have no stack left (stack overflow).
DWORD WINAPI CrashThread(void* parameter) {
    const CrashWork& work = *static_cast<const CrashWork*>(parameter);
    const EXCEPTION_RECORD& record = *work.info->ExceptionRecord;
    const CONTEXT& c = *work.info->ContextRecord;
    char where[MAX_PATH + 16];
    Where(record.ExceptionAddress, where);
    Log("CRASH: unhandled exception %08lx at %p (%s) on thread %lu", record.ExceptionCode, record.ExceptionAddress, where, work.thread);
    if(record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2)
        Log("  %s address %08x", record.ExceptionInformation[0] == 1 ? "writing" : record.ExceptionInformation[0] == 8 ? "executing" : "reading",
            unsigned(record.ExceptionInformation[1]));
    Log("  eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx esp %08lx", c.Eax, c.Ebx, c.Ecx, c.Edx, c.Esi, c.Edi,
        c.Ebp, c.Esp);
    {
        const Host& host = GetHost();
        char text[512]{};
        int used = 0, found = 0;
        __try {
            auto stack = reinterpret_cast<const uintptr_t*>(c.Esp);
            for(int i = 0; i < 2048 && found < 16; ++i)
                if(stack[i] >= host.textBegin && stack[i] < host.textEnd) {
                    used += sprintf_s(text + used, sizeof text - used, " %08x", unsigned(stack[i]));
                    ++found;
                }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
        }
        Log("  grid.exe return addresses on the stack:%s", found ? text : " none");
    }
    memory_watch::Note("as GRID crashed");
    LogFlush();
    WriteDump(work);
    LogFlush();
    return 0;
}

LONG WINAPI OnUnhandled(EXCEPTION_POINTERS* info) {
    if(InterlockedExchange(&crashHandled, 1) == 0) {
        CrashWork work{info, GetCurrentThreadId()};
        if(HANDLE thread = CreateThread(nullptr, 256 * 1024, CrashThread, &work, 0, nullptr)) {
            WaitForSingleObject(thread, 120000);
            CloseHandle(thread);
        }
        if(crashDone) SetEvent(crashDone);
    } else if(crashDone) {
        WaitForSingleObject(crashDone, 120000);
    }
    const LPTOP_LEVEL_EXCEPTION_FILTER next = chained;
    return next ? next(info) : EXCEPTION_CONTINUE_SEARCH;
}

LPTOP_LEVEL_EXCEPTION_FILTER WINAPI HookSetFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter) {
    if(filter == OnUnhandled) return chained;
    return reinterpret_cast<LPTOP_LEVEL_EXCEPTION_FILTER>(
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&chained), reinterpret_cast<void*>(filter)));
}

} // namespace

bool Crashed() noexcept { return crashHandled != 0; }

void Install() noexcept {
    wchar_t value[4]{};
    fullDump = GetEnvironmentVariableW(L"GRID1VR_FULL_DUMP", value, 4) == 1 && value[0] == L'1';
    // Loaded now: loading a DLL inside a crash can deadlock on the loader lock.
    if(HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        writeDump = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    crashDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    void* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "SetUnhandledExceptionFilter"));
    MH_STATUS status = target ? MH_CreateHook(target, reinterpret_cast<void*>(&HookSetFilter), reinterpret_cast<void**>(&realSetFilter))
                              : MH_ERROR_FUNCTION_NOT_FOUND;
    if(status == MH_OK) status = MH_EnableHook(target);
    if(status == MH_OK) {
        const LPTOP_LEVEL_EXCEPTION_FILTER previous = realSetFilter(OnUnhandled);
        if(previous && previous != OnUnhandled)
            InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(&chained), reinterpret_cast<void*>(previous), nullptr);
    } else {
        chained = SetUnhandledExceptionFilter(OnUnhandled);
    }
    Log("crash watch: %s dump into the log folder on a crash (dbghelp %s, filter %s)", fullDump ? "full-memory" : "a small",
        writeDump ? "ok" : "MISSING", status == MH_OK ? "kept first" : MH_StatusToString(status));
}

#ifdef GRID1VR_TEST_HOOKS
// Dev tests only: an access violation on the render thread, to check the crash log, the dump and the
// launcher's message, N presents after the first (GRID1VR_CRASH_TEST=N) or from now on (the test pad's
// 'option crash N'). -N: in GRID's own code, as when GRID itself crashes.
std::atomic<int> crashIn{0};
void TestIn(int presents) noexcept { crashIn = presents; }
__declspec(naked) void __fastcall ReadsFrom(const void*, const void*) { // (the instruction, the address)
    __asm {
        mov eax, edx
        jmp ecx
    }
}
void CrashInGame() {
    constexpr BYTE kRead[] = {0x8B, 0x00}; // mov eax, [eax]
    const Host& host = GetHost();
    for(auto* at = reinterpret_cast<const BYTE*>(host.textBegin); at + 2 < reinterpret_cast<const BYTE*>(host.textEnd); ++at)
        if(!memcmp(at, kRead, sizeof kRead)) {
            Log("crash test: reading from address 0x10 at %p, in the game's own code", at);
            LogFlush();
            ReadsFrom(at, reinterpret_cast<const void*>(uintptr_t(0x10)));
        }
}
void TestTick() noexcept {
    static bool read = false;
    if(!read) {
        read = true;
        wchar_t value[12]{};
        if(GetEnvironmentVariableW(L"GRID1VR_CRASH_TEST", value, 12)) crashIn = _wtoi(value);
    }
    if(!crashIn) return;
    if(crashIn < 0) {
        if(!++crashIn) CrashInGame();
        return;
    }
    if(--crashIn) return;
    Log("crash test: writing to address 0x10 now");
    LogFlush();
    *reinterpret_cast<volatile int*>(uintptr_t(0x10)) = 1;
}
#endif

} // namespace grid1vr::crash_watch
