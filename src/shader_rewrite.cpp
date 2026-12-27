#include "shader_rewrite.h"
#include <d3d9.h>
#include <cstring>

// Direct3D 9 shader model 3 code: a version token, comments, then instructions. An instruction's token
// has the opcode in its low word and the number of the tokens after it in bits 24-27; a parameter's has
// the register's number (bits 0-10) and type (bits 28-30 and 11-12), a destination's write mask
// (16-19) or a source's swizzle (16-23) and modifier (24-27).
namespace grid1vr::shader_rewrite {
namespace {

constexpr DWORD kPixel = 0xFFFF0300, kVertex = 0xFFFE0300, kEnd = 0x0000FFFF; // ps_3_0, vs_3_0
constexpr DWORD kSwizzleXyzw = 0xE4, kSwizzleZwxy = 0x4E, kSwizzleXyxy = 0x44, kSwizzleZwzw = 0xEE, kSwizzleW = 0xFF, kSwizzleZyxw = 0xC6, kSwizzleYxyw = 0xD1;
constexpr DWORD kOwnTemporary = 31, kSecondTemporary = 30, kMinus = D3DSPSM_NEG;
// c220: the centre divided by the half-widths, added to the pixel's place; c221: the centre, added to
// place * half-width; c222: the half-widths, in place of screenProj.
constexpr DWORD kPlace = kFirstConstant, kCentre = kFirstConstant + 1, kHalfWidths = kFirstConstant + 2;
constexpr DWORD kZero = kFirstConstant + kConstants; // c223, the last one: 0 where an effect is left out

DWORD Type(DWORD parameter) { return ((parameter >> 28) & 7) | ((parameter >> 8) & 0x18); }
DWORD Number(DWORD parameter) { return parameter & 0x7FF; }
DWORD Mask(DWORD parameter) { return (parameter >> 16) & 0xF; }
DWORD Swizzle(DWORD parameter) { return (parameter >> 16) & 0xFF; }
bool Is(DWORD parameter, DWORD type, DWORD number) { return Type(parameter) == type && Number(parameter) == number; }
DWORD Parameter(DWORD type, DWORD number) { return 0x80000000 | ((type & 7) << 28) | ((type & 0x18) << 8) | number; }
DWORD Source(DWORD type, DWORD number, DWORD swizzle) { return Parameter(type, number) | (swizzle << 16); }
DWORD Destination(DWORD type, DWORD number, DWORD mask) { return Parameter(type, number) | (mask << 16); }
// The same parameter, its swizzle and modifiers kept, reading another register.
DWORD Redirect(DWORD parameter, DWORD type, DWORD number) { return (parameter & ~0x70001FFF) | (Parameter(type, number) & 0x70001FFF); }
constexpr DWORD kAdd = D3DSIO_ADD | (3 << 24), kMov = D3DSIO_MOV | (2 << 24), kMul = D3DSIO_MUL | (3 << 24), kNrm = D3DSIO_NRM | (2 << 24), kDef = D3DSIO_DEF | (5 << 24);

struct Instruction {
    const DWORD* at;
    DWORD opcode, length; // tokens after the first
    bool Declaration() const { return opcode == D3DSIO_DCL || opcode == D3DSIO_DEF || opcode == D3DSIO_DEFI || opcode == D3DSIO_DEFB; }
};

// The next instruction, past comments; false at the shader's end.
bool Next(const DWORD*& p, Instruction& out) {
    while((*p & 0xFFFF) == D3DSIO_COMMENT) p += 1 + ((*p >> 16) & 0x7FFF);
    if(*p == kEnd) return false;
    out = {p, *p & 0xFFFF, (*p >> 24) & 0xF};
    p += 1 + out.length;
    return true;
}

// A parameter that is none of those the changes here know how to keep right.
const char* Unusual(DWORD parameter) {
    if(!(parameter & 0x80000000)) return "it has a parameter of an unknown kind";
    if(Type(parameter) == D3DSPR_CONST && Number(parameter) >= kFirstConstant) return "it uses the constants needed here";
    if(parameter & D3DSHADER_ADDRMODE_RELATIVE) return "it addresses registers by a value";
    return nullptr;
}

// The constant table (a comment "CTAB"): the register of what has that name in a register set, or -1.
constexpr WORD kFloats = 2, kSamplers = 3;
int Register(const DWORD* code, const char* wanted, WORD set) {
    if(!code || (*code != kPixel && *code != kVertex)) return -1;
    for(const DWORD* p = code + 1; (*p & 0xFFFF) == D3DSIO_COMMENT; p += 1 + ((*p >> 16) & 0x7FFF)) {
        const DWORD length = (*p >> 16) & 0x7FFF;
        if(length < 8 || p[1] != MAKEFOURCC('C', 'T', 'A', 'B')) continue;
        const auto* table = reinterpret_cast<const BYTE*>(p + 2);
        const DWORD size = (length - 1) * 4;
        const auto* header = reinterpret_cast<const DWORD*>(table);
        const DWORD count = header[3], first = header[4], nameLength = DWORD(strlen(wanted));
        for(DWORD i = 0; i < count && first + (i + 1) * 20 <= size; ++i) {
            const BYTE* entry = table + first + i * 20;
            const DWORD name = *reinterpret_cast<const DWORD*>(entry);
            const auto* words = reinterpret_cast<const WORD*>(entry + 4); // register set, register, registers
            if(words[0] != set || name + nameLength + 1 > size) continue;
            if(!memcmp(table + name, wanted, nameLength + 1)) return words[1];
        }
    }
    return -1;
}
int Constant(const DWORD* code, const char* wanted) { return Register(code, wanted, kFloats); }

} // namespace

void Constants(float sx, float sy, float ox, float oy, float (&values)[kConstants][4]) noexcept {
    const float wanted[kConstants][4] = {{ox / sx, oy / sy, 0, 0}, {ox, oy, 0, 0}, {sx, sy, sx, sy}};
    memcpy(values, wanted, sizeof wanted);
}

bool ReadsScreen(const DWORD* code) noexcept { return Constant(code, "screenProj") >= 0; }
bool AdaptsExposure(const DWORD* code) noexcept { return Constant(code, "adaptMax") >= 0 || Constant(code, "adaptStrength") >= 0; }

std::vector<DWORD> ForEye(const DWORD* code, const char** problem) {
    const int screen = Constant(code, "screenProj");
    if(screen < 0) { *problem = "it has no screenProj"; return {}; }

    // What it reads the pixel's place from: an interpolated register (with the texture coordinates
    // before it, or alone) or the pixel's number, from which it works the place out itself.
    bool pixelNumber = false;
    DWORD place = 0; // the write mask v0 is declared with
    Instruction i;
    for(const DWORD* p = code + 1; Next(p, i);) {
        if(i.opcode == D3DSIO_DCL) {
            const DWORD usage = i.at[1], reg = i.at[2];
            if(Is(reg, D3DSPR_MISCTYPE, 0)) pixelNumber = true;
            if(Is(reg, D3DSPR_INPUT, 0) && (usage & 0x1F) == D3DDECLUSAGE_TEXCOORD && !((usage >> 16) & 0xF)) place = Mask(reg);
            continue;
        }
        if(i.Declaration()) {
            if(Type(i.at[1]) == D3DSPR_CONST && Number(i.at[1]) >= kFirstConstant) { *problem = "it uses the constants needed here"; return {}; }
            continue;
        }
        for(DWORD k = 1; k <= i.length; ++k) {
            if((*problem = Unusual(i.at[k])) != nullptr) return {};
            if(Is(i.at[k], D3DSPR_TEMP, kOwnTemporary)) { *problem = "it uses the register needed here"; return {}; }
        }
    }
    if(!pixelNumber && place != 0xF && place != 0x3) { *problem = "it takes the pixel's place from elsewhere"; return {}; }

    std::vector<DWORD> out{code[0]};
    bool begun = false;
    unsigned screens = 0, places = 0;
    const DWORD* from = code + 1; // copied up to here
    const DWORD* p = from;
    while(Next(p, i)) {
        out.insert(out.end(), from, i.at); // the comments before it
        from = p;
        if(!i.Declaration() && !begun) {
            begun = true;
            if(!pixelNumber) { // r31 = v0 + the centre, on the components that hold the place
                const DWORD swizzle = place == 0xF ? kSwizzleZwxy : kSwizzleXyxy;
                out.insert(out.end(), {kAdd, Destination(D3DSPR_TEMP, kOwnTemporary, place),
                                       Source(D3DSPR_INPUT, 0, place == 0xF ? kSwizzleXyzw : kSwizzleXyxy), Source(D3DSPR_CONST, kPlace, swizzle)});
            }
        }
        const size_t start = out.size();
        out.insert(out.end(), i.at, i.at + 1 + i.length);
        if(i.Declaration()) continue;
        bool scaled = false;
        for(DWORD k = 1; k <= i.length; ++k) { // a destination is never a constant or an input
            DWORD& t = out[start + k];
            if(Is(t, D3DSPR_CONST, DWORD(screen))) {
                t = Redirect(t, D3DSPR_CONST, kHalfWidths);
                scaled = true;
                ++screens;
            } else if(!pixelNumber && Is(t, D3DSPR_INPUT, 0)) {
                t = Redirect(t, D3DSPR_TEMP, kOwnTemporary);
                ++places;
            }
        }
        if(scaled && pixelNumber) { // place * half-width: the centre goes on top
            const DWORD to = i.at[1];
            if(i.opcode != D3DSIO_MUL || Type(to) != D3DSPR_TEMP || Mask(to) != 0x3) { *problem = "it uses screenProj in another way"; return {}; }
            out.insert(out.end(), {kAdd, Destination(D3DSPR_TEMP, Number(to), 0x3), Source(D3DSPR_TEMP, Number(to), kSwizzleXyzw),
                                   Source(D3DSPR_CONST, kCentre, kSwizzleXyxy)});
        }
    }
    out.push_back(kEnd);
    if(!screens || (!pixelNumber && !places)) { *problem = "it does not use the pixel's place"; return {}; }
    if(pixelNumber && screens != 1) { *problem = "it uses screenProj more than once"; return {}; }
    return out;
}

std::vector<DWORD> WithoutEffects(const DWORD* code, Glow glow, const char** problem) {
    struct Change { DWORD type, from, to; };
    std::vector<Change> changes;
    const auto leaveOut = [&](const char* strength) {
        if(const int at = Constant(code, strength); at >= 0) changes.push_back({D3DSPR_CONST, DWORD(at), kZero});
    };
    leaveOut("lagFactor");
    leaveOut("vignetteAmount");
    if(glow == Glow::None) {
        leaveOut("mixSofteningAmount");
        leaveOut("mixBloomAmount");
    } else if(glow == Glow::Sharp && Constant(code, "mixSofteningAmount") >= 0) { // it adds the soft picture: now the sharp one once more
        const int soft = Register(code, "sampler2", kSamplers), softSize = Constant(code, "sampler2IDim"), sharp = Register(code, "sampler0", kSamplers), size = Constant(code, "sampler0IDim");
        if(soft < 0 || softSize < 0 || sharp < 0 || size < 0) { *problem = "it has its pictures in other places"; return {}; }
        changes.push_back({D3DSPR_SAMPLER, DWORD(soft), DWORD(sharp)});
        changes.push_back({D3DSPR_CONST, DWORD(softSize), DWORD(size)});
    }
    if(changes.empty()) return {};
    std::vector<DWORD> out{code[0]};
    const DWORD* from = code + 1; // copied up to here
    const DWORD* p = from;
    for(Instruction i; Next(p, i); from = p) {
        out.insert(out.end(), from, i.at); // the comments before it
        if(from == code + 1) out.insert(out.end(), {kDef, Destination(D3DSPR_CONST, kZero, 0xF), 0, 0, 0, 0});
        const size_t start = out.size();
        out.insert(out.end(), i.at, i.at + 1 + i.length);
        if(i.opcode == D3DSIO_DCL) continue;
        if(i.Declaration()) { // def: a register and its values
            if((*problem = Unusual(i.at[1])) != nullptr) return {};
            continue;
        }
        for(DWORD k = 1; k <= i.length; ++k) {
            if((*problem = Unusual(i.at[k])) != nullptr) return {};
            for(const Change& change : changes)
                if(Is(i.at[k], change.type, change.from)) out[start + k] = Redirect(i.at[k], change.type, change.to);
        }
    }
    out.push_back(kEnd);
    return out;
}

//     rcp  n.x, p.w               ->  mov  n.x, p.w                p: the position
//     mad  out.x, p.x, n.x, half  ->  mad  out.x, half, n.x, p.x   and the same for y
//     mul  m.xy, p.zw, n.x        ->  mov  m.xy, p.zw
//     mov  out.zw, m.xy
std::vector<DWORD> WithDepth(const DWORD* code, const char** problem) {
    const int half = Constant(code, "renderTargetDim");
    if(half < 0 || *code != kVertex || Constant(code, "$ModelViewProj") < 0) return {};
    constexpr DWORD kNone = ~0u;
    DWORD out0 = kNone, n = kNone, at = kNone, rest = kNone; // registers: the place in the picture, n, p and m
    DWORD written = 0; // its components, so far
    std::vector<DWORD> out{code[0]};
    const DWORD* from = code + 1; // copied up to here
    const DWORD* p = from;
    for(Instruction i; Next(p, i); from = p) {
        out.insert(out.end(), from, i.at); // the comments before it
        const DWORD* t = i.at;
        if(i.Declaration() || !i.length) {
            if(i.opcode == D3DSIO_DCL && Type(t[2]) == D3DSPR_OUTPUT && (t[1] & 0x1F) == D3DDECLUSAGE_POSITION && !((t[1] >> 16) & 0xF)) out0 = Number(t[2]);
        } else if(n == kNone && i.opcode == D3DSIO_RCP && Type(t[1]) == D3DSPR_TEMP && Mask(t[1]) == 1 && Type(t[2]) == D3DSPR_TEMP && Swizzle(t[2]) == kSwizzleW) {
            n = Number(t[1]);
            at = Number(t[2]);
            out.insert(out.end(), {kMov, t[1], t[2]});
            continue;
        } else if(Is(t[1], D3DSPR_OUTPUT, out0)) {
            const DWORD mask = Mask(t[1]);
            const bool place = (mask == 1 || mask == 2) && i.opcode == D3DSIO_MAD && n != kNone && rest == kNone && Is(t[2], D3DSPR_TEMP, at) &&
                               Is(t[3], D3DSPR_TEMP, n) && Is(t[4], D3DSPR_CONST, DWORD(half));
            const bool depth = mask == 0xC && i.opcode == D3DSIO_MOV && rest != kNone && Is(t[2], D3DSPR_TEMP, rest) && Swizzle(t[2]) == kSwizzleXyxy;
            if((!place && !depth) || (written & mask)) { *problem = "it works the place in the picture out in another way"; return {}; }
            written |= mask;
            if(place) {
                out.insert(out.end(), {t[0], t[1], t[4], t[3], t[2]});
                continue;
            }
        } else if(n != kNone && rest == kNone) {
            if(i.opcode == D3DSIO_MUL && Type(t[1]) == D3DSPR_TEMP && Mask(t[1]) == 3 && Is(t[2], D3DSPR_TEMP, at) && Swizzle(t[2]) == kSwizzleZwzw &&
               Is(t[3], D3DSPR_TEMP, n)) {
                rest = Number(t[1]);
                out.insert(out.end(), {kMov, t[1], t[2]});
                continue;
            }
            for(DWORD k = 1; k <= i.length; ++k)
                if(Is(t[k], D3DSPR_TEMP, n) || (k == 1 && Is(t[k], D3DSPR_TEMP, at))) { *problem = "it uses the depth for more"; return {}; }
        }
        out.insert(out.end(), i.at, i.at + 1 + i.length);
    }
    out.push_back(kEnd);
    if(written != 0xF) { *problem = "it does not write the place in the picture as expected"; return {}; }
    return out;
}

//     mul  m.yzw, m.y, up          a corner's x and y in the picture, along the camera's axes `right` and `up`
//     mad  m.xyz, right, m.x, m.yzww
// Both come from registers here: up is the world's, and right lies level, across the way from the tree to the
// viewer (dx, dy, dz): (dz, 0, -dx) at a length of 1. The plants' pictures are mirrored: GRID has -right there.
std::vector<DWORD> FacingViewer(const DWORD* code, const char** problem) {
    const int leaves = Constant(code, "viewI"), plants = Constant(code, "BillboardMatrix"), zone = Constant(code, "zoneOffsetAndAlpha");
    if((leaves < 0 && plants < 0) || *code != kVertex || Constant(code, "ShadowDepth") >= 0) return {};
    constexpr DWORD kNone = ~0u, kUnits = kViewer + 1, kXyz = 7;
    const bool plant = leaves < 0;
    const DWORD axes = DWORD(plant ? plants : leaves);
    // Where the tree stands, or the plant in its zone of the track.
    const DWORD usage = plant ? D3DDECLUSAGE_TEXCOORD : D3DDECLUSAGE_TANGENT, usageIndex = plant ? 0 : 1;
    DWORD place = kNone;
    bool begun = false;
    unsigned ups = 0, rights = 0;
    std::vector<DWORD> out{code[0]};
    const DWORD* from = code + 1; // copied up to here
    const DWORD* p = from;
    for(Instruction i; Next(p, i); from = p) {
        out.insert(out.end(), from, i.at); // the comments before it
        if(from == code + 1) out.insert(out.end(), {kDef, Destination(D3DSPR_CONST, kUnits, 0xF), 0x3F800000, 0, 0xBF800000, 0}); // 1, 0, -1, 0
        const DWORD* t = i.at;
        if(i.opcode == D3DSIO_DCL) {
            if(Type(t[2]) == D3DSPR_INPUT && (t[1] & 0x1F) == usage && ((t[1] >> 16) & 0xF) == usageIndex) place = Number(t[2]);
        } else if(i.Declaration()) {
            if(Type(t[1]) == D3DSPR_CONST && Number(t[1]) >= kViewer) { *problem = "it uses the constants needed here"; return {}; }
        } else if(!begun) {
            begun = true;
            if(place == kNone || (plant && zone < 0)) { *problem = "it has the place of its picture elsewhere"; return {}; }
            if(plant) out.insert(out.end(), {kAdd, Destination(D3DSPR_TEMP, kOwnTemporary, kXyz), Source(D3DSPR_CONST, DWORD(zone), kSwizzleXyzw), Source(D3DSPR_INPUT, place, kSwizzleXyzw)});
            out.insert(out.end(), {kAdd, Destination(D3DSPR_TEMP, kOwnTemporary, kXyz), Source(D3DSPR_CONST, kViewer, kSwizzleZyxw),
                                   (plant ? Source(D3DSPR_TEMP, kOwnTemporary, kSwizzleZyxw) : Source(D3DSPR_INPUT, place, kSwizzleZyxw)) | kMinus});
            out.insert(out.end(), {kMul, Destination(D3DSPR_TEMP, kOwnTemporary, kXyz), Source(D3DSPR_TEMP, kOwnTemporary, kSwizzleXyzw),
                                   Source(D3DSPR_CONST, kUnits, plant ? kSwizzleZyxw : kSwizzleXyzw)});
            out.insert(out.end(), {kNrm, Destination(D3DSPR_TEMP, kSecondTemporary, kXyz), Source(D3DSPR_TEMP, kOwnTemporary, kSwizzleXyzw)});
            out.insert(out.end(), {kMov, Destination(D3DSPR_TEMP, kOwnTemporary, kXyz), Source(D3DSPR_CONST, kUnits, kSwizzleYxyw)});
        }
        const size_t start = out.size();
        out.insert(out.end(), i.at, i.at + 1 + i.length);
        if(i.Declaration()) continue;
        for(DWORD k = 1; k <= i.length; ++k) {
            const bool right = Is(t[k], D3DSPR_CONST, axes), up = Is(t[k], D3DSPR_CONST, axes + 1);
            const bool taken = Is(t[k], D3DSPR_TEMP, kOwnTemporary) || Is(t[k], D3DSPR_TEMP, kSecondTemporary) || (Type(t[k]) == D3DSPR_CONST && Number(t[k]) >= kViewer);
            if(taken) { *problem = "it uses the registers needed here"; return {}; }
            if(!right && !up) continue;
            if(i.opcode != DWORD(right ? D3DSIO_MAD : D3DSIO_MUL) || (t[k] & D3DSHADER_ADDRMODE_RELATIVE)) { *problem = "it uses the camera's axes in another way"; return {}; }
            out[start + k] = Redirect(t[k], D3DSPR_TEMP, right ? kSecondTemporary : kOwnTemporary);
            ++(right ? rights : ups);
        }
    }
    out.push_back(kEnd);
    if(rights != 1 || ups != 1) { *problem = "it uses the camera's axes more than once"; return {}; }
    return out;
}

} // namespace grid1vr::shader_rewrite
