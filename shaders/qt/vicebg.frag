#version 440
// The Vice theme's start screen background: the user's own picture of a neon street at sunset (assets/vice).
//  - The nine palms are cut out one by one (three layers, far to near) over a street painted in behind them, so no
//    original palm is left underneath. Each sways in one slow wind: its trunk bends most towards the top, its crown
//    turns round the top of the trunk a moment later.
//  - The signs' neon tubes (every letter and frame its own tube) are either lit (the picture) or off (vice-off.jpg:
//    unlit glass, and the light the tube threw on the wall gone). Each sign keeps its own clock: mostly steady, now and
//    then a stutter, one letter flickering on its own, or the whole sign out for a moment.
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf { mat4 qt_Matrix; float qt_Opacity; float time; float aspect; };
layout(binding = 1) uniform sampler2D bg;        // the street without palms, signs lit
layout(binding = 2) uniform sampler2D off;       // the same with every sign off
layout(binding = 3) uniform sampler2D signs;     // R: sign 1..9 (x16), G: its tube 1..15 (x16); nearest
layout(binding = 4) uniform sampler2D palms0;    // the palms, farthest first (premultiplied)
layout(binding = 5) uniform sampler2D palms1;
layout(binding = 6) uniform sampler2D palms2;

const vec2 size = vec2(1376.0, 768.0);
// each palm: trunk base (x, y) and top (x, y) in the picture's pixels
const vec4 trunk[9] = vec4[9](
    vec4(42.0, 737.0, 115.0, 175.0), vec4(362.0, 650.0, 383.0, 345.0), vec4(530.0, 604.0, 540.0, 462.0),
    vec4(572.0, 594.0, 582.0, 488.0), vec4(611.0, 586.0, 615.0, 516.0), vec4(840.0, 604.0, 826.0, 456.0),
    vec4(800.0, 594.0, 792.0, 490.0), vec4(769.0, 586.0, 762.0, 517.0), vec4(1000.0, 650.0, 983.0, 365.0));
const float layerOf[9] = float[9](2.0, 2.0, 2.0, 1.0, 0.0, 2.0, 1.0, 0.0, 2.0);
const float tubes[9] = float[9](8.0, 5.0, 5.0, 1.0, 8.0, 4.0, 4.0, 1.0, 5.0);   // tubes per sign

// one slow wind for every palm: a steady lean with gusts
float wind(float t) { return 0.45 + 0.35 * sin(0.75 * t) + 0.15 * sin(1.6 * t + 1.3) + 0.05 * sin(2.9 * t + 0.4); }

// where palm i's pixel at p came from: the trunk bends (more towards the top), the crown turns round the trunk's top
vec2 sway(int i, vec2 p, float s, float late) {
    vec2 b = trunk[i].xy, t = trunk[i].zw, v = t - b;
    float L2 = dot(v, v);
    float tt = clamp(dot(p - b, v) / L2, 0.0, 1.4);
    float along = min(tt, 1.0); along *= along;
    float T = sqrt(L2) * 0.035;
    float r = clamp((tt - 0.75) / 0.25, 0.0, 1.0); r = r * r * 0.05 * late;
    return vec2(T * along * s - r * (p.y - t.y), T * along * s * 0.06 + r * (p.x - t.x));
}
// the palm of a layer nearest to p (palms in one layer never touch)
int nearest(float layer, vec2 p) {
    int best = 0; float bd = 1e9;
    for (int i = 0; i < 9; ++i) {
        if (layerOf[i] != layer) continue;
        vec2 b = trunk[i].xy, v = trunk[i].zw - b;
        float L2 = dot(v, v);
        float tt = clamp(dot(p - b, v) / L2, 0.0, 1.0);
        float d = length(p - b - tt * v) / sqrt(L2);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
vec4 palm(sampler2D tex, float layer, vec2 p, float s, float late) {
    vec2 q = p - sway(nearest(layer, p), p, s, late);
    return texture(tex, q / size);
}

float h(float a, float b) { return fract(sin(a * 12.9898 + b * 20.1318) * 43758.5453); }
float h(float a, float b, float c) { return fract(sin(a * 12.9898 + b * 20.1318 + c * 27.3648) * 43758.5453); }
float h(float a, float b, float c, float d) { return fract(sin(a * 12.9898 + b * 20.1318 + c * 27.3648 + d * 34.5978) * 43758.5453); }

// is tube L (0-based) of sign i lit at time t?
float lit(float i, float L, float t) {
    float slot = 6.0 + 6.0 * h(i, 1.7);              // each sign keeps its own clock
    float k = floor(t / slot), x = t - k * slot;
    if (h(i, k, 3.1) < 0.4) return 1.0;              // quiet this time
    float kind = h(i, k, 5.3), start = slot * (0.1 + 0.6 * h(i, k, 7.7));
    if (kind < 0.45) {                               // a stutter of the whole sign
        float dur = 0.25 + 0.6 * h(i, k, 11.0);
        if (x >= start && x < start + dur && h(i, k, floor((x - start) * 11.0), 9.1) < 0.45) return 0.0;
    } else if (kind < 0.8) {                         // one letter flickers on its own for 1-3 s
        float dur = 1.0 + 2.0 * h(i, k, 13.0);
        float one = floor(h(i, k, 17.0) * tubes[int(i) - 1]);
        if (L == one && x >= start && x < start + dur && h(i, k, floor((x - start) * 9.0), 9.1) < 0.45) return 0.0;
    } else {                                         // out for a moment, then back with a stutter
        float dur = 0.5 + 1.2 * h(i, k, 19.0);
        if (x >= start && x < start + dur) return 0.0;
        if (x >= start + dur && x < start + dur + 0.35 && h(i, k, floor((x - start - dur) * 14.0), 9.1) < 0.45) return 0.0;
    }
    return 1.0;
}

void main() {
    // cover the window, cropping the picture's sides (or top and bottom) as needed
    vec2 uv = qt_TexCoord0;
    float pa = size.x / size.y;
    if (aspect < pa) uv.x = 0.5 + (uv.x - 0.5) * aspect / pa;
    else uv.y = 0.5 + (uv.y - 0.5) * pa / aspect;
    vec2 p = uv * size;
    vec3 col = texture(bg, uv).rgb;
    vec2 sg = floor(texture(signs, uv).rg * 255.0 / 16.0 + 0.5);
    if (sg.x > 0.5) col = mix(texture(off, uv).rgb, col, lit(sg.x, max(sg.y - 1.0, 0.0), time));
    float s = wind(time), late = wind(time - 0.35) - 0.45;
    vec4 c = palm(palms0, 0.0, p, s, late); col = col * (1.0 - c.a) + c.rgb;
    c = palm(palms1, 1.0, p, s, late); col = col * (1.0 - c.a) + c.rgb;
    c = palm(palms2, 2.0, p, s, late); col = col * (1.0 - c.a) + c.rgb;
    fragColor = vec4(col * 0.72, 1.0) * qt_Opacity;   // (behind the interface: a little dimmed)
}
