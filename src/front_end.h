#pragma once
#include "common.h"

// What GRID's front end shows. Its menus stand as letters in scenes of its own, each with cameras of its own, and are drawn
// into the main view as a race is: the garage; the title and the loading screens; and in the world of a race its pause, the start
// and the results.
namespace grid1vr::front_end {

struct Shown {
    bool garage = false; // the menus' garage,
    bool tour = false;   // in which GRID's camera drives around by itself, to show you a new one or a podium
};
// On the game's update thread, for the frame it prepares, as are Page(), OnFloor() and Carry().
Shown Now() noexcept;

// The camera of the garage's page that is shown, or that GRID's camera is flying to: its place and what it looks at, in metres. False
// when GRID tells of none.
struct PageCamera {
    float at[3], to[3];
    float lens;       // how much more it sees up and down than GRID's camera just now: 1 the same
    unsigned flights; // still to go
};
bool Page(PageCamera& page) noexcept;
// GRID shows a car from several cameras, one after the other, and some of them begin up under the roof, where nobody can stand. While such a
// one films you stay where you saw the car from before, or, as you come from a page, are at the nearest of the others. Then it is true.
bool OnFloor(PageCamera& page, const float (&you)[3]) noexcept;

// Is it you who moves that camera, around a car, in one of the two workshops?
bool Steered() noexcept;

// The letters and boards of the garage's menus elsewhere in the frame that is being prepared, until it is drawn: `carry` is applied to
// all their places (axes and a place in its rows, metres).
void Carry(const float (&carry)[16]) noexcept;
void PutBack() noexcept;

void Install() noexcept;

#ifdef GRID1VR_TEST_HOOKS
void Tell(bool tell) noexcept; // in each frame: what is shown and where its camera is, into the log
void TestCamera(int number) noexcept; // you are at the garage's camera of that number, whatever page is shown; -1 as usual
void TellFrame(const float (&camera)[16], float fov, float nearPlane, float farPlane) noexcept;
#endif

} // namespace grid1vr::front_end
