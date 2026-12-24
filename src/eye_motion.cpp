#include "eye_motion.h"
#include "scene.h"

// What the depth pass writes besides a pixel's depth is how far it has moved since the last picture. The
// pass keeps the camera's matrix of that picture, and each moving object its place in it: that one changes
// over when the number of the pass does.
//
// The last picture drawn is the other eye's. The two look to different sides of straight ahead, so the whole
// picture would seem to have moved, and be blurred as far as it goes. So the pass gets the matrix this eye
// had in the frame before, and the second eye's pass has the number of the first one: both compare with the
// objects' places in the frame before.
namespace grid1vr::eye_motion {
namespace {

using scene::Read;

// The pass in the main view, and its table.
constexpr unsigned kPass = 0x30;
constexpr uintptr_t kPassVtable[build::Count] = {0xCF4188};
// In it: the last camera's matrix, whether it has one (else it takes the present one), the pass's number.
constexpr unsigned kMatrix = 0x10, kKnown = 0x50, kNumber = 0x54, kMatrixSize = 64;
// How the pass begins, and ends: where it uses and keeps them.
constexpr build::Site kPlaces[][3] = {{
    {0x73064C, "b9 01 00 00 00 01 4e 54 80 7e 50 00 57 75 32 8b 45 08 0f 28 80 a0 01 00 00 0f 29 46 10"},
    {0x73068D, "8b 46 54 8b 7d 0c 89 86 d4 00 00 00 0f 28 46 10 0f 29 86 80 00 00 00"},
    {0x72AAE6, "8b 45 08 0f 28 80 a0 01 00 00 0f 29 46 10 0f 28 80 b0 01 00 00 0f 29 46 20"},
}};
static_assert(sizeof kPlaces / sizeof kPlaces[0] == build::Count);

uintptr_t vtable = 0;
struct { bool known; BYTE matrix[kMatrixSize]; } last[2]{}; // each eye's

BYTE* Pass(BYTE* view) {
    BYTE* pass = vtable ? Read<BYTE*>(view, kPass) : nullptr;
    return pass && Read<uintptr_t>(pass, 0) == vtable ? pass : nullptr;
}

} // namespace

void Before(BYTE* view, int eye) noexcept {
    BYTE* pass = Pass(view);
    if(!pass) return;
    pass[kKnown] = last[eye].known;
    if(last[eye].known) memcpy(pass + kMatrix, last[eye].matrix, kMatrixSize);
    if(eye == 1) --*reinterpret_cast<int*>(pass + kNumber);
}

void After(BYTE* view, int eye) noexcept {
    BYTE* pass = Pass(view);
    if(!pass) return;
    memcpy(last[eye].matrix, pass + kMatrix, kMatrixSize);
    last[eye].known = true;
    pass[kKnown] = 0; // for a flat picture after this one
}

void Forget() noexcept { last[0].known = last[1].known = false; }

void Install() noexcept {
    if(GetConfig().noPostBlur) return;
    if(build::MatchesAll("motion blur in the eyes", kPlaces[GetHost().build])) vtable = *ForBuild(kPassVtable);
    Log("motion blur in the eyes: %s", vtable ? "each compared with its own picture before" : "GRID's, which is wrong for them; it is better switched off");
}

} // namespace grid1vr::eye_motion
