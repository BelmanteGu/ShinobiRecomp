// Ultra-wide: Shinobi: Art of Vengeance (update v262144) at an aspect wider than 16:9 (docs/ULTRAWIDE.md). The design is the one of the
// Castlevania port (reference: games/castlevania-full/display_size.cpp, docs/castlevania/studies/widescreen-1510.md):
// the Unity-Switch player never asks the system for the display size (nn::oe / nn::vi are not called), so every
// place that says 1920x1080 is answered here, found in this build's main by code shape:
//
//   1. the size table main+0xEECE30(int* w, int* h) (1280x720 / 1920x1080 from immediates, direct bl from the device
//      constructor main+0xEE9830 at +0xEEBB70): needs main regenerated with NX_HOOKS/--hook-wrap 0xeece30; the hook
//      at the end of this file maps its answer when that was done, otherwise pieces 2-4 carry the size;
//   2. the window textures and their depth: Unity's window setup calls nvnTextureBuilderSetSize2D(b, 0x780, 0x438)
//      from immediates (return addresses main+0xEED288 colour, +0xEED314 depth, +0xEED4AC the colour of the rebuild
//      path); only those three calls are rewritten (by return address), so no other 1920x1080 texture or render
//      target is touched;
//   3. the backbuffer RenderSurface: device vtable slot +0x410 (main+0xDA60D4, in the three device vtables
//      0x4EC0A68 / 0x4EC42E8 / 0x4EC58E0), called from the device constructor at main+0xEEBBC4 with 0x780 x 0x438
//      (return address main+0xEEBBC8); its function-table entry is wrapped and only that call is changed;
//   4. the size getters of the screen object (vtable +0xB0 / +0xB8 = main+0xE58DFC / +0xE58E04, they read object+0xC0
//      / +0xC4): Screen.SetResolution (main+0xE58C44 region) clamps what it stores to 1920x1080 (cmp w21, #0x780)
//      and the resize check takes the getters' answers as the backbuffer size and the window crop. Function-table
//      entries wrapped.
//
// Every 16:9 size the game names is mapped: 1920x1080 -> W x H, other 16:9 sizes (1280x720 handheld) scaled by the
// same factors (W/1920, H/1080), or, with NX_RENDER_HEIGHT, all of them to the one target; other shapes are left alone.
//
// NX_DISPLAY_RES (PC: the variable; Android: display_res= in config.txt, the variable wins):
//   <w>x<h>  that size (e.g. 2340x1080 for a Galaxy S23, 2520x1080 for 21:9);
//   auto     1080 high, as wide as the screen's aspect (Android: the display; PC: the window, NX_RESOLUTION) between
//            16:9 and 32:9; a 16:9 or narrower screen keeps 1920x1080;
//   off      nothing changes (16:9, the Switch picture).
// Default: auto on Android, off on PC.
//
// NX_RENDER_HEIGHT (Android: render_height= in config.txt, the launcher's resolution): the target's height in lines,
// 144..2160, the width following the aspect above (off: 16:9). With it set, every 16:9 size the game names (1920x1080
// docked, 1280x720 handheld) becomes that one target. From the Castlevania port, where 360 gave 30 fps on a Galaxy A32.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>

#include <nx/runtime.h>

#include "platform.h"

namespace nx {
bool shinobi_size_table_wrapped();  // below
namespace nvn {
uint64_t real_proc(CPU& c, const char* name);  // runtime/src/nvn/nvn_trace.cpp
uint64_t guest_call(CPU& c, uint64_t fn, std::initializer_list<uint64_t> args);  // registers restored after
}

namespace {

constexpr uint64_t kSizeTable = 0xEECE30;
constexpr uint64_t kSurfaceCreate = 0xDA60D4, kSurfaceLr = 0xEEBBC8;
constexpr uint64_t kGetWidth = 0xE58DFC, kGetHeight = 0xE58E04, kFieldW = 0xc0, kFieldH = 0xc4;
constexpr uint64_t kWindowTextureLr[] = {0xEED288, 0xEED314, 0xEED4AC};

struct Target {
    bool on = false;
    bool fixed = false;  // NX_RENDER_HEIGHT: every 16:9 size to w x h (else scaled from 1920x1080)
    uint32_t w = 1920, h = 1080;
};

uint64_t g_main = 0;
Fn g_surface_orig = nullptr, g_get_w_orig = nullptr, g_get_h_orig = nullptr;

uint32_t even(double v) { return uint32_t(std::lround(v / 2) * 2); }

// The value from the variable, else the Android config key.
std::string requested() {
    if (const char* e = std::getenv("NX_DISPLAY_RES")) return e;
    std::string s = plat::setting("display_res");
    if (!s.empty()) return s;
#if defined(__ANDROID__)
    return "auto";
#else
    return "off";
#endif
}

// NX_RENDER_HEIGHT / render_height (0: unset or not understood).
uint32_t render_height() {
    std::string v;
    if (const char* e = std::getenv("NX_RENDER_HEIGHT")) v = e;
    else v = plat::setting("render_height");
    if (v.empty()) return 0;
    unsigned h = 0;
    if (std::sscanf(v.c_str(), "%u", &h) != 1 || h < 144 || h > 2160) {
        log("display size: render_height '%s' not in 144..2160, ignored", v.c_str());
        return 0;
    }
    return h & ~1u;
}

// The aspect of what the picture is shown on (0 when unknown).
double screen_aspect() {
    uint32_t w = 0, h = 0;
#if defined(__ANDROID__)
    plat::screen_size(w, h);
#else
    plat::window_size(w, h);  // 0x0 before the window exists
    if (!w || !h) {
        std::string r = plat::setting("resolution");  // the size the window is created at
        unsigned a = 0, b = 0;
        if (!r.empty() && std::sscanf(r.c_str(), "%ux%u", &a, &b) == 2) w = a, h = b;
    }
#endif
    return w && h ? double(w) / double(h) : 0;
}

// Resolved at the first hook call (on Android the window may not exist at after_init).
const Target& target() {
    static const Target t = [] {
        Target r;
        std::string v = requested();
        const uint32_t rh = render_height();
        unsigned w = 0, h = 0;
        double aspect = 16.0 / 9;
        uint32_t height = rh ? rh : 1080;
        bool asked = rh != 0;
        if (v == "auto") {
            double a = screen_aspect();
            if (a > 16.0 / 9 + 0.01) aspect = std::min(a, 32.0 / 9), asked = true;
            log("display size: auto, screen aspect %.4f", a);
        } else if (std::sscanf(v.c_str(), "%ux%u", &w, &h) == 2 && w >= 320 && h >= 240 && w <= 8192 && h <= 4320) {
            aspect = double(w) / h;
            if (!rh) height = h;
            asked = true;
            if (aspect < 16.0 / 9 - 0.01)
                log("display size: %ux%u is narrower than 16:9; the game frames for 16:9 (Hor+ untested below it)", w, h);
        } else if (v != "off" && v != "0" && !v.empty()) {
            log("display size: NX_DISPLAY_RES=%s not understood (<w>x<h>, auto, off): 16:9", v.c_str());
        }
        if (asked) {
            r.on = true, r.fixed = rh != 0, r.h = height & ~1u, r.w = even(height * aspect);
            if (w && h && !rh) r.w = w & ~1u;  // an exact size as given
            if (!r.fixed && r.w == 1920 && r.h == 1080) r.on = false;
        }
        log("display size: target %ux%u (%s, height %s)%s", r.w, r.h, v.c_str(),
            rh ? "render_height" : "default", r.on ? "" : ": off, the game's own sizes");
        return r;
    }();
    return t;
}

// A 16:9 size the game named, mapped to the target; anything else unchanged.
bool map_size(uint32_t& w, uint32_t& h) {
    const Target& t = target();
    if (!t.on || !w || !h || uint64_t(w) * 9 != uint64_t(h) * 16) return false;
    uint32_t nw = t.fixed ? t.w : even(double(w) * t.w / 1920), nh = t.fixed ? t.h : even(double(h) * t.h / 1080);
    if (nw == w && nh == h) return false;
    w = nw, h = nh;
    return true;
}

bool limited_log(std::atomic<int>& n, int max = 8) { return n.fetch_add(1) < max; }

// 3. RenderSurface* CreateRenderSurface(device, x1, w2 = width, w3 = height, ...) (device vtable +0x410).
void surface_create(CPU& c) {
    if (c.x[30] == g_main + kSurfaceLr && uint32_t(c.x[2]) == 0x780 && uint32_t(c.x[3]) == 0x438) {
        uint32_t w = 0x780, h = 0x438;
        if (map_size(w, h)) {
            log("display size: backbuffer RenderSurface 1920x1080 -> %ux%u", w, h);
            c.x[2] = w, c.x[3] = h;
        }
    }
    g_surface_orig(c);
}

// 4. int GetWidth(screen) / int GetHeight(screen): object+0xc0 / +0xc4, mapped as a pair.
void size_getter(CPU& c, Fn orig, bool width) {
    static std::atomic<int> logged{0};
    const uint64_t obj = c.x[0];
    orig(c);
    if (obj < 0x100000000ull) return;
    uint32_t w = ld<uint32_t>(obj + kFieldW), h = ld<uint32_t>(obj + kFieldH);
    uint32_t answered = uint32_t(c.x[0]);
    if (answered != (width ? w : h) || !map_size(w, h)) return;
    uint32_t v = width ? w : h;
    if (limited_log(logged))
        log("display size: object+0x%s (%s) answered %u, replaced by %u", width ? "b0" : "b8", width ? "width" : "height",
            answered, v);
    c.x[0] = v;
}
void get_width(CPU& c) { size_getter(c, g_get_w_orig, true); }
void get_height(CPU& c) { size_getter(c, g_get_h_orig, false); }

// 2. void nvnTextureBuilderSetSize2D(NVNtextureBuilder*, int w, int h): the window textures only.
void texture_builder_set_size_2d(CPU& c) {
    static std::atomic<int> rewritten{0}, others{0};
    static const char* dbg = std::getenv("NX_TRACE_SIZE2D");  // debugging: <w>x<h> logs who asks for that size
    static unsigned dw = 0, dh = 0;
    static std::atomic<int> dn{0};
    if (dbg && !dw) std::sscanf(dbg, "%ux%u", &dw, &dh);
    if (dbg && uint32_t(c.x[1]) == dw && uint32_t(c.x[2]) == dh && dn++ < 12)
        log("display size: texture builder %ux%u from lr %s", dw, dh, describe(c.x[30]).c_str());
    static const uint64_t real = nvn::real_proc(c, "nvnTextureBuilderSetSize2D");
    if (uint32_t(c.x[1]) == 1920 && uint32_t(c.x[2]) == 1080 && target().on) {
        bool window = false;
        for (uint64_t lr : kWindowTextureLr) window |= g_main && c.x[30] == g_main + lr;
        uint32_t w = 1920, h = 1080;
        if (window && map_size(w, h)) {
            if (limited_log(rewritten))
                log("display size: texture builder %llx 1920x1080 -> %ux%u", (unsigned long long)c.x[0], w, h);
            c.x[1] = w, c.x[2] = h;
        } else if (!window && limited_log(others, 4)) {
            log("display size: texture builder %llx 1920x1080 left alone (lr %s, not a window texture)",
                (unsigned long long)c.x[0], describe(c.x[30]).c_str());
        }
    }
    if (!real) fatal("display size: the SDK driver has no nvnTextureBuilderSetSize2D");
    nvn::guest_call(c, real, {c.x[0], c.x[1], c.x[2]});
}

// Wraps main's function-table entry `off` (true when done).
bool wrap(const LoadedModule* m, uint64_t off, Fn with, Fn& orig, const char* what) {
    Fn& slot = m->table[off / 4];
    if (!slot) {
        log("display size: %s main+0x%llx not in the function table; not wrapped", what, (unsigned long long)off);
        return false;
    }
    orig = hook_original(m, off);
    slot = with;
    return true;
}

// Hor+ (the camera at a wider aspect shows more to the sides, the same height as at 16:9).
// CameraManager.ApplyParametersToCamera(CameraParameters param) (main+0x22D2A90, v262144; param by reference in x1,
// FieldOfView at +0x18) takes the field of view as HORIZONTAL and sets Camera.fieldOfView to
// HorizontalToVerticalFieldOfView(fov, camera.aspect): at the phone's 2.15:1 the vertical view shrinks against 16:9,
// so the scene is framed tighter than the art was laid out for (Vert-), and layers authored for the 16:9 framing (the
// ground fog of the snowy village) show their hard edges. The horizontal FOV is widened here so that the vertical one
// comes out as at 16:9: tan(h'/2) = tan(h/2) * aspect / (16/9). NX_UW_HORPLUS=0: the game's own Vert-.
constexpr uint64_t kApplyCamera = 0x22D2A90;
Fn g_apply_camera_orig = nullptr;

void apply_camera(CPU& c) {
    const Target& t = target();
    uint64_t param = c.x[1];
    if (t.on && param && t.h) {
        double aspect = double(t.w) / double(t.h);
        float h = ld<float>(param + 0x18);
        if (h > 1.f && h < 170.f && aspect > 16.0 / 9 + 0.01) {
            constexpr double kRad = 3.14159265358979323846 / 180.0;
            double wide = 2.0 * std::atan(std::tan(h * kRad / 2) * aspect / (16.0 / 9)) / kRad;
            st<float>(param + 0x18, float(wide));
            static std::atomic<int> n{0};
            if (limited_log(n, 3)) log("display size: camera fov %.2f -> %.2f horizontal (Hor+ at %.3f:1)", h, wide, aspect);
        }
    }
    g_apply_camera_orig(c);
}

}  // namespace

NX_HLE("nvnTextureBuilderSetSize2D", texture_builder_set_size_2d);

// From game::after_init: the function table exists by then. The size is resolved at the first hook call.
void shinobi_display_size_install() {
    const LoadedModule* m = module_at(find_symbol("nnMain"));
    if (!m || !m->table) {
        log("display size: main table not found, nothing hooked");
        return;
    }
    g_main = m->base;
    std::string v = requested();
    if (v == "off" || v == "0" || v.empty()) {
        log("display size: off (16:9; NX_DISPLAY_RES=<w>x<h> or auto for another aspect)");
        return;
    }
    bool s = wrap(m, kSurfaceCreate, surface_create, g_surface_orig, "RenderSurface (device vtable +0x410)");
    bool gw = wrap(m, kGetWidth, get_width, g_get_w_orig, "width getter (vtable +0xb0)");
    bool gh = wrap(m, kGetHeight, get_height, g_get_h_orig, "height getter (vtable +0xb8)");
    if (gw != gh) log("display size: only one size getter wrapped: width and height may disagree");
    if (!(std::getenv("NX_UW_HORPLUS") && std::getenv("NX_UW_HORPLUS")[0] == '0') &&
        wrap(m, kApplyCamera, apply_camera, g_apply_camera_orig, "CameraManager.ApplyParametersToCamera"))
        log("display size: Hor+ camera (CameraManager.ApplyParametersToCamera main+0x%llx wrapped)", (unsigned long long)kApplyCamera);
    log("display size: NX_DISPLAY_RES %s: size table (main+0x%llX) %s, window texture size hooked; RenderSurface "
        "main+0x%llx %s; size getters main+0x%llx / main+0x%llx %s",
        v.c_str(), (unsigned long long)kSizeTable,
        shinobi_size_table_wrapped() ? "hooked" : "NOT hooked (main not regenerated with --hook-wrap 0xeece30)",
        (unsigned long long)kSurfaceCreate, s ? "wrapped" : "NOT wrapped", (unsigned long long)kGetWidth,
        (unsigned long long)kGetHeight, gw ? "wrapped" : "NOT wrapped");
}

}  // namespace nx

// 1. The size table is called with direct bl only: it needs main regenerated with --hook-wrap 0xeece30 (tools/
// shinobi_setup.sh gen does). Elsewhere than ELF (macOS) the generated main_00EECE30_orig must exist (a strong
// reference: regenerate first). On ELF the reference is weak, so a main generated without the wrap still links and
// pieces 2-4 carry the size: the getters map what the startup resolution list (from the table) stored, and the
// resize check rewrites the backbuffer size and the crop from them.
#if defined(__ELF__)
void main_00EECE30_orig(nx::CPU& c) __attribute__((weak));
namespace nx {
bool shinobi_size_table_wrapped() { return &main_00EECE30_orig != nullptr; }
}
#else
void main_00EECE30_orig(nx::CPU& c);
namespace nx {
bool shinobi_size_table_wrapped() { return true; }
}
#endif

// void SizeTable(int* w, int* h): the original writes 1280x720 or 1920x1080.
void nx_hook_main_00EECE30(nx::CPU& c) {
    const uint64_t pw = c.x[0], ph = c.x[1];
    main_00EECE30_orig(c);
    if (pw < 0x100000000ull || ph < 0x100000000ull || !nx::g_main) return;
    uint32_t w = nx::ld<uint32_t>(pw), h = nx::ld<uint32_t>(ph);
    uint32_t ow = w, oh = h;
    if (!nx::map_size(w, h)) return;
    static std::atomic<int> logged{0};
    if (nx::limited_log(logged)) nx::log("display size: size table %ux%u -> %ux%u", ow, oh, w, h);
    nx::st<uint32_t>(pw, w);
    nx::st<uint32_t>(ph, h);
}
