#include "common.h"
#include "game_files.h"
#include "scene.h"
#include "table_hook.h"
#include <iterator>

// The race HUD's parts left out in VR (GRID1VR_HUD_HIDE, from the launcher). GRID takes the parts it
// shows from the "race" layout in Osd\config.xml; it reads a copy without the hidden ones' lines. The
// game folder is not changed, and the HUD on the monitor stays whole.
//   dial      rev counter, speed and gear     position  race position
//   map       track map                       laps      lap and lap times
// "names", those over the cars around you, are not among GRID's parts (name_tags.cpp).
namespace grid1vr::hud_parts {
namespace {

struct Part {
    const char* name;
    const char* game; // its name in GRID's layouts
};
constexpr Part kParts[] = {{"dial", "dial"}, {"map", "minimap"}, {"position", "raceposition"}, {"laps", "lapinfo"}};
bool hidden[std::size(kParts)]{};

// GRID sets its race HUD up when it is first shown in a race, and then turns to the layout "all", which has every
// part. The race's own it has asked for a little earlier, when the parts were not there yet. Both are the same in
// GRID's file, so nobody sees it there. Here "race" is asked for once more after the setup, with GRID's own function.
constexpr build::Slot kSetUp[build::Count] = {{0xCECADC, {0x6BC2E0, "51 53 56 8b f1 8b 86 10 02 00 00 8b 98 8c 00 00 00 57 8b b8 88 00 00 00"}}};
constexpr build::Site kChoose[build::Count] = {{0x6BAFD0, "51 56 8b f1 8b 4c 24 0c 8d 44 24 04 50 51 8b ce c7 44 24 0c 00 00 00 00"}};
constexpr unsigned kLayout = 0x2F4, kLayoutParts = 0xA0; // the layout shown, and how many parts it has
using SetUpFn = void(__fastcall*)(BYTE* layouts, void* edx);
using ChooseFn = void(__thiscall*)(BYTE* layouts, const char* name);
SetUpFn realSetUp{};
ChooseFn choose{};

void __fastcall HookSetUp(BYTE* layouts, void*) {
    realSetUp(layouts, nullptr);
    choose(layouts, "race");
    const BYTE* shown = scene::Read<const BYTE*>(layouts, kLayout);
    static bool told = false;
    if(shown && !told) Log("race HUD: set up with %u of its %u parts", scene::Read<unsigned>(shown, kLayoutParts), unsigned(std::size(kParts)));
    told = true;
}

bool Change(std::string& text) {
    const size_t layout = text.find("<parameter name=\"layout\" id=\"race\">");
    const size_t end = layout == std::string::npos ? layout : text.find("</parameter>", layout);
    if(end == std::string::npos) {
        Log("race HUD: Osd\\config.xml has no \"race\" layout");
        return false;
    }
    bool changed = false;
    for(size_t i = 0; i < std::size(kParts); ++i) {
        if(!hidden[i]) continue;
        const std::string quoted = std::string("\"") + kParts[i].game + "\"";
        const size_t at = text.find(quoted, layout);
        if(at == std::string::npos || at > end) continue;
        const size_t from = text.rfind('<', at), to = text.find('>', at);
        if(from == std::string::npos || from <= layout || to == std::string::npos || to > end) continue;
        text.replace(from, to + 1 - from, to + 1 - from, ' '); // the file keeps its size
        changed = true;
    }
    return changed;
}

} // namespace

void Install() noexcept {
    const std::string list = std::string(",") + GetConfig().hudHide + ",";
    std::string names;
    for(size_t i = 0; i < std::size(kParts); ++i) {
        hidden[i] = list.find(std::string(",") + kParts[i].name + ",") != std::string::npos;
        if(hidden[i]) names += (names.empty() ? "" : ", ") + std::string(kParts[i].name);
    }
    if(!GetConfig().vr || names.empty()) return;
    choose = GameFunction<ChooseFn>(ForBuild(kChoose), "race HUD");
    const bool done = choose && SwapSlot(ForBuild(kSetUp), "race HUD: its layout", &HookSetUp, &realSetUp) &&
                      game_files::Serve(L"Osd\\config.xml", game_files::Changed(L"Osd\\config.xml", &Change));
    Log("race HUD: %s %s", done ? "left out:" : "shown whole, these could not be left out:", names.c_str());
}

} // namespace grid1vr::hud_parts
