#include "exposure.h"
#include "exposure_part.h"
#include "eye_shaders.h"
#include "stereo.h"
#include <MinHook.h>
#include <atomic>

extern "C" const unsigned grid1vr_slot_dev_DrawPrimitive;

namespace grid1vr::exposure {
namespace {

// The mod's own shader for the step in which GRID shrinks its picture to 32x32 (postprocess\type*.xml,
// "lum_32x32"), on the way to its average. Compiled from:
//   sampler2D picture : register(s0);
//   float4 place[3] : register(c216);
//   float4 main(float2 at : TEXCOORD0) : COLOR0 {
//       float4 sum = 0;
//       for(int i = 0; i < 4; ++i) {
//           float2 p = at + float2(i % 2 ? 1 : -1, i / 2 ? 1 : -1) / 128;
//           float3 h = place[0].xyz + p.x * place[1].xyz + p.y * place[2].xyz;
//           sum += tex2D(picture, clamp(h.xy / h.z, 0.004, 0.996));
//       }
//       return sum / 4;
//   }
constexpr DWORD kMeter[] = {
    0xFFFF0300, 0x05000051, 0xA00F0000, 0xBC000000, 0x3C000000, 0x3B83126F, 0x3F7EF9DB, 0x05000051, 0xA00F0001, 0x3E800000,
    0x00000000, 0x00000000, 0x00000000, 0x0200001F, 0x80000005, 0x90030000, 0x0200001F, 0x90000000, 0xA00F0800, 0x03000002,
    0x800F0000, 0xA0100000, 0x90440000, 0x02000001, 0x80070001, 0xA0E400D9, 0x04000004, 0x80070002, 0x80000000, 0x80E40001,
    0xA0E400D8, 0x04000004, 0x80070002, 0x80550000, 0xA0E400DA, 0x80E40002, 0x02000006, 0x80010000, 0x80AA0002, 0x03000005,
    0x80030000, 0x80000000, 0x80E40002, 0x0300000B, 0x80030002, 0x80E40000, 0xA0AA0000, 0x0300000A, 0x80030000, 0x80E40002,
    0xA0FF0000, 0x03000042, 0x800F0002, 0x80E40000, 0xA0E40800, 0x04000004, 0x80070000, 0x80AA0000, 0x80E40001, 0xA0E400D8,
    0x04000004, 0x80070000, 0x80FF0000, 0xA0E400DA, 0x80E40000, 0x02000006, 0x80040000, 0x80AA0000, 0x03000005, 0x80030000,
    0x80AA0000, 0x80E40000, 0x0300000B, 0x80030003, 0x80E40000, 0xA0AA0000, 0x0300000A, 0x80030000, 0x80E40003, 0xA0FF0000,
    0x03000042, 0x800F0000, 0x80E40000, 0xA0E40800, 0x03000002, 0x800F0000, 0x80E40000, 0x80E40002, 0x03000002, 0x800F0002,
    0xA0540000, 0x90440000, 0x04000004, 0x80070003, 0x80000002, 0x80E40001, 0xA0E400D8, 0x04000004, 0x80070003, 0x80550002,
    0xA0E400DA, 0x80E40003, 0x02000006, 0x80080001, 0x80AA0003, 0x03000005, 0x80030002, 0x80FF0001, 0x80E40003, 0x0300000B,
    0x80030003, 0x80E40002, 0xA0AA0000, 0x0300000A, 0x80030002, 0x80E40003, 0xA0FF0000, 0x03000042, 0x800F0003, 0x80E40002,
    0xA0E40800, 0x03000002, 0x800F0000, 0x80E40000, 0x80E40003, 0x04000004, 0x80070001, 0x80AA0002, 0x80E40001, 0xA0E400D8,
    0x04000004, 0x80070001, 0x80FF0002, 0xA0E400DA, 0x80E40001, 0x02000006, 0x80040001, 0x80AA0001, 0x03000005, 0x80030001,
    0x80AA0001, 0x80E40001, 0x0300000B, 0x80030002, 0x80E40001, 0xA0AA0000, 0x0300000A, 0x80030001, 0x80E40002, 0xA0FF0000,
    0x03000042, 0x800F0001, 0x80E40001, 0xA0E40800, 0x03000002, 0x800F0000, 0x80E40000, 0x80E40001, 0x03000005, 0x800F0800,
    0x80E40000, 0xA0000001, 0x0000FFFF};
constexpr UINT kFirstConstant = 216; // above all of GRID's (up to c64), below the eye shaders' (shader_rewrite.h)
constexpr UINT kSide = 32;
constexpr float kShape = 16.0f / 9; // of GRID's picture on a monitor

using DrawFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
DrawFn realDraw{};
IDirect3DPixelShader9* meter{};
Part part;
DWORD thread = 0; // the one that draws the first eye now
bool held = false;
float due = 0;

// The size and format of what is drawn into; GRID's picture effects are single triangles over all of it.
D3DSURFACE_DESC Target(IDirect3DDevice9* device) {
    D3DSURFACE_DESC size{};
    IDirect3DSurface9* target = nullptr;
    if(SUCCEEDED(device->GetRenderTarget(0, &target)) && target) {
        target->GetDesc(&size);
        target->Release();
    }
    return size;
}

#ifdef GRID1VR_TEST_HOOKS
std::atomic<int> telling{0};
float Half(WORD h) {
    const int exponent = h >> 10 & 31, fraction = h & 1023;
    const float value = exponent ? std::ldexp(1 + fraction / 1024.0f, exponent - 15) : std::ldexp(fraction / 1024.0f, -14);
    return h & 0x8000 ? -value : value;
}
// GRID keeps how much it lifts the picture in the green of one pixel.
void TellNow(IDirect3DDevice9* device) {
    static ULONGLONG last = 0;
    if(GetTickCount64() - last < 250) return;
    IDirect3DSurface9 *target = nullptr, *copy = nullptr;
    D3DLOCKED_RECT pixel{};
    if(SUCCEEDED(device->GetRenderTarget(0, &target)) && target &&
       SUCCEEDED(device->CreateOffscreenPlainSurface(1, 1, D3DFMT_A16B16G16R16F, D3DPOOL_SYSTEMMEM, &copy, nullptr)) &&
       SUCCEEDED(device->GetRenderTargetData(target, copy)) && SUCCEEDED(copy->LockRect(&pixel, nullptr, D3DLOCK_READONLY))) {
        Log("exposure: GRID lifts the picture %.3f times%s", Half(static_cast<const WORD*>(pixel.pBits)[1]), held ? " (held)" : "");
        copy->UnlockRect();
        last = GetTickCount64();
        --telling;
    }
    if(copy) copy->Release();
    if(target) target->Release();
}
#endif

HRESULT STDMETHODCALLTYPE HookDraw(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT start, UINT count) {
    const bool eye = thread && thread == GetCurrentThreadId();
#ifdef GRID1VR_TEST_HOOKS
    if(telling > 0 && count == 1 && !stereo::SecondEye()) {
        const D3DSURFACE_DESC size = Target(device);
        if(size.Width == 1 && size.Format == D3DFMT_A16B16G16R16F) {
            const HRESULT hr = realDraw(device, type, start, count);
            TellNow(device);
            return hr;
        }
    }
#endif
    if(!eye || count != 1 || part.seen <= 0) return realDraw(device, type, start, count);
    const D3DSURFACE_DESC size = Target(device);
    IDirect3DPixelShader9* const game = eye_shaders::Current();
    if(size.Width != kSide || size.Height != kSide || size.Format != D3DFMT_A8R8G8B8 || !game) return realDraw(device, type, start, count);
    device->SetPixelShader(meter);
    device->SetPixelShaderConstantF(kFirstConstant, part.place[0], UINT(std::size(part.place)));
    const HRESULT hr = realDraw(device, type, start, count);
    device->SetPixelShader(game);
    static bool told = false;
    if(!told) Log("exposure: the picture's brightness is taken where GRID's own camera looks (GRID1VR_EXPOSURE=0: from all an eye sees)");
    told = true;
    return hr;
}

} // namespace

void HookDevice(IDirect3DDevice9* device) noexcept {
    const Config& config = GetConfig();
    if(realDraw || config.probe) return; // a probe has the function itself
#ifndef GRID1VR_TEST_HOOKS
    if(!config.exposure) return;
#endif
    const bool eyes = config.vr && config.stereo && eye_shaders::Hooked();
#ifndef GRID1VR_TEST_HOOKS
    if(!eyes) return;
#endif
    if(eyes && FAILED(device->CreatePixelShader(kMeter, &meter))) {
        Log("exposure: taken from all an eye sees: Direct3D refused the shader");
        return;
    }
    void* draw = (*reinterpret_cast<void***>(device))[grid1vr_slot_dev_DrawPrimitive];
    MH_STATUS status = MH_CreateHook(draw, reinterpret_cast<void*>(&HookDraw), reinterpret_cast<void**>(&realDraw));
    if(status == MH_OK) status = MH_QueueEnableHook(draw);
    if(status == MH_OK) return;
    realDraw = nullptr;
    Log("exposure: taken from all an eye sees: DrawPrimitive could not be followed: %s", MH_StatusToString(status));
}

void Begin(const float (&game)[16], float fov, const float (&eyeWorld)[16], const vr::Eye& eye) noexcept {
    held = false;
    if(!realDraw || !meter || !GetConfig().exposure || !(fov > 0.1f && fov < 3)) return;
    const float tanY = std::tan(fov / 2);
    part = Find(game, tanY * kShape, tanY, eyeWorld, {eye.tanLeft, eye.tanRight, eye.tanUp, eye.tanDown});
    due += Pace(part.seen);
    held = due < 1;
    if(!held) due -= 1;
    thread = GetCurrentThreadId();
}

void End() noexcept { thread = 0; }
bool Held() noexcept { return held; }

#ifdef GRID1VR_TEST_HOOKS
void Tell(int times) noexcept { telling = times; }
#endif

} // namespace grid1vr::exposure
