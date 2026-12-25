#include "mirror_picture.h"
#include "common.h"
#include <MinHook.h>

extern "C" extern const unsigned grid1vr_slot_dev_SetTexture, grid1vr_slot_dev_SetSamplerState, grid1vr_slot_dev_DrawIndexedPrimitive;

namespace grid1vr::mirror_picture {
namespace {

// Where the engine has Direct3D create a texture, the start of that function, and where it is called. The engine's
// own description of the texture is on the stack twice, as far from CreateTexture's return address as said here:
// among the registers that function keeps, and as an argument of its caller. It has the texture's size, and how it
// is sampled where it is drawn smaller than it is.
struct Makes {
    build::Site create, start, call;
};
constexpr Makes kMakes[build::Count] = {{{0xBA8375, "ff d1 50 e8 93 16 03 00 8b 44 24 28 83 c4 04 85"},
                                         {0xBA8230, "83 ec 08 53 55 56 8b 74 24 1c 8b 46 38 d1 e8 57 8b f9 8a c8"},
                                         {0xBA88F0, "8b cd e8 39 f9 ff ff 8b 56 38 d1 ea f6 c2 01"}}};
constexpr unsigned kCreateLength = 2, kCallLength = 7, kDescription = 0x2C, kCaller = 0x40, kDescriptionThere = 0x68;
constexpr unsigned kWidth = 0x44, kHeight = 0x48, kSmaller = 0x68;
constexpr DWORD kSmooth = 1, kSmoothWithCopies = 5;

// The mirrors' picture: four times as wide as high, as nothing else that GRID draws into.
bool Mirrors(UINT width, UINT height, DWORD usage) { return usage & D3DUSAGE_RENDERTARGET && width >= 512 && width == height * 4; }

IDirect3DBaseTexture9* picture{};

#ifdef GRID1VR_TEST_HOOKS
// How GRID samples it, told once for each way.
using SetTextureFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
using SetSamplerFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
using DrawFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
SetTextureFn realSetTexture{};
SetSamplerFn realSetSampler{};
DrawFn realDraw{};
DWORD sampler[16][14]{};
int stage = -1;

HRESULT STDMETHODCALLTYPE HookSetTexture(IDirect3DDevice9* device, DWORD at, IDirect3DBaseTexture9* texture) {
    if(at < 16) {
        if(texture && texture == picture) stage = int(at);
        else if(stage == int(at)) stage = -1;
    }
    return realSetTexture(device, at, texture);
}
HRESULT STDMETHODCALLTYPE HookSetSampler(IDirect3DDevice9* device, DWORD at, D3DSAMPLERSTATETYPE type, DWORD value) {
    if(at < 16 && unsigned(type) < 14) sampler[at][type] = value;
    return realSetSampler(device, at, type, value);
}
HRESULT STDMETHODCALLTYPE HookDraw(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT base, UINT lowest, UINT vertices, UINT start, UINT count) {
    if(stage >= 0) {
        static DWORD told[8]{};
        static unsigned ways = 0;
        const DWORD* s = sampler[stage];
        const DWORD way = 1u << 31 | s[D3DSAMP_MAGFILTER] | s[D3DSAMP_MINFILTER] << 4 | s[D3DSAMP_MIPFILTER] << 8 | s[D3DSAMP_MAXANISOTROPY] << 12 | s[D3DSAMP_MAXMIPLEVEL] << 20;
        bool known = ways == ARRAYSIZE(told);
        for(unsigned i = 0; i < ways; ++i) known |= told[i] == way;
        if(!known) {
            told[ways++] = way;
            Log("mirrors: drawn with stage %d, filters: larger %lu, smaller %lu, copies %lu; anisotropy %lu, first copy %lu, bias %08lx", stage, s[D3DSAMP_MAGFILTER], s[D3DSAMP_MINFILTER],
                s[D3DSAMP_MIPFILTER], s[D3DSAMP_MAXANISOTROPY], s[D3DSAMP_MAXMIPLEVEL], s[D3DSAMP_MIPMAPLODBIAS]);
        }
    }
    return realDraw(device, type, base, lowest, vertices, start, count);
}
#endif

bool Copies() {
    wchar_t off[4]{}; // GRID1VR_MIRROR_COPIES=0: as GRID makes it (to compare)
    static const bool on = !(GetEnvironmentVariableW(L"GRID1VR_MIRROR_COPIES", off, 4) && off[0] == L'0') && GetConfig().vr && GetConfig().stereo;
    return on;
}

// The engine sets a texture's filters from its description each time it draws with it. The mirrors' picture has
// none for smaller copies, as GRID makes none.
void UseCopies(const void* from, UINT width, UINT height) {
    static const Makes* makes = GetHost().supported && build::MatchesAll("mirrors", &ForBuild(kMakes)->create, 3) ? ForBuild(kMakes) : nullptr;
    const auto stack = static_cast<const BYTE*>(from);
    if(!makes || *reinterpret_cast<const uintptr_t*>(stack) != makes->create.at + kCreateLength ||
       *reinterpret_cast<const uintptr_t*>(stack + kCaller) != makes->call.at + kCallLength)
        return;
    BYTE* description = *reinterpret_cast<BYTE* const*>(stack + kDescription);
    if(description != *reinterpret_cast<BYTE* const*>(stack + kDescriptionThere) || !description ||
       *reinterpret_cast<const UINT*>(description + kWidth) != width || *reinterpret_cast<const UINT*>(description + kHeight) != height) {
        Log("mirrors: the engine's description of their picture is not where it should be");
        return;
    }
    DWORD& smaller = *reinterpret_cast<DWORD*>(description + kSmaller);
    if(smaller == kSmooth) smaller = kSmoothWithCopies;
    else Log("mirrors: sampled in another way than known (%lu)", smaller);
}

} // namespace

void HookDevice(IDirect3DDevice9* device) noexcept {
#ifdef GRID1VR_TEST_HOOKS
    wchar_t on[4]{};
    if(!GetEnvironmentVariableW(L"GRID1VR_TEST_MIRRORS", on, 4) || on[0] != L'1') return;
    void** table = *reinterpret_cast<void***>(device);
    const struct { unsigned slot; void* detour; void** original; } hooks[] = {
        {grid1vr_slot_dev_SetTexture, reinterpret_cast<void*>(&HookSetTexture), reinterpret_cast<void**>(&realSetTexture)},
        {grid1vr_slot_dev_SetSamplerState, reinterpret_cast<void*>(&HookSetSampler), reinterpret_cast<void**>(&realSetSampler)},
        {grid1vr_slot_dev_DrawIndexedPrimitive, reinterpret_cast<void*>(&HookDraw), reinterpret_cast<void**>(&realDraw)}};
    for(const auto& h : hooks) {
        MH_STATUS status = MH_CreateHook(table[h.slot], h.detour, h.original);
        if(status == MH_OK) status = MH_QueueEnableHook(table[h.slot]);
        if(status != MH_OK) Log("mirrors: not watched: %s", MH_StatusToString(status));
    }
#else
    (void)device;
#endif
}

void Create(UINT width, UINT height, UINT& levels, DWORD& usage) noexcept {
    if(levels != 1 || !Mirrors(width, height, usage) || !Copies()) return;
    levels = 0;
    usage |= D3DUSAGE_AUTOGENMIPMAP;
}

void Created(IDirect3DTexture9* texture, UINT width, UINT height, [[maybe_unused]] UINT levels, DWORD usage, const void* from) noexcept {
#ifdef GRID1VR_TEST_HOOKS
    if(usage & D3DUSAGE_RENDERTARGET) Log("render target texture %ux%u, %u levels, usage %lx", width, height, levels, usage);
#endif
    if(!Mirrors(width, height, usage)) return;
    picture = texture;
    if(usage & D3DUSAGE_AUTOGENMIPMAP) UseCopies(from, width, height);
    Log("mirrors: their picture has %ux%u points%s", width, height, usage & D3DUSAGE_AUTOGENMIPMAP ? " and smaller copies" : "");
}

} // namespace grid1vr::mirror_picture
