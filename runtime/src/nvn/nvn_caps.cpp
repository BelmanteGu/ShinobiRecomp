// What the device offers that the Android performance plan (docs/nvn/android-perf/PLAN.md, phase 0) decides on:
// descriptor and pipeline extensions (R3, P1), dynamic state, present timing (P2), and the memory types (R5: is there
// a host-cached one for reading compute results back). Logged once, when the device is made.
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>

#include "nvn_vk.h"

namespace nx::nvn {

using namespace nx::vk;

namespace {
DeviceLimits g_limits;

std::string subgroup_names(VkSubgroupFeatureFlags f) {
    static const std::pair<VkSubgroupFeatureFlagBits, const char*> names[] = {
        {VK_SUBGROUP_FEATURE_BASIC_BIT, "basic"},     {VK_SUBGROUP_FEATURE_VOTE_BIT, "vote"},
        {VK_SUBGROUP_FEATURE_ARITHMETIC_BIT, "arith"}, {VK_SUBGROUP_FEATURE_BALLOT_BIT, "ballot"},
        {VK_SUBGROUP_FEATURE_SHUFFLE_BIT, "shuffle"}, {VK_SUBGROUP_FEATURE_SHUFFLE_RELATIVE_BIT, "shuffle-rel"},
        {VK_SUBGROUP_FEATURE_CLUSTERED_BIT, "clustered"}, {VK_SUBGROUP_FEATURE_QUAD_BIT, "quad"},
    };
    std::string out;
    for (auto& [bit, name] : names)
        if (f & bit) out += (out.empty() ? "" : " ") + std::string(name);
    return out.empty() ? "none" : out;
}
}  // namespace

const DeviceLimits& device_limits() { return g_limits; }

// The limits the shaders and the descriptor code lean on, and the subgroup support the 253 shaders that shuffle need
// (the 5,149 that only declared the capability are stripped, nvn_spirv_subgroup.cpp). Logged with a warning where the
// device is below what the code assumes: the log of a phone that cannot run the game then says why.
void read_device_limits(VkPhysicalDevice physical) {
    VkPhysicalDeviceSubgroupProperties sg{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    p2.pNext = &sg;
    VkPhysicalDeviceProperties props{};
    if (p_vkGetPhysicalDeviceProperties2) {  // 1.1 core; null on a 1.0 instance
        p_vkGetPhysicalDeviceProperties2(physical, &p2);
        props = p2.properties;
        g_limits.subgroup_size = sg.subgroupSize;
        g_limits.subgroup_stages = sg.supportedStages;
        g_limits.subgroup_ops = sg.supportedOperations;
        g_limits.subgroup_known = true;
    } else {
        p_vkGetPhysicalDeviceProperties(physical, &props);
    }
    const VkPhysicalDeviceLimits& l = props.limits;
    g_limits.max_uniform_range = l.maxUniformBufferRange;
    g_limits.max_storage_range = l.maxStorageBufferRange;
    g_limits.per_stage_uniform = l.maxPerStageDescriptorUniformBuffers;
    g_limits.per_stage_storage = l.maxPerStageDescriptorStorageBuffers;
    g_limits.per_stage_sampled = l.maxPerStageDescriptorSampledImages;
    g_limits.per_stage_samplers = l.maxPerStageDescriptorSamplers;
    g_limits.per_stage_storage_images = l.maxPerStageDescriptorStorageImages;
    g_limits.shared_memory = l.maxComputeSharedMemorySize;
    log("nvn/vk: limits: uniform range %u, storage range %u, per stage: %u uniform %u storage %u sampled images %u samplers "
        "%u storage images, compute shared memory %u, bound sets %u, colour attachments %u, vertex bindings %u",
        l.maxUniformBufferRange, l.maxStorageBufferRange, l.maxPerStageDescriptorUniformBuffers,
        l.maxPerStageDescriptorStorageBuffers, l.maxPerStageDescriptorSampledImages, l.maxPerStageDescriptorSamplers,
        l.maxPerStageDescriptorStorageImages, l.maxComputeSharedMemorySize, l.maxBoundDescriptorSets,
        l.maxColorAttachments, l.maxVertexInputBindings);
    if (g_limits.subgroup_known) {
        std::string stages;
        if (sg.supportedStages & VK_SHADER_STAGE_VERTEX_BIT) stages += " vertex";
        if (sg.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT) stages += " fragment";
        if (sg.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) stages += " compute";
        log("nvn/vk: subgroup: size %u, stages%s, operations: %s", sg.subgroupSize, stages.empty() ? " none" : stages.c_str(),
            subgroup_names(sg.supportedOperations).c_str());
        if (!(sg.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT) || !(sg.supportedOperations & VK_SUBGROUP_FEATURE_SHUFFLE_BIT))
            log("nvn/vk: WARNING: the device runs no subgroup shuffle in the fragment stage: the 253 fragment shaders that "
                "shuffle (derivative tricks) may fail to compile; their pipelines are skipped");
    }
    // What the code does: a 64 KB range for the banks a shader indexes (nvn_sets.cpp), 32 KB of shared memory for
    // compute (nvn_spirv_patch.cpp), four descriptor sets, 16 vertex streams and attributes, up to 8 colour targets.
    if (l.maxUniformBufferRange < 0x10000)
        log("nvn/vk: WARNING: uniform range %u is below the 64 KB the indexed banks need: ranges are clamped, reads past "
            "it are out of bounds", l.maxUniformBufferRange);
    if (l.maxComputeSharedMemorySize < 32768)
        log("nvn/vk: WARNING: compute shared memory %u is below the 32 KB the compute shaders declare", l.maxComputeSharedMemorySize);
    if (l.maxBoundDescriptorSets < 4) log("nvn/vk: WARNING: only %u descriptor sets (the layouts use 4)", l.maxBoundDescriptorSets);
    if (l.maxVertexInputBindings < 16 || l.maxVertexInputAttributes < 16)
        log("nvn/vk: WARNING: %u vertex bindings and %u attributes (the pipelines use up to 16 of each)", l.maxVertexInputBindings,
            l.maxVertexInputAttributes);
    if (l.maxColorAttachments < 8) log("nvn/vk: WARNING: %u colour attachments (up to 8 are used)", l.maxColorAttachments);
}

void note_stage_descriptors(const char* shader, uint32_t uniform, uint32_t storage, uint32_t sampled, uint32_t samplers,
                            uint32_t storage_images) {
    static bool warned[5] = {};
    struct Check { const char* what; uint32_t used, limit; };
    const Check checks[5] = {{"uniform buffers", uniform, g_limits.per_stage_uniform},
                             {"storage buffers", storage, g_limits.per_stage_storage},
                             {"sampled images", sampled, g_limits.per_stage_sampled},
                             {"samplers", samplers, g_limits.per_stage_samplers},
                             {"storage images", storage_images, g_limits.per_stage_storage_images}};
    for (int k = 0; k < 5; k++)
        if (checks[k].used > checks[k].limit && !warned[k]) {
            warned[k] = true;
            log("nvn/vk: WARNING: shader %s has %u %s in one stage, the device allows %u: its pipeline cannot be made", shader,
                checks[k].used, checks[k].what, checks[k].limit);
        }
}

void log_device_caps(VkPhysicalDevice physical, const std::vector<VkExtensionProperties>& extensions) {
    static const char* const wanted[] = {
        "VK_KHR_push_descriptor",          "VK_EXT_descriptor_buffer",        "VK_KHR_descriptor_update_template",
        "VK_EXT_graphics_pipeline_library", "VK_EXT_robustness2",              "VK_EXT_extended_dynamic_state",
        "VK_EXT_extended_dynamic_state2",  "VK_EXT_extended_dynamic_state3",  "VK_GOOGLE_display_timing",
        "VK_KHR_present_wait",             "VK_KHR_present_id",               "VK_EXT_attachment_feedback_loop_layout",
        "VK_KHR_dynamic_rendering_local_read", "VK_QCOM_render_pass_store_ops", "VK_EXT_load_store_op_none",
    };
    std::string have, missing;
    for (const char* w : wanted) {
        bool found = false;
        for (const VkExtensionProperties& e : extensions) found = found || std::strcmp(e.extensionName, w) == 0;
        std::string& list = found ? have : missing;
        if (!list.empty()) list += " ";
        list += w;
    }
    log("nvn/vk: extensions present: %s", have.c_str());
    log("nvn/vk: extensions missing: %s", missing.c_str());
    VkPhysicalDeviceMemoryProperties mp{};
    p_vkGetPhysicalDeviceMemoryProperties(physical, &mp);
    std::string types;
    for (uint32_t k = 0; k < mp.memoryTypeCount; k++) {
        VkMemoryPropertyFlags f = mp.memoryTypes[k].propertyFlags;
        types += " " + std::to_string(k) + ":";
        if (f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) types += "D";
        if (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) types += "V";
        if (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) types += "C";
        if (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) types += "$";
        if (f & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) types += "L";
        types += "/h" + std::to_string(mp.memoryTypes[k].heapIndex);
    }
    log("nvn/vk: memory types (D device-local, V host-visible, C coherent, $ cached, L lazy):%s", types.c_str());
}

// NVN's R11G11B10F (0x3f) as B10G11R11_UFLOAT_PACK32 (docs/nvn/android-perf/PHASE4.md G2): the same bits (R in 0-10,
// G 11-21, B 22-31), half the bytes of the RGBA16F it is stored as elsewhere, for every load, store and sample of the
// HDR chain. Vulkan converts negative results to 0 as Maxwell does; Metal wrote Inf/NaN into it (the green screens of
// nvn_format.cpp), so MoltenVK keeps RGBA16F. Android, when the format can be rendered to, blended, sampled with a
// linear filter and copied; NX_R11G11B10_EMULATE=1: RGBA16F there too.
bool native_r11g11b10() {
    static std::atomic<int> state{-1};
    int s = state.load(std::memory_order_acquire);
    if (s >= 0) return s == 1;
#if defined(__ANDROID__)
    if (!vk_physical()) return false;  // asked before the device exists: not decided yet
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                      VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                      VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                      VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    VkFormatProperties fp{};
    p_vkGetPhysicalDeviceFormatProperties(vk_physical(), VK_FORMAT_B10G11R11_UFLOAT_PACK32, &fp);
    bool on = (fp.optimalTilingFeatures & need) == need && !std::getenv("NX_R11G11B10_EMULATE");
    log("nvn/vk: R11G11B10F %s (format features %#x)", on ? "native (B10G11R11_UFLOAT)" : "as RGBA16F",
        unsigned(fp.optimalTilingFeatures));
#else
    bool on = false;
#endif
    state.store(on ? 1 : 0, std::memory_order_release);
    return on;
}

// Image flags that keep Adreno's framebuffer compression (PHASE4.md G1a): MUTABLE_FORMAT only with a format list.
// Android by default (NX_UBWC_FLAGS=0: every colour image mutable, as before); elsewhere NX_UBWC_FLAGS=1.
bool ubwc_flags() {
    static const bool on = [] {
        const char* e = std::getenv("NX_UBWC_FLAGS");
#if defined(__ANDROID__)
        return !(e && e[0] == '0');
#else
        return e && e[0] == '1';
#endif
    }();
    return on;
}

// The upload ring takes ~11 MB of CPU writes per course frame (copies and zero padding). Host-visible coherent memory
// is write-combined (uncached) on Adreno; NX_RING_CACHED=1 asks for a host-cached coherent type first, where the GPU
// snoops the CPU's caches (PLAN.md R5).
//
// NX_RING_DEVICE=1 (experiment, off by default; docs/castlevania/studies/performance-1510.md): on a discrete GPU with a
// resizable BAR (a DEVICE_LOCAL + HOST_VISIBLE type in a heap of 1 GiB or more), the ring goes into video memory. The
// default type is system memory: every vertex, index and uniform the GPU reads crosses PCIe on each read (Castlevania
// gameplay binds ~30 MB a frame from the ring on the RTX 3050). CPU writes to it are write-combined (fine for memcpy);
// CPU reads are uncached and slow: compute write-backs (nvn_written.cpp) read the ring, so a game with many
// dispatches should leave this off.
uint32_t upload_memory_type(uint32_t bits) {
    const VkMemoryPropertyFlags plain = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (const char* d = std::getenv("NX_RING_DEVICE"); d && d[0] == '1') {
        VkPhysicalDeviceMemoryProperties mp{};
        p_vkGetPhysicalDeviceMemoryProperties(vk_physical(), &mp);
        const VkMemoryPropertyFlags want = plain | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        for (uint32_t k = 0; k < mp.memoryTypeCount; k++) {
            const VkMemoryType& t = mp.memoryTypes[k];
            if (bits >> k & 1 && (t.propertyFlags & want) == want && mp.memoryHeaps[t.heapIndex].size >= (1ull << 30)) {
                log("nvn/vk: upload ring in device-local host-visible memory (type %u, heap %u of %llu MB)", k,
                    t.heapIndex, (unsigned long long)(mp.memoryHeaps[t.heapIndex].size >> 20));
                return k;
            }
        }
        log("nvn/vk: NX_RING_DEVICE: no device-local host-visible type in a heap of 1 GiB or more: system memory");
    }
    const char* e = std::getenv("NX_RING_CACHED");
    if (e && e[0] == '1') {
        VkPhysicalDeviceMemoryProperties mp{};
        p_vkGetPhysicalDeviceMemoryProperties(vk_physical(), &mp);
        for (uint32_t k = 0; k < mp.memoryTypeCount; k++)
            if (bits >> k & 1 && (mp.memoryTypes[k].propertyFlags & (plain | VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) ==
                                     (plain | VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) {
                log("nvn/vk: upload ring in host-cached memory (type %u)", k);
                return k;
            }
    }
    return memory_type(bits, plain);
}

}  // namespace nx::nvn
