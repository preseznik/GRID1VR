#pragma once
#include "game_build.h"

// GRID told by its program instead of by its file. A copy from a disc or another store is another file
// than Steam's: something else is wrapped around the program, or nothing. Steam's 1.30 is the patch that
// Codemasters made for all of them (it names itself GRID_Patch_1.3.281559), so a file the mod does not
// know may well hold the program it does know. Samples of the code tell, once it can be read. Everything
// the mod needs is then where it is listed, and each part of the mod still compares its own places.
namespace grid1vr::build {

constexpr unsigned kSamples = 64, kSampleBytes = 256, kSampleStep = 0x22000;
constexpr unsigned kEnoughSamples = 48; // a copy may have changes of its own in a few

struct Code {
    uintptr_t image, at, end, dataEnd; // the program where it is loaded: its code from `at` to `end`, its data behind
    uint32_t samples[kSamples];        // a checksum of each
};
extern const Code kCode[Count];

uint32_t Checksum(const unsigned char* sample) noexcept;
// How many of a build's samples the program at `image` has. None while a part of it cannot be read: the
// mod looks at its listed places without asking again.
unsigned SameSamples(const Code& code, uintptr_t image, uintptr_t end) noexcept;

} // namespace grid1vr::build
