#pragma once
#include "common.h"
#include "replay_place.h"

// Which of GRID's cameras the race shows, by the name it has in the car's camera file: "head-cam",
// "bonnet", "chase_close" and so on, with "_reverse" while the player looks back. A replay goes from one to
// another by itself: those beside the track, and more of the car's.
namespace grid1vr::race_camera {

struct Shown {
    bool race = false;    // a race that runs or is paused; not the garage behind the menus, a scene of the same kind
    bool paused = false;  // it stands still, for the pause menu
    bool between = false; // between two races: the garage, or one that is loaded. A replay is neither
    bool replay = false;  // GRID films: an instant replay, Flashback's, the one after a race, your car after the finish or wrecked
    bool onCar = false;   // in the player's car or on it: cockpit, dashboard, bonnet, bumper
    bool fixed = false;   // it is fixed to a car,
    bool follows = false; // or flies behind or before one; neither: it stands somewhere, beside the track mostly
    bool none = false;    // GRID changes over from one to another and has none at the moment
    char name[32]{};      // empty when it is not known
};

// At game code ready; false when it cannot be told.
bool Install() noexcept;
// On the game's update thread, for the frame it prepares.
Shown Now() noexcept;
// The way that camera goes along beside the track, level with the car. False when it does not: then it stands, or moves a
// little by itself.
bool GoesAlong(replay_place::Way& way) noexcept;

} // namespace grid1vr::race_camera
