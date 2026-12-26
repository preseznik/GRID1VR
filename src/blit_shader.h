#pragma once

// The shaders that copy a finished picture into the headset's image (vr_screen.cpp): a triangle over all of it.
namespace grid1vr {

// A picture is made opaque: the game leaves arbitrary alpha in its render targets, and a runtime may honour it.
inline constexpr char kBlitHlsl[] = R"(
Texture2D<float4> source : register(t0);
Texture2D<float4> hud : register(t1); // the HUD's image, if the eyes have one
struct Corner { float4 position : SV_Position; nointerpolation float fade : FADE; };
// As a race begins and ends GRID fades it from and to black, with a dark sheet over its whole picture. In VR that is
// part of the HUD's image and would be a dark rectangle ahead of you: the eyes are darkened as much instead, and the
// HUD goes without it. It is the only thing that reaches the image's edge all around.
float sheet() {
    uint width, height;
    hud.GetDimensions(width, height);
    float dark = width ? 1 : 0;
    for(uint i = 0; i < 6; ++i) {
        const float4 c = hud.Load(int3(i & 1 ? width - 1 : 0, (i >> 1) * (height - 1) / 2, 0));
        dark = min(dark, c.a - max(c.r, max(c.g, c.b)));
    }
    return max(dark, 0);
}
Corner vs(uint id : SV_VertexID) {
    const float2 p = float2((id << 1) & 2, id & 2);
    Corner corner;
    corner.position = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    corner.fade = sheet();
    return corner;
}
float4 ps(Corner at) : SV_Target {
    return float4(source.Load(int3(at.position.xy, 0)).rgb * (1 - at.fade), 1);
}
float3 decode(float3 c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float4 psSrgb(Corner at) : SV_Target {
    return float4(decode(source.Load(int3(at.position.xy, 0)).rgb * (1 - at.fade)), 1);
}
// The HUD image: its colours are multiplied by how much they cover; light that is only added covers nothing
// (hud_blend.h). GRID lays its HUD over the picture in the screen's values, a headset's software in linear
// light, where dark parts come out thinner and bright edges thicker. This cover looks the same as GRID's
// over black and over white.
float cover(float4 c) { return 1 - dot(decode(min(c.rgb + 1 - c.a, 1)) - decode(c.rgb), 1.0 / 3); }
float4 bare(float4 c, float fade) { // without the sheet over it; its colours stay as dark as they are under it
    const float rest = max(1 - fade, 1.0 / 256);
    return float4(c.rgb, cover(float4(min(c.rgb / rest, 1), saturate(1 - (1 - c.a) / rest))));
}
// Once a race is over GRID shows it as a film, with a black bar above and below. In VR they would be two beams in the
// air. Only they, and that sheet, reach from one side of the image to the other. Their inner edge is half transparent
// and has GRID's words on it, which stay.
float4 shown(Corner at) {
    const int2 here = at.position.xy;
    uint width, height;
    source.GetDimensions(width, height);
    const float4 left = source.Load(int3(0, here.y, 0)), right = source.Load(int3(width - 1, here.y, 0));
    const float bar = min(left.a - max(left.r, max(left.g, left.b)), right.a - max(right.r, max(right.g, right.b)));
    if(bar > 0.98 && at.fade < 0.98) return 0;
    return bare(source.Load(int3(here, 0)), max(bar, at.fade));
}
float4 psAlpha(Corner at) : SV_Target { return shown(at); }
float4 psAlphaSrgb(Corner at) : SV_Target {
    const float4 c = shown(at);
    return float4(decode(c.rgb), c.a);
}
)";

} // namespace grid1vr
