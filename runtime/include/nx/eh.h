// Guest C++ exceptions through the guest's own unwinder (libunwind in sdk) and re-enterable landing pads.
//
// A module recompiled with --landing-pads (recomp/__main__.py) wraps every function that holds LSDA landing pads in
// a try that catches GuestResume: when the pc is one of its pads and the resume sp is below the function's entry sp
// (this frame, not a recursive inner one), it loads the context and jumps to the pad. The runtime throws GuestResume
// where libunwind would load the registers and branch (UnwindCursor::jumpto): the host stack mirrors the guest call
// chain, so host unwinding reaches the target frame exactly as a longjmp does (nx::LongJmp, nx/cpu.h). Included
// only by modules generated with --landing-pads; nothing else changes for the others.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

#include <nx/cpu.h>

namespace nx {

struct GuestResume {
    uint64_t pc = 0, sp = 0;
    uint64_t x[30] = {};  // x0..x29 (x30 = pc on arrival, as libunwind's jumpto returns through it)
    uint64_t d[32] = {};  // d0..d31 (low 64 bits; the upper halves are not saved by the unwinder)
    void restore(CPU& c) const {
        for (int k = 0; k < 30; k++) c.x[k] = x[k];
        c.x[30] = pc;
        c.x[31] = sp;
        for (int k = 0; k < 32; k++) {
            c.v[k].u64[0] = d[k];
            c.v[k].u64[1] = 0;
        }
    }
};

// Modules generated with --landing-pads register themselves (table.cpp) with their pad count.
inline std::map<std::string, size_t>& eh_modules() {
    static std::map<std::string, size_t> m;
    return m;
}
struct EhModule {
    EhModule(const char* name, size_t pads) { eh_modules()[name] = pads; }
};
inline size_t eh_landing_pads(const char* module) {
    auto it = eh_modules().find(module);
    return it == eh_modules().end() ? 0 : it->second;
}

}  // namespace nx
