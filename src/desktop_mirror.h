#pragma once
#include <d3d9.h>
#include <wrl/client.h>
#include <initializer_list>

namespace grid1vr::vr {

// Draws the texture's source rectangle into destination (or the whole back
// buffer) opaque, or with overlay as a premultiplied overlay.
inline HRESULT DrawDesktopMirror(IDirect3DDevice9* device, IDirect3DSurface9* back,
                                const D3DSURFACE_DESC& desc, IDirect3DTexture9* texture,
                                UINT eyeWidth, UINT eyeHeight, const RECT& source,
                                Microsoft::WRL::ComPtr<IDirect3DStateBlock9>& state,
                                const RECT* destination = nullptr, IDirect3DPixelShader9* shader = nullptr,
                                bool overlay = false) {
    Microsoft::WRL::ComPtr<IDirect3DSurface9> previousTarget, previousDepth;
    HRESULT captured = device->GetRenderTarget(0, &previousTarget);
    if(FAILED(captured)) return captured;
    device->GetDepthStencilSurface(&previousDepth); // a non-depth target may be current
    D3DVIEWPORT9 previousViewport{};
    captured = device->GetViewport(&previousViewport);
    if(FAILED(captured)) return captured;
    if(!state) {
        captured = device->CreateStateBlock(D3DSBT_ALL, &state);
        if(FAILED(captured)) return captured;
    }
    captured = state->Capture();
    if(FAILED(captured)) return captured;
    const float left = float(source.left) / eyeWidth, right = float(source.right) / eyeWidth;
    const float top = float(source.top) / eyeHeight, bottom = float(source.bottom) / eyeHeight;
    const RECT full{0,0,LONG(desc.Width),LONG(desc.Height)};
    const auto& rect = destination ? *destination : full;
    const float x0 = rect.left - 0.5f, y0 = rect.top - 0.5f, x = rect.right - 0.5f, y = rect.bottom - 0.5f;
    struct Vertex { float x, y, z, rhw, u, v; };
    const Vertex quad[] = {{x0, y0, 0, 1, left, top}, {x, y0, 0, 1, right, top},
                           {x0, y, 0, 1, left, bottom}, {x, y, 0, 1, right, bottom}};
    const D3DVIEWPORT9 viewport{0, 0, desc.Width, desc.Height, 0, 1};
    device->SetDepthStencilSurface(nullptr);
    HRESULT result = device->SetRenderTarget(0, back);
    if(SUCCEEDED(result)) result = device->SetViewport(&viewport);
    if(SUCCEEDED(result)) result = device->BeginScene();
    if(SUCCEEDED(result)) {
        device->SetVertexShader(nullptr);
        device->SetPixelShader(shader);
        device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        for(const auto renderState : {D3DRS_ZENABLE, D3DRS_STENCILENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE,
                                      D3DRS_FOGENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_CLIPPLANEENABLE, D3DRS_SRGBWRITEENABLE})
            device->SetRenderState(renderState, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        device->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf);
        device->SetRenderState(D3DRS_TEXTUREFACTOR, 0xffffffff);
        result = device->SetTexture(0, texture);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, overlay ? D3DTA_TEXTURE : D3DTA_TFACTOR);
        if(overlay) {
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
            device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        }
        device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
        if(SUCCEEDED(result)) result = device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
        const HRESULT ended = device->EndScene();
        if(SUCCEEDED(result)) result = ended;
    }
    device->SetRenderTarget(0, previousTarget.Get());
    device->SetDepthStencilSurface(previousDepth.Get());
    state->Apply();
    device->SetViewport(&previousViewport);
    return result;
}

} // namespace grid1vr::vr
