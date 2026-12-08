// Scripted input for unattended runs: NX_INPUT_SCRIPT="<seconds>:<button>:<hold seconds>;..." presses buttons at
// fixed times after the first pad read, e.g. "70:A:0.2;74:A:0.2;80:RIGHT:5" (buttons: A B X Y L R ZL ZR PLUS MINUS
// LEFT RIGHT UP DOWN; the directions also push the left stick). Added on top of the real pad and keyboard.
//
// NX_INPUT_RECORD=1 (or a file path): what the player does is written in that same format, to
// <data root>/input_record.txt: every press of a button, and the stick past half way as a direction, from the first
// pad read. Played back through NX_INPUT_SCRIPT, a test run follows a real player's run instead of a blind script.
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "platform.h"

namespace nx::plat {

namespace {

struct Press {
    double at = 0, hold = 0;
    uint64_t bits = 0;
    int lx = 0, ly = 0;
};

std::vector<Press> parse(const char* s) {
    struct Name {
        const char* name;
        uint64_t bits;
        int lx, ly;
    };
    static const Name names[] = {
        {"A", kA, 0, 0},          {"B", kB, 0, 0},          {"X", kX, 0, 0},          {"Y", kY, 0, 0},
        {"L", kL, 0, 0},          {"R", kR, 0, 0},          {"ZL", kZL, 0, 0},        {"ZR", kZR, 0, 0},
        {"PLUS", kPlus, 0, 0},    {"MINUS", kMinus, 0, 0},  {"LEFT", kLeft, -kStickMax, 0},
        {"RIGHT", kRight, kStickMax, 0}, {"UP", kUp, 0, kStickMax}, {"DOWN", kDown, 0, -kStickMax},
    };
    std::vector<Press> v;
    std::string all = s;
    size_t pos = 0;
    while (pos < all.size()) {
        size_t end = all.find(';', pos);
        if (end == std::string::npos) end = all.size();
        std::string item = all.substr(pos, end - pos);
        pos = end + 1;
        size_t a = item.find(':'), b = item.find(':', a + 1);
        if (a == std::string::npos || b == std::string::npos) continue;
        Press p;
        p.at = std::atof(item.substr(0, a).c_str());
        p.hold = std::atof(item.substr(b + 1).c_str());
        std::string button = item.substr(a + 1, b - a - 1);
        for (const Name& n : names)
            if (button == n.name) p.bits = n.bits, p.lx = n.lx, p.ly = n.ly;
        if (p.bits) v.push_back(p);
    }
    return v;
}

// The recorder: per button, when it went down; a release writes "<down>:<name>:<held>;" (flushed at once, so a
// killed app keeps what was played).
void record(const PadState& p, double t) {
    static const char* names[] = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "PLUS", "MINUS", "LEFT", "RIGHT", "UP", "DOWN"};
    static const uint64_t bits[] = {kA, kB, kX, kY, kL, kR, kZL, kZR, kPlus, kMinus, kLeft, kRight, kUp, kDown};
    static double down[14];
    static bool init = false;
    static FILE* f = nullptr;
    if (!init) {
        init = true;
        for (double& d : down) d = -1;
        const char* e = std::getenv("NX_INPUT_RECORD");
        std::string path = e && std::strcmp(e, "1") != 0 ? std::string(e) : data_root() + "/input_record.txt";
        f = fopen_utf8(path, "w");
    }
    if (!f) return;
    constexpr int32_t half = kStickMax / 2;
    uint64_t now = p.buttons;
    if (p.lx < -half) now |= kLeft;
    if (p.lx > half) now |= kRight;
    if (p.ly > half) now |= kUp;
    if (p.ly < -half) now |= kDown;
    for (int k = 0; k < 14; k++) {
        bool held = now & bits[k];
        if (held && down[k] < 0) down[k] = t;
        if (!held && down[k] >= 0) {
            std::fprintf(f, "%.2f:%s:%.2f;", down[k], names[k], std::max(0.05, t - down[k]));
            std::fflush(f);
            down[k] = -1;
        }
    }
}

}  // namespace

// NX_LIVE=1 / step: buttons from a file while the game runs, for playing it from outside (adb on a phone, a script on
// the PC). <data root>/live_input holds "<id> <items>", the items as NX_INPUT_SCRIPT's with their times counted from
// when the file is read; a new id starts a new command (the file is overwritten, never deleted: on Android a file
// written by adb is the shell's). NX_LIVE=step: once a command's last item ends, the thread reading the pad waits
// for the next command (the game stands still while the player looks at the screen); <data root>/live_status says
// "paused <id>" or "running <id>".
void live_input(PadState& p) {
    static const char* env = std::getenv("NX_LIVE");
    if (!env || !env[0] || env[0] == '0') return;
    static const bool step = std::strcmp(env, "step") == 0;
    static const std::string path = data_root() + "/live_input", status = data_root() + "/live_status";
    static std::vector<Press> cur;
    static std::string last_id;
    static double base = 0, end = -1, next_check = 0;
    static const uint64_t t0 = monotonic_ns();
    auto now = [] { return double(monotonic_ns() - t0) / 1e9; };
    auto say = [&](const char* what) {
        if (FILE* f = fopen_utf8(status, "w")) {
            std::fprintf(f, "%s %s\n", what, last_id.c_str());
            std::fclose(f);
        }
    };
    auto load = [&]() -> bool {
        FILE* f = fopen_utf8(path, "rb");
        if (!f) return false;
        char buf[8192];
        size_t n = std::fread(buf, 1, sizeof buf - 1, f);
        std::fclose(f);
        buf[n] = 0;
        std::string all(buf);
        size_t sp = all.find_first_of(" \t");
        if (sp == std::string::npos) return false;
        std::string id = all.substr(0, sp);
        if (id == last_id) return false;
        last_id = id;
        std::string items = all.substr(sp + 1);
        while (!items.empty() && (items.back() == '\n' || items.back() == '\r' || items.back() == ' ')) items.pop_back();
        cur = parse(items.c_str());
        base = now();
        end = base;
        for (const Press& q : cur) end = std::max(end, base + q.at + q.hold);
        say("running");
        return true;
    };
    double t = now();
    if (t >= next_check) next_check = t + 0.05, load();
    if (step && end >= 0 && t > end + 0.05) {
        say("paused");
        while (!load()) sleep_ns(50'000'000);
        t = now();
    }
    for (const Press& q : cur)
        if (t >= base + q.at && t < base + q.at + q.hold) {
            p.buttons |= q.bits;
            if (q.lx) p.lx = q.lx;
            if (q.ly) p.ly = q.ly;
        }
}

void (*g_input_tick)() = nullptr;  // set_input_tick: debugging hooks run once per pad read (the game's thread)

void set_input_tick(void (*fn)()) { g_input_tick = fn; }

void input_script(PadState& p) {
    live_input(p);
    if (g_input_tick) g_input_tick();
    static const char* env = std::getenv("NX_INPUT_SCRIPT");
    static const bool recording = std::getenv("NX_INPUT_RECORD") != nullptr;
    if (!env && !recording) return;
    static const uint64_t start = monotonic_ns();
    double t = double(monotonic_ns() - start) / 1e9;
    if (recording) record(p, t);  // what the player did, before the script adds to it
    if (!env) return;
    static const std::vector<Press> script = parse(env);
    for (const Press& s : script)
        if (t >= s.at && t < s.at + s.hold) {
            p.buttons |= s.bits;
            if (s.lx) p.lx = s.lx;
            if (s.ly) p.ly = s.ly;
        }
}

}  // namespace nx::plat
