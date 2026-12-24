#pragma once
#include <windows.h>
#include <d3d9.h>
#include <cstddef>

// In VR GRID's textures and its fixed vertex and index buffers are on the graphics card only, without
// the copies that Direct3D 9 otherwise keeps of them in GRID's own memory.
namespace grid1vr::graphics_memory {

using CreateTextureFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);

// Once the game has its device, with the device's own CreateTexture. `anyCaller` is for the check program:
// else only what GRID's own renderer makes is taken.
bool Start(IDirect3DDevice9* device, CreateTextureFn createTexture, bool anyCaller = false) noexcept;

// From the device's creation functions, `caller` being the address in the game they return to. False: the
// texture is to be made as the game asks.
bool CreateTexture(const void* caller, IDirect3DDevice9* device, UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool,
                   IDirect3DTexture9** out, HANDLE* shared) noexcept;
// The pool a vertex or index buffer is to be made in.
D3DPOOL BufferPool(const void* caller, UINT length, DWORD usage, D3DPOOL pool) noexcept;
// All levels of one texture into another of the same kind, on the card. False: not done, for they are not
// both on the card only.
bool Copy(IDirect3DTexture9* from, IDirect3DTexture9* to) noexcept;

struct Amount {
    unsigned textures = 0, kept = 0; // on the card only; and those of which a copy has come back
    size_t bytes = 0, keptBytes = 0;
    unsigned buffers = 0;            // on the card only, made so far
    size_t bufferBytes = 0;
    unsigned managed = 0;            // textures made so far that Direct3D 9 still keeps a copy of
    size_t managedBytes = 0;
};
Amount Now() noexcept;

} // namespace grid1vr::graphics_memory
