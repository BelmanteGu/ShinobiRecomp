// GC_stopped_mark hook (see the comment on the function). Global namespace: the generated code declares it so.
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdint>
#include <cstdlib>

#include <nx/runtime.h>

#include "kernel.h"
#include "platform.h"

void main_009D3DC0(nx::CPU& c);  // Object::NewAllocSpecific(klass): the function the hook wraps

// main was generated with NX_HOOKS=0xa0a710 (tools/shinobi_setup.sh gen): GC_stopped_mark, the stop-the-world collection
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
    if (off == 0xa0a710ull && !std::getenv("NX_GC")) {
        c.x[0] = 0;
        return true;
    }
    // main+0x979400: "is the collector incremental?". The frame loop's driver (main+0xdc7b80) runs collection steps
    // (main+0x979160, GC_collect_a_little) for a time budget whenever it is, and with collections abandoned they never
    // finish: it spun for the whole budget every frame and the frame rate fell with every second of play.
    if (off == 0x979400ull && !std::getenv("NX_GC")) {
        c.x[0] = 0;
        return true;
    }
    // Debug (NX_TRACE_ALLOC=1): a klass handed to an allocator with bit 0 set.
    static const bool trace = std::getenv("NX_TRACE_ALLOC") != nullptr;
    if (trace && off == 0x9d3dc0ull) {  // run the real function here, then look at the object it returns
        static thread_local bool inside = false;
        if (!inside) {
            inside = true;
            uint64_t klass = c.x[0];
            main_009D3DC0(c);
            inside = false;
            uint64_t obj = c.x[0];
            if (klass == 0x641a1c380ull) {
                static std::atomic<int> k{0};
                if (k++ < 5) nx::log("alloc: Stopwatch object %llx word %llx (lr %s)", (unsigned long long)obj, (unsigned long long)nx::ld<uint64_t>(obj), nx::describe(c.x[30]).c_str());
            }
            if (obj && klass == 0x641a1c380ull) {  // the first Stopwatch: watch its header once start-up is over
                static std::atomic<int> armed{0};
                if (armed++ == 0)
                    std::thread([obj] {
                        std::this_thread::sleep_for(std::chrono::seconds(6));
                        nx::log("dwatch: watching the header of %llx", (unsigned long long)obj);
                        nx::plat::debug_watch(obj, 16);
                    }).detach();
            }
            if (obj && (nx::ld<uint64_t>(obj) & 1)) {
                static std::atomic<int> n{0};
                if (n++ < 10) nx::log("alloc: new object %llx of klass %llx came back with word %llx", (unsigned long long)obj,
                                      (unsigned long long)klass, (unsigned long long)nx::ld<uint64_t>(obj));
            }
            return true;
        }
        return false;
    }
    if (trace) {
        uint64_t klass = off == 0x9d3dc0ull ? c.x[0] : off == 0xa10c60ull ? c.x[1] : 0;
        if (klass & 1) {
            static std::atomic<int> n{0};
            if (n++ < 10) {
                nx::log("alloc: odd klass %llx passed to main+%llx (lr %s)", (unsigned long long)klass,
                        (unsigned long long)off, nx::describe(c.x[30]).c_str());
                nx::backtrace(c);
            }
        }
    }
}

