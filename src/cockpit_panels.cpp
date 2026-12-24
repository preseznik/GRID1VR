#include "cockpit_panels.h"
#include "common.h"
#include "hud_blend.h"
#include "race_task.h"
#include <MinHook.h>

extern "C" extern const unsigned grid1vr_slot_dev_DrawIndexedPrimitive;

namespace grid1vr::cockpit_panels {
namespace {

// The parts of each interior that have such panels, by their number of triangles, which no other part of the same
// interior has. In a few more cars the same would close next to nothing, and put dark or sunlit patches where
// there is a wall already: those stay as they are.
struct Interior {
    const char* car;
    UINT parts[2];
};
constexpr Interior kInteriors[] = {
    {"350", {657}}, {"787", {417, 888}}, {"911", {998}}, {"bmw", {591}}, {"c5r", {1240}}, {"cam", {891}}, {"ccx", {1942}},
    {"gto", {380}}, {"gtr", {182, 887}}, {"lac", {722}}, {"lc7", {27}}, {"mop", {1279}}, {"nsx", {472}}, {"rx7", {425}},
    {"s15", {1415}}, {"sal", {298}}, {"sky", {1157}}, {"soa", {125}}, {"spk", {2439}}, {"sup", {1375}}, {"vip", {889}},
};

using DrawFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
DrawFn realDraw{};
const Interior* now{}; // while such an interior is drawn

HRESULT STDMETHODCALLTYPE HookDraw(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT base, UINT lowest, UINT vertices, UINT start, UINT count) {
    if(!now || !count || (count != now->parts[0] && count != now->parts[1])) return realDraw(device, type, base, lowest, vertices, start, count);
    static const Interior* told{};
    if(told != now) Log("cockpit: panels of the car's interior (%s) that are made to be seen from outside are drawn from both sides", now->car);
    told = now;
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    const HRESULT hr = realDraw(device, type, base, lowest, vertices, start, count);
    device->SetRenderState(D3DRS_CULLMODE, hud_blend::Cull());
    return hr;
}

} // namespace

void HookDevice(IDirect3DDevice9* device) noexcept {
    const Config& config = GetConfig();
    if(realDraw || !config.vr || !config.stereo || !config.cockpitPanels || config.probe || !hud_blend::Cull()) return; // a probe has the function itself
    void* draw = (*reinterpret_cast<void***>(device))[grid1vr_slot_dev_DrawIndexedPrimitive];
    MH_STATUS status = MH_CreateHook(draw, reinterpret_cast<void*>(&HookDraw), reinterpret_cast<void**>(&realDraw));
    if(status == MH_OK) status = MH_EnableHook(draw);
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
