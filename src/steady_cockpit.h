#pragma once
#include "car_forces.h"
#include "scene.h"

// Steady camera (GRID1VR_STEADY_COCKPIT, on by default). In the car the game moves the camera with the
// driver's body and head: it leans with the G-forces, shakes, nods over kerbs. In a headset only the
// player's own head may do that. So the eyes stay where GRID's camera rests in the car: that is learned while no
// forces act on it, and stays as it is while the car brakes, speeds up or corners, however long that takes.
//
// And a level one (GRID1VR_LEVEL_CAMERA, likewise). In the cockpit GRID's camera looks 3 to 10 degrees down,
// which shows more of the car on a monitor. In a headset the world would lean by as much: the road ahead would
// rise, and what is level would not be so for you.
namespace grid1vr::steady_cockpit {

// `world`: the game camera's pose for this frame, in the player's car. Replaced by where the camera
// rests in the car, in the car's pose of this frame, and looking along the car's floor. When the game goes to
// another place in the car, the eyes follow in one step once its camera has got there. `held`: the race stands
// still (race_pause.h, or GRID's own pause menu), and the eyes stay where they are in the car. `forces`: whether
// GRID's camera leans now. When that is not known the eyes follow it slowly, by its average over about a second.
void Apply(const scene::Car& car, float (&world)[16], bool held, car_forces::Forces forces) noexcept;
// Outside the car: the next Apply starts afresh.
void Reset() noexcept;
// How the last Apply turned the camera about itself to look level: `turn` times GRID's pose looks as the eyes do.
void LevelTurn(float (&turn)[16]) noexcept;
#ifdef GRID1VR_TEST_HOOKS
void TellLean(bool tell) noexcept; // where GRID's camera and the eyes are in the car in each picture, into the log
#endif

} // namespace grid1vr::steady_cockpit
