#include "eye_shaders.h"
#include "exposure.h"
#include "shader_rewrite.h"
#include "stereo.h"
#include <MinHook.h>
#include <atomic>
#ifdef GRID1VR_TEST_HOOKS
#include "game_probe.h"
extern "C" const unsigned grid1vr_slot_dev_SetVertexShader;
#endif

extern "C" const unsigned grid1vr_slot_dev_CreatePixelShader, grid1vr_slot_dev_SetPixelShader, grid1vr_slot_dev_CreateVertexShader;

namespace grid1vr::eye_shaders {
namespace {

using shader_rewrite::Glow;
using CreateFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
using SetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DPixelShader9*);
using CreateVertexFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DVertexShader9**);
CreateFn realCreate{};
SetFn realSet{};
CreateVertexFn realCreateVertex{};
IDirect3DPixelShader9* current{};
bool hooked = false, hookedVertex = false;
std::atomic<bool> facing{false}; // some of the vertex shaders go by where the viewer is

// The game's shader and what takes its place in an eye. Added on the thread that loads the shaders, read on
// the one that draws. GRID has seven that find positions, two that move the exposure (nothing takes their
// place, in the second eye), and five with the strength of an effect.
enum class Kind { Position, Exposure, Effect };
struct Pair {
    std::atomic<IDirect3DPixelShader9*> game;
    IDirect3DPixelShader9* eye;
    IDirect3DPixelShader9* garage; // in the menus' garage; null: as elsewhere
    Kind kind;
};
Pair pairs[32];
std::atomic<unsigned> pairCount{0};
unsigned made[3]{}; // of each kind

// ps_3_0: def c219, -1, -1, -1, -1; mov r0, c219; texkill r0; mov oC0, c219
constexpr DWORD kNothing[] = {0xFFFF0300, 0x05000051, 0xA00F00DB, 0xBF800000, 0xBF800000, 0xBF800000, 0xBF800000, 0x02000001,
                              0x800F0000, 0xA0E400DB, 0x01000041, 0x800F0000, 0x02000001, 0x800F0800, 0xA0E400DB, 0x0000FFFF};

// What takes a shader's place; empty when that is the game's own, with the reason when it should not be.
std::vector<DWORD> EyeVersion(const DWORD* code, Kind& kind, const char** problem) {
    if(shader_rewrite::AdaptsExposure(code)) {
        kind = Kind::Exposure;
        return {std::begin(kNothing), std::end(kNothing)};
    }
    if(shader_rewrite::ReadsScreen(code)) {
        kind = Kind::Position;
        return shader_rewrite::ForEye(code, problem);
    }
    kind = Kind::Effect;
    return shader_rewrite::WithoutEffects(code, GetConfig().noBloom ? Glow::None : Glow::All, problem);
}

// GRID adds a soft picture to that of its garage, two fifths as strong. On the letters of the menus that looks like a lens out of focus.
IDirect3DPixelShader9* ForGarage(IDirect3DDevice9* device, const DWORD* code, Kind kind) {
    const char* problem = nullptr;
    IDirect3DPixelShader9* shader = nullptr;
    if(kind != Kind::Effect || !GetConfig().stereoMenus || GetConfig().noBloom) return nullptr;
    const std::vector<DWORD> sharp = shader_rewrite::WithoutEffects(code, Glow::Sharp, &problem);
    return !sharp.empty() && SUCCEEDED(realCreate(device, sharp.data(), &shader)) ? shader : nullptr;
}

void Add(IDirect3DDevice9* device, IDirect3DPixelShader9* game, const DWORD* code) {
    static constexpr const char* kWhat[] = {"finds positions on the screen", "adapts the picture's brightness", "has a picture effect"};
    const unsigned n = pairCount.load();
    const char* problem = nullptr;
    IDirect3DPixelShader9* eye = nullptr;
    Kind kind{};
    const std::vector<DWORD> version = EyeVersion(code, kind, &problem);
    if(version.empty() && !problem) return;
    if(n == std::size(pairs)) problem = "too many of them";
    else if(!version.empty() && FAILED(realCreate(device, version.data(), &eye))) problem = "Direct3D refused what takes its place";
    if(!eye) {
        Log("eye shaders: a shader that %s stays the game's in the eyes: %s", kWhat[int(kind)], problem ? problem : "unknown");
        return;
    }
    pairs[n].eye = eye;
    pairs[n].garage = ForGarage(device, code, kind);
    pairs[n].kind = kind;
    pairs[n].game.store(game);
    pairCount.store(n + 1);
    ++made[int(kind)];
}

HRESULT STDMETHODCALLTYPE HookCreate(IDirect3DDevice9* device, const DWORD* code, IDirect3DPixelShader9** out) {
    const HRESULT hr = realCreate(device, code, out);
    if(FAILED(hr) || !out || !*out || !code) return hr;
    for(unsigned i = 0, n = pairCount.load(); i < n; ++i) // a freed shader's address, used again
        if(pairs[i].game.load() == *out) pairs[i].game.store(nullptr);
    Add(device, *out, code);
#ifdef GRID1VR_TEST_HOOKS
    probe::PixelShaderCreated(*out, code);
#endif
    return hr;
}

HRESULT STDMETHODCALLTYPE HookSet(IDirect3DDevice9* device, IDirect3DPixelShader9* shader) {
#ifdef GRID1VR_TEST_HOOKS
    probe::PixelShaderSet(shader);
#endif
    current = shader;
    if(!shader || !stereo::Drawing()) return realSet(device, shader);
    for(unsigned i = 0, n = pairCount.load(); i < n; ++i) {
        const Pair& pair = pairs[i];
        if(pair.game.load() != shader) continue;
        if(pair.kind == Kind::Exposure && !stereo::SecondEye() && !exposure::Held()) break;
        if(pair.kind == Kind::Position) {
            float sx, sy, ox, oy;
            if(!stereo::EyeFrustum(sx, sy, ox, oy)) break;
            float values[shader_rewrite::kConstants][4];
            shader_rewrite::Constants(sx, sy, ox, oy, values);
            device->SetPixelShaderConstantF(shader_rewrite::kFirstConstant, values[0], shader_rewrite::kConstants);
            static unsigned told = 0; // one line per eye
            const unsigned bit = ox < 0 ? 1u : 2u;
            if(!(told & bit)) Log("eye shaders: the field of view's centre is at %.3f, %.3f", ox, oy);
            told |= bit;
        }
        static bool told = false;
        if(!told)
            Log("eye shaders: in use; %u find positions, %u adapt the picture's brightness (in the first eye), %u leave out an effect%s", made[int(Kind::Position)],
                made[int(Kind::Exposure)], made[int(Kind::Effect)], GetConfig().noBloom ? " (bloom too)" : "");
        told = true;
        shader = pair.garage && stereo::InGarage() ? pair.garage : pair.eye;
        break;
    }
    current = shader;
    return realSet(device, shader);
}

#ifdef GRID1VR_TEST_HOOKS
// The option "leaves 0": GRID's own again, to compare in the same moment.
using SetVertexFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DVertexShader9*);
SetVertexFn realSetVertex{};
struct {
    IDirect3DVertexShader9 *own, *game;
} compared[512]{}; // every track makes the programs of its trees anew
void Compare(IDirect3DDevice9* device, IDirect3DVertexShader9* shader, const DWORD* code, bool leaves) {
    for(auto& pair : compared) { // a freed shader's address, used again
        if(pair.own != shader) continue;
        pair.game->Release();
        pair = {};
    }
    if(!leaves) return;
    for(auto& pair : compared) {
        if(pair.own) continue;
        IDirect3DVertexShader9* game = nullptr;
        if(SUCCEEDED(realCreateVertex(device, code, &game))) pair = {shader, game};
        return;
    }
    Log("test: too many programs of leaves to compare them with GRID's");
}
HRESULT STDMETHODCALLTYPE HookSetVertex(IDirect3DDevice9* device, IDirect3DVertexShader9* shader) {
    static bool game = false; // what is told of
    if(shader && (!GetConfig().leaves || game))
        for(const auto& pair : compared) {
            if(pair.own != shader) continue;
            if(game == GetConfig().leaves) Log(game ? "test: leaves and plants are drawn the mod's way again" : "test: leaves and plants are drawn as GRID has them");
            game = !GetConfig().leaves;
            return realSetVertex(device, game ? pair.game : shader);
        }
    return realSetVertex(device, shader);
}
#endif

// The second kind needs what stereo.cpp tells of each picture: without that the game's stay.
HRESULT STDMETHODCALLTYPE HookCreateVertex(IDirect3DDevice9* device, const DWORD* code, IDirect3DVertexShader9** out) {
    static constexpr const char* kWhat[] = {"smoke and dust", "leaves and plants"};
    static unsigned replaced[2]{};
    const Config& config = GetConfig();
    const char* problem = nullptr;
    std::vector<DWORD> own;
    int kind = 0;
    if(config.particles) own = shader_rewrite::WithDepth(code, &problem);
    if(own.empty() && !problem && config.leaves && !stereo::Unavailable()) {
        kind = 1;
        own = shader_rewrite::FacingViewer(code, &problem);
    }
    HRESULT hr = own.empty() ? E_FAIL : realCreateVertex(device, own.data(), out);
    if(FAILED(hr) && !own.empty()) problem = "Direct3D refused what takes its place";
    if(problem) Log("eye shaders: a shader for %s stays the game's: %s", kWhat[kind], problem);
    if(SUCCEEDED(hr)) {
        if(kind) facing = true;
        if(++replaced[kind] <= 8) Log("eye shaders: one of its own for %s (%u)", kWhat[kind], replaced[kind]);
    } else {
        hr = realCreateVertex(device, code, out);
    }
#ifdef GRID1VR_TEST_HOOKS
    if(SUCCEEDED(hr) && out && code) probe::VertexShaderCreated(*out, code);
    if(SUCCEEDED(hr) && out && *out && realSetVertex) Compare(device, *out, code, kind == 1 && !own.empty());
#endif
    return hr;
}

void HookVertexShaders(IDirect3DDevice9* device) {
    void* create = (*reinterpret_cast<void***>(device))[grid1vr_slot_dev_CreateVertexShader];
    MH_STATUS status = MH_CreateHook(create, reinterpret_cast<void*>(&HookCreateVertex), reinterpret_cast<void**>(&realCreateVertex));
    if(status == MH_OK) status = MH_QueueEnableHook(create);
    hookedVertex = status == MH_OK;
    if(!hookedVertex) Log("eye shaders: the device's function for vertex shaders could not be hooked: %s", MH_StatusToString(status));
#ifdef GRID1VR_TEST_HOOKS
    if(GetConfig().probe) return; // which has that function itself
    void* set = (*reinterpret_cast<void***>(device))[grid1vr_slot_dev_SetVertexShader];
    if(MH_CreateHook(set, reinterpret_cast<void*>(&HookSetVertex), reinterpret_cast<void**>(&realSetVertex)) != MH_OK || MH_QueueEnableHook(set) != MH_OK) realSetVertex = nullptr;
#endif
}

} // namespace

bool Hooked() noexcept { return hooked; }
bool HookedVertex() noexcept { return hookedVertex; }
IDirect3DPixelShader9* Current() noexcept { return current; }

void Viewer(IDirect3DDevice9* device, const float* place) noexcept {
    if(!facing) return;
    const float value[4] = {place[0], place[1], place[2], 0};
    device->SetVertexShaderConstantF(shader_rewrite::kViewer, value, 1);
}

void HookDevice(IDirect3DDevice9* device) noexcept {
    static bool done = false;
    const Config& config = GetConfig();
    if(done || !config.vr || !config.stereo) return;
    done = true;
    HookVertexShaders(device);
    wchar_t off[4]{}; // GRID1VR_EYE_SHADERS=0: the game's pixel shaders in the eyes too (to compare)
    if(GetEnvironmentVariableW(L"GRID1VR_EYE_SHADERS", off, 4) && off[0] == L'0') {
        Log("eye shaders: off, the game's shaders draw both eyes");
        return;
    }
    void** table = *reinterpret_cast<void***>(device);
    void* create = table[grid1vr_slot_dev_CreatePixelShader];
    void* set = table[grid1vr_slot_dev_SetPixelShader];
    MH_STATUS status = MH_CreateHook(create, reinterpret_cast<void*>(&HookCreate), reinterpret_cast<void**>(&realCreate));
    if(status == MH_OK) status = MH_CreateHook(set, reinterpret_cast<void*>(&HookSet), reinterpret_cast<void**>(&realSet));
    if(status == MH_OK) status = MH_QueueEnableHook(set);
    if(status == MH_OK) status = MH_QueueEnableHook(create);
    hooked = status == MH_OK;
    if(!hooked) Log("eye shaders: the device's functions could not be hooked: %s", MH_StatusToString(status));
}

} // namespace grid1vr::eye_shaders
