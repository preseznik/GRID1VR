#include "window_present.h"
#include "common.h"
#include "d3d9_queue.h"
#include "game_window.h"
#include "race_pause.h"
#include "vr_screen.h"
#include "window_fit.h"
#include <d3d9on12.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include <algorithm>
#include <vector>

namespace grid1vr::window_present {
namespace {
using Microsoft::WRL::ComPtr;
using Handle = Microsoft::WRL::Wrappers::HandleT<Microsoft::WRL::Wrappers::HandleTraits::HANDLENullTraits>;
// Part of a picture, made smaller: each pixel is the mean of the 2 x 4 places it covers (c0: from one to the
// next). The race HUD's colours are already multiplied by how much they cover (hud_blend.h).
constexpr char kShrink[] = R"(
sampler2D picture : register(s0);
float4 next : register(c0);
float4 sum(float2 at, uniform bool over) {
    float4 total = 0;
    for(int i = 0; i < 8; ++i) {
        float4 c = tex2D(picture, at + (float2(i % 2, i / 2) - float2(0.5, 1.5)) * next.xy);
        total += float4(c.rgb, over ? c.a : 1);
    }
    return total / 8;
}
float4 whole(float2 at : TEXCOORD0) : COLOR { return sum(at, false); }
float4 over(float2 at : TEXCOORD0) : COLOR { return sum(at, true); }
)";

// The size GRID's window has inside; 0 while it is minimised.
SIZE Inside() {
    RECT inside{};
    return GetClientRect(game_window::Get(), &inside) ? SIZE{inside.right, inside.bottom} : SIZE{};
}

struct Output {
    // One on the monitor, one that waits for its next refresh, one to draw into.
    static constexpr UINT kBuffers = 3;
    ComPtr<IDirect3DDevice9On12> interop;
    ComPtr<IDirect3DTexture9> image;
    ComPtr<IDirect3DTexture9> plain;   // GRID's own picture without antialiasing, while the headset shows none
    ULONGLONG plainAt{};
    ComPtr<IDirect3DTexture9> sign;    // that of a race that waits for the headset
    unsigned signVersion{~0u};
    ComPtr<IDirect3DSurface9> surface;
    ComPtr<IDirect3DPixelShader9> whole, over;
    ComPtr<IDirect3DStateBlock9> state;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<IDXGISwapChain3> swap;
    Handle room{nullptr};              // signalled while the window can take a picture
    ComPtr<ID3D12Device> gpu;
    ComPtr<IDXGIAdapter3> adapter;
    ULONGLONG memoryTick{};
    UINT64 memoryPeak{};
    struct Buffer {
        ComPtr<ID3D12Resource> target;
        ComPtr<ID3D12CommandAllocator> commands;
        UINT64 done{};
    } buffers[kBuffers];
    UINT64 serial{};
    UINT width{}, height{};             // the back buffer's
    UINT outWidth{}, outHeight{};       // the window's image
    SIZE window{};                      // the window it was made for; 0: GRID's own picture, at its own size
    ULONGLONG started{};
    bool dark{};                        // "nothing" of the race: the window is black already
    bool failed{};

    struct Error {
        HRESULT hr;
        const char* step;
    };
    static void Check(HRESULT hr, const char* step) {
        if(FAILED(hr)) throw Error{hr, step};
    }

    // The monitor's copy need not be eye-sized (2334x2466 at 150% on a Quest): at most 1280 pixels
    // on its longer side, which spares about 50 MB of video memory there.
    static constexpr UINT kMaxSide = 1280;

    // In VR the pictures are cut and shrunk to the window; without it GRID's own goes there as it is.
    void Start(IDirect3DDevice9* device, const D3DSURFACE_DESC& d, SIZE inside) {
        window = inside;
        started = GetTickCount64();
        const LONG longer = (std::max)(inside.cx, inside.cy), side = (std::min)(longer, LONG(kMaxSide));
        outWidth = longer ? UINT((std::max)(1, MulDiv(inside.cx, side, longer))) : d.Width;
        outHeight = longer ? UINT((std::max)(1, MulDiv(inside.cy, side, longer))) : d.Height;
        Check(device->QueryInterface(IID_PPV_ARGS(&interop)), "D3D9On12");
        Check(interop->GetD3D12Device(IID_PPV_ARGS(&gpu)), "D3D12");
        Check(device->CreateTexture(outWidth, outHeight, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &image, nullptr),
              "resolve texture");
        Check(image->GetSurfaceLevel(0, &surface), "resolve surface");
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        Check(gpu->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)), "queue");
        Check(gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");
        ComPtr<IDXGIFactory4> factory;
        Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "factory");
        if(FAILED(factory->EnumAdapterByLuid(gpu->GetAdapterLuid(), IID_PPV_ARGS(&adapter)))) adapter.Reset();
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = outWidth;
        desc.Height = outHeight;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = kBuffers;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        ComPtr<IDXGISwapChain1> chain;
        Check(factory->CreateSwapChainForHwnd(queue.Get(), game_window::Get(), &desc, nullptr, nullptr, &chain), "window swap chain");
        factory->MakeWindowAssociation(game_window::Get(), DXGI_MWA_NO_ALT_ENTER);
        Check(chain.As(&swap), "swap chain");
        Check(swap->SetMaximumFrameLatency(1), "one picture at a time");
        room.Attach(swap->GetFrameLatencyWaitableObject());
        for(UINT i = 0; i < kBuffers; ++i) {
            Check(swap->GetBuffer(i, IID_PPV_ARGS(&buffers[i].target)), "target");
            Check(gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&buffers[i].commands)), "allocator");
        }
        Check(gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, buffers[0].commands.Get(), nullptr, IID_PPV_ARGS(&list)),
              "commands");
        Check(list->Close(), "initial close");
        width = d.Width;
        height = d.Height;
        Log("window: the game window through DXGI, %ux%u (the game's %ux%u)", outWidth, outHeight, d.Width, d.Height);
        LogMemory("at the start");
    }

    // The graphics card's own memory as Windows counts it for GRID: what it uses and its budget.
    // Past the budget Windows moves memory out to system RAM; on a small card the driver may then
    // stop the GPU (device removed).
    void LogMemory(const char* when) {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if(!adapter || FAILED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) return;
        memoryPeak = (std::max)(memoryPeak, info.CurrentUsage);
        Log("video memory %s: GRID uses %llu MB of its %llu MB budget (most so far %llu MB)", when, info.CurrentUsage >> 20, info.Budget >> 20,
            memoryPeak >> 20);
    }

    // One of VR's pictures into the window's; `lying` over what is there, or in its place.
    void Put(IDirect3DDevice9* device, IDirect3DTexture9* from, const window_fit::Fit& fit, bool lying = false) {
        for(int i = 0; i < 2 && !(lying ? over : whole); ++i) {
            ComPtr<ID3DBlob> code;
            Check(D3DCompile(kShrink, sizeof kShrink - 1, "grid1vr_window", nullptr, nullptr, i ? "over" : "whole", "ps_2_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, nullptr),
                  "shader");
            Check(device->CreatePixelShader(static_cast<const DWORD*>(code->GetBufferPointer()), i ? &over : &whole), "make shader");
        }
        D3DSURFACE_DESC size{};
        Check(from->GetLevelDesc(0, &size), "picture");
        const RECT &a = fit.source, &b = fit.target;
        const float u0 = float(a.left) / size.Width, u1 = float(a.right) / size.Width, v0 = float(a.top) / size.Height, v1 = float(a.bottom) / size.Height;
        const float x0 = b.left - 0.5f, x1 = b.right - 0.5f, y0 = b.top - 0.5f, y1 = b.bottom - 0.5f;
        const struct { float x, y, z, rhw, u, v; } corners[] = {{x0, y0, 0, 1, u0, v0}, {x1, y0, 0, 1, u1, v0}, {x0, y1, 0, 1, u0, v1}, {x1, y1, 0, 1, u1, v1}};
        const float next[4] = {(u1 - u0) / (std::max)(1L, b.right - b.left) / 2, (v1 - v0) / (std::max)(1L, b.bottom - b.top) / 4};
        device->SetTexture(0, from);
        device->SetPixelShader(lying ? over.Get() : whole.Get());
        device->SetPixelShaderConstantF(0, next, 1);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, lying);
        Check(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, corners, sizeof corners[0]), "draw");
    }

    // GRID's own picture without antialiasing, which cannot be shrunk in one step otherwise. Null if it cannot be made.
    IDirect3DTexture9* Own(IDirect3DDevice9* device, IDirect3DSurface9* back, const D3DSURFACE_DESC& d) {
        ComPtr<IDirect3DSurface9> into;
        HRESULT hr = plain ? D3D_OK : device->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET, d.Format, D3DPOOL_DEFAULT, &plain, nullptr);
        if(SUCCEEDED(hr)) hr = plain->GetSurfaceLevel(0, &into);
        if(SUCCEEDED(hr)) hr = device->StretchRect(back, nullptr, into.Get(), nullptr, D3DTEXF_NONE);
        static bool told = false;
        if(FAILED(hr) && !told) Log("window: no picture of GRID's own (%08lx); it keeps the last one while the headset shows none", hr);
        told |= FAILED(hr);
        plainAt = GetTickCount64();
        return SUCCEEDED(hr) ? plain.Get() : nullptr;
    }

    // In the middle, as wide as half the window. After VR the image has another shape than the window it is stretched to.
    void PutSign(IDirect3DDevice9* device, const panel::Sign& says) {
        if(!sign) Check(device->CreateTexture(panel::kSignWidth, panel::kSignHeight, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sign, nullptr), "sign");
        if(signVersion != says.Version()) {
            constexpr size_t kRow = panel::kSignWidth * 4;
            std::vector<BYTE> pixels(kRow * panel::kSignHeight);
            panel::Paint(says, pixels.data());
            D3DLOCKED_RECT to{};
            Check(sign->LockRect(0, &to, nullptr, D3DLOCK_DISCARD), "lock sign");
            for(UINT y = 0; y < panel::kSignHeight; ++y) memcpy(static_cast<BYTE*>(to.pBits) + y * to.Pitch, pixels.data() + y * kRow, kRow);
            sign->UnlockRect(0);
            signVersion = says.Version();
        }
        const SIZE inside = Inside();
        if(!inside.cx || !inside.cy) return;
        const double across = (std::min)((std::max)(inside.cx * 0.5, 480.0), inside.cx * 0.9), down = across * panel::kSignHeight / panel::kSignWidth;
        const LONG w = LONG(across * outWidth / inside.cx), h = LONG(down * outHeight / inside.cy);
        const LONG x = (LONG(outWidth) - w) / 2, y = (LONG(outHeight) - h) / 2;
        Put(device, sign.Get(), {{0, 0, LONG(panel::kSignWidth), LONG(panel::kSignHeight)}, {x, y, x + w, y + h}}, true);
    }

    // What the player wants to see of the race. Where that is nothing, still the left eye of the menus.
    static unsigned Mode(const vr::Shown& shown) {
        const unsigned mode = GetConfig().mirror;
        return shown.menus && mode > 2 ? 1 : mode;
    }

    // The window's picture of this frame, from what VR shows (or `own`). GRID's device is left as it was.
    void Compose(IDirect3DDevice9* device, const vr::Shown& shown, bool own, const panel::Sign& says) {
        ComPtr<IDirect3DSurface9> target, depth;
        D3DVIEWPORT9 view{};
        Check(device->GetRenderTarget(0, &target), "get target");
        device->GetDepthStencilSurface(&depth);
        Check(device->GetViewport(&view), "get viewport");
        if(!state) Check(device->CreateStateBlock(D3DSBT_ALL, &state), "state block");
        Check(state->Capture(), "keep state");
        const auto back = [&] {
            device->SetRenderTarget(0, target.Get());
            device->SetDepthStencilSurface(depth.Get());
            state->Apply();
            device->SetViewport(&view);
        };
        const RECT all{0, 0, LONG(outWidth), LONG(outHeight)};
        const D3DVIEWPORT9 whole9{0, 0, outWidth, outHeight, 0, 1};
        bool open = false;
        try {
            device->SetDepthStencilSurface(nullptr);
            Check(device->SetRenderTarget(0, surface.Get()), "set target");
            device->SetViewport(&whole9);
            device->SetVertexShader(nullptr);
            device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
            for(const auto off : {D3DRS_ZENABLE, D3DRS_STENCILENABLE, D3DRS_ALPHATESTENABLE, D3DRS_FOGENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_CLIPPLANEENABLE,
                                  D3DRS_SRGBWRITEENABLE, D3DRS_SEPARATEALPHABLENDENABLE})
                device->SetRenderState(off, FALSE);
            device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
            device->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff);
            device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf);
            device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            for(const auto side : {D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV}) device->SetSamplerState(0, side, D3DTADDRESS_CLAMP);
            for(const auto filter : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER}) device->SetSamplerState(0, filter, D3DTEXF_LINEAR);
            device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
            Check(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff000000, 1, 0), "clear");
            Check(device->BeginScene(), "begin");
            open = true;
            const unsigned mode = Mode(shown);
            D3DSURFACE_DESC size{};
            if(shown.eyes[0]) shown.eyes[0]->GetLevelDesc(0, &size);
            else shown.screen->GetLevelDesc(0, &size);
            // After VR stretched, as without the sign. In the frame in which VR ends the headset's last picture is still there.
            if(own && !vr::Live()) Put(device, shown.screen, {{0, 0, LONG(size.Width), LONG(size.Height)}, all});
            else if(!shown.eyes[0]) Put(device, shown.screen, window_fit::Whole(size.Width, size.Height, shown.shape, all));
            else if(mode == 2) {
                const LONG middle = all.right / 2;
                Put(device, shown.eyes[0], window_fit::Fill(size.Width, size.Height, {0, 0, middle, all.bottom}, shown.level));
                Put(device, shown.eyes[1], window_fit::Fill(size.Width, size.Height, {middle, 0, all.right, all.bottom}, shown.level));
            } else if(mode < 2) {
                Put(device, shown.eyes[mode == 1 ? 0 : 1], window_fit::Fill(size.Width, size.Height, all, shown.level));
                if(shown.hud && SUCCEEDED(shown.hud->GetLevelDesc(0, &size)))
                    Put(device, shown.hud, window_fit::Whole(size.Width, size.Height, shown.shape, all), true);
            }
            if(says) PutSign(device, says);
            open = false;
            Check(device->EndScene(), "end");
            static unsigned told = 0;
            const unsigned what = own ? 5 : shown.eyes[0] ? (std::min)(mode, 3u) : 4;
            if(!(told & (1u << what))) {
                told |= 1u << what;
                static constexpr const char* kWhat[] = {"the right eye", "the left eye", "both eyes", "nothing of the race", "the menu screen",
                                                        "GRID's own picture while the headset shows none"};
                Log("window: it shows %s%s", kWhat[what], what < 2 && shown.hud ? " and the race HUD" : "");
            }
        } catch(...) {
            if(open) device->EndScene();
            back();
            throw;
        }
        back();
    }

    void Draw(IDirect3DDevice9* device) {
        if(const ULONGLONG now = GetTickCount64(); adapter && now - memoryTick >= 30000) {
            if(memoryTick) LogMemory("now");
            memoryTick = now;
        }
        ComPtr<IDirect3DSurface9> back;
        Check(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back), "get frame");
        D3DSURFACE_DESC d{};
        Check(back->GetDesc(&d), "back buffer");
        // The headset shows nothing before it is put on, and once it is taken off. GRID goes on all the same.
        vr::Shown shown = vr::ShownNow();
        const panel::Sign says = race_pause::Sign();
        const bool own = !shown && (vr::Live() || says);
        const SIZE inside = Inside();
        if((shown || own) && !inside.cx) { // minimised
            if(!vr::Paces()) Sleep(10); // nothing else holds GRID back then
            return;
        }
        if(!swap) Start(device, d, vr::Live() ? inside : SIZE{});
        if(d.Width != width || d.Height != height) Check(E_UNEXPECTED, "back buffer size changed");
        const bool nothing = shown.eyes[0] && Mode(shown) > 2 && !says;
        if(nothing && dark) return;
        if(own) {
            if(!(shown.screen = Own(device, back.Get(), d))) return;
            if(!(shown.shape > 0)) shown.shape = float(d.Width) / (std::max)(1u, d.Height);
        } else if(plain && GetTickCount64() - plainAt > 10000) plain.Reset();
        auto& next = buffers[swap->GetCurrentBackBufferIndex()];
        const bool drawn = fence->GetCompletedValue() >= next.done; // its last picture
        if(vr::Paces()) { // the wait for `room` takes that room: asked last
            if(!drawn || WaitForSingleObject(room.Get(), 0) != WAIT_OBJECT_0) return;
        } else {
            WaitForSingleObject(room.Get(), 100);
            if(!drawn) Check(fence->SetEventOnCompletion(next.done, nullptr), "reuse buffer");
        }
        if(shown) Compose(device, shown, own, says);
        else Check(device->StretchRect(back.Get(), nullptr, surface.Get(), nullptr, D3DTEXF_NONE), "resolve");
        Check(next.commands->Reset(), "reset allocator");
        Check(list->Reset(next.commands.Get(), nullptr), "reset commands");
        ComPtr<ID3D12Resource> source;
        Check(interop->UnwrapUnderlyingResource(image.Get(), queue.Get(), IID_PPV_ARGS(&source)), "acquire frame");
        // D3D9On12 hands the texture over in COMMON; both copy states promote implicitly. The
        // destination goes back to PRESENT for DXGI.
        list->CopyResource(next.target.Get(), source.Get());
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Transition = {next.target.Get(), 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT};
        list->ResourceBarrier(1, &barrier);
        HRESULT hr = list->Close();
        if(SUCCEEDED(hr)) {
            ID3D12CommandList* batch[]{list.Get()};
            queue->ExecuteCommandLists(1, batch);
            hr = queue->Signal(fence.Get(), serial + 1);
            if(SUCCEEDED(hr)) next.done = ++serial;
        }
        ID3D12Fence* signals[]{fence.Get()};
        const HRESULT release = interop->ReturnUnderlyingResource(image.Get(), SUCCEEDED(hr) ? 1 : 0, &serial, signals);
        Check(hr, "copy");
        Check(release, "return frame");
        Check(swap->Present(0, 0), "present");
        dark = nothing;
    }
};
Output output;
} // namespace

void OnReset() noexcept {
    if(output.fence && output.serial && output.fence->GetCompletedValue() < output.serial)
        output.fence->SetEventOnCompletion(output.serial, nullptr);
    FlushQueue(output.image.Get());
    const bool failed = output.failed;
    output = {};
    output.failed = failed;
}

bool Present(IDirect3DDevice9* device) noexcept {
    // VR, and monitor sessions on D3D9On12: the game's own windowed Present stays black there.
    if(output.failed || !game_window::Get() || !GetConfig().on12 || !GetConfig().windowPresent) return false;
    if(output.swap && output.window.cx) { // made again for GRID's own picture once VR has stopped, and for a window of another size
        const SIZE inside = Inside();
        const bool other = inside.cx && (inside.cx != output.window.cx || inside.cy != output.window.cy);
        if(!vr::Live() || other && GetTickCount64() - output.started > 500) OnReset();
    }
    try {
        output.Draw(device);
        return true;
    } catch(const Output::Error& e) {
        Log("window: DXGI %s failed (%08lx); the game's own Present from now on", e.step, e.hr);
        if(e.hr == DXGI_ERROR_DEVICE_REMOVED || e.hr == DXGI_ERROR_DEVICE_RESET || e.hr == DXGI_ERROR_DEVICE_HUNG) {
            const HRESULT why = output.gpu ? output.gpu->GetDeviceRemovedReason() : E_FAIL;
            Log("GPU stopped: the graphics driver removed the device (reason %08lx%s); GRID cannot draw any more", static_cast<unsigned long>(why),
                why == DXGI_ERROR_DEVICE_HUNG ? ", the GPU hung" : why == DXGI_ERROR_DEVICE_RESET ? ", the GPU was reset" :
                why == DXGI_ERROR_DRIVER_INTERNAL_ERROR ? ", a driver error" : why == E_OUTOFMEMORY ? ", out of memory" : "");
            output.LogMemory("when it stopped");
        }
        OnReset();
        output.failed = true;
        return false;
    }
}

} // namespace grid1vr::window_present
