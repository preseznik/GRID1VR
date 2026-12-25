#include <cstdio>
#include "common.h"
#include "display_modes.h"
#include "vr_screen.h"
#include "stereo.h"
#include "code_check.h"
#include "diagnostics.h"
#include "exposure.h"
#include "eye_shaders.h"
#include "game_window.h"
#include "graphics_memory.h"
#include "cockpit_panels.h"
#include "hud_blend.h"
#include "memory_watch.h"
#include "mirror_picture.h"
#include "quit_watch.h"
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
#include <intrin.h>
#include <iterator>
#include <mutex>

extern "C" {
extern const unsigned grid1vr_slot_d3d9_CreateDevice, grid1vr_slot_dev_Reset, grid1vr_slot_dev_Present,
    grid1vr_slot_dev_CreateTexture, grid1vr_slot_dev_CreateVertexBuffer, grid1vr_slot_dev_CreateIndexBuffer,
    grid1vr_slot_dev_CreateRenderTarget, grid1vr_slot_dev_CreateDepthStencilSurface,
    grid1vr_slot_dev_CreateOffscreenPlainSurface;
}

// The game's Direct3D 9 device: CreateDevice, Reset and Present are hooked through their vtable
// slots (vtable_slots.c). Present drives the VR frame loop; Reset releases what the VR module
// owns in D3DPOOL_DEFAULT.
namespace grid1vr::crash_watch { bool Crashed() noexcept; }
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

// All that is queued so far, at once: for each time MinHook stops every thread of GRID and waits for it, also for those
// that the graphics driver keeps in the background. On a busy PC that alone takes seconds, and one by one the first
// picture took more than a minute.
void ApplyHooks(const char* what) {
    const ULONGLONG begun = GetTickCount64();
    const MH_STATUS status = MH_ApplyQueued();
    Log("%s: %s after %llu ms", what, status == MH_OK ? "followed" : MH_StatusToString(status), GetTickCount64() - begun);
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

// GRID's picture is gone for good. Its end of a frame (0xA9DC70) takes a Present that fails for a lost device,
// asks for a Reset and makes its render targets again, whatever came of that: in VR in every frame from then
// on, until its address space is full. So it is told that all is well, draws nothing any more, and closes.
std::atomic<bool> gone{false};

void Gone(HRESULT state) {
    if(gone.exchange(true)) return;
    char why[100];
    sprintf_s(why, state == D3D_OK ? "it asks for a Reset again and again" : "its Direct3D device is lost (%08lx)", state);
    game_window::End(why);
}

#ifdef GRID1VR_TEST_HOOKS
std::atomic<bool> testLost{false};
using CooperativeFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
CooperativeFn realCooperative{};
HRESULT STDMETHODCALLTYPE HookCooperative(IDirect3DDevice9* device) {
    return testLost ? D3DERR_DEVICENOTRESET : realCooperative(device);
}
#endif

HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* p) {
    if(gone) return D3D_OK;
    LogPresentParameters("Reset request", p);
    if(graphics_memory::Now().textures) {
        // A Reset takes everything off the card, and GRID counts on its textures to come back by themselves, which
        // they do not in VR. Its picture keeps one size there: while all is well, the same again needs no Reset.
        // With the device lost nothing brings the picture back; desktop_change.cpp keeps the usual cause from it.
        const HRESULT state = device->TestCooperativeLevel();
        IDirect3DSurface9* back = nullptr;
        D3DSURFACE_DESC now{};
        if(SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) {
            back->GetDesc(&now);
            back->Release();
        }
        // One after another picture, and again: GRID has lost its own, whatever the device says. A player who changes
        // V-Sync asks for one now and then.
        static LONG last = -10, inARow = 0;
        const LONG picture = GetCounters().presents;
        const bool same = p && p->BackBufferWidth == now.Width && p->BackBufferHeight == now.Height;
        inARow = picture - last <= 2 ? inARow + 1 : 0;
        last = picture;
        if(state != D3D_OK || same && inARow >= 3) {
            Gone(state);
            return D3D_OK;
        }
        if(same) {
            Log("Reset: left out, the picture stays as it is");
            return D3D_OK;
        }
    }
    vr::OnReset();
    stereo::OnReset();
    window_present::OnReset();
    const HRESULT hr = realReset(device, p);
    if(SUCCEEDED(hr) && p) game_window::Set(p->hDeviceWindow, p->Windowed);
    if(SUCCEEDED(hr)) hud_blend::Forget();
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
    // Copied while the thread stands still, looked up once it runs again: the lookup takes locks the thread may hold.
    static uintptr_t stack[0x4000];
    size_t words = 0;
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, threadId);
    if(!thread) return;
    if(SuspendThread(thread) == DWORD(-1)) { CloseHandle(thread); return; }
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    MEMORY_BASIC_INFORMATION region{};
    if(GetThreadContext(thread, &context) && VirtualQuery(reinterpret_cast<void*>(context.Esp), &region, sizeof region)) {
        const uintptr_t end = reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize;
        words = (std::min)(size_t(end - context.Esp) / sizeof *stack, std::size(stack));
        memcpy(stack, reinterpret_cast<const void*>(context.Esp), words * sizeof *stack);
    }
    ResumeThread(thread);
    CloseHandle(thread);

    char text[4000]{};
    int used = 0;
    HMODULE self{};
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&LogThreadStack), &self);
    auto describe = [&](uintptr_t address) {
        HMODULE module{};
        char name[MAX_PATH]{};
        if(!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(address), &module) ||
           !GetModuleFileNameA(module, name, MAX_PATH))
            return false;
        const char* base = strrchr(name, '\\');
        used += sprintf_s(text + used, sizeof text - used, " %s+%X", module == self ? "proxy" : (base ? base + 1 : name),
                          unsigned(address - reinterpret_cast<uintptr_t>(module)));
        return true;
    };
    if(words) describe(context.Eip);
    int found = 0;
    for(size_t i = 0; i < words && found < 110 && used < int(sizeof text) - 80; ++i) {
        const uintptr_t value = stack[i];
        MEMORY_BASIC_INFORMATION target{};
        if(value < 0x10000 || !VirtualQuery(reinterpret_cast<void*>(value), &target, sizeof target) ||
           !(target.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE | PAGE_EXECUTE_READWRITE)))
            continue;
        if(describe(value)) ++found;
    }
    Log("%s: thread %lu at%s", why, threadId, text);
}

DWORD WINAPI StallWatch(void*) {
    bool reported = false;
    ULONGLONG stalledSince = 0;
    for(unsigned round = 0;; ++round) {
        Sleep(500);
        if(crash_watch::Crashed()) return 0; // its report ends the log: Windows may take seconds to close GRID
        memory_watch::Poll();
        quit_watch::Poll();
        diagnostics::Poll();
        if(round % 120 == 0) code_check::Compare("while GRID runs");
        const ULONGLONG last = lastPresentTick;
        if(!last) continue;
#ifdef GRID1VR_TEST_HOOKS
        static bool asked = false; // as GRID ends, its window is asked as GRID's own look through the windows does (quit_watch.h)
        if(!asked && quit_watch::Ending() && GetTickCount64() - last > 300) {
            asked = true;
            char title[64]{};
            DWORD_PTR length = 0;
            const ULONGLONG before = GetTickCount64();
            const LRESULT answered = SendMessageTimeoutA(game_window::Get(), WM_GETTEXT, sizeof title, reinterpret_cast<LPARAM>(title), SMTO_NORMAL, 2000, &length);
            Log("GRID ends: asked for its title, its window says \"%s\" %s %llu ms", title, answered ? "after" : "(no answer) in", GetTickCount64() - before);
        }
#endif
        const bool stalled = GetTickCount64() - last > 4000;
        if(stalled && !reported && !quit_watch::Ending()) { // no pictures while GRID ends: as it should be
            char why[80];
            sprintf_s(why, "stall: no Present for %llu ms (phase %ld)", GetTickCount64() - last, presentPhase);
            LogThreadStack(presentThreadId, why);
            LogFlush(); // should GRID be ended from outside now
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            THREADENTRY32 entry{sizeof entry};
            for(BOOL more = Thread32First(snapshot, &entry); more && lastPresentTick == last; more = Thread32Next(snapshot, &entry))
                if(entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != presentThreadId &&
                   entry.th32ThreadID != GetCurrentThreadId())
                    LogThreadStack(entry.th32ThreadID, "stall: other thread");
            CloseHandle(snapshot);
            LogFlush();
            reported = true;
            stalledSince = last;
        } else if(!stalled && reported) {
            reported = false;
            Log("stall: over; pictures again after %.1f s", double(last - stalledSince) / 1000);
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
    if(gone) { // it closes, without one more picture
        vr::Shutdown();
        Sleep(10);
        lastPresentTick = GetTickCount64();
        return D3D_OK;
    }
    presentPhase = 1;
#ifdef GRID1VR_TEST_HOOKS
    if(testLost) return D3DERR_DRIVERINTERNALERROR;
    crash_watch::TestTick();
    probe::OnPresent(device);
    call_watch::OnPresent();
#endif
#ifdef GRID1VR_TEST_HOOKS
    TestFlatShot(device);
#endif
    vr::OnPresent(device);
    presentPhase = 2;
    perf::OnFrameEnd(device);
    const HRESULT hr = !a && !b && !w && !r && window_present::Present(device) ? D3D_OK : realPresent(device, a, b, w, r);
    static HRESULT failed = D3D_OK;
    if(FAILED(hr) && hr != failed) Log("Present -> %08lx, the device says %08lx", failed = hr, device->TestCooperativeLevel());
    perf::OnFrameStart(device);
    presentPhase = 0;
    lastPresentTick = GetTickCount64();
    const LONG presents = InterlockedIncrement(&GetCounters().presents);
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if(lastPresent.QuadPart) {
        const double interval = 1000.0 * double(now.QuadPart - lastPresent.QuadPart) / double(frequency.QuadPart);
        diagnostics::OnPicture(interval);
        intervalSum += interval;
        intervalWorst = (std::max)(intervalWorst, interval);
        ++intervalCount;
    }
    lastPresent = now;
    if(presents == 1) {
        Log("first Present -> %08lx", hr);
        memory_watch::Note("GRID's first picture");
    }
    if(intervalCount == 600) {
        Log("frames %ld: average %.2f ms, worst %.2f ms", presents, intervalSum / intervalCount, intervalWorst);
        intervalSum = intervalWorst = 0;
        intervalCount = 0;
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
    if(graphics_memory::CreateTexture(_ReturnAddress(), device, w, h, levels, usage, format, pool, out, shared)) return D3D_OK;
    UINT givenLevels = levels;
    DWORD givenUsage = usage;
    mirror_picture::Create(w, h, givenLevels, givenUsage);
    HRESULT hr = realCreateTexture(device, w, h, givenLevels, givenUsage, format, pool, out, shared);
    if(FAILED(hr) && givenUsage != usage) hr = realCreateTexture(device, w, h, givenLevels = levels, givenUsage = usage, format, pool, out, shared);
    if(FAILED(hr)) ResourceFailed("texture", hr, w, h, format, pool, usage);
    else if(usage & D3DUSAGE_RENDERTARGET && out) mirror_picture::Created(*out, w, h, givenLevels, givenUsage, _AddressOfReturnAddress());
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreateVertexBuffer(IDirect3DDevice9* device, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, void** out, HANDLE* shared) {
    pool = graphics_memory::BufferPool(_ReturnAddress(), length, usage, pool);
    const HRESULT hr = realCreateVertexBuffer(device, length, usage, fvf, pool, out, shared);
    if(FAILED(hr)) ResourceFailed("vertex buffer", hr, length, 1, fvf, pool, usage);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreateIndexBuffer(IDirect3DDevice9* device, UINT length, DWORD usage, DWORD format, D3DPOOL pool, void** out, HANDLE* shared) {
    pool = graphics_memory::BufferPool(_ReturnAddress(), length, usage, pool);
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
#ifdef GRID1VR_TEST_HOOKS
    Hook(Slot<void*>(device, 3), reinterpret_cast<void*>(&HookCooperative), reinterpret_cast<void**>(&realCooperative), "TestCooperativeLevel");
#endif
    Log("device hooks: Reset %d, Present %d, resource checks %d", reset, present, resources);
    bool cardOnly = GetConfig().vr && resources;
#ifdef GRID1VR_TEST_HOOKS
    wchar_t off[4]{}; // GRID1VR_TEST_MANAGED=1: as GRID asks, to compare
    if(GetEnvironmentVariableW(L"GRID1VR_TEST_MANAGED", off, 4) && off[0] == L'1') cardOnly = false;
#endif
    if(cardOnly) graphics_memory::Start(device, realCreateTexture);
}

HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD behavior,
                                           D3DPRESENT_PARAMETERS* p, IDirect3DDevice9** out) {
    D3DADAPTER_IDENTIFIER9 id{};
    d3d->GetAdapterIdentifier(adapter, 0, &id);
    Log("CreateDevice adapter %u '%s' type %d focus %p behavior %08lx", adapter, id.Description, type,
        static_cast<void*>(focus), behavior);
    LogPresentParameters("CreateDevice request", p);
    const HRESULT hr = realCreateDevice(d3d, adapter, type, focus, behavior, p, out);
    if(SUCCEEDED(hr)) {
        const HWND window = p && p->hDeviceWindow ? p->hDeviceWindow : focus;
        game_window::Set(window, p && p->Windowed);
    }
    InterlockedIncrement(&GetCounters().deviceCreates);
    Log("CreateDevice -> %08lx device %p", hr, out ? static_cast<void*>(*out) : nullptr);
    memory_watch::Step("GRID has its graphics device");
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
        hud_blend::HookDevice(*out);
        mirror_picture::HookDevice(*out);
        cockpit_panels::HookDevice(*out);
        exposure::HookDevice(*out);
#ifdef GRID1VR_TEST_HOOKS
        probe::HookDevice(*out);
#endif
        ApplyHooks("Direct3D's device");
    }
    LogFlush();
    return hr;
}

} // namespace

#ifdef GRID1VR_TEST_HOOKS
void TestLost() noexcept { testLost = true; }
#endif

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
        if(GetHost().isGame) display_modes::Install(d3d);
        ApplyHooks("Direct3D");
    }
    return d3d;
}

} // namespace grid1vr
