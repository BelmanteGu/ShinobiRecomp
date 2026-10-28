// Drawn touch controls: the per-game button layout (touch_layout.cpp).
#pragma once

#include <cstddef>
#include <cstdint>

#include "platform.h"

namespace nx::plat {

struct TouchButton {
    float x, y, r;  // centre across the landscape screen (0..1), radius as a fraction of its height
    uint64_t button;
    uint8_t word = 0;   // a small word beside the button (shinobi: 1 FRACO, 2 FORTE, 3 PULAR, 4 KUNAI, 5 ROLAR), 0 none
    uint8_t label = 0;  // what the button shows: up to two characters, c1 + 16 * c2 (1 A, 2 B, 3 X, 4 Y, 5 L, 6 R, 7 Z, 8 +, 9 -)
};
constexpr uint8_t kLabA = 1, kLabB = 2, kLabX = 3, kLabY = 4, kLabL = 5, kLabR = 6, kLabZR = 7 + 16 * 6, kLabPlus = 8,
                  kLabMinus = 9;
// The game's layout (count 0: the game handles touch its own way).
const TouchButton* touch_buttons(size_t& count);
// The button under (x, y) (0..1 across the screen; aspect = width / height), or 0.
uint64_t touch_hit(float x, float y, float aspect);
// The button the stick holds while pushed nearly all the way sideways (|dx| > 0.85 of its travel), or 0. Only the fixed
// Wonder layout has one (Y: dash). A run-time layout (Castlevania, where Y is ATTACK) has none: full tilt there must stay
// plain movement (docs/castlevania/studies/touch-stick-1510.md).
uint64_t touch_stick_full_tilt();

// A layout set at run time (the Castlevania launcher's GameActivity.nativeSetLayout, the player's own positions and
// sizes) replaces the game's fixed one. kTouchMenu: the launcher's menu button, reported to Java, never to the game.
constexpr uint64_t kTouchMenu = 1ull << 24;
void touch_set_layout(const TouchButton* buttons, size_t count);
// The Java overlay draws the controls (nativeSetJavaControls): the present pass then draws none.
void touch_set_java_draws(bool on);
bool touch_java_draws();
// The state the Java overlay draws (GameActivity.nativeState): [0] touch controls active, [1] stick held,
// [2..3] stick origin, [4..5] thumb (0..1 across the screen), [6] stick travel (a fraction of the height), then 1/0 per
// layout button (pressed) in layout order. Returns the count written.
size_t touch_state(float* out, size_t max);

}  // namespace nx::plat
