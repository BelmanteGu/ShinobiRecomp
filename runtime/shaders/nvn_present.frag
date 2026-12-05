#version 450
// The NVN present pass (runtime/src/nvn/nvn_present.cpp embeds this compiled: glslc -O --target-env=vulkan1.0, tools/embed_present_frag.sh).
// Host pixel -> the picture: `rot` turns host uv into upright uv (the swapchain's preTransform undone), `box` is where
// the picture sits in the upright target (uv, fit with bars), `crop` the part of the texture shown. Alpha is 1.
// Over it, the touch controls: `n` circles (x, y, radius in target heights, opacity + 2 * label) in upright uv. The
// label is up to two characters of the 5x7 font below (1 A, 2 B, 3 X, 4 Y, 5 L, 6 R, 7 Z, 8 +, 9 -): code = c1 + 16 * c2.
// A circle with a label is a button (opacity above 0.35: pressed); without one it is a part of the stick: its opacity
// says which (0.14 base, 0.45 thumb under the finger, 0.08 or 0.10 the hint of where the stick goes).
// A word code (512 * id) rides in the opacity too: a small word to the left of the button says what it does.
// Look: translucent red circles, white letters.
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

const uint kLet[182] = uint[182](
    14u,17u,17u,31u,17u,17u,17u,  // A
    0u,0u,0u,0u,0u,0u,0u,  // B
    14u,17u,16u,16u,16u,17u,14u,  // C
    0u,0u,0u,0u,0u,0u,0u,  // D
    31u,16u,16u,30u,16u,16u,31u,  // E
    31u,16u,16u,30u,16u,16u,16u,  // F
    0u,0u,0u,0u,0u,0u,0u,  // G
    0u,0u,0u,0u,0u,0u,0u,  // H
    14u,4u,4u,4u,4u,4u,14u,  // I
    0u,0u,0u,0u,0u,0u,0u,  // J
    17u,18u,20u,24u,20u,18u,17u,  // K
    16u,16u,16u,16u,16u,16u,31u,  // L
    0u,0u,0u,0u,0u,0u,0u,  // M
    17u,25u,21u,19u,17u,17u,17u,  // N
    14u,17u,17u,17u,17u,17u,14u,  // O
    30u,17u,17u,30u,16u,16u,16u,  // P
    0u,0u,0u,0u,0u,0u,0u,  // Q
    30u,17u,17u,30u,20u,18u,17u,  // R
    0u,0u,0u,0u,0u,0u,0u,  // S
    31u,4u,4u,4u,4u,4u,4u,  // T
    17u,17u,17u,17u,17u,17u,14u,  // U
    0u,0u,0u,0u,0u,0u,0u,  // V
    0u,0u,0u,0u,0u,0u,0u,  // W
    0u,0u,0u,0u,0u,0u,0u,  // X
    0u,0u,0u,0u,0u,0u,0u,  // Y
    0u,0u,0u,0u,0u,0u,0u);  // Z
// Words under the buttons (1 FRACO: weak attack, 2 FORTE: strong attack, 3 PULAR, 4 KUNAI, 5 ROLAR), letters 1..26, 8 per word.
const uint kWord[64] = uint[64](0u,0u,0u,0u,0u,0u,0u,0u,6u,18u,1u,3u,15u,0u,0u,0u,6u,15u,18u,20u,5u,0u,0u,0u,16u,21u,12u,1u,18u,0u,0u,0u,11u,21u,14u,1u,9u,0u,0u,0u,18u,15u,12u,1u,18u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u,0u);

bool letter_pixel(uint l, ivec2 cell) {
    if (l == 0u || cell.x < 0 || cell.x > 4 || cell.y < 0 || cell.y > 6) return false;
    return ((kLet[(l - 1u) * 7u + uint(cell.y)] >> uint(4 - cell.x)) & 1u) != 0u;
}

// The word is drawn right-aligned to x = ex, centred on y = ey (cells of cs target heights); true on a lit pixel.
bool word_pixel(uint word, vec2 q, float ex, float ey, float cs) {
    uint n = 0u;
    while (n < 8u && kWord[word * 8u + n] != 0u) n++;
    if (n == 0u) return false;
    vec2 t = vec2(q.x - (ex - (float(n) * 6.0 - 1.0) * cs), q.y - (ey - 3.5 * cs)) / cs;
    ivec2 cell = ivec2(floor(t));
    if (cell.x < 0 || cell.y < 0 || cell.y > 6) return false;
    uint k = uint(cell.x) / 6u;
    if (k >= n) return false;
    return letter_pixel(kWord[word * 8u + k], ivec2(cell.x - int(k) * 6, cell.y));
}

const vec3 RED = vec3(0.93, 0.13, 0.12);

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
    vec2 b = (up - p.box.xy) / p.box.zw;
    vec3 c = vec3(0.0);
    if (all(greaterThanEqual(b, vec2(0.0))) && all(lessThanEqual(b, vec2(1.0))))
        c = texture(src, p.crop.xy + b * p.crop.zw).rgb;
    int n = int(p.off.z);
    for (int i = 0; i < n; i++) {
        vec4 s = ov.shape[i];
        float word = floor(s.w / 512.0);
        float rest = s.w - 512.0 * word;
        float code = floor(rest * 0.5 + 0.001);
        float a = rest - 2.0 * code;
        vec2 q = vec2((up.x - s.x) * p.off.w, up.y - s.y);
        float d = length(q);
        // Cull first: only a pixel near the circle or its word does the font work below. Without this every pixel of
        // the screen ran both word lookups for every circle (loops over constant arrays: local memory on Mali), and the
        // Mali-G52 of a Galaxy A32 spent ~65 ms of each frame in this pass.
        const float wcs = 0.0036;
        float wex = -(s.z + 0.012);
        bool near_word = word > 0.5 && q.x <= wex + wcs && q.x >= wex - 49.0 * wcs && abs(q.y) <= 5.0 * wcs;
        if (d >= s.z + 0.005 && !near_word) continue;
        if (d < s.z)
            c = mix(c, RED, min(1.0, a * 1.5));
        else if (d < s.z + 0.005)
            c = mix(c, RED, min(1.0, a * 3.0));
        if (code > 0.5 && d < s.z) {
            uint c1 = uint(code) & 15u, c2 = uint(code) >> 4;
            uint chars = c2 == 0u ? 1u : 2u;
            float cs = s.z * (chars == 1u ? 0.26 : 0.15);  // one font pixel: one character fills the circle, two fit in it
            float width = (float(chars) * 6.0 - 1.0) * cs;
            vec2 t = vec2(q.x + width * 0.5, q.y + 3.5 * cs) / cs;
            ivec2 cell = ivec2(floor(t));
            bool on = false;
            if (cell.x >= 0 && cell.x < 5) on = glyph_pixel(c1, cell);
            else if (chars == 2u && cell.x >= 6 && cell.x < 11) on = glyph_pixel(c2, ivec2(cell.x - 6, cell.y));
            if (on) c = vec3(1.0);
        }
        if (word > 0.5) {
            float cs = 0.0036;  // small: 7 cells are about 2.5% of the screen height
            float ex = -(s.z + 0.012) * 1.0;                          // right edge of the word, left of the circle (x in heights)
            vec2 w = q;
            bool on = word_pixel(uint(word), w, ex, 0.0, cs);
            bool shadow = word_pixel(uint(word), w - vec2(cs, cs), ex, 0.0, cs);
            if (on) c = vec3(1.0);
            else if (shadow) c = mix(c, vec3(0.0), 0.8);
        }
    }
    color = vec4(fps_counter(up, c), 1.0);
}
