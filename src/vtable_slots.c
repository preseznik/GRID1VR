/* COM vtable slot numbers taken from the SDK's C declarations, so the proxy never hard-codes
   them. Compiled as C with CINTERFACE; the values are read by device_hooks.cpp. */
#define CINTERFACE
#include <windows.h>
#include <d3d9.h>
#include <stddef.h>

#define SLOT(type, method) (unsigned)(offsetof(type##Vtbl, method) / sizeof(void*))

const unsigned grid1vr_slot_d3d9_CreateDevice = SLOT(IDirect3D9, CreateDevice);
const unsigned grid1vr_slot_d3d9_GetAdapterModeCount = SLOT(IDirect3D9, GetAdapterModeCount);
const unsigned grid1vr_slot_d3d9_EnumAdapterModes = SLOT(IDirect3D9, EnumAdapterModes);
const unsigned grid1vr_slot_dev_Reset = SLOT(IDirect3DDevice9, Reset);
const unsigned grid1vr_slot_dev_Present = SLOT(IDirect3DDevice9, Present);
const unsigned grid1vr_slot_dev_SetRenderTarget = SLOT(IDirect3DDevice9, SetRenderTarget);
const unsigned grid1vr_slot_dev_CreateTexture = SLOT(IDirect3DDevice9, CreateTexture);
const unsigned grid1vr_slot_texture_LockRect = SLOT(IDirect3DTexture9, LockRect);
const unsigned grid1vr_slot_texture_UnlockRect = SLOT(IDirect3DTexture9, UnlockRect);
const unsigned grid1vr_slot_surface_LockRect = SLOT(IDirect3DSurface9, LockRect);
const unsigned grid1vr_slot_surface_UnlockRect = SLOT(IDirect3DSurface9, UnlockRect);
const unsigned grid1vr_slot_vertices_Lock = SLOT(IDirect3DVertexBuffer9, Lock);
const unsigned grid1vr_slot_indices_Lock = SLOT(IDirect3DIndexBuffer9, Lock);
const unsigned grid1vr_slot_dev_CreateVertexBuffer = SLOT(IDirect3DDevice9, CreateVertexBuffer);
const unsigned grid1vr_slot_dev_CreateIndexBuffer = SLOT(IDirect3DDevice9, CreateIndexBuffer);
const unsigned grid1vr_slot_dev_CreateRenderTarget = SLOT(IDirect3DDevice9, CreateRenderTarget);
const unsigned grid1vr_slot_dev_CreateDepthStencilSurface = SLOT(IDirect3DDevice9, CreateDepthStencilSurface);
const unsigned grid1vr_slot_dev_CreateOffscreenPlainSurface = SLOT(IDirect3DDevice9, CreateOffscreenPlainSurface);
const unsigned grid1vr_slot_dev_SetDepthStencilSurface = SLOT(IDirect3DDevice9, SetDepthStencilSurface);
const unsigned grid1vr_slot_dev_SetViewport = SLOT(IDirect3DDevice9, SetViewport);
const unsigned grid1vr_slot_dev_Clear = SLOT(IDirect3DDevice9, Clear);
const unsigned grid1vr_slot_dev_StretchRect = SLOT(IDirect3DDevice9, StretchRect);
const unsigned grid1vr_slot_dev_BeginScene = SLOT(IDirect3DDevice9, BeginScene);
const unsigned grid1vr_slot_dev_CreateVertexShader = SLOT(IDirect3DDevice9, CreateVertexShader);
const unsigned grid1vr_slot_dev_SetVertexShader = SLOT(IDirect3DDevice9, SetVertexShader);
const unsigned grid1vr_slot_dev_SetVertexShaderConstantF = SLOT(IDirect3DDevice9, SetVertexShaderConstantF);
const unsigned grid1vr_slot_dev_SetTexture = SLOT(IDirect3DDevice9, SetTexture);
const unsigned grid1vr_slot_dev_SetRenderState = SLOT(IDirect3DDevice9, SetRenderState);
const unsigned grid1vr_slot_dev_SetSamplerState = SLOT(IDirect3DDevice9, SetSamplerState);
const unsigned grid1vr_slot_dev_DrawIndexedPrimitive = SLOT(IDirect3DDevice9, DrawIndexedPrimitive);
const unsigned grid1vr_slot_dev_DrawPrimitive = SLOT(IDirect3DDevice9, DrawPrimitive);
const unsigned grid1vr_slot_dev_DrawPrimitiveUP = SLOT(IDirect3DDevice9, DrawPrimitiveUP);
const unsigned grid1vr_slot_dev_DrawIndexedPrimitiveUP = SLOT(IDirect3DDevice9, DrawIndexedPrimitiveUP);
const unsigned grid1vr_slot_dev_CreatePixelShader = SLOT(IDirect3DDevice9, CreatePixelShader);
const unsigned grid1vr_slot_dev_SetPixelShader = SLOT(IDirect3DDevice9, SetPixelShader);
const unsigned grid1vr_slot_dev_SetPixelShaderConstantF = SLOT(IDirect3DDevice9, SetPixelShaderConstantF);
