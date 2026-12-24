#include "own_controls.h"
#include "table_hook.h"
#include <fstream>
#include <iterator>
#include <string>

// The driving controls set in the launcher, for more than one device, and for a player who has set controls in
// GRID's options before.
//
// GRID's files have a map of the controls for each kind of device. From them GRID takes the keyboard's keys and
// what belongs to one controller, the first it knows: pedals or a shifter with a USB plug of their own get
// nothing, whatever the map says about them. And it looks at them only while the player has no scheme of their
// own. That one, made in GRID's options and kept in the save, is the only one in which GRID uses every device
// that is named. So the launcher writes a whole scheme too, GRID1VR_FILES\ActionMap\grid1vr_scheme.xml (when
// the files alone would not do), and GRID loads it as it loads the save's, right after that. The save keeps
// the player's.
namespace grid1vr::own_controls {
namespace {

// GRID's controls as a part of the save: a table of {save, load, back to the defaults}.
struct Table {
    build::Slot save, load, reset;
};
constexpr Table kTable[build::Count] = {{
    {0xD00AFC, {0x7FC1C0, "83 ec 38 53 55 56 57 8b f1 e8 22 9f 06 00 8b 80 ac 02 00 00 8b 4e 24 8b 11 50 8b 42 08 68 00 44 00 00"}}, // thiscall(file) -> 0
    {0xD00B00, {0x83CD30, "83 ec 34 53 55 56 57 8b f1 e8 b2 93 02 00 8b 80 ac 02 00 00 8b 4e 24 8b 11 50 8b 42 08 68 00 44 00 00"}}, // thiscall(file) -> 0
    {0xD00B04, {0x83C390, "56 8b f1 8b 4e 28 6a 00 e8 13 85 27 00 8b 48 04 3b 48 08 74 15 8b 11 85 d2 74 07"}},                    // thiscall() -> 0
}};

// What can have a control in GRID. In a race it looks each of them up, set or not, and crashes over a missing one.
constexpr size_t kActions = 49;

Schemes schemes;

void Say(const char* when) {
    if(schemes.inUse) Log("driving controls: the launcher's scheme is in use (%s); the save keeps the player's own, \"%.32s\"", when, schemes.theirs.name);
    else Log("driving controls: GRID did not take the launcher's scheme (%s); it goes on with its own", when);
}

int __fastcall HookSave(void* controls, void*, File* file) { return schemes.Save(controls, file); }
int __fastcall HookLoad(void* controls, void*, File* file) {
    const int result = schemes.Load(controls, file);
    Say("the save's were loaded");
    return result;
}
int __fastcall HookReset(void* controls, void*) {
    const int result = schemes.Reset(controls);
    Say("GRID's defaults were set");
    return result;
}

} // namespace

void Install() noexcept {
    const Config& config = GetConfig();
    if(!config.files[0]) return;
    std::ifstream file(std::wstring(config.files) + L"\\ActionMap\\grid1vr_scheme.xml", std::ios::binary);
    if(!file) return;
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    size_t actions = 0;
    for(size_t at = 0; (at = text.find("<Action ", at)) != std::string::npos; ++at) ++actions;
    if(text.size() >= sizeof schemes.ours.scheme || actions < kActions) { // a zero ends it
        Log("driving controls: the launcher's scheme has %zu characters and %zu actions, GRID takes %zu and needs %zu; it goes on with its own", text.size(), actions, sizeof schemes.ours.scheme - 1, kActions);
        return;
    }
    memcpy(schemes.ours.scheme, text.data(), text.size());
    memcpy(schemes.ours.name, kOwnScheme, sizeof kOwnScheme);
    const Table* const table = ForBuild(kTable);
    if(!table) return;
    // Loading and saving belong together: without the save's own entry nothing else is touched.
    if(!SwapSlot(&table->save, "driving controls: saving them", &HookSave, &schemes.save)) return;
    if(!SwapSlot(&table->load, "driving controls: loading them", &HookLoad, &schemes.load) || !schemes.load) return;
    SwapSlot(&table->reset, "driving controls: GRID's defaults", &HookReset, &schemes.reset);
}

} // namespace grid1vr::own_controls
