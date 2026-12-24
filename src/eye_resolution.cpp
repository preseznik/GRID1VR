#include "table_hook.h"
#include "vr_screen.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

// In stereo VR the game renders at the headset's eye size, whatever resolution its settings hold.
//
// GRID reads the size, the shape and full screen from its settings (hardware_settings_config.xml, which it
// keeps in memory as a tree) when it makes its window and its render task. While it reads them, the texts
// it reads are others; straight after they are the player's again, so the settings GRID shows and saves
// stay as they are.
//
// The game draws for the display shape its aspect setting names ("16:9"), with pixels that are wide at the
// eye size, so the flat screen and the HUD panel are shown at that display shape (vr::SetDisplayAspect),
// not the image's.
namespace grid1vr::eye_resolution {
namespace {

// WindowPlugin's reading of the settings, thiscall(), in the plugin's table.
constexpr build::Slot kRead[build::Count] = {{0xCF2B9C, {0x7307D0, "55 8b ec 83 e4 f8 83 ec 68 53 55 56 57 8b f1 8b 4e 68 68 ec 28 ce 00 e8 e4 b4 13 00 8d 4c 24 40"}}};
// A settings element's child and its attribute by their names, thiscall(name), null when there is none; and
// where the game takes an attribute's text from.
struct Parts {
    build::Site all[4];
};
constexpr Parts kParts[build::Count] = {{{
    {0x884790, "53 55 8b e9 8b 45 44 85 c0 56 57 75 04 33 db eb 08 8b 5d 48 2b d8 c1 fb 02 33 ff 85 db 76 29 90 8b 45 44 8b 34 b8 85 f6"},
    {0x884710, "53 55 8b e9 8b 45 34 85 c0 56 57 75 04 33 db eb 08 8b 5d 38 2b d8 c1 fb 02 33 ff 85 db 76 29 90 8b 45 34 8b 34 b8 85 f6"},
    {0x88F36E, "e8 9d 53 ff ff 85 c0 74 17 8b 40 30 50 e8"},
    {0x730827, "b9 b4 b1 e5 00"},
}}};
constexpr unsigned kText = 0x30;                        // an attribute's
constexpr uintptr_t kSettings[build::Count] = {0xE5B1BC}; // the settings' outermost element

using ReadFn = uint32_t(__fastcall*)(void* plugin, void* edx);
using FindFn = BYTE*(__fastcall*)(const BYTE* element, void* edx, const char* name);
ReadFn realRead{};
FindFn child{}, attribute{};

// One attribute of the resolution, with another text for as long as this lives.
class Setting {
public:
    Setting(const BYTE* element, const char* name) {
        if(BYTE* found = element ? attribute(element, nullptr, name) : nullptr) place = reinterpret_cast<const char**>(found + kText);
        text = place && *place ? *place : "";
        before = place ? *place : nullptr;
    }
    ~Setting() {
        if(place) *place = before;
    }
    Setting(const Setting&) = delete;
    Setting& operator=(const Setting&) = delete;
    bool Put(const char* other) {
        if(place) *place = other;
        return place != nullptr;
    }
    const char* text; // the player's
private:
    const char** place{};
    const char* before{};
};

// "16:9" -> 1.78; 0 for "normal" (square pixels).
float Named(const char* aspect) {
    const char* colon = strchr(aspect, ':');
    const int across = atoi(aspect), high = colon ? atoi(colon + 1) : 0;
    return across > 0 && high > 0 ? float(across) / float(high) : 0;
}

uint32_t __fastcall HookRead(void* plugin, void*) {
    const BYTE* settings = *reinterpret_cast<const BYTE* const*>(*ForBuild(kSettings));
    const BYTE* card = settings ? child(settings, nullptr, "graphics_card") : nullptr;
    const BYTE* resolution = card ? child(card, nullptr, "resolution") : nullptr;
    if(!resolution) {
        Log("eye resolution: GRID's settings hold no resolution; it keeps its own");
        return realRead(plugin, nullptr);
    }
    Setting width(resolution, "width"), height(resolution, "height"), fullscreen(resolution, "fullscreen"), aspect(resolution, "aspect");
    int across = atoi(width.text), high = atoi(height.text);
    char eyeWidthText[16], eyeHeightText[16];
    if(GetConfig().stereo) {
        UINT eyeWidth = 0, eyeHeight = 0;
        if(!vr::EyeSize(eyeWidth, eyeHeight)) Log("eye resolution: the eye size is not known yet; GRID keeps its resolution setting");
        else {
            sprintf_s(eyeWidthText, "%u", eyeWidth);
            sprintf_s(eyeHeightText, "%u", eyeHeight);
            if(width.Put(eyeWidthText) && height.Put(eyeHeightText)) {
                Log("eye resolution: %dx%d in the settings, %ux%u used (the headset's eye size)", across, high, eyeWidth, eyeHeight);
                across = int(eyeWidth);
                high = int(eyeHeight);
            } else Log("eye resolution: GRID's settings hold no width or height; it keeps its own");
        }
        // No display has a full-screen mode at the eye size, so in VR the game always runs in a window
        // (the monitor shows the mirror either way).
        if(strcmp(fullscreen.text, "true") == 0 && fullscreen.Put("false")) Log("eye resolution: full screen in the settings, a window used in VR");
    }
    // Aspect "normal" keeps square pixels, so the game would lay out its menus and HUD for the eye image's
    // own shape (about 1:1), narrower than the 4:3 they are made for. In VR the game then draws for a 16:9
    // display, as with the aspect setting "16:9".
    float shape = Named(aspect.text);
    if(shape == 0 && high > 0) shape = float(across) / float(high);
    if(shape < 1.3f && aspect.Put("16:9")) {
        Log("eye resolution: the aspect setting gives a %.3f display, narrower than the game's menus: a 16:9 display used", shape);
        shape = 16.0f / 9.0f;
    }
    const uint32_t result = realRead(plugin, nullptr);
    if(shape > 0.1f && shape < 10) {
        vr::SetDisplayAspect(shape);
        Log("eye resolution: the game draws for a %.3f display (%dx%d)", shape, across, high);
    }
    return result;
}

} // namespace

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.vr || !GetHost().supported) return;
    const auto& parts = ForBuild(kParts)->all;
    if(!build::MatchesAll("eye resolution", parts)) return;
    child = reinterpret_cast<FindFn>(parts[0].at);
    attribute = reinterpret_cast<FindFn>(parts[1].at);
    SwapSlot(ForBuild(kRead), "eye resolution: WindowPlugin's settings", &HookRead, &realRead);
}

} // namespace grid1vr::eye_resolution
