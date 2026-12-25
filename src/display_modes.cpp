#include "display_modes.h"
#include "table_hook.h"
#include "vr_screen.h"
#include <MinHook.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <mutex>
#include <string>

extern "C" {
extern const unsigned grid1vr_slot_d3d9_GetAdapterModeCount, grid1vr_slot_d3d9_EnumAdapterModes;
}

// GRID makes its list of screen sizes at every start: each mode Direct3D has, if Windows' display
// settings have it too, written into hardware_settings_info.xml. The size and the refresh rate in
// hardware_settings_config.xml must both be on that list. If they are not, GRID picks another size,
// asks whether to keep it, and starts itself again when nobody answers.
//
// - DiRT 1, on the same engine, crashes at startup when a modern display lists hundreds of modes: they
//   overrun the fixed pool its XML nodes come from. GRID writes the same file, so it gets each size
//   once: at the settings' own refresh rate if the display has it, else at 60 Hz, else the first.
// - A window needs no display mode, so the size and rate in the settings are always on the list for
//   one, and for VR, which always runs in a window.
// - In stereo GRID renders at the headset's eye size, which is offered as one more size.
// - GRID leaves out sizes wider than 1280 on a card with less than 270 MB, and reads the amount as a
//   signed number: every card with 2 GB or more counts as one of those.
namespace grid1vr::display_modes {
namespace {

// The video memory of the hardware list in bytes, thiscall, from DirectDraw: all of it and what is free, in
// the list's table. -1 when it cannot be read.
struct Memory {
    build::Slot all, unused;
};
constexpr Memory kVideoMemory[build::Count] = {{
    {0xD080A4, {0x876100, "51 6a 00 8d 44 24 04 50 e8 03 3f ff ff 85 c0 74 05 83 c8 ff 59 c3 8b 04 24 59 c3"}},
    {0xD080A8, {0x876120, "51 8d 04 24 50 6a 00 e8 e4 3e ff ff 85 c0 74 05 83 c8 ff 59 c3 8b 04 24 59 c3"}},
}};
constexpr int kPlenty = 0x7FF00000;
using VideoMemoryFn = int(__fastcall*)(void* self, void* edx);
VideoMemoryFn realMemory[2]{};

// In VR GRID runs on Direct3D 12, and DirectDraw would bring the driver's old Direct3D 9 half into the
// game's 2 GB of address space for this one number: it is not asked.
template <int Which> int __fastcall HookVideoMemory(void* self, void*) {
    const int bytes = GetConfig().vr ? -1 : realMemory[Which](self, nullptr);
    if(bytes >= 0) return bytes;
    static bool told = false;
    if(!told) Log("display modes: GRID is told of 2047 MB of video memory (it would take more for next to none)");
    told = true;
    return kPlenty;
}

// ---- the settings file ----
struct Wanted {
    UINT width = 0, height = 0, rate = 0;
    bool fullscreen = true;
};

// The value of an element's attribute, from its opening tag; empty when it has none.
std::string Attribute(const std::string& tag, const char* name) {
    const std::string start = std::string(" ") + name + "=\"";
    const size_t at = tag.find(start);
    if(at == std::string::npos) return {};
    const size_t from = at + start.size(), to = tag.find('"', from);
    return to == std::string::npos ? std::string() : tag.substr(from, to - from);
}

std::string Tag(const std::string& text, const char* name, size_t from = 0) {
    const size_t at = text.find(std::string("<") + name + " ", from);
    return at == std::string::npos ? std::string() : text.substr(at, text.find('>', at) - at);
}

// graphics_card/resolution of hardware_settings_config.xml, in the Documents folder as GRID finds it.
Wanted ReadSettings() {
    Wanted wanted;
    char path[MAX_PATH]{};
    if(FAILED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, path)) ||
       strcat_s(path, "\\Codemasters\\GRID\\hardwaresettings\\hardware_settings_config.xml"))
        return wanted;
    std::string text;
    if(FILE* file = fopen(path, "rb")) {
        char part[4096];
        for(size_t read; text.size() < 1 << 20 && (read = fread(part, 1, sizeof part, file)) > 0;) text.append(part, read);
        fclose(file);
    }
    const std::string resolution = Tag(text, "resolution"), refresh = Tag(text, "refreshRate");
    wanted.width = UINT(atoi(Attribute(resolution, "width").c_str()));
    wanted.height = UINT(atoi(Attribute(resolution, "height").c_str()));
    wanted.rate = UINT(atoi(Attribute(refresh, "rate").c_str()));
    wanted.fullscreen = Attribute(resolution, "fullscreen") != "false";
    if(wanted.width && wanted.height && wanted.rate)
        Log("display modes: GRID's settings ask for %ux%u at %u Hz, %s", wanted.width, wanted.height, wanted.rate, wanted.fullscreen ? "full screen" : "in a window");
    else {
        Log("display modes: no screen size in GRID's settings (none yet?)");
        wanted = {};
    }
    return wanted;
}

const Wanted& Settings() {
    static const Wanted wanted = ReadSettings();
    return wanted;
}

// The modes GRID gets whether or not the display has them.
unsigned Extra(D3DDISPLAYMODE (&modes)[2]) {
    const Config& config = GetConfig();
    const Wanted& wanted = Settings();
    unsigned count = 0;
    if(wanted.width && (config.vr || !wanted.fullscreen)) modes[count++] = {wanted.width, wanted.height, wanted.rate, D3DFMT_X8R8G8B8};
    UINT width = 0, height = 0;
    if(config.vr && config.stereo && vr::EyeSize(width, height) && (!count || width != wanted.width || height != wanted.height))
        modes[count++] = {width, height, 60, D3DFMT_X8R8G8B8};
    return count;
}

// ---- Direct3D's modes ----
using ModeCountFn = UINT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DFORMAT);
using EnumModesFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DFORMAT, UINT, D3DDISPLAYMODE*);
ModeCountFn realCount{};
EnumModesFn realEnum{};

struct List {
    UINT adapter;
    D3DFORMAT format;
    UINT count;
    D3DDISPLAYMODE modes[96];

    D3DDISPLAYMODE* Of(UINT width, UINT height) {
        for(UINT i = 0; i < count; ++i)
            if(modes[i].Width == width && modes[i].Height == height) return &modes[i];
        return nullptr;
    }
    void Add(D3DDISPLAYMODE mode) {
        mode.Format = format;
        if(count < std::size(modes)) modes[count++] = mode;
    }
};
std::mutex listLock;
List lists[8];
unsigned listCount = 0;

const List* Modes(IDirect3D9* d3d, UINT adapter, D3DFORMAT format) {
    std::lock_guard guard(listLock);
    for(unsigned i = 0; i < listCount; ++i)
        if(lists[i].adapter == adapter && lists[i].format == format) return &lists[i];
    if(listCount == std::size(lists)) return nullptr;
    List& list = lists[listCount++];
    list = {adapter, format, 0, {}};
    const auto rank = [](UINT rate) { return rate == Settings().rate ? 2 : rate == 60 ? 1 : 0; };
    const UINT all = realCount(d3d, adapter, format);
    for(UINT i = 0; i < all; ++i) {
        D3DDISPLAYMODE mode{};
        if(FAILED(realEnum(d3d, adapter, format, i, &mode))) continue;
        if(D3DDISPLAYMODE* same = list.Of(mode.Width, mode.Height)) {
            if(rank(mode.RefreshRate) > rank(same->RefreshRate)) *same = mode;
        } else {
            list.Add(mode);
        }
    }
    // Some desktops list no modes at all (a Remote Desktop session, a display that is off): the
    // desktop's current mode is offered then.
    D3DDISPLAYMODE current{};
    if(all == 0 && SUCCEEDED(d3d->GetAdapterDisplayMode(adapter, &current)) && current.Width && current.Height) {
        if(!current.RefreshRate) current.RefreshRate = 60;
        list.Add(current);
        Log("display modes: none listed; offering the desktop's %ux%u", current.Width, current.Height);
    }
    D3DDISPLAYMODE extra[2];
    const unsigned extras = list.count ? Extra(extra) : 0; // a format the display has no modes for stays without
    for(unsigned i = 0; i < extras; ++i) {
        D3DDISPLAYMODE* same = list.Of(extra[i].Width, extra[i].Height);
        if(same && same->RefreshRate == extra[i].RefreshRate) continue;
        if(same) same->RefreshRate = extra[i].RefreshRate;
        else list.Add(extra[i]);
        Log("display modes: %ux%u at %u Hz added", extra[i].Width, extra[i].Height, extra[i].RefreshRate);
    }
    Log("display modes, adapter %u format %d: %u offered to the game of %u", adapter, format, list.count, all);
    return &list;
}

UINT STDMETHODCALLTYPE HookCount(IDirect3D9* d3d, UINT adapter, D3DFORMAT format) {
    const List* list = Modes(d3d, adapter, format);
    return list ? list->count : realCount(d3d, adapter, format);
}

HRESULT STDMETHODCALLTYPE HookEnum(IDirect3D9* d3d, UINT adapter, D3DFORMAT format, UINT index, D3DDISPLAYMODE* mode) {
    const List* list = Modes(d3d, adapter, format);
    if(!list) return realEnum(d3d, adapter, format, index, mode);
    if(!mode || index >= list->count) return D3DERR_INVALIDCALL;
    *mode = list->modes[index];
    return D3D_OK;
}

// ---- Windows' modes: the ones above come after its last one ----
using EnumDisplaySettingsFn = BOOL(WINAPI*)(LPCSTR, DWORD, DEVMODEA*);
EnumDisplaySettingsFn realEnumDisplaySettings{};

BOOL WINAPI HookEnumDisplaySettings(LPCSTR device, DWORD index, DEVMODEA* mode) {
    const BOOL found = realEnumDisplaySettings(device, index, mode);
    if(found || !mode || index >= 0x10000) return found; // ENUM_CURRENT/REGISTRY_SETTINGS are large
    static volatile LONG end = -1; // how many Windows has
    const LONG known = InterlockedCompareExchange(&end, LONG(index), -1);
    const DWORD after = index - DWORD(known < 0 ? LONG(index) : known);
    D3DDISPLAYMODE extra[2];
    if(after >= Extra(extra) || !realEnumDisplaySettings(device, ENUM_CURRENT_SETTINGS, mode)) return found;
    mode->dmPelsWidth = extra[after].Width;
    mode->dmPelsHeight = extra[after].Height;
    mode->dmBitsPerPel = 32;
    mode->dmDisplayFrequency = extra[after].RefreshRate;
    mode->dmFields |= DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    return TRUE;
}

} // namespace

void Install(IDirect3D9* d3d) noexcept {
    void** vtable = *reinterpret_cast<void***>(d3d);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    const struct { void* target; void* detour; void** real; } hooks[] = {
        {vtable[grid1vr_slot_d3d9_GetAdapterModeCount], reinterpret_cast<void*>(&HookCount), reinterpret_cast<void**>(&realCount)},
        {vtable[grid1vr_slot_d3d9_EnumAdapterModes], reinterpret_cast<void*>(&HookEnum), reinterpret_cast<void**>(&realEnum)},
        {user32 ? reinterpret_cast<void*>(GetProcAddress(user32, "EnumDisplaySettingsA")) : nullptr, reinterpret_cast<void*>(&HookEnumDisplaySettings), reinterpret_cast<void**>(&realEnumDisplaySettings)},
    };
    MH_STATUS status = MH_OK;
    for(const auto& hook : hooks)
        if(status == MH_OK) status = hook.target ? MH_CreateHook(hook.target, hook.detour, hook.real) : MH_ERROR_FUNCTION_NOT_FOUND;
    for(const auto& hook : hooks)
        if(status == MH_OK) status = MH_QueueEnableHook(hook.target);
    Log("display modes: %s", status == MH_OK ? "offered by the mod" : MH_StatusToString(status));
    if(const Memory* memory = ForBuild(kVideoMemory)) {
        SwapSlot(&memory->all, "display modes: video memory", &HookVideoMemory<0>, &realMemory[0]);
        SwapSlot(&memory->unused, "display modes: free video memory", &HookVideoMemory<1>, &realMemory[1]);
    }
}

} // namespace grid1vr::display_modes
