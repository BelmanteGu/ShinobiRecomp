// Managed (IL2CPP) exceptions through the guest's own unwinder, as in the Castlevania port (reference:
// games/castlevania/managed_exceptions.cpp, "guest unwinder mode"). main is generated with --landing-pads, so every
// C# try/catch/finally is a re-enterable C++ landing pad. __cxa_throw stays the SDK's: libunwind (in sdk) searches
// the guest frames with the real personality and LSDAs; where it would load the registers and branch
// (UnwindCursor::jumpto) we throw nx::GuestResume instead and the recompiled function that owns the pad resumes
// there (nx/eh.h). NX_NO_GUEST_UNWIND=1 leaves the SDK's unwinder alone (every throw is then fatal).
//
// Shinobi's sdk has the same libunwind build as Castlevania's, shifted: jumpto is at sdk+0x5de9ec
// (`add x0, x0, #0x10; b Registers_arm64::jumpto` at +0x5e17a4).
#include <atomic>
#include <cstdlib>

#include <nx/eh.h>
#include <nx/runtime.h>

namespace nx {

namespace {

constexpr uint64_t kJumpto = 0x5de9ec;     // sdk
constexpr uint64_t kJumptoImpl = 0x5e17a4; // sdk, Registers_arm64::jumpto

// __cxa_throw(thrown object, typeinfo, destructor): log, then the SDK's own.
void cxa_throw(CPU& c) {
    static std::atomic<uint64_t> n{0};
    uint64_t k = ++n;
    if (k <= 200 || (k & (k - 1)) == 0)
        log("throw #%llu: typeinfo %s from %s", (unsigned long long)k, describe(c.x[1]).c_str(),
            describe(c.x[30]).c_str());
    static const uint64_t real = find_symbol("__cxa_throw");
    call(c, real);
}

// UnwindCursor<...>::jumpto(this): loads x0-x29 from the context at this+0x10, x30 and the branch target from pc
// (+0x100), sp from +0xf8, d0-d31 from +0x110. The context travels up the host stack and the owner of the pad takes it.
void eh_jumpto(CPU& c) {
    const uint64_t r = c.x[0] + 0x10;
    GuestResume g;
    for (int k = 0; k < 30; k++) g.x[k] = ld<uint64_t>(r + 8ull * k);
    g.sp = ld<uint64_t>(r + 0xf8);
    g.pc = ld<uint64_t>(r + 0x100);
    for (int k = 0; k < 32; k++) g.d[k] = ld<uint64_t>(r + 0x110 + 8ull * k);
    static std::atomic<uint64_t> n{0};
    uint64_t k = ++n;
    if (k <= 200 || (k & (k - 1)) == 0)
        log("unwind #%llu: resume at %s, sp %llx", (unsigned long long)k, describe(g.pc).c_str(),
            (unsigned long long)g.sp);
    throw g;
}

}  // namespace

NX_HLE("__cxa_throw", cxa_throw);

// From game::after_init.
void shinobi_eh_install() {
    if (native_wanted()) {  // the game's own code throws and unwinds with the SDK's libunwind, as on the Switch
        log("exceptions: native mode, the SDK's own __cxa_throw / unwinder");
        return;
    }
    if (std::getenv("NX_NO_GUEST_UNWIND") || !eh_landing_pads("main")) {
        log("exceptions: SDK unwinder (main has %zu landing pads)", eh_landing_pads("main"));
        return;
    }
    const LoadedModule* m = module_at(find_symbol("_Unwind_RaiseException"));
    if (!m || !m->table || ld<uint32_t>(m->base + kJumpto) != 0x91004000u ||
        ld<uint32_t>(m->base + kJumpto + 4) != (0x14000000u | (((kJumptoImpl - (kJumpto + 4)) >> 2) & 0x3FFFFFF))) {
        log("exceptions: UnwindCursor::jumpto not found at sdk+%llx", (unsigned long long)kJumpto);
        return;
    }
    m->table[kJumpto / 4] = eh_jumpto;
    log("exceptions: guest unwinder (main: %zu landing pads, sdk: %zu)", eh_landing_pads("main"),
        eh_landing_pads("sdk"));
}

}  // namespace nx
