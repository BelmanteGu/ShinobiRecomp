#version 450
// The NVN present pass (runtime/src/nvn/nvn_present.cpp embeds this compiled: glslc -O --target-env=vulkan1.0, tools/embed_present_frag.sh).
// Host pixel -> the picture: `rot` turns host uv into upright uv (the swapchain's preTransform undone), `box` is where
// the picture sits in the upright target (uv, fit with bars), `crop` the part of the texture shown. Alpha is 1.
// Over it, the touch controls: `n` circles (x, y, radius in target heights, opacity + 2 * label) in upright uv. The
// label is up to two characters (1 A, 2 B, 3 X, 4 Y, 5 L, 6 R, 7 Z, 8 +, 9 -): code = c1 + 16 * c2.
// A circle with a label is a button (opacity above 0.35: pressed); without one it is a part of the stick: its opacity
// says which (0.14 base, 0.45 thumb under the finger, 0.08 or 0.10 the hint of where the stick goes).
// Look: translucent white discs with a thin rim and the letter in the middle, all of it distance fields smoothed over
// one screen pixel (no font texture, no pixel grid): sharp at any size and resolution. Only pixels inside a circle do
// that work.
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

// Distance from p to the segment a-b.
float seg(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a, ba = b - a;
    return length(pa - ba * clamp(dot(pa, ba) / dot(ba, ba), 0.0, 1.0));
}

// Distance from p to the right half of the circle (c, r): the bowls of B and R.
float bowl(vec2 p, vec2 c, float r) {
    vec2 q = p - c;
    return q.x >= 0.0 ? abs(length(q) - r) : length(vec2(q.x, abs(q.y) - r));
}

// Distance from p to the strokes of character ch; the cell is x -0.55..0.55, y -1 (top) .. 1 (bottom).
float glyph(uint ch, vec2 p) {
    if (ch == 1u)  // A
        return min(min(seg(p, vec2(-0.55, 1.0), vec2(0.0, -1.0)), seg(p, vec2(0.0, -1.0), vec2(0.55, 1.0))),
                   seg(p, vec2(-0.32, 0.38), vec2(0.32, 0.38)));
    if (ch == 2u || ch == 6u) {  // B, R
        float d = min(seg(p, vec2(-0.45, -1.0), vec2(-0.45, 1.0)), seg(p, vec2(-0.45, -1.0), vec2(0.0, -1.0)));
        d = min(d, min(bowl(p, vec2(0.0, -0.5), 0.5), seg(p, vec2(-0.45, 0.0), vec2(0.0, 0.0))));
        if (ch == 6u) return min(d, seg(p, vec2(0.0, 0.0), vec2(0.5, 1.0)));
        return min(min(d, bowl(p, vec2(0.05, 0.5), 0.5)), seg(p, vec2(-0.45, 1.0), vec2(0.05, 1.0)));
    }
    if (ch == 3u)  // X
        return min(seg(p, vec2(-0.5, -1.0), vec2(0.5, 1.0)), seg(p, vec2(0.5, -1.0), vec2(-0.5, 1.0)));
    if (ch == 4u)  // Y
        return min(min(seg(p, vec2(-0.55, -1.0), vec2(0.0, 0.0)), seg(p, vec2(0.55, -1.0), vec2(0.0, 0.0))),
                   seg(p, vec2(0.0, 0.0), vec2(0.0, 1.0)));
    if (ch == 5u)  // L
        return min(seg(p, vec2(-0.4, -1.0), vec2(-0.4, 1.0)), seg(p, vec2(-0.4, 1.0), vec2(0.45, 1.0)));
    if (ch == 7u)  // Z
        return min(min(seg(p, vec2(-0.5, -1.0), vec2(0.5, -1.0)), seg(p, vec2(0.5, -1.0), vec2(-0.5, 1.0))),
                   seg(p, vec2(-0.5, 1.0), vec2(0.5, 1.0)));
    if (ch == 8u)  // +
        return min(seg(p, vec2(-0.7, 0.0), vec2(0.7, 0.0)), seg(p, vec2(0.0, -0.7), vec2(0.0, 0.7)));
    if (ch == 9u) return seg(p, vec2(-0.7, 0.0), vec2(0.7, 0.0));  // -
    return 1e9;
}

// Digits 0-9 (5x7, rows top first) for the FPS counter: shape[31] = (fps, 1 when shown, 0, 0), drawn at the top left.
const uint kDigit[70] = uint[70](
    14u,17u,19u,21u,25u,17u,14u,  4u,12u,4u,4u,4u,4u,14u,  14u,17u,1u,2u,4u,8u,31u,  31u,2u,4u,2u,1u,17u,14u,
    2u,6u,10u,18u,31u,2u,2u,  31u,16u,30u,1u,1u,17u,14u,  6u,8u,16u,30u,17u,17u,14u,  31u,1u,2u,4u,8u,8u,8u,
    14u,17u,17u,14u,17u,17u,14u,  14u,17u,17u,15u,1u,2u,12u);

// The counter's colour at upright uv `up` over `c`: a dark box with up to three white digits.
vec3 fps_counter(vec2 up, vec3 c) {
    vec4 f = ov.shape[31];
    if (f.y < 0.5) return c;
    const float cs = 0.0075;                          // one font pixel, in target heights
    vec2 q = vec2(up.x * p.off.w, up.y) - vec2(0.012, 0.012);  // from the box's corner, in heights
    if (q.x < 0.0 || q.y < 0.0 || q.x > 19.0 * cs || q.y > 9.0 * cs) return c;
    uint v = uint(clamp(f.x, 0.0, 999.0) + 0.5);
    uint n = v >= 100u ? 3u : v >= 10u ? 2u : 1u;
    ivec2 cell = ivec2(floor((q - vec2(cs, cs)) / cs));
    vec3 o = mix(c, vec3(0.0), 0.6);
    if (cell.y < 0 || cell.y > 6 || cell.x < 0) return o;
    uint k = uint(cell.x) / 6u, x = uint(cell.x) % 6u;
    if (k >= n || x > 4u) return o;
    uint d = n - 1u - k, w = v;
    for (uint i = 0u; i < d; i++) w /= 10u;
    w %= 10u;
    bool on = ((kDigit[w * 7u + uint(cell.y)] >> (4u - x)) & 1u) != 0u;
    return on ? vec3(1.0) : o;
}

void main() {
    vec2 up = mat2(p.rot.xy, p.rot.zw) * uv + p.off.xy;
    float px = max(fwidth(up.y), 1e-5);  // one screen pixel in target heights (taken here: uniform control flow)
    vec2 b = (up - p.box.xy) / p.box.zw;
    vec3 c = vec3(0.0);
    if (all(greaterThanEqual(b, vec2(0.0))) && all(lessThanEqual(b, vec2(1.0))))
        c = texture(src, p.crop.xy + b * p.crop.zw).rgb;
    int n = int(p.off.z);
    for (int i = 0; i < n; i++) {
        vec4 s = ov.shape[i];
        float rest = mod(s.w, 512.0);
        float code = floor(rest * 0.5 + 0.001);
        float a = rest - 2.0 * code;
        vec2 q = vec2((up.x - s.x) * p.off.w, up.y - s.y);
        float d = length(q);
        if (d >= s.z + px) continue;  // cull: everything below lies inside the circle
        float disc = clamp((s.z - d) / px + 0.5, 0.0, 1.0);
        float rim_w = max(1.5 * px, s.z * 0.045);
        float rim = clamp((rim_w * 0.5 - abs(d - s.z + rim_w * 0.5)) / px + 0.5, 0.0, 1.0);
        bool button = code > 0.5;
        bool pressed = a > 0.35;
        float fill = button ? (pressed ? 0.30 : 0.10) : a * 0.6;
        float edge = button ? (pressed ? 0.75 : 0.40) : min(0.8, a * 2.2);
        c = mix(c, vec3(1.0), fill * disc);
        c = mix(c, vec3(1.0), edge * rim);
        if (button) {
            uint c1 = uint(code) & 15u, c2 = uint(code) >> 4;
            float h = s.z * (c2 == 0u ? 0.38 : 0.28);  // half the letter's height
            vec2 g = q / h;
            float gd = c2 == 0u ? glyph(c1, g)
                                : min(glyph(c1, g + vec2(0.68, 0.0)), glyph(c2, g - vec2(0.68, 0.0)));
            float stroke = 0.16, gpx = px / h;
            float body = clamp((stroke - gd) / gpx + 0.5, 0.0, 1.0);
            float halo = clamp((stroke + 0.14 - gd) / gpx + 0.5, 0.0, 1.0);  // a soft dark edge: readable on snow
            c = mix(c, vec3(0.0), 0.25 * halo * (1.0 - body));
            c = mix(c, vec3(1.0), (pressed ? 1.0 : 0.85) * body);
        }
    }
    color = vec4(fps_counter(up, c), 1.0);
}
