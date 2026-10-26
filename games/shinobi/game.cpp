// SHINOBI: Art of Vengeance (010046701B488000, update 1.01; Unity 2021.3.45f1 IL2CPP, NVN): what the shared runtime
// needs to know about the game. Dump facts: docs/SHINOBI-DUMP.md. Modeled on games/castlevania in the reference.
//
// main.npdm: system resource size 16 MiB (VAMM on), main thread stack 1 MiB.
// Regenerate main (no wrapped hooks yet): python -m recomp <nso>/main <gen>/main --name main --base 0x4000000000
#include <cstdlib>
#include <cstring>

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

// The GC stays off (GC_DONT_GC) as in the Castlevania port: a collection needs stop-the-world thread suspension the
// runtime does not give it. NX_GC=1 lets it run.
void game::after_init() {
    if (!std::getenv("NX_GC")) set_guest_env("GC_DONT_GC", "1");
    shinobi_eh_install();
    for (const char* s : {"GC_dont_gc", "GC_gcollect", "GC_init", "GC_try_to_collect_inner", "il2cpp_gc_collect",
                          "il2cpp_gc_disable", "il2cpp_gc_is_disabled", "GC_stop_world", "GC_suspend_all", "getenv"})
        log("shinobi: symbol %s = %llx", s, (unsigned long long)find_symbol(s));
}
void game::renderer_start() {}
void game::first_frame() {}

}  // namespace nx
