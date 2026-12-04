// Subgroup shuffles as quad broadcasts, for devices with quad operations but no shuffle (the Galaxy A32's Mali-G52:
// "operations: basic vote arith ballot clustered quad", 2026-12-02).
//
// The offline translator (Ryujinx) emits Maxwell's SHFL as OpGroupNonUniformShuffle(value, id) in a helper; 64 of the
// 251 shaders of the full game use it, the fragment ones for derivative tricks (TextMeshPro's SDF text edges among
// them). The Mali compiler takes the module without complaint, but the shuffle does not do what it should: the HUD and
// in-world text drew as solid white / red blocks. The id the helper computes keeps the invocation's own bits above the
// segment mask: for the quad patterns (mask 0x1c) the lane read is in the invocation's own quad, so
//   shuffle(v, id) == quadBroadcast(v, id & 3)
// and quadBroadcast needs a constant index before SPIR-V 1.5: four broadcasts and a select on id & 3. A shuffle across
// quads (not seen in these shaders' patterns) would read the wrong lane instead of an undefined one.
// NX_SHUFFLE_QUAD=0 / 1 overrides the device check (nvn_spirv_patch.cpp, patched_spirv).
#include <cstdint>
#include <map>
#include <vector>

// (declared in nvn_pipeline.h; nothing else of it needed here)

namespace nx::nvn {

namespace {
enum : uint32_t {
    OpTypeBool = 20, OpTypeInt = 21, OpConstant = 43, OpFunction = 54, OpCapability = 17, OpSelect = 169,
    OpIEqual = 170, OpBitwiseAnd = 199, OpGroupNonUniformShuffle = 345, OpGroupNonUniformQuadBroadcast = 365,
    CapShuffle = 65, CapQuad = 68,
};
uint32_t word(uint32_t op, uint32_t len) { return len << 16 | op; }
}  // namespace

bool shuffle_to_quad(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    if (in.size() < 5) return false;
    uint32_t bound = in[3];
    uint32_t bool_t = 0, uint_t = 0;
    bool any = false, has_quad = false;
    std::map<uint32_t, uint32_t> const_val, const_type;  // id -> value / type
    std::map<uint32_t, uint32_t> uint_const;             // value -> id (32-bit unsigned)
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        if (!len || i + len > in.size()) return false;
        const uint32_t* w = &in[i];
        if (op == OpTypeBool) bool_t = w[1];
        if (op == OpTypeInt && len == 4 && w[2] == 32 && w[3] == 0) uint_t = w[1];
        if (op == OpConstant && len == 4) const_val[w[2]] = w[3], const_type[w[2]] = w[1];
        if (op == OpCapability && w[1] == CapQuad) has_quad = true;
        if (op == OpGroupNonUniformShuffle) any = true;
        i += len;
    }
    if (!any || !uint_t) return false;
    for (auto& [id, v] : const_val)
        if (const_type[id] == uint_t && v <= 3 && !uint_const.count(v)) uint_const[v] = id;
    // what has to be declared before the first function
    std::vector<uint32_t> decl;
    if (!bool_t) bool_t = bound++, decl.insert(decl.end(), {word(OpTypeBool, 2), bool_t});
    for (uint32_t v = 0; v <= 3; v++)
        if (!uint_const.count(v)) {
            uint32_t id = bound++;
            uint_const[v] = id;
            decl.insert(decl.end(), {word(OpConstant, 4), uint_t, id, v});
        }
    out.assign(in.begin(), in.begin() + 5);
    bool decl_done = false;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        const uint32_t* w = &in[i];
        if (op == OpCapability && w[1] == CapShuffle) {
            if (!has_quad) out.insert(out.end(), {word(OpCapability, 2), CapQuad}), has_quad = true;
        } else if (op == OpFunction && !decl_done) {
            out.insert(out.end(), decl.begin(), decl.end());
            decl_done = true;
            out.insert(out.end(), w, w + len);
        } else if (op == OpGroupNonUniformShuffle && len == 6) {
            // %r = OpGroupNonUniformShuffle %T %scope %v %id
            const uint32_t T = w[1], r = w[2], scope = w[3], v = w[4], id = w[5];
            uint32_t lo = bound++, b[4], e[4], s[4];
            out.insert(out.end(), {word(OpBitwiseAnd, 5), uint_t, lo, id, uint_const[3]});
            for (uint32_t k = 0; k < 4; k++) {
                b[k] = bound++;
                out.insert(out.end(), {word(OpGroupNonUniformQuadBroadcast, 6), T, b[k], scope, v, uint_const[k]});
            }
            uint32_t acc = b[0];
            for (uint32_t k = 1; k < 4; k++) {
                e[k] = bound++;
                s[k] = k == 3 ? r : bound++;
                out.insert(out.end(), {word(OpIEqual, 5), bool_t, e[k], lo, uint_const[k]});
                out.insert(out.end(), {word(OpSelect, 6), T, s[k], e[k], b[k], acc});
                acc = s[k];
            }
        } else {
            out.insert(out.end(), w, w + len);
        }
        i += len;
    }
    out[3] = bound;
    return decl_done;
}

}  // namespace nx::nvn
