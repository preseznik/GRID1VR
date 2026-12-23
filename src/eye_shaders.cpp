#include "eye_shaders.h"
#include "shader_rewrite.h"
#include "stereo.h"
#include <MinHook.h>
#include <atomic>
#ifdef GRID1VR_TEST_HOOKS
#include "game_probe.h"
#endif

extern "C" const unsigned grid1vr_slot_dev_CreatePixelShader, grid1vr_slot_dev_SetPixelShader;

namespace grid1vr::eye_shaders {
namespace {

using CreateFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
using SetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DPixelShader9*);
CreateFn realCreate{};
SetFn realSet{};
bool hooked = false;

// The game's shader and its version for an eye. Added on the thread that loads the shaders, read on
// the one that draws; GRID has seven of them.
struct Pair {
    std::atomic<IDirect3DPixelShader9*> game;
    IDirect3DPixelShader9* eye;
};
Pair pairs[32];
std::atomic<unsigned> pairCount{0};

void Add(IDirect3DDevice9* device, IDirect3DPixelShader9* game, const DWORD* code) {
    const unsigned n = pairCount.load();
    const char* problem = nullptr;
    IDirect3DPixelShader9* eye = nullptr;
    if(n == std::size(pairs)) problem = "too many of them";
    else {
        const std::vector<DWORD> changed = shader_rewrite::ForEye(code, &problem);
        if(!changed.empty() && FAILED(realCreate(device, changed.data(), &eye))) problem = "Direct3D refused the changed shader";
    }
    if(!eye) {
        Log("eye shaders: a shader that finds positions on the screen stays the game's: %s", problem ? problem : "unknown");
        return;
    }
    pairs[n].eye = eye;
    pairs[n].game.store(game);
    pairCount.store(n + 1);
    Log("eye shaders: %u with a version for each eye", n + 1);
}

HRESULT STDMETHODCALLTYPE HookCreate(IDirect3DDevice9* device, const DWORD* code, IDirect3DPixelShader9** out) {
    const HRESULT hr = realCreate(device, code, out);
    if(FAILED(hr) || !out || !*out || !code) return hr;
    for(unsigned i = 0, n = pairCount.load(); i < n; ++i) // a freed shader's address, used again
        if(pairs[i].game.load() == *out) pairs[i].game.store(nullptr);
    if(shader_rewrite::ReadsScreen(code)) Add(device, *out, code);
#ifdef GRID1VR_TEST_HOOKS
    probe::PixelShaderCreated(*out, code);
#endif
    return hr;
}

HRESULT STDMETHODCALLTYPE HookSet(IDirect3DDevice9* device, IDirect3DPixelShader9* shader) {
#ifdef GRID1VR_TEST_HOOKS
    probe::PixelShaderSet(shader);
#endif
    if(!shader || !stereo::Drawing()) return realSet(device, shader);
    for(unsigned i = 0, n = pairCount.load(); i < n; ++i) {
        if(pairs[i].game.load() != shader) continue;
        float sx, sy, ox, oy;
        if(!stereo::EyeFrustum(sx, sy, ox, oy)) break;
        float values[shader_rewrite::kConstants][4];
        shader_rewrite::Constants(sx, sy, ox, oy, values);
        device->SetPixelShaderConstantF(shader_rewrite::kFirstConstant, values[0], shader_rewrite::kConstants);
        static unsigned told = 0; // one line per eye
        const unsigned bit = ox < 0 ? 1u : 2u;
        if(!(told & bit)) Log("eye shaders: in use, field of view's centre at %.3f, %.3f", ox, oy);
        told |= bit;
        shader = pairs[i].eye;
        break;
    }
    return realSet(device, shader);
}

} // namespace

bool Hooked() noexcept { return hooked; }

void HookDevice(IDirect3DDevice9* device) noexcept {
    static bool done = false;
    const Config& config = GetConfig();
    if(done || !config.vr || !config.stereo) return;
    done = true;
    wchar_t off[4]{}; // GRID1VR_EYE_SHADERS=0: the game's shaders in the eyes too (to compare)
    if(GetEnvironmentVariableW(L"GRID1VR_EYE_SHADERS", off, 4) && off[0] == L'0') {
        Log("eye shaders: off, the game's shaders draw both eyes");
        return;
    }
    void** table = *reinterpret_cast<void***>(device);
    void* create = table[grid1vr_slot_dev_CreatePixelShader];
    void* set = table[grid1vr_slot_dev_SetPixelShader];
    MH_STATUS status = MH_CreateHook(create, reinterpret_cast<void*>(&HookCreate), reinterpret_cast<void**>(&realCreate));
    if(status == MH_OK) status = MH_CreateHook(set, reinterpret_cast<void*>(&HookSet), reinterpret_cast<void**>(&realSet));
    if(status == MH_OK) status = MH_EnableHook(set);
    if(status == MH_OK) status = MH_EnableHook(create);
    hooked = status == MH_OK;
    if(!hooked) Log("eye shaders: the device's functions could not be hooked: %s", MH_StatusToString(status));
}

} // namespace grid1vr::eye_shaders
