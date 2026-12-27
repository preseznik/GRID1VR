#include "game_files.h"
#include "table_hook.h"
#include <MinHook.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>
#include <intrin.h>

// GRID reserves 815 MB of its 2 GB of address space when it starts and shares them out to its memory
// pools, each with the most it may ever use (system\*MemoryMap.xml). A pool takes real memory only as
// it fills, but the addresses are gone for everything else, and in VR a race then has no room to load.
// So in VR the pools that stay far below their share get a smaller one, and GRID reserves that much
// less. The sizes below leave each pool well above the most it was seen to use, over eight races on
// GRID's largest tracks and with its largest fields, and in a race of each kind as a session's first (a
// demolition derby takes the most of the default pools). A full pool ends GRID, so the ones that fill with
// its graphics quality (ground cover, trees, what is visible and drawn, animations) keep their size.
//
// Some pools are divided by the size of what is asked for (small, medium, large). When one of these parts is full,
// another one helps out: GRID gives memory back by its address, wherever it is from. GRID itself does not ask whether
// it got any, and writes to nowhere.
//
// GRID sets its memory up before its first Direct3DCreate9. The first thing its own main function asks
// of Windows is a mutex; there its imports are in place, and the files are still to be read.
namespace grid1vr::game_memory {
namespace {

constexpr uint32_t kMB = 1024 * 1024;
constexpr uint32_t kReserved = 815 * kMB;

// The arena's VirtualAlloc(null, size, MEM_RESERVE, PAGE_READWRITE), and the import it goes through.
constexpr build::Site kReserve[build::Count] = {{0xA9C1BE, "6a 04 0d 00 20 00 00 50 51 6a 00 ff 15 88 90 c8 00 8d 54 38"}};
constexpr unsigned kReserveReturns = 0x11;
constexpr uintptr_t kAllocImport[build::Count] = {0xC89088};

// A pool as its file describes it, and the MB it gets.
struct Pool {
    const char *name, *type, *size;
    double now;
};
struct File {
    const wchar_t* name;
    Pool pools[16];
};
File files[] = {
    {L"system\\applicationMemoryMap.xml",
     {{"PSSG_OBJECTS", "HEAP", "40mb", 36},
      {"PSSG_FE_SMALL", "HEAP", "10mb", 5},
      {"PSSG_FE_LARGE", "HEAP", "20mb", 12},
      {"PSSG_DEFAULT_SMALL", "HEAP", "20mb", 16},
      {"PSSG_DEFAULT_MED", "HEAP", "25mb", 16},
      {"PSSG_DEFAULT_LARGE", "HEAP", "60mb", 24},
      {"PSSG_CAR_SMALL", "HEAP", "16mb", 5},
      {"PSSG_CAR_LARGE", "HEAP", "30mb", 16},
      {"PSSG_TRACK_SMALL", "HEAP", "4mb", 2},
      {"PSSG_TRACK_MED", "HEAP", "25mb", 14},
      {"PSSG_ORNAMENT_SMALL", "HEAP", "15mb", 8},
      {"PSSG_ORNAMENT_MED", "HEAP", "35mb", 29},
      {"PSSG_ORNAMENT_LARGE", "HEAP", "25mb", 20}}},
    {L"system\\renderMemoryMap.xml",
     {{"DEBUG_RENDERER", "HEAP", "10mb", 1}, {"IN_CAR_CHARACTERS", "TLSF_HEAP", "20485760", 8}}},
    {L"system\\updateMemoryMap.xml",
     {{"ENTITY_SYSTEM", "TLSF_HEAP", "25068672", 22}, {"TEMPORARY", "TLSF_HEAP", "10mb", 5}, {"DEBUG", "TLSF_HEAP", "4194304", 1}}},
};

uint32_t Bytes(const char* size) {
    char* unit = nullptr;
    const uint32_t number = strtoul(size, &unit, 10);
    return _stricmp(unit, "mb") == 0 ? number * kMB : number;
}

const File* changing{};
uint32_t saved = 0, inThisFile = 0;

// Puts the smaller sizes into a file's text, which keeps its length.
bool Shrink(std::string& text) {
    inThisFile = 0;
    for(const Pool& pool : changing->pools) {
        const uint32_t was = pool.name ? Bytes(pool.size) : 0, now = uint32_t(pool.now * kMB);
        if(now >= was) continue;
        const std::string start = std::string("name=\"") + pool.name + "\" type=\"" + pool.type + "\" size=\"";
        const size_t at = text.find(start + pool.size + "\"");
        if(at == std::string::npos) {
            Log("memory: %ls describes the pool %s differently; it keeps its size", changing->name, pool.name);
            continue;
        }
        std::string size = now % kMB ? std::to_string(now) : std::to_string(now / kMB) + "mb";
        size += '"';
        const size_t room = strlen(pool.size) + 1;
        if(size.size() > room) continue;
        size.append(room - size.size(), ' ');
        text.replace(at + start.size(), room, size);
        inThisFile += was - now;
    }
    return inThisFile != 0;
}

// A divided pool (neon::NeMemoryBucket): allocate(size, alignment), and the same with a file and a line before it.
constexpr build::Slot kDivided[build::Count] = {{0xD05040, {0x8BA970, "e9 7b ff ff ff cc cc cc"}}};
constexpr build::Slot kDividedTold[build::Count] = {{0xD0503C, {0x8BA980, "8b 44 24 10 8b 54 24 0c 50 52 e8 61 ff ff ff c2 10 00"}}};
// The class of the parts that take any size, thiscall allocate(size, alignment) third in its table.
constexpr uintptr_t kAnySize[build::Count] = {0xD05BB0};
// A pool's name; a divided one's parts, how many, and the one for every other size.
constexpr unsigned kName = 8, kParts = 0x28, kPartCount = 0x2C, kElse = 0x30;
struct Part {
    BYTE* pool;
    uint32_t least, most;
};

using PoolFn = void*(__fastcall*)(BYTE* pool, void*, uint32_t size, uint32_t alignment);
using PoolToldFn = void*(__fastcall*)(BYTE* pool, void*, const char* file, uint32_t line, uint32_t size, uint32_t alignment);
PoolFn realDivided{};
PoolToldFn realDividedTold{};
uintptr_t anySize = 0;

void* FromAnother(const BYTE* pool, uint32_t size, uint32_t alignment) {
    const auto parts = *reinterpret_cast<const Part* const*>(pool + kParts);
    const uint32_t count = *reinterpret_cast<const uint32_t*>(pool + kPartCount);
    BYTE* const rest = *reinterpret_cast<BYTE* const*>(pool + kElse);
    const BYTE* full = rest;
    for(uint32_t i = 0; i < count; ++i)
        if(parts[i].pool && size >= parts[i].least && size <= parts[i].most) {
            full = parts[i].pool;
            break;
        }
    for(uint32_t i = 0; i <= count; ++i) { // the largest first
        BYTE* const other = i ? parts[count - i].pool : rest;
        if(!other || other == full || *reinterpret_cast<const uintptr_t*>(other) != anySize) continue;
        void* const got = (*reinterpret_cast<PoolFn* const*>(other))[2](other, nullptr, size, alignment);
        if(!got) continue;
        static LONG told = 0;
        if(told < 8 && InterlockedIncrement(&told) <= 8)
            Log("memory: GRID's pool %.32s has no room for %u bytes; %.32s helps out", full ? reinterpret_cast<const char*>(full + kName) : "-", size, reinterpret_cast<const char*>(other + kName));
        return got;
    }
    return nullptr;
}
void* __fastcall HookDivided(BYTE* pool, void*, uint32_t size, uint32_t alignment) {
    void* const got = realDivided(pool, nullptr, size, alignment);
    return got ? got : FromAnother(pool, size, alignment);
}
void* __fastcall HookDividedTold(BYTE* pool, void*, const char* file, uint32_t line, uint32_t size, uint32_t alignment) {
    void* const got = realDividedTold(pool, nullptr, file, line, size, alignment);
    return got ? got : FromAnother(pool, size, alignment);
}

using AllocFn = void*(WINAPI*)(void* at, SIZE_T size, DWORD type, DWORD protection);
AllocFn realAlloc{};
uintptr_t reserveReturn = 0;

void* WINAPI HookAlloc(void* at, SIZE_T size, DWORD type, DWORD protection) {
    if(reinterpret_cast<uintptr_t>(_ReturnAddress()) == reserveReturn && (type & MEM_RESERVE) && size >= kReserved && size < kReserved + kMB) {
        size -= saved;
        Log("memory: GRID reserves %u MB for its pools, not %u", unsigned(size / kMB), kReserved / kMB);
    }
    return realAlloc(at, size, type, protection);
}

#ifdef GRID1VR_TEST_HOOKS
// GRID1VR_TEST_POOLS=NAME=MB;NAME=MB: other sizes than the table's (0: GRID's own).
void FromTest() {
    char text[512]{};
    if(!GetEnvironmentVariableA("GRID1VR_TEST_POOLS", text, sizeof text)) return;
    char* next = nullptr;
    for(char* part = strtok_s(text, ";", &next); part; part = strtok_s(nullptr, ";", &next)) {
        char* value = strchr(part, '=');
        if(!value) continue;
        *value++ = 0;
        for(File& file : files)
            for(Pool& pool : file.pools)
                if(pool.name && (strcmp(pool.name, part) == 0 || strcmp("ALL", part) == 0)) pool.now = atof(value) > 0 ? atof(value) : 4095;
    }
}

// What a pool refuses: GRID then writes to nowhere. The classes of its pools (neon::NeMemory...), each with its
// allocateAligned(size, alignment), and the one that asks the pool a thread has chosen (or the default one).
constexpr uintptr_t kPoolClasses[][2] = {{0xD04838, 0x87B140}, {0xD049A0, 0x8B4330}, {0xD049E8, 0xA71750}, {0xD04A30, 0x8B8F30}, {0xD04A78, 0x87B140},
                                         {0xD05BB0, 0x8B4330}, {0xD05BF8, 0x8B8F30}, {0xD06878, 0x8B8610}, {0xD316C8, 0xA71750}, {0xD33770, 0xA90380}};
PoolFn realPool[std::size(kPoolClasses)]{};
template <unsigned N> void* __fastcall HookPool(BYTE* pool, void*, uint32_t size, uint32_t alignment) {
    void* const got = realPool[N](pool, nullptr, size, alignment);
    static LONG told = 0;
    if(got || InterlockedIncrement(&told) > 20) return got;
    if(kPoolClasses[N][0] == 0xD33770) {
        const DWORD slot = *reinterpret_cast<const DWORD*>(pool + 0x38);
        const auto chosen = static_cast<BYTE* const*>(slot == TLS_OUT_OF_INDEXES ? nullptr : TlsGetValue(slot));
        const BYTE* from = chosen ? chosen[1] : *reinterpret_cast<BYTE**>(pool + 0x30);
        Log("memory: nothing for %u bytes from %s pool \"%.32s\" (%p, class %08x)", size, chosen ? "the thread's" : "the default", from ? reinterpret_cast<const char*>(from + 8) : "-", static_cast<const void*>(from),
            from ? *reinterpret_cast<const unsigned*>(from) : 0);
    } else {
        Log("memory: GRID's pool \"%.32s\" (%u KB, class %08x) has nothing for %u bytes (alignment %u); its flags %08x", reinterpret_cast<const char*>(pool + 8), *reinterpret_cast<const unsigned*>(pool + 0x2C) >> 10,
            unsigned(kPoolClasses[N][0]), size, alignment, *reinterpret_cast<const unsigned*>(pool + 0x48));
    }
    return got;
}
template <unsigned... N> void WatchPools(std::integer_sequence<unsigned, N...>) {
    const auto watch = [](uintptr_t table, uintptr_t function, void* hook, PoolFn& real) {
        auto* const slot = reinterpret_cast<uintptr_t*>(table + 8);
        DWORD was = 0;
        if(*slot != function || !VirtualProtect(slot, 4, PAGE_READWRITE, &was)) return Log("memory: the pools of class %08x are not watched", unsigned(table));
        real = reinterpret_cast<PoolFn>(*slot);
        *slot = reinterpret_cast<uintptr_t>(hook);
        VirtualProtect(slot, 4, was, &was);
    };
    (watch(kPoolClasses[N][0], kPoolClasses[N][1], reinterpret_cast<void*>(&HookPool<N>), realPool[N]), ...);
}
#endif

// The game's code is readable now and none of it has run yet but the start of its main function.
void Begin() {
    RecogniseGame();
    if(!GetHost().supported || !build::MatchesAll("memory", ForBuild(kReserve), 1)) return;
#ifdef GRID1VR_TEST_HOOKS
    FromTest();
    WatchPools(std::make_integer_sequence<unsigned, std::size(kPoolClasses)>{});
#endif
    // First the reservation: a file is only changed when it follows.
    reserveReturn = ForBuild(kReserve)->at + kReserveReturns;
    if(!SwapImport(ForBuild(kAllocImport), "VirtualAlloc", "memory: GRID's reservation", &HookAlloc, &realAlloc)) return;
    for(const File& file : files) {
        changing = &file;
        if(game_files::Serve(file.name, game_files::Changed(file.name, &Shrink))) saved += inThisFile;
    }
    Log("memory: %u MB less for the pools GRID does not fill", saved / kMB);
    anySize = *ForBuild(kAnySize);
    SwapSlot(ForBuild(kDivided), "memory: a divided pool", &HookDivided, &realDivided);
    SwapSlot(ForBuild(kDividedTold), "memory: a divided pool, told", &HookDividedTold, &realDividedTold);
}

uintptr_t codeBegin = 0, codeEnd = 0; // the program's first section
using CreateMutexFn = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
CreateMutexFn realCreateMutex{};
HANDLE WINAPI HookCreateMutex(LPSECURITY_ATTRIBUTES attributes, BOOL owner, LPCSTR name) {
    static LONG begun = 0;
    const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if(!begun && caller >= codeBegin && caller < codeEnd && !InterlockedExchange(&begun, 1)) Begin();
    return realCreateMutex(attributes, owner, name);
}

bool On(const wchar_t* name) {
    wchar_t value[4]{};
    return GetEnvironmentVariableW(name, value, 4) == 1 && value[0] == L'1';
}

} // namespace

// From DllMain, so nothing here may load a library or wait; in VR only.
void Install() noexcept {
    if(!On(L"GRID1VR_ACTIVE") || !On(L"GRID1VR_VR")) return;
    const auto base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* code = IMAGE_FIRST_SECTION(nt);
    codeBegin = reinterpret_cast<uintptr_t>(base) + code->VirtualAddress;
    codeEnd = codeBegin + code->Misc.VirtualSize;
    void* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateMutexA"));
    MH_Initialize();
    if(MH_CreateHook(target, reinterpret_cast<void*>(&HookCreateMutex), reinterpret_cast<void**>(&realCreateMutex)) == MH_OK) MH_EnableHook(target);
}

} // namespace grid1vr::game_memory
