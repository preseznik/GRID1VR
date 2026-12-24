#pragma once
#include "common.h"

// GRID's race as its telemetry task has it: once a frame on the game's update thread, also while the
// race is paused. The controller rumble reads the player's car there, the settings panel's pause finds
// the race, and the seat learns which car it is.
namespace grid1vr::race_task {

// The race, and the time this frame is long in seconds.
using Observer = void (*)(BYTE* race, const double* step);
// Attaches to the task, once; false if it cannot. At game code ready.
bool Install() noexcept;
void Add(Observer observer) noexcept; // before the first race
// The race that runs now; null when there has been none for a second.
BYTE* Race() noexcept;
// The human player's car in a race, as an observer gets it; null when nobody drives.
BYTE* Vehicle(const BYTE* race) noexcept;
// Its id, the name of its folder under cars\ ("" before the first race).
void CarId(char (&id)[16]) noexcept;

} // namespace grid1vr::race_task
