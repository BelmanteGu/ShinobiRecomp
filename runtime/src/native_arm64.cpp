// Native mode (NX_NATIVE=1, or native=1 in the Android config.txt): the game's own ARM64 code (the main / sdk
// modules as loaded and relocated at their guest addresses, loader.cpp) runs directly on the phone's CPU instead of the
// recompiled C++ (which stays the default and the fallback: nothing here runs unless native mode is on).
// Approach and stub layouts adapted from BOTWRecompAndroid (mamcjr, MIT: runtime/native.c, docs/EXECUCAO-NATIVA.md),
// itself after d2r-mobile / totk-mobile. Study: docs/castlevania/studies/a32-performance-0212.md.
//
// Guest addresses are host addresses, so the code runs where it is. Only what can't run outside Horizon is rewritten in
// place, each site a branch to a stub in an executable area after its module:
//   svc #n                       -> native_svc_gate (native_gate.S): the registers into the thread's CPU, nx::svc
//   mrs/msr tpidr_el0, tpidrro   -> the CPU's tpidr / tpidrro (bionic's TLS pointer stays in the real register)
//   mrs cntpct_el0 / cntvct_el0  -> the real counter scaled to the Switch's 19.2 MHz on system_tick()'s clock
//   mrs cntfrq_el0               -> 19200000
// x18 stays the game's (Linux keeps it across switches); the gates give the host its own back while C runs. Runtime
// functions (HLE: NVN, the services, imports with no module) keep their thunk addresses (kThunkBase), now real code:
// each 16-byte slot sets w17 to its index and jumps to native_hle_gate. Host -> guest calls (nx::call into a module:
// thread entries, nnMain, callbacks) go through native_enter. The CPU struct is untouched (a side record per thread),
// so the recompiled code and its layout do not change. The game's hooks (function-table entries the game files
// replace: scene scale, video, display size) become branches at the hooked function's entry (native_sync_hooks), and
// what they call as the original (hook_original) runs the game's own code again.
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#if defined(__aarch64__) && defined(__ANDROID__)
#include <pthread.h>
#include <sys/mman.h>
#endif

#include <nx/runtime.h>

#include "platform.h"

namespace nx {

bool g_native_mode = false;

// Chosen once, before the modules are linked (loader.cpp): NX_NATIVE=0/1, else native=1 in config.txt.
bool native_wanted() {
#if defined(__aarch64__) && defined(__ANDROID__)
    static const bool on = [] {
        if (const char* e = std::getenv("NX_NATIVE")) return e[0] == '1';
        return plat::setting("native") == "1";
    }();
    return on;
#else
    return false;
#endif
}

// HLE functions the recompiled code needs but the game's own code must not get: the C++ throw and longjmp HLE exist
// because recompiled frames are host frames; native frames unwind and jump with the SDK's own code.
bool native_keeps_guest(const char* name) {
    if (!native_wanted()) return false;
    return !std::strcmp(name, "__cxa_throw") || !std::strcmp(name, "longjmp") || !std::strcmp(name, "_longjmp");
}

// ---- hook originals (both modes) -----------------------------------------------------------------------------------
namespace {
struct OrigEnt {
    uint64_t addr = 0;
    Fn rec = nullptr;
    bool tail = false;
    std::atomic<uint64_t> tramp{0};  // native_sync_hooks: the moved first instruction + a branch back
};
constexpr int kOrigN = 512;  // hooks with an original to call (the probes, NX_TRACE_FILE up to 256); 16 was outgrown 2026-12-04
OrigEnt g_orig[kOrigN];
std::atomic<int> g_orig_n{0};

template <int N>
void orig_fn(CPU& c) {
    OrigEnt& e = g_orig[N];
    uint64_t t = e.tramp.load(std::memory_order_acquire);
    if (t) {
        if (!(e.tail && native_tail_call(t))) native_call(c, t);
    } else {
        e.rec(c);
    }  // not redirected (recompiled mode, or an entry that could not move): the recompiled function
}
template <int... N>
constexpr std::array<Fn, sizeof...(N)> orig_table(std::integer_sequence<int, N...>) {
    return {orig_fn<N>...};
}
const std::array<Fn, kOrigN> g_orig_fns = orig_table(std::make_integer_sequence<int, kOrigN>{});
}  // namespace

Fn hook_original(const LoadedModule* m, uint64_t off, bool tail) {
    Fn rec = m->table[off / 4];
    if (!native_wanted() || !rec) return rec;
    int k = g_orig_n.fetch_add(1);
    if (k >= kOrigN) fatal("native: more than %d hooked functions", kOrigN);
    g_orig[k].addr = m->base + off;
    g_orig[k].rec = rec;
    g_orig[k].tail = tail;
    return g_orig_fns[size_t(k)];
}

#if defined(__aarch64__) && defined(__ANDROID__)

struct NativeThread {  // native_gate.S: the offsets
    uint64_t tp = 0;        // +0
    CPU* cpu = nullptr;     // +8
    uint64_t host_sp = 0;   // +16
    uint64_t host_x18 = 0;  // +24
    uint64_t nzcv = 0;      // +32
    uint64_t gate_ret = 0;  // +40
    uint64_t svc_imm = 0;   // +48
    uint64_t tail = 0;      // +56: where the current HLE gate continues instead of returning (0: returns)
    int hle_depth = 0;      // HLE gates in progress on this thread (a tail call belongs to the innermost)
};
static_assert(offsetof(NativeThread, nzcv) == 32 && offsetof(NativeThread, svc_imm) == 48 &&
              offsetof(NativeThread, tail) == 56, "native_gate.S offsets");
static_assert(offsetof(CPU, v) == 256 && offsetof(CPU, x) == 0, "native_gate.S: the CPU layout");

struct NativeTabEnt {
    uint64_t tp;
    NativeThread* t;
};
constexpr unsigned kTabN = 4096, kTabProbes = 64;

}  // namespace nx

// The gates (native_gate.S) and their table (looked up by symbol from the assembly).
extern "C" {
__attribute__((visibility("hidden"), aligned(64))) nx::NativeTabEnt g_native_tab[nx::kTabN + nx::kTabProbes];
void native_enter(nx::NativeThread* t, uint64_t addr);
extern char native_hle_gate[], native_svc_gate[], native_tls_load[], native_tls_store[];
void native_hle_c(nx::NativeThread* t, uint32_t index);
void native_svc_c(nx::NativeThread* t);
}

namespace nx {

void hle_dispatch_index(CPU& c, size_t index);                            // loader.cpp
bool tick_counter_params(uint64_t& freq, uint64_t& cnt0, uint64_t& ns0);  // kernel.cpp

namespace {

pthread_mutex_t g_tab_lock = PTHREAD_MUTEX_INITIALIZER;
uint64_t tp_now() {
    uint64_t v;
    asm volatile("mrs %0, tpidr_el0" : "=r"(v));
    return v;
}
unsigned tab_idx(uint64_t tp) { return unsigned(((tp ^ (tp >> 12)) >> 12) & (kTabN - 1)); }

// The calling host thread's record, made and entered in the table on its first native call; its entry freed (tp 1, a
// value no thread has) when the thread ends (thread_local destructor: bionic runs them in pthread_exit too).
struct ThreadSlot {
    NativeThread* t = nullptr;
    ~ThreadSlot() {
        if (!t) return;
        pthread_mutex_lock(&g_tab_lock);
        NativeTabEnt* e = &g_native_tab[tab_idx(t->tp)];
        for (unsigned k = 0; k < kTabProbes; k++)
            if (e[k].t == t && e[k].tp == t->tp) __atomic_store_n(&e[k].tp, uint64_t(1), __ATOMIC_RELEASE);
        pthread_mutex_unlock(&g_tab_lock);
    }
};
thread_local ThreadSlot t_slot;

NativeThread* this_thread() {
    if (t_slot.t) return t_slot.t;
    auto* t = new NativeThread;
    t->tp = tp_now();
    pthread_mutex_lock(&g_tab_lock);
    NativeTabEnt* s = &g_native_tab[tab_idx(t->tp)];
    NativeTabEnt* free_e = nullptr;
    // (the gates' lookup stops at its own tp: freed entries before it are passed over)
    for (unsigned k = 0; k < kTabProbes && !free_e; k++)
        if (s[k].tp <= 1) free_e = &s[k];
    if (!free_e) fatal("native: no free table slot for a thread (%u probes)", kTabProbes);
    free_e->t = t;
    __atomic_store_n(&free_e->tp, t->tp, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_tab_lock);
    t_slot.t = t;
    return t;
}

uint64_t flags_to_nzcv(const CPU& c) {
    return uint64_t(c.nf ? 1 : 0) << 31 | uint64_t(c.zf ? 1 : 0) << 30 | uint64_t(c.cf ? 1 : 0) << 29 |
           uint64_t(c.vf ? 1 : 0) << 28;
}

}  // namespace

void nzcv_to_flags(CPU& c, uint64_t n) {
    c.nf = (n >> 31) & 1, c.zf = (n >> 30) & 1, c.cf = (n >> 29) & 1, c.vf = (n >> 28) & 1;
}
uint64_t native_flags(const CPU& c) { return flags_to_nzcv(c); }

void native_call(CPU& c, uint64_t addr) {
    NativeThread* t = this_thread();
    CPU* outer = t->cpu;  // a host function the game called may call the game again (callbacks, a hook's original)
    uint64_t outer_nzcv = t->nzcv;
    t->cpu = &c;
    t->nzcv = flags_to_nzcv(c);
    uint64_t lr = c.x[30];
    native_enter(t, addr);
    c.x[30] = lr;
    nzcv_to_flags(c, t->nzcv);
    t->cpu = outer;
    t->nzcv = outer_nzcv;
}

}  // namespace nx

extern "C" void native_hle_c(nx::NativeThread* t, uint32_t index) {
    nx::CPU& c = *t->cpu;
    nx::nzcv_to_flags(c, t->nzcv);
    t->tail = 0;
    t->hle_depth++;
    nx::hle_dispatch_index(c, index);
    t->hle_depth--;
    t->nzcv = nx::native_flags(c);
}

bool nx::native_tail_call(uint64_t target) {
    if (!g_native_mode) return false;
    NativeThread* t = this_thread();
    if (t->hle_depth <= 0) return false;  // not inside a gate (a host thread calling a hook): a plain call
    t->tail = target;
    return true;
}

extern "C" void native_svc_c(nx::NativeThread* t) {
    nx::CPU& c = *t->cpu;
    nx::nzcv_to_flags(c, t->nzcv);
    nx::svc(c, uint32_t(t->svc_imm), c.x[30]);
    t->nzcv = nx::native_flags(c);
}

namespace nx {

namespace {

// ---- the rewriter ------------------------------------------------------------------------------------------------
constexpr int SP = 31;
constexpr uint32_t kMrsTpidr = 0xD53BD040u, kMrsTpidrro = 0xD53BD060u, kMsrTpidr = 0xD51BD040u;
constexpr uint32_t kMrsCntpct = 0xD53BE020u, kMrsCntvct = 0xD53BE040u, kMrsCntfrq = 0xD53BE000u;
constexpr uint32_t kNop = 0xD503201Fu;

uint32_t enc_b(uint64_t from, uint64_t to, uint32_t op = 0x14000000u) {
    int64_t d = int64_t(to - from);
    if (d & 3 || d < -(1ll << 27) || d >= (1ll << 27))
        fatal("native: branch %llx -> %llx out of range", (unsigned long long)from, (unsigned long long)to);
    return op | (uint32_t(d >> 2) & 0x3FFFFFFu);
}
uint32_t enc_ldr_lit(int rt, uint64_t from, uint64_t to) {
    return 0x58000000u | ((uint32_t((to - from) >> 2) & 0x7FFFF) << 5) | uint32_t(rt);
}
uint32_t enc_stp(int t1, int t2, int n, int off) {
    return 0xA9000000u | ((uint32_t(off / 8) & 0x7F) << 15) | uint32_t(t2) << 10 | uint32_t(n) << 5 | uint32_t(t1);
}
uint32_t enc_ldp(int t1, int t2, int n, int off) {
    return 0xA9400000u | ((uint32_t(off / 8) & 0x7F) << 15) | uint32_t(t2) << 10 | uint32_t(n) << 5 | uint32_t(t1);
}
uint32_t enc_str(int t, int n, int off) { return 0xF9000000u | uint32_t(off / 8) << 10 | uint32_t(n) << 5 | uint32_t(t); }
uint32_t enc_ldr(int t, int n, int off) { return 0xF9400000u | uint32_t(off / 8) << 10 | uint32_t(n) << 5 | uint32_t(t); }
uint32_t enc_mov(int d, int s) { return 0xAA0003E0u | uint32_t(s) << 16 | uint32_t(d); }  // orr xd, xzr, xs
uint32_t enc_movz(int d, uint32_t imm, int shift) {
    return 0xD2800000u | uint32_t(shift / 16) << 21 | (imm & 0xFFFF) << 5 | uint32_t(d);
}
uint32_t enc_movk(int d, uint32_t imm, int shift) {
    return 0xF2800000u | uint32_t(shift / 16) << 21 | (imm & 0xFFFF) << 5 | uint32_t(d);
}
constexpr uint32_t kSubSp48 = 0xD100C3FFu, kAddSp48 = 0x9100C3FFu, kBlrX16 = 0xD63F0200u, kBlrX9 = 0xD63F0120u,
                   kBrX16 = 0xD61F0200u;

void put64(uint32_t* s, uint64_t v) { std::memcpy(s, &v, 8); }

// svc #imm: 12 words + an 8-byte literal (native_svc_gate's address). 64 bytes.
size_t stub_svc(uint32_t* s, uint64_t at, uint64_t site, uint32_t imm) {
    s[0] = kSubSp48;
    s[1] = enc_stp(16, 17, SP, 0);
    s[2] = enc_str(30, SP, 16);
    s[3] = enc_movz(17, imm, 0);
    s[4] = enc_ldr_lit(16, at + 16, at + 48);
    s[5] = kBlrX16;
    s[6] = enc_ldp(16, 17, SP, 0);
    s[7] = enc_ldr(30, SP, 16);
    s[8] = kAddSp48;
    s[9] = enc_b(at + 36, site + 4);
    s[10] = s[11] = kNop;
    put64(&s[12], uint64_t(reinterpret_cast<uintptr_t>(native_svc_gate)));
    return 64;
}

// mrs xN, tpidr / tpidrro (load) or msr tpidr, xN (store), through native_tls_load / store (x17 = the field's offset
// in the CPU; x16 = the value). Frame: [sp] x16, x17; [sp + 16] x30; [sp + 24] x9. 64 bytes.
size_t stub_tls(uint32_t* s, uint64_t at, uint64_t site, int n, uint32_t off, bool store) {
    int k = 0;
    s[k++] = kSubSp48;
    s[k++] = enc_stp(16, 17, SP, 0);
    s[k++] = enc_str(30, SP, 16);
    s[k++] = enc_str(9, SP, 24);
    if (store) s[k++] = n == 31 ? enc_movz(16, 0, 0) : enc_mov(16, n);  // x16 / x17 / x30 / x9: still their own
    s[k++] = enc_movz(17, off, 0);
    s[k] = enc_ldr_lit(9, at + uint64_t(k) * 4, at + 56);
    k++;
    s[k++] = kBlrX9;
    if (!store && n != 31) {
        int slot = n == 16 ? 0 : n == 17 ? 8 : n == 30 ? 16 : n == 9 ? 24 : -1;
        s[k++] = slot >= 0 ? enc_str(16, SP, slot) : enc_mov(n, 16);
    }
    s[k++] = enc_ldr(9, SP, 24);
    s[k++] = enc_ldp(16, 17, SP, 0);
    s[k++] = enc_ldr(30, SP, 16);
    s[k++] = kAddSp48;
    s[k] = enc_b(at + uint64_t(k) * 4, site + 4);
    k++;
    if (k > 14) fatal("native: TLS stub too long");
    while (k < 14) s[k++] = kNop;
    put64(&s[14], uint64_t(reinterpret_cast<uintptr_t>(store ? native_tls_store : native_tls_load)));
    return 64;
}

// mrs xN, cntpct / cntvct: ((cnt * mul) >> 24) + off, system_tick()'s 19.2 MHz clock. Frame: [sp] x16, x17;
// [sp + 16] x9, x10. 80 bytes.
uint64_t g_tick_mul = 0, g_tick_off = 0;
size_t stub_cnt(uint32_t* s, uint64_t at, uint64_t site, int n) {
    int k = 0;
    s[k++] = kSubSp48;
    s[k++] = enc_stp(16, 17, SP, 0);
    s[k++] = enc_stp(9, 10, SP, 16);
    s[k++] = kMrsCntvct | 16;
    s[k] = enc_ldr_lit(17, at + uint64_t(k) * 4, at + 64);
    k++;
    s[k++] = 0x9BC07C00u | 17u << 16 | 16u << 5 | 9;              // umulh x9, x16, x17
    s[k++] = 0x9B007C00u | 17u << 16 | 16u << 5 | 10;             // mul x10, x16, x17
    s[k++] = 0x93C00000u | 10u << 16 | 24u << 10 | 9u << 5 | 9;  // extr x9, x9, x10, #24
    s[k] = enc_ldr_lit(17, at + uint64_t(k) * 4, at + 72);
    k++;
    s[k++] = 0x8B000000u | 17u << 16 | 9u << 5 | 9;  // add x9, x9, x17
    if (n != 31) {
        int slot = n == 16 ? 0 : n == 17 ? 8 : n == 9 ? 16 : n == 10 ? 24 : -1;
        s[k++] = slot >= 0 ? enc_str(9, SP, slot) : enc_mov(n, 9);
    }
    s[k++] = enc_ldp(16, 17, SP, 0);
    s[k++] = enc_ldp(9, 10, SP, 16);
    s[k++] = kAddSp48;
    s[k] = enc_b(at + uint64_t(k) * 4, site + 4);
    k++;
    while (k < 16) s[k++] = kNop;
    put64(&s[16], g_tick_mul);
    put64(&s[18], g_tick_off);
    return 80;
}

// mrs xN, cntfrq: 19200000. 16 bytes.
size_t stub_frq(uint32_t* s, uint64_t at, uint64_t site, int n) {
    s[0] = n == 31 ? kNop : enc_movz(n, 0xF800, 0);
    s[1] = n == 31 ? kNop : enc_movk(n, 0x124, 16);
    s[2] = enc_b(at + 8, site + 4);
    s[3] = kNop;
    return 16;
}

// Each module's stub area: right after the module (inside the modules' reservation, within a branch's reach of its
// text), the site stubs first, then room for the hooks' entries and trampolines.
struct Area {
    const LoadedModule* m;
    uint64_t start, cur, end;
};
std::vector<Area> g_areas;
constexpr uint64_t kHookRoom = 0x10000;

bool is_svc(uint32_t w) { return (w & 0xFFE0001Fu) == 0xD4000001u; }

void prepare_module(const LoadedModule& m) {
    const ModuleInfo* mi = m.info;
    uint64_t text = m.base + mi->text;
    size_t bytes = 0, n_svc = 0, n_tls = 0, n_cnt = 0, n_frq = 0;
    std::vector<uint64_t> sites;
    for (uint64_t pc = text; pc < text + mi->text_size; pc += 4) {
        uint32_t w = *reinterpret_cast<const uint32_t*>(pc);
        uint32_t op = w & ~31u;
        if (is_svc(w)) sites.push_back(pc), bytes += 64, n_svc++;
        else if (op == kMrsTpidr || op == kMrsTpidrro || op == kMsrTpidr) sites.push_back(pc), bytes += 64, n_tls++;
        else if (op == kMrsCntpct || op == kMrsCntvct) sites.push_back(pc), bytes += 80, n_cnt++;
        else if (op == kMrsCntfrq) sites.push_back(pc), bytes += 16, n_frq++;
    }
    uint64_t area = (m.base + m.size + 0xFFFF) & ~0xFFFFull;
    uint64_t area_size = (bytes + kHookRoom + 0xFFFF) & ~0xFFFFull;
    if (!plat::commit(area, area_size))
        fatal("native: cannot map the stub area of %s at %llx", mi->name, (unsigned long long)area);
    uint64_t at = area;
    for (uint64_t pc : sites) {
        uint32_t w = *reinterpret_cast<const uint32_t*>(pc);
        uint32_t* stub = reinterpret_cast<uint32_t*>(at);
        uint32_t op = w & ~31u;
        int n = int(w & 31);
        size_t len;
        if (is_svc(w)) len = stub_svc(stub, at, pc, (w >> 5) & 0xFFFF);
        else if (op == kMrsTpidr) len = stub_tls(stub, at, pc, n, uint32_t(offsetof(CPU, tpidr)), false);
        else if (op == kMrsTpidrro) len = stub_tls(stub, at, pc, n, uint32_t(offsetof(CPU, tpidrro)), false);
        else if (op == kMsrTpidr) len = stub_tls(stub, at, pc, n, uint32_t(offsetof(CPU, tpidr)), true);
        else if (op == kMrsCntfrq) len = stub_frq(stub, at, pc, n);
        else len = stub_cnt(stub, at, pc, n);
        *reinterpret_cast<uint32_t*>(pc) = enc_b(pc, at);
        at += len;
    }
    g_areas.push_back({&m, area, at, area + area_size});
    log("native: %s: %zu svc, %zu TLS, %zu counter, %zu cntfrq sites rewritten; stubs at %llx (%zu bytes)", mi->name,
        n_svc, n_tls, n_cnt, n_frq, (unsigned long long)area, bytes);
}

void protect_all(int prot) {
    for (const Area& a : g_areas) {
        const ModuleInfo* mi = a.m->info;
        uint64_t tlo = (a.m->base + mi->text) & ~0xFFFull;
        uint64_t thi = (a.m->base + mi->text + mi->text_size + 0xFFF) & ~0xFFFull;
        if (prot & PROT_EXEC) {
            __builtin___clear_cache(reinterpret_cast<char*>(tlo), reinterpret_cast<char*>(thi));
            __builtin___clear_cache(reinterpret_cast<char*>(a.start), reinterpret_cast<char*>(a.end));
        }
        if (mprotect(reinterpret_cast<void*>(tlo), thi - tlo, prot) != 0 ||
            mprotect(reinterpret_cast<void*>(a.start), a.end - a.start, prot) != 0)
            fatal("native: mprotect(%d) refused for %s (errno %d)", prot, mi->name, errno);
    }
}

// The HLE thunk region as code: slot k = movz w17, #k; b tramp. The trampoline (the region's last 32 bytes) jumps to
// native_hle_gate, too far for a direct branch.
void prepare_thunks() {
    void* p = mmap(reinterpret_cast<void*>(kThunkBase), kThunkSize, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);  // over memory_init's reservation
    if (p != reinterpret_cast<void*>(kThunkBase))
        fatal("native: cannot map the HLE thunk region at %llx", (unsigned long long)kThunkBase);
    uint32_t* w = static_cast<uint32_t*>(p);
    const uint64_t tramp = kThunkBase + kThunkSize - 32;
    for (uint64_t k = 0; k + 2 < kThunkSize / 16; k++) {
        uint64_t at = kThunkBase + k * 16;
        w[k * 4 + 0] = 0x52800011u | uint32_t(k & 0xFFFF) << 5;  // movz w17, #k
        w[k * 4 + 1] = enc_b(at + 4, tramp);
        w[k * 4 + 2] = w[k * 4 + 3] = kNop;
    }
    uint32_t* t = reinterpret_cast<uint32_t*>(tramp);
    t[0] = enc_ldr_lit(16, tramp, tramp + 16);
    t[1] = kBrX16;
    t[2] = t[3] = kNop;
    put64(&t[4], uint64_t(reinterpret_cast<uintptr_t>(native_hle_gate)));
    __builtin___clear_cache(static_cast<char*>(p), static_cast<char*>(p) + kThunkSize);
    if (mprotect(p, kThunkSize, PROT_READ | PROT_EXEC) != 0)
        fatal("native: mprotect of the thunk region failed (errno %d)", errno);
}

// A copy of the instruction at `from` that does the same at `to` (into s; returns the words, 0 if it can't move).
int relocate(uint32_t w, uint64_t from, uint64_t to, uint32_t* s) {
    if ((w & 0x7C000000u) == 0x14000000u) {  // b / bl
        int64_t d = int64_t(int32_t(w << 6) >> 6) * 4;
        s[0] = enc_b(to, from + uint64_t(d), w & 0xFC000000u);
        return 1;
    }
    if ((w & 0x9F000000u) == 0x90000000u) {  // adrp
        int64_t imm = int64_t(((w >> 5) & 0x7FFFF) << 2 | ((w >> 29) & 3)) << 43 >> 31;
        uint64_t page = (from & ~0xFFFull) + uint64_t(imm);
        int d = int(w & 31);
        s[0] = enc_movz(d, uint32_t(page), 0);
        s[1] = enc_movk(d, uint32_t(page >> 16), 16);
        s[2] = enc_movk(d, uint32_t(page >> 32), 32);
        s[3] = enc_movk(d, uint32_t(page >> 48), 48);
        return 4;
    }
    bool pcrel = (w & 0x9F000000u) == 0x10000000u ||  // adr
                 (w & 0x3B000000u) == 0x18000000u ||  // ldr (literal), prfm literal
                 (w & 0xFF000010u) == 0x54000000u ||  // b.cond
                 (w & 0x7E000000u) == 0x34000000u ||  // cbz / cbnz
                 (w & 0x7E000000u) == 0x36000000u;    // tbz / tbnz
    if (pcrel) return 0;
    s[0] = w;
    return 1;
}

}  // namespace

void native_prepare(const std::vector<LoadedModule>& modules) {
    if (!native_wanted()) return;
    uint64_t freq, cnt0, ns0;
    if (!tick_counter_params(freq, cnt0, ns0)) {
        log("native: the CPU counter is not usable (NX_TICK_CLOCK?): native mode off, the recompiled code runs");
        return;
    }
    // tick = ns * 0.0192 with ns = ns0 + (cnt - cnt0) * 1e9 / freq (system_tick()): mul = 19.2e6 / freq in 8.24,
    // off = tick(cnt0) - the scaled cnt0
    g_tick_mul = uint64_t(((unsigned __int128)19200000u << 24) / freq);
    uint64_t at_cnt0 = uint64_t((unsigned __int128)cnt0 * g_tick_mul >> 24);
    g_tick_off = ns0 * 192 / 10000 - at_cnt0;
    for (const LoadedModule& m : modules) prepare_module(m);
    protect_all(PROT_READ | PROT_EXEC);
    prepare_thunks();
    g_native_mode = true;
    log("native: ON: the game's own ARM64 code runs (counter %llu Hz); NX_NATIVE=0 / native=0 for the recompiled code",
        (unsigned long long)freq);
}

// The game files' hooks replace function-table entries (the recompiled code's calls); the game's own code calls the
// function directly, so its entry becomes a branch to an HLE thunk that runs the hook, and hook_original's functions
// run the moved first instruction then the rest of the function in place.
void native_sync_hooks() {
    if (!g_native_mode) return;
    struct Hook {
        Area* a;
        uint64_t site;
        Fn fn;
    };
    std::vector<Hook> hooks;
    for (Area& a : g_areas) {
        const ModuleInfo* mi = a.m->info;
        for (size_t k = 0; k < mi->func_count; k++) {
            uint64_t off = mi->funcs[k].offset;  // from the module's base (the table's index, nx::call)
            Fn now = a.m->table[off / 4];
            if (now && now != mi->funcs[k].fn) hooks.push_back({&a, a.m->base + off, now});
        }
    }
    if (hooks.empty()) return;
    protect_all(PROT_READ | PROT_WRITE);
    size_t done = 0;
    for (const Hook& h : hooks) {
        Area& a = *h.a;
        uint32_t first = *reinterpret_cast<uint32_t*>(h.site);
        if (a.cur + 64 > a.end) fatal("native: no room left for hook stubs after %s", a.m->info->name);
        uint64_t tramp = a.cur;
        uint32_t* t = reinterpret_cast<uint32_t*>(tramp);
        int n = relocate(first, h.site, tramp, t);
        if (!n) {
            log("native: hook at %s starts with a PC-relative instruction %08x: NOT applied in native mode",
                describe(h.site).c_str(), first);
            continue;
        }
        t[n] = enc_b(tramp + uint64_t(n) * 4, h.site + 4);
        uint64_t entry = (tramp + uint64_t(n + 1) * 4 + 7) & ~7ull;
        uint32_t* e = reinterpret_cast<uint32_t*>(entry);
        char name[64];
        std::snprintf(name, sizeof name, "native_hook_%llx", (unsigned long long)h.site);
        uint64_t thunk = hle_address_or(name, h.fn);
        e[0] = enc_ldr_lit(16, entry, entry + 8);
        e[1] = kBrX16;
        put64(&e[2], thunk);
        a.cur = entry + 16;
        *reinterpret_cast<uint32_t*>(h.site) = enc_b(h.site, entry);
        for (OrigEnt& o : g_orig)
            if (o.addr == h.site) o.tramp.store(tramp, std::memory_order_release);
        log("native: hook at %s -> %s", describe(h.site).c_str(), name);
        done++;
    }
    protect_all(PROT_READ | PROT_EXEC);
    log("native: %zu of %zu hooked functions redirected", done, hooks.size());
}

#else  // not an Android arm64 build: the recompiled code only

void native_call(CPU&, uint64_t) { fatal("native mode is Android arm64 only"); }
bool native_tail_call(uint64_t) { return false; }
void native_prepare(const std::vector<LoadedModule>&) {}
void native_sync_hooks() {}

#endif

}  // namespace nx
