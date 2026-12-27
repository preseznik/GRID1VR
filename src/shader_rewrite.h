#pragma once
#include <windows.h>
#include <vector>

// GRID's shaders, made right for an eye.
//
// The first kind of pixel shader works out where a pixel is from the picture's depth. GRID's shadow mask, headlight, tyre smoke shadow and car shadow shaders take a pixel's place on the
// screen (-1..1), its depth and the constant `screenProj` (the tangents of half the field of view) and
// get its position in front of the camera: (place * screenProj * depth, -depth). That holds for a
// field of view that is as wide to the left as to the right. An eye's is not: its position is
// ((place * half-width + centre) * depth, -depth). The rewritten shader takes the half-widths and the
// centre from three constant registers of its own (kFirstConstant), and is otherwise the game's.
//
// The second kind has a constant for the strength of a picture effect that an eye should not have. It reads
// 0 for it.
//
// The third is a vertex shader: that of smoke and dust, which GRID draws at half size. To move them by half a
// pixel it divides the place in the picture by the depth itself, and hands on 1 for the depth. For a flat
// picture that lies parallel to the camera's that comes to the same. Any other loses its shape at its corners,
// and one that reaches behind the eye lands on the wrong side of it.
//
// The fourth are the vertex shaders of leaves on trees and of plants beside the road: small flat pictures, which
// GRID turns to lie parallel to the camera's. In the headset they would turn, lean and nod with the head. The
// rewritten shader stands each upright and turns it to where the viewer is, about its tree or plant, so it only
// moves as you pass it, and is the same for both eyes. That place comes in a constant of its own (kViewer).
namespace grid1vr::shader_rewrite {

// The own constants, above all that GRID's pixel shaders use (up to c64) and within ps_3_0's 224.
constexpr UINT kFirstConstant = 220, kConstants = 3;
// Their values for an eye: half-widths sx, sy and centre ox, oy of the field of view's tangents.
void Constants(float sx, float sy, float ox, float oy, float (&values)[kConstants][4]) noexcept;

// The vertex shaders' own: x, y, z of the viewer, in the world. GRID's use up to c240.
constexpr UINT kViewer = 252;

// Whether the shader has the constant `screenProj`.
bool ReadsScreen(const DWORD* code) noexcept;
// Whether it is one of those that move the picture's exposure a step towards its brightness.
bool AdaptsExposure(const DWORD* code) noexcept;
// The shader for an eye; empty, with the reason, when its code is not as expected.
std::vector<DWORD> ForEye(const DWORD* code, const char** problem);
// The shader without the effects an eye should not have (eye_shaders.h), and with so much of the picture's glow: all of it; as bright,
// but from the sharp picture where GRID adds a soft one; or none. Empty when it has none of them, or, with the reason, when its code is
// not as expected.
enum class Glow { All, Sharp, None };
std::vector<DWORD> WithoutEffects(const DWORD* code, Glow glow, const char** problem);
// The vertex shader that moves by the same half pixel and hands on the depth. Empty when it is none of those, or,
// with the reason, when its code is not as expected.
std::vector<DWORD> WithDepth(const DWORD* code, const char** problem);
// The vertex shader whose leaves or plants face the viewer. Empty when it is none of those, or, with the reason,
// when its code is not as expected. In the shadow maps they face the sun: that shader stays.
std::vector<DWORD> FacingViewer(const DWORD* code, const char** problem);

} // namespace grid1vr::shader_rewrite
