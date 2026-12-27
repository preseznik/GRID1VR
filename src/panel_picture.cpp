#include "panel_picture.h"
#include "letters.h"
#include <cmath>
#include <cstdio>
#include <cwchar>

namespace grid1vr::panel {
namespace {

using namespace Gdiplus;

// The launcher's dark colours (launcher/Wpf/Theme.cs).
const Color kSurface(246, 0x17, 0x18, 0x12), kCell(255, 0x23, 0x24, 0x1D), kDial(255, 0x26, 0x27, 0x22), kLine(255, 0x45, 0x47, 0x3A), kEdge(255, 0x7D, 0x7F, 0x68),
    kInk(255, 0xE9, 0xED, 0xC7), kMuted(255, 0xB1, 0xB3, 0x92), kAccent(255, 0xF2, 0xB3, 0x1B), kOnFill(255, 0x1D, 0x17, 0x05), kOff(255, 0x4A, 0x4B, 0x40);

// GRID's dial: three round corners and a square one at the lower right.
void Shape(GraphicsPath& path, float x, float y, float w, float h, float r) {
    const float square = (std::min)(r, 4.0f);
    path.AddArc(x, y, r * 2, r * 2, 180, 90);
    path.AddArc(x + w - r * 2, y, r * 2, r * 2, 270, 90);
    path.AddArc(x + w - square * 2, y + h - square * 2, square * 2, square * 2, 0, 90);
    path.AddArc(x, y + h - r * 2, r * 2, r * 2, 90, 90);
    path.CloseFigure();
}

struct Painter {
    Graphics& g;

    // Text with its left end, middle or right end at x (align -1, 0, 1) and its middle at y. Its width.
    float Text(const wchar_t* text, float x, float y, float size, const Color& color, int align = -1, bool heading = false, float room = 0, float stretch = 1) {
        const letters::Face face = heading ? letters::Face::Heading : letters::Face::Body;
        float width = letters::Width(text, size, face) * stretch;
        if(room > 0 && width > room) { size *= room / width; width = room; }
        letters::Draw(g, text, align < 0 ? x : align == 0 ? x - width / 2 : x - width, y + size * 0.35f, size, face, color, stretch); // y: the middle of the capitals
        return width;
    }
    void Box(float x, float y, float w, float h, float r, const Color& fill, const Color& edge, float line = 2) {
        GraphicsPath path;
        Shape(path, x, y, w, h, r);
        SolidBrush brush(fill);
        Pen pen(edge, line);
        g.FillPath(&brush, &path);
        g.DrawPath(&pen, &path);
    }
    void Lamp(float x, float y, float r, bool on) {
        if(on) {
            SolidBrush glow(Color(50, 0xF2, 0xB3, 0x1B));
            g.FillEllipse(&glow, x - r * 1.8f, y - r * 1.8f, r * 3.6f, r * 3.6f);
        }
        SolidBrush brush(on ? kAccent : kOff);
        g.FillEllipse(&brush, x - r, y - r, r * 2, r * 2);
    }
    void Arrow(float x, float y, float dx, float dy) {
        SolidBrush brush(kAccent);
        const PointF points[] = {{x + dx * 26, y + dy * 26}, {x - dx * 12 - dy * 27, y - dy * 12 + dx * 27}, {x - dx * 12 + dy * 27, y - dy * 12 - dx * 27}};
        GraphicsPath path;
        path.AddPolygon(points, 3);
        Pen pen(kAccent, 5);
        pen.SetLineJoin(LineJoinRound);
        g.FillPath(&brush, &path);
        g.DrawPath(&pen, &path);
    }
    // A key; its width.
    float Key(const wchar_t* text, float x, float y) {
        const float words = letters::Width(text, 22, letters::Face::Heading), width = (std::max)(40.0f, words + 22);
        Box(x, y - 19, width, 38, 9, kCell, kEdge, 1.6f);
        Text(text, x + width / 2, y, 22, kInk, 0, true);
        return width;
    }
    // Keys and what they do: "↑|↓" are two keys, "Shift+←" keys held together.
    void Hint(const wchar_t* keys, const wchar_t* what, float x, float y, float room) {
        const float from = x;
        wchar_t list[64];
        wcscpy_s(list, keys);
        for(wchar_t* at = list; *at;) {
            wchar_t* end = at;
            while(*end && *end != L'|' && (*end != L'+' || end == at)) ++end;
            const wchar_t then = *end;
            *end = 0;
            x += Key(at, x, y) + 5;
            if(then == L'+') x += Text(L"+", x + 2, y, 22, kMuted) + 9;
            at = then ? end + 1 : end;
        }
        Text(what, x + 8, y, 25, kMuted, -1, false, room - (x + 8 - from));
    }
};

const wchar_t* const kNames[kPages] = {L"Seat", L"Race HUD", L"Menu screen"};

void Centimetres(float metres, wchar_t (&out)[24]) {
    float cm = metres * 100;
    if(std::fabs(cm) < 0.05f) cm = 0; // no "-0"
    swprintf_s(out, std::fabs(cm - std::round(cm)) < 0.05f ? L"%+.0f cm" : L"%+.1f cm", cm);
    if(cm == 0) wcscpy_s(out, L"0 cm");
}
void Metres(float metres, wchar_t (&out)[24]) { swprintf_s(out, L"%.2f m", metres); }

// ---- The pictures: 680 x 420 at 44, 184, the middle at 384, 394.

void SeatPicture(Painter& p, bool sideways) {
    Pen shell(kInk, 20), thin(kEdge, 9);
    for(Pen* pen : {&shell, &thin}) { pen->SetLineJoin(LineJoinRound); pen->SetStartCap(LineCapRound); pen->SetEndCap(LineCapRound); }
    SolidBrush dial(kDial), accent(kAccent);
    Pen ring(kInk, 6), eye(kAccent, 5);
    if(sideways) { // from behind: the seat's back, the wheel beyond it
        p.g.DrawArc(&thin, 304.f, 316.f, 160.f, 160.f, 200, 140);
        GraphicsPath back;
        Shape(back, 328, 352, 112, 128, 30);
        p.g.FillPath(&dial, &back);
        Pen outline(kInk, 14);
        outline.SetLineJoin(LineJoinRound);
        p.g.DrawPath(&outline, &back);
        p.g.FillEllipse(&dial, 354.f, 288.f, 60.f, 60.f);
        p.g.DrawEllipse(&ring, 354.f, 288.f, 60.f, 60.f);
        p.g.FillEllipse(&accent, 366.f, 312.f, 10.f, 10.f);
        p.g.FillEllipse(&accent, 392.f, 312.f, 10.f, 10.f);
    } else { // from the left, the car's front at the right
        const PointF wheel[] = {{500, 356}, {476, 424}}, column[] = {{489, 392}, {538, 410}};
        p.g.DrawLines(&thin, column, 2);
        Pen rim(kEdge, 13);
        rim.SetStartCap(LineCapRound);
        rim.SetEndCap(LineCapRound);
        p.g.DrawLines(&rim, wheel, 2);
        GraphicsPath seat;
        const PointF curve[] = {{306, 292}, {314, 352}, {322, 412}, {344, 470}, {380, 486}, {414, 484}, {450, 462}};
        seat.AddBeziers(curve, 7);
        p.g.DrawPath(&shell, &seat);
        p.g.FillEllipse(&dial, 342.f, 292.f, 66.f, 66.f);
        p.g.DrawEllipse(&ring, 342.f, 292.f, 66.f, 66.f);
        p.g.FillEllipse(&accent, 386.f, 314.f, 13.f, 13.f);
    }
}

void HudPicture(Painter& p) {
    // The windscreen, and the HUD's parts in their places.
    Pen frame(kEdge, 7), part(kInk, 7), needle(kAccent, 8);
    frame.SetLineJoin(LineJoinRound);
    needle.SetStartCap(LineCapRound);
    needle.SetEndCap(LineCapRound);
    const PointF screen[] = {{238, 306}, {530, 306}, {578, 484}, {190, 484}};
    p.g.DrawPolygon(&frame, screen, 4);
    SolidBrush ink(kInk), muted(kEdge);
    p.g.FillRectangle(&ink, 262.f, 328.f, 58.f, 12.f);
    p.g.FillRectangle(&muted, 262.f, 348.f, 38.f, 8.f);
    p.g.FillRectangle(&ink, 456.f, 328.f, 48.f, 12.f);
    p.g.DrawEllipse(&part, 232.f, 406.f, 54.f, 54.f);
    p.g.DrawArc(&part, 470.f, 396.f, 72.f, 72.f, 135, 270);
    p.g.DrawLine(&needle, 506.f, 432.f, 526.f, 412.f);
}

void ScreenPicture(Painter& p, float curve) {
    // Rounded towards you, as far as it is.
    const float sag = 34 * curve, left = 214, right = 554, top = 316, bottom = 474;
    GraphicsPath path;
    path.AddBezier(left, top, left + 100, top + sag, right - 100, top + sag, right, top);
    path.AddLine(right, top, right, bottom);
    path.AddBezier(right, bottom, right - 100, bottom + sag, left + 100, bottom + sag, left, bottom);
    path.CloseFigure();
    SolidBrush fill(kCell);
    Pen pen(kInk, 9);
    pen.SetLineJoin(LineJoinRound);
    p.g.FillPath(&fill, &path);
    p.g.DrawPath(&pen, &path);
    SolidBrush ink(kEdge), accent(kAccent);
    for(int i = 0; i < 3; ++i) p.g.FillRectangle(i ? static_cast<Brush*>(&ink) : &accent, 262.f, 364 + i * 30 + sag * 0.6f, i ? 118.f : 150.f, 11.f);
}

bool Ready() {
    static bool ready = false;
    static ULONG_PTR token = 0;
    GdiplusStartupInput startup;
    if(!ready) ready = GdiplusStartup(&token, &startup, nullptr) == Ok;
    return ready;
}

void Clear(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.Clear(Color(0, 0, 0, 0));
}

} // namespace

bool Paint(const Sign& sign, BYTE* pixels) noexcept {
    if(!Ready()) return false;
    Bitmap bitmap(INT(kSignWidth), INT(kSignHeight), INT(kSignWidth * 4), PixelFormat32bppPARGB, pixels);
    if(bitmap.GetLastStatus() != Ok) return false;
    Graphics g(&bitmap);
    Clear(g);
    Painter p{g};
    p.Box(4, 4, kSignWidth - 8.0f, kSignHeight - 8.0f, 44, kSurface, kLine, 3);
    // The two bars of a pause, or the seconds that are left of it.
    const float x = 128, y = kSignHeight / 2.0f, r = 68;
    SolidBrush dial(kDial), accent(kAccent);
    Pen ring(kEdge, 5);
    g.FillEllipse(&dial, x - r, y - r, r * 2, r * 2);
    g.DrawEllipse(&ring, x - r, y - r, r * 2, r * 2);
    const bool counts = sign.says == Sign::Says::GoesOn;
    wchar_t line[64];
    if(counts) {
        swprintf_s(line, L"%u", sign.seconds);
        p.Text(line, x, y, 84, kAccent, 0, true);
    } else
        for(const float at : {x - 26, x + 8}) g.FillRectangle(&accent, at, y - 30, 18.0f, 60.0f);
    constexpr float kFrom = 228, kRoom = kSignWidth - kFrom - 40;
    p.Text(L"Race paused", kFrom, counts ? 98.0f : 72.0f, 54, kInk, -1, true, kRoom);
    if(counts) {
        swprintf_s(line, sign.seconds == 1 ? L"It goes on in %u second" : L"It goes on in %u seconds", sign.seconds);
        p.Text(line, kFrom, 162, 34, kMuted, -1, false, kRoom);
    } else {
        const bool over = sign.says == Sign::Says::VrOver;
        p.Text(over ? L"VR has ended." : L"Put the headset on and it goes on.", kFrom, 136, 34, kInk, -1, false, kRoom);
        p.Text(over ? L"To go on here, press your pause button (Esc)." : L"To go on without it, press your pause button (Esc).", kFrom, 188, 30, kMuted, -1, false, kRoom);
    }
    return g.GetLastStatus() == Ok;
}

bool Paint(const Picture& picture, BYTE* pixels) noexcept {
    if(!Ready()) return false;
    Bitmap bitmap(INT(kWidth), INT(kHeight), INT(kWidth * 4), PixelFormat32bppPARGB, pixels);
    if(bitmap.GetLastStatus() != Ok) return false;
    Graphics g(&bitmap);
    Clear(g);
    Painter p{g};
    const Values& v = picture.values;
    const Page page = picture.page;
    const bool pad = picture.controller, sideways = picture.sideways && page != Page::Screen;
    p.Box(6, 6, kWidth - 12.0f, kHeight - 12.0f, 46, kSurface, kLine, 3);

    // The pages.
    {
        GraphicsPath all;
        Shape(all, 44, 40, 680, 62, 16);
        SolidBrush cell(kCell), chosen(kAccent);
        Pen line(kEdge, 2);
        g.FillPath(&cell, &all);
        g.SetClip(&all);
        const float each = 680.0f / kPages;
        g.FillRectangle(&chosen, 44 + each * int(page), 40.f, each, 62.f);
        g.ResetClip();
        for(int i = 1; i < kPages; ++i) g.DrawLine(&line, 44 + each * i, 40.f, 44 + each * i, 102.f);
        g.DrawPath(&line, &all);
        for(int i = 0; i < kPages; ++i) p.Text(kNames[i], 44 + each * (i + 0.5f), 71, 29, i == int(page) ? kOnFill : kInk, 0, true, each - 20);
    }

    // Whose values these are, and whether the race waits.
    float room = 680;
    if(picture.paused) {
        const float width = p.Text(L"Race paused", 724, 143, 25, kMuted, 1);
        p.Lamp(724 - width - 22, 143, 8, true);
        room -= width + 56;
    }
    p.Text(page == Page::Seat ? (picture.car[0] ? picture.car : L"Every car") : page == Page::Hud ? L"In every car" : L"In the menus", 44, 143, 32, kInk, -1, false, room);

    // The picture with its directions.
    p.Box(44, 184, 680, 420, 34, kDial, kLine);
    if(page == Page::Seat) SeatPicture(p, sideways);
    else if(page == Page::Hud) HudPicture(p);
    else ScreenPicture(p, v.screenCurve);
    p.Arrow(384, 234, 0, -1);
    p.Arrow(384, 554, 0, 1);
    p.Arrow(126, 380, -1, 0);
    p.Arrow(642, 380, 1, 0);
    p.Text(L"UP", 428, 234, 25, kInk, -1, true);
    p.Text(L"DOWN", 428, 554, 25, kInk, -1, true);
    p.Text(sideways ? L"LEFT" : page == Page::Seat ? L"BACK" : L"CLOSER", 126, 436, 25, kInk, 0, true);
    p.Text(sideways ? L"RIGHT" : page == Page::Seat ? L"FORWARD" : L"FURTHER", 642, 436, 25, kInk, 0, true);

    // The values.
    struct Column { const wchar_t* name; wchar_t text[24]; } columns[4]{};
    int count = 3;
    if(page == Page::Seat) {
        columns[0].name = L"Height"; columns[1].name = L"Forward"; columns[2].name = L"Sideways";
        Centimetres(v.seatY, columns[0].text); Centimetres(-v.seatZ, columns[1].text); Centimetres(v.seatX, columns[2].text);
    } else if(page == Page::Hud) {
        count = 4;
        columns[0].name = L"Height"; columns[1].name = L"Distance"; columns[2].name = L"Sideways"; columns[3].name = L"Width";
        Centimetres(v.hudHeight, columns[0].text); Metres(v.hudDistance, columns[1].text); Centimetres(v.hudSide, columns[2].text); Metres(v.hudWidth, columns[3].text);
    } else {
        count = 4;
        columns[0].name = L"Height"; columns[1].name = L"Distance"; columns[2].name = L"Curve"; columns[3].name = L"Width";
        Centimetres(v.screenHeight, columns[0].text); Metres(v.screenDistance, columns[1].text); Metres(v.screenWidth, columns[3].text);
        if(v.screenCurve > 0.005f) swprintf_s(columns[2].text, L"%.0f %%", v.screenCurve * 100);
        else wcscpy_s(columns[2].text, L"Flat");
    }
    for(int i = 0; i < count; ++i) {
        const float x = 44 + 680.0f / count * i;
        if(i) { Pen line(kLine, 2); g.DrawLine(&line, x - 14, 632.f, x - 14, 706.f); }
        p.Text(columns[i].name, x, 640, 25, kMuted);
        p.Text(columns[i].text, x, 684, 38, kInk, -1, true, 680.0f / count - 26);
    }
    float y = 758;
    if(page == Page::Hud) {
        p.Lamp(56, y - 20, 9, v.hudFollow > 0.5f);
        p.Text(v.hudFollow > 0.5f ? L"Follows your view" : L"Has its place in the cockpit", 82, y - 20, 27, kInk);
        y += 32;
    }

    // The keys.
    Pen line(kLine, 2);
    g.DrawLine(&line, 44.f, y - 30, 724.f, y - 30);
    const float row = page == Page::Hud ? 47.0f : 52.0f;
    bool right = false; // two columns, from left to right
    const auto hint = [&](const wchar_t* keys, const wchar_t* what) {
        p.Hint(keys, what, right ? 400.0f : 44.0f, y, right ? 324.0f : 340.0f);
        if(right) y += row;
        right = !right;
    };
    hint(pad ? L"D-pad \x2191 \x2193" : L"\x2191|\x2193", L"Height");
    hint(pad ? L"D-pad \x2190 \x2192" : L"\x2190|\x2192", page == Page::Seat ? L"Back, forward" : L"Distance");
    hint(pad ? L"LB|RB" : L"Shift+\x2190|\x2192", page == Page::Screen ? L"Curve" : L"Sideways");
    if(page != Page::Seat) hint(pad ? L"LT|RT" : L"\x2212|+", L"Size");
    if(page == Page::Hud) hint(pad ? L"Left stick" : L"Space", v.hudFollow > 0.5f ? L"In the cockpit" : L"Follow view");
    hint(pad ? L"Y" : L"Backspace", L"Reset");
    hint(pad ? L"X" : L"H", kNames[(int(page) + 1) % kPages]);
    if(right) { right = false; y += row; }
    wchar_t text[64];
    if(pad) swprintf_s(text, picture.openPad[0] ? L"A|%s" : L"A", picture.openPad);
    else swprintf_s(text, picture.openKey[0] ? L"Enter|%s" : L"Enter", picture.openKey);
    hint(text, L"Save and close");
    hint(pad ? L"B" : L"Esc", L"Cancel");
    return g.GetLastStatus() == Ok;
}

} // namespace grid1vr::panel
