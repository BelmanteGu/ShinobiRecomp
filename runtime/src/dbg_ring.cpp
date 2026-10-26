// NX_RING_ADDR=<hex>: a lock-free ring of instrumented calls (generated code wrapped by a temporary script) that the
// crash handler prints for one address range. Debug aid for races in the guest's own allocators.
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>

#include <nx/runtime.h>

namespace nx {

namespace {
struct Entry {
    const char* tag;
    uint64_t a[4], ret, sp;
};
constexpr uint32_t kRing = 1u << 16;
Entry g_ring[kRing];
std::atomic<uint32_t> g_next{0};
}  // namespace

void dbg_ring(const char* tag, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t ret, uint64_t sp) {
    uint32_t i = g_next.fetch_add(1, std::memory_order_relaxed) & (kRing - 1);
    g_ring[i] = {tag, {a0, a1, a2, a3}, ret, sp};
}

void dbg_ring_dump() {
    const char* e = std::getenv("NX_RING_ADDR");
    if (!e) return;
    uint64_t lo = std::strtoull(e, nullptr, 16) - 0x400, hi = lo + 0x800;
    uint32_t end = g_next.load();
    auto near = [&](uint64_t v) { return v >= lo && v < hi; };
    for (uint32_t k = end > kRing ? end - kRing : 0; k < end; k++) {
        const Entry& x = g_ring[k & (kRing - 1)];
        if (!x.tag) continue;
        if (near(x.a[0]) || near(x.a[1]) || near(x.ret) || k + 30 >= end)
            log("  ring %u %s(%llx, %llx, %llx, %llx) -> %llx sp %llx", k, x.tag, (unsigned long long)x.a[0],
                (unsigned long long)x.a[1], (unsigned long long)x.a[2], (unsigned long long)x.a[3], (unsigned long long)x.ret,
                (unsigned long long)x.sp);
    }
}

}  // namespace nx
