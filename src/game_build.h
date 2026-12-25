#pragma once
#include <cstdint>

// Builds of grid.exe the mod knows. Every game address the mod uses is listed per build, each code
// address with the bytes that must be found there before anything is attached to or called. An unknown
// build runs unmodified; on a known build, a feature whose addresses are not known for it (zero) or
// whose bytes differ stays off.
//
// Steam's grid.exe is wrapped by SteamStub: its code section is encrypted in the file and readable only
// once the stub has run, so the file is told by its hash and the bytes are compared at the game's first
// Direct3DCreate9, never in DllMain. Another file may hold the same build: game_code.h.
namespace grid1vr::build {

enum Id : int {
    // Race Driver: GRID, Steam app 12750 (depot build 252066), patch 1.30: 14,476,288 bytes, linked
    // 2009-10-08, ImageBase 0x400000 without the dynamic-base flag (it loads at its preferred base),
    // not large address aware.
    Steam130,
    Count
};

struct KnownBuild {
    const char* sha256;
    const char* name;
};

inline constexpr KnownBuild kKnownBuilds[Count] = {
    {"dd7b0933abf0d421bec3fa6f123319d3d3cc7221e5ef82b7a1201c3d1979e48f", "1.30 (Steam)"},
};

// A code address and the bytes expected there: hex pairs, spaces between them ignored, "??" any byte.
struct Site {
    uintptr_t at;
    const char* bytes;
};

// An entry in one of the game's own tables (a class's functions, for the most part) and the function it
// holds: where the mod takes part without changing the program's code (table_hook.h).
struct Slot {
    uintptr_t at;
    Site function;
};

// The game's bytes at site.at match (false for an unknown site, at 0, or one outside the image).
bool Matches(const Site& site) noexcept;
// The same check for several sites; logs the first that differs, with `what`.
bool MatchesAll(const char* what, const Site* sites, unsigned count) noexcept;
template <unsigned N> bool MatchesAll(const char* what, const Site (&sites)[N]) noexcept {
    return MatchesAll(what, sites, N);
}

} // namespace grid1vr::build
