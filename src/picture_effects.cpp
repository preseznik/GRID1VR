#include "common.h"
#include "game_files.h"

// VR without the game's blur (GRID1VR_NO_POST_BLUR): GRID's picture effects (postprocess\effects.xml)
// blur what is out of focus and what moves. In a headset both only make the picture soft, and the
// movement between one eye and the other would count as motion too. In VR GRID reads a copy with every
// depth of field's blurAmount and motion blur's blurLength at 0. GRID1VR_NO_BLOOM: the copy also has
// every bloomAmount at 0, so bright areas do not glow over what is next to them.
// The game folder is not changed; on the monitor GRID uses its own file.
namespace grid1vr::picture_effects {
namespace {

unsigned blurs = 0, blooms = 0;

// Every <Param name="param">value</Param> in a <ParameterGroup name="group"> at zero, as many characters long.
unsigned Zero(std::string& text, const char* group, const char* param) {
    const std::string head = std::string("<ParameterGroup name=\"") + group + "\">";
    const std::string key = std::string("<Param name=\"") + param + "\">";
    unsigned changed = 0;
    for(size_t at = text.find(head); at != std::string::npos; at = text.find(head, at + head.size())) {
        const size_t end = text.find("</ParameterGroup>", at);
        const size_t value = text.find(key, at) + key.size();
        const size_t close = text.find("</Param>", value);
        if(end == std::string::npos || value < key.size() || close == std::string::npos || close > end) continue;
        for(size_t i = value; i < close; ++i)
            if(text[i] >= '1' && text[i] <= '9') text[i] = '0';
        ++changed;
    }
    return changed;
}

bool Change(std::string& text) {
    if(text.find("<PostProcessEffects>") == std::string::npos) return false;
    if(GetConfig().noPostBlur) blurs = Zero(text, "Dof", "blurAmount") + Zero(text, "MotionBlur", "blurLength");
    if(GetConfig().noBloom) blooms = Zero(text, "FinalMix", "bloomAmount");
    return blurs || blooms;
}

} // namespace

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.vr || (!config.noPostBlur && !config.noBloom)) return;
    if(!game_files::Serve(L"postprocess\\effects.xml", game_files::Changed(L"postprocess\\effects.xml", &Change))) {
        Log("picture effects: GRID's own");
        return;
    }
    Log("picture effects in VR: depth of field and motion blur %s, bloom %s", blurs ? "off" : "on", blooms ? "off" : "on");
}

} // namespace grid1vr::picture_effects
