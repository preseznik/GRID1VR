#pragma once
#include "common.h"

// In VR GRID's sounds stay where they are when the player turns their head. GRID places each sound from its
// camera and knows nothing of the head, so in headphones all of them would turn along with it. Loudspeakers in
// a room stay in place by themselves: with those it is turned off (GRID1VR_HEAD_SOUND=0).
namespace grid1vr::head_sound {

void Install() noexcept;
// For every picture in the headset: the camera GRID places its sounds from, and what both eyes see from
// (rows right, up, back). On the flat screen the screen stands for the camera: it is heard from there.
void Head(const float (&camera)[16], const float (&left)[16], const float (&right)[16]) noexcept;
// On the game's update thread, for each frame it prepares: where you are while GRID films from somewhere else, null when it
// films from your place; and whether you stand there, or go along as its camera does. You hear the cars from there, how loud and
// how high they are too.
void Stand(const float* at, bool stays) noexcept;
#ifdef GRID1VR_TEST_HOOKS
void TellVoices(int list) noexcept; // the placed sounds of the next update, into the log with that number
void AllRight(bool on) noexcept;    // every sound with a place comes from the right: for a recording
#endif

} // namespace grid1vr::head_sound
