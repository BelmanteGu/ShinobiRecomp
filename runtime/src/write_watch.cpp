// Write watches (docs/nvn/android-perf/PLAN.md R4): whether the CPU wrote a range since it was last asked, from page
// protection instead of hashing. A watched range is mapped read-only; the first write into one of its pages faults,
// the crash handler (platform_android.cpp, platform_mac.cpp) hands the address here first, and the page is made
// writable again with the range marked written, so the store retries and succeeds. write_watch_take re-protects the
// range and then reads the mark: a store before the re-protection found the mark already set (its page was writable
// only because a fault set it), one after it faults again.
//
// For Wonder's glyph cache (a 16 MB pitch-linear texture the CPU writes without a flush), which was hashed in full
// every 4th frame (~5 ms on a phone, a spike every 4 frames). Only for game code's stores: the kernel writing into a
// read-only page fails the syscall instead (EFAULT), so it is kept to textures, and dropped with them. POSIX only;
// elsewhere (and with NX_WRITE_WATCH=0) write_watch_add fails and callers hash as before.
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdint>
#include <cstdlib>

#include <nx/runtime.h>

#include "kernel.h"
#include "platform.h"

#if !defined(_WIN32)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace nx::plat {

#if !defined(_WIN32)
namespace {

struct Watch {
    std::atomic<uint64_t> addr{0};  // the caller's address (0: a free slot)
    std::atomic<uint64_t> begin{0}, end{0};  // the pages it covers
    std::atomic<bool> written{false};
};
constexpr int kWatches = 16;
Watch g_watches[kWatches];

uint64_t page_size() {
    static const uint64_t p = uint64_t(sysconf(_SC_PAGESIZE));
    return p;
}

bool enabled() {
    static const bool on = [] {
        const char* e = std::getenv("NX_WRITE_WATCH");
        return !(e && e[0] == '0');
    }();
    return on;
}

}  // namespace

bool write_watch_add(uint64_t addr, uint64_t size) {
    if (!enabled() || !addr || !size) return false;
    uint64_t ps = page_size(), b = addr & ~(ps - 1), e = (addr + size + ps - 1) & ~(ps - 1);
    for (Watch& w : g_watches) {
        uint64_t expected = 0;
        if (!w.addr.compare_exchange_strong(expected, addr)) continue;
        w.begin = b, w.end = e, w.written = true;  // unknown until the first take: written
        if (mprotect(reinterpret_cast<void*>(b), e - b, PROT_READ) != 0) {
            w.addr = 0;
            return false;
        }
        return true;
    }
    return false;
}

void write_watch_remove(uint64_t addr) {
    for (Watch& w : g_watches)
        if (w.addr == addr) {
            mprotect(reinterpret_cast<void*>(w.begin.load()), w.end - w.begin, PROT_READ | PROT_WRITE);
            w.begin = w.end = 0;
            w.addr = 0;
        }
}

bool write_watch_take(uint64_t addr) {
    for (Watch& w : g_watches)
        if (w.addr == addr) {
            mprotect(reinterpret_cast<void*>(w.begin.load()), w.end - w.begin, PROT_READ);
            return w.written.exchange(false);
        }
    return true;
}

// Debug watch (games/shinobi/gc_hook.cpp, NX_TRACE_ALLOC): who writes the first bytes of one object. The page is kept
// read-only; every store into it faults here, stores inside [g_dw_lo, g_dw_hi) are reported with every guest thread's
// call chain, the page is opened for the retry and closed again a moment later by a helper thread.
std::atomic<uint64_t> g_dw_lo{0}, g_dw_hi{0};

void debug_watch(uint64_t addr, uint64_t len) {
    g_dw_lo = addr, g_dw_hi = addr + len;
    mprotect(reinterpret_cast<void*>(addr & ~(page_size() - 1)), page_size(), PROT_READ);
}

static bool debug_watch_fault(uint64_t a) {
    uint64_t lo = g_dw_lo.load();
    if (!lo || (a & ~(page_size() - 1)) != (lo & ~(page_size() - 1))) return false;
    if (a >= lo && a < g_dw_hi.load()) {
        static std::atomic<int> shown{0};
        if (shown++ < 6) {
            nx::log("dwatch: store at %llx (value now %llx)", (unsigned long long)a,
                    (unsigned long long)nx::ld<uint64_t>(lo));
            nx::dump_guest_threads();
        }
    }
    uint64_t page = a & ~(page_size() - 1);
    mprotect(reinterpret_cast<void*>(page), page_size(), PROT_READ | PROT_WRITE);
    std::thread([page] {
        std::this_thread::sleep_for(std::chrono::microseconds(30));
        if (g_dw_lo.load()) mprotect(reinterpret_cast<void*>(page), page_size(), PROT_READ);
    }).detach();
    return true;
}

bool write_watch_fault(void* at) {
    uint64_t a = reinterpret_cast<uint64_t>(at);
    if (g_dw_lo.load() && debug_watch_fault(a)) return true;
    bool hit = false;
    for (Watch& w : g_watches)
        if (w.addr && a >= w.begin && a < w.end) w.written = true, hit = true;
    if (hit) mprotect(reinterpret_cast<void*>(a & ~(page_size() - 1)), page_size(), PROT_READ | PROT_WRITE);
    return hit;
}
#else
void debug_watch(uint64_t, uint64_t) {}
bool write_watch_add(uint64_t, uint64_t) { return false; }
void write_watch_remove(uint64_t) {}
bool write_watch_take(uint64_t) { return true; }
bool write_watch_fault(void*) { return false; }
#endif

}  // namespace nx::plat
