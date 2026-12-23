#include "settings_panel.h"
#include "input_filter.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <iterator>
#include <shlobj.h>
#include <objidl.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

namespace grid1vr::panel {
namespace {

// One line of the panel: which value, its step, range and default, and how it is shown.
struct Row {
    const wchar_t* group;
    const wchar_t* name;
    float Values::*field;
    float sign;            // shown value = sign * field (seat forward is -Z)
    float step, minimum, maximum, fallback;
};
const Row kRows[] = {
    {L"Seat", L"Sideways", &Values::seatX, 1, 0.005f, -1, 1, 0},
    {L"Seat", L"Height", &Values::seatY, 1, 0.005f, -1, 1, 0},
    {L"Seat", L"Forward", &Values::seatZ, -1, 0.005f, -1, 1, 0},
    {L"Race HUD", L"Distance", &Values::hudDistance, 1, 0.05f, 0.3f, 10, 2.0f},
    {L"Race HUD", L"Width", &Values::hudWidth, 1, 0.05f, 0.1f, 10, 2.0f},
    {L"Race HUD", L"Height", &Values::hudHeight, 1, 0.01f, -1, 1, -0.10f},
    {L"Race HUD", L"Follows your view", &Values::hudFollow, 1, 1, 0, 1, 0},
    {L"Menu screen", L"Distance", &Values::screenDistance, 1, 0.1f, 0.5f, 10, 2.2f},
    {L"Menu screen", L"Width", &Values::screenWidth, 1, 0.1f, 0.5f, 10, 2.8f},
    {L"Menu screen", L"Height", &Values::screenHeight, 1, 0.05f, -2, 2, 0},
    {L"Menu screen", L"Curve", &Values::screenCurve, 1, 0.1f, 0, 1, 0},
    {L"Frame rate display", L"Fixed in place", &Values::fpsFixed, 1, 1, 0, 1, 1},
};
// An on/off row (step 1 between 0 and 1).
bool OnOff(const Row& row) { return row.step == 1 && row.minimum == 0 && row.maximum == 1; }
constexpr int kRowCount = int(std::size(kRows));

// DirectInput codes of the keys the panel uses (besides the panel key's own).
constexpr BYTE kPanelDiks[] = {0xC8 /*Up*/, 0xD0 /*Down*/, 0xCB /*Left*/, 0xCD /*Right*/, 0x1C /*Enter*/, 0x9C /*keypad Enter*/,
                               0x01 /*Esc*/, 0x0E /*Backspace*/};
constexpr int kPanelVks[] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_RETURN, VK_ESCAPE, VK_BACK};

// The controller's buttons the panel uses (D-pad, A, B, X, Y); its open button comes from the
// launcher (GRID1VR_PANEL_PAD). In the key state below the controller's buttons count as the keys
// they stand for, and the open button as kPadOpen (a virtual-key code no key has).
constexpr WORD kPadPanel = XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT |
                           XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_Y;
constexpr int kPadOpen = 0x07;
constexpr SHORT kStickDirection = 16000; // of 32767: the left stick counts as a D-pad direction

std::atomic<bool> open{false}, holding{false}; // holding: panel keys still down after it closed
std::atomic<WORD> padHolding{0};               // the panel's controller buttons still down after it closed
std::atomic<unsigned> openDik{0};
Values shown{}, saved{};
int selected = 0;
unsigned version = 1;
bool keyWas[256]{};
ULONGLONG repeatAt = 0, heldSince = 0, rowRepeatAt = 0, rowHeldSince = 0;
bool gdiplusReady = false;
ULONG_PTR gdiplusToken = 0;

bool Down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool GameHasFocus() {
    DWORD process = 0;
    const HWND foreground = GetForegroundWindow();
    if(foreground) GetWindowThreadProcessId(foreground, &process);
    return process == GetCurrentProcessId();
}

// Pressed since the last poll.
bool Pressed(int vk, const bool (&now)[256]) { return now[vk] && !keyWas[vk]; }

float& Field(Values& values, int row) { return values.*(kRows[row].field); }

void Clamp(Values& values) {
    for(int i = 0; i < kRowCount; ++i) Field(values, i) = std::clamp(Field(values, i), kRows[i].minimum, kRows[i].maximum);
}

bool PanelPath(wchar_t (&path)[MAX_PATH]) {
    wchar_t* local = nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) || !local) return false;
    const bool ok = swprintf_s(path, L"%s\\GRID1VR", local) > 0;
    CoTaskMemFree(local);
    if(!ok) return false;
    CreateDirectoryW(path, nullptr);
    return wcscat_s(path, L"\\panel.txt") == 0;
}

// The HUD and screen, for the launcher (which passes them back as GRID1VR_HUD_CM and
// GRID1VR_SCREEN_CM next time). Whole centimetres, as the launcher keeps them.
void SaveFile(const Values& v) {
    wchar_t path[MAX_PATH];
    FILE* file{};
    if(!PanelPath(path) || _wfopen_s(&file, path, L"w") || !file) {
        Log("settings panel: cannot write panel.txt");
        return;
    }
    fprintf(file, "HudDistanceCm=%ld\nHudWidthCm=%ld\nHudHeightCm=%ld\nScreenDistanceCm=%ld\nScreenWidthCm=%ld\nScreenHeightCm=%ld\nScreenCurvePercent=%ld\n"
                  "HudFollow=%d\nFpsFixed=%d\n",
            std::lround(v.hudDistance * 100), std::lround(v.hudWidth * 100), std::lround(v.hudHeight * 100),
            std::lround(v.screenDistance * 100), std::lround(v.screenWidth * 100), std::lround(v.screenHeight * 100),
            std::lround(v.screenCurve * 100), v.hudFollow > 0.5f ? 1 : 0, v.fpsFixed > 0.5f ? 1 : 0);
    fclose(file);
    Log("settings panel saved: HUD %.0f cm ahead, %.0f cm wide, %+.0f cm high; screen %.0f cm ahead, %.0f cm wide, %+.0f cm high, "
        "curve %.0f%%", v.hudDistance * 100, v.hudWidth * 100, v.hudHeight * 100, v.screenDistance * 100, v.screenWidth * 100,
        v.screenHeight * 100, v.screenCurve * 100);
}

void Close() {
    open = false;
    holding = true;
    padHolding = kPadPanel;
    ++version;
}

} // namespace

bool IsOpen() noexcept { return open; }
unsigned Version() noexcept { return version; }

wchar_t seatHeading[48] = L"Seat (all cars)";
void SetSeatCar(const char* car) noexcept {
    wchar_t heading[48];
    if(car && car[0]) swprintf_s(heading, L"Seat (car %hs)", car);
    else wcscpy_s(heading, L"Seat (all cars)");
    if(wcscmp(heading, seatHeading) != 0) {
        wcscpy_s(seatHeading, heading);
        ++version;
    }
}

WORD BlockedPadButtons(WORD held) noexcept {
    WORD blocked = held & WORD(GetConfig().panelPad);
    if(open) return blocked | (held & kPadPanel);
    const WORD still = padHolding.load() & held;
    if(still != padHolding.load()) padHolding = still;
    return blocked | still;
}

bool BlocksPadStick() noexcept { return open; }

bool BlocksDik(unsigned dik) noexcept {
    if(dik && dik == openDik) return true;
    if(!open && !holding) return false;
    for(BYTE panelDik : kPanelDiks)
        if(panelDik == dik) return true;
    return false;
}

Event Poll(Values& values) noexcept {
    const unsigned key = GetConfig().panelKey;
    if(!openDik && key) openDik = MapVirtualKeyW(key, MAPVK_VK_TO_VSC);
    bool now[256]{};
    if(GameHasFocus()) {
        for(int vk : kPanelVks) now[vk] = Down(vk);
        if(key) now[key] = Down(int(key));
    }
    // The controller, whether or not the game window has the focus (the game reads it either way).
    const WORD padKey = WORD(GetConfig().panelPad);
    XINPUT_GAMEPAD pad{};
    if((padKey || open) && input::ReadPads(pad)) {
        const WORD b = pad.wButtons;
        now[VK_UP] |= (b & XINPUT_GAMEPAD_DPAD_UP) || pad.sThumbLY > kStickDirection;
        now[VK_DOWN] |= (b & XINPUT_GAMEPAD_DPAD_DOWN) || pad.sThumbLY < -kStickDirection;
        now[VK_LEFT] |= (b & XINPUT_GAMEPAD_DPAD_LEFT) || pad.sThumbLX < -kStickDirection;
        now[VK_RIGHT] |= (b & XINPUT_GAMEPAD_DPAD_RIGHT) || pad.sThumbLX > kStickDirection;
        now[VK_RETURN] |= (b & XINPUT_GAMEPAD_A) != 0;
        now[VK_ESCAPE] |= (b & XINPUT_GAMEPAD_B) != 0;
        now[VK_BACK] |= (b & (XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_Y)) != 0;
        now[kPadOpen] = padKey && (b & padKey) == padKey;
    }
    Event event = Event::None;
    if(holding) {
        bool any = false;
        for(int vk : kPanelVks) any = any || now[vk];
        if(!any) holding = false;
    }
    if(!open) {
        if((key && Pressed(int(key), now)) || Pressed(kPadOpen, now)) {
            Clamp(values);
            saved = shown = values;
            open = true;
            holding = false;
            heldSince = repeatAt = rowHeldSince = rowRepeatAt = 0;
            ++version;
            event = Event::Opened;
            Log("settings panel opened (%s)", Pressed(kPadOpen, now) ? "controller" : "key");
        }
    } else if(Pressed(VK_ESCAPE, now)) {
        values = shown = saved;
        Close();
        event = Event::Cancelled;
        Log("settings panel cancelled");
    } else if(Pressed(VK_RETURN, now) || (key && Pressed(int(key), now)) || Pressed(kPadOpen, now)) {
        Clamp(values);
        saved = shown = values;
        SaveFile(values);
        Close();
        event = Event::Saved;
    } else {
        // Up / down: one row a press; held, a row every 120 ms after 400 ms.
        const ULONGLONG tick = GetTickCount64();
        const int vertical = (now[VK_DOWN] ? 1 : 0) - (now[VK_UP] ? 1 : 0);
        int moved = 0;
        if(vertical && (Pressed(VK_UP, now) || Pressed(VK_DOWN, now))) {
            moved = vertical;
            rowHeldSince = tick;
            rowRepeatAt = tick + 400;
        } else if(vertical && rowHeldSince && tick >= rowRepeatAt) {
            moved = vertical;
            rowRepeatAt = tick + 120;
        } else if(!vertical) {
            rowHeldSince = 0;
        }
        if(moved) {
            selected = (selected + moved + kRowCount) % kRowCount;
            ++version;
        }
        const Row& row = kRows[selected];
        float change = 0;
        const int direction = (now[VK_RIGHT] ? 1 : 0) - (now[VK_LEFT] ? 1 : 0);
        if(direction && (Pressed(VK_RIGHT, now) || Pressed(VK_LEFT, now))) {
            change = float(direction);
            heldSince = tick;
            repeatAt = tick + 400;
        } else if(direction && heldSince && tick >= repeatAt) {
            change = float(direction) * (tick - heldSince > 2000 ? 5.0f : 1.0f);
            repeatAt = tick + 60;
        } else if(!direction) {
            heldSince = 0;
        }
        if(Pressed(VK_BACK, now)) {
            Field(values, selected) = row.fallback;
            event = Event::Changed;
        } else if(change != 0) {
            float& field = Field(values, selected);
            field = std::clamp(field + change * row.step * row.sign, row.minimum, row.maximum);
            field = std::round(field / row.step) * row.step; // no drift from repeated float steps
            event = Event::Changed;
        }
        if(event == Event::Changed) {
            shown = values;
            ++version;
        }
    }
    for(int vk : kPanelVks) keyWas[vk] = now[vk];
    if(key) keyWas[key] = now[key];
    keyWas[kPadOpen] = now[kPadOpen];
    return event;
}

bool Paint(BYTE* pixels) noexcept {
    using namespace Gdiplus;
    if(!gdiplusReady) {
        GdiplusStartupInput startup;
        if(GdiplusStartup(&gdiplusToken, &startup, nullptr) != Ok) return false;
        gdiplusReady = true;
    }
    Bitmap bitmap(INT(kWidth), INT(kHeight), INT(kWidth * 4), PixelFormat32bppPARGB, pixels);
    if(bitmap.GetLastStatus() != Ok) return false;
    Graphics g(&bitmap);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.Clear(Color(255, 24, 26, 30));
    const Color accentColor(255, 240, 150, 40); // accent
    SolidBrush white(Color(255, 236, 240, 246)), grey(Color(255, 150, 156, 166)), accent(accentColor),
        highlight(Color(255, 60, 48, 30));
    Font title(L"Segoe UI", 46, FontStyleBold, UnitPixel), group(L"Segoe UI", 28, FontStyleBold, UnitPixel),
        normal(L"Segoe UI", 32, FontStyleRegular, UnitPixel), bold(L"Segoe UI", 32, FontStyleBold, UnitPixel),
        fine(L"Segoe UI", 26, FontStyleRegular, UnitPixel);
    StringFormat right;
    right.SetAlignment(StringAlignmentFar);
    auto text = [&](const wchar_t* s, float x, float y, float w, float h, Font& font, Brush& brush, const StringFormat* format = nullptr) {
        g.DrawString(s, -1, &font, RectF(x, y, w, h), format, &brush);
    };
    text(L"GRID 1 VR SETTINGS", 40, 28, 690, 64, title, white);
    float y = 112;
    const wchar_t* lastGroup = nullptr;
    wchar_t value[32];
    for(int i = 0; i < kRowCount; ++i) {
        const Row& row = kRows[i];
        if(!lastGroup || wcscmp(lastGroup, row.group) != 0) {
            y += 8;
            text(wcscmp(row.group, L"Seat") == 0 ? seatHeading : row.group, 40, y, 690, 40, group, accent);
            y += 40;
            lastGroup = row.group;
        }
        if(i == selected) {
            g.FillRectangle(&highlight, 28.f, y - 2, 712.f, 44.f);
            Pen bar(accentColor, 6);
            g.DrawLine(&bar, 31.f, y, 31.f, y + 40);
        }
        float shownValue = row.sign * (shown.*(row.field));
        if(std::fabs(shownValue) < 0.0005f) shownValue = 0; // no "-0.0 cm"
        const bool signed_ = row.minimum < 0;
        swprintf_s(value, signed_ ? L"%+.1f cm" : L"%.0f cm", shownValue * 100);
        if(!signed_ && row.step < 0.01f) swprintf_s(value, L"%.1f cm", shownValue * 100);
        if(row.field == &Values::screenCurve) swprintf_s(value, shownValue > 0 ? L"%.0f %%" : L"flat", shownValue * 100);
        if(OnOff(row)) wcscpy_s(value, shownValue > 0.5f ? L"On" : L"Off");
        text(row.name, 64, y, 400, 48, i == selected ? bold : normal, white);
        text(value, 380, y, 340, 48, i == selected ? bold : normal, i == selected ? accent : white, &right);
        y += 44;
    }
    y = 1024 - 4 * 38 - 26;
    const wchar_t* help[] = {L"\x2191 / \x2193  choose      \x2190 / \x2192  change (hold: faster)",
                             L"Backspace (controller X or Y)  default",
                             L"Enter or Tab (A)  save & close",
                             L"Esc (B)  cancel (put everything back)"};
    for(const wchar_t* line : help) {
        text(line, 40, y, 700, 38, fine, grey);
        y += 38;
    }
    return g.GetLastStatus() == Ok;
}

} // namespace grid1vr::panel
