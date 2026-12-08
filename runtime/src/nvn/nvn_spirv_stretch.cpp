// Ultra wide: the UI the game lays out for 16:9 stretched to the window's width. With the display size wider than 16:9
// (games/<game>/display_size.cpp) the scene follows the wider view, but a Unity game whose UI is built for 16:9 still
// places full-screen elements (a damage vignette, the dark backdrop of dialogues, cinematic bars, a level's title
// panel) between the 16:9 edges: clip-space x = +-k, k = (16/9) / (the window's aspect). Those edges are moved to
// +-1 in the vertex shaders of draws into a window texture (the UI pass: the scene reaches the window as one blit
// whose vertices lie at +-1 and beyond, untouched): an element spanning 16:9 now spans the screen, and everything
// laid out inside (text, the HUD's icons) keeps its shape. NX_UI_STRETCH=0 turns it off.
//
// Before each return of the vertex entry point: x = |x - k w| < e |w| ? w : |x + k w| < e |w| ? -w : x.
#include <cstdlib>
#include <cstring>
#include <map>

#include "nvn_pipeline.h"

namespace nx::nvn {

namespace {

enum : uint32_t {
    OpEntryPoint = 15, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypePointer = 32,
    OpConstant = 43, OpFunction = 54, OpFunctionEnd = 56, OpVariable = 59, OpLoad = 61, OpStore = 62,
    OpAccessChain = 65, OpDecorate = 71, OpMemberDecorate = 72, OpCompositeExtract = 81, OpCompositeInsert = 82,
    OpFNegate = 127, OpFAdd = 129, OpFSub = 131, OpFMul = 133, OpSelect = 169, OpFOrdLessThan = 184, OpReturn = 253,
    DecorationBuiltIn = 11, BuiltInPosition = 0, StorageOutput = 3, ModelVertex = 0,
};

struct Inst {
    size_t at;
    uint32_t op, len;
};

constexpr float kTolerance = 0.004f;  // in clip x over w: ~2 pixels at 1160 wide; the UI's own edges are exact

}  // namespace

bool patch_stretch_x(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, float k) {
    if (in.size() < 5 || !(k > 0.f && k < 1.f)) return false;
    std::vector<Inst> insts;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    uint32_t bound = in[3], entry = 0, f32 = 0, u32 = 0, v4f = 0, ptr_v4f = 0, boolean = 0, zero = 0;
    uint32_t block = 0, member = 0, position_var = 0;
    std::map<uint32_t, uint32_t> output_ptr;  // Output pointer type -> pointee
    size_t first_function = in.size();
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpEntryPoint && n.len >= 3 && w[1] == ModelVertex && !entry) entry = w[2];
        else if (n.op == OpMemberDecorate && n.len >= 5 && w[3] == DecorationBuiltIn && w[4] == BuiltInPosition)
            block = w[1], member = w[2];
        else if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationBuiltIn && w[3] == BuiltInPosition)
            position_var = w[1];
        else if (n.op == OpTypeBool && n.len == 2) boolean = w[1];
        else if (n.op == OpTypeFloat && n.len == 3 && w[2] == 32) f32 = w[1];
        else if (n.op == OpTypeInt && n.len == 4 && w[2] == 32 && w[3] == 0) u32 = w[1];
        else if (n.op == OpTypeVector && n.len == 4 && f32 && w[2] == f32 && w[3] == 4) v4f = w[1];
        else if (n.op == OpTypePointer && n.len == 4 && w[2] == StorageOutput) {
            if (v4f && w[3] == v4f) ptr_v4f = w[1];
            output_ptr[w[1]] = w[3];
        } else if (n.op == OpConstant && n.len == 4 && u32 && w[1] == u32 && w[3] == member) {
            zero = w[2];
        } else if (n.op == OpFunction && first_function == in.size()) {
            first_function = n.at;
        }
    }
    if (!entry || !f32 || !v4f) return false;
    uint32_t var = 0;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op != OpVariable || n.len < 4 || w[3] != StorageOutput) continue;
        auto p = output_ptr.find(w[1]);
        if (p == output_ptr.end()) continue;
        if (block && p->second == block) var = w[2];
        if (!block && w[2] == position_var && p->second == v4f) var = w[2];
    }
    if (!var) return false;

    auto bits = [](float f) {
        uint32_t u;
        std::memcpy(&u, &f, 4);
        return u;
    };
    std::vector<uint32_t> globals;
    if (!ptr_v4f) ptr_v4f = bound++, globals.insert(globals.end(), {(4u << 16) | OpTypePointer, ptr_v4f, StorageOutput, v4f});
    if (block) {
        if (!u32) u32 = bound++, globals.insert(globals.end(), {(4u << 16) | OpTypeInt, u32, 32, 0});
        if (!zero) zero = bound++, globals.insert(globals.end(), {(4u << 16) | OpConstant, u32, zero, member});
    }
    if (!boolean) boolean = bound++, globals.insert(globals.end(), {(2u << 16) | OpTypeBool, boolean});
    uint32_t ck = bound++, ce = bound++;
    globals.insert(globals.end(), {(4u << 16) | OpConstant, f32, ck, bits(k)});
    globals.insert(globals.end(), {(4u << 16) | OpConstant, f32, ce, bits(kTolerance * kTolerance)});

    out.assign(in.begin(), in.begin() + 5);
    uint32_t function = 0;
    int returns = 0;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.at == first_function) out.insert(out.end(), globals.begin(), globals.end());
        if (n.op == OpFunction) function = w[2];
        if (n.op == OpReturn && function == entry) {
            uint32_t p = var;
            if (block) {
                p = bound++;
                out.insert(out.end(), {(5u << 16) | OpAccessChain, ptr_v4f, p, var, zero});
            }
            uint32_t v = bound++, x = bound++, ww = bound++, kw = bound++, d1 = bound++, s1 = bound++, d2 = bound++;
            uint32_t s2 = bound++, w2 = bound++, tol = bound++, hp = bound++, hn = bound++, nw = bound++, t1 = bound++;
            uint32_t x2 = bound++, r = bound++;
            out.insert(out.end(), {(4u << 16) | OpLoad, v4f, v, p});
            out.insert(out.end(), {(5u << 16) | OpCompositeExtract, f32, x, v, 0});
            out.insert(out.end(), {(5u << 16) | OpCompositeExtract, f32, ww, v, 3});
            out.insert(out.end(), {(5u << 16) | OpFMul, f32, kw, ww, ck});
            out.insert(out.end(), {(5u << 16) | OpFSub, f32, d1, x, kw});
            out.insert(out.end(), {(5u << 16) | OpFMul, f32, s1, d1, d1});
            out.insert(out.end(), {(5u << 16) | OpFAdd, f32, d2, x, kw});
            out.insert(out.end(), {(5u << 16) | OpFMul, f32, s2, d2, d2});
            out.insert(out.end(), {(5u << 16) | OpFMul, f32, w2, ww, ww});
            out.insert(out.end(), {(5u << 16) | OpFMul, f32, tol, w2, ce});
            out.insert(out.end(), {(5u << 16) | OpFOrdLessThan, boolean, hp, s1, tol});
            out.insert(out.end(), {(5u << 16) | OpFOrdLessThan, boolean, hn, s2, tol});
            out.insert(out.end(), {(4u << 16) | OpFNegate, f32, nw, ww});
            out.insert(out.end(), {(6u << 16) | OpSelect, f32, t1, hn, nw, x});
            out.insert(out.end(), {(6u << 16) | OpSelect, f32, x2, hp, ww, t1});
            out.insert(out.end(), {(6u << 16) | OpCompositeInsert, v4f, r, x2, v, 0});
            out.insert(out.end(), {(3u << 16) | OpStore, p, r});
            returns++;
        }
        if (n.op == OpFunctionEnd) function = 0;
        out.insert(out.end(), w, w + n.len);
    }
    if (!returns) return false;
    out[3] = bound;
    return true;
}

// The key's ui_stretch for a draw into `color_target` (width x height): k as float bits when it is a window texture
// wider than 16:9, else 0.
uint32_t ui_stretch_for(uint64_t color_target, uint32_t width, uint32_t height) {
    static const bool on = [] {
        const char* e = std::getenv("NX_UI_STRETCH");
        return !(e && e[0] == '0');
    }();
    if (!on || !height || !is_window_texture(color_target)) return 0;
    float aspect = float(width) / float(height);
    if (aspect < 16.f / 9.f + 0.01f) return 0;
    float k = (16.f / 9.f) / aspect;
    uint32_t u;
    std::memcpy(&u, &k, 4);
    return u;
}

}  // namespace nx::nvn
