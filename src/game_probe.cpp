#include "game_probe.h"
#include "eye_shaders.h"
#include <MinHook.h>
#include <intrin.h>
#include <cstdarg>
#include <cstdio>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" {
extern const unsigned grid1vr_slot_dev_SetRenderTarget, grid1vr_slot_dev_SetDepthStencilSurface, grid1vr_slot_dev_SetViewport,
    grid1vr_slot_dev_Clear, grid1vr_slot_dev_StretchRect, grid1vr_slot_dev_CreateVertexShader, grid1vr_slot_dev_SetVertexShader,
    grid1vr_slot_dev_CreatePixelShader, grid1vr_slot_dev_SetPixelShader, grid1vr_slot_dev_SetVertexShaderConstantF,
    grid1vr_slot_dev_SetPixelShaderConstantF, grid1vr_slot_dev_DrawIndexedPrimitive, grid1vr_slot_dev_DrawPrimitive,
    grid1vr_slot_dev_DrawPrimitiveUP, grid1vr_slot_dev_DrawIndexedPrimitiveUP;
}

namespace grid1vr::probe {
namespace {

std::recursive_mutex lock;
bool enabled = false, saveTargets = false, tracing = false;
std::string text;
unsigned traceNumber = 0, targetNumber = 0;
ULONGLONG firstPresent = 0;
unsigned frame = 0;

struct Constant { std::string name; unsigned reg, count; };
struct Shader { DWORD hash; std::vector<Constant> constants; };
std::unordered_map<void*, Shader> shaders;
void *vertexShader{}, *pixelShader{};
float vsConstants[256][4]{}, psConstants[224][4]{};

struct Batch { unsigned draws{}, primitives{}; std::string chain; };
std::map<std::string, Batch> batches; // since the last state line, by shaders and caller
std::map<DWORD, bool> dumped;

template <class T> T Slot(void* object, unsigned index) { return reinterpret_cast<T>((*static_cast<void***>(object))[index]); }

void Append(const char* format, ...) {
    char line[1200];
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if(n > 0) text.append(line, size_t(n) < sizeof line ? size_t(n) : sizeof line - 1);
}

// Return addresses into the game on the stack: values that follow a call instruction.
std::string Chain(void* const* stack, unsigned most = 9) {
    const Host& h = GetHost();
    void* const* end = reinterpret_cast<void* const*>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
    std::string out;
    unsigned n = 0;
    for(unsigned i = 0; i < 4096 && stack + i < end && n < most; ++i) {
        const uintptr_t v = reinterpret_cast<uintptr_t>(stack[i]);
        if(v < h.textBegin + 8 || v >= h.textEnd) continue;
        const BYTE* p = reinterpret_cast<const BYTE*>(v);
        bool call = p[-5] == 0xE8;
        for(int length = 2; length <= 7 && !call; ++length) call = p[-length] == 0xFF && (p[-length + 1] & 0x38) == 0x10;
        if(!call) continue;
        char one[16];
        sprintf_s(one, "%s%X", n ? " < " : "", unsigned(v));
        out += one;
        ++n;
    }
    return out;
}
#define CHAIN Chain(static_cast<void* const*>(_AddressOfReturnAddress()))

DWORD Hash(const DWORD* code, size_t words) {
    DWORD h = 2166136261u;
    for(size_t i = 0; i < words; ++i) h = (h ^ code[i]) * 16777619u;
    return h;
}

size_t Words(const DWORD* code) {
    size_t n = 0;
    while(code[n] != 0x0000FFFF && n < 65536) n += (code[n] & 0xFFFF) == 0xFFFE ? 1 + (code[n] >> 16) : 1;
    return n + 1;
}

// The constant table (CTAB comment): names, registers. The bytecode goes to the log folder once.
Shader Describe(const DWORD* code, const char* kind) {
    Shader out{};
    const size_t words = Words(code);
    out.hash = Hash(code, words);
    for(const DWORD* p = code + 1; (*p & 0xFFFF) == 0xFFFE;) {
        const DWORD length = *p >> 16;
        if(length >= 7 && p[1] == MAKEFOURCC('C', 'T', 'A', 'B')) {
            const auto* base = reinterpret_cast<const BYTE*>(p + 2);
            const size_t size = (length - 1) * sizeof(DWORD);
            const DWORD count = reinterpret_cast<const DWORD*>(base)[3], info = reinterpret_cast<const DWORD*>(base)[4];
            for(DWORD i = 0; i < count && info + (i + 1) * 20 <= size; ++i) {
                const BYTE* e = base + info + i * 20;
                const DWORD name = *reinterpret_cast<const DWORD*>(e);
                const WORD set = *reinterpret_cast<const WORD*>(e + 4), reg = *reinterpret_cast<const WORD*>(e + 6),
                           regs = *reinterpret_cast<const WORD*>(e + 8);
                if(name >= size) continue;
                static const char prefix[] = {'b', 'i', 'c', 's'};
                char entry[96];
                sprintf_s(entry, "%.60s:%c%u", reinterpret_cast<const char*>(base + name), prefix[set & 3], reg);
                out.constants.push_back({entry, set == 2 ? unsigned(reg) : ~0u, regs});
            }
        }
        p += 1 + length;
    }
    if(!dumped[out.hash]) {
        dumped[out.hash] = true;
        wchar_t folder[MAX_PATH], path[MAX_PATH];
        swprintf_s(folder, L"%s\\shaders", GetConfig().logDir);
        CreateDirectoryW(folder, nullptr);
        swprintf_s(path, L"%s\\%hs-%08lx.cso", folder, kind, out.hash);
        if(FILE* f = _wfopen(path, L"wb")) {
            fwrite(code, sizeof(DWORD), words, f);
            fclose(f);
        }
    }
    return out;
}

void Surface(IDirect3DDevice9* device, IDirect3DSurface9* surface, char (&out)[128]) {
    if(!surface) { strcpy_s(out, "none"); return; }
    D3DSURFACE_DESC d{};
    surface->GetDesc(&d);
    IDirect3DSurface9* back{};
    const bool isBack = SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && back == surface;
    if(back) back->Release();
    IDirect3DBaseTexture9* texture{};
    surface->GetContainer(__uuidof(IDirect3DBaseTexture9), reinterpret_cast<void**>(&texture));
    const char fourcc[5] = {char(d.Format), char(d.Format >> 8), char(d.Format >> 16), char(d.Format >> 24), 0};
    char format[16];
    if(unsigned(d.Format) > 255) sprintf_s(format, "%s", fourcc); else sprintf_s(format, "%d", int(d.Format));
    sprintf_s(out, "%p %ux%u fmt %s ms %d%s%s", static_cast<void*>(surface), d.Width, d.Height, format, int(d.MultiSampleType),
              isBack ? " (back buffer)" : "", texture ? " tex" : "");
    if(texture) texture->Release();
}

void FlushBatches() {
    for(auto& [key, b] : batches) Append("    %4u draws %7u prims  %s  [%s]\n", b.draws, b.primitives, key.c_str(), b.chain.c_str());
    batches.clear();
}

void SaveTarget(IDirect3DDevice9* device) {
    if(!saveTargets) return;
    IDirect3DSurface9 *target{}, *plain{}, *copy{};
    if(FAILED(device->GetRenderTarget(0, &target)) || !target) return;
    D3DSURFACE_DESC d{};
    target->GetDesc(&d);
    UINT w = d.Width, h = d.Height;
    while(w > 960 || h > 960) w /= 2, h /= 2;
    const bool ok = SUCCEEDED(device->CreateRenderTarget(w, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &plain, nullptr)) &&
                    SUCCEEDED(device->StretchRect(target, nullptr, plain, nullptr, d.MultiSampleType && w != d.Width ? D3DTEXF_NONE : D3DTEXF_LINEAR)) &&
                    SUCCEEDED(device->CreateOffscreenPlainSurface(w, h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, nullptr)) &&
                    SUCCEEDED(device->GetRenderTargetData(plain, copy));
    D3DLOCKED_RECT locked{};
    if(ok && SUCCEEDED(copy->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
        wchar_t path[MAX_PATH];
        const unsigned n = ++targetNumber;
        swprintf_s(path, L"%s\\trace-%u-%02u.bmp", GetConfig().logDir, traceNumber, n);
        if(FILE* f = _wfopen(path, L"wb")) {
            const BITMAPFILEHEADER file{0x4D42, DWORD(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + w * h * 4), 0, 0,
                                        DWORD(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER))};
            const BITMAPINFOHEADER info{sizeof info, LONG(w), -LONG(h), 1, 32, BI_RGB};
            fwrite(&file, sizeof file, 1, f);
            fwrite(&info, sizeof info, 1, f);
            for(UINT y = 0; y < h; ++y) fwrite(static_cast<BYTE*>(locked.pBits) + size_t(y) * locked.Pitch, w * 4, 1, f);
            fclose(f);
            Append("    [picture trace-%u-%02u.bmp]\n", traceNumber, n);
        }
        copy->UnlockRect();
    } else {
        Append("    [picture failed, format %d]\n", int(d.Format));
    }
    for(IDirect3DSurface9* s : {target, plain, copy}) if(s) s->Release();
}

using SetTargetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
using SetDepthFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*);
using SetViewportFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const D3DVIEWPORT9*);
using ClearFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
using StretchFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE);
using CreateShaderFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, void**);
using SetShaderFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, void*);
using SetConstantsFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, const float*, UINT);
using DrawIndexedFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using DrawFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DrawUpFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DrawIndexedUpFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
SetTargetFn realSetTarget{};
SetDepthFn realSetDepth{};
SetViewportFn realSetViewport{};
ClearFn realClear{};
StretchFn realStretch{};
CreateShaderFn realCreateVs{}, realCreatePs{};
SetShaderFn realSetVs{}, realSetPs{};
SetConstantsFn realVsConstants{}, realPsConstants{};
DrawIndexedFn realDrawIndexed{};
DrawFn realDraw{};
DrawUpFn realDrawUp{};
DrawIndexedUpFn realDrawIndexedUp{};
thread_local bool own = false; // the probe's own D3D9 calls are not traced

struct Own {
    Own() { own = true; }
    ~Own() { own = false; }
};

HRESULT STDMETHODCALLTYPE HookSetTarget(IDirect3DDevice9* device, DWORD index, IDirect3DSurface9* surface) {
    if(tracing && !own) {
        std::lock_guard guard(lock);
        Own mine;
        const std::string chain = CHAIN;
        FlushBatches();
        if(index == 0) SaveTarget(device);
        char name[128];
        Surface(device, surface, name);
        Append("RT%lu = %s  [%s]\n", index, name, chain.c_str());
    }
    return realSetTarget(device, index, surface);
}
HRESULT STDMETHODCALLTYPE HookSetDepth(IDirect3DDevice9* device, IDirect3DSurface9* surface) {
    if(tracing && !own) {
        std::lock_guard guard(lock);
        Own mine;
        FlushBatches();
        char name[128];
        Surface(device, surface, name);
        Append("depth = %s\n", name);
    }
    return realSetDepth(device, surface);
}
HRESULT STDMETHODCALLTYPE HookSetViewport(IDirect3DDevice9* device, const D3DVIEWPORT9* v) {
    if(tracing && !own && v) {
        std::lock_guard guard(lock);
        FlushBatches();
        Append("viewport %lu,%lu %lux%lu z %.3f-%.3f  [%s]\n", v->X, v->Y, v->Width, v->Height, v->MinZ, v->MaxZ, CHAIN.c_str());
    }
    return realSetViewport(device, v);
}
HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9* device, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
    if(tracing && !own) {
        std::lock_guard guard(lock);
        FlushBatches();
        Append("clear flags %lx color %08lx z %.2f rects %lu  [%s]\n", flags, color, z, count, CHAIN.c_str());
    }
    return realClear(device, count, rects, flags, color, z, stencil);
}
HRESULT STDMETHODCALLTYPE HookStretch(IDirect3DDevice9* device, IDirect3DSurface9* from, const RECT* a, IDirect3DSurface9* to, const RECT* b,
                                      D3DTEXTUREFILTERTYPE filter) {
    if(tracing && !own) {
        std::lock_guard guard(lock);
        Own mine;
        FlushBatches();
        char x[128], y[128];
        Surface(device, from, x);
        Surface(device, to, y);
        Append("copy %s%s -> %s%s filter %d  [%s]\n", x, a ? " (part)" : "", y, b ? " (part)" : "", int(filter), CHAIN.c_str());
    }
    return realStretch(device, from, a, to, b, filter);
}
HRESULT STDMETHODCALLTYPE HookCreateVs(IDirect3DDevice9* device, const DWORD* code, void** out) {
    const HRESULT hr = realCreateVs(device, code, out);
    if(SUCCEEDED(hr) && out && code) VertexShaderCreated(*out, code);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreatePs(IDirect3DDevice9* device, const DWORD* code, void** out) {
    const HRESULT hr = realCreatePs(device, code, out);
    if(SUCCEEDED(hr) && out && code) PixelShaderCreated(*out, code);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookSetVs(IDirect3DDevice9* device, void* shader) {
    if(!own) vertexShader = shader;
    return realSetVs(device, shader);
}
HRESULT STDMETHODCALLTYPE HookSetPs(IDirect3DDevice9* device, void* shader) {
    PixelShaderSet(shader);
    return realSetPs(device, shader);
}
HRESULT STDMETHODCALLTYPE HookVsConstants(IDirect3DDevice9* device, UINT start, const float* data, UINT count) {
    if(!own && data && start < 256) memcpy(vsConstants[start], data, 16 * (std::min)(count, 256 - start));
    return realVsConstants(device, start, data, count);
}
HRESULT STDMETHODCALLTYPE HookPsConstants(IDirect3DDevice9* device, UINT start, const float* data, UINT count) {
    if(!own && data && start < 224) memcpy(psConstants[start], data, 16 * (std::min)(count, 224 - start));
    return realPsConstants(device, start, data, count);
}

// One draw: counted with the others of the same shaders and caller; the first of each writes the
// shaders' named constants with their values.
void Draw(unsigned primitives, const std::string& chain) {
    const Shader& vs = shaders[vertexShader];
    const Shader& ps = shaders[pixelShader];
    char key[64];
    sprintf_s(key, "vs %08lx ps %08lx", vs.hash, ps.hash);
    std::string id = std::string(key) + " " + chain.substr(0, chain.find(" < "));
    Batch& b = batches[id];
    if(!b.draws++) {
        b.chain = chain;
        auto list = [](const char* what, const Shader& shader, const float (*values)[4], unsigned limit) {
            for(const Constant& c : shader.constants) {
                if(c.reg == ~0u || c.reg >= limit) { Append("      %s %s\n", what, c.name.c_str()); continue; }
                Append("      %s %s", what, c.name.c_str());
                for(unsigned r = 0; r < (std::min)(c.count, 4u) && c.reg + r < limit; ++r)
                    Append(" (%.4g %.4g %.4g %.4g)", values[c.reg + r][0], values[c.reg + r][1], values[c.reg + r][2], values[c.reg + r][3]);
                Append("%s\n", c.count > 4 ? " ..." : "");
            }
        };
        static std::map<std::string, unsigned> told; // the constants once per trace and shader pair and target
        if(told[key + std::to_string(traceNumber)]++ < 2) {
            Append("    first draw of %s\n", key);
            list("vs", vs, vsConstants, 256);
            list("ps", ps, psConstants, 224);
        }
    }
    b.primitives += primitives;
}

HRESULT STDMETHODCALLTYPE HookDrawIndexed(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, INT base, UINT low, UINT vertices, UINT start, UINT count) {
    if(tracing && !own) { std::lock_guard guard(lock); Draw(count, CHAIN); }
    return realDrawIndexed(d, type, base, low, vertices, start, count);
}
HRESULT STDMETHODCALLTYPE HookDraw(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT start, UINT count) {
    if(tracing && !own) { std::lock_guard guard(lock); Draw(count, CHAIN); }
    return realDraw(d, type, start, count);
}
HRESULT STDMETHODCALLTYPE HookDrawUp(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT count, const void* data, UINT stride) {
    if(tracing && !own) { std::lock_guard guard(lock); Draw(count, CHAIN); }
    return realDrawUp(d, type, count, data, stride);
}
HRESULT STDMETHODCALLTYPE HookDrawIndexedUp(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT low, UINT vertices, UINT count, const void* indices,
                                            D3DFORMAT format, const void* data, UINT stride) {
    if(tracing && !own) { std::lock_guard guard(lock); Draw(count, CHAIN); }
    return realDrawIndexedUp(d, type, low, vertices, count, indices, format, data, stride);
}

bool Wanted() {
    static wchar_t spec[96]{};
    static const bool any = GetEnvironmentVariableW(L"GRID1VR_PROBE_AT", spec, 96) > 0;
    static unsigned done = 0;
    if(any) {
        unsigned index = 0;
        for(const wchar_t* p = spec; *p; ++index) {
            const unsigned seconds = unsigned(_wtoi(p));
            if(!(done & (1u << index)) && GetTickCount64() - firstPresent >= seconds * 1000ull) { done |= 1u << index; return true; }
            while(*p && *p != L',') ++p;
            if(*p) ++p;
        }
    }
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if(now < next) return false;
    next = now + 200;
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\probe.request", GetConfig().logDir);
    return DeleteFileW(path) != 0;
}

} // namespace

bool Tracing() noexcept { return tracing; }

void PixelShaderCreated(void* shader, const DWORD* code) noexcept {
    if(!GetConfig().probe) return;
    std::lock_guard guard(lock);
    shaders[shader] = Describe(code, "ps");
}

void PixelShaderSet(void* shader) noexcept {
    if(!own) pixelShader = shader;
}

void VertexShaderCreated(void* shader, const DWORD* code) noexcept {
    if(!GetConfig().probe) return;
    std::lock_guard guard(lock);
    shaders[shader] = Describe(code, "vs");
}

void Note(const char* format, ...) noexcept {
    if(!tracing) return;
    std::lock_guard guard(lock);
    FlushBatches();
    char line[600];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    Append("== [%lu] %s\n", GetCurrentThreadId(), line);
}

void HookDevice(IDirect3DDevice9* device) noexcept {
    static bool done = false;
    if(done || !GetConfig().probe) return;
    done = true;
    wchar_t flag[4]{};
    saveTargets = GetEnvironmentVariableW(L"GRID1VR_PROBE_TARGETS", flag, 4) && flag[0] == L'1';
    struct { unsigned slot; void* detour; void** original; const char* name; } hooks[] = {
        {grid1vr_slot_dev_SetRenderTarget, reinterpret_cast<void*>(&HookSetTarget), reinterpret_cast<void**>(&realSetTarget), "SetRenderTarget"},
        {grid1vr_slot_dev_SetDepthStencilSurface, reinterpret_cast<void*>(&HookSetDepth), reinterpret_cast<void**>(&realSetDepth), "SetDepthStencilSurface"},
        {grid1vr_slot_dev_SetViewport, reinterpret_cast<void*>(&HookSetViewport), reinterpret_cast<void**>(&realSetViewport), "SetViewport"},
        {grid1vr_slot_dev_Clear, reinterpret_cast<void*>(&HookClear), reinterpret_cast<void**>(&realClear), "Clear"},
        {grid1vr_slot_dev_StretchRect, reinterpret_cast<void*>(&HookStretch), reinterpret_cast<void**>(&realStretch), "StretchRect"},
        {grid1vr_slot_dev_CreateVertexShader, reinterpret_cast<void*>(&HookCreateVs), reinterpret_cast<void**>(&realCreateVs), "CreateVertexShader"},
        {grid1vr_slot_dev_CreatePixelShader, reinterpret_cast<void*>(&HookCreatePs), reinterpret_cast<void**>(&realCreatePs), "CreatePixelShader"},
        {grid1vr_slot_dev_SetVertexShader, reinterpret_cast<void*>(&HookSetVs), reinterpret_cast<void**>(&realSetVs), "SetVertexShader"},
        {grid1vr_slot_dev_SetPixelShader, reinterpret_cast<void*>(&HookSetPs), reinterpret_cast<void**>(&realSetPs), "SetPixelShader"},
        {grid1vr_slot_dev_SetVertexShaderConstantF, reinterpret_cast<void*>(&HookVsConstants), reinterpret_cast<void**>(&realVsConstants), "SetVertexShaderConstantF"},
        {grid1vr_slot_dev_SetPixelShaderConstantF, reinterpret_cast<void*>(&HookPsConstants), reinterpret_cast<void**>(&realPsConstants), "SetPixelShaderConstantF"},
        {grid1vr_slot_dev_DrawIndexedPrimitive, reinterpret_cast<void*>(&HookDrawIndexed), reinterpret_cast<void**>(&realDrawIndexed), "DrawIndexedPrimitive"},
        {grid1vr_slot_dev_DrawPrimitive, reinterpret_cast<void*>(&HookDraw), reinterpret_cast<void**>(&realDraw), "DrawPrimitive"},
        {grid1vr_slot_dev_DrawPrimitiveUP, reinterpret_cast<void*>(&HookDrawUp), reinterpret_cast<void**>(&realDrawUp), "DrawPrimitiveUP"},
        {grid1vr_slot_dev_DrawIndexedPrimitiveUP, reinterpret_cast<void*>(&HookDrawIndexedUp), reinterpret_cast<void**>(&realDrawIndexedUp), "DrawIndexedPrimitiveUP"},
    };
    unsigned on = 0;
    for(auto& h : hooks) {
        if(eye_shaders::Hooked() && (h.slot == grid1vr_slot_dev_CreatePixelShader || h.slot == grid1vr_slot_dev_SetPixelShader)) continue; // it tells of them
        if(eye_shaders::HookedVertex() && h.slot == grid1vr_slot_dev_CreateVertexShader) continue;
        void* target = Slot<void*>(device, h.slot);
        MH_STATUS status = MH_CreateHook(target, h.detour, h.original);
        if(status == MH_OK) status = MH_QueueEnableHook(target);
        if(status == MH_OK) ++on;
        else Log("probe: %s hook: %s", h.name, MH_StatusToString(status));
    }
    enabled = true;
    Log("probe: %u of %u device hooks on%s", on, unsigned(std::size(hooks)), saveTargets ? ", targets saved" : "");
}

void OnPresent(IDirect3DDevice9* device) noexcept {
    if(!enabled) return;
    std::lock_guard guard(lock);
    ++frame;
    if(!firstPresent) firstPresent = GetTickCount64();
    if(tracing) {
        FlushBatches();
        {
            Own mine;
            SaveTarget(device);
        }
        tracing = false;
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%s\\trace-%u.txt", GetConfig().logDir, traceNumber);
        if(FILE* f = _wfopen(path, L"wb")) {
            fwrite(text.data(), 1, text.size(), f);
            fclose(f);
        }
        Log("probe: trace %u written (%zu KB)", traceNumber, text.size() / 1024);
        text.clear();
        return;
    }
    if(!Wanted()) return;
    ++traceNumber;
    targetNumber = 0;
    text.clear();
    batches.clear();
    char name[128];
    IDirect3DSurface9 *target{}, *depth{};
    Own mine;
    device->GetRenderTarget(0, &target);
    device->GetDepthStencilSurface(&depth);
    Append("trace %u, frame %u, %.1f s after the first Present, thread %lu\n", traceNumber, frame, double(GetTickCount64() - firstPresent) / 1000,
           GetCurrentThreadId());
    Surface(device, target, name);
    Append("RT0 at the start = %s\n", name);
    Surface(device, depth, name);
    Append("depth at the start = %s\n", name);
    if(target) target->Release();
    if(depth) depth->Release();
    tracing = true;
}

} // namespace grid1vr::probe
