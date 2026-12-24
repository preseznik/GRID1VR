#pragma once
#include "common.h"

// Which of GRID's cameras the race shows, by the name it has in the car's camera file: "head-cam",
// "bonnet", "chase_close" and so on, with "_reverse" while the player looks back.
namespace grid1vr::race_camera {

struct Shown {
    bool race = false;    // a race that runs or is paused; not the garage behind the menus, a scene of the same kind
    bool paused = false;  // it stands still, for the pause menu
    bool between = false; // between two races: the garage, or one that is loaded. A replay is neither
    bool onCar = false;   // in the player's car or on it: cockpit, dashboard, bonnet, bumper
    char name[32]{};      // empty when it is not known
};

// At game code ready; false when it cannot be told.
bool Install() noexcept;
// On the game's update thread, for the frame it prepares.
Shown Now() noexcept;

} // namespace grid1vr::race_camera
