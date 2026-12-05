// VeyAmux for Linux: afmf-linux's frame interpolation, ported to HLSL for comparison with FSR 3.1.6 and VeyAmux's own.
// Based on shaders/afmf_interpolate.comp of afmf-linux 1.3.1 (github.com/serialexperimentslainnnn/afmf-linux),
// Copyright (c) 2026 Lain, MIT licence. Same logic: the FidelityFX optical flow's block vector (prev = cur + v),
// interpolated between block centres; both real frames moved half-way and averaged; where they disagree, the current
// frame's own pixel; a pixel unchanged between the frames on a moving block is a static overlay (HUD) and kept;
// no motion trusted after a scene change or beyond 128 px (then the two frames blended).
cbuffer AfmfParams : register(b0) { uint width; uint height; float maxMotion; float hudThreshold; };
Texture2D<float4> cur : register(t0);
Texture2D<float4> prev : register(t1);
Texture2D<int2> flow : register(t2);        // R16G16_SINT, one texel per 8x8 block
RWTexture2D<uint> scd : register(u0);       // FidelityFX scene change detection, 3x1
RWTexture2D<float4> outImg : register(u1);
SamplerState linearClamp : register(s1);

float2 FlowAt(float2 y) {
    uint fw, fh; flow.GetDimensions(fw, fh);
    const float2 b = y / 8.0 - 0.5;
    int2 b0 = int2(floor(b));
    const float2 f = b - float2(b0);
    const int2 last = int2(fw, fh) - 1;
    const int2 b1 = min(b0 + 1, last);
    b0 = max(b0, int2(0, 0));
    const float2 v00 = float2(flow.Load(int3(b0.x, b0.y, 0)));
    const float2 v10 = float2(flow.Load(int3(b1.x, b0.y, 0)));
    const float2 v01 = float2(flow.Load(int3(b0.x, b1.y, 0)));
    const float2 v11 = float2(flow.Load(int3(b1.x, b1.y, 0)));
    return lerp(lerp(v00, v10, f.x), lerp(v01, v11, f.x), f.y);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= width || id.y >= height) return;
    const int2 pix = int2(id.xy);
    const float2 inv = 1.0 / float2(width, height);
    const float2 y = float2(pix) + 0.5;
    const bool sceneChanged = (scd[int2(1, 0)] & 1u) != 0u;
    const float2 v = FlowAt(y);
    const bool trusted = !sceneChanged && dot(v, v) <= maxMotion * maxMotion;
    float4 colour;
    if (trusted && hudThreshold > 0.0 && dot(v, v) > 0.0) {
        const float4 atCur = cur[pix], atPrev = prev[pix];
        const float3 d = abs(atCur.rgb - atPrev.rgb);
        if (max(d.r, max(d.g, d.b)) <= hudThreshold) { outImg[pix] = atCur; return; }
    }
    if (trusted) {
        const float2 hv = 0.5 * v;
        const float4 fromCur = cur.SampleLevel(linearClamp, (y - hv) * inv, 0);
        const float4 fromPrev = prev.SampleLevel(linearClamp, (y + hv) * inv, 0);
        const float3 d = abs(fromCur.rgb - fromPrev.rgb);
        const float level = 0.5 * (dot(fromCur.rgb, 1.0 / 3.0) + dot(fromPrev.rgb, 1.0 / 3.0));
        const float disagreement = max(d.r, max(d.g, d.b)) / (level + 0.05);
        const float unmoved = smoothstep(0.15, 0.6, disagreement);
        colour = 0.5 * (fromCur + fromPrev);
        if (unmoved > 0.0) colour = lerp(colour, cur[pix], unmoved);
    } else {
        colour = 0.5 * (cur.SampleLevel(linearClamp, y * inv, 0) + prev.SampleLevel(linearClamp, y * inv, 0));
    }
    outImg[pix] = colour;
}
