// Gates between the game's own ARM64 code and the runtime (native mode, NX_NATIVE=1: runtime/src/native_arm64.cpp).
// Adapted from BOTWRecompAndroid's runtime/native_gate.S (mamcjr, MIT; its idea from d2r-mobile / totk-mobile) for this
// runtime's CPU (runtime/include/nx/cpu.h: x[n] at 8n, sp = x[31] at 248, v[n] at 256 + 16n) and a per-thread side
// record instead of fields in the CPU, so the recompiled code's CPU layout is untouched:
//   NativeThread: +0 tp, +8 CPU*, +16 host sp, +24 host x18, +32 nzcv, +40 a gate's return address, +48 svc number
// The calling thread's NativeThread is found from TPIDR_EL0 (bionic's TLS pointer, never written by the game: its
// msr tpidr_el0 are rewritten) in g_native_tab, open addressing from a hash of it (native_arm64.cpp: the same hash).
#if defined(__aarch64__) && defined(__ANDROID__)
#define C_SP 248
#define C_V 256
#define T_CPU 8
#define T_HOST_SP 16
#define T_NZCV 32
#define T_RET 40
#define T_IMM 48
#define T_TAIL 56
    .text
    .p2align 4

// \rd = this thread's NativeThread*; \rt, \rk clobbered; flags untouched.
.macro LOOKUP rd, rt, rk
    mrs \rt, tpidr_el0
    eor \rd, \rt, \rt, lsr #12
    ubfx \rd, \rd, #12, #12
    adrp \rk, g_native_tab
    add \rk, \rk, :lo12:g_native_tab
    add \rd, \rk, \rd, lsl #4
1:  ldr \rk, [\rd]
    eor \rk, \rk, \rt
    cbz \rk, 2f
    add \rd, \rd, #16
    b 1b
2:  ldr \rd, [\rd, #8]
.endm

.macro SAVE_Q c, t
    add \t, \c, #C_V
    stp q0, q1, [\t, #0]
    stp q2, q3, [\t, #32]
    stp q4, q5, [\t, #64]
    stp q6, q7, [\t, #96]
    stp q8, q9, [\t, #128]
    stp q10, q11, [\t, #160]
    stp q12, q13, [\t, #192]
    stp q14, q15, [\t, #224]
    stp q16, q17, [\t, #256]
    stp q18, q19, [\t, #288]
    stp q20, q21, [\t, #320]
    stp q22, q23, [\t, #352]
    stp q24, q25, [\t, #384]
    stp q26, q27, [\t, #416]
    stp q28, q29, [\t, #448]
    stp q30, q31, [\t, #480]
.endm
.macro LOAD_Q c, t
    add \t, \c, #C_V
    ldp q0, q1, [\t, #0]
    ldp q2, q3, [\t, #32]
    ldp q4, q5, [\t, #64]
    ldp q6, q7, [\t, #96]
    ldp q8, q9, [\t, #128]
    ldp q10, q11, [\t, #160]
    ldp q12, q13, [\t, #192]
    ldp q14, q15, [\t, #224]
    ldp q16, q17, [\t, #256]
    ldp q18, q19, [\t, #288]
    ldp q20, q21, [\t, #320]
    ldp q22, q23, [\t, #352]
    ldp q24, q25, [\t, #384]
    ldp q26, q27, [\t, #416]
    ldp q28, q29, [\t, #448]
    ldp q30, q31, [\t, #480]
.endm
// x0-x15, x18-x30 of the guest into the CPU \c (x16 / x17: the intra-call scratch registers, not kept)
.macro SAVE_X c
    stp x0, x1, [\c, #0]
    stp x2, x3, [\c, #16]
    stp x4, x5, [\c, #32]
    stp x6, x7, [\c, #48]
    stp x8, x9, [\c, #64]
    stp x10, x11, [\c, #80]
    stp x12, x13, [\c, #96]
    stp x14, x15, [\c, #112]
    stp x18, x19, [\c, #144]
    stp x20, x21, [\c, #160]
    stp x22, x23, [\c, #176]
    stp x24, x25, [\c, #192]
    stp x26, x27, [\c, #208]
    stp x28, x29, [\c, #224]
    str x30, [\c, #240]
.endm
// the guest's x0-x15, x18-x30 from the CPU \c (\c must be x16 or x17; x19 is loaded last of the callee-saved)
.macro LOAD_X c
    ldp x0, x1, [\c, #0]
    ldp x2, x3, [\c, #16]
    ldp x4, x5, [\c, #32]
    ldp x6, x7, [\c, #48]
    ldp x8, x9, [\c, #64]
    ldp x10, x11, [\c, #80]
    ldp x12, x13, [\c, #96]
    ldp x14, x15, [\c, #112]
    ldr x18, [\c, #144]
    ldp x20, x21, [\c, #160]
    ldp x22, x23, [\c, #176]
    ldp x24, x25, [\c, #192]
    ldp x26, x27, [\c, #208]
    ldp x28, x29, [\c, #224]
    ldr x30, [\c, #240]
    ldr x19, [\c, #152]
.endm

// void native_enter(NativeThread* t, uint64_t addr): call the guest function at addr with t->cpu's registers. The
// guest gets x19 = t (callee-saved: it is still there when the function returns to native_exit); the CPU's own x19 is
// kept on this stack. Nesting (a gate's C calling the game again) keeps the outer host sp / x18 on this stack too.
    .globl native_enter
    .hidden native_enter
    .type native_enter, %function
native_enter:
    stp x29, x30, [sp, #-192]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    stp x25, x26, [sp, #64]
    stp x27, x28, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    ldp x2, x3, [x0, #T_HOST_SP]    // the outer host sp / x18
    stp x2, x3, [sp, #160]
    ldr x17, [x0, #T_CPU]
    ldr x2, [x17, #152]             // the CPU's x19
    str x2, [sp, #176]
    mov x2, sp
    stp x2, x18, [x0, #T_HOST_SP]
    mov x16, x1
    ldr x2, [x0, #T_NZCV]
    msr nzcv, x2
    LOAD_Q x17, x2
    ldr x2, [x17, #C_SP]
    mov sp, x2
    mov x19, x0                     // the guest gets t in x19 (the CPU's own x19 is on the host stack)
    ldp x2, x3, [x17, #16]
    ldp x4, x5, [x17, #32]
    ldp x6, x7, [x17, #48]
    ldp x8, x9, [x17, #64]
    ldp x10, x11, [x17, #80]
    ldp x12, x13, [x17, #96]
    ldp x14, x15, [x17, #112]
    ldr x18, [x17, #144]
    ldp x20, x21, [x17, #160]
    ldp x22, x23, [x17, #176]
    ldp x24, x25, [x17, #192]
    ldp x26, x27, [x17, #208]
    ldp x28, x29, [x17, #224]
    ldp x0, x1, [x17, #0]
    adr x30, native_exit
    br x16
native_exit:                        // the guest function returned: x19 = t
    ldr x16, [x19, #T_CPU]
    stp x0, x1, [x16, #0]
    stp x2, x3, [x16, #16]
    stp x4, x5, [x16, #32]
    stp x6, x7, [x16, #48]
    stp x8, x9, [x16, #64]
    stp x10, x11, [x16, #80]
    stp x12, x13, [x16, #96]
    stp x14, x15, [x16, #112]
    str x18, [x16, #144]
    stp x20, x21, [x16, #160]
    stp x22, x23, [x16, #176]
    stp x24, x25, [x16, #192]
    stp x26, x27, [x16, #208]
    stp x28, x29, [x16, #224]
    mov x0, sp
    str x0, [x16, #C_SP]
    mrs x0, nzcv
    str x0, [x19, #T_NZCV]
    SAVE_Q x16, x0
    ldp x2, x18, [x19, #T_HOST_SP]
    mov sp, x2
    ldr x0, [sp, #176]
    str x0, [x16, #152]             // the CPU's x19 back
    ldp x2, x3, [sp, #160]
    stp x2, x3, [x19, #T_HOST_SP]   // the outer host sp / x18 back
    ldp x19, x20, [sp, #16]
    ldp x21, x22, [sp, #32]
    ldp x23, x24, [sp, #48]
    ldp x25, x26, [sp, #64]
    ldp x27, x28, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    ldp x29, x30, [sp], #192
    ret
    .size native_enter, . - native_enter

// A runtime (HLE) function called by the game: its address is a 16-byte slot of the thunk region that sets w17 to its
// index and comes here. A function call: x9-x17 are free (caller-saved), x30 is the return into the game.
    .globl native_hle_gate
    .hidden native_hle_gate
    .type native_hle_gate, %function
native_hle_gate:
    LOOKUP x16, x9, x10
    ldr x9, [x16, #T_CPU]
    SAVE_X x9
    mov x10, sp
    str x10, [x9, #C_SP]
    mrs x10, nzcv
    str x10, [x16, #T_NZCV]
    SAVE_Q x9, x10
    mov x19, x16                    // t, across the C call
    ldp x10, x18, [x16, #T_HOST_SP]
    mov sp, x10
    mov x0, x16
    mov w1, w17
    bl native_hle_c
back_to_guest:                      // x19 = t; the CPU's registers (as the C side left them) into the guest
    ldr x17, [x19, #T_CPU]
    ldr x10, [x19, #T_NZCV]
    msr nzcv, x10
    LOAD_Q x17, x10
    ldr x10, [x17, #C_SP]
    mov sp, x10
    ldr x16, [x19, #T_TAIL]         // a hook's tail call (native_tail_call): continue there, x30 still the caller
    str xzr, [x19, #T_TAIL]
    LOAD_X x17
    cbnz x16, 3f
    ret
3:  br x16
    .size native_hle_gate, . - native_hle_gate

// svc #n, from its stub (native_arm64.cpp stub_svc): the stub keeps x16, x17, x30 in a 48-byte frame under the guest's
// sp and comes here with x17 = n (blr: x30 = back into the stub). Every other register is the guest's and is kept,
// as Horizon's svcs keep everything but their outputs (which the C side writes into the CPU).
    .globl native_svc_gate
    .hidden native_svc_gate
    .type native_svc_gate, %function
native_svc_gate:
    stp x9, x10, [sp, #-16]!
    LOOKUP x16, x9, x10
    str x17, [x16, #T_IMM]
    str x30, [x16, #T_RET]
    ldr x17, [x16, #T_CPU]
    ldp x9, x10, [sp], #16
    stp x0, x1, [x17, #0]
    stp x2, x3, [x17, #16]
    stp x4, x5, [x17, #32]
    stp x6, x7, [x17, #48]
    stp x8, x9, [x17, #64]
    stp x10, x11, [x17, #80]
    stp x12, x13, [x17, #96]
    stp x14, x15, [x17, #112]
    stp x18, x19, [x17, #144]
    stp x20, x21, [x17, #160]
    stp x22, x23, [x17, #176]
    stp x24, x25, [x17, #192]
    stp x26, x27, [x17, #208]
    stp x28, x29, [x17, #224]
    ldr x10, [sp, #16]              // the guest's x30, in the stub's frame
    str x10, [x17, #240]
    add x10, sp, #48                // the guest's sp: above the stub's frame
    str x10, [x17, #C_SP]
    mrs x10, nzcv
    str x10, [x16, #T_NZCV]
    SAVE_Q x17, x10
    mov x19, x16
    ldp x10, x18, [x16, #T_HOST_SP]
    mov sp, x10
    mov x0, x16
    bl native_svc_c
    ldr x17, [x19, #T_CPU]
    ldr x10, [x19, #T_NZCV]
    msr nzcv, x10
    LOAD_Q x17, x10
    ldr x10, [x17, #C_SP]
    sub x10, x10, #48               // back to the stub's frame
    mov sp, x10
    ldr x16, [x19, #T_RET]
    ldp x0, x1, [x17, #0]
    ldp x2, x3, [x17, #16]
    ldp x4, x5, [x17, #32]
    ldp x6, x7, [x17, #48]
    ldp x8, x9, [x17, #64]
    ldp x10, x11, [x17, #80]
    ldp x12, x13, [x17, #96]
    ldp x14, x15, [x17, #112]
    ldr x18, [x17, #144]
    ldp x20, x21, [x17, #160]
    ldp x22, x23, [x17, #176]
    ldp x24, x25, [x17, #192]
    ldp x26, x27, [x17, #208]
    ldp x28, x29, [x17, #224]
    ldr x19, [x17, #152]
    br x16                          // into the stub, which restores x16, x17, x30
    .size native_svc_gate, . - native_svc_gate

// TLS helpers for the stubs of mrs / msr tpidr_el0 and mrs tpidrro_el0 (blr from the stub, which saved x16, x17,
// x30): x17 = the field's offset in the CPU. Load: x16 = the field. Store: the field = x16. Only x16 / x17 change.
    .globl native_tls_load
    .hidden native_tls_load
    .type native_tls_load, %function
native_tls_load:
    stp x9, x10, [sp, #-16]!
    LOOKUP x16, x9, x10
    ldr x16, [x16, #T_CPU]
    ldr x16, [x16, x17]
    ldp x9, x10, [sp], #16
    ret
    .size native_tls_load, . - native_tls_load

    .globl native_tls_store
    .hidden native_tls_store
    .type native_tls_store, %function
native_tls_store:
    stp x9, x10, [sp, #-16]!
    mov x9, x16                     // the value (LOOKUP takes x16)
    stp x9, x17, [sp, #-16]!
    LOOKUP x16, x9, x10
    ldr x16, [x16, #T_CPU]
    ldp x9, x17, [sp], #16
    str x9, [x16, x17]
    ldp x9, x10, [sp], #16
    ret
    .size native_tls_store, . - native_tls_store
#endif
