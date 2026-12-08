// Subgroup capabilities declared but not used. All 5,402 translated shaders declare OpCapability GroupNonUniformVote,
// Ballot and Shuffle (the translator writes them whatever the code does) and only 253 fragment shaders (and one
// compute) execute a subgroup instruction, nearly all of them OpGroupNonUniformShuffle (checked over the whole set).
// A capability the device does not back (a Mali with no subgroup operations in the fragment stage, a Vulkan 1.1 driver
// that reports only basic ones) makes the module invalid or the pipeline fail, for 5,149 shaders that never needed it.
// Each capability goes unless an instruction or a subgroup built-in of the module needs it; the ones that stay are
// what the device must really offer (nvn_caps.cpp logs it). A module with a vendor subgroup instruction (KHR, 4421+)
// is left as it is. Ids and the id bound are untouched.
// NX_STRIP_SUBGROUP=0: never touched.
#include <cstdlib>

#include "nvn_pipeline.h"

namespace nx::nvn {

namespace {

enum : uint32_t {
    OpEntryPoint = 15, OpCapability = 17, OpDecorate = 71, OpMemberDecorate = 72,
    DecorationBuiltIn = 11,
    CapBasic = 61, CapVote = 62, CapArithmetic = 63, CapBallot = 64, CapShuffle = 65, CapShuffleRelative = 66,
    CapClustered = 67, CapQuad = 68,
};

// The capability an OpGroupNonUniform* instruction needs (0: not one; ~0u: a vendor instruction, leave the module).
uint32_t op_capability(uint32_t op) {
    if (op >= 4421 && op <= 4432) return ~0u;  // SubgroupBallotKHR, SubgroupFirstInvocationKHR, ...
    if (op < 333 || op > 366) return 0;
    if (op == 333) return CapBasic;
    if (op <= 336) return CapVote;
    if (op <= 344) return CapBallot;
    if (op <= 346) return CapShuffle;
    if (op <= 348) return CapShuffleRelative;
    if (op <= 364) return CapArithmetic;  // reductions: Clustered is kept with it, a cluster size is an operand
    return CapQuad;
}

// The capability a subgroup built-in needs (0: not one).
uint32_t builtin_capability(uint32_t builtin) {
    switch (builtin) {
        case 36: case 38: case 40: case 41: return CapBasic;  // SubgroupSize, NumSubgroups, SubgroupId, ...LocalInvocationId
        case 4416: case 4417: case 4418: case 4419: case 4420: return CapBallot;  // SubgroupEqMask .. LtMask
        default: return 0;
    }
}

bool group_cap(uint32_t c) { return c >= CapBasic && c <= CapQuad; }

}  // namespace

bool strip_subgroup_wanted() {
    static const bool off = [] {
        const char* e = std::getenv("NX_STRIP_SUBGROUP");
        return e && e[0] == '0';
    }();
    return !off;
}

// True (and `out` filled) if a declared subgroup capability was dropped.
bool strip_subgroup(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    if (in.size() < 5) return false;
    uint32_t needed = 0, declared = 0;  // bit (capability - 61)
    for (size_t i = 5; i < in.size();) {
        const uint32_t op = in[i] & 0xffff, len = in[i] >> 16;
        if (len == 0 || i + len > in.size()) return false;
        if (op == OpCapability && len >= 2 && group_cap(in[i + 1])) declared |= 1u << (in[i + 1] - CapBasic);
        uint32_t cap = op_capability(op);
        if (cap == ~0u) return false;
        if (op == OpDecorate && len >= 4 && in[i + 2] == DecorationBuiltIn) cap = builtin_capability(in[i + 3]);
        if (op == OpMemberDecorate && len >= 5 && in[i + 3] == DecorationBuiltIn) cap = builtin_capability(in[i + 4]);
        if (cap) {
            needed |= 1u << (cap - CapBasic);
            if (cap == CapArithmetic) needed |= 1u << (CapClustered - CapBasic);
        }
        i += len;
    }
    if (!declared) return false;
    // Something stays: keep the base capability declared with it, as the translator wrote it.
    if (needed) needed |= declared & (1u << (CapBasic - CapBasic));
    const uint32_t drop = declared & ~needed;
    if (!drop) return false;
    out.assign(in.begin(), in.begin() + 5);
    for (size_t i = 5; i < in.size();) {
        const uint32_t op = in[i] & 0xffff, len = in[i] >> 16;
        if (op == OpCapability && len >= 2 && group_cap(in[i + 1]) && (drop >> (in[i + 1] - CapBasic) & 1)) {
            i += len;
            continue;
        }
        out.insert(out.end(), in.begin() + i, in.begin() + i + len);
        i += len;
    }
    return true;
}

}  // namespace nx::nvn
