#pragma once
#include <algorithm>
#include <cmath>
#include <iterator>

// What the settings panel changes, and how much one press changes it (no Windows, no game:
// tests/native/checks.cpp).
namespace grid1vr::panel {

// Metres. The seat is in the recentred head frame (OpenXR axes: +X right, +Y up, +Z back);
// hudHeight and hudSide are the HUD centre's place relative to the eyes (negative: below, left).
struct Values {
    float seatX, seatY, seatZ;
    float hudDistance, hudWidth, hudHeight, hudSide;
    float screenDistance, screenWidth, screenHeight, screenCurve;
    float hudFollow;  // 1: the race HUD follows your view (else fixed in the cockpit)
    float fpsFixed;   // 1: the frame rate display stays fixed in place (else it follows your view)
};

enum class Page { Seat, Hud, Screen };
constexpr int kPages = 3;

// Every page is worked the same way: up and down for the height, left and right for the distance (the
// seat's: back and forward), with Shift sideways (the menu screen's: its curve), minus and plus for the size.
enum class Action { Up, Down, Left, Right, SideLeft, SideRight, Smaller, Larger, NextPage, Toggle, Reset, Save, Cancel };
constexpr int kActions = 13, kMoves = 8; // the first eight repeat while held

struct Move {
    float Values::*field;
    float step, minimum, maximum;
};

// What an action moves on a page; field null: nothing.
inline Move MoveOf(Page page, Action action) {
    static constexpr Move kNone{nullptr, 0, 0, 0};
    // Per page: height, distance, sideways, size; the step is for Up, Right, SideRight and Larger.
    static constexpr Move kTable[kPages][4] = {
        {{&Values::seatY, 0.005f, -1, 1}, {&Values::seatZ, -0.005f, -1, 1}, {&Values::seatX, 0.005f, -1, 1}, kNone},
        {{&Values::hudHeight, 0.01f, -1, 1}, {&Values::hudDistance, 0.05f, 0.3f, 10}, {&Values::hudSide, 0.01f, -1, 1}, {&Values::hudWidth, 0.05f, 0.1f, 10}},
        {{&Values::screenHeight, 0.05f, -2, 2}, {&Values::screenDistance, 0.1f, 0.5f, 10}, {&Values::screenCurve, 0.1f, 0, 1}, {&Values::screenWidth, 0.1f, 0.5f, 10}},
    };
    const int index = int(action);
    if(index >= kMoves) return kNone;
    Move move = kTable[int(page)][index / 2];
    const bool forward = action == Action::Up || (index > 1 && index % 2 == 1);
    if(!forward) move.step = -move.step;
    return move;
}

// Moves the value `times` steps. False when nothing changes: no such setting, or at its end.
inline bool Apply(Values& values, Page page, Action action, int times = 1) {
    if(action == Action::Toggle && page == Page::Hud) {
        values.hudFollow = values.hudFollow > 0.5f ? 0.0f : 1.0f;
        return true;
    }
    const Move move = MoveOf(page, action);
    if(!move.field) return false;
    float& field = values.*move.field;
    const float before = field, unit = std::fabs(move.step);
    field = std::clamp(std::round((field + move.step * float(times)) / unit) * unit, move.minimum, move.maximum); // no drift
    return field != before;
}

inline bool Reset(Values& values, Page page) {
    const Values before = values;
    switch(page) {
    case Page::Seat: values.seatX = values.seatY = values.seatZ = 0; break;
    case Page::Hud: values.hudDistance = 2; values.hudWidth = 2; values.hudHeight = -0.10f; values.hudSide = 0; values.hudFollow = 0; break;
    case Page::Screen: values.screenDistance = 2.2f; values.screenWidth = 2.8f; values.screenHeight = 0; values.screenCurve = 0; break;
    }
    for(int page_ = 0; page_ < kPages; ++page_)
        for(int i = 0; i < 4; ++i)
            if(const Move move = MoveOf(Page(page_), Action(i * 2)); move.field && values.*move.field != before.*move.field) return true;
    return values.hudFollow != before.hudFollow;
}

inline void Clamp(Values& values) {
    for(int page = 0; page < kPages; ++page)
        for(int i = 0; i < 4; ++i)
            if(const Move move = MoveOf(Page(page), Action(i * 2)); move.field) values.*move.field = std::clamp(values.*move.field, move.minimum, move.maximum);
    values.hudFollow = values.hudFollow > 0.5f ? 1.0f : 0.0f;
    values.fpsFixed = values.fpsFixed > 0.5f ? 1.0f : 0.0f;
}

} // namespace grid1vr::panel
