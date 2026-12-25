#include "cockpit_panels.h"
#include "common.h"
#include "hud_blend.h"
#include "race_task.h"
#include <MinHook.h>

extern "C" extern const unsigned grid1vr_slot_dev_DrawIndexedPrimitive;

namespace grid1vr::cockpit_panels {
namespace {

// The parts of each interior that have such panels, by their number of triangles, which no other part of the same
// interior has. In more cars the same would close next to nothing, cover a roof that is there already, put a frame
// of bright paint around the windows (the Challenger's), or lie behind one of the car's own panes, where GRID means
// you to look out: the Koenigsegg's glass roof, the top of the Supra's side window. Those stay as they are.
struct Interior {
    const char* car;
    UINT parts[2];
};
constexpr Interior kInteriors[] = {
    {"787", {417, 888}}, {"911", {998}}, {"bmw", {591}}, {"cam", {891}}, {"gtr", {182}}, {"imp", {412}}, {"lac", {722}},
    {"lc7", {27}}, {"mop", {1279}}, {"rx7", {425}}, {"s15", {1415}}, {"sal", {298}}, {"sky", {1157}}, {"soa", {125}},
};

// A panel's back is drawn as if it were this much farther away. Where a second panel, made to be seen from here,
// is right behind it, that one stays what you see, as in GRID: the floor under the dashboard, say.
constexpr float kFarther = 0.1f;

using DrawFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
DrawFn realDraw{};
const Interior* now{}; // while such an interior is drawn

HRESULT STDMETHODCALLTYPE HookDraw(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT base, UINT lowest, UINT vertices, UINT start, UINT count) {
    const HRESULT hr = realDraw(device, type, base, lowest, vertices, start, count);
    if(FAILED(hr) || !now || !count || (count != now->parts[0] && count != now->parts[1])) return hr;
    const DWORD cull = hud_blend::Cull();
    D3DVIEWPORT9 view;
    if((cull != D3DCULL_CW && cull != D3DCULL_CCW) || FAILED(device->GetViewport(&view))) return hr;
    static const Interior* told{};
    if(told != now) Log("cockpit: panels of the car's interior (%s) that are made to be seen from outside are drawn from their back too", now->car);
    told = now;
    // In the depth buffer what is left to the far end goes with one over the distance.
    D3DVIEWPORT9 farther = view;
    farther.MinZ = view.MaxZ - (view.MaxZ - view.MinZ) / (1 + kFarther);
    device->SetViewport(&farther);
    device->SetRenderState(D3DRS_CULLMODE, cull == D3DCULL_CW ? D3DCULL_CCW : D3DCULL_CW);
    // GRID lights it as the outside it is, by the sun for one: in here it lies in the shade.
    hud_blend::Shade(device, GetConfig().cockpitPanels);
    realDraw(device, type, base, lowest, vertices, start, count);
    hud_blend::Unshade(device);
    device->SetRenderState(D3DRS_CULLMODE, cull);
    device->SetViewport(&view);
    return hr;
}

} // namespace

void HookDevice(IDirect3DDevice9* device) noexcept {
    const Config& config = GetConfig();
    if(realDraw || !config.vr || !config.stereo || !config.cockpitPanels || config.probe || !hud_blend::Cull()) return; // a probe has the function itself
    void* draw = (*reinterpret_cast<void***>(device))[grid1vr_slot_dev_DrawIndexedPrimitive];
    MH_STATUS status = MH_CreateHook(draw, reinterpret_cast<void*>(&HookDraw), reinterpret_cast<void**>(&realDraw));
    if(status == MH_OK) status = MH_QueueEnableHook(draw);
    if(status == MH_OK) return;
    realDraw = nullptr;
    Log("cockpit: some panels stay open: DrawIndexedPrimitive could not be followed: %s", MH_StatusToString(status));
}

void Begin() noexcept {
    now = nullptr;
    if(!realDraw || !GetConfig().cockpitPanels) return;
    char car[16];
    race_task::CarId(car);
    for(const Interior& interior : kInteriors) if(_stricmp(interior.car, car) == 0) now = &interior;
}

void End() noexcept { now = nullptr; }

} // namespace grid1vr::cockpit_panels
