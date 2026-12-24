#pragma once
#include <d3d9.h>

// All mirrors of a car show parts of one picture, which GRID draws once a frame. In VR it is twice as fine as
// GRID makes it (the launcher sets that). A small mirror then has fewer of the headset's pixels than its part
// of the picture has points: thin lines would break up and flicker as the head moves. So the picture gets
// smaller copies of itself, as other textures have them.
namespace grid1vr::mirror_picture {

void HookDevice(IDirect3DDevice9* device) noexcept;
// What GRID asks for as it creates a texture; changed for the mirrors' picture.
void Create(UINT width, UINT height, UINT& levels, DWORD& usage) noexcept;
// `from`: where on the stack CreateTexture's return address is.
void Created(IDirect3DTexture9* texture, UINT width, UINT height, UINT levels, DWORD usage, const void* from) noexcept;

} // namespace grid1vr::mirror_picture
