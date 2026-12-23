#include "common.h"
#include "game_files.h"
#include <iterator>

// The race HUD's parts left out in VR (GRID1VR_HUD_HIDE, from the launcher). GRID takes the parts it
// shows from the "race" layout in Osd\config.xml; it reads a copy without the hidden ones' lines. The
// game folder is not changed, and the HUD on the monitor stays whole.
//   dial      rev counter, speed and gear     position  race position
//   map       track map                       laps      lap and lap times
namespace grid1vr::hud_parts {
namespace {

struct Part {
    const char* name;
    const char* game; // its name in GRID's layouts
};
constexpr Part kParts[] = {{"dial", "dial"}, {"map", "minimap"}, {"position", "raceposition"}, {"laps", "lapinfo"}};
bool hidden[std::size(kParts)]{};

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
    const bool done = game_files::Serve(L"Osd\\config.xml", game_files::Changed(L"Osd\\config.xml", &Change));
    Log("race HUD: %s %s", done ? "left out:" : "shown whole, these could not be left out:", names.c_str());
}

} // namespace grid1vr::hud_parts
