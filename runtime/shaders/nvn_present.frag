#version 450
// The NVN present pass (runtime/src/nvn/nvn_present.cpp embeds this compiled: glslc -O --target-env=vulkan1.0, tools/embed_present_frag.sh).
// Host pixel -> the picture: `rot` turns host uv into upright uv (the swapchain's preTransform undone), `box` is where
// the picture sits in the upright target (uv, fit with bars), `crop` the part of the texture shown. Alpha is 1.
// Over it, the touch controls: `n` circles (x, y, radius in target heights, opacity + 2 * label) in upright uv. The
// label is up to two characters of the 5x7 font below (1 A, 2 B, 3 X, 4 Y, 5 L, 6 R, 7 Z, 8 +, 9 -): code = c1 + 16 * c2.
// A circle with a label is a button (opacity above 0.35: pressed); without one it is a part of the stick: its opacity
// says which (0.14 base, 0.45 thumb under the finger, 0.08 or 0.10 the hint of where the stick goes).
// Look: the game's own UI, black ink with red brush edges, white lettering, a hot orange-red when pressed.
layout(set = 0, binding = 0) uniform sampler2D src;
layout(set = 0, binding = 1) uniform Overlay {
    vec4 shape[32];
} ov;
layout(push_constant) uniform P {
    vec4 rot;   // mat2 columns (x, y) (z, w)
    vec4 off;   // xy: rot offset; z: number of circles; w: target width / height (upright)
    vec4 box;   // x0 y0 w h
    vec4 crop;  // u0 v0 du dv
} p;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

// Rows of 5 bits, top first, 7 rows per character (index 1..9).
const uint kFont[70] = uint[70](
    0u,0u,0u,0u,0u,0u,0u,
    14u,17u,17u,31u,17u,17u,17u,   // A
    30u,17u,17u,30u,17u,17u,30u,   // B
    17u,17u,10u,4u,10u,17u,17u,    // X
    17u,17u,10u,4u,4u,4u,4u,       // Y
    16u,16u,16u,16u,16u,16u,31u,   // L
    30u,17u,17u,30u,20u,18u,17u,   // R
    31u,1u,2u,4u,8u,16u,31u,       // Z
    0u,4u,4u,31u,4u,4u,0u,         // +
    0u,0u,0u,31u,0u,0u,0u);        // -

bool glyph_pixel(uint ch, ivec2 cell) {
    if (ch == 0u || cell.x < 0 || cell.x > 4 || cell.y < 0 || cell.y > 6) return false;
    return ((kFont[ch * 7u + uint(cell.y)] >> uint(4 - cell.x)) & 1u) != 0u;
}

const vec3 INK = vec3(0.045, 0.028, 0.035);
const vec3 RED = vec3(0.84, 0.12, 0.11);
const vec3 HOT = vec3(1.0, 0.52, 0.12);

// A brush-painted edge: the radius wobbles a little with the angle (different for each circle).
float painted(vec2 q, float r, float seed) {
    float ang = atan(q.y, q.x);
    float n = 0.5 * sin(ang * 7.0 + seed * 41.0) + 0.3 * sin(ang * 13.0 + seed * 23.0) + 0.2 * sin(ang * 29.0 + seed * 7.0);
    return r * (1.0 + 0.045 * n);
}

void main() {
    vec2 up = mat2(p.rot.xy, p.rot.zw) * uv + p.off.xy;
    vec2 b = (up - p.box.xy) / p.box.zw;
    vec3 c = vec3(0.0);
    if (all(greaterThanEqual(b, vec2(0.0))) && all(lessThanEqual(b, vec2(1.0))))
        c = texture(src, p.crop.xy + b * p.crop.zw).rgb;
    int n = int(p.off.z);
    for (int i = 0; i < n; i++) {
        vec4 s = ov.shape[i];
        float code = floor(s.w * 0.5 + 0.001);
        float a = s.w - 2.0 * code;
        vec2 q = vec2((up.x - s.x) * p.off.w, up.y - s.y);
        float d = length(q);
        float r = painted(q, s.z, s.x + s.y);
        if (code > 0.5) {  // a button
            bool pressed = a > 0.35;
            if (d < r + 0.010 && d >= r) c = mix(c, INK, 0.45);  // soft shadow
            if (d < r) {
                c = mix(c, pressed ? RED : INK, pressed ? 0.88 : 0.62);
                float ring = abs(d - r * 0.90);
                if (ring < 0.0055) c = mix(c, pressed ? HOT : RED, 0.95);
                else if (abs(d - r * 0.78) < 0.0022) c = mix(c, pressed ? HOT : RED, 0.45);
            }
            if (d < r) {
                uint c1 = uint(code) & 15u, c2 = uint(code) >> 4;
                uint chars = c2 == 0u ? 1u : 2u;
                float cs = s.z * (chars == 1u ? 0.17 : 0.10);  // one font pixel: one character fills the circle, two fit in it
                float width = (float(chars) * 6.0 - 1.0) * cs;
                vec2 t = vec2(q.x + width * 0.5, q.y + 3.5 * cs) / cs;
                ivec2 cell = ivec2(floor(t));
                bool on = false;
                if (cell.x >= 0 && cell.x < 5) on = glyph_pixel(c1, cell);
                else if (chars == 2u && cell.x >= 6 && cell.x < 11) on = glyph_pixel(c2, ivec2(cell.x - 6, cell.y));
                if (on) c = vec3(1.0);
            }
        } else if (a > 0.3) {  // the thumb: a red disc with a pale rim
            if (d < r) {
                c = mix(c, RED, 0.85);
                if (d > r * 0.80) c = mix(c, vec3(1.0, 0.92, 0.85), 0.9);
            }
        } else if (a > 0.12) {  // the stick's base: ink disc, red rim, four ticks
            if (d < r) {
                c = mix(c, INK, 0.50);
                if (abs(d - r * 0.96) < 0.0045) c = mix(c, RED, 0.9);
                vec2 m = abs(q) / max(d, 1e-5);
                if (d > r * 0.70 && d < r * 0.86 && (m.x > 0.97 || m.y > 0.97)) c = mix(c, RED, 0.8);
            }
        } else {  // where the stick goes: a faint red ring
            if (abs(d - r) < 0.004) c = mix(c, RED, 0.45);
        }
    }
    color = vec4(c, 1.0);
}
