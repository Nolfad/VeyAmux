#version 440
// VeyAmux's start screen background, one per theme, drawn at half the window's resolution and only while nothing
// plays (Main.qml pauses it then):
//   0 Vice:    (its own picture: vicebg.frag)
//   1 Code:    falling matrix code
//   2 Inferno: flames rising from below
//   3 Retro:   beige console plastic with a power LED that blinks now and then
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf { mat4 qt_Matrix; float qt_Opacity; float time; float theme; float aspect; float cells; };

float hash(float n) { return fract(sin(n) * 43758.5453123); }
float hash2(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123); }
float noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash2(i), hash2(i + vec2(1, 0)), f.x), mix(hash2(i + vec2(0, 1)), hash2(i + vec2(1, 1)), f.x), f.y);
}
float fbm(vec2 p) {
    float v = 0.0, a = 0.5;
    for (int i = 0; i < 4; ++i) { v += a * noise(p); p = p * 2.03 + vec2(1.7, 9.2); a *= 0.5; }
    return v;
}
// distance to a segment
float seg(vec2 p, vec2 a, vec2 b) { vec2 pa = p - a, ba = b - a; return length(pa - ba * clamp(dot(pa, ba) / dot(ba, ba), 0.0, 1.0)); }
float box(vec2 p, vec2 c, vec2 h, float r) { vec2 d = abs(p - c) - h + r; return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r; }

// ---------------------------------------------------------------- Code
vec3 code(vec2 uv) {
    vec2 grid = vec2(cells, cells / aspect * 0.62);       // columns, rows (characters are taller than wide)
    vec2 cell = floor(uv * grid), f = fract(uv * grid);
    float col = cell.x;
    float speed = 0.35 + hash(col * 3.1) * 0.9;
    float len = 8.0 + hash(col * 7.7) * 18.0;
    float head = fract(time * speed * 0.12 + hash(col)) * (grid.y + len);
    float dist = head - cell.y;
    if (dist < 0.0 || dist > len) return vec3(0.0);
    // a 5 x 7 glyph, changing now and then
    float glyph = hash2(cell + floor(time * (1.0 + hash(col * 1.3) * 3.0)) * 0.37);
    vec2 px = floor(vec2(f.x * 6.0, f.y * 8.0));
    float on = (px.x < 5.0 && px.y < 7.0) ? step(0.5, hash2(px + glyph * 91.0)) : 0.0;
    float k = 1.0 - dist / len;
    vec3 c = mix(vec3(0.0, 0.55, 0.2), vec3(0.75, 1.0, 0.8), step(dist, 1.0));
    return c * on * k * k * 0.40;
}

// ---------------------------------------------------------------- Inferno
vec3 inferno(vec2 uv) {
    vec2 p = vec2(uv.x * aspect, 1.0 - uv.y);
    float n = fbm(vec2(p.x * 3.0, p.y * 2.2 - time * 1.1));
    n += 0.5 * fbm(vec2(p.x * 7.0 + 3.0, p.y * 5.0 - time * 2.0));
    float f = clamp(n * 1.1 - p.y * 1.8 + 0.12, 0.0, 1.0);
    f = pow(f, 1.6);
    vec3 c = mix(vec3(0.0), vec3(0.5, 0.03, 0.0), smoothstep(0.0, 0.3, f));
    c = mix(c, vec3(1.0, 0.35, 0.0), smoothstep(0.3, 0.65, f));
    c = mix(c, vec3(1.0, 0.85, 0.4), smoothstep(0.65, 1.0, f));
    return c * 0.55 + vec3(0.04, 0.01, 0.01);
}

// ---------------------------------------------------------------- Retro
vec3 retro(vec2 uv) {
    vec2 p = vec2(uv.x * aspect, uv.y);
    vec3 c = mix(vec3(0.80, 0.77, 0.70), vec3(0.72, 0.69, 0.62), uv.y);   // beige plastic, a little darker below
    c *= 0.97 + 0.03 * noise(p * 400.0);                                    // its fine texture
    // vent grooves at the top, as on the consoles
    float gy = uv.y * 60.0;
    if (uv.y < 0.10) c *= 1.0 - 0.10 * (1.0 - smoothstep(0.0, 0.15, abs(fract(gy) - 0.5)));
    // the power LED (lower left): dark red, lit for a moment every few seconds
    vec2 led = vec2(0.055 * aspect, 0.93);
    float r = length(p - led);
    float cyc = fract(time / 6.5);
    float lit = smoothstep(0.0, 0.03, cyc) * (1.0 - smoothstep(0.10, 0.18, cyc));
    vec3 ledCol = mix(vec3(0.35, 0.05, 0.04), vec3(1.0, 0.12, 0.08), lit);
    c = mix(c, ledCol, 1.0 - smoothstep(0.009, 0.011, r));
    c = mix(c, vec3(0.25, 0.23, 0.21), (1.0 - smoothstep(0.011, 0.013, r)) * smoothstep(0.009, 0.011, r));   // its rim
    c += vec3(1.0, 0.15, 0.1) * lit * 0.35 * exp(-r * 55.0);
    return c;
}

void main() {
    vec2 uv = qt_TexCoord0;
    vec3 c = theme < 1.5 ? code(uv) : theme < 2.5 ? inferno(uv) : retro(uv);
    fragColor = vec4(c, 1.0) * qt_Opacity;
}
