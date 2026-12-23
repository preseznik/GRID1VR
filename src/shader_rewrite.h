#pragma once
#include <windows.h>
#include <vector>

// Pixel shaders that work out where a pixel is from the picture's depth, made right for an eye.
//
// GRID's shadow mask, headlight, tyre smoke shadow and car shadow shaders take a pixel's place on the
// screen (-1..1), its depth and the constant `screenProj` (the tangents of half the field of view) and
// get its position in front of the camera: (place * screenProj * depth, -depth). That holds for a
// field of view that is as wide to the left as to the right. An eye's is not: its position is
// ((place * half-width + centre) * depth, -depth). The rewritten shader takes the half-widths and the
// centre from three constant registers of its own (kFirstConstant), and is otherwise the game's.
namespace grid1vr::shader_rewrite {

// The own constants, above all that GRID's pixel shaders use (up to c64) and within ps_3_0's 224.
constexpr UINT kFirstConstant = 220, kConstants = 3;
// Their values for an eye: half-widths sx, sy and centre ox, oy of the field of view's tangents.
void Constants(float sx, float sy, float ox, float oy, float (&values)[kConstants][4]) noexcept;

// Whether the shader has the constant `screenProj`.
bool ReadsScreen(const DWORD* code) noexcept;
// The shader for an eye; empty, with the reason, when its code is not as expected.
std::vector<DWORD> ForEye(const DWORD* code, const char** problem);

} // namespace grid1vr::shader_rewrite
