#include "common.h"
#include "d3d9_queue.h"
#include "graphics_memory.h"
#include "scene.h"
#include "table_hook.h"
#include <MinHook.h>
#include <d3d12.h>
#include <d3d9on12.h>
#include <wrl/client.h>
#include <intrin.h>
#include <algorithm>
#include <mutex>
#include <new>
#include <type_traits>
using Microsoft::WRL::ComPtr;

extern "C" {
extern const unsigned grid1vr_slot_texture_LockRect, grid1vr_slot_texture_UnlockRect, grid1vr_slot_surface_LockRect, grid1vr_slot_surface_UnlockRect,
    grid1vr_slot_vertices_Lock, grid1vr_slot_indices_Lock;
}

// GRID has Direct3D 9 "manage" its textures and fixed vertex and index buffers: a copy of each stays in
// GRID's own memory, from which the graphics card gets it when it is needed. In a race that is 110 to
// 200 MB of the 2 GB a 32-bit program has, and in VR the room is needed (memory_watch.cpp). On Direct3D 9
// on 12 nothing ever takes a resource off the card, so the copies are of no use. In VR GRID's renderer gets
// its textures and buffers on the card alone:
// - a texture that GRID writes gets a copy for that time, which goes once all its levels are written;
// - a texture that GRID comes back to gets its picture back from the card, and keeps its copy from then on;
// - a texture that GRID makes a second one of, for a car's paint, is copied on the card;
// - GRID may write a fixed buffer directly.
// Direct3D 9 on 12 also gathers a whole track's textures before the card is given any of them, in memory
// that GRID's 2 GB have to hold as well. So the card is told to begin every so many MB.
namespace grid1vr::graphics_memory {
namespace {

// Where GRID's renderer makes them, and where it fills a buffer it has made, as a whole.
enum Place { Texture, Vertices, Indices, FillVertices, FillIndices, PlaceCount };
struct Places { build::Site at[PlaceCount]; };
constexpr Places kPlaces[build::Count] = {
    {{{0xBA8375, "ff d1 50 e8 93 16 03 00 8b 44 24 28 83 c4 04 85"},
      {0xBA8E08, "ff d0 84 db 8b 4c 24 1c 89 4e 0c 89 6e 10 89 7e"},
      {0xBA8B7F, "ff d2 8b 44 24 28 8b 4c 24 1c 89 46 0c 89 6e 10"},
      {0xBA8E6D, "ff d2 8b 47 48 8b 4c 24 18 55 50 51"},
      {0xBA8BEF, "ff d1 0f af eb 8b 57 40 8b 44 24 28 55 52 50"}}},
};

// The renderer's CopyTexture(from, to), thiscall, in its table: every level of one texture into another of
// the same kind, by way of GRID's own memory; 0: done. Both are the engine's textures: what the renderer has
// made for one is at +0x2C, once the number after it is 1, and has the Direct3D texture at +0x0C.
constexpr build::Slot kCopyTexture[build::Count] = {{0xD46904, {0xBA9340, "83 ec 5c 53 56 8b 74 24 68 57 8d 7e 2c 57 89 4c 24 28 e8 59 ee 00 00 83 c4 04 85 c0"}}};
constexpr unsigned kMadeForIt = 0x2C, kIsMade = 0x30, kItsTexture = 0x0C;

constexpr size_t kMB = 1024 * 1024;
constexpr LONG kBatch = 16 * kMB; // the card is told to begin

// The private data of a texture that is on the card only. {8D0F5E1B-6C3A-4A57-9B52-D2E47C10A6F3}
constexpr GUID kMark = {0x8d0f5e1b, 0x6c3a, 0x4a57, {0x9b, 0x52, 0xd2, 0xe4, 0x7c, 0x10, 0xa6, 0xf3}};

using LockRectFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
using UnlockRectFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT);
using LockSurfaceFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSurface9*, D3DLOCKED_RECT*, const RECT*, DWORD);
using UnlockSurfaceFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSurface9*);
using LockFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, UINT, void**, DWORD);
using CopyTextureFn = uint32_t(__fastcall*)(void* renderer, void* edx, const BYTE* from, const BYTE* to);
CreateTextureFn realCreateTexture{};
LockRectFn realLockRect{};
UnlockRectFn realUnlockRect{};
LockSurfaceFn realLockSurface{};
UnlockSurfaceFn realUnlockSurface{};
CopyTextureFn realCopyTexture{};
LockFn realLockVertices{}, realLockIndices{};
const Places* places{};
bool started = false, any = false;

volatile LONG textures = 0, textureKB = 0, keptCopies = 0, keptKB = 0, buffers = 0, bufferKB = 0, managed = 0, managedKB = 0;

// Whether the function called was called there (each call is two bytes long).
bool From(const void* caller, Place place) { return any || (places && reinterpret_cast<uintptr_t>(caller) == places->at[place].at + 2); }

// Bytes of a level of a texture.
size_t LevelBytes(UINT width, UINT height, UINT level, D3DFORMAT format) {
    const size_t w = (std::max)(width >> level, 1u), h = (std::max)(height >> level, 1u);
    unsigned bits = 32;
    switch(format) {
    case D3DFMT_DXT1: return ((w + 3) / 4) * ((h + 3) / 4) * 8;
    case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5: return ((w + 3) / 4) * ((h + 3) / 4) * 16;
    case D3DFMT_L8: case D3DFMT_A8: case D3DFMT_P8: case D3DFMT_A4L4: bits = 8; break;
    case D3DFMT_R5G6B5: case D3DFMT_A4R4G4B4: case D3DFMT_X4R4G4B4: case D3DFMT_A1R5G5B5: case D3DFMT_X1R5G5B5: case D3DFMT_A8L8: case D3DFMT_L16: case D3DFMT_V8U8: case D3DFMT_R16F: bits = 16; break;
    case D3DFMT_A16B16G16R16: case D3DFMT_A16B16G16R16F: case D3DFMT_Q16W16V16U16: case D3DFMT_G32R32F: bits = 64; break;
    case D3DFMT_A32B32G32R32F: bits = 128; break;
    default: break;
    }
    return w * h * bits / 8;
}

// What D3D9On12 has gathered for the card. Beyond two batches the caller waits, so there is never more.
void Uploaded(IDirect3DDevice9* device, size_t bytes) noexcept {
    static volatile LONG gathered = 0;
    static std::mutex lock;
    static IDirect3DQuery9* asked[2]{}; // never let go: they live as long as the game's device
    static bool waiting[2]{};
    static unsigned turn = 0;
    const LONG added = LONG((std::min)(bytes, size_t(kBatch)));
    if(InterlockedExchangeAdd(&gathered, added) + added < kBatch) return;
    std::scoped_lock guard(lock);
    if(gathered < kBatch) return;
    InterlockedExchange(&gathered, 0);
    const unsigned now = turn, before = turn ^ 1;
    if(!asked[now] && FAILED(device->CreateQuery(D3DQUERYTYPE_EVENT, &asked[now]))) return;
    if(FAILED(asked[now]->Issue(D3DISSUE_END))) return;
    asked[now]->GetData(nullptr, 0, D3DGETDATA_FLUSH);
    waiting[now] = true;
    turn = before;
    if(!waiting[before]) return;
    waiting[before] = false;
    for(const ULONGLONG end = GetTickCount64() + 2000; asked[before]->GetData(nullptr, 0, D3DGETDATA_FLUSH) == S_FALSE && GetTickCount64() < end;) Sleep(0);
}

// Copies textures on the card, or from there into a texture in system memory. Direct3D 9 has no functions for it.
class Copier {
    std::mutex lock;
    ComPtr<IDirect3DDevice9On12> on12;
    ComPtr<ID3D12Device> gpu;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> memory;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    UINT64 serial = 0;

    HRESULT Begin(IDirect3DDevice9* device) {
        if(fence) return S_OK;
        D3D12_COMMAND_QUEUE_DESC desc{};
        HRESULT hr = device->QueryInterface(IID_PPV_ARGS(on12.ReleaseAndGetAddressOf()));
        if(SUCCEEDED(hr)) hr = on12->GetD3D12Device(IID_PPV_ARGS(gpu.ReleaseAndGetAddressOf()));
        if(SUCCEEDED(hr)) hr = gpu->CreateCommandQueue(&desc, IID_PPV_ARGS(queue.ReleaseAndGetAddressOf()));
        if(SUCCEEDED(hr)) hr = gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(memory.ReleaseAndGetAddressOf()));
        if(SUCCEEDED(hr)) hr = gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, memory.Get(), nullptr, IID_PPV_ARGS(list.ReleaseAndGetAddressOf()));
        if(SUCCEEDED(hr)) hr = list->Close();
        if(SUCCEEDED(hr)) hr = gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        return hr;
    }
    HRESULT Open() {
        const HRESULT hr = memory->Reset();
        return SUCCEEDED(hr) ? list->Reset(memory.Get(), nullptr) : hr;
    }
    HRESULT Run() { // and waits for it
        HRESULT hr = list->Close();
        if(FAILED(hr)) return hr;
        ID3D12CommandList* batch[]{list.Get()};
        queue->ExecuteCommandLists(1, batch);
        hr = queue->Signal(fence.Get(), ++serial);
        return SUCCEEDED(hr) ? fence->SetEventOnCompletion(serial, nullptr) : hr;
    }
    // Back to Direct3D 9 on 12, once the card is done with it here (Run). FlushQueue has to follow.
    HRESULT Return(IDirect3DTexture9* texture) { return on12->ReturnUnderlyingResource(texture, 0, nullptr, nullptr); }
    void Change(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1, &barrier);
    }

public:
    // Each is handed over in the state COMMON and goes back in it; a copy from one leaves it there.
    HRESULT Copy(IDirect3DDevice9* device, IDirect3DTexture9* from, IDirect3DTexture9* to) {
        std::scoped_lock guard(lock);
        HRESULT hr = Begin(device);
        if(FAILED(hr)) return hr;
        ComPtr<ID3D12Resource> source, target;
        hr = on12->UnwrapUnderlyingResource(from, queue.Get(), IID_PPV_ARGS(&source));
        if(FAILED(hr)) return hr;
        hr = on12->UnwrapUnderlyingResource(to, queue.Get(), IID_PPV_ARGS(&target));
        const bool both = SUCCEEDED(hr);
        if(both) {
            const D3D12_RESOURCE_DESC a = source->GetDesc(), b = target->GetDesc();
            if(a.Width != b.Width || a.Height != b.Height || a.DepthOrArraySize != b.DepthOrArraySize || a.MipLevels != b.MipLevels || a.Format != b.Format) hr = E_UNEXPECTED;
        }
        if(SUCCEEDED(hr)) hr = Open();
        if(SUCCEEDED(hr)) {
            Change(target.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            list->CopyResource(target.Get(), source.Get());
            Change(target.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
            hr = Run();
        }
        const HRESULT back = Return(from), back2 = both ? Return(to) : S_OK;
        FlushQueue(device);
        return FAILED(hr) ? hr : FAILED(back) ? back : back2;
    }

    HRESULT Read(IDirect3DDevice9* device, IDirect3DTexture9* texture, IDirect3DTexture9* copy, UINT levels) {
        std::scoped_lock guard(lock);
        HRESULT hr = Begin(device);
        if(FAILED(hr)) return hr;
        ComPtr<ID3D12Resource> source, buffer;
        hr = on12->UnwrapUnderlyingResource(texture, queue.Get(), IID_PPV_ARGS(&source));
        if(FAILED(hr)) return hr;
        const D3D12_RESOURCE_DESC desc = source->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT at[16]{};
        UINT rows[16]{};
        UINT64 rowBytes[16]{}, total = 0;
        if(levels > 16 || desc.MipLevels < levels || desc.DepthOrArraySize != 1) hr = E_UNEXPECTED;
        if(SUCCEEDED(hr)) {
            gpu->GetCopyableFootprints(&desc, 0, levels, 0, at, rows, rowBytes, &total);
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC plain{};
            plain.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            plain.Width = total;
            plain.Height = plain.DepthOrArraySize = plain.MipLevels = 1;
            plain.SampleDesc.Count = 1;
            plain.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            hr = gpu->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &plain, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer));
        }
        if(SUCCEEDED(hr)) hr = Open();
        if(SUCCEEDED(hr)) {
            for(UINT i = 0; i < levels; ++i) {
                D3D12_TEXTURE_COPY_LOCATION to{}, from{};
                to.pResource = buffer.Get();
                to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                to.PlacedFootprint = at[i];
                from.pResource = source.Get();
                from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                from.SubresourceIndex = i;
                list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            }
            hr = Run();
        }
        const HRESULT back = Return(texture);
        FlushQueue(device);
        if(SUCCEEDED(hr)) hr = back;
        BYTE* bytes = nullptr;
        if(SUCCEEDED(hr)) hr = buffer->Map(0, nullptr, reinterpret_cast<void**>(&bytes));
        for(UINT i = 0; i < levels && SUCCEEDED(hr); ++i) {
            D3DLOCKED_RECT locked{};
            hr = copy->LockRect(i, &locked, nullptr, D3DLOCK_NOSYSLOCK);
            if(FAILED(hr)) break;
            const size_t length = (std::min)(size_t(rowBytes[i]), size_t(abs(locked.Pitch)));
            for(UINT y = 0; y < rows[i]; ++y)
                memcpy(static_cast<BYTE*>(locked.pBits) + ptrdiff_t(y) * locked.Pitch, bytes + at[i].Offset + size_t(y) * at[i].Footprint.RowPitch, length);
            hr = copy->UnlockRect(i);
        }
        if(bytes) {
            const D3D12_RANGE nothing{};
            buffer->Unmap(0, &nothing);
        }
        return hr;
    }
};

Copier& Card() {
    static Copier& copier = *new Copier; // not taken down as the program ends
    return copier;
}

// What the mod knows of a texture that is on the card only: held by the texture itself, as its private
// data, and gone when GRID lets the texture go.
class Held final : public IUnknown {
    volatile LONG references = 1;
    std::mutex lock;
    IDirect3DDevice9* const device; // the game's, which lives longer
    const UINT width, height, levels;
    const D3DFORMAT format;
    size_t bytes = 0;
    ComPtr<IDirect3DTexture9> copy; // while GRID writes the texture, or for good
    DWORD written = 0;              // the levels GRID has written since the copy was made
    DWORD reading = 0;              // the levels it only reads now
    bool filled = false;            // the card has every level
    bool keeps = false;             // GRID comes back to this texture: the copy stays

    void Keep() {
        if(keeps) return;
        keeps = true;
        InterlockedIncrement(&keptCopies);
        InterlockedExchangeAdd(&keptKB, LONG(bytes / 1024));
    }

    HRESULT Copy(IDirect3DTexture9* texture, bool contents) {
        HRESULT hr = realCreateTexture(device, width, height, levels, 0, format, D3DPOOL_SYSTEMMEM, &copy, nullptr);
        if(SUCCEEDED(hr) && contents) hr = Card().Read(device, texture, copy.Get(), levels);
        static volatile LONG failures = 0;
        if(FAILED(hr) && InterlockedIncrement(&failures) <= 10)
            Log("graphics memory: a texture %ux%u (format %lu, %u levels) %s: %08lx", width, height, static_cast<unsigned long>(format), levels,
                copy ? "could not be read back, parts of it may be missing" : "got no memory for writing it", static_cast<unsigned long>(hr));
        return copy ? S_OK : hr;
    }

    ~Held() {
        InterlockedDecrement(&textures);
        InterlockedExchangeAdd(&textureKB, -LONG(bytes / 1024));
        if(!keeps) return;
        InterlockedDecrement(&keptCopies);
        InterlockedExchangeAdd(&keptKB, -LONG(bytes / 1024));
    }

public:
    Held(IDirect3DDevice9* owner, UINT w, UINT h, UINT count, D3DFORMAT kind) : device(owner), width(w), height(h), levels(count), format(kind) {
        for(UINT i = 0; i < levels; ++i) bytes += LevelBytes(width, height, i, format);
        InterlockedIncrement(&textures);
        InterlockedExchangeAdd(&textureKB, LONG(bytes / 1024));
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override {
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&references)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = InterlockedDecrement(&references);
        if(!left) delete this;
        return ULONG(left);
    }

    HRESULT Lock(IDirect3DTexture9* texture, UINT level, D3DLOCKED_RECT* locked, const RECT* rect, DWORD flags, const void* caller) {
        if(level >= levels) return D3DERR_INVALIDCALL;
        std::scoped_lock guard(lock);
        if(flags & D3DLOCK_DISCARD) Keep(); // one that changes all the time
        if(!copy) {
            if(filled) {
                Keep();
#ifdef GRID1VR_TEST_HOOKS
                static volatile LONG told = 0;
                if(InterlockedIncrement(&told) <= 60)
                    Log("graphics memory: GRID comes back to a texture %ux%u (format %lu, %u levels), level %u, flags %lx, from %p", width, height, static_cast<unsigned long>(format), levels, level, flags, caller);
#endif
            }
            if(const HRESULT hr = Copy(texture, filled); FAILED(hr)) return hr;
        }
        (void)caller;
        if(flags & D3DLOCK_READONLY) reading |= 1u << level; else reading &= ~(1u << level);
        return copy->LockRect(level, locked, rect, flags & ~DWORD(D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE));
    }

    HRESULT Unlock(IDirect3DTexture9* texture, UINT level) {
        std::scoped_lock guard(lock);
        if(level >= levels || !copy) return D3DERR_INVALIDCALL;
        HRESULT hr = copy->UnlockRect(level);
        if(FAILED(hr) || reading & 1u << level) return hr;
        ComPtr<IDirect3DSurface9> from, to;
        hr = copy->GetSurfaceLevel(level, &from);
        if(SUCCEEDED(hr)) hr = texture->GetSurfaceLevel(level, &to);
        if(SUCCEEDED(hr)) hr = device->UpdateSurface(from.Get(), nullptr, to.Get(), nullptr);
        static volatile LONG failures = 0;
        if(FAILED(hr) && InterlockedIncrement(&failures) <= 10)
            Log("graphics memory: level %u of a texture %ux%u (format %lu) did not get to the card: %08lx", level, width, height, static_cast<unsigned long>(format), static_cast<unsigned long>(hr));
        Uploaded(device, LevelBytes(width, height, level, format));
        written |= 1u << level;
        if(written == (levels >= 32 ? ~0u : (1u << levels) - 1)) {
            filled = true;
            written = 0;
            if(!keeps) copy.Reset();
        }
        return D3D_OK;
    }

    // This one's picture into another's, which must not have a copy of its own then.
    bool CopyTo(Held& other, IDirect3DTexture9* from, IDirect3DTexture9* to) {
        if(&other == this || width != other.width || height != other.height || levels != other.levels || format != other.format) return false;
        std::scoped_lock guard(lock, other.lock);
        if(!filled || other.copy) return false;
        if(const HRESULT hr = Card().Copy(device, from, to); FAILED(hr)) {
            static volatile LONG failures = 0;
            if(InterlockedIncrement(&failures) <= 10)
                Log("graphics memory: a texture %ux%u (format %lu, %u levels) could not be copied on the card: %08lx", width, height, static_cast<unsigned long>(format), levels, static_cast<unsigned long>(hr));
            return false;
        }
        other.filled = true;
        return true;
    }
};

ComPtr<Held> Find(IDirect3DTexture9* texture) {
    ComPtr<Held> held;
    IUnknown* found = nullptr;
    DWORD size = sizeof found;
    if(SUCCEEDED(texture->GetPrivateData(kMark, &found, &size)) && found) held.Attach(static_cast<Held*>(found)); // it comes with a reference
    return held;
}

HRESULT STDMETHODCALLTYPE HookLockRect(IDirect3DTexture9* texture, UINT level, D3DLOCKED_RECT* locked, const RECT* rect, DWORD flags) {
    if(const auto held = Find(texture)) return held->Lock(texture, level, locked, rect, flags, _ReturnAddress());
    return realLockRect(texture, level, locked, rect, flags);
}
HRESULT STDMETHODCALLTYPE HookUnlockRect(IDirect3DTexture9* texture, UINT level) {
    if(const auto held = Find(texture)) return held->Unlock(texture, level);
    return realUnlockRect(texture, level);
}

// A level can also be locked by its surface.
struct Level {
    ComPtr<IDirect3DTexture9> texture;
    ComPtr<Held> held; // null: not one of a texture that is on the card only
    UINT index = 0;
    explicit Level(IDirect3DSurface9* surface) {
        if(FAILED(surface->GetContainer(IID_PPV_ARGS(&texture)))) return;
        held = Find(texture.Get());
        for(ComPtr<IDirect3DSurface9> at; held && at.Get() != surface; ++index)
            if(FAILED(texture->GetSurfaceLevel(index, at.ReleaseAndGetAddressOf()))) held.Reset();
        if(held) --index;
    }
};
HRESULT STDMETHODCALLTYPE HookLockSurface(IDirect3DSurface9* surface, D3DLOCKED_RECT* locked, const RECT* rect, DWORD flags) {
    if(const Level level(surface); level.held) return level.held->Lock(level.texture.Get(), level.index, locked, rect, flags, _ReturnAddress());
    return realLockSurface(surface, locked, rect, flags);
}
HRESULT STDMETHODCALLTYPE HookUnlockSurface(IDirect3DSurface9* surface) {
    if(const Level level(surface); level.held) return level.held->Unlock(level.texture.Get(), level.index);
    return realUnlockSurface(surface);
}

IDirect3DTexture9* TextureOf(const BYTE* engines) {
    if(!engines || scene::Read<int>(engines, kIsMade) != 1) return nullptr;
    const BYTE* made = scene::Read<const BYTE*>(engines, kMadeForIt);
    return made ? scene::Read<IDirect3DTexture9*>(made, kItsTexture) : nullptr;
}

uint32_t __fastcall HookCopyTexture(void* renderer, void*, const BYTE* from, const BYTE* to) {
    IDirect3DTexture9 *source = TextureOf(from), *target = TextureOf(to);
    const bool done = source && target && source->GetType() == D3DRTYPE_TEXTURE && target->GetType() == D3DRTYPE_TEXTURE && graphics_memory::Copy(source, target);
#ifdef GRID1VR_TEST_HOOKS
    static volatile LONG told[2]{};
    if(InterlockedIncrement(&told[done]) == 1) Log("graphics memory: GRID copies a texture%s", done ? ": on the card" : " through its own memory");
#endif
    return done ? 0 : realCopyTexture(renderer, nullptr, from, to);
}

#ifdef GRID1VR_TEST_HOOKS
// Test builds: which fixed buffers GRID locks again after it has filled them (each waits for the card).
template <class T> void Again(void* buffer, const char* what, UINT offset, UINT length, DWORD flags, const void* caller) {
    D3DVERTEXBUFFER_DESC v{};
    D3DINDEXBUFFER_DESC i{};
    UINT size = 0;
    DWORD usage = 0;
    D3DPOOL pool = D3DPOOL_SYSTEMMEM;
    if constexpr(std::is_same_v<T, IDirect3DVertexBuffer9>) { static_cast<T*>(buffer)->GetDesc(&v); size = v.Size; usage = v.Usage; pool = v.Pool; }
    else { static_cast<T*>(buffer)->GetDesc(&i); size = i.Size; usage = i.Usage; pool = i.Pool; }
    if(pool != D3DPOOL_DEFAULT || usage & D3DUSAGE_DYNAMIC) return;
    static volatile LONG times = 0;
    const LONG n = InterlockedIncrement(&times);
    if(n <= 40 || n % 1000 == 0) Log("graphics memory: GRID writes a fixed %s again (%ld times so far): %u bytes, %u from %u, flags %lx, from %p", what, n, size, length, offset, flags, caller);
}
#endif

// The first contents of a fixed buffer, all of it: nothing has to be kept, so the card need not be waited for.
DWORD FillFlags(bool fill, UINT offset, UINT length, DWORD flags) { return fill && !offset && !length && !flags ? D3DLOCK_DISCARD : flags; }

HRESULT STDMETHODCALLTYPE HookLockVertices(void* buffer, UINT offset, UINT length, void** data, DWORD flags) {
    const bool fill = From(_ReturnAddress(), FillVertices);
#ifdef GRID1VR_TEST_HOOKS
    if(!fill) Again<IDirect3DVertexBuffer9>(buffer, "vertex buffer", offset, length, flags, _ReturnAddress());
#endif
    return realLockVertices(buffer, offset, length, data, FillFlags(fill, offset, length, flags));
}
HRESULT STDMETHODCALLTYPE HookLockIndices(void* buffer, UINT offset, UINT length, void** data, DWORD flags) {
    const bool fill = From(_ReturnAddress(), FillIndices);
#ifdef GRID1VR_TEST_HOOKS
    if(!fill) Again<IDirect3DIndexBuffer9>(buffer, "index buffer", offset, length, flags, _ReturnAddress());
#endif
    return realLockIndices(buffer, offset, length, data, FillFlags(fill, offset, length, flags));
}

bool Hook(void* object, unsigned slot, void* detour, void** real) {
    void* target = (*static_cast<void***>(object))[slot];
    return MH_CreateHook(target, detour, real) == MH_OK && MH_QueueEnableHook(target) == MH_OK;
}

} // namespace

bool Start(IDirect3DDevice9* device, CreateTextureFn createTexture, bool anyCaller) noexcept {
    if(started || !createTexture) return started;
    ComPtr<IDirect3DDevice9On12> on12;
    if(FAILED(device->QueryInterface(IID_PPV_ARGS(&on12)))) return false; // its textures can not be read back
    if(!anyCaller) {
        places = ForBuild(kPlaces);
        if(!places || !build::MatchesAll("graphics memory", places->at)) {
            places = nullptr;
            return false;
        }
    }
    realCreateTexture = createTexture;
    // The functions of a texture, its levels and of buffers as the ones GRID gets.
    ComPtr<IDirect3DTexture9> texture;
    ComPtr<IDirect3DSurface9> level;
    ComPtr<IDirect3DVertexBuffer9> vertices;
    ComPtr<IDirect3DIndexBuffer9> indices;
    const bool ok = SUCCEEDED(createTexture(device, 4, 4, 1, 0, D3DFMT_DXT5, D3DPOOL_DEFAULT, &texture, nullptr)) && SUCCEEDED(texture->GetSurfaceLevel(0, &level)) &&
        SUCCEEDED(device->CreateVertexBuffer(64, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &vertices, nullptr)) &&
        SUCCEEDED(device->CreateIndexBuffer(64, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &indices, nullptr)) &&
        Hook(texture.Get(), grid1vr_slot_texture_LockRect, reinterpret_cast<void*>(&HookLockRect), reinterpret_cast<void**>(&realLockRect)) &&
        Hook(texture.Get(), grid1vr_slot_texture_UnlockRect, reinterpret_cast<void*>(&HookUnlockRect), reinterpret_cast<void**>(&realUnlockRect)) &&
        Hook(level.Get(), grid1vr_slot_surface_LockRect, reinterpret_cast<void*>(&HookLockSurface), reinterpret_cast<void**>(&realLockSurface)) &&
        Hook(level.Get(), grid1vr_slot_surface_UnlockRect, reinterpret_cast<void*>(&HookUnlockSurface), reinterpret_cast<void**>(&realUnlockSurface)) &&
        (anyCaller || SwapSlot(ForBuild(kCopyTexture), "graphics memory: Renderer::CopyTexture", &HookCopyTexture, &realCopyTexture)) &&
        Hook(vertices.Get(), grid1vr_slot_vertices_Lock, reinterpret_cast<void*>(&HookLockVertices), reinterpret_cast<void**>(&realLockVertices)) &&
        Hook(indices.Get(), grid1vr_slot_indices_Lock, reinterpret_cast<void*>(&HookLockIndices), reinterpret_cast<void**>(&realLockIndices));
    any = anyCaller;
    started = ok;
    Log("graphics memory: %s", ok ? "GRID's textures and fixed buffers are on the graphics card only" : "as in the game, with a copy of all textures in GRID's own memory");
    return ok;
}

bool CreateTexture(const void* caller, IDirect3DDevice9* device, UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool,
                   IDirect3DTexture9** out, HANDLE* shared) noexcept {
    // Without a number of levels GRID has D3DX make the smaller ones, which it can only do in a managed one.
    if(!started || pool != D3DPOOL_MANAGED || !out || shared) return false;
    if(usage || !levels || levels > 16 || !From(caller, Texture)) {
        InterlockedIncrement(&managed);
        InterlockedExchangeAdd(&managedKB, LONG(LevelBytes(width, height, 0, format) * (levels == 1 ? 3 : 4) / 3 / 1024));
        return false;
    }
    IDirect3DTexture9* texture = nullptr;
    if(FAILED(realCreateTexture(device, width, height, levels, 0, format, D3DPOOL_DEFAULT, &texture, nullptr))) return false;
    auto* held = new(std::nothrow) Held(device, width, height, levels, format);
    const HRESULT hr = held ? texture->SetPrivateData(kMark, held, sizeof(IUnknown*), D3DSPD_IUNKNOWN) : E_OUTOFMEMORY;
    if(held) held->Release(); // the texture has it now
    if(FAILED(hr)) {
        texture->Release();
        return false;
    }
    *out = texture;
    return true;
}

D3DPOOL BufferPool(const void* caller, UINT length, DWORD usage, D3DPOOL pool) noexcept {
    if(!started || pool != D3DPOOL_MANAGED || usage != D3DUSAGE_WRITEONLY || !(From(caller, Vertices) || From(caller, Indices))) return pool;
    InterlockedIncrement(&buffers);
    InterlockedExchangeAdd(&bufferKB, LONG(length / 1024));
    if(IDirect3DDevice9* device = ObservedDevice()) Uploaded(device, length);
    return D3DPOOL_DEFAULT;
}

bool Copy(IDirect3DTexture9* from, IDirect3DTexture9* to) noexcept {
    const auto source = Find(from), target = Find(to);
    return source && target && source->CopyTo(*target.Get(), from, to);
}

Amount Now() noexcept {
    return {unsigned(textures), unsigned(keptCopies), size_t(textureKB) * 1024, size_t(keptKB) * 1024, unsigned(buffers), size_t(bufferKB) * 1024, unsigned(managed), size_t(managedKB) * 1024};
}

} // namespace grid1vr::graphics_memory
