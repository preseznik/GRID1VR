#include "common.h"
#include "car_forces.h"
#include "code_check.h"
#include "desktop_change.h"
#include "device_buttons.h"
#include "front_end.h"
#include "stay_awake.h"
#include "game_code.h"
#include "game_files.h"
#include "head_sound.h"
#include "vr_screen.h"
#include "stereo.h"
#include "memory_watch.h"
#include "name_tags.h"
#include "own_controls.h"
#include "particles.h"
#include "wheel_input.h"
#include "quit_watch.h"
#include "race_start.h"
#include "race_task.h"
#include "wheel_rotation.h"
#include "renderer_version.h"
#include <MinHook.h>
#include <d3d9on12.h>
#include <filesystem>
#include <intrin.h>
#include <mutex>
#include <string>

// GRID1VR d3d9.dll proxy. Every export of the 32-bit system d3d9.dll is forwarded; only
// Direct3DCreate9 is intercepted. Without GRID1VR_ACTIVE=1 that call goes straight to Windows.
//
// Steam's grid.exe is wrapped by SteamStub: when this DLL loads, the game's code is still encrypted. The
// game's own first Direct3DCreate9 call comes from its decrypted code, so everything that reads or
// hooks the game waits for that call (OnGameCodeReady).

#ifdef GRID1VR_TEST_HOOKS
namespace grid1vr::test_pad { void Install() noexcept; }
namespace grid1vr::test_wheel { void Install() noexcept; }
namespace grid1vr::test_sandbox { void Install() noexcept; }
namespace grid1vr::test_career { void Install() noexcept; }
#endif
namespace grid1vr::input { bool Install() noexcept; bool InstallPad() noexcept; }
namespace grid1vr::crash_watch { void Install() noexcept; }
namespace grid1vr::startup_movies { void Install() noexcept; }
namespace grid1vr::background_play { void Install() noexcept; }
namespace grid1vr::picture_effects { void Install() noexcept; }
namespace grid1vr::hud_parts { void Install() noexcept; }
namespace grid1vr::ffb_scale { void Install() noexcept; }
namespace grid1vr::pad_rumble { void Install() noexcept; }
namespace grid1vr::eye_resolution { void Install() noexcept; }
namespace grid1vr::race_pause { void Install() noexcept; }
namespace grid1vr::game_memory { void Install() noexcept; }
namespace grid1vr::driver_cache { void Install() noexcept; }
namespace grid1vr::cockpit_start { void Install() noexcept; }

static HMODULE RealModule() {
    // Resolved by absolute path only, never from the game folder, outside the loader lock.
    static HMODULE real = [] {
        wchar_t system[MAX_PATH]{};
        const UINT length = GetSystemDirectoryW(system, MAX_PATH);
        if(!length || length >= MAX_PATH) return HMODULE{};
        return LoadLibraryExW((std::filesystem::path(system) / L"d3d9.dll").c_str(), nullptr,
                              LOAD_LIBRARY_SEARCH_SYSTEM32);
    }();
    return real;
}

static FARPROC RealProc(const char* name) {
    const HMODULE real = RealModule();
    FARPROC proc = real ? GetProcAddress(real, name) : nullptr;
    if(!proc) __fastfail(FAST_FAIL_FATAL_APP_EXIT);
    return proc;
}

static FARPROC RealOrdinal(unsigned short ordinal) {
    const HMODULE real = RealModule();
    FARPROC proc = real ? GetProcAddress(real, MAKEINTRESOURCEA(ordinal)) : nullptr;
    if(!proc) __fastfail(FAST_FAIL_FATAL_APP_EXIT);
    return proc;
}

// The addresses in the game's code on a stack: where it was called from, with some left over from
// earlier calls in between.
static void LogStack(uintptr_t from, const char* what) {
    const auto& host = grid1vr::GetHost();
    char text[1024]{};
    int used = 0, found = 0;
    __try {
        auto stack = reinterpret_cast<const uintptr_t*>(from);
        for(int i = 0; i < 1024 && found < 24; ++i) {
            const uintptr_t value = stack[i];
            if(value >= host.textBegin && value < host.textEnd) {
                used += sprintf_s(text + used, sizeof text - used, " +%X:%08x", unsigned(i * 4), unsigned(value));
                ++found;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
    grid1vr::Log("%s%s", what, text);
}

using ExitProcessFn = void(WINAPI*)(UINT);
static ExitProcessFn realExitProcess{};
static void WINAPI HookExitProcess(UINT code) {
    using namespace grid1vr;
    if(GetConfig().vr) vr::Shutdown();
    device_buttons::Stop();
    stay_awake::Stop();
    quit_watch::Poll();
    code_check::Compare("as GRID ends", true);
    Log("GRID quits (exit code %u)", code);
    LogStack(reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()), "  from:");
    LogFlush();
    realExitProcess(code);
}

// Logs the first access violations (first chance: the game may handle some itself) with the
// registers and the stack's likely return addresses into grid.exe, so a crash can be traced
// without a debugger. It never handles the exception.
static LONG CALLBACK LogAccessViolation(EXCEPTION_POINTERS* info) {
    static volatile LONG logged = 0;
    const EXCEPTION_RECORD* record = info->ExceptionRecord;
    if(record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || InterlockedIncrement(&logged) > 4) return EXCEPTION_CONTINUE_SEARCH;
    const CONTEXT* c = info->ContextRecord;
    grid1vr::Log("access violation at %08lx (%s %08x): eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx esp %08lx",
                 c->Eip, record->ExceptionInformation[0] ? "writing" : "reading", unsigned(record->ExceptionInformation[1]), c->Eax,
                 c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    LogStack(c->Esp, "  stack code addresses:");
    grid1vr::LogFlush();
    return EXCEPTION_CONTINUE_SEARCH;
}

// Runs once, on the game's thread, at its first Direct3DCreate9 call.
static void OnGameCodeReady() {
    using namespace grid1vr;
    RecogniseGame();
    code_check::Take(); // before anything below attaches to the game
    const Config& config = GetConfig();
    const Host& host = GetHost();
    Log("GRID1VR renderer %s (d3d9.dll), built " __DATE__ " " __TIME__, RENDERER_VERSION_FULL);
    Log("host %ls game=%d supported=%d (%s%s) sha256=%s image %08x-%08x text %08x-%08x", host.path, host.isGame,
        host.supported, host.supported ? build::kKnownBuilds[host.build].name : "unknown build", host.supported && !host.knownFile ? ", in another file" : "",
        host.sha256, unsigned(host.imageBase), unsigned(host.imageEnd), unsigned(host.textBegin), unsigned(host.textEnd));
    {
        const auto base = reinterpret_cast<const BYTE*>(host.imageBase);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        if(host.isGame && !host.knownFile) {
            std::string parts;
            for(unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
                const auto name = reinterpret_cast<const char*>(IMAGE_FIRST_SECTION(nt)[i].Name); // eight characters without an end, or fewer
                parts.append(" ").append(name, strnlen(name, IMAGE_SIZEOF_SHORT_NAME));
            }
            Log("grid.exe is not a file the mod knows: linked %08lx, its parts%s", nt->FileHeader.TimeDateStamp, parts.c_str());
            Log("%u of %u samples of its program are those of %s", host.sameSamples, build::kSamples, build::kKnownBuilds[host.supported ? host.build : 0].name);
        }
        MEMORYSTATUSEX memory{sizeof memory};
        GlobalMemoryStatusEx(&memory);
        Log("address space: %s, %llu MB for the game", (nt->FileHeader.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) ? "large address aware" : "2 GB",
            memory.ullTotalVirtual >> 20);
        memory_watch::Note("GRID's start");
    }
    Log("config vr=%d on12=%d eye %u%% recenter key %02x mods %u screen %.2f m ahead, %.2f m wide, log=%ls", config.vr,
        config.on12, config.eyePercent, config.recenterKey, config.recenterMods, config.screenDistance, config.screenWidth,
        config.logDir);
    AddVectoredExceptionHandler(0, &LogAccessViolation);
    const MH_STATUS status = MH_Initialize();
    if(status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) Log("MinHook init failed: %d", status);
    if(host.isGame) crash_watch::Install();
    { // to leave VR in good order, and to say in the log that the game ended by itself
        void* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "ExitProcess"));
        MH_STATUS hook = MH_CreateHook(target, reinterpret_cast<void*>(&HookExitProcess), reinterpret_cast<void**>(&realExitProcess));
        if(hook == MH_OK) hook = MH_EnableHook(target);
        if(hook != MH_OK) Log("ExitProcess could not be hooked: %s", MH_StatusToString(hook));
    }
    driver_cache::Install();
    if(!host.isGame) {
        Log("not grid.exe: observing D3D9 only");
        return;
    }
    if(!host.supported) {
        if(host.imageBase != build::kCode[0].image) Log("Windows has loaded GRID at %08x, not at %08x", unsigned(host.imageBase), unsigned(build::kCode[0].image));
        // No VR either, not even the race on a screen: with it GRID needs more than its 2 GB as it loads a race, and crashes.
        // What saves enough memory (game_memory, graphics_memory) needs the program the mod knows.
        const bool asked = config.vr;
        StayOnMonitor();
        Log("grid.exe build not recognised: no game hooks%s", asked && !config.vr ? ", and no VR" : "");
    }
    if(SessionFromFile()) Log("settings from GRID1VR_Session.env: Steam started this copy of the game, not the launcher");
#ifdef GRID1VR_TEST_HOOKS
    test_pad::Install();
    test_wheel::Install();
    test_career::Install();
#endif
    if(config.vr) {
        input::Install();    // the settings panel's keys stay away from the game
        input::InstallPad(); // and its controller buttons
    }
    startup_movies::Install();
    background_play::Install();
    game_files::ServeFolder(config.files);
    own_controls::Install();
    wheel_input::Install();
    race_start::Install();
    picture_effects::Install();
    hud_parts::Install();
    name_tags::Install();
    quit_watch::Install();
    ffb_scale::Install();
    pad_rumble::Install();
    if(!config.vr) stay_awake::Begin();
    eye_resolution::Install();
    stereo::Install();
    front_end::Install();
    particles::Install();
    if(config.vr) race_task::Install(); // which car it is, for its seat
    head_sound::Install();
    car_forces::Install();
    race_pause::Install();
    wheel_rotation::Install();
    cockpit_start::Install();
    LogFlush();
}

#ifdef GRID1VR_TEST_HOOKS
// Test only: GRID1VR_APITRACE=<apitrace's 32-bit wrappers\d3d9.dll> puts apitrace between the game
// and the device (TRACE_FILE names the trace). apitrace's Direct3DCreate9 calls Windows'
// Direct3DCreate9, which is hooked for that one call to hand it the D3D9On12 object made above,
// so the game's calls are traced and the mod's VR work below them goes on as usual.
static IDirect3D9* traceInner{};
using Create9Fn = IDirect3D9*(WINAPI*)(UINT);
static Create9Fn realCreate9ForTrace{};
static IDirect3D9* WINAPI HookCreate9ForTrace(UINT sdkVersion) {
    if(IDirect3D9* inner = std::exchange(traceInner, nullptr)) return inner;
    return realCreate9ForTrace(sdkVersion);
}
static IDirect3D9* TraceWrap(IDirect3D9* d3d, UINT sdkVersion) {
    wchar_t path[MAX_PATH]{};
    if(!d3d || !GetEnvironmentVariableW(L"GRID1VR_APITRACE", path, MAX_PATH)) return d3d;
    const HMODULE wrapper = LoadLibraryW(path);
    const auto wrapperCreate = wrapper ? reinterpret_cast<Create9Fn>(GetProcAddress(wrapper, "Direct3DCreate9")) : nullptr;
    void* target = reinterpret_cast<void*>(RealProc("Direct3DCreate9"));
    MH_Initialize();
    static const bool hooked = MH_CreateHook(target, reinterpret_cast<void*>(&HookCreate9ForTrace), reinterpret_cast<void**>(&realCreate9ForTrace)) == MH_OK;
    if(!wrapperCreate || !hooked || MH_EnableHook(target) != MH_OK) {
        grid1vr::Log("apitrace: could not load or hook (%p); not traced", static_cast<void*>(wrapper));
        return d3d;
    }
    traceInner = d3d;
    IDirect3D9* traced = wrapperCreate(sdkVersion);
    MH_DisableHook(target);
    if(!traced || traceInner) { // not taken: keep the untraced object
        traceInner = nullptr;
        grid1vr::Log("apitrace: the wrapper did not take the device; not traced");
        return d3d;
    }
    grid1vr::Log("apitrace: tracing the game's D3D9 calls (%p over %p)", static_cast<void*>(traced), static_cast<void*>(d3d));
    return traced;
}
#endif

extern "C" IDirect3D9* WINAPI ProxyDirect3DCreate9(UINT sdkVersion) {
    using namespace grid1vr;
    using Create9 = IDirect3D9*(WINAPI*)(UINT);
    const Config& config = GetConfig();
    if(!config.active) return reinterpret_cast<Create9>(RealProc("Direct3DCreate9"))(sdkVersion);
    static std::once_flag once;
    std::call_once(once, OnGameCodeReady);
    if(config.vr) desktop_change::Start(RealModule());
    IDirect3D9* d3d = nullptr;
    if(config.on12) {
        // D3D9On12. With GRID1VR_VR it runs on the D3D12 device and queue of the VR module, so the
        // game's surfaces can be unwrapped as D3D12 resources on that device.
        D3D9ON12_ARGS args{};
        args.Enable9On12 = TRUE;
        IUnknown* device12 = nullptr;
        IUnknown* queue12 = nullptr;
        if(config.vr && vr::Prepare(&device12, &queue12)) {
            args.pD3D12Device = device12;
            args.ppD3D12Queues[0] = queue12;
            args.NumQueues = 1;
        }
        const auto create = reinterpret_cast<PFN_Direct3DCreate9On12>(GetProcAddress(RealModule(), "Direct3DCreate9On12"));
        if(create) d3d = create(sdkVersion, &args, 1);
        Log("Direct3DCreate9On12(sdk %u, %s device) -> %p", sdkVersion, device12 ? "VR" : "own", static_cast<void*>(d3d));
        memory_watch::Step("Direct3D 9 on 12 is there");
        if(device12) device12->Release(); // D3D9On12 and the VR module keep their own references
        if(queue12) queue12->Release();
        if(!d3d) Log("D3D9On12 unavailable; falling back to the normal D3D9 runtime");
    }
    if(!d3d) {
        d3d = reinterpret_cast<Create9>(RealProc("Direct3DCreate9"))(sdkVersion);
        Log("Direct3DCreate9(sdk %u) -> %p", sdkVersion, static_cast<void*>(d3d));
    }
    d3d = ObserveDirect3D(d3d, config.on12);
#ifdef GRID1VR_TEST_HOOKS
    d3d = TraceWrap(d3d, sdkVersion);
#endif
    return d3d;
}

extern "C" BOOL __cdecl GRID1VRGetStatus(GRID1VRStatus* status, UINT size) {
    if(!status || size != sizeof(GRID1VRStatus)) return FALSE;
    const auto& c = grid1vr::GetCounters();
    *status = {};
    status->active = grid1vr::GetConfig().active;
    status->supportedHost = status->active && grid1vr::GetHost().supported;
    status->on12 = static_cast<uint32_t>(c.on12Active);
    status->direct3dCreates = static_cast<uint32_t>(c.direct3dCreates);
    status->deviceCreates = static_cast<uint32_t>(c.deviceCreates);
    status->presents = static_cast<uint32_t>(c.presents);
    status->resets = static_cast<uint32_t>(c.resets);
    return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if(reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        grid1vr::LoadSessionFile(); // before the first GetConfig
        grid1vr::game_memory::Install();
#ifdef GRID1VR_TEST_HOOKS
        grid1vr::test_sandbox::Install();
        grid1vr::memory_watch::InstallTrace();
#endif
    }
    return TRUE;
}

#include "forwarders.inc"
