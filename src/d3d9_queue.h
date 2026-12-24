#pragma once
#include <d3d9.h>
#include <wrl/client.h>

namespace grid1vr {

// Has Direct3D 9 carry out what it has queued.
//
// Direct3D 9 on 12 takes a texture back from Direct3D 12 (ReturnUnderlyingResource) by a command in that
// queue. When the texture is let go before the command's turn, Windows' own d3d9on12.dll crashes at it, later
// and on whichever thread that is. So this comes after the last return of a texture that may go soon.
inline void FlushQueue(IDirect3DDevice9* device) noexcept {
    Microsoft::WRL::ComPtr<IDirect3DQuery9> query;
    if(device && SUCCEEDED(device->CreateQuery(D3DQUERYTYPE_EVENT, &query)) && SUCCEEDED(query->Issue(D3DISSUE_END))) query->GetData(nullptr, 0, D3DGETDATA_FLUSH);
}
inline void FlushQueue(IDirect3DResource9* resource) noexcept {
    Microsoft::WRL::ComPtr<IDirect3DDevice9> device;
    if(resource && SUCCEEDED(resource->GetDevice(&device))) FlushQueue(device.Get());
}

} // namespace grid1vr
