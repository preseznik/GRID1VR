#include "window_present.h"
#include "common.h"
#include "vr_screen.h"
#include <d3d9on12.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>

namespace grid1vr::window_present {
namespace {
using Microsoft::WRL::ComPtr;
HWND gameWindow{};

struct Output {
    ComPtr<IDirect3DDevice9On12> interop;
    ComPtr<IDirect3DTexture9> image;
    ComPtr<IDirect3DSurface9> surface;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<IDXGISwapChain3> swap;
    ComPtr<ID3D12Device> gpu;
    ComPtr<IDXGIAdapter3> adapter;
    ULONGLONG memoryTick{};
    UINT64 memoryPeak{};
    struct Buffer {
        ComPtr<ID3D12Resource> target;
        ComPtr<ID3D12CommandAllocator> commands;
        UINT64 done{};
    } buffers[2];
    UINT64 serial{};
    UINT width{}, height{};             // the back buffer's
    UINT outWidth{}, outHeight{};       // the window's image: at most kMaxSide on its longer side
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

    // Smaller only with VR's finished images to take it from: an antialiased back buffer cannot be
    // shrunk in one step.
    void Start(IDirect3DDevice9* device, const D3DSURFACE_DESC& d) {
        const UINT longer = vr::MirrorImage() || d.MultiSampleType == D3DMULTISAMPLE_NONE ? (std::max)(d.Width, d.Height) : 0;
        outWidth = longer > kMaxSide ? (std::max)(1u, UINT(UINT64(d.Width) * kMaxSide / longer)) : d.Width;
        outHeight = longer > kMaxSide ? (std::max)(1u, UINT(UINT64(d.Height) * kMaxSide / longer)) : d.Height;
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
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        ComPtr<IDXGISwapChain1> chain;
        Check(factory->CreateSwapChainForHwnd(queue.Get(), gameWindow, &desc, nullptr, nullptr, &chain), "window swap chain");
        factory->MakeWindowAssociation(gameWindow, DXGI_MWA_NO_ALT_ENTER);
        Check(chain.As(&swap), "swap chain");
        for(UINT i = 0; i < 2; ++i) {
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

    void Draw(IDirect3DDevice9* device) {
        if(const ULONGLONG now = GetTickCount64(); adapter && now - memoryTick >= 30000) {
            if(memoryTick) LogMemory("now");
            memoryTick = now;
        }
        ComPtr<IDirect3DSurface9> back;
        Check(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back), "get frame");
        D3DSURFACE_DESC d{};
        Check(back->GetDesc(&d), "back buffer");
        if(!swap) Start(device, d);
        if(d.Width != width || d.Height != height) Check(E_UNEXPECTED, "back buffer size changed");
        IDirect3DSurface9* from = vr::MirrorImage();
        if(!from && (outWidth == width || d.MultiSampleType == D3DMULTISAMPLE_NONE)) from = back.Get();
        D3DSURFACE_DESC sd{};
        if(from && SUCCEEDED(from->GetDesc(&sd))) // otherwise the window keeps the last image
            Check(device->StretchRect(from, nullptr, surface.Get(), nullptr, sd.Width == outWidth && sd.Height == outHeight ? D3DTEXF_NONE : D3DTEXF_LINEAR),
                  "resolve");
        auto& next = buffers[swap->GetCurrentBackBufferIndex()];
        if(fence->GetCompletedValue() < next.done) Check(fence->SetEventOnCompletion(next.done, nullptr), "reuse buffer");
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
    }
};
Output output;
} // namespace

void SetWindow(HWND window) noexcept {
    gameWindow = window;
}

void OnReset() noexcept {
    if(output.fence && output.serial && output.fence->GetCompletedValue() < output.serial)
        output.fence->SetEventOnCompletion(output.serial, nullptr);
    const bool failed = output.failed;
    output = {};
    output.failed = failed;
}

bool Present(IDirect3DDevice9* device) noexcept {
    // VR, and monitor sessions on D3D9On12: the game's own windowed Present stays black there.
    if(output.failed || !gameWindow || !GetConfig().on12 || !GetConfig().windowPresent) return false;
    // In VR the window waits for VR's first image (so it can be made smaller); without one later
    // (VR stopped), an antialiased back buffer needs the window's image at its own size again.
    if(!output.swap && vr::Live() && !vr::MirrorImage()) return false;
    if(output.swap && output.outWidth != output.width && !vr::MirrorImage()) {
        ComPtr<IDirect3DSurface9> back;
        D3DSURFACE_DESC d{};
        if(SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(back->GetDesc(&d)) &&
           d.MultiSampleType != D3DMULTISAMPLE_NONE && !vr::Live())
            OnReset();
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
