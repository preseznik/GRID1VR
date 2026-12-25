#include "hud_blend.h"
#include "common.h"
#include <MinHook.h>
#include <intrin.h>

extern "C" extern const unsigned grid1vr_slot_dev_SetRenderState;
extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace grid1vr::hud_blend {
namespace {

using SetState = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
SetState real{};

// What GRID has set, from what Direct3D begins with. The device can't be asked: GRID has a "pure" one.
struct States {
    DWORD blend = FALSE, source = D3DBLEND_ONE, dest = D3DBLEND_ZERO, op = D3DBLENDOP_ADD, write = 0xf;
    DWORD separate = FALSE, sourceAlpha = D3DBLEND_ONE, destAlpha = D3DBLEND_ZERO, opAlpha = D3DBLENDOP_ADD;
    DWORD cull = D3DCULL_CCW, factor = 0xffffffff;
};
States game;
bool active = false, shaded = false;

DWORD* Place(D3DRENDERSTATETYPE state) {
    switch(state) {
    case D3DRS_ALPHABLENDENABLE: return &game.blend;
    case D3DRS_SRCBLEND: return &game.source;
    case D3DRS_DESTBLEND: return &game.dest;
    case D3DRS_BLENDOP: return &game.op;
    case D3DRS_COLORWRITEENABLE: return &game.write;
    case D3DRS_SEPARATEALPHABLENDENABLE: return &game.separate;
    case D3DRS_SRCBLENDALPHA: return &game.sourceAlpha;
    case D3DRS_DESTBLENDALPHA: return &game.destAlpha;
    case D3DRS_BLENDOPALPHA: return &game.opAlpha;
    case D3DRS_CULLMODE: return &game.cull;
    case D3DRS_BLENDFACTOR: return &game.factor;
    default: return nullptr;
    }
}

// The mod's own drawing keeps and restores the device's states by itself.
bool FromMod(const void* caller) {
    static const BYTE* const image = reinterpret_cast<const BYTE*>(&__ImageBase);
    static const size_t size = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + __ImageBase.e_lfanew)->OptionalHeader.SizeOfImage;
    return size_t(static_cast<const BYTE*>(caller) - image) < size;
}

// Whatever lets some of what is behind through covers as much as its own alpha says; light that is only added
// covers nothing.
void Cover(IDirect3DDevice9* device) {
    const bool light = game.blend && game.dest == D3DBLEND_ONE;
    real(device, D3DRS_SRCBLENDALPHA, light ? D3DBLEND_ZERO : D3DBLEND_ONE);
    real(device, D3DRS_DESTBLENDALPHA, light ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA);
}

DWORD WithAlpha(DWORD write) { return write & 7 ? write | 8 : write; }

#ifdef GRID1VR_TEST_HOOKS
void Note() {
    static DWORD seen[40]{};
    static unsigned count = 0;
    const DWORD now = game.blend | game.source << 1 | game.dest << 6 | game.op << 11 | game.write << 14 | game.separate << 18 | 1u << 31;
    for(unsigned i = 0; i < count; ++i) if(seen[i] == now) return;
    if(count == ARRAYSIZE(seen)) return;
    seen[count++] = now;
    Log("HUD blending: %s, source %lu, behind %lu, operation %lu, writes %lx, alpha apart %lu (%lu, %lu)", game.blend ? "on" : "off", game.source, game.dest, game.op, game.write,
        game.separate, game.sourceAlpha, game.destAlpha);
}
#endif

HRESULT STDMETHODCALLTYPE HookSet(IDirect3DDevice9* device, D3DRENDERSTATETYPE state, DWORD value) {
    DWORD* place = Place(state);
    if(!place || FromMod(_ReturnAddress())) return real(device, state, value);
    *place = value;
    if(!active || state == D3DRS_CULLMODE || state == D3DRS_BLENDFACTOR) return real(device, state, value);
#ifdef GRID1VR_TEST_HOOKS
    Note();
#endif
    switch(state) {
    case D3DRS_SEPARATEALPHABLENDENABLE:
    case D3DRS_SRCBLENDALPHA:
    case D3DRS_DESTBLENDALPHA:
    case D3DRS_BLENDOPALPHA: return D3D_OK; // End sets it
    case D3DRS_COLORWRITEENABLE: return real(device, state, WithAlpha(value));
    default: {
        const HRESULT hr = real(device, state, value);
        Cover(device);
        return hr;
    }
    }
}

} // namespace

void HookDevice(IDirect3DDevice9* device) noexcept {
    if(real || !GetConfig().vr || !GetConfig().stereo) return;
    void* set = (*reinterpret_cast<void***>(device))[grid1vr_slot_dev_SetRenderState];
    MH_STATUS status = MH_CreateHook(set, reinterpret_cast<void*>(&HookSet), reinterpret_cast<void**>(&real));
    if(status == MH_OK) status = MH_QueueEnableHook(set);
    if(status == MH_OK) return;
    real = nullptr;
    Log("HUD: its half transparent parts will be too faint: SetRenderState could not be followed: %s", MH_StatusToString(status));
}

void Forget() noexcept { game = {}; }

void Begin(IDirect3DDevice9* device) noexcept {
    if(!real) return;
    active = true;
    real(device, D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
    real(device, D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
    real(device, D3DRS_COLORWRITEENABLE, WithAlpha(game.write));
    Cover(device);
}

void End(IDirect3DDevice9* device) noexcept {
    if(!active) return;
    active = false;
    real(device, D3DRS_SEPARATEALPHABLENDENABLE, game.separate);
    real(device, D3DRS_SRCBLENDALPHA, game.sourceAlpha);
    real(device, D3DRS_DESTBLENDALPHA, game.destAlpha);
    real(device, D3DRS_BLENDOPALPHA, game.opAlpha);
    real(device, D3DRS_COLORWRITEENABLE, game.write);
}

DWORD Cull() noexcept { return real ? game.cull : 0; }

void Shade(IDirect3DDevice9* device, unsigned percent) noexcept {
    if(!real || active || game.blend || percent >= 100) return;
    shaded = true;
    const DWORD level = percent * 255 / 100;
    real(device, D3DRS_ALPHABLENDENABLE, TRUE);
    real(device, D3DRS_SRCBLEND, D3DBLEND_BLENDFACTOR);
    real(device, D3DRS_DESTBLEND, D3DBLEND_ZERO);
    real(device, D3DRS_BLENDOP, D3DBLENDOP_ADD);
    real(device, D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    real(device, D3DRS_BLENDFACTOR, D3DCOLOR_ARGB(255, level, level, level)); // alpha as the shader has it
}

void Unshade(IDirect3DDevice9* device) noexcept {
    if(!shaded) return;
    shaded = false;
    real(device, D3DRS_ALPHABLENDENABLE, game.blend);
    real(device, D3DRS_SRCBLEND, game.source);
    real(device, D3DRS_DESTBLEND, game.dest);
    real(device, D3DRS_BLENDOP, game.op);
    real(device, D3DRS_SEPARATEALPHABLENDENABLE, game.separate);
    real(device, D3DRS_BLENDFACTOR, game.factor);
}

} // namespace grid1vr::hud_blend
