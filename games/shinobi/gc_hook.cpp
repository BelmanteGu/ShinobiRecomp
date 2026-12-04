// GC_stopped_mark hook (see the comment on the function). Global namespace: the generated code declares it so.
#include <cstdint>
#include <cstdlib>

#include <nx/runtime.h>

#include "kernel.h"
#include "platform.h"

// main is generated with NX_HOOKS=0xa1c700,0x98b3c0 (tools/shinobi_setup.sh gen; update v262144, 1.01 had 0xa0a710 and
// 0x979400). Recompiled mode only: native mode runs the game's own code, see game.cpp gc_native_hooks.: GC_stopped_mark, the stop-the-world collection
// itself, asks the game first and the answer "return FALSE" is the collector's own "this collection was given up"
// result. No collection ever marks anything: Unity's collector keeps its mark bit in the klass word of the objects it
// marks (an object with klass|1 was what the vtable crash showed), and the world cannot really be stopped anyway.
bool nx_game_hook(unsigned long long addr, nx::CPU& c) {
    static const uint64_t base = [] {
        const nx::LoadedModule* m = nx::module_at(nx::find_symbol("nnMain"));
        return m ? m->base : 0ull;
    }();
    if (!base) return false;
    uint64_t off = addr - base;
    if (off == 0xa1c700ull && !std::getenv("NX_GC")) {
        c.x[0] = 0;
        return true;
    }
    // main+0x98b3c0: "is the collector incremental?". The frame loop's driver runs collection steps
    // (main+0x98b120, GC_collect_a_little) for a time budget whenever it is, and with collections abandoned they never
    // finish: it spun for the whole budget every frame and the frame rate fell with every second of play.
    if (off == 0x98b3c0ull && !std::getenv("NX_GC")) {
        c.x[0] = 0;
        return true;
    }
    return false;
}
