// How far a shader reads into each uniform block it binds (nvn_pipeline.h, uniform_read_end): the bytes the bound data
// has to be padded to so that reads past the block's bound size see zeros, as on Maxwell (nvn_sets.cpp).
//
// The offline translator (Ryujinx) declares each constant bank as a block of 4096 vec4 and reads it with
// OpAccessChain(block, 0, vec4 index[, component]). With every index a constant, the last vec4 a shader can touch is
// known: the copy is padded to its end instead of 4 KB. Measured on the A32 stand-in (a32-performance-0212.md): the
// 4 KB pad of every bound block was most of the 10-14 MB copied into the upload ring per frame. A block read with a
// computed index, loaded whole, or reached any other way gets 64 KB (the old rule for indexed banks), so nothing reads
// past what is zero-filled. NX_UNIFORM_PAD_4K=1: the old 4 KB minimum for every block.
#include <cstdlib>
#include <map>
#include <mutex>
#include <vector>

#include "nvn_pipeline.h"

namespace nx::nvn {

namespace {

enum : uint32_t {
    OpConstant = 43, OpVariable = 59, OpLoad = 61, OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71,
    DecorationBinding = 33, DecorationDescriptorSet = 34, StorageUniform = 2,
};

struct Extents {
    std::map<uint32_t, uint32_t> end;  // (set << 16 | binding) -> bytes read from the start (0x10000: unknown)
};

Extents analyse(const std::vector<uint32_t>& in) {
    std::map<uint32_t, uint32_t> constant, binding, set;  // id -> value; variable -> binding / set
    std::map<uint32_t, bool> uniform_var;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        if (!len || i + len > in.size()) break;
        const uint32_t* w = &in[i];
        if (op == OpConstant && len == 4) constant[w[2]] = w[3];
        if (op == OpDecorate && len >= 4 && w[2] == DecorationBinding) binding[w[1]] = w[3];
        if (op == OpDecorate && len >= 4 && w[2] == DecorationDescriptorSet) set[w[1]] = w[3];
        if (op == OpVariable && len >= 4 && w[3] == StorageUniform) uniform_var[w[2]] = true;
        i += len;
    }
    Extents e;
    auto key = [&](uint32_t var) { return (set.count(var) ? set[var] : 0) << 16 | (binding.count(var) ? binding[var] : 0); };
    for (auto& [var, _] : uniform_var) e.end[key(var)] = 16;
    auto grow = [&](uint32_t var, uint32_t bytes) {
        uint32_t& v = e.end[key(var)];
        if (bytes > v) v = bytes;
    };
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16, op = in[i] & 0xffff;
        if (!len || i + len > in.size()) break;
        const uint32_t* w = &in[i];
        if ((op == OpAccessChain || op == OpInBoundsAccessChain) && len >= 4 && uniform_var.count(w[3])) {
            // OpAccessChain result-type result base idx0 idx1 [idx2]: the vec4 index is idx1
            if (len >= 6 && constant.count(w[4]) && constant.count(w[5]))
                grow(w[3], (constant[w[5]] + 1) * 16);
            else
                grow(w[3], 0x10000);
        } else if (op == OpLoad && len >= 4 && uniform_var.count(w[3])) {
            grow(w[3], 0x10000);  // the whole block loaded
        }
        i += len;
    }
    for (auto& [k, v] : e.end)
        if (v > 0x10000) v = 0x10000;
    return e;
}

}  // namespace

uint32_t uniform_read_end(const ShaderInfo* s, uint32_t set, uint32_t binding) {
    static const bool old = std::getenv("NX_UNIFORM_PAD_4K") != nullptr;
    if (old) return 0x1000;
    static std::mutex lock;
    static std::map<const ShaderInfo*, Extents> cache;
    std::lock_guard lk(lock);
    auto it = cache.find(s);
    if (it == cache.end()) it = cache.emplace(s, analyse(s->spirv)).first;
    auto b = it->second.end.find(set << 16 | binding);
    return b == it->second.end.end() ? 0x10000 : b->second;
}

}  // namespace nx::nvn
