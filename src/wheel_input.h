#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

// The player's own wheel as its device reports it, and the dead zones set in the launcher (wheel_input.cpp).
namespace grid1vr::wheel_input {

void Install() noexcept; // at game code ready

// Where the player's wheel stands, -1 to 1 from one end of its way to the other, while GRID poses the car
// with `steering`. False without a wheel: GRID is driven with a controller or the keyboard.
bool Stands(float steering, float& wheel) noexcept;

// What GRID makes of an axis: nothing up to `dead`, all of it from `full` on, both shares of its way (of the
// way to one side, for a wheel).
struct Zone {
    float dead = 0, full = 1;
    bool operator==(const Zone&) const = default;
    float Of(float way) const noexcept { return full > dead ? std::clamp((way - dead) / (full - dead), 0.0f, 1.0f) : 0; }
    // The way it takes for this much steering, -1 to 1. Within the dead zone nobody can tell: the middle.
    float WayFor(float steering) const noexcept { return steering == 0 ? 0 : std::copysign(dead + (std::min)(std::fabs(steering), 1.0f) * (full - dead), steering); }
};

// One control set in the launcher, named as in GRID's files.
struct Axis {
    std::string action, device, input, reads;
    Zone zone;
};

// GRID1VR_AXES: "action|device|input|reads|dead zone|saturation", with a semicolon between two of them. One
// that is not whole is left out.
inline std::vector<Axis> Axes(std::string_view text) {
    std::vector<Axis> all;
    while(!text.empty()) {
        const size_t end = (std::min)(text.find(';'), text.size());
        std::string_view one = text.substr(0, end);
        text.remove_prefix((std::min)(end + 1, text.size()));
        std::string part[6];
        int parts = 0;
        for(bool more = true; more && parts < 6;) {
            const size_t bar = one.find('|');
            part[parts++] = one.substr(0, bar);
            more = bar != std::string_view::npos;
            if(more) one.remove_prefix(bar + 1);
        }
        if(parts < 6 || part[0].empty() || part[1].empty() || part[2].empty()) continue;
        const Zone zone{float(std::atof(part[4].c_str())), float(std::atof(part[5].c_str()))};
        if(zone.dead >= 0 && zone.dead < zone.full && zone.full <= 1) all.push_back({part[0], part[1], part[2], part[3], zone});
    }
    return all;
}

} // namespace grid1vr::wheel_input
