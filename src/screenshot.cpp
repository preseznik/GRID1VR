#include "common.h"
#include <d3d11.h>
#include <d3d9.h>
#include <atomic>
#include <wrl/client.h>
#include <wincodec.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <thread>
#include <vector>
#include <shlobj.h>
// 3D screenshots and Photo Mode's photos: both eye images side by side (left eye on the left,
// "-SBS"; with GRID1VR_PHOTO_CROSS=1 the right eye on the left for cross-eyed viewing, "-CROSS"),
// or on the monitor the game's picture, in Pictures\GRID 1 VR\GRID1VR-<date>-<time>[-SBS].png
// (GRID1VR_PHOTO_JPEG=1: a JPEG at 100% quality, about half the size). Taken from the eye images of
// a cockpit frame (the HUD is a layer of its own and is not in them) or the back buffer. The copy
// is made on the render thread; the file is written on a thread of its own (WIC), so the frame does
// not wait for it. The picture is kept in strips of rows, 24-bit: the game is a 32-bit process, and
// one block of a 4K-wide picture did not always find room in its address space.
namespace grid1vr::screenshot {
namespace {

using Microsoft::WRL::ComPtr;
volatile LONG writing = 0;
std::atomic<unsigned> savedCount{0};
wchar_t savedName[MAX_PATH]{};

bool Option(const wchar_t* name) {
    wchar_t value[8]{};
    return GetEnvironmentVariableW(name, value, 8) && value[0] == L'1';
}

// The picture as 24-bit BGR rows, in strips of kRows rows.
struct Picture {
    static constexpr UINT kRows = 64;
    UINT width = 0, height = 0;
    std::vector<std::unique_ptr<BYTE[]>> strips;
    bool Allocate(UINT w, UINT h) {
        width = w;
        height = h;
        try {
            for(UINT y = 0; y < h; y += kRows) {
                strips.emplace_back(new BYTE[size_t(w) * 3 * (std::min)(kRows, h - y)]);
            }
        } catch(const std::bad_alloc&) {
            strips.clear();
            return false;
        }
        return true;
    }
    BYTE* Row(UINT y) { return strips[y / kRows].get() + size_t(y % kRows) * width * 3; }
};

// count pixels of 32-bit colour (BGRA, or RGBA when swap) into 24-bit BGR.
void Pack(BYTE* to, const BYTE* from, UINT count, bool swap) {
    for(UINT i = 0; i < count; ++i, to += 3, from += 4) {
        to[0] = from[swap ? 2 : 0];
        to[1] = from[1];
        to[2] = from[swap ? 0 : 2];
    }
}

bool Encode(Picture& picture, const wchar_t* path, bool jpeg) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
       FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path, GENERIC_WRITE)) ||
       FAILED(factory->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr, &encoder)) ||
       FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &options)))
        return false;
    if(jpeg && options) {
        PROPBAG2 name{};
        name.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value{};
        value.vt = VT_R4;
        value.fltVal = 1.0f;
        options->Write(1, &name, &value);
    }
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if(FAILED(frame->Initialize(options.Get())) || FAILED(frame->SetSize(picture.width, picture.height)) ||
       FAILED(frame->SetPixelFormat(&format)) || format != GUID_WICPixelFormat24bppBGR)
        return false;
    for(UINT y = 0; y < picture.height; y += Picture::kRows) {
        const UINT rows = (std::min)(Picture::kRows, picture.height - y);
        if(FAILED(frame->WritePixels(rows, picture.width * 3, picture.width * 3 * rows, picture.Row(y)))) return false;
    }
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

void Write(std::shared_ptr<Picture> picture, const wchar_t* kind) {
    bool ok = false;
    wchar_t path[MAX_PATH]{};
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    PWSTR pictures{};
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pictures))) {
        wchar_t folder[MAX_PATH]{};
        swprintf_s(folder, L"%s\\GRID 1 VR", pictures);
        CoTaskMemFree(pictures);
        CreateDirectoryW(folder, nullptr);
        SYSTEMTIME t{};
        GetLocalTime(&t);
        const bool jpeg = Option(L"GRID1VR_PHOTO_JPEG");
        swprintf_s(path, L"%s\\GRID1VR-%04u%02u%02u-%02u%02u%02u-%03u%s.%s", folder, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                   t.wSecond, t.wMilliseconds, kind, jpeg ? L"jpg" : L"png");
        ok = Encode(*picture, path, jpeg);
        if(!ok) DeleteFileW(path);
    }
    if(SUCCEEDED(com)) CoUninitialize();
    if(ok) {
        Log("screenshot: %ls (%ux%u%s)", path, picture->width, picture->height, kind[0] ? ", both eyes" : "");
        const wchar_t* name = wcsrchr(path, L'\\');
        wcscpy_s(savedName, name ? name + 1 : path);
        ++savedCount;
    } else Log("screenshot: could not write %ls", path[0] ? path : L"the picture");
    picture.reset();
    InterlockedExchange(&writing, 0);
}

} // namespace

bool Take(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* left, ID3D11Texture2D* right) noexcept {
    if(!device || !context || !left || !right) return false;
    if(InterlockedCompareExchange(&writing, 1, 0) != 0) {
        Log("screenshot: the last one is still being written");
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{}, other{};
    left->GetDesc(&desc);
    right->GetDesc(&other);
    const DXGI_FORMAT f = desc.Format;
    const bool bgra = f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
                      f == DXGI_FORMAT_B8G8R8X8_UNORM || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_TYPELESS;
    const bool rgba = f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_R8G8B8A8_TYPELESS;
    if((!bgra && !rgba) || other.Format != f || other.Width != desc.Width || other.Height != desc.Height || desc.SampleDesc.Count != 1) {
        Log("screenshot: eye images of format %d (%ux%u, %u samples) not supported", int(f), desc.Width, desc.Height, desc.SampleDesc.Count);
        InterlockedExchange(&writing, 0);
        return false;
    }
    // One eye at a time through an eye-sized staging texture: the game is a 32-bit process, and
    // one texture of both eyes did not always find room in its address space.
    D3D11_TEXTURE2D_DESC staging = desc;
    staging.MipLevels = staging.ArraySize = 1;
    staging.Usage = D3D11_USAGE_STAGING;
    staging.BindFlags = 0;
    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> copy;
    if(const HRESULT hr = device->CreateTexture2D(&staging, nullptr, &copy); FAILED(hr)) {
        Log("screenshot: no staging texture (%ux%u, format %d: %08lx)", staging.Width, staging.Height, int(f), hr);
        InterlockedExchange(&writing, 0);
        return false;
    }
    const bool cross = Option(L"GRID1VR_PHOTO_CROSS");
    auto picture = std::make_shared<Picture>();
    if(!picture->Allocate(desc.Width * 2, desc.Height)) {
        Log("screenshot: no memory for %ux%u", desc.Width * 2, desc.Height);
        InterlockedExchange(&writing, 0);
        return false;
    }
    for(int side = 0; side < 2; ++side) {
        context->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, (side == 0) != cross ? left : right, 0, nullptr);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            Log("screenshot: could not read the eye images");
            InterlockedExchange(&writing, 0);
            return false;
        }
        for(UINT y = 0; y < desc.Height; ++y)
            Pack(picture->Row(y) + size_t(side) * desc.Width * 3, static_cast<const BYTE*>(mapped.pData) + size_t(y) * mapped.RowPitch, desc.Width, rgba);
        context->Unmap(copy.Get(), 0);
    }
    std::thread(Write, std::move(picture), cross ? L"-CROSS" : L"-SBS").detach();
    return true;
}

bool TakeFlat(IDirect3DDevice9* device) noexcept {
    if(!device) return false;
    if(InterlockedCompareExchange(&writing, 1, 0) != 0) {
        Log("screenshot: the last one is still being written");
        return false;
    }
    IDirect3DSurface9 *back{}, *plain{}, *copy{};
    D3DSURFACE_DESC desc{};
    bool ok = SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(back->GetDesc(&desc)) &&
              (desc.Format == D3DFMT_X8R8G8B8 || desc.Format == D3DFMT_A8R8G8B8);
    ok = ok && SUCCEEDED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &plain, nullptr)) &&
         SUCCEEDED(device->StretchRect(back, nullptr, plain, nullptr, D3DTEXF_NONE)) &&
         SUCCEEDED(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, nullptr)) &&
         SUCCEEDED(device->GetRenderTargetData(plain, copy));
    D3DLOCKED_RECT locked{};
    auto picture = std::make_shared<Picture>();
    if(ok && picture->Allocate(desc.Width, desc.Height) && SUCCEEDED(copy->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
        for(UINT y = 0; y < desc.Height; ++y) Pack(picture->Row(y), static_cast<const BYTE*>(locked.pBits) + size_t(y) * locked.Pitch, desc.Width, false);
        copy->UnlockRect();
    } else ok = false;
    for(IDirect3DSurface9* surface : {back, plain, copy})
        if(surface) surface->Release();
    if(!ok) {
        Log("screenshot: could not read the game's picture (format %d)", int(desc.Format));
        InterlockedExchange(&writing, 0);
        return false;
    }
    std::thread(Write, std::move(picture), L"").detach();
    return true;
}

unsigned Saved(wchar_t (&name)[MAX_PATH]) noexcept {
    wcscpy_s(name, savedName);
    return savedCount.load();
}

} // namespace grid1vr::screenshot
