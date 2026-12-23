#include <cstdio>
#include "common.h"
#include "vr_screen.h"
#include "stereo.h"
#include "eye_shaders.h"
#include "window_present.h"
#include "perf_display.h"
#ifdef GRID1VR_TEST_HOOKS
#include "call_watch.h"
#include "game_probe.h"
#endif
#include <MinHook.h>
#include <initguid.h> // defines IID_IDirect3DDevice9On12 in this file
#include <d3d9on12.h>
#include <tlhelp32.h>
#include <algorithm>
#include <iterator>
#include <mutex>

extern "C" {
extern const unsigned grid1vr_slot_d3d9_CreateDevice, grid1vr_slot_dev_Reset, grid1vr_slot_dev_Present,
    grid1vr_slot_d3d9_GetAdapterModeCount, grid1vr_slot_d3d9_EnumAdapterModes,
    grid1vr_slot_dev_CreateTexture, grid1vr_slot_dev_CreateVertexBuffer, grid1vr_slot_dev_CreateIndexBuffer,
    grid1vr_slot_dev_CreateRenderTarget, grid1vr_slot_dev_CreateDepthStencilSurface,
    grid1vr_slot_dev_CreateOffscreenPlainSurface;
}

// The game's Direct3D 9 device: CreateDevice, Reset and Present are hooked through their vtable
// slots (vtable_slots.c). Present drives the VR frame loop; Reset releases what the VR module
// owns in D3DPOOL_DEFAULT.
#ifdef GRID1VR_TEST_HOOKS
namespace grid1vr::crash_watch { void TestTick() noexcept; }
#endif

namespace grid1vr {
namespace {

template<class T> T Slot(void* object, unsigned index) {
    return reinterpret_cast<T>((*static_cast<void***>(object))[index]);
}

bool Hook(void* target, void* detour, void** original, const char* name) {
    if(MH_CreateHook(target, detour, original) != MH_OK || MH_QueueEnableHook(target) != MH_OK) {
        Log("hook %s at %p FAILED", name, target);
        return false;
    }
    return true;
}

bool ApplyHooks() {
    const MH_STATUS status = MH_ApplyQueued();
    if(status != MH_OK) Log("MH_ApplyQueued failed: %d", status);
    return status == MH_OK;
}

using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
CreateDeviceFn realCreateDevice{};
ResetFn realReset{};
PresentFn realPresent{};
bool on12Requested = false;
IDirect3DDevice9* gameDevice{}; // not referenced: the game owns it
LARGE_INTEGER frequency{}, lastPresent{};
double intervalSum = 0, intervalWorst = 0;
unsigned intervalCount = 0;

void LogPresentParameters(const char* what, const D3DPRESENT_PARAMETERS* p) {
    if(!p) return;
    Log("%s: back buffer %ux%u fmt %d count %u ms %d/%lu swap %d window %p windowed %d depth %d fmt %d flags %lx refresh %u interval %x",
        what, p->BackBufferWidth, p->BackBufferHeight, p->BackBufferFormat, p->BackBufferCount, p->MultiSampleType,
        p->MultiSampleQuality, p->SwapEffect, static_cast<void*>(p->hDeviceWindow), p->Windowed,
        p->EnableAutoDepthStencil, p->AutoDepthStencilFormat, p->Flags, p->FullScreen_RefreshRateInHz,
        p->PresentationInterval);
}

HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* p) {
    LogPresentParameters("Reset request", p);
    vr::OnReset();
    stereo::OnReset();
    window_present::OnReset();
    const HRESULT hr = realReset(device, p);
    InterlockedIncrement(&GetCounters().resets);
    Log("Reset -> %08lx", hr);
    return hr;
}

// Stall watch: when no Present has returned for 4 s (after the first), logs once where the
// presenting thread is: its instruction pointer and the code addresses on its stack, by module.
volatile LONG presentPhase = 0; // 1 VR frame loop, 2 real Present, 0 between Presents
DWORD presentThreadId = 0;
volatile ULONGLONG lastPresentTick = 0;

void LogThreadStack(DWORD threadId, const char* why) {
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, threadId);
    if(!thread) return;
    if(SuspendThread(thread) == DWORD(-1)) { CloseHandle(thread); return; }
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    char text[4000]{};
    int used = 0;
    if(GetThreadContext(thread, &context)) {
        auto describe = [&](uintptr_t address) {
            HMODULE module{};
            char name[MAX_PATH]{};
            if(!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(address), &module) ||
               !GetModuleFileNameA(module, name, MAX_PATH))
                return false;
            const char* base = strrchr(name, '\\');
            HMODULE self{};
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(&LogThreadStack), &self);
            used += sprintf_s(text + used, sizeof text - used, " %s+%X",
                              module == self ? "proxy" : (base ? base + 1 : name),
                              unsigned(address - reinterpret_cast<uintptr_t>(module)));
            return true;
        };
        describe(context.Eip);
        MEMORY_BASIC_INFORMATION region{};
        VirtualQuery(reinterpret_cast<void*>(context.Esp), &region, sizeof region);
        const uintptr_t end = reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize;
        int found = 0;
        for(uintptr_t at = context.Esp; at + 4 <= end && found < 110 && used < int(sizeof text) - 80; at += 4) {
            const uintptr_t value = *reinterpret_cast<const uintptr_t*>(at);
            MEMORY_BASIC_INFORMATION target{};
            if(value < 0x10000 || !VirtualQuery(reinterpret_cast<void*>(value), &target, sizeof target) ||
               !(target.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE | PAGE_EXECUTE_READWRITE)))
                continue;
            if(describe(value)) ++found;
        }
    }
    ResumeThread(thread);
    CloseHandle(thread);
    Log("%s: thread %lu at%s", why, threadId, text);
    LogFlush();
}

DWORD WINAPI StallWatch(void*) {
    bool reported = false;
    for(;;) {
        Sleep(500);
        const ULONGLONG last = lastPresentTick;
        if(!last) continue;
        const bool stalled = GetTickCount64() - last > 4000;
        if(stalled && !reported) {
            char why[80];
            sprintf_s(why, "stall: no Present for %llu ms (phase %ld)", GetTickCount64() - last, presentPhase);
            LogThreadStack(presentThreadId, why);
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            THREADENTRY32 entry{sizeof entry};
            for(BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
                if(entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != presentThreadId &&
                   entry.th32ThreadID != GetCurrentThreadId())
                    LogThreadStack(entry.th32ThreadID, "stall: other thread");
            CloseHandle(snapshot);
            reported = true;
        } else if(!stalled) {
            reported = false;
        }
    }
}

#ifdef GRID1VR_TEST_HOOKS
// Test builds: the back buffer as a BMP in the log folder at the frame GRID1VR_TEST_FLAT_SHOT
// names (flat screen checks; a window capture of D3D9 comes out black).
void TestFlatShot(IDirect3DDevice9* device) {
    // A frame number, or "s<seconds>,<seconds>..." after the first Present (each once).
    static wchar_t spec[64]{};
    static const bool any = GetEnvironmentVariableW(L"GRID1VR_TEST_FLAT_SHOT", spec, 64) > 0;
    static const unsigned frameAt = spec[0] == L's' ? 0u : unsigned(_wtoi(spec));
    static const ULONGLONG started = GetTickCount64();
    static unsigned frame = 0, done = 0;
    if(!any || !GetConfig().logDir[0]) return;
    unsigned at = 0;
    if(spec[0] == L's') {
        unsigned index = 0;
        for(const wchar_t* p = spec + 1; *p; ++index) {
            const unsigned seconds = unsigned(_wtoi(p));
            if(!(done & (1u << index)) && GetTickCount64() - started >= seconds * 1000ull) { done |= 1u << index; at = seconds; break; }
            while(*p && *p != L',') ++p;
            if(*p) ++p;
        }
        if(!at) return;
    } else if(++frame != frameAt) return;
    else at = frameAt;
    IDirect3DSurface9 *back{}, *plain{}, *copy{};
    D3DSURFACE_DESC desc{};
    if(FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || FAILED(back->GetDesc(&desc))) { if(back) back->Release(); return; }
    bool ok = SUCCEEDED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, TRUE, &plain, nullptr)) &&
              SUCCEEDED(device->StretchRect(back, nullptr, plain, nullptr, D3DTEXF_NONE)) &&
              SUCCEEDED(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, nullptr)) &&
              SUCCEEDED(device->GetRenderTargetData(plain, copy));
    D3DLOCKED_RECT locked{};
    if(ok && SUCCEEDED(copy->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%s\\flat-%u.bmp", GetConfig().logDir, at);
        if(FILE* f = _wfopen(path, L"wb")) {
            BITMAPFILEHEADER file{0x4D42, DWORD(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + desc.Width * desc.Height * 4), 0, 0,
                                  DWORD(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER))};
            BITMAPINFOHEADER info{sizeof info, LONG(desc.Width), -LONG(desc.Height), 1, 32, BI_RGB};
            fwrite(&file, sizeof file, 1, f);
            fwrite(&info, sizeof info, 1, f);
            for(UINT y = 0; y < desc.Height; ++y) fwrite(static_cast<BYTE*>(locked.pBits) + y * locked.Pitch, desc.Width * 4, 1, f);
            fclose(f);
            Log("test: flat shot %ls (%ux%u, format %d)", path, desc.Width, desc.Height, int(desc.Format));
        }
        copy->UnlockRect();
    } else Log("test: flat shot failed");
    for(IDirect3DSurface9* surface : {back, plain, copy}) if(surface) surface->Release();
}
#endif

HRESULT STDMETHODCALLTYPE HookPresent(IDirect3DDevice9* device, const RECT* a, const RECT* b, HWND w, const RGNDATA* r) {
    if(!presentThreadId) {
        presentThreadId = GetCurrentThreadId();
        if(HANDLE watch = CreateThread(nullptr, 0, &StallWatch, nullptr, 0, nullptr)) CloseHandle(watch);
    }
    presentPhase = 1;
#ifdef GRID1VR_TEST_HOOKS
    crash_watch::TestTick();
    probe::OnPresent(device);
    call_watch::OnPresent();
#endif
    stereo::BeforePresent(device);
#ifdef GRID1VR_TEST_HOOKS
    TestFlatShot(device);
#endif
    vr::OnPresent(device);
    presentPhase = 2;
    perf::OnFrameEnd(device);
    const HRESULT hr = !a && !b && !w && !r && window_present::Present(device) ? D3D_OK : realPresent(device, a, b, w, r);
    perf::OnFrameStart(device);
    presentPhase = 0;
    lastPresentTick = GetTickCount64();
    const LONG presents = InterlockedIncrement(&GetCounters().presents);
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if(lastPresent.QuadPart) {
        const double interval = 1000.0 * double(now.QuadPart - lastPresent.QuadPart) / double(frequency.QuadPart);
        intervalSum += interval;
        intervalWorst = (std::max)(intervalWorst, interval);
        ++intervalCount;
    }
    lastPresent = now;
    if(presents == 1) Log("first Present -> %08lx", hr);
    if(intervalCount == 600) {
        Log("frames %ld: average %.2f ms, worst %.2f ms", presents, intervalSum / intervalCount, intervalWorst);
        intervalSum = intervalWorst = 0;
        intervalCount = 0;
        LogFlush();
    }
    return hr;
}

// Resources the game could not create (out of video memory, an unsupported format): the game
// then draws without them (missing track pieces or car parts), so each failure is logged, the
// first ones with their size, then a count every 100.
using CreateTextureFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
using CreateBufferFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, void**, HANDLE*);
using CreateSurfaceFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9**, HANDLE*);
CreateTextureFn realCreateTexture{};
CreateBufferFn realCreateVertexBuffer{}, realCreateIndexBuffer{};
CreateSurfaceFn realCreateRenderTarget{}, realCreateDepthStencil{};
volatile LONG resourceFailures = 0;

void ResourceFailed(const char* what, HRESULT hr, UINT a, UINT b, DWORD format, DWORD pool, DWORD usage) {
    const LONG n = InterlockedIncrement(&resourceFailures);
    if(n <= 20)
        Log("video memory: the game's %s %ux%u (format %lu, pool %lu, usage %08lx) could not be created: %08lx%s", what, a, b, format, pool, usage,
            static_cast<unsigned long>(hr), hr == D3DERR_OUTOFVIDEOMEMORY ? " (out of video memory)" : hr == E_OUTOFMEMORY ? " (out of memory)" : "");
    else if(n % 100 == 0)
        Log("video memory: %ld of the game's resources could not be created so far", n);
}

HRESULT STDMETHODCALLTYPE HookCreateTexture(IDirect3DDevice9* device, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool,
                                            IDirect3DTexture9** out, HANDLE* shared) {
    const HRESULT hr = realCreateTexture(device, w, h, levels, usage, format, pool, out, shared);
    if(FAILED(hr)) ResourceFailed("texture", hr, w, h, format, pool, usage);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreateVertexBuffer(IDirect3DDevice9* device, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, void** out, HANDLE* shared) {
    const HRESULT hr = realCreateVertexBuffer(device, length, usage, fvf, pool, out, shared);
    if(FAILED(hr)) ResourceFailed("vertex buffer", hr, length, 1, fvf, pool, usage);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreateIndexBuffer(IDirect3DDevice9* device, UINT length, DWORD usage, DWORD format, D3DPOOL pool, void** out, HANDLE* shared) {
    const HRESULT hr = realCreateIndexBuffer(device, length, usage, format, pool, out, shared);
    if(FAILED(hr)) ResourceFailed("index buffer", hr, length, 1, format, pool, usage);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreateRenderTarget(IDirect3DDevice9* device, UINT w, UINT h, D3DFORMAT format, D3DMULTISAMPLE_TYPE ms, DWORD quality,
                                                 BOOL lockable, IDirect3DSurface9** out, HANDLE* shared) {
    const HRESULT hr = realCreateRenderTarget(device, w, h, format, ms, quality, lockable, out, shared);
    if(FAILED(hr)) ResourceFailed("render target", hr, w, h, format, ms, quality);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreateDepthStencil(IDirect3DDevice9* device, UINT w, UINT h, D3DFORMAT format, D3DMULTISAMPLE_TYPE ms, DWORD quality,
                                                 BOOL discard, IDirect3DSurface9** out, HANDLE* shared) {
    const HRESULT hr = realCreateDepthStencil(device, w, h, format, ms, quality, discard, out, shared);
    if(FAILED(hr)) ResourceFailed("depth surface", hr, w, h, format, ms, quality);
    return hr;
}

// D3D9On12 refuses some system-memory plain surfaces that Windows' own D3D9 makes (A4R4G4B4, found in
// rFactor 1): a one-level system-memory texture of the same size and format stands in, whose level 0
// is the same CPU-side surface for LockRect and UpdateSurface and keeps the texture alive.
using CreateOffscreenFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DPOOL, IDirect3DSurface9**, HANDLE*);
CreateOffscreenFn realCreateOffscreen{};
HRESULT STDMETHODCALLTYPE HookCreateOffscreen(IDirect3DDevice9* device, UINT w, UINT h, D3DFORMAT format, D3DPOOL pool,
                                              IDirect3DSurface9** out, HANDLE* shared) {
    const HRESULT hr = realCreateOffscreen(device, w, h, format, pool, out, shared);
    if(SUCCEEDED(hr)) return hr;
    if(GetConfig().on12 && out && !shared && pool == D3DPOOL_SYSTEMMEM && realCreateTexture) {
        IDirect3DTexture9* texture = nullptr;
        if(SUCCEEDED(realCreateTexture(device, w, h, 1, 0, format, pool, &texture, nullptr))) {
            const HRESULT level = texture->GetSurfaceLevel(0, out);
            texture->Release(); // the level surface holds the texture
            if(SUCCEEDED(level)) {
                static volatile LONG told = 0;
                if(InterlockedIncrement(&told) <= 3)
                    Log("D3D9On12 refused a system-memory surface %ux%u format %lu (%08lx): a texture level stands in", w, h,
                        static_cast<unsigned long>(format), static_cast<unsigned long>(hr));
                return D3D_OK;
            }
        }
    }
    ResourceFailed("plain surface", hr, w, h, format, pool, 0);
    return hr;
}

void HookDevice(IDirect3DDevice9* device) {
    static bool done = false;
    if(done) return;
    done = true;
    QueryPerformanceFrequency(&frequency);
    const bool reset = Hook(Slot<void*>(device, grid1vr_slot_dev_Reset), reinterpret_cast<void*>(&HookReset),
                            reinterpret_cast<void**>(&realReset), "Reset");
    const bool present = Hook(Slot<void*>(device, grid1vr_slot_dev_Present), reinterpret_cast<void*>(&HookPresent),
                              reinterpret_cast<void**>(&realPresent), "Present");
    const bool resources =
        Hook(Slot<void*>(device, grid1vr_slot_dev_CreateTexture), reinterpret_cast<void*>(&HookCreateTexture), reinterpret_cast<void**>(&realCreateTexture), "CreateTexture") &
        Hook(Slot<void*>(device, grid1vr_slot_dev_CreateVertexBuffer), reinterpret_cast<void*>(&HookCreateVertexBuffer), reinterpret_cast<void**>(&realCreateVertexBuffer), "CreateVertexBuffer") &
        Hook(Slot<void*>(device, grid1vr_slot_dev_CreateIndexBuffer), reinterpret_cast<void*>(&HookCreateIndexBuffer), reinterpret_cast<void**>(&realCreateIndexBuffer), "CreateIndexBuffer") &
        Hook(Slot<void*>(device, grid1vr_slot_dev_CreateRenderTarget), reinterpret_cast<void*>(&HookCreateRenderTarget), reinterpret_cast<void**>(&realCreateRenderTarget), "CreateRenderTarget") &
        Hook(Slot<void*>(device, grid1vr_slot_dev_CreateDepthStencilSurface), reinterpret_cast<void*>(&HookCreateDepthStencil), reinterpret_cast<void**>(&realCreateDepthStencil), "CreateDepthStencilSurface") &
        Hook(Slot<void*>(device, grid1vr_slot_dev_CreateOffscreenPlainSurface), reinterpret_cast<void*>(&HookCreateOffscreen), reinterpret_cast<void**>(&realCreateOffscreen), "CreateOffscreenPlainSurface");
    const bool applied = ApplyHooks();
    Log("device hooks: Reset %d, Present %d, resource checks %d, applied %d", reset, present, resources, applied);
}

HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD behavior,
                                           D3DPRESENT_PARAMETERS* p, IDirect3DDevice9** out) {
    D3DADAPTER_IDENTIFIER9 id{};
    d3d->GetAdapterIdentifier(adapter, 0, &id);
    Log("CreateDevice adapter %u '%s' type %d focus %p behavior %08lx", adapter, id.Description, type,
        static_cast<void*>(focus), behavior);
    LogPresentParameters("CreateDevice request", p);
    const HRESULT hr = realCreateDevice(d3d, adapter, type, focus, behavior, p, out);
    if(SUCCEEDED(hr)) window_present::SetWindow(p && p->hDeviceWindow ? p->hDeviceWindow : focus);
    InterlockedIncrement(&GetCounters().deviceCreates);
    Log("CreateDevice -> %08lx device %p", hr, out ? static_cast<void*>(*out) : nullptr);
    if(SUCCEEDED(hr) && out && *out) {
        IUnknown* on12 = nullptr;
        if(SUCCEEDED((*out)->QueryInterface(IID_IDirect3DDevice9On12, reinterpret_cast<void**>(&on12)))) {
            InterlockedExchange(&GetCounters().on12Active, 1);
            Log("device is D3D9On12");
            on12->Release();
        } else if(on12Requested) {
            Log("device is NOT D3D9On12 although it was requested");
        }
        gameDevice = *out;
        HookDevice(*out);
        eye_shaders::HookDevice(*out);
#ifdef GRID1VR_TEST_HOOKS
        probe::HookDevice(*out);
#endif
    }
    LogFlush();
    return hr;
}

// Display modes. DiRT 1, on the same engine, writes every mode it is offered, each refresh rate as its
// own element, into hardware_settings_info.xml through a fixed-size XML node pool, and crashes at
// startup when a modern display offers hundreds. GRID writes the same file, so it is offered each size
// once, at 60 Hz when the display has it (else its first rate).
using ModeCountFn = UINT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DFORMAT);
using EnumModesFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DFORMAT, UINT, D3DDISPLAYMODE*);
ModeCountFn realGetAdapterModeCount{};
EnumModesFn realEnumAdapterModes{};

struct ModeList {
    UINT adapter;
    D3DFORMAT format;
    UINT count;
    D3DDISPLAYMODE modes[96];
};
std::mutex modeLock;
ModeList modeLists[8];
unsigned modeListCount = 0;

const ModeList* Modes(IDirect3D9* d3d, UINT adapter, D3DFORMAT format) {
    std::lock_guard guard(modeLock);
    for(unsigned i = 0; i < modeListCount; ++i)
        if(modeLists[i].adapter == adapter && modeLists[i].format == format) return &modeLists[i];
    if(modeListCount == std::size(modeLists)) return nullptr;
    ModeList& list = modeLists[modeListCount];
    list = {adapter, format, 0, {}};
    const UINT all = realGetAdapterModeCount(d3d, adapter, format);
    for(UINT i = 0; i < all; ++i) {
        D3DDISPLAYMODE mode{};
        if(FAILED(realEnumAdapterModes(d3d, adapter, format, i, &mode))) continue;
        UINT slot = 0;
        while(slot < list.count && (list.modes[slot].Width != mode.Width || list.modes[slot].Height != mode.Height)) ++slot;
        if(slot == list.count) {
            if(list.count == std::size(list.modes)) continue;
            list.modes[list.count++] = mode;
        } else if(mode.RefreshRate == 60) {
            list.modes[slot] = mode;
        }
    }
    // Some desktops list no modes at all (a Remote Desktop session, a display that is off): the
    // desktop's current mode is offered then.
    if(all == 0) {
        D3DDISPLAYMODE current{};
        if(SUCCEEDED(d3d->GetAdapterDisplayMode(adapter, &current)) && current.Width && current.Height) {
            current.Format = format;
            if(!current.RefreshRate) current.RefreshRate = 60;
            list.modes[list.count++] = current;
            Log("display modes: none listed; offering the desktop's %ux%u", current.Width, current.Height);
        }
    }
    // In stereo the game can render at the headset's eye size: offered as one more size.
    UINT eyeWidth = 0, eyeHeight = 0;
    const Config& config = GetConfig();
    if(config.vr && config.stereo && list.count && list.count < std::size(list.modes) && vr::EyeSize(eyeWidth, eyeHeight)) {
        UINT slot = 0;
        while(slot < list.count && (list.modes[slot].Width != eyeWidth || list.modes[slot].Height != eyeHeight)) ++slot;
        if(slot == list.count) {
            list.modes[list.count] = list.modes[0];
            list.modes[list.count].Width = eyeWidth;
            list.modes[list.count].Height = eyeHeight;
            list.modes[list.count].RefreshRate = 60;
            ++list.count;
            Log("display modes: added the headset eye size %ux%u", eyeWidth, eyeHeight);
        }
    }
    ++modeListCount;
    Log("display modes, adapter %u format %d: %u offered to the game of %u", adapter, format, list.count, all);
    return &list;
}

UINT STDMETHODCALLTYPE HookGetAdapterModeCount(IDirect3D9* d3d, UINT adapter, D3DFORMAT format) {
    const ModeList* list = Modes(d3d, adapter, format);
    return list ? list->count : realGetAdapterModeCount(d3d, adapter, format);
}

HRESULT STDMETHODCALLTYPE HookEnumAdapterModes(IDirect3D9* d3d, UINT adapter, D3DFORMAT format, UINT index, D3DDISPLAYMODE* mode) {
    const ModeList* list = Modes(d3d, adapter, format);
    if(!list) return realEnumAdapterModes(d3d, adapter, format, index, mode);
    if(!mode || index >= list->count) return D3DERR_INVALIDCALL;
    *mode = list->modes[index];
    return D3D_OK;
}

// The engine also checks a size it is offered against Windows' display settings (it walks
// EnumDisplaySettingsA for width, height, 32 bits and the rate) before it lists it or accepts it
// from hardware_settings_config.xml. The headset eye size is appended after Windows' last mode.
using EnumDisplaySettingsFn = BOOL(WINAPI*)(LPCSTR, DWORD, DEVMODEA*);
EnumDisplaySettingsFn realEnumDisplaySettingsA{};
long eyeModeIndex = -1; // the index the eye mode is reported at (the first one Windows has no mode for)

BOOL WINAPI HookEnumDisplaySettingsA(LPCSTR device, DWORD index, DEVMODEA* mode) {
    const BOOL found = realEnumDisplaySettingsA(device, index, mode);
    if(found || !mode || index >= 0x10000) return found; // ENUM_CURRENT/REGISTRY_SETTINGS are large
    UINT width = 0, height = 0;
    const Config& config = GetConfig();
    if(!config.vr || !config.stereo || !vr::EyeSize(width, height)) return found;
    long expected = InterlockedCompareExchange(&eyeModeIndex, long(index), -1);
    if(expected != -1 && expected != long(index)) return found;
    if(!realEnumDisplaySettingsA(device, ENUM_CURRENT_SETTINGS, mode)) return found;
    mode->dmPelsWidth = width;
    mode->dmPelsHeight = height;
    mode->dmBitsPerPel = 32;
    mode->dmDisplayFrequency = 60;
    mode->dmFields |= DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    static bool logged = false;
    if(!logged) {
        logged = true;
        Log("display settings: the headset eye size %ux%u reported as Windows mode %lu", width, height, index);
    }
    return TRUE;
}

} // namespace

IDirect3DDevice9* ObservedDevice() noexcept { return gameDevice; }

IDirect3D9* ObserveDirect3D(IDirect3D9* d3d, bool on12) noexcept {
    InterlockedIncrement(&GetCounters().direct3dCreates);
    if(on12) on12Requested = true;
    if(!d3d) return d3d;
    static bool hooked = false;
    if(!hooked) {
        hooked = true;
        Hook(Slot<void*>(d3d, grid1vr_slot_d3d9_CreateDevice), reinterpret_cast<void*>(&HookCreateDevice),
             reinterpret_cast<void**>(&realCreateDevice), "IDirect3D9::CreateDevice");
        if(GetHost().isGame) {
            Hook(Slot<void*>(d3d, grid1vr_slot_d3d9_GetAdapterModeCount), reinterpret_cast<void*>(&HookGetAdapterModeCount),
                 reinterpret_cast<void**>(&realGetAdapterModeCount), "IDirect3D9::GetAdapterModeCount");
            Hook(Slot<void*>(d3d, grid1vr_slot_d3d9_EnumAdapterModes), reinterpret_cast<void*>(&HookEnumAdapterModes),
                 reinterpret_cast<void**>(&realEnumAdapterModes), "IDirect3D9::EnumAdapterModes");
            if(HMODULE user32 = GetModuleHandleW(L"user32.dll"))
                Hook(reinterpret_cast<void*>(GetProcAddress(user32, "EnumDisplaySettingsA")),
                     reinterpret_cast<void*>(&HookEnumDisplaySettingsA), reinterpret_cast<void**>(&realEnumDisplaySettingsA),
                     "EnumDisplaySettingsA");
        }
        ApplyHooks();
    }
    return d3d;
}

} // namespace grid1vr
