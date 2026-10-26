// nn::vi (display/layers) and nv:: (graphics driver setup) at the API level. The layer is the platform's window
// (Win32 window / Android surface); its handle is the "native window" the game hands to vkCreateViSurfaceNN, which
// the Vulkan bridge turns into the platform's surface.
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>

#include <nx/game.h>
#include <nx/runtime.h>

#include "kernel.h"
#include "platform.h"

namespace nx {

// NX_TARGET_FPS=<hz> (30..360; Castlevania only, unset or 0: off): the display the game sees refreshes at that rate
// instead of the Switch's 60 Hz. The vsync event below, the present pacing (nvn_queue.cpp pace_present: one present
// interval = one period, the game's interval 2 clamped to 1), the ADPF target (perf_hint.cpp) and on Android the
// window's frame rate (platform_android.cpp) follow it, and the game's own Application.targetFrameRate requests
// (30 in every room) are answered "unlimited" (games/castlevania*/frame_rate.cpp). Unity measures Time.deltaTime from
// the vsync timestamps in seconds, the game simulates at a fixed 1/30 s step and interpolates: speed stays right
// (docs/castlevania/studies/fps-unlock-1510.md). Other games count vsyncs (Wonder's sead): never for them.
// Declared where used (nvn_queue.cpp, perf_hint.cpp, platform_android.cpp, the game folders).
int target_fps() {
    static const int fps = [] {
        const char* e = std::getenv("NX_TARGET_FPS");
        int v = e ? std::atoi(e) : 0;
        if (v <= 0) return 0;
        if (!game::is_unity()) {
            log("vi: NX_TARGET_FPS=%d ignored: this game counts vsyncs (Castlevania only)", v);
            return 0;
        }
        v = v < 30 ? 30 : v > 360 ? 360 : v;
        log("vi: display at %d Hz (NX_TARGET_FPS): vsync event, present pacing and the game's frame rate target", v);
        return v;
    }();
    return fps;
}

// One vsync period in ns: 1/60 s, or 1/NX_TARGET_FPS.
uint64_t display_period_ns() {
    static const uint64_t ns = target_fps() > 0 ? (1'000'000'000ull + uint64_t(target_fps()) / 2) / uint64_t(target_fps())
                                                : 16'666'667ull;
    return ns;
}

namespace {

constexpr uint64_t kFakeDisplay = kKernelBase - 0x1000;  // opaque pointers, never dereferenced by the game
constexpr uint64_t kFakeLayer = kKernelBase - 0x2000;

void ok(CPU& c) { c.x[0] = 0; }

void OpenDefaultDisplay(CPU& c) {
    st<uint64_t>(c.x[0], kFakeDisplay);
    c.x[0] = 0;
}

void CreateLayer(CPU& c) {
    void* w = plat::create_window();
    log("vi: layer created -> native window %p", w);
    plat::release_window(w);
    st<uint64_t>(c.x[0], kFakeLayer);
    c.x[0] = 0;
}

void GetNativeWindow(CPU& c) {  // (void** out, Layer*)
    st<uint64_t>(c.x[0], uint64_t(plat::create_window()));
    c.x[0] = 0;
}

void nv_noop(CPU&) {}

// The display's vsync: a kernel event a host thread signals every 1/60 s (NX_TARGET_FPS: 1/<hz>). The game gets it as
// an nn::os SystemEvent (AttachSystemEvent with our read/write handles, auto clear: each wait consumes one vsync).
// Castlevania's Unity player waits on it in a thread of its own (main+0xd35040) that stamps each vsync's time; the
// frame loop waits for a stamp newer than the last frame's (GfxDevice vtable +0x6a8, main+0xd4d890) and feeds it to
// TimeManager (main+0x86217c), so deltaTime is the real time between those stamps.
std::shared_ptr<EventState> g_vsync = std::make_shared<EventState>();

void vsync_thread() {
    plat::set_thread_name("vsync");
    const uint64_t period = display_period_ns();
    uint64_t next = plat::monotonic_ns();
    for (;;) {
        next += period;
        int64_t wait = int64_t(next - plat::monotonic_ns());
        if (wait > 0) plat::sleep_ns(wait);
        g_vsync->signaled = true;
        notify_all();
    }
}

void GetDisplayVsyncEvent(CPU& c) {  // (os::SystemEventType*, Display*)
    auto r = std::make_shared<KEvent>(), w = std::make_shared<KEvent>();
    r->state = w->state = g_vsync;
    uint32_t hr = handle_add(r), hw = handle_add(w);
    uint64_t attach = find_symbol("_ZN2nn2os17AttachSystemEventEPNS0_15SystemEventTypeEjbjbNS0_14EventClearModeE");
    uint64_t saved[8];
    for (int k = 0; k < 8; k++) saved[k] = c.x[k];
    c.x[1] = hr, c.x[2] = 1, c.x[3] = hw, c.x[4] = 1, c.x[5] = 1;  // x0: the SystemEventType; 1: AutoClear
    call(c, attach);
    for (int k = 0; k < 8; k++) c.x[k] = saved[k];
    static std::once_flag once;
    std::call_once(once, [] { std::thread(vsync_thread).detach(); });
    c.x[0] = 0;
}

}  // namespace

NX_HLE("_ZN2nn2vi10InitializeEv", ok);
// (Layer*, ScalingMode): Odyssey's sead::GameFramework sets it; the layer is our opaque pointer, and the window is
// scaled by the platform's own present, so there is nothing to do.
NX_HLE("_ZN2nn2vi19SetLayerScalingModeEPNS0_5LayerENS0_11ScalingModeE", ok);
NX_HLE("_ZN2nn2vi18OpenDefaultDisplayEPPNS0_7DisplayE", OpenDefaultDisplay);
NX_HLE("_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayE", CreateLayer);
NX_HLE("_ZN2nn2vi15GetNativeWindowEPPvPNS0_5LayerE", GetNativeWindow);
NX_HLE("_ZN2nn2vi20GetDisplayVsyncEventEPNS_2os15SystemEventTypeEPNS0_7DisplayE", GetDisplayVsyncEvent);
NX_HLE("_ZN2nv20SetGraphicsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", nv_noop);
NX_HLE("_ZN2nv28SetGraphicsDevtoolsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", nv_noop);
NX_HLE("_ZN2nv18InitializeGraphicsEPvm", nv_noop);

}  // namespace nx
