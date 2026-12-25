#include "game_files.h"
#include "table_hook.h"
#include <MinHook.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <intrin.h>

// GRID reserves 815 MB of its 2 GB of address space when it starts and shares them out to its memory
// pools, each with the most it may ever use (system\*MemoryMap.xml). A pool takes real memory only as
// it fills, but the addresses are gone for everything else, and in VR a race then has no room to load.
// So in VR the pools that stay far below their share get a smaller one, and GRID reserves that much
// less. The sizes below leave each pool well above the most it was seen to use, over eight races on
// GRID's largest tracks and with its largest fields. A full pool ends GRID, so the ones that fill with
// its graphics quality (ground cover, trees, what is visible and drawn, animations) keep their size.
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
      {"PSSG_DEFAULT_SMALL", "HEAP", "20mb", 13},
      {"PSSG_DEFAULT_MED", "HEAP", "25mb", 10},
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
#endif

// The game's code is readable now and none of it has run yet but the start of its main function.
void Begin() {
    RecogniseGame();
    if(!GetHost().supported || !build::MatchesAll("memory", ForBuild(kReserve), 1)) return;
#ifdef GRID1VR_TEST_HOOKS
    FromTest();
#endif
    // First the reservation: a file is only changed when it follows.
    reserveReturn = ForBuild(kReserve)->at + kReserveReturns;
    if(!SwapImport(ForBuild(kAllocImport), "VirtualAlloc", "memory: GRID's reservation", &HookAlloc, &realAlloc)) return;
    for(const File& file : files) {
        changing = &file;
        if(game_files::Serve(file.name, game_files::Changed(file.name, &Shrink))) saved += inThisFile;
    }
    Log("memory: %u MB less for the pools GRID does not fill", saved / kMB);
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
