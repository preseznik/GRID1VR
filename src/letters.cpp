#include "letters.h"
#include <cwchar>
#include <iterator>
#include <vector>

namespace grid1vr::letters {
namespace {

using namespace Gdiplus;

constexpr int kEm = 2048; // the outlines' units
struct Kind {
    const wchar_t *name, *instead;
    int weight;
};
constexpr Kind kKinds[] = {{L"Segoe UI", L"Segoe UI", FW_NORMAL}, {L"Bahnschrift SemiBold", L"Segoe UI Semibold", FW_DONTCARE}, {L"Segoe UI", L"Segoe UI", FW_BOLD}};

SRWLOCK lock = SRWLOCK_INIT;
HDC dc{};
HFONT fonts[std::size(kKinds)]{};

HFONT Make(const wchar_t* name, int weight) {
    return CreateFontW(-kEm, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, name);
}

bool Ready() {
    if(dc) return true;
    dc = CreateCompatibleDC(nullptr);
    if(!dc) return false;
    SetTextAlign(dc, TA_LEFT | TA_BASELINE);
    SetBkMode(dc, TRANSPARENT); // else the letters' boxes are in the outline
    for(size_t i = 0; i < std::size(kKinds); ++i) {
        const Kind& kind = kKinds[i];
        fonts[i] = Make(kind.name, kind.weight);
        const HGDIOBJ before = SelectObject(dc, fonts[i]);
        wchar_t got[LF_FACESIZE]{};
        GetTextFaceW(dc, LF_FACESIZE, got);
        if(_wcsicmp(got, kind.name) == 0) continue;
        SelectObject(dc, before); // not on this PC: Windows chose something else
        DeleteObject(fonts[i]);
        fonts[i] = Make(kind.instead, kind.weight);
    }
    return true;
}

// The text in pieces of one font each: what a face has no letter for, such as the arrows, comes from the body's.
// As numbers of the font's own shapes: from letters, Windows may look for other fonts itself, and maps 50 MB for it.
template <typename Each>
void Pieces(const wchar_t* text, Face face, Each&& each) {
    WORD shapes[128]{};
    const int length = int((std::min)(wcslen(text), std::size(shapes)));
    SelectObject(dc, fonts[int(face)]);
    if(GetGlyphIndicesW(dc, text, length, shapes, GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR) return;
    for(int from = 0; from < length;) {
        const bool missing = shapes[from] == 0xFFFF;
        int to = from + 1;
        while(to < length && (shapes[to] == 0xFFFF) == missing) ++to;
        if(missing) {
            SelectObject(dc, fonts[int(Face::Body)]);
            GetGlyphIndicesW(dc, text + from, to - from, shapes + from, 0);
        } else SelectObject(dc, fonts[int(face)]);
        SIZE size{};
        GetTextExtentPointI(dc, shapes + from, to - from, &size);
        each(shapes + from, to - from, int(size.cx));
        from = to;
    }
}

} // namespace

float Width(const wchar_t* text, float size, Face face) noexcept {
    int width = 0;
    AcquireSRWLockExclusive(&lock);
    if(Ready()) Pieces(text, face, [&](const WORD*, int, int piece) { width += piece; });
    ReleaseSRWLockExclusive(&lock);
    return width * size / kEm;
}

void Draw(Graphics& g, const wchar_t* text, float x, float base, float size, Face face, const Color& color, float stretch) noexcept {
    GraphicsPath path(FillModeWinding);
    std::vector<POINT> at;
    std::vector<BYTE> kinds;
    std::vector<PointF> points;
    int left = 0;
    AcquireSRWLockExclusive(&lock);
    if(Ready())
        Pieces(text, face, [&](const WORD* piece, int length, int width) {
            BeginPath(dc);
            ExtTextOutW(dc, 0, 0, ETO_GLYPH_INDEX, nullptr, reinterpret_cast<const wchar_t*>(piece), length, nullptr);
            EndPath(dc);
            if(const int count = GetPath(dc, nullptr, nullptr, 0); count > 0) {
                at.resize(count);
                kinds.resize(count);
                points.resize(count);
                GetPath(dc, at.data(), kinds.data(), count);
                for(int i = 0; i < count; ++i) {
                    points[i] = {x + float(left + at[i].x) * size / kEm * stretch, base + float(at[i].y) * size / kEm};
                    const int kind = kinds[i] & ~PT_CLOSEFIGURE;
                    kinds[i] = BYTE((kind == PT_MOVETO ? PathPointTypeStart : kind == PT_LINETO ? PathPointTypeLine : PathPointTypeBezier) |
                                    (kinds[i] & PT_CLOSEFIGURE ? PathPointTypeCloseSubpath : 0));
                }
                const GraphicsPath outline(points.data(), kinds.data(), count, FillModeWinding);
                path.AddPath(&outline, FALSE);
            }
            AbortPath(dc);
            left += width;
        });
    ReleaseSRWLockExclusive(&lock);
    SolidBrush brush(color);
    g.FillPath(&brush, &path);
}

} // namespace grid1vr::letters
