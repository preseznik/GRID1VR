#include "common.h"
#include "game_files.h"
#include <cstdio>
#include <cstdlib>

// Wheel weight and vibration (GRID1VR_FFB_WEIGHT / GRID1VR_FFB_EFFECTS=PERCENT, 0-200; unset or 100:
// GRID's own). GRID sets its force feedback per wheel in forcefeedback\devicesetup.xml:
// <FFBDevice name scaleForce scaleFriction baseFriction maxFriction scaleEffects delay />, an entry per
// wheel it knows and "default" for the others. It reads a copy with every wheel's steering forces and
// friction (scaleForce, scaleFriction, maxFriction) times the weight, and its effects (bumps, surfaces,
// impacts, gear changes: scaleEffects) times the vibration. The Xbox controller's entry stays as it is:
// its rumble has a setting of its own (pad_rumble.cpp). The game folder is not changed.
namespace grid1vr::ffb_scale {
namespace {

unsigned wheels = 0;

bool Scale(std::string& element, const char* attribute, unsigned percent) {
    const std::string head = std::string(" ") + attribute + "=\"";
    const size_t at = element.find(head);
    if(at == std::string::npos) return false;
    const size_t begin = at + head.size(), end = element.find('"', begin);
    if(end == std::string::npos) return false;
    const std::string own = element.substr(begin, end - begin);
    char* stop = nullptr;
    const double value = strtod(own.c_str(), &stop);
    if(stop == own.c_str()) return false;
    char text[32];
    snprintf(text, sizeof text, "%.3f", value * percent / 100);
    element.replace(begin, end - begin, text);
    return true;
}

bool Change(std::string& text) {
    wheels = 0;
    for(size_t at = 0; (at = text.find("<FFBDevice ", at)) != std::string::npos;) {
        const size_t end = text.find("/>", at);
        if(end == std::string::npos) return false;
        std::string element = text.substr(at, end - at);
        if(element.find("\"XBOX") == std::string::npos && element.find("\"Xbox") == std::string::npos) {
            bool any = false;
            for(const char* force : {"scaleForce", "scaleFriction", "maxFriction"}) any |= Scale(element, force, GetConfig().ffbWeight);
            any |= Scale(element, "scaleEffects", GetConfig().ffbEffects);
            wheels += any;
            text.replace(at, end - at, element);
        }
        at += element.size();
    }
    return wheels > 0;
}

} // namespace

void Install() noexcept {
    const unsigned weight = GetConfig().ffbWeight, effects = GetConfig().ffbEffects;
    if(weight == 100 && effects == 100) return;
    if(!game_files::Serve(L"forcefeedback\\devicesetup.xml", game_files::Changed(L"forcefeedback\\devicesetup.xml", &Change))) {
        Log("force feedback: GRID's own weight and vibration (forcefeedback\\devicesetup.xml could not be changed)");
        return;
    }
    Log("force feedback: wheel weight %u%%, vibration %u%% (%u wheel setups)", weight, effects, wheels);
}

} // namespace grid1vr::ffb_scale
