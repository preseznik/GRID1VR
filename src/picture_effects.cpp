#include "common.h"
#include "game_files.h"

// VR without the game's motion blur (GRID1VR_NO_POST_BLUR): in a headset it only makes the picture soft.
// GRID has a chain of picture effects without it, for the players who switch it off. In VR it gets that one
// whatever its settings say, by reading the one list of its chains for the other. Neither the settings nor
// the game folder are changed; on the monitor GRID does what it is set to.
// What the eyes leave out of the effects is in eye_shaders.cpp.
namespace grid1vr::picture_effects {

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.vr || !config.noPostBlur) return;
    std::wstring without = GetHost().path;
    without = without.substr(0, without.find_last_of(L"\\/") + 1) + L"postprocess\\dataset_noblur.xml";
    const bool served = GetFileAttributesW(without.c_str()) != INVALID_FILE_ATTRIBUTES && game_files::Serve(L"postprocess\\dataset.xml", without);
    Log("picture effects in VR: motion blur %s", served ? "off" : "as GRID is set");
}

} // namespace grid1vr::picture_effects
