// VeyAmux for Linux: VeyAmux's own frame interpolation (experimental; measured against FSR 3.1.6 and afmf-linux's).
// Two dense sub-pixel fields from MotionEstimator, one each way:
//   back (t2): each pixel c of the current frame was at c + B(c) in the previous one,
//   fwd  (t3): each pixel q of the previous frame is at q + F(q) in the current one.
// For a pixel y of the in-between frame, each side finds the content that sits at y half-way: the current frame's
// pixel c with c + B(c)/2 = y (fixed point v = B(y - v/2)), the previous frame's q with q + F(q)/2 = y (u = F(y - u/2)).
// A side is trusted where its motion survives the round trip (B and F agree); content hidden in the other frame does
// not, so at an occlusion the visible side wins instead of a ghost of both. Unchanged pixels on moving content (HUD)
// are kept; content entering or leaving the picture exists on one side only.
cbuffer InterpParams : register(b0) { uint width; uint height; float hudThreshold; uint iterations; uint variant; float sigma; float margin; uint sharp; float sharpMax; float coarseScale; float early; uint patch; float blockPx; float blockScale; float p0; float p1;
                                         float tf; float q0; float q1; float q2; };   // q0 > 0: MihawkGen's flow is a candidate; q1, q2: its scale to pixels
// tf: the in-between frame's time, 0 = the previous frame, 1 = the current one (0.5 for 2x; 1/3 and 2/3 for 3x ...).
// Content at p in the current frame was at p + v in the previous one, so at time tf it is at p + (1 - tf) v.
#define tc (1.0 - tf)   // (how far back from the current frame)
Texture2D<float4> cur : register(t0);
Texture2D<float4> prev : register(t1);
Texture2D<float4> back : register(t2);      // RGBA16F: mv.xy (pixels), confidence
Texture2D<float4> fwd : register(t3);
Texture2D<int2> blocks : register(t4);     // FidelityFX optical flow, one vector per 8x8 block (variant 3)
Texture2D<float4> coarseF : register(t5);  // a coarse level of the dense field (variant 4), in its own pixels
Texture2D<float4> mhFlow : register(t6);   // MihawkGen's flow at tf (xy: to the previous frame, zw: to the current), q0 > 0
Texture2D<float4> mhMask : register(t7);   // ... and its mask (x: a logit, sigmoid = the previous frame's weight)
Texture2D<float> stable : register(t8);    // HUD lock: frames in a row each pixel has not changed (LxStatic mode 0)
RWTexture2D<float4> outImg : register(u0);
SamplerState linearClamp : register(s1);

// Catmull-Rom (9 bilinear taps): moving a picture by a fraction of a pixel without the softening of bilinear
float4 SampleSharp(Texture2D<float4> t, float2 p, float2 inv) {
    const float2 c = floor(p - 0.5) + 0.5, f = p - c;
    const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    const float2 w12 = w1 + w2, o12 = w2 / w12;
    const float2 t0 = (c - 1.0) * inv, t3 = (c + 2.0) * inv, t12 = (c + o12) * inv;
    float4 r = t.SampleLevel(linearClamp, float2(t0.x, t0.y), 0) * w0.x * w0.y + t.SampleLevel(linearClamp, float2(t12.x, t0.y), 0) * w12.x * w0.y + t.SampleLevel(linearClamp, float2(t3.x, t0.y), 0) * w3.x * w0.y
             + t.SampleLevel(linearClamp, float2(t0.x, t12.y), 0) * w0.x * w12.y + t.SampleLevel(linearClamp, float2(t12.x, t12.y), 0) * w12.x * w12.y + t.SampleLevel(linearClamp, float2(t3.x, t12.y), 0) * w3.x * w12.y
             + t.SampleLevel(linearClamp, float2(t0.x, t3.y), 0) * w0.x * w3.y + t.SampleLevel(linearClamp, float2(t12.x, t3.y), 0) * w12.x * w3.y + t.SampleLevel(linearClamp, float2(t3.x, t3.y), 0) * w3.x * w3.y;
    return max(r, 0.0);
}

// Lanczos (radius 2 or 3) with exact loads: sharper than Catmull-Rom for fine texture moving by sub-pixels
float Lz(float x, float r) { x = abs(x); if (x < 1e-4) return 1.0; if (x >= r) return 0.0; const float px = 3.14159265 * x; return r * sin(px) * sin(px / r) / (px * px); }
float4 SampleLanczos(Texture2D<float4> t, float2 p, int R) {
    const float2 c = floor(p - 0.5) + 0.5;   // the texel centre left of / above p
    const int2 ci = int2(c - 0.5);
    float wx[6], wy[6];
    float sx = 0, sy = 0;
    [unroll] for (int i = 0; i < 6; ++i) {
        wx[i] = (i >= 3 - R && i < 3 + R) ? Lz(p.x - (c.x + float(i - 2)), float(R)) : 0.0; sx += wx[i];
        wy[i] = (i >= 3 - R && i < 3 + R) ? Lz(p.y - (c.y + float(i - 2)), float(R)) : 0.0; sy += wy[i];
    }
    const int2 hi = int2(width, height) - 1;
    float4 r = 0;
    [unroll] for (int j = 0; j < 6; ++j) {
        if (wy[j] == 0.0) continue;
        float4 row = 0;
        [unroll] for (int i = 0; i < 6; ++i) if (wx[i] != 0.0) row += t.Load(int3(clamp(ci + int2(i - 2, j - 2), int2(0, 0), hi), 0)) * wx[i];
        r += row * wy[j];
    }
    return max(r / (sx * sy), 0.0);
}
float4 SampleBest(Texture2D<float4> t, float2 p, float2 inv) {
    return sharp >= 2 ? SampleLanczos(t, p, int(sharp)) : SampleSharp(t, p, inv);
}

float Diff(float3 a, float3 b) { const float3 d = abs(a - b); return max(max(d.r, d.g), d.b); }

// a static overlay (HUD) pixel: unchanged for hudThreshold frames in a row (a textured one, see LxStatic). One frame
// is not enough: on fast-moving fine detail (wallpaper lines, foliage) single pixels match by chance in both frames,
// and keeping those showed as dark or bright specks. The inside of a thick stroke is flat (not counted): unchanged now,
// with a counted pixel up to 4 px away, is enough.
bool HudStatic(int2 pix) {
    if (stable[pix] >= hudThreshold) return true;
    if (Diff(cur[pix].rgb, prev[pix].rgb) > 2.5 / 255.0) return false;
    const int2 lim = int2(width, height) - 1;
    [unroll] for (int j = -4; j <= 4; j += 2)
        [unroll] for (int i = -4; i <= 4; i += 2)
            if (stable[clamp(pix + int2(i, j), int2(0, 0), lim)] >= hudThreshold) return true;
    return false;
}

// how well a motion c explains the pixel y half-way: both frames, moved half-way along c, compared over a patch
// (patch 0: 3x3, 1: the centre and 4 diagonals)
float MatchCost(float2 y, float2 c, float2 inv) {
    float e = 0.0;
    if ((patch & 1) != 0) {
        [unroll] for (int k = 0; k < 5; ++k) {
            const float2 o = k == 0 ? float2(0, 0) : float2((k & 1) ? 1.5 : -1.5, (k & 2) ? 1.5 : -1.5);
            const float3 d = abs(cur.SampleLevel(linearClamp, (y - tc * c + o) * inv, 0).rgb - prev.SampleLevel(linearClamp, (y + tf * c + o) * inv, 0).rgb);
            e += (d.r + d.g + d.b) * (k == 0 ? 2.0 : 1.75);   // (same scale as 9 taps)
        }
        return e;
    }
    [unroll] for (int j = -1; j <= 1; ++j)
        [unroll] for (int i = -1; i <= 1; ++i) {
            const float2 o = float2(i, j) * 1.5;
            const float3 a = cur.SampleLevel(linearClamp, (y - tc * c + o) * inv, 0).rgb;
            const float3 b = prev.SampleLevel(linearClamp, (y + tf * c + o) * inv, 0).rgb;
            const float3 d = abs(a - b);
            e += d.r + d.g + d.b;
        }
    return e;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= width || id.y >= height) return;
    const int2 pix = int2(id.xy);
    const float2 inv = 1.0 / float2(width, height);
    const float2 y = float2(pix) + 0.5;
    float2 v = back.SampleLevel(linearClamp, y * inv, 0).xy;
    const bool both = variant == 1 || variant == 2;   // (the forward field is only made for these)
    float2 u = both ? fwd.SampleLevel(linearClamp, y * inv, 0).xy : v;
    [loop] for (uint i = 0; i < iterations; ++i) {
        v = back.SampleLevel(linearClamp, (y - tc * v) * inv, 0).xy;
        if (both) u = fwd.SampleLevel(linearClamp, (y - 0.5 * u) * inv, 0).xy;
    }
    // static overlay (HUD): unchanged pixel on moving content
    if (hudThreshold > 0.0 && (dot(v, v) > 0.25 || dot(u, u) > 0.25) && HudStatic(pix)) {
        outImg[pix] = cur[pix];
        return;
    }
    float2 qc = y - tc * v;   // where the content is in the current frame
    const float2 qp = y - 0.5 * u;   // ... and in the previous one
    float4 a;
    const float2 lim = float2(width, height);
    if (variant == 4) {
        // as 3, without the block flow: the candidates are the dense field's vector, its neighbours' 6 px away and a
        // coarse level of the same field (own cell and 4 neighbours). Most pixels stop at the first: when the dense
        // vector already matches both frames well, nothing else is tried.
        float2 best = v; float bestE = MatchCost(y, v, inv);
        if (bestE > early) {
            bestE *= sigma;
            uint cw, ch; coarseF.GetDimensions(cw, ch);
            const float2 cinv = 1.0 / float2(cw, ch);
            const float2 cy = y / coarseScale;   // in coarse pixels
            const int nk = (patch & 2) ? 13 : 9;
            [loop] for (int k = 0; k < nk; ++k) {
                float2 cnd;
                if (k >= 9) {   // (test) farther neighbours of the dense field
                    const float r = (patch & 4) ? 24.0 : 12.0;
                    cnd = back.SampleLevel(linearClamp, (y + float2((k & 1) ? r : -r, (k & 2) ? r : -r)) * inv, 0).xy;
                } else if (k < 5) {
                    const float2 o = k == 0 ? float2(0, 0) : (k == 1 ? float2(1, 0) : (k == 2 ? float2(-1, 0) : (k == 3 ? float2(0, 1) : float2(0, -1))));
                    cnd = coarseF.SampleLevel(linearClamp, (floor(cy + o) + 0.5) * cinv, 0).xy * coarseScale;
                } else {
                    const float2 o = k == 5 ? float2(6, 0) : (k == 6 ? float2(-6, 0) : (k == 7 ? float2(0, 6) : float2(0, -6)));
                    cnd = back.SampleLevel(linearClamp, (y + o) * inv, 0).xy;
                }
                const float e = MatchCost(y, cnd, inv) + margin;
                if (e < bestE) { bestE = e; best = cnd; }
            }
        }
        v = best;
        qc = y - tc * v;
        a = (sharp != 0 && dot(v, v) < sharpMax) ? SampleBest(cur, qc, inv) : cur.SampleLevel(linearClamp, qc * inv, 0);
    } else a = cur.SampleLevel(linearClamp, qc * inv, 0);
    if (variant == 3) {
        // bilateral selection: the dense field's vector, its neighbours' and the block flow's compete on how well they
        // match both frames half-way; then as variant 0 with the winner
        float2 best = v; float bestE = MatchCost(y, v, inv);
        if (bestE > early || q0 == 2.0) {   // (a dense vector that already matches this well is kept)
        bestE *= sigma;   // (sigma < 1: a preference for the dense field)
        uint bw, bh; blocks.GetDimensions(bw, bh);
        const int2 bb = clamp(int2(y / blockPx), int2(0, 0), int2(bw, bh) - 1);
        [loop] for (int k = 0; k < (q0 > 0.0 ? 10 : 9); ++k) {
            float2 cnd;
            if (k == 9) {   // MihawkGen's: the previous frame at y + f0, the current at y + f1, so v = f0 - f1
                const float4 f = mhFlow.SampleLevel(linearClamp, y * inv, 0) * float4(q1, q2, q1, q2);
                cnd = f.xy - f.zw;
            } else if (k < 5) {
                const int2 o = k == 0 ? int2(0, 0) : (k == 1 ? int2(1, 0) : (k == 2 ? int2(-1, 0) : (k == 3 ? int2(0, 1) : int2(0, -1))));
                cnd = float2(blocks.Load(int3(clamp(bb + o, int2(0, 0), int2(bw, bh) - 1), 0))) * blockScale;
            } else {
                const float2 o = k == 5 ? float2(6, 0) : (k == 6 ? float2(-6, 0) : (k == 7 ? float2(0, 6) : float2(0, -6)));
                cnd = back.SampleLevel(linearClamp, (y + o) * inv, 0).xy;
            }
            const float e = MatchCost(y, cnd, inv) + margin;   // (another candidate must be clearly better: no noise)
            if (e < bestE) { bestE = e; best = cnd; }
        }
        }
        v = best;
        qc = y - tc * v;
        a = (sharp != 0 && dot(v, v) < sharpMax) ? SampleBest(cur, qc, inv) : cur.SampleLevel(linearClamp, qc * inv, 0);
    }
    if (variant == 0 || variant == 3 || variant == 4) {
        // one field only (back): average, and where the two samples disagree the side whose field fits
        float4 c;
        const float4 b0 = (sharp != 0 && dot(v, v) < sharpMax) ? SampleBest(prev, y + tf * v, inv) : prev.SampleLevel(linearClamp, (y + tf * v) * inv, 0);
        const float d = Diff(a.rgb, b0.rgb);
        const float level = 0.5 * (dot(a.rgb, 1.0 / 3.0) + dot(b0.rgb, 1.0 / 3.0));
        const float dis = smoothstep(0.12, 0.45, d / (level + (p0 > 0.0 ? p0 : 0.05)));
        c = lerp(b0, a, tf);   // (the nearer frame counts more)
        if (dis > 0.0) {
            const float ea = length(back.SampleLevel(linearClamp, qc * inv, 0).xy - v);
            const float eb = length(back.SampleLevel(linearClamp, (y + tf * v) * inv, 0).xy - v);
            const bool useA = p1 == 4.0 ? ea < 0.5 + 0.1 * length(v) : ea <= eb;
            c = lerp(c, useA ? a : b0, dis);
        }
        const bool aIn = all(qc >= 0.0) && all(qc <= lim), bIn = all(y + tf * v >= 0.0) && all(y + tf * v <= lim);
        if (aIn != bIn) c = aIn ? a : b0;
        if (p1 == 1.0) c = a; else if (p1 == 2.0) c = b0; else if (p1 == 3.0) c = lerp(b0, a, tf);   // (tests: one side, plain average)
        if (q0 >= 3.0) {
            // MihawkGen's own picture here: both frames read along its flow, mixed by its mask
            const float4 f = mhFlow.SampleLevel(linearClamp, y * inv, 0) * float4(q1, q2, q1, q2);
            const float m = 1.0 / (1.0 + exp(-mhMask.SampleLevel(linearClamp, y * inv, 0).x));
            const float4 mp = SampleBest(prev, y + f.xy, inv), mc = SampleBest(cur, y + f.zw, inv);
            const float4 mhC = lerp(mc, mp, m);
            if (q0 == 3.0) c = 0.5 * (c + mhC);   // (ensemble: the mean of the two pictures)
            else {
                // ensemble weighted by how well each one's motion explains the pixel (both frames over a patch)
                float eV = 0.0, eM = 0.0;
                [unroll] for (int k = 0; k < 5; ++k) {
                    const float2 o = k == 0 ? float2(0, 0) : float2((k & 1) ? 1.5 : -1.5, (k & 2) ? 1.5 : -1.5);
                    const float3 dv = abs(cur.SampleLevel(linearClamp, (qc + o) * inv, 0).rgb - prev.SampleLevel(linearClamp, (y + tf * v + o) * inv, 0).rgb);
                    const float3 dm = abs(cur.SampleLevel(linearClamp, (y + f.zw + o) * inv, 0).rgb - prev.SampleLevel(linearClamp, (y + f.xy + o) * inv, 0).rgb);
                    eV += dv.r + dv.g + dv.b; eM += dm.r + dm.g + dm.b;
                }
                const float sc = q0 == 4.0 ? 0.05 : (q0 == 5.0 ? 0.15 : q0 - 5.0);   // (how sharply the better one wins)
                const float wM = 1.0 / (1.0 + exp(clamp((eM - eV) / (sc * (0.2 + 0.5 * (eV + eM))), -30.0, 30.0)));
                c = lerp(c, mhC, wM);
            }
        }
        outImg[pix] = c;
        return;
    }
    const float4 b = prev.SampleLevel(linearClamp, qp * inv, 0);
    // round trip: the current pixel's content in the previous frame (qc + v) should come back by -v, and vice versa
    const float ec = length(fwd.SampleLevel(linearClamp, (qc + v) * inv, 0).xy + v);
    const float ep = length(back.SampleLevel(linearClamp, (qp + u) * inv, 0).xy + u);
    const bool cIn = all(qc >= 0.0) && all(qc <= lim) && all(qc + v >= 0.0) && all(qc + v <= lim);
    const bool pIn = all(qp >= 0.0) && all(qp <= lim) && all(qp + u >= 0.0) && all(qp + u <= lim);
    float wc = cIn ? exp(-ec * ec / (sigma + 0.02 * dot(v, v))) : 0.0;
    float wp = pIn ? exp(-ep * ep / (sigma + 0.02 * dot(u, u))) : 0.0;
    if (variant == 2) {
        // agree: average; disagree: the side with the smaller round-trip error
        const float dis = smoothstep(0.12, 0.45, Diff(a.rgb, b.rgb) / (0.5 * (dot(a.rgb, 1.0 / 3.0) + dot(b.rgb, 1.0 / 3.0)) + 0.05));
        const float pickC = (cIn && (!pIn || ec <= ep)) ? 1.0 : 0.0;
        wc = lerp(cIn ? 1.0 : 0.0, pickC, dis);
        wp = lerp(pIn ? 1.0 : 0.0, 1.0 - pickC, dis);
    }
    if (wc + wp < 1e-3) {   // neither is sure: the one with the smaller error (or the side that exists)
        wc = (cIn && (!pIn || ec <= ep)) ? 1.0 : 0.0;
        wp = 1.0 - wc;
    }
    outImg[pix] = (a * wc + b * wp) / (wc + wp);
}
