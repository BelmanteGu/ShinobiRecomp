"""Instructions the earlier games never used (first seen in Castlevania, SDK 19 / Unity 2022 / Burst): saturating
shifts and abs, insert shifts, high-half narrowing adds, bit clear, long multiply-negate, and the no-ops csdb/stg.
Mixed into emit.Emitter (split from emit.py, 700-line rule)."""

from capstone import arm64_const as A

from .emit import u  # noqa: F401


class SatOps:
    # ---- saturating shifts / abs ------------------------------------------------------------------------------

    def sat_shift(self, i, ops, rnd):
        bits = self.vinfo(ops[0])[0]
        if ops[2].type == A.ARM64_OP_IMM:
            # vector or scalar by immediate: v_bin needs a register operand, so build the loop here
            bits, n = self.vinfo(ops[0])
            d, a = self.regop(i, ops[0]), self.regop(i, ops[1])
            return (f"{{ nx::V128 S = c.v[{a.n}]; nx::V128 r = nx::vzero(); for (int k = 0; k < {n}; k++) "
                    f"r.s{bits}[k] = nx::sqshl<int{bits}_t>(S.s{bits}[k], {ops[2].imm}); c.v[{d.n}] = r; }}")
        return self.v_bin(i, ops, f"nx::sqshl<int{bits}_t>(a, int8_t(S1.u{bits}[k]){', true' if rnd else ''})",
                          signed=True)

    def i_sqshl(self, f, i, ops):
        return self.sat_shift(i, ops, False)

    def i_sqrshl(self, f, i, ops):
        return self.sat_shift(i, ops, True)

    def i_sqabs(self, f, i, ops):
        bits = self.vinfo(ops[0])[0]
        return self.v_un(i, ops, f"a == std::numeric_limits<int{bits}_t>::min() ? std::numeric_limits<int{bits}_t>::max() "
                                 f": (a < 0 ? -a : a)", signed=True)

    def i_sqneg(self, f, i, ops):
        bits = self.vinfo(ops[0])[0]
        return self.v_un(i, ops, f"a == std::numeric_limits<int{bits}_t>::min() ? std::numeric_limits<int{bits}_t>::max() : -a",
                         signed=True)

    def i_saddlv(self, f, i, ops):
        d, a = self.regop(i, ops[0]), self.regop(i, ops[1])
        bits, n = self.vinfo(ops[1])
        return (f"{{ int64_t s_ = 0; for (int k = 0; k < {n}; k++) s_ += c.v[{a.n}].s{bits}[k]; "
                f"nx::V128 r = nx::vzero(); r.s{bits * 2}[0] = int{bits * 2}_t(s_); c.v[{d.n}] = r; }}")

    # ---- insert shifts (keep the destination bits the shift does not reach) --------------------------------------

    def i_sli(self, f, i, ops):
        bits, n = self.vinfo(ops[0])
        sh = ops[2].imm
        mask = (1 << sh) - 1
        return self.v_shift_imm(i, ops, f"({{a}} << {sh}) | ({{o}} & {mask:#x}ull)", acc=True)

    def i_sri(self, f, i, ops):
        bits, n = self.vinfo(ops[0])
        sh = ops[2].imm
        if sh >= bits:
            return "(void)0;"
        keep = ((1 << bits) - 1) ^ (((1 << bits) - 1) >> sh)
        return self.v_shift_imm(i, ops, f"({{a}} >> {sh}) | ({{o}} & {keep:#x}ull)", acc=True)

    # ---- add/sub returning the high half, narrowed ----------------------------------------------------------------

    def high_narrow(self, i, ops, op, rnd):
        dbits, n = self.vinfo(ops[0])
        hi = i.mnemonic.endswith("2")
        sbits = dbits * 2
        d, a, b = (self.regop(i, o) for o in ops[:3])
        cnt = n // 2 if hi else n
        base = n // 2 if hi else 0
        add = f" + (uint64_t(1) << {dbits - 1})" if rnd else ""
        init = f"c.v[{d.n}]" if hi else "nx::vzero()"
        return (f"{{ nx::V128 A_ = c.v[{a.n}], B_ = c.v[{b.n}]; nx::V128 r = {init}; for (int k = 0; k < {cnt}; k++) "
                f"r.u{dbits}[{base} + k] = uint{dbits}_t(uint{sbits}_t(uint64_t(A_.u{sbits}[k]) {op} uint64_t(B_.u{sbits}[k]){add}) "
                f">> {dbits}); c.v[{d.n}] = r; }}")

    def i_addhn(self, f, i, ops):
        return self.high_narrow(i, ops, "+", False)

    i_addhn2 = i_addhn

    def i_raddhn(self, f, i, ops):
        return self.high_narrow(i, ops, "+", True)

    i_raddhn2 = i_raddhn

    def i_subhn(self, f, i, ops):
        return self.high_narrow(i, ops, "-", False)

    i_subhn2 = i_subhn

    def i_rsubhn(self, f, i, ops):
        return self.high_narrow(i, ops, "-", True)

    i_rsubhn2 = i_rsubhn

    # ---- integer ------------------------------------------------------------------------------------------------

    def i_bfc(self, f, i, ops):
        d = self.regop(i, ops[0])
        lsb, width = ops[1].imm, ops[2].imm
        mask = ((1 << width) - 1) << lsb
        return d.w(f"{u(d.bits)}({d.r()} & ~{u(d.bits)}({mask:#x}ull))")

    def i_umnegl(self, f, i, ops):
        d = self.regop(i, ops[0])
        n, m = (self.regop(i, o).r() for o in ops[1:3])
        return d.w(f"uint64_t(0 - uint64_t(uint32_t({n})) * uint64_t(uint32_t({m})))")

    def i_smnegl(self, f, i, ops):
        d = self.regop(i, ops[0])
        n, m = (self.regop(i, o).r() for o in ops[1:3])
        return d.w(f"uint64_t(0 - uint64_t(int64_t(int32_t({n})) * int64_t(int32_t({m}))))")

    # csdb: speculation barrier; stg: store an MTE allocation tag (the Switch has no MTE). Neither changes state here.
    def i_csdb(self, f, i, ops):
        return "(void)0;"

    i_stg = i_csdb
