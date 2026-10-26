// Picture quality on the scene (docs/castlevania/studies/resolution-aa-1610.md; the lost original: fsr-aa-0610.md):
// FXAA 3.11 and FSR 1 (EASU + RCAS) applied to the game's 3D scene before the interface is drawn over it.
//
// Unity (URP) renders the scene, post-processing included, into a render target of its own (render scale: 0.7 of the
// window by default, games/castlevania-full/scene_scale.cpp), then one draw of the CoreBlit fragment shader copies it
// into the window texture: the first draw of the pass in which the interface is drawn natively on top (a target with
// depth; the same shader also copies between same-size targets without depth earlier: not taken).
// At that draw, before its pass begins, the scene stage runs on the scene image:
//   1. FXAA (NX_FXAA / fxaa): the scene anti-aliased into an image of its own size;
//   2. EASU (NX_FSR / fsr, when the window is larger than the scene): upscaled to the size the blit draws;
//   3. RCAS (NX_FSR, unless fsr_sharpness=off): sharpened at that size.
// and the blit samples the result in place of the scene (the same uv: orientation and the blit's own mapping are kept;
// at the window's size the blit's bilinear sample is 1:1). The interface is outside the stage: its text stays native.
// Each stage renders in the format the blit reads the scene as (an sRGB view: FXAA takes luma from sqrt(linear)).
//
// Switches (PC: the NX_ variable; Android: the same key in config.txt without NX_ and lower case, or the NX_ line):
//   NX_FXAA=0|1 (default 0 until tested), NX_FXAA_SUBPIX (0.75), NX_FXAA_EDGE (0.166), NX_FXAA_EDGE_MIN (0.0833)
//   NX_FSR=0|1 (default 0), NX_FSR_SHARPNESS=<stops 0..2>|off (default 0.25; 0 the sharpest)
//   NX_SCENE_BLIT_FS=<fragment shader hash> (default cc04943a2f30a966, the CoreBlit of both builds)
//   NX_AA_TIME=1: GPU time of the stage (timestamps), one line per 600 frames.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <tuple>

#include "nvn_aa.h"
#include "nvn_draw_state.h"
#include "platform.h"

namespace nx::nvn {

using namespace nx::vk;
using namespace replay;

SampledOverride g_sampled_override;

namespace {

#include "nvn_aa_spirv.inc"

std::string opt(const char* key) {
    std::string env = "NX_";
    for (const char* k = key; *k; k++) env += char(std::toupper(static_cast<unsigned char>(*k)));
    if (const char* e = std::getenv(env.c_str())) return e;
    return plat::setting(key);
}

int opt_bool(const char* key, int def) {
    std::string v = opt(key);
    if (v.empty()) return def;
    return !(v == "0" || v == "off" || v == "false" || v == "no");
}

float opt_float(const char* key, float def, float lo, float hi) {
    std::string v = opt(key);
    if (v.empty()) return def;
    char* end = nullptr;
    float f = std::strtof(v.c_str(), &end);
    if (end == v.c_str() || !std::isfinite(f)) return def;
    return std::clamp(f, lo, hi);
}

struct Config {
    bool fxaa = false, fsr = false, rcas = false;
    float subpix = 0.75f, edge = 0.166f, edge_min = 0.0833f, sharp_con = 1.0f, stops = 0.25f;
    std::string blit_fs = "cc04943a2f30a966";
    bool timing = false;
};

const Config& config() {
    static const Config c = [] {
        Config r;
        // On by default on Android (resolution-aa-1610.md, run P5d on the iGPU: -2 fps, the UI untouched); the
        // launcher's FXAA switch (config.txt fxaa=0) turns it off. Off on PC unless asked (NX_FXAA=1 / fxaa=1).
#if defined(__ANDROID__)
        r.fxaa = opt_bool("fxaa", 1);
#else
        r.fxaa = opt_bool("fxaa", 0);
#endif
        r.fsr = opt_bool("fsr", 0);
        r.subpix = opt_float("fxaa_subpix", 0.75f, 0.0f, 1.0f);
        r.edge = opt_float("fxaa_edge", 0.166f, 0.063f, 0.333f);
        r.edge_min = opt_float("fxaa_edge_min", 0.0833f, 0.0f, 0.1f);
        std::string s = opt("fsr_sharpness");
        r.rcas = r.fsr && s != "off";
        r.stops = opt_float("fsr_sharpness", 0.25f, 0.0f, 2.0f);
        r.sharp_con = std::exp2(-r.stops);
        if (std::string h = opt("scene_blit_fs"); !h.empty()) r.blit_fs = h;
        r.timing = opt_bool("aa_time", 0);
        log("nvn/aa: scene stage: FXAA %s (subpix %.2f, edge %.3f, min %.4f), FSR 1 %s (RCAS %s, %.2f stops); blit fs %s",
            r.fxaa ? "on" : "off", r.subpix, r.edge, r.edge_min, r.fsr ? "on" : "off", r.rcas ? "on" : "off", r.stops,
            r.blit_fs.c_str());
        return r;
    }();
    return c;
}

bool is_srgb(VkFormat f) {
    switch (f) {
        case VK_FORMAT_R8G8B8A8_SRGB:
        case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
        case VK_FORMAT_R8G8B8_SRGB:
        case VK_FORMAT_B8G8R8_SRGB:
            return true;
        default:
            return false;
    }
}

enum Kind { kFxaa, kEasu, kRcas, kKinds };

// Render pass and pipelines for one colour format.
struct FormatObjects {
    VkRenderPass pass = VK_NULL_HANDLE;
    VkPipeline pipes[kKinds] = {};
};

// An image the stage renders into.
struct Temp {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
    uint32_t w = 0, h = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
};

struct Stage {
    bool failed = false;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkSampler linear = VK_NULL_HANDLE;
    std::map<VkFormat, FormatObjects> formats;
    std::map<std::tuple<int, uint32_t, uint32_t, VkFormat>, Temp> temps;
    uint64_t applied = 0, skipped = 0, candidates = 0;
    VkQueryPool queries = VK_NULL_HANDLE;
} g;

VkShaderModule module(const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = bytes, ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    p_vkCreateShaderModule(vk_device(), &ci, nullptr, &m);
    return m;
}

bool make_common() {
    VkDevice d = vk_device();
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (p_vkCreateSampler(d, &si, nullptr, &g.linear) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
                                   &g.linear};
    VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dli.bindingCount = 1, dli.pBindings = &b;
    if (p_vkCreateDescriptorSetLayout(d, &dli, nullptr, &g.set_layout) != VK_SUCCESS) return false;
    VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 64};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1, pli.pSetLayouts = &g.set_layout;
    pli.pushConstantRangeCount = 1, pli.pPushConstantRanges = &push;
    return p_vkCreatePipelineLayout(d, &pli, nullptr, &g.layout) == VK_SUCCESS;
}

VkPipeline make_pipeline(VkRenderPass pass, const uint32_t* code, size_t bytes) {
    VkDevice d = vk_device();
    VkShaderModule vs = module(kAaVertex, sizeof kAaVertex), fs = module(code, bytes);
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT, stages[0].module = vs, stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, stages[1].module = fs, stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1, cb.pAttachments = &blend;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2, ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = 2, gp.pStages = stages;
    gp.pVertexInputState = &vin, gp.pInputAssemblyState = &ia, gp.pViewportState = &vp;
    gp.pRasterizationState = &rs, gp.pMultisampleState = &ms, gp.pColorBlendState = &cb, gp.pDynamicState = &ds;
    gp.layout = g.layout, gp.renderPass = pass;
    VkPipeline p = VK_NULL_HANDLE;
    if (p_vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &gp, nullptr, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    p_vkDestroyShaderModule(d, vs, nullptr);
    p_vkDestroyShaderModule(d, fs, nullptr);
    return p;
}

// The render pass (written whole, left for sampling) and the three pipelines of a format.
FormatObjects* objects_for(VkFormat format) {
    auto it = g.formats.find(format);
    if (it != g.formats.end()) return it->second.pass ? &it->second : nullptr;
    FormatObjects& o = g.formats[format];
    VkAttachmentDescription color{};
    color.format = format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1, sub.pColorAttachments = &ref;
    VkSubpassDependency dep[2] = {};
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL, dep[0].dstSubpass = 0;  // last frame's readers are done; inputs written
    dep[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[0].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].srcSubpass = 0, dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;  // the next stage or the blit samples it
    dep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 1, rpi.pAttachments = &color;
    rpi.subpassCount = 1, rpi.pSubpasses = &sub;
    rpi.dependencyCount = 2, rpi.pDependencies = dep;
    VkRenderPass pass = VK_NULL_HANDLE;
    if (p_vkCreateRenderPass(vk_device(), &rpi, nullptr, &pass) != VK_SUCCESS) {
        log("nvn/aa: no render pass for format %d: the scene stage is off for it", int(format));
        return nullptr;
    }
    o.pipes[kFxaa] = make_pipeline(pass, kAaFxaa, sizeof kAaFxaa);
    o.pipes[kEasu] = make_pipeline(pass, kAaEasu, sizeof kAaEasu);
    o.pipes[kRcas] = make_pipeline(pass, kAaRcas, sizeof kAaRcas);
    if (!o.pipes[kFxaa] || !o.pipes[kEasu] || !o.pipes[kRcas]) {
        log("nvn/aa: pipelines for format %d failed: the scene stage is off for it", int(format));
        return nullptr;  // o.pass stays null: not tried again
    }
    o.pass = pass;
    log("nvn/aa: render pass and pipelines for format %d", int(format));
    return &o;
}

// Temp `k` at w x h in `format`: one per (kind, size, format), kept for good (a frame in flight or the command buffer
// being recorded may still read an earlier one; sizes change rarely: a new window size or scene scale).
Temp* temp(Kind k, uint32_t w, uint32_t h, VkFormat format, VkRenderPass pass) {
    Temp& t = g.temps[std::make_tuple(int(k), w, h, format)];
    if (t.image) return &t;
    VkDevice d = vk_device();
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D, ci.format = format, ci.extent = {w, h, 1};
    ci.mipLevels = 1, ci.arrayLayers = 1, ci.samples = VK_SAMPLE_COUNT_1_BIT, ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (p_vkCreateImage(d, &ci, nullptr, &t.image) != VK_SUCCESS) return t = Temp{}, nullptr;
    VkMemoryRequirements req{};
    p_vkGetImageMemoryRequirements(d, t.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size, ai.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (p_vkAllocateMemory(d, &ai, nullptr, &t.memory) != VK_SUCCESS) {
        p_vkDestroyImage(d, t.image, nullptr);
        return t = Temp{}, nullptr;
    }
    p_vkBindImageMemory(d, t.image, t.memory, 0);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = t.image, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    p_vkCreateImageView(d, &vi, nullptr, &t.view);
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = pass, fi.attachmentCount = 1, fi.pAttachments = &t.view;
    fi.width = w, fi.height = h, fi.layers = 1;
    p_vkCreateFramebuffer(d, &fi, nullptr, &t.fb);
    t.w = w, t.h = h, t.format = format;
    log("nvn/aa: %s image %ux%u (format %d, %.1f MB)", k == kFxaa ? "FXAA" : k == kEasu ? "EASU" : "RCAS", w, h,
        int(format), double(req.size) / (1 << 20));
    return &t;
}

// One full-target pass of pipeline `k` from `view` (in `layout`) into `dst`.
void run(VkCommandBuffer cb, const FormatObjects& o, Kind k, VkImageView view, VkImageLayout layout, const Temp& dst,
         const float (&push)[16]) {
    VkDescriptorSet set = descriptor_set(g.set_layout);
    VkDescriptorImageInfo ii{g.linear, view, layout};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set, w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    p_vkUpdateDescriptorSets(vk_device(), 1, &w, 0, nullptr);
    VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = o.pass, rb.framebuffer = dst.fb, rb.renderArea = {{0, 0}, {dst.w, dst.h}};
    p_vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v{0, 0, float(dst.w), float(dst.h), 0, 1};
    VkRect2D sc{{0, 0}, {dst.w, dst.h}};
    p_vkCmdSetViewport(cb, 0, 1, &v);
    p_vkCmdSetScissor(cb, 0, 1, &sc);
    p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, o.pipes[k]);
    p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 0, nullptr);
    p_vkCmdPushConstants(cb, g.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, push);
    p_vkCmdDraw(cb, 3, 1, 0, 0);
    p_vkCmdEndRenderPass(cb);
}

// NX_AA_TIME=1: GPU time of the stage, from timestamps written around it (read back a few frames later).
struct Timing {
    double sum_ms = 0;
    uint64_t n = 0, frames = 0;
    uint32_t slot = 0;
    bool pending[8] = {};
    double period = 0;
} g_time;

void time_mark(VkCommandBuffer cb, bool begin) {
    if (!config().timing) return;
    if (!g.queries) {
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP, qi.queryCount = 16;
        if (p_vkCreateQueryPool(vk_device(), &qi, nullptr, &g.queries) != VK_SUCCESS) return;
        VkPhysicalDeviceProperties props{};
        p_vkGetPhysicalDeviceProperties(vk_physical(), &props);
        g_time.period = props.limits.timestampPeriod;
    }
    uint32_t s = g_time.slot;
    if (begin) {
        if (g_time.pending[s]) {  // the result of the use 8 stages ago
            uint64_t ts[2] = {};
            if (p_vkGetQueryPoolResults(vk_device(), g.queries, 2 * s, 2, sizeof ts, ts, sizeof(uint64_t),
                                        VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && ts[1] > ts[0]) {
                g_time.sum_ms += double(ts[1] - ts[0]) * g_time.period * 1e-6;
                g_time.n++;
            }
            g_time.pending[s] = false;
        }
        p_vkCmdResetQueryPool(cb, g.queries, 2 * s, 2);
        p_vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g.queries, 2 * s);
    } else {
        p_vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.queries, 2 * s + 1);
        g_time.pending[s] = true;
        g_time.slot = (s + 1) % 8;
        if (++g_time.frames % 600 == 0 && g_time.n) {
            log("nvn/aa: GPU time of the scene stage %.3f ms/frame (%llu samples)", g_time.sum_ms / double(g_time.n),
                (unsigned long long)g_time.n);
            g_time.sum_ms = 0, g_time.n = 0;
        }
    }
}

}  // namespace

bool scene_aa_on() {
    static const bool on = [] {
        const Config& c = config();
        return c.fxaa || c.fsr;
    }();
    return on && !g.failed;
}

bool scene_aa_apply(VkCommandBuffer cb, const Targets& t, const std::string& fs_hash) {
    const Config& cfg = config();
    if (fs_hash.compare(0, cfg.blit_fs.size(), cfg.blit_fs) != 0 || !t.depth || !t.color_count || !t.colors[0])
        return false;
    // The scene: the one texture the blit samples.
    const ResolvedTexture* scene = nullptr;
    int sampled = 0;
    for (const ResolvedTexture& r : g_textures.resolved)
        if (r.texture) sampled++, scene = &r;
    GpuImage* src = scene ? image_of(scene->texture) : nullptr;
    GpuImage* dst = image_of(t.colors[0]);
    g.candidates++;
    if (sampled != 1 || !src || !dst || src == dst || src->view_type != VK_IMAGE_VIEW_TYPE_2D || src->levels < 1 ||
        !(src->aspect & VK_IMAGE_ASPECT_COLOR_BIT) || src->width < 64 || src->height < 64) {
        if (g.skipped++ < 4)
            log("nvn/aa: blit draw not taken (%d textures, scene %ux%u, target %ux%u)", sampled, src ? src->width : 0,
                src ? src->height : 0, dst ? dst->width : 0, dst ? dst->height : 0);
        return false;
    }
    if (!g.layout && !make_common()) {
        log("nvn/aa: setup failed: the scene stage is off");
        g.failed = true;
        return false;
    }
    // The size the blit draws the scene at: its viewport, else the target.
    uint32_t level = std::min<uint32_t>(t.views.level[0], dst->levels - 1);
    uint32_t ow = std::max(1u, dst->width >> level), oh = std::max(1u, dst->height >> level);
    if (g_state.has_viewport && g_state.viewport[2] > 0 && g_state.viewport[3] > 0)
        ow = std::min<uint32_t>(ow, uint32_t(g_state.viewport[2])), oh = std::min<uint32_t>(oh, uint32_t(g_state.viewport[3]));
    const uint32_t sw = src->width, sh = src->height;
    const bool upscale = cfg.fsr && (ow > sw * 1.01f || oh > sh * 1.01f);
    // The format the blit reads the scene as (an sRGB view of an RGBA8 image samples linear values).
    VkFormat format = view_format(*src, scene->view.format);
    FormatObjects* o = objects_for(format);
    if (!o) return false;

    if (pass_open()) draw_end_rendering(cb, 0);
    if (src->layout != VK_IMAGE_LAYOUT_GENERAL && src->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        transition(cb, *src, VK_IMAGE_LAYOUT_GENERAL);
    // What rendered the scene is visible to the stage's reads.
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    time_mark(cb, true);
    VkImageView view = attachment_view(*src, 0, 0, format);
    VkImageLayout layout = src->layout;
    uint32_t cw = sw, ch = sh;
    if (cfg.fxaa) {
        Temp* f = temp(kFxaa, sw, sh, format, o->pass);
        if (!f) return time_mark(cb, false), false;
        float p[16] = {1.0f / float(sw), 1.0f / float(sh), cfg.subpix, cfg.edge, cfg.edge_min, is_srgb(format) ? 1.0f : 0.0f};
        run(cb, *o, kFxaa, view, layout, *f, p);
        view = f->view, layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    if (upscale) {
        Temp* e = temp(kEasu, ow, oh, format, o->pass);
        if (!e) return time_mark(cb, false), false;
        float sx = float(cw) / float(ow), sy = float(ch) / float(oh);
        float p[16] = {sx, sy, 0.5f * sx - 0.5f, 0.5f * sy - 0.5f, 0, 0, float(cw), float(ch)};
        run(cb, *o, kEasu, view, layout, *e, p);
        view = e->view, layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, cw = ow, ch = oh;
    }
    if (cfg.rcas) {
        Temp* r = temp(kRcas, cw, ch, format, o->pass);
        if (!r) return time_mark(cb, false), false;
        float p[16] = {cfg.sharp_con};
        run(cb, *o, kRcas, view, layout, *r, p);
        view = r->view, layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    time_mark(cb, false);
    g_sampled_override.texture = scene->texture;
    g_sampled_override.view = view;
    g_sampled_override.layout = layout;
    if (g.applied++ == 0)
        log("nvn/aa: the scene's blit (fs %s) reads the scene stage: %ux%u%s%s%s -> %ux%u (format %d, target %ux%u)",
            fs_hash.c_str(), sw, sh, cfg.fxaa ? " FXAA" : "", upscale ? " EASU" : "", cfg.rcas ? " RCAS" : "", cw, ch,
            int(format), ow, oh);
    return true;
}

void scene_aa_clear() { g_sampled_override = SampledOverride{}; }

}  // namespace nx::nvn
