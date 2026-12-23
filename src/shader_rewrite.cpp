#include "shader_rewrite.h"
#include <d3d9.h>
#include <cstring>

// Direct3D 9 shader model 3 code: a version token, comments, then instructions. An instruction's token
// has the opcode in its low word and the number of the tokens after it in bits 24-27; a parameter's has
// the register's number (bits 0-10) and type (bits 28-30 and 11-12), a destination's write mask
// (16-19) or a source's swizzle (16-23) and modifier (24-27).
namespace grid1vr::shader_rewrite {
namespace {

constexpr DWORD kVersion = 0xFFFF0300, kEnd = 0x0000FFFF; // ps_3_0
constexpr DWORD kSwizzleXyzw = 0xE4, kSwizzleZwxy = 0x4E, kSwizzleXyxy = 0x44;
constexpr DWORD kOwnTemporary = 31;
// c220: the centre divided by the half-widths, added to the pixel's place; c221: the centre, added to
// place * half-width; c222: the half-widths, in place of screenProj.
constexpr DWORD kPlace = kFirstConstant, kCentre = kFirstConstant + 1, kHalfWidths = kFirstConstant + 2;

DWORD Type(DWORD parameter) { return ((parameter >> 28) & 7) | ((parameter >> 8) & 0x18); }
DWORD Number(DWORD parameter) { return parameter & 0x7FF; }
DWORD Mask(DWORD parameter) { return (parameter >> 16) & 0xF; }
bool Is(DWORD parameter, DWORD type, DWORD number) { return Type(parameter) == type && Number(parameter) == number; }
DWORD Parameter(DWORD type, DWORD number) { return 0x80000000 | ((type & 7) << 28) | ((type & 0x18) << 8) | number; }
DWORD Source(DWORD type, DWORD number, DWORD swizzle) { return Parameter(type, number) | (swizzle << 16); }
DWORD Destination(DWORD type, DWORD number, DWORD mask) { return Parameter(type, number) | (mask << 16); }
// The same parameter, its swizzle and modifiers kept, reading another register.
DWORD Redirect(DWORD parameter, DWORD type, DWORD number) { return (parameter & ~0x70001FFF) | (Parameter(type, number) & 0x70001FFF); }
constexpr DWORD kAdd = D3DSIO_ADD | (3 << 24);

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

// The constant table (a comment "CTAB"): the register of a float constant, or -1.
int Constant(const DWORD* code, const char* wanted) {
    if(!code || *code != kVersion) return -1;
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
            if(words[0] != 2 || name + nameLength + 1 > size) continue;  // 2: float
            if(!memcmp(table + name, wanted, nameLength + 1)) return words[1];
        }
    }
    return -1;
}

} // namespace

void Constants(float sx, float sy, float ox, float oy, float (&values)[kConstants][4]) noexcept {
    const float wanted[kConstants][4] = {{ox / sx, oy / sy, 0, 0}, {ox, oy, 0, 0}, {sx, sy, sx, sy}};
    memcpy(values, wanted, sizeof wanted);
}

bool ReadsScreen(const DWORD* code) noexcept { return Constant(code, "screenProj") >= 0; }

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
            const DWORD t = i.at[k];
            if(!(t & 0x80000000)) { *problem = "it has a parameter of an unknown kind"; return {}; }
            if(Is(t, D3DSPR_TEMP, kOwnTemporary)) { *problem = "it uses the register needed here"; return {}; }
            if(Type(t) == D3DSPR_CONST && Number(t) >= kFirstConstant) { *problem = "it uses the constants needed here"; return {}; }
            if(t & D3DSHADER_ADDRMODE_RELATIVE) { *problem = "it addresses registers by a value"; return {}; }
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

} // namespace grid1vr::shader_rewrite
