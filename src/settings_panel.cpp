#include "settings_panel.h"
#include "panel_picture.h"
#include "input_filter.h"
#include "player_files.h"
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>

namespace grid1vr::panel {
namespace {

// The panel's keys. With Shift, left and right move sideways.
struct Key { int vk; BYTE dik; Action action; };
constexpr Key kKeys[] = {
    {VK_UP, 0xC8, Action::Up}, {VK_DOWN, 0xD0, Action::Down}, {VK_LEFT, 0xCB, Action::Left}, {VK_RIGHT, 0xCD, Action::Right},
    {VK_OEM_MINUS, 0, Action::Smaller}, {VK_SUBTRACT, 0x4A, Action::Smaller}, {VK_OEM_PLUS, 0, Action::Larger}, {VK_ADD, 0x4E, Action::Larger},
    {'H', 0, Action::NextPage}, {VK_SPACE, 0x39, Action::Toggle}, {VK_BACK, 0x0E, Action::Reset}, {VK_RETURN, 0x1C, Action::Save}, {VK_ESCAPE, 0x01, Action::Cancel}};
constexpr struct { BYTE dik; int vk; } kMoreDiks[] = {{0x9C, VK_RETURN} /*keypad Enter*/, {0x2A, VK_LSHIFT}, {0x36, VK_RSHIFT}};

// The controller's; the triggers and the left stick are read apart. The button that opens the panel
// comes from the launcher (GRID1VR_PANEL_PAD).
struct Button { WORD mask; Action action; };
constexpr Button kButtons[] = {
    {XINPUT_GAMEPAD_DPAD_UP, Action::Up}, {XINPUT_GAMEPAD_DPAD_DOWN, Action::Down}, {XINPUT_GAMEPAD_DPAD_LEFT, Action::Left}, {XINPUT_GAMEPAD_DPAD_RIGHT, Action::Right},
    {XINPUT_GAMEPAD_LEFT_SHOULDER, Action::SideLeft}, {XINPUT_GAMEPAD_RIGHT_SHOULDER, Action::SideRight}, {XINPUT_GAMEPAD_X, Action::NextPage},
    {XINPUT_GAMEPAD_LEFT_THUMB, Action::Toggle}, {XINPUT_GAMEPAD_Y, Action::Reset}, {XINPUT_GAMEPAD_A, Action::Save}, {XINPUT_GAMEPAD_B, Action::Cancel}};
constexpr SHORT kStickDirection = 16000; // of 32767: the left stick counts as a D-pad direction
constexpr BYTE kTriggerDown = 100;

constexpr unsigned Bit(Action action) { return 1u << int(action); }
constexpr unsigned kOpen = 1u << kActions; // the key or button that opens, and saves

std::atomic<bool> open{false};
std::atomic<bool> holdsRace{false};            // the race stands still for it
std::atomic<unsigned> openDik{0};
std::atomic<BYTE> uses[256]{};                 // for each key as the game reads it: its virtual key if the panel uses it, else 0
// Down since before the panel closed: hidden from the game until they have been up, the keys for a few frames, as
// the game may see that later than we do.
constexpr BYTE kLetUp = 3;
std::atomic<BYTE> still[256]{};
std::atomic<WORD> padStill[XUSER_MAX_COUNT]{};
bool holding = false; // some of the keys are
Picture shown{};
Values saved{};
unsigned version = 1, keysWas = 0, padWas = 0;
ULONGLONG since[kMoves]{}, next[kMoves]{};

bool Down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool GameHasFocus() {
    DWORD process = 0;
    const HWND foreground = GetForegroundWindow();
    if(foreground) GetWindowThreadProcessId(foreground, &process);
    return process == GetCurrentProcessId();
}

// Changes something the picture shows.
template <class T> void Show(T& field, const T& value) {
    if(field == value) return;
    field = value;
    ++version;
}

unsigned KeysHeld(bool& shift) {
    // The key that opens counts by itself only: with Alt it is Windows', with Shift Steam's.
    static bool wasDown = false, alone = false;
    const unsigned opens = GetConfig().panelKey;
    const bool down = opens && Down(int(opens)), ours = GameHasFocus();
    shift = ours && Down(VK_SHIFT);
    if(down && !wasDown) alone = ours && !shift && !Down(VK_MENU) && !Down(VK_CONTROL);
    wasDown = down;
    if(!ours) return 0;
    unsigned held = down && alone ? kOpen : 0;
    for(const Key& key : kKeys)
        if(Down(key.vk)) held |= Bit(!shift ? key.action : key.action == Action::Left ? Action::SideLeft : key.action == Action::Right ? Action::SideRight : key.action);
    return held;
}

// The keys that have been up since the panel closed are the game's again.
void LetUp() {
    if(!holding) return;
    holding = false;
    const bool ours = GameHasFocus();
    for(unsigned dik = 0; dik < std::size(still); ++dik) {
        const BYTE left = still[dik];
        if(!left) continue;
        still[dik] = ours && Down(uses[dik]) ? kLetUp : BYTE(left - 1);
        holding |= still[dik] != 0;
    }
}

// Whether or not the game window has the focus (the game reads its controllers either way).
unsigned PadHeld() {
    const WORD opens = WORD(GetConfig().panelPad);
    XINPUT_GAMEPAD pad{};
    if((!opens && !open) || !input::ReadPads(pad)) return 0;
    unsigned held = 0;
    for(const Button& button : kButtons)
        if((pad.wButtons & button.mask) && button.mask != opens) held |= Bit(button.action);
    if(pad.sThumbLY > kStickDirection) held |= Bit(Action::Up);
    if(pad.sThumbLY < -kStickDirection) held |= Bit(Action::Down);
    if(pad.sThumbLX < -kStickDirection) held |= Bit(Action::Left);
    if(pad.sThumbLX > kStickDirection) held |= Bit(Action::Right);
    if(pad.bLeftTrigger > kTriggerDown) held |= Bit(Action::Smaller);
    if(pad.bRightTrigger > kTriggerDown) held |= Bit(Action::Larger);
    if(opens && (pad.wButtons & opens) == opens) held |= kOpen;
    return held;
}

// The HUD and screen, for the launcher (which passes them back as GRID1VR_HUD_CM and
// GRID1VR_SCREEN_CM next time). Whole centimetres, as the launcher keeps them.
void SaveFile(const Values& v) {
    const auto cm = [](float metres) { return std::lround(metres * 100); };
    char text[400];
    sprintf_s(text, "HudDistanceCm=%ld\nHudWidthCm=%ld\nHudHeightCm=%ld\nHudSideCm=%ld\nScreenDistanceCm=%ld\nScreenWidthCm=%ld\nScreenHeightCm=%ld\nScreenCurvePercent=%ld\n"
                  "HudFollow=%d\nFpsFixed=%d\n",
            cm(v.hudDistance), cm(v.hudWidth), cm(v.hudHeight), cm(v.hudSide), cm(v.screenDistance), cm(v.screenWidth), cm(v.screenHeight), cm(v.screenCurve),
            v.hudFollow > 0.5f ? 1 : 0, v.fpsFixed > 0.5f ? 1 : 0);
    wchar_t path[MAX_PATH];
    if(!DataFile(L"panel.txt", path) || !player_files::Write(path, text)) {
        Log("settings panel: cannot write panel.txt");
        return;
    }
    Log("settings panel saved: HUD %ld cm ahead, %ld cm wide, %+ld cm high, %+ld cm right%s; screen %ld cm ahead, %ld cm wide, %+ld cm high, curve %ld%%", cm(v.hudDistance),
        cm(v.hudWidth), cm(v.hudHeight), cm(v.hudSide), v.hudFollow > 0.5f ? ", follows the view" : "", cm(v.screenDistance), cm(v.screenWidth), cm(v.screenHeight), cm(v.screenCurve));
}

void KeyName(unsigned vk, wchar_t (&out)[24]) {
    out[0] = 0;
    const unsigned dik = input::DikOf(vk);
    if(vk == VK_TAB) wcscpy_s(out, L"Tab");
    else if(vk >= VK_F1 && vk <= VK_F24) swprintf_s(out, L"F%u", vk - VK_F1 + 1);
    else if(dik) GetKeyNameTextW(LONG((dik & 0x7F) << 16 | (dik & 0x80 ? KF_EXTENDED << 16 : 0)), out, int(std::size(out)));
}

void Close() {
    // Before it counts as closed: the game reads its keys and controllers on other threads.
    for(unsigned dik = 0; dik < std::size(still); ++dik) still[dik] = uses[dik] ? kLetUp : BYTE(0);
    for(auto& buttons : padStill) buttons = 0xFFFF;
    holding = true;
    open = false;
    ++version;
}

// Names of GRID's cars, which the launcher writes for the session: "FOLDER=Name" lines, UTF-8.
std::wstring CarName(const char* car) {
    static std::vector<std::pair<std::string, std::wstring>> names = [] {
        std::vector<std::pair<std::string, std::wstring>> list;
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%s\\cars.txt", GetConfig().logDir);
        FILE* file{};
        if(!GetConfig().logDir[0] || _wfopen_s(&file, path, L"rb") || !file) return list;
        char line[256];
        while(fgets(line, sizeof line, file)) {
            line[strcspn(line, "\r\n")] = 0;
            char* name = strchr(line, '=');
            if(!name) continue;
            *name++ = 0;
            wchar_t wide[128]{};
            if(MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, int(std::size(wide)))) list.emplace_back(line, wide);
        }
        fclose(file);
        return list;
    }();
    for(const auto& [folder, name] : names)
        if(_stricmp(folder.c_str(), car) == 0) return name;
    return std::wstring(car, car + strlen(car));
}

} // namespace

bool IsOpen() noexcept { return open; }
void Leave() noexcept {
    if(!open) return;
    Close();
    for(auto& left : still) left = 0; // nobody polls the keys now
    holding = false;
    Log("settings panel closed: VR has stopped");
}
unsigned Version() noexcept { return version; }
bool Paint(BYTE* pixels) noexcept { return Paint(shown, pixels); }
void SetPaused(bool paused) noexcept {
    holdsRace = paused;
    Show(shown.paused, paused);
}
bool HoldsRace() noexcept { return open && holdsRace; }

void SetSeat(const char* car, const Values& values) noexcept {
    for(Values* seat : {&saved, &shown.values}) { // Cancel goes back to it too
        seat->seatX = values.seatX;
        seat->seatY = values.seatY;
        seat->seatZ = values.seatZ;
    }
    ++version;
    wchar_t name[std::size(shown.car)]{};
    if(car && car[0]) wcsncpy_s(name, CarName(car).c_str(), _TRUNCATE);
    if(!wcscmp(name, shown.car)) return;
    wcscpy_s(shown.car, name);
}

void FilterPad(DWORD user, XINPUT_GAMEPAD& pad) noexcept {
    if(user >= std::size(padStill)) return;
    const WORD held = pad.wButtons;
    WORD blocked = held & WORD(GetConfig().panelPad);
    if(open) {
        blocked = held;
        pad.sThumbLX = pad.sThumbLY = 0;
        pad.bLeftTrigger = pad.bRightTrigger = 0;
    } else {
        const WORD kept = padStill[user] & held;
        padStill[user] = kept;
        blocked |= kept;
    }
    pad.wButtons = WORD(held & ~blocked);
    static unsigned logged = 0; // each button once
    if(blocked & ~logged) {
        logged |= blocked;
        Log("input: the settings panel keeps controller buttons %04x from the game", blocked);
    }
}

bool BlocksDik(unsigned dik) noexcept {
    if((dik && dik == openDik) || HoldsRace()) return true;
    return dik < std::size(uses) && uses[dik] && (open || still[dik]);
}

Event Poll(Values& values, bool race, bool seated) noexcept {
    static bool ready = false;
    if(!ready) {
        ready = true;
        openDik = input::DikOf(GetConfig().panelKey);
        for(const Key& key : kKeys)
            if(const unsigned dik = key.dik ? key.dik : input::DikOf(unsigned(key.vk)); dik && dik < std::size(uses)) uses[dik] = BYTE(key.vk);
        for(const auto& key : kMoreDiks) uses[key.dik] = BYTE(key.vk);
        KeyName(GetConfig().panelKey, shown.openKey);
        wcscpy_s(shown.openPad, GetConfig().panelPad == XINPUT_GAMEPAD_BACK ? L"View" : GetConfig().panelPad == XINPUT_GAMEPAD_LEFT_THUMB ? L"Left stick"
                 : GetConfig().panelPad == XINPUT_GAMEPAD_RIGHT_THUMB ? L"Right stick" : L"");
    }
    bool shift = false;
    const unsigned keys = KeysHeld(shift), pad = PadHeld(), held = keys | pad;
    const unsigned pressed = (keys & ~keysWas) | (pad & ~padWas);
    const bool byPad = (pad & ~padWas) != 0;
    keysWas = keys;
    padWas = pad;
    LetUp();
    if(!open) {
        if(!(pressed & kOpen)) return Event::None;
        Clamp(values);
        saved = shown.values = values;
        // What is in front of you now: the seat and the HUD in a race, the HUD beside the track, else the menu screen.
        if(!race) shown.page = Page::Screen;
        else if(!seated) shown.page = Page::Hud;
        else if(shown.page == Page::Screen) shown.page = Page::Seat;
        shown.controller = byPad;
        shown.sideways = false;
        std::fill(std::begin(next), std::end(next), ~0ull); // what is held already moves nothing until it is pressed again
        open = true;
        ++version;
        Log("settings panel opened (%s)", byPad ? "controller" : "key");
        return Event::Opened;
    }
    if(pressed) Show(shown.controller, byPad);
    if(pressed & Bit(Action::Cancel)) {
        values = shown.values = saved;
        Close();
        Log("settings panel cancelled");
        return Event::Cancelled;
    }
    if(pressed & (Bit(Action::Save) | kOpen)) {
        Clamp(values);
        saved = shown.values = values;
        SaveFile(values);
        Close();
        return Event::Saved;
    }
    if(pressed & Bit(Action::NextPage)) Show(shown.page, Page((int(shown.page) + 1) % kPages));
    Show(shown.sideways, shift || (held & (Bit(Action::SideLeft) | Bit(Action::SideRight))) != 0);
    bool changed = false;
    if(pressed & Bit(Action::Reset)) changed |= Reset(values, shown.page);
    if(pressed & Bit(Action::Toggle)) changed |= Apply(values, shown.page, Action::Toggle);
    // One step a press; held, one every 90 ms after 350 ms, and more at a time the longer it is held.
    const ULONGLONG now = GetTickCount64();
    for(int i = 0; i < kMoves; ++i) {
        const unsigned bit = 1u << i, opposite = 1u << (i ^ 1);
        if(pressed & bit) {
            since[i] = now;
            next[i] = now + 350;
            changed |= Apply(values, shown.page, Action(i));
        } else if((held & bit) && !(held & opposite) && now >= next[i]) {
            next[i] = now + 90;
            changed |= Apply(values, shown.page, Action(i), now - since[i] > 4000 ? 4 : now - since[i] > 2000 ? 2 : 1);
        }
    }
    if(!changed) return Event::None;
    shown.values = values;
    ++version;
    return Event::Changed;
}

} // namespace grid1vr::panel
