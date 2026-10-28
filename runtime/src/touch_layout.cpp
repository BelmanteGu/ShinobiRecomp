// Drawn touch controls (docs/nvn/ANDROID-PORT.md A4): a fixed layout of round buttons per game, hit-tested by
// platform_android_input.cpp and drawn by the NVN present pass (nvn_present.cpp) over the picture.
//
// Super Mario Bros. Wonder, landscape: A (jump, the big one) at the bottom right with B (jump), Y (dash, action) and
// X (action) around it; ZR (roll), R, L, + and - along the top. The left half is the stick (platform_android_input.cpp):
// it appears where the thumb lands, and pushed nearly all the way it also holds Y, so running needs no second thumb.
// Games without a layout here keep their own touch handling (Hades: zones around the thumb).
//
// Elsewhere touch_overlay() draws nothing, except with NX_OVERLAY_DEMO=1 (the buttons at rest), to check the look
// on the Mac with NX_PRESENT_TEST.
#include "touch_layout.h"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include <nx/game.h>

namespace nx::plat {

namespace {

// x, y: 0..1 across the landscape screen; r: a fraction of the screen height.
const TouchButton kWonder[] = {
    {0.905f, 0.74f, 0.105f, kA},     {0.775f, 0.86f, 0.085f, kB},    {0.775f, 0.60f, 0.085f, kY},
    {0.905f, 0.47f, 0.075f, kX},     {0.955f, 0.25f, 0.055f, kZR},   {0.955f, 0.07f, 0.045f, kR},
    {0.045f, 0.07f, 0.045f, kL},     {0.545f, 0.07f, 0.040f, kPlus}, {0.455f, 0.07f, 0.040f, kMinus},
};

// Shinobi: Art of Vengeance: Y (weak attack, the big one) and B (jump) at the bottom right, X (strong attack) and A (kunai) around
// them; ZR, R (roll), L, + and - along the top. Each button says what it does in a small word at its left (word column).
const TouchButton kShinobi[] = {
    {0.905f, 0.74f, 0.105f, kY, 1, kLabY},     {0.775f, 0.86f, 0.090f, kB, 3, kLabB},    {0.775f, 0.60f, 0.080f, kA, 4, kLabA},
    {0.905f, 0.47f, 0.075f, kX, 2, kLabX},     {0.955f, 0.25f, 0.055f, kZR, 0, kLabZR},  {0.955f, 0.07f, 0.045f, kR, 5, kLabR},
    {0.045f, 0.07f, 0.045f, kL, 0, kLabL},     {0.545f, 0.07f, 0.040f, kPlus, 0, kLabPlus}, {0.455f, 0.07f, 0.040f, kMinus, 0, kLabMinus},
};

constexpr size_t kCustomMax = 32;
TouchButton g_custom[kCustomMax];
std::atomic<size_t> g_custom_count{0};
std::atomic<bool> g_java_draws{false};

}  // namespace

void touch_set_layout(const TouchButton* buttons, size_t count) {
    count = count < kCustomMax ? count : kCustomMax;
    g_custom_count = 0;  // readers see no layout while it changes (a few microseconds, on resume only)
    for (size_t i = 0; i < count; i++) g_custom[i] = buttons[i];
    g_custom_count = count;
}
void touch_set_java_draws(bool on) { g_java_draws = on; }
bool touch_java_draws() { return g_java_draws; }

const TouchButton* touch_buttons(size_t& count) {
    if (size_t n = g_custom_count) {
        count = n;
        return g_custom;
    }
    static const bool wonder = std::strcmp(game::kInfo.id, "wonder") == 0;
    static const bool shinobi = std::strcmp(game::kInfo.id, "shinobi") == 0;
    if (shinobi) {
        count = sizeof kShinobi / sizeof kShinobi[0];
        return kShinobi;
    }
    count = wonder ? sizeof kWonder / sizeof kWonder[0] : 0;
    return wonder ? kWonder : nullptr;
}

uint64_t touch_stick_full_tilt() {
    if (g_custom_count) return 0;  // the player's own layout: the stick only moves
    static const bool wonder = std::strcmp(game::kInfo.id, "wonder") == 0;
    return wonder ? kY : 0;
}

uint64_t touch_hit(float x, float y, float aspect) {
    size_t n = 0;
    const TouchButton* b = touch_buttons(n);
    uint64_t best = 0;
    float best_d = 1e9f;
    for (size_t k = 0; k < n; k++) {
        float d = std::hypot((x - b[k].x) * aspect, y - b[k].y) / b[k].r;
        if (d < 1.35f && d < best_d) best = b[k].button, best_d = d;  // a little past the drawn edge still counts
    }
    return best;
}

#if !defined(__ANDROID__)
size_t touch_overlay(OverlayShape* out, size_t max) {
    static const bool demo = std::getenv("NX_OVERLAY_DEMO") != nullptr;
    if (!demo) return 0;
    size_t n = 0, k = 0;
    const TouchButton* b = touch_buttons(n);
    for (; k < n && k < max; k++) out[k] = {b[k].x, b[k].y, b[k].r, 0.22f + 2.f * b[k].label + 512.f * b[k].word};
    if (k < max) out[k++] = {0.15f, 0.72f, 0.12f, 0.10f};  // where the stick usually goes
    return k;
}
#endif

}  // namespace nx::plat
