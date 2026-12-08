// SPV_EXT_fragment_shader_interlock declared but not used. All 2,909 translated shaders that mention it (54% of the 5,402)
// declare OpCapability FragmentShaderPixelInterlockEXT and OpExtension "SPV_EXT_fragment_shader_interlock" and then use
// neither OpBegin/EndInvocationInterlockEXT nor an interlock execution mode (checked over the whole set). A capability
// without its extension and feature enabled makes the module invalid: Adreno forgives it, a stricter compiler may refuse
// it or compile it wrongly (a suspect for the all-green scene on the Samsung Xclipse 540). The declaration goes away
// whenever the module does not really use interlock; a module that does keeps it only if the device enabled the
// feature (nvn_vk.cpp), else the capability, extension, execution modes and Begin/EndInvocationInterlock instructions
// all go (no per-pixel ordering of overlapping fragments). Ids and the id bound are untouched.
// NX_STRIP_INTERLOCK=0: never touched; =1: also strip a module that really uses it.
#include <cstdlib>
#include <cstring>

#include "nvn_pipeline.h"

namespace nx::nvn {

namespace {

enum : uint32_t {
    OpExtension = 10, OpExecutionMode = 16, OpCapability = 17, OpBeginInvocationInterlockEXT = 5364,
    OpEndInvocationInterlockEXT = 5365,
    CapSampleInterlock = 5363, CapPixelInterlock = 5378, CapShadingRateInterlock = 5372,
    ModeSampleInterlockOrdered = 5368, ModeSampleInterlockUnordered = 5369, ModePixelInterlockOrdered = 5366,
    ModePixelInterlockUnordered = 5367, ModeShadingRateInterlockOrdered = 5370, ModeShadingRateInterlockUnordered = 5371,
};

bool interlock_cap(uint32_t c) { return c == CapSampleInterlock || c == CapPixelInterlock || c == CapShadingRateInterlock; }
bool interlock_mode(uint32_t m) {
    return m == ModeSampleInterlockOrdered || m == ModeSampleInterlockUnordered || m == ModePixelInterlockOrdered ||
           m == ModePixelInterlockUnordered || m == ModeShadingRateInterlockOrdered ||
           m == ModeShadingRateInterlockUnordered;
}

}  // namespace

bool strip_interlock_wanted() {
    static const bool off = [] {
        const char* e = std::getenv("NX_STRIP_INTERLOCK");
        return e && e[0] == '0';
    }();
    return !off;
}

// True (and `out` filled) if the module used interlock.
bool strip_interlock(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    if (in.size() < 5) return false;
    // Does the module really use interlock (an instruction or an execution mode)?
    bool used = false;
    for (size_t i = 5; i < in.size();) {
        const uint32_t op = in[i] & 0xffff, len = in[i] >> 16;
        if (len == 0 || i + len > in.size()) return false;
        used |= op == OpBeginInvocationInterlockEXT || op == OpEndInvocationInterlockEXT ||
                (op == OpExecutionMode && len >= 3 && interlock_mode(in[i + 2]));
        i += len;
    }
    static const bool force = [] {
        const char* e = std::getenv("NX_STRIP_INTERLOCK");
        return e && e[0] == '1';
    }();
    if (used && pixel_interlock_available() && !force) return false;  // the device has what it needs
    out.assign(in.begin(), in.begin() + 5);
    bool changed = false;
    for (size_t i = 5; i < in.size();) {
        const uint32_t op = in[i] & 0xffff, len = in[i] >> 16;
        bool drop = false;
        if (op == OpCapability && interlock_cap(in[i + 1])) drop = true;
        else if (op == OpExecutionMode && len >= 3 && interlock_mode(in[i + 2])) drop = true;
        else if (op == OpBeginInvocationInterlockEXT || op == OpEndInvocationInterlockEXT) drop = true;
        else if (op == OpExtension) {
            const char* name = reinterpret_cast<const char*>(&in[i + 1]);
            drop = std::strncmp(name, "SPV_EXT_fragment_shader_interlock", 34) == 0;
        }
        if (drop) changed = true;
        else out.insert(out.end(), in.begin() + i, in.begin() + i + len);
        i += len;
    }
    return changed;
}

}  // namespace nx::nvn
