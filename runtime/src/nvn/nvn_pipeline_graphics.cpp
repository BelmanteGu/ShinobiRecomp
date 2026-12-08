// Graphics pipelines (nvn_pipeline.h), split from nvn_pipeline.cpp (700-line rule) and compiled off the replay thread.
//
// A pipeline is built by the driver the first time a draw needs it. On the replay thread that is a 30-90 ms stall per
// new pipeline (docs/castlevania/studies/compat-igpu-1910.md): the hitches when new objects and effects appear. Here the
// create info is built on the replay thread (shader modules, vertex input, state: milliseconds) into a PipeJob that
// owns everything the create info points at, and vkCreateGraphicsPipelines runs on a worker. Until the pipeline is ready
// graphics_pipeline returns a null handle: draw_call counts "no pipeline" and skips that draw, which is asked again by
// the next frame's identical draw (the way DXVK's async mode works: an object may appear a few frames late, the frame
// never waits). NX_ASYNC_PIPELINES=0: build on the replay thread, as before.
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(__linux__)
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "nvn_pipeline.h"
#include "platform.h"
#include "phase.h"

namespace nx::nvn {

using namespace nx::vk;

namespace {

using JobKey = ByteKey<sizeof(PipelineKey)>;

// The create info of one pipeline and every array and struct it points at.
struct PipeJob {
    VkPipelineShaderStageCreateInfo stages[2]{};
    std::vector<VkVertexInputAttributeDescription> attrs;
    std::vector<VkVertexInputBindingDescription> binds;
    VkPipelineVertexInputStateCreateInfo vi{};
    VkPipelineInputAssemblyStateCreateInfo ia{};
    VkPipelineViewportDepthClipControlCreateInfoEXT clip{};
    VkPipelineViewportStateCreateInfo vp{};
    VkPipelineRasterizationStateCreateInfo rs{};
    VkPipelineMultisampleStateCreateInfo ms{};
    VkPipelineDepthStencilStateCreateInfo ds{};
    VkPipelineColorBlendAttachmentState att[8]{};
    VkPipelineColorBlendStateCreateInfo cb{};
    VkPipelineDynamicStateCreateInfo dy{};
    VkPipelineRenderingCreateInfo ri{};
    VkGraphicsPipelineCreateInfo ci{};
    VkFormat color_formats[8]{};
    VkPipelineCache cache = VK_NULL_HANDLE;
    JobKey k;
    uint64_t sid = 0;  // stable_id of the key (quarantine)
    std::string vs_hash, fs_hash;
    VkPipeline result = VK_NULL_HANDLE;  // set by the worker
    VkResult made = VK_SUCCESS;
    uint64_t ns = 0;
};

std::mutex g_mu;
std::condition_variable g_cv;
std::deque<std::shared_ptr<PipeJob>> g_queue;      // waiting for a worker: pipelines a draw asked for
std::deque<std::shared_ptr<PipeJob>> g_low;        // waiting for a worker: the warm-up's (after every draw's, nvn_pipeline_warm.cpp)
bool g_low_submit = false;                          // set by the warm-up around its graphics_pipeline calls (replay thread)
std::vector<std::shared_ptr<PipeJob>> g_done;      // built, not yet taken by the replay thread
std::unordered_map<JobKey, std::shared_ptr<PipeJob>, ByteKeyHash> g_pending;  // replay thread only: queued or building
bool g_started = false;

// ---- crash quarantine ----------------------------------------------------------------------------------------------
// A driver's shader compiler can crash on one pipeline (the POCO F6's Adreno 735, driver 802fa01e: a null dereference in
// libllvm-qgl.so under vkCreateGraphicsPipelines, the same stack on 7 of 7 runs, which killed the whole app each time).
// Before each compile a slot of <data root>/pipelines.crash names the pipeline; if the process dies inside the compile
// the slot is still set on the next run, and that pipeline goes into <data root>/pipelines.bad: it is never compiled
// again (its draws are skipped, one object missing instead of a game that cannot start) and the shader pair is logged.
// A file write survives the process's death without fsync. A first death only makes the pipeline a suspect
// (pipelines.suspect), a second one quarantines it (see quarantine_load). NX_PIPELINE_QUARANTINE=0 turns it off; delete
// pipelines.bad to try those pipelines again.
constexpr size_t kSlotBytes = 128;
constexpr int kSlots = 4;  // the worker, the replay thread's synchronous builds, spares
std::unordered_set<uint64_t> g_bad;  // loaded once, then only read
int g_journal = -1;
bool g_quarantine_loaded = false;

bool quarantine_enabled() {
    static const bool on = [] {
        const char* e = std::getenv("NX_PIPELINE_QUARANTINE");
        return !(e && e[0] == '0');
    }();
    return on;
}

// The key's identity across runs: its bytes without the two ShaderInfo pointers (the manifest does the same).
uint64_t stable_id(const PipelineKey& key) {
    PipelineKey c;
    std::memcpy(&c, &key, sizeof c);
    c.vs = nullptr, c.fs = nullptr;
    return hash_bytes(reinterpret_cast<const unsigned char*>(&c), sizeof c);
}

void mark_bad(uint64_t id, const std::string& vs, const std::string& fs) {
    if (!g_bad.insert(id).second) return;
    if (FILE* f = plat::fopen_utf8(plat::data_root() + "/pipelines.bad", "ab")) {
        std::fprintf(f, "%016llx %s %s\n", (unsigned long long)id, vs.c_str(), fs.c_str());
        std::fclose(f);
    }
}

void quarantine_load() {
    if (g_quarantine_loaded) return;
    g_quarantine_loaded = true;
    if (!quarantine_enabled()) return;
    const std::string dir = plat::data_root();
    if (FILE* f = plat::fopen_utf8(dir + "/pipelines.crash", "rb")) {  // what the last run was compiling when it died
        char buf[kSlotBytes * kSlots] = {};
        size_t n = std::fread(buf, 1, sizeof buf, f);
        std::fclose(f);
        for (int k = 0; k < kSlots && size_t(k + 1) * kSlotBytes <= n; k++) {
            const char* r = buf + k * kSlotBytes;
            unsigned long long id = 0;
            char vs[40] = {}, fs[40] = {};
            if (r[0] == 'B' && std::sscanf(r, "B %llx %39s %39s", &id, vs, fs) == 3) {
                // Two strikes: a process killed from outside (the user swiping it away, adb force-stop, the system's
                // low-memory killer) can die inside any compile, so one death only makes the pipeline a suspect
                // (pipelines.suspect); a second death on the same pipeline quarantines it. A crashing compiler crashes
                // every time (7 of 7 runs on the POCO F6), so it is still caught, one run later.
                bool again = false;
                if (FILE* sf = plat::fopen_utf8(dir + "/pipelines.suspect", "rb")) {
                    char line[160];
                    unsigned long long sid = 0;
                    while (std::fgets(line, sizeof line, sf))
                        if (std::sscanf(line, "%llx", &sid) == 1 && sid == id) again = true;
                    std::fclose(sf);
                }
                if (again) {
                    mark_bad(id, vs, fs);
                    log("nvn/vk: the run died twice compiling the pipeline vs %s + fs %s: quarantined, never compiled again", vs, fs);
                } else if (FILE* sf = plat::fopen_utf8(dir + "/pipelines.suspect", "ab")) {
                    std::fprintf(sf, "%016llx %s %s\n", id, vs, fs);
                    std::fclose(sf);
                    log("nvn/vk: the last run died compiling the pipeline vs %s + fs %s: a suspect (quarantined if it happens again)", vs, fs);
                }
            }
        }
    }
    if (FILE* f = plat::fopen_utf8(dir + "/pipelines.bad", "rb")) {
        char line[160];
        while (std::fgets(line, sizeof line, f)) {
            unsigned long long id = 0;
            if (std::sscanf(line, "%llx", &id) == 1) g_bad.insert(id);
        }
        std::fclose(f);
    }
    if (!g_bad.empty()) log("nvn/vk: %zu quarantined pipelines (pipelines.bad)", g_bad.size());
#if defined(__linux__)
    g_journal = ::open((dir + "/pipelines.crash").c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (g_journal >= 0 && ftruncate(g_journal, off_t(kSlotBytes * kSlots)) != 0) {}
#endif
}

void journal_begin(int slot, uint64_t id, const std::string& vs, const std::string& fs) {
#if defined(__linux__)
    if (g_journal < 0) return;
    char rec[kSlotBytes] = {};
    std::snprintf(rec, sizeof rec, "B %016llx %s %s\n", (unsigned long long)id, vs.c_str(), fs.c_str());
    if (pwrite(g_journal, rec, sizeof rec, off_t(slot) * kSlotBytes) < 0) {}
#else
    (void)slot, (void)id, (void)vs, (void)fs;
#endif
}

void journal_end(int slot) {
#if defined(__linux__)
    if (g_journal < 0) return;
    char rec[kSlotBytes] = {};
    if (pwrite(g_journal, rec, sizeof rec, off_t(slot) * kSlotBytes) < 0) {}
#else
    (void)slot;
#endif
}

void worker(unsigned index) {
#if defined(__linux__)
    prctl(PR_SET_NAME, "nvn pipeline");
    setpriority(PRIO_PROCESS, uint32_t(syscall(SYS_gettid)), 5);  // behind the game's own threads
#endif
    for (;;) {
        std::shared_ptr<PipeJob> job;
        {
            std::unique_lock lk(g_mu);
            g_cv.wait(lk, [] { return !g_queue.empty() || !g_low.empty(); });
            auto& from = !g_queue.empty() ? g_queue : g_low;  // a draw's pipeline before any warm-up one
            job = std::move(from.front());
            from.pop_front();
        }
        const uint64_t t0 = plat::monotonic_ns();
        journal_begin(int(index), job->sid, job->vs_hash, job->fs_hash);
        // NX_TEST_CRASH_PIPELINE=<n>: dies here, inside the compile, on the n-th pipeline of the run (to test the quarantine).
        static const long crash_at = [] {
            const char* e = std::getenv("NX_TEST_CRASH_PIPELINE");
            return e ? std::atol(e) : 0L;
        }();
        static std::atomic<long> compiled{0};
        if (crash_at > 0 && ++compiled == crash_at) *static_cast<volatile int*>(nullptr) = 1;
        job->made = p_vkCreateGraphicsPipelines(vk_device(), job->cache, 1, &job->ci, nullptr, &job->result);
        journal_end(int(index));
        job->ns = plat::monotonic_ns() - t0;
        std::lock_guard lk(g_mu);
        g_done.push_back(std::move(job));
    }
}

void async_submit(const std::shared_ptr<PipeJob>& job) {
    if (!g_started) {
        g_started = true;
        // One worker: with the crash quarantine the journal must name the one pipeline that was compiling when the process
        // died (two in flight would quarantine an innocent one too, seen in the first test).
        unsigned n = 1;
        for (unsigned k = 0; k < n; k++) std::thread(worker, k).detach();
        log("nvn/vk: pipelines compiled on %u background thread%s; a draw whose pipeline is not ready is skipped and "
            "asked again (NX_ASYNC_PIPELINES=0: on the replay thread)", n, n == 1 ? "" : "s");
    }
    g_pending[job->k] = job;
    {
        std::lock_guard lk(g_mu);
        (g_low_submit ? g_low : g_queue).push_back(job);
    }
    g_cv.notify_one();
}

bool async_pending(const JobKey& k) { return g_pending.count(k) != 0; }

// Hands every finished pipeline to `store(key, pipeline)` (the caller's cache) and does the bookkeeping the synchronous
// path does: timing, the failure log, the manifest entry.
template <class Store>
void async_collect(Store store) {
    std::vector<std::shared_ptr<PipeJob>> done;
    {
        std::lock_guard lk(g_mu);
        if (g_done.empty()) return;
        done.swap(g_done);
    }
    for (auto& job : done) {
        g_pending.erase(job->k);
        note_pipeline_created(job->ns);
        if (job->made != VK_SUCCESS) {
            log("nvn/vk: pipeline for %s + %s failed", job->vs_hash.c_str(), job->fs_hash.c_str());
        } else {
            PipelineKey key;
            std::memcpy(&key, job->k.b, sizeof key);  // the shader pointers in it are the cached ShaderInfos
            pipeline_manifest_note(key);
        }
        store(job->k, job->result);
    }
}

}  // namespace

// The warm-up's queue (nvn_pipeline_warm.cpp): its pipelines go behind any a draw asks for, and it submits no more than
// a few at a time so a draw's pipeline never waits behind a long backlog.
void pipeline_submit_low_priority(bool on) { g_low_submit = on; }
size_t pipeline_queue_depth() {
    std::lock_guard lk(g_mu);
    return g_queue.size() + g_low.size();
}

bool async_pipelines() {
    static const bool on = [] {
        const char* e = std::getenv("NX_ASYNC_PIPELINES");
        return !(e && e[0] == '0');
    }();
    return on;
}


VkPipeline graphics_pipeline(const PipelineKey& key, const ProgramLayout& layout) {
    // By the key's bytes, as before, but hashed (nvn_pipeline.h) instead of a ~700-byte std::string built and
    // compared down a tree per draw; and the last entry first: consecutive draws mostly share their state.
    using Key = ByteKey<sizeof(PipelineKey)>;
    static std::unordered_map<Key, VkPipeline, ByteKeyHash> cache;
    static const std::pair<const Key, VkPipeline>* last = nullptr;  // entries are never erased
    if (last && std::memcmp(&key, last->first.b, sizeof key) == 0) return last->second;
    Key k;
    std::memcpy(k.b, &key, sizeof key);
    if (auto it = cache.find(k); it != cache.end()) return (last = &*it)->second;
    if (async_pipelines()) {  // pipelines the workers finished since the last miss go into the cache first
        async_collect([&](const Key& done, VkPipeline p) { cache.emplace(done, p); });
        if (auto it = cache.find(k); it != cache.end()) return (last = &*it)->second;
        if (async_pending(k)) return VK_NULL_HANDLE;
    }
    quarantine_load();
    const uint64_t sid = stable_id(key);
    if (!g_bad.empty() && g_bad.count(sid)) {  // it crashed the compiler on an earlier run: its draws are skipped
        static int logged = 0;
        if (logged++ < 5)
            log("nvn/vk: pipeline vs %s + fs %s is quarantined (it crashed the driver's compiler): draws skipped",
                key.vs ? key.vs->hash.c_str() : "-", key.fs ? key.fs->hash.c_str() : "-");
        return VK_NULL_HANDLE;
    }

    ReplayPhase phase_scope("pipeline: create info + shader modules");
    auto job = std::make_shared<PipeJob>();  // everything the create info points at lives here (the worker uses it later)
    auto& stages = job->stages;
    uint32_t nstages = 0;
    uint8_t int_kinds[16] = {};
    for (uint32_t a = 0; a < key.attrib_count && a < 16; a++) int_kinds[a] = uint8_t(vertex_int_kind(key.attribs[a].format));
    // NX_TRACE_PIPELINES=1: every new pipeline's shaders, and each vertex shader's inputs once.
    static std::set<const ShaderInfo*> logged_vs;
    static const bool trace = std::getenv("NX_TRACE_PIPELINES") != nullptr;
    if (trace) log("nvn/vk: new pipeline vs %s fs %s", key.vs ? key.vs->hash.c_str() : "-", key.fs ? key.fs->hash.c_str() : "-");
    if (trace && key.vs && logged_vs.insert(key.vs).second) {
        std::string line;
        for (const ShaderIo& in : key.vs->refl.inputs) {
            char b[64];
            const VertexAttrib* va = in.location < key.attrib_count ? &key.attribs[in.location] : nullptr;
            std::snprintf(b, sizeof b, " %u:%x/s%u+%u", in.location, va ? va->format : 0, va ? va->stream : 0,
                          va ? va->offset : 0);
            line += b;
        }
        log("nvn/vk: vs %s inputs (location:format/stream+offset)%s", key.vs->hash.c_str(), line.c_str());
    }
    uint32_t unwritten = unwritten_inputs(key.vs, key.fs);
    for (const ShaderInfo* s : {key.vs, key.fs}) {
        if (!s) continue;
        auto& st = stages[nstages++];
        st.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        st.stage = VkShaderStageFlagBits(pipeline_stage_bit(s->stage));
        // NX_DEPTH_CLAMP_EMULATE=0: SetDepthClamp ignored on a device without depthClamp (clipped, as before).
        static const bool clamp_emulate = [] {
            const char* e = std::getenv("NX_DEPTH_CLAMP_EMULATE");
            return !(e && e[0] == '0');
        }();
        bool clamp_z = s == key.vs && key.depth_clamp && !vk_features().depthClamp && clamp_emulate;
        st.module = pipeline_module_of(s, s == key.vs ? int_kinds : nullptr, s == key.fs ? unwritten : 0,
                                       s == key.vs ? key.ui_stretch : 0, clamp_z);
        st.pName = "main";
    }

    // Vertex input: each shader input location reads the attribute of the same index. Locations with no attribute
    // (or an unknown format) read a zero vec4 from binding 15.
    auto& attrs = job->attrs;
    auto& binds = job->binds;
    bool streams_used[16] = {}, zero_used = false;
    if (key.vs)
        for (const ShaderIo& in : key.vs->refl.inputs) {
            VkVertexInputAttributeDescription a{in.location, 15, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
            if (in.location < key.attrib_count) {
                const VertexAttrib& va = key.attribs[in.location];
                VkFormat f = vk_vertex_format(va.format);
                if (f != VK_FORMAT_UNDEFINED && va.stream < 15) {
                    a.binding = va.stream, a.format = f, a.offset = va.offset;
                    streams_used[va.stream] = true;
                }
            }
            if (a.binding == 15) zero_used = true;
            attrs.push_back(a);
        }
    for (uint32_t s = 0; s < 15; s++)
        if (streams_used[s]) {
            const VertexStream& vs = key.streams[s];
            binds.push_back({s, vs.stride, vs.divisor ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
        }
    if (zero_used) binds.push_back({15, 0, VK_VERTEX_INPUT_RATE_INSTANCE});
    auto& vi = job->vi;
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = uint32_t(binds.size());
    vi.pVertexBindingDescriptions = binds.data();
    vi.vertexAttributeDescriptionCount = uint32_t(attrs.size());
    vi.pVertexAttributeDescriptions = attrs.data();

    auto& ia = job->ia;

    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = vk_topology(key.topology);

    auto& clip = job->clip;

    clip.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT;
    clip.negativeOneToOne = VK_TRUE;  // NVN depth mode 0 (Wonder): clip-space z in -1..1
    auto& vp = job->vp;
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = vp.scissorCount = 1;
    if (vk_depth_clip_control() && !depth_remap() && !depth_zero_to_one()) vp.pNext = &clip;

    auto& rs = job->rs;

    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = key.polygon.mode == 0 ? VK_POLYGON_MODE_POINT : key.polygon.mode == 1 ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    rs.cullMode = vk_cull(key.polygon.cull);
    // NVNfrontFace CW 0 / CCW 1, taken as is: the draws use a negative-height viewport (nvn_draw.cpp) that gives NVN's
    // upper-left-origin mapping, so windings match NVN's.
    rs.frontFace = key.polygon.front == 0 ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    // SetDepthClamp: clamps instead of clipping at the near and far planes, like depthClampEnable (a device feature;
    // nvn_vk.cpp enables every core feature the GPU has, and MoltenVK has it through Metal's depth clip mode).
    rs.depthClampEnable = key.depth_clamp && vk_features().depthClamp ? VK_TRUE : VK_FALSE;
    // Polygon offset: NVNpolygonOffsetEnable has a bit per polygon mode (POINT 1, LINE 2, FILL 4; modes are POINT 0,
    // LINE 1, FILL 2), and the bit of the mode drawn with decides. Factor, units and clamp are dynamic (SetDepthBias
    // at each draw, nvn_raster.cpp): the game sets them on the command buffer, not in the state object.
    uint32_t offset_bit = key.polygon.mode <= 2 ? 1u << key.polygon.mode : 4u;
    rs.depthBiasEnable = key.polygon.offset_enables & offset_bit || equal_slack_pass(key.depth) ? VK_TRUE : VK_FALSE;

    auto& ms = job->ms;

    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    // BindMultisampleState's alpha to coverage (G7; single-sampled targets: alpha under 0.5 drops the fragment),
    // logged once per pipeline that has it. NX_NO_ALPHA_TO_COVERAGE=1: off, as when it was a stub.
    static const bool no_a2c = std::getenv("NX_NO_ALPHA_TO_COVERAGE") != nullptr;
    ms.alphaToCoverageEnable = key.alpha_to_coverage && !no_a2c ? VK_TRUE : VK_FALSE;
    if (key.alpha_to_coverage)
        log("nvn/vk: alpha to coverage%s: fs %s", no_a2c ? " (off)" : "", key.fs ? key.fs->hash.c_str() : "-");

    auto& ds = job->ds;

    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    bool has_depth = key.depth_format != VK_FORMAT_UNDEFINED;
    ds.depthTestEnable = has_depth && key.depth.depth_test;
    ds.depthWriteEnable = has_depth && key.depth.depth_write;
    ds.depthCompareOp = vk_compare(key.depth.depth_func);
    // EQUAL after a depth pre-pass (the colour pass does not write depth) needs both passes to compute bit-identical
    // depth; two translated shaders compiled separately by Metal do not, and Wonder's whole course colour pass was
    // discarded (only the sky showed). LESS_OR_EQUAL keeps what EQUAL keeps for opaque geometry after a pre-pass.
    if (key.depth.depth_func == 3 && !key.depth.depth_write) ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    ds.stencilTestEnable = has_depth && key.depth.stencil_test;
    VkStencilOpState* faces[2] = {&ds.front, &ds.back};
    for (int f = 0; f < 2; f++) {
        faces[f]->failOp = vk_stencil_op(key.depth.stencil_fail[f]);
        faces[f]->depthFailOp = vk_stencil_op(key.depth.depth_fail[f]);
        faces[f]->passOp = vk_stencil_op(key.depth.depth_pass[f]);
        faces[f]->compareOp = vk_compare(key.depth.stencil_func[f]);
        faces[f]->compareMask = faces[f]->writeMask = 0xFF;  // dynamic: SetStencilValueMask / SetStencilMask
    }

    auto& att = job->att;
    for (uint32_t k = 0; k < key.color_count; k++) {
        const BlendTarget& b = key.blend[k];
        // An R11G11B10F target's destination alpha is 1 on Maxwell; the RGBA16F image holds what the shader wrote.
        bool ufloat = (key.ufloat_colors >> k & 1) && !pipeline_ufloat_raw();
        auto factor = [ufloat](uint32_t f) {
            VkBlendFactor v = vk_blend_factor(f);
            if (!ufloat) return v;
            return v == VK_BLEND_FACTOR_DST_ALPHA             ? VK_BLEND_FACTOR_ONE
                   : v == VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA ? VK_BLEND_FACTOR_ZERO
                   : v == VK_BLEND_FACTOR_SRC_ALPHA_SATURATE  ? VK_BLEND_FACTOR_ZERO  // min(As, 1 - 1)
                                                              : v;
        };
        att[k].blendEnable = key.color.blend_enable[k] ? VK_TRUE : VK_FALSE;
        att[k].srcColorBlendFactor = factor(b.src_rgb);
        att[k].dstColorBlendFactor = factor(b.dst_rgb);
        att[k].colorBlendOp = vk_blend_op(b.eq_rgb);
        att[k].srcAlphaBlendFactor = factor(b.src_a);
        att[k].dstAlphaBlendFactor = factor(b.dst_a);
        att[k].alphaBlendOp = vk_blend_op(b.eq_a);
        att[k].colorWriteMask = key.mask.mask[k] & 0xF;
    }
    auto& cb = job->cb;
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = key.color_count;
    cb.pAttachments = att;

    // Stencil reference and masks and depth bias values come from command-buffer calls (nvn_raster.cpp), so they are
    // dynamic: one pipeline for every value the game uses.
    static const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
                            VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
                            VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_DEPTH_BIAS};
    auto& dy = job->dy;
    dy.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dy.dynamicStateCount = uint32_t(sizeof dyn / sizeof dyn[0]);
    dy.pDynamicStates = dyn;

    auto& ri = job->ri;

    ri.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ri.colorAttachmentCount = key.color_count;
    std::memcpy(job->color_formats, key.color_formats, sizeof job->color_formats);  // not the caller's key: the job outlives it
    ri.pColorAttachmentFormats = job->color_formats;
    bool stencil = key.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT || key.depth_format == VK_FORMAT_S8_UINT;
    ri.depthAttachmentFormat = key.depth_format == VK_FORMAT_S8_UINT ? VK_FORMAT_UNDEFINED : key.depth_format;
    ri.stencilAttachmentFormat = stencil ? key.depth_format : VK_FORMAT_UNDEFINED;

    auto& ci = job->ci;

    ci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    ci.pNext = &ri;
    if (render_pass_objects())  // nvn_renderpass.cpp: compatible with every pass of these formats
        ci.pNext = nullptr, ci.renderPass = compatible_render_pass(key.color_count, key.color_formats, key.depth_format);
    ci.stageCount = nstages;
    ci.pStages = stages;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &dy;
    ci.layout = layout.layout;
    job->cache = pipeline_cache();
    job->k = k;
    job->sid = sid;
    job->vs_hash = key.vs ? key.vs->hash : "-";
    job->fs_hash = key.fs ? key.fs->hash : "-";
    if (async_pipelines()) {  // the driver compiles on a worker; this draw is dropped and tried again next time
        async_submit(job);
        return VK_NULL_HANDLE;
    }
    VkPipeline p = VK_NULL_HANDLE;
    ReplayPhase driver_scope("pipeline: driver compile (on the replay thread)");
    const uint64_t t0 = plat::monotonic_ns();
    journal_begin(3, sid, job->vs_hash, job->fs_hash);
    VkResult made = p_vkCreateGraphicsPipelines(vk_device(), job->cache, 1, &ci, nullptr, &p);
    journal_end(3);
    note_pipeline_created(plat::monotonic_ns() - t0);
    if (made != VK_SUCCESS)
        log("nvn/vk: pipeline for %s + %s failed", job->vs_hash.c_str(), job->fs_hash.c_str());
    else if (pipeline_manifest_note(key), g_trace)
        log("nvn/vk: pipeline %zu: %s + %s", cache.size() + 1, job->vs_hash.c_str(), job->fs_hash.c_str());
    return (last = &*cache.emplace(k, p).first)->second;
}

}  // namespace nx::nvn
