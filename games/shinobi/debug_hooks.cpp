// Debug aid: logs the guest's getenv() calls (which names Unity/Boehm ask for, and whether setenv reached them).
// NX_TRACE_GETENV=1 turns it on; otherwise the SDK's getenv runs untouched.
#include <cstdlib>

#include <nx/runtime.h>

namespace nx {
namespace {

void getenv_hle(CPU& c) {
    static const bool on = std::getenv("NX_TRACE_GETENV") != nullptr;
    const char* name = reinterpret_cast<const char*>(c.x[0]);
    uint64_t lr = c.x[30];
    static const uint64_t real = find_symbol("getenv");
    call(c, real);
    if (on && name) log("getenv(%s) -> %llx from %s", name, (unsigned long long)c.x[0], describe(lr).c_str());
}

}  // namespace

NX_HLE("getenv", getenv_hle);

}  // namespace nx

// nn::os::WaitSystemEvent on an event that was finalized already (state byte 0) returns at once instead of aborting.
// Unity's audio thread (main+0x5c45b0) can reach its first wait after FMOD's worker closed the output and finalized
// the event; on the console the window is tiny, here thread start-up timing widens it. NX_TRACE_WAITEV=1 logs waits.
namespace nx {
namespace {

void wait_system_event_hle(CPU& c) {
    static const bool on = std::getenv("NX_TRACE_WAITEV") != nullptr;
    uint64_t ev = c.x[0];
    uint8_t state = ld<uint8_t>(ev + 0x28);
    if (on)
        log("WaitSystemEvent(%llx) state %u from %s", (unsigned long long)ev, unsigned(state),
            describe(c.x[30]).c_str());
    if (state != 1 && state != 2) {
        static int logged = 0;
        if (logged++ < 5) log("WaitSystemEvent on a finalized event %llx: returning", (unsigned long long)ev);
        return;
    }
    static const uint64_t real = find_symbol("_ZN2nn2os15WaitSystemEventEPNS0_15SystemEventTypeE");
    call(c, real);
}

}  // namespace

NX_HLE("_ZN2nn2os15WaitSystemEventEPNS0_15SystemEventTypeE", wait_system_event_hle);

}  // namespace nx

// nnProfilerRecordHeartbeat: the SDK profiler's per-frame heartbeat (nnMain calls it every frame; no profiler here).
// Unlinked, every call logged a "missing import" line: one log write per frame.
namespace nx {
namespace {
void profiler_heartbeat(CPU&) {}
}  // namespace
NX_HLE("nnProfilerRecordHeartbeat", profiler_heartbeat);
}  // namespace nx
