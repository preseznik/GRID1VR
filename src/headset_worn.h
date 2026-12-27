#pragma once
#include <windows.h>

// Whether somebody wears the headset, as a race has to know it that waits for them (race_pause.cpp). Only the
// arithmetic, checked in tests\native\checks.cpp.
namespace grid1vr::headset_worn {

enum class Now {
    On,   // it is worn. Also before it was for the first time: nothing waits for a headset that lies on the desk
    Off,  // it shows GRID to nobody
    Back, // somebody looks into it again, and gets a moment to find the wheel
};

class Watch {
public:
    // Milliseconds: a headset is pushed up and down again without the race being held; how long that moment is.
    static constexpr ULONGLONG kGone = 500, kMoment = 3000;

    // Once a frame: whether somebody sees GRID in it.
    Now Look(bool seen, ULONGLONG at) noexcept {
        if(seen != sees) {
            sees = seen;
            since = at;
        }
        was |= seen;
        const ULONGLONG lasted = at - since;
        if(seen) {
            if(now != Now::On) now = lasted < kMoment ? Now::Back : Now::On;
        } else if(was && (now == Now::Back || lasted >= kGone)) now = Now::Off;
        left = now == Now::Back ? unsigned((kMoment - lasted + 999) / 1000) : 0;
        return now;
    }
    Now Is() const noexcept { return now; }
    unsigned Left() const noexcept { return left; } // of that moment, in seconds

private:
    bool sees = false, was = false;
    ULONGLONG since = 0;
    Now now = Now::On;
    unsigned left = 0;
};

// Whether it sits on somebody's head: for the menus that are around them only then (vr_screen.cpp).
class Sits {
public:
    static constexpr ULONGLONG kRests = 1500; // milliseconds: until it has found its place there

    bool Look(bool seen, ULONGLONG at) noexcept { // once a frame, as above
        if(seen != sees) {
            sees = seen;
            since = at;
        }
        if(at - since >= (seen ? kRests : Watch::kGone)) sits = seen;
        return sits;
    }

private:
    bool sees = false, sits = false;
    ULONGLONG since = 0;
};

} // namespace grid1vr::headset_worn
