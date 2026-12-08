// SHINOBI: Art of Vengeance (010046701B488000, update 1.01; Unity 2021.3.45f1 IL2CPP, NVN): what the shared runtime
// needs to know about the game. Dump facts: docs/SHINOBI-DUMP.md. Modeled on games/castlevania in the reference.
//
// main.npdm: system resource size 16 MiB (VAMM on), main thread stack 1 MiB.
// Regenerate main (no wrapped hooks yet): python -m recomp <nso>/main <gen>/main --name main --base 0x4000000000
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#include <nx/game.h>
#include <nx/runtime.h>

namespace nx {

const game::Info game::kInfo = {"shinobi", "SHINOBI Art of Vengeance", 0x010046701B488000ull,
                                "io.github.belmantegu.shinobirecomp", "private/shinobi", 16ull << 20};

// setenv(name, value, 1) in the game's own C library (sdk), for the stock Boehm GC inside main, which reads its
// GC_* variables with getenv when IL2CPP starts it (in nnMain, after this).
static void set_guest_env(const char* name, const char* value) {
    uint64_t fn = find_symbol("setenv");
    if (!fn) {
        log("shinobi: setenv not found, %s not set", name);
        return;
    }
    size_t n = std::strlen(name) + 1, v = std::strlen(value) + 1;
    uint64_t mem = kernel_alloc(0x1000);
    std::memcpy(reinterpret_cast<void*>(mem), name, n);
    std::memcpy(reinterpret_cast<void*>(mem + 0x800), value, v);
    CPU& c = current_cpu();
    uint64_t saved[32];
    std::memcpy(saved, c.x, sizeof saved);
    c.x[0] = mem, c.x[1] = mem + 0x800, c.x[2] = 1;
    call(c, fn);
    uint64_t r = c.x[0];
    std::memcpy(c.x, saved, sizeof saved);
    log("shinobi: guest env %s=%s (setenv -> %lld)", name, value, (long long)int32_t(r));
}

void shinobi_eh_install();  // managed_exceptions.cpp
void shinobi_display_size_install();  // display_size.cpp
void shinobi_achievements_install();  // achievements.cpp
void shinobi_sound_probe_install();  // sound_probe.cpp (NX_SOUND_TRACE=1)
void shinobi_video_hooks_install();  // video_libmovie.cpp

// GC_dont_gc (bdwgc inside main): GC_init sets it from the GC_DONT_GC variable (store at main+0xa19cf4), but Unity
// re-enables collections after start-up (GC_enable lowers it again) and then a collection frees objects the guest
// still uses: the recompiled code keeps live pointers in host registers the collector cannot scan, and its
// stop-the-world (svc 0x32/0x33) cannot really stop host threads. Result: an object whose klass word became a free-list
// link and a call through f00000000301ff82 about 1,000 frames in. A guard thread keeps the flag at 1 and logs every
// time something lowers it. Variable at main+0x59a9b80 (v262144; 1.01: main+0x5893d80) (the unity.md notes of the Castlevania port: collections off).
static void gc_guard() {
    const LoadedModule* m = module_at(find_symbol("nnMain"));
    if (!m) return;
    const uint64_t addr = m->base + 0x59a9b80ull;
    auto* incremental = reinterpret_cast<std::atomic<uint8_t>*>(m->base + 0x59a9780ull);  // GC_incremental, below
    auto* flag = reinterpret_cast<std::atomic<int32_t>*>(addr);
    int32_t last = 1;
    uint64_t resets = 0;
    for (;;) {
        int32_t v = flag->load(std::memory_order_relaxed);
        if (v != 1) {
            flag->store(1, std::memory_order_relaxed);
            if (v != last && ++resets <= 20) log("shinobi: GC_dont_gc was %d, reset to 1", v);
        }
        last = v;
        // Native mode: GC_incremental kept 0 (its query main+0x98b3c0 starts with an adrp, so native mode cannot hook it;
        // see gc_hook.cpp for why the answer must be no). IL2CPP's inlined write barriers read it too: with no
        // collection ever running, skipping their dirty marking loses nothing.
        if (g_native_mode && incremental->load(std::memory_order_relaxed))
            incremental->store(0, std::memory_order_relaxed);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
}

// Collections are aborted through the collector's own "stop" protocol: GC_stopped_mark(stop_func) (main+0xa1c700) asks
// stop_func() between mark steps and gives the collection up when it says stop. The two stop functions Boehm passes
// (GC_never_stop_func at main+0xa1b220, GC_timeout_stop_func at main+0xa22030; v262144 = 1.01 + 0x11ff0, found by
// Boehm's own log strings) are called through the function table,
// so answering 1 from both abandons every collection: the heap just grows, and no live object is ever freed (see the
// note on gc_guard above for why a real collection cannot work here).
static void gc_stop_now(CPU& c) { c.x[0] = 1; }

// Native mode: GC_stopped_mark is called directly (bl), so the recompile-time hook of gc_hook.cpp is not there; its
// table entry is set instead and native_sync_hooks turns it into a branch at the function's entry. Answer FALSE: the
// collection was given up.
static void gc_stopped_mark_abort(CPU& c) { c.x[0] = 0; }

static void gc_install_abort() {
    const LoadedModule* m = module_at(find_symbol("nnMain"));
    if (!m || !m->table) return;
    for (uint64_t off : {0xa1b220ull, 0xa22030ull}) m->table[off / 4] = gc_stop_now;
    if (native_wanted()) m->table[0xa1c700ull / 4] = gc_stopped_mark_abort;
    log("shinobi: collections abort at the first stop-function check");
}

// The GC stays off (GC_DONT_GC) as in the Castlevania port: a collection needs stop-the-world thread suspension the
// runtime does not give it. NX_GC=1 lets it run.
void game::after_init() {
    if (!std::getenv("NX_GC")) {
        set_guest_env("GC_DONT_GC", "1");
        // Collections never run (see above), so the heap only grows: start it big and grow it in large steps instead of
        // trying to collect at every allocation that finds the free lists empty.
        set_guest_env("GC_INITIAL_HEAP_SIZE", std::getenv("NX_GC_HEAP") ? std::getenv("NX_GC_HEAP") : "1073741824");
        set_guest_env("GC_FREE_SPACE_DIVISOR", "1");
    }
    shinobi_eh_install();
    shinobi_display_size_install();
    shinobi_achievements_install();
    shinobi_sound_probe_install();
    shinobi_video_hooks_install();
    if (!std::getenv("NX_GC")) {
        std::thread(gc_guard).detach();
        gc_install_abort();
    }
    for (const char* s : {"GC_dont_gc", "GC_gcollect", "GC_init", "GC_try_to_collect_inner", "il2cpp_gc_collect",
                          "il2cpp_gc_disable", "il2cpp_gc_is_disabled", "GC_stop_world", "GC_suspend_all", "getenv"})
        log("shinobi: symbol %s = %llx", s, (unsigned long long)find_symbol(s));
}
void game::renderer_start() {}
void game::first_frame() {}

}  // namespace nx
