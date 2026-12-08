// Pipelines built before the game asks for them. A graphics pipeline is compiled by the driver the first time a draw
// needs it, inside the replay: on a fresh install every new object on screen is a 20-90 ms hitch (the on-disk
// VkPipelineCache of nvn_pipeline_cache.cpp only helps from the second run on that device).
//
// Every pipeline created is also written to <data root>/pipelines.manifest: the two shader hashes and the state
// (PipelineKey with its two pointers zeroed). The file depends on the game, not on the GPU, so one recorded on a PC
// can be copied next to the shaders (spirv/) of a phone. Each frame, gpu_present spends up to NX_PIPELINE_WARM_MS
// (default 3, 0 = off) creating the manifest's entries whose shaders the game has already loaded: the first draw then
// finds the pipeline in graphics_pipeline's map, and the driver's own cache holds the compiled code for later runs.
// A shader the game has not loaded yet is read from spirv/ on the spot (shader_prebuild, no code block needed), so the
// whole manifest is built from the first frames, while the game is still booting and the GPU is idle. With the async
// compile worker the pipelines go into its queue behind any a draw asks for, never more than a few at a time. An entry
// whose .spv is missing or unreadable is dropped from this run's list (the game reports the shader when it uses it).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

#include "nvn_pipeline.h"
#include "nvn_shaders.h"
#include "nvn_vk.h"
#include "platform.h"
#include "phase.h"

namespace nx::nvn {

namespace {

constexpr char kMagic[8] = {'N', 'X', 'P', 'L', 'M', 'F', '1', 0};
constexpr size_t kHash = 16;  // shader_hash: 16 hex characters

struct Header {
    char magic[8];
    uint32_t key_size, record_size;
};
struct Record {
    char vs[kHash], fs[kHash];  // all zero: no such stage
    unsigned char key[sizeof(PipelineKey)];
};
using RecordKey = ByteKey<sizeof(Record)>;

std::vector<Record> g_records;
std::unordered_set<RecordKey, ByteKeyHash> g_seen;
std::vector<uint32_t> g_pending;  // indices into g_records not created yet
size_t g_cursor = 0, g_flushed = 0;
bool g_loaded = false, g_rewrite = false;
uint64_t g_warmed = 0, g_warm_ns = 0, g_from_file = 0, g_skipped = 0;

std::string path() { return plat::data_root() + "/pipelines.manifest"; }

void load() {
    if (g_loaded) return;
    g_loaded = true;
    FILE* f = plat::fopen_utf8(path(), "rb");
    if (!f) return;
    Header h{};
    if (std::fread(&h, sizeof h, 1, f) != 1 || std::memcmp(h.magic, kMagic, 8) != 0 || h.key_size != sizeof(PipelineKey) ||
        h.record_size != sizeof(Record)) {
        std::fclose(f);
        g_rewrite = true;  // another build's layout: start the file again
        log("nvn/warm: pipelines.manifest is from another build, ignored and rewritten");
        return;
    }
    Record r;
    while (std::fread(&r, sizeof r, 1, f) == 1) {
        RecordKey k;
        std::memcpy(k.b, &r, sizeof r);
        if (!g_seen.insert(k).second) continue;
        g_pending.push_back(uint32_t(g_records.size()));
        g_records.push_back(r);
    }
    std::fclose(f);
    g_flushed = g_records.size();
    g_from_file = g_records.size();
    log("nvn/warm: %zu pipelines in pipelines.manifest", g_records.size());
}

std::string hash_of(const char (&h)[kHash]) { return std::string(h, kHash); }

}  // namespace

// graphics_pipeline made `key`: remember it for the next runs.
void pipeline_manifest_note(const PipelineKey& key) {
    load();
    Record r;
    std::memset(&r, 0, sizeof r);
    if (key.vs) std::memcpy(r.vs, key.vs->hash.data(), std::min(kHash, key.vs->hash.size()));
    if (key.fs) std::memcpy(r.fs, key.fs->hash.data(), std::min(kHash, key.fs->hash.size()));
    std::memcpy(r.key, &key, sizeof key);  // raw bytes: the key's padding is zero (draw_call memsets it)
    const PipelineKey* base = reinterpret_cast<const PipelineKey*>(r.key);
    std::memset(r.key + (reinterpret_cast<const unsigned char*>(&base->vs) - r.key), 0, sizeof base->vs);
    std::memset(r.key + (reinterpret_cast<const unsigned char*>(&base->fs) - r.key), 0, sizeof base->fs);
    RecordKey k;
    std::memcpy(k.b, &r, sizeof r);
    if (g_seen.insert(k).second) g_records.push_back(r);  // not pending: it exists in this process already
}

// Appends what this run added (called with the pipeline cache save).
void pipeline_manifest_flush() {
    if (!g_loaded || (g_flushed >= g_records.size() && !g_rewrite)) return;
    FILE* f = plat::fopen_utf8(path(), g_rewrite ? "wb" : "ab");
    if (!f) return;
    if (g_rewrite || std::ftell(f) == 0) {
        Header h{};
        std::memcpy(h.magic, kMagic, 8);
        h.key_size = sizeof(PipelineKey), h.record_size = sizeof(Record);
        std::fwrite(&h, sizeof h, 1, f);
        if (g_rewrite) g_flushed = 0;  // everything known goes in again
    }
    size_t n = g_records.size() - g_flushed;
    if (std::fwrite(g_records.data() + g_flushed, sizeof(Record), n, f) == n) g_flushed = g_records.size(), g_rewrite = false;
    std::fclose(f);
}

// Creates pending pipelines whose shaders are loaded, for at most the budget. Called once per present.
void pipeline_warm_step() {
    static const uint64_t budget_ns = [] {
        const char* e = std::getenv("NX_PIPELINE_WARM_MS");
        return uint64_t((e ? std::atof(e) : 3.0) * 1e6);
    }();
    if (!budget_ns) return;
    load();
    if (g_pending.empty()) return;
    ReplayPhase phase_scope("pipeline warm-up");
    const uint64_t t0 = plat::monotonic_ns();
    size_t scanned = 0;
    // At most this many warm-up pipelines waiting for the compile worker (NX_PIPELINE_WARM_QUEUE; async compile only).
    static const size_t max_queued = [] {
        const char* e = std::getenv("NX_PIPELINE_WARM_QUEUE");
        return size_t(e ? std::max(1, std::atoi(e)) : 8);
    }();
    const bool async = async_pipelines();
    while (!g_pending.empty() && scanned < 512 && plat::monotonic_ns() - t0 < budget_ns) {
        if (async && pipeline_queue_depth() >= max_queued) break;
        if (g_cursor >= g_pending.size()) g_cursor = 0;
        scanned++;
        const Record& r = g_records[g_pending[g_cursor]];
        auto shader = [](const char (&h)[kHash]) -> const ShaderInfo* {
            if (!h[0]) return nullptr;
            const std::string name = hash_of(h);
            const ShaderInfo* s = shader_by_hash(name);
            return s ? s : shader_prebuild(name);
        };
        const ShaderInfo* vs = shader(r.vs);
        const ShaderInfo* fs = shader(r.fs);
        if ((r.vs[0] && !vs) || (r.fs[0] && !fs) || !vs) {  // no usable .spv (or a record with no vertex stage): stale
            g_skipped++;
            g_pending[g_cursor] = g_pending.back();
            g_pending.pop_back();
            continue;
        }
        PipelineKey key;
        std::memcpy(&key, r.key, sizeof key);
        key.vs = vs, key.fs = fs;
        std::vector<const ShaderInfo*> stages{vs};
        if (fs) stages.push_back(fs);
        if (async) pipeline_submit_low_priority(true);  // behind the pipelines draws ask for
        graphics_pipeline(key, program_layout(stages));
        if (async) pipeline_submit_low_priority(false);
        g_warmed++;
        g_pending[g_cursor] = g_pending.back();  // swap-remove: the cursor now points at an unseen entry
        g_pending.pop_back();
    }
    g_warm_ns += plat::monotonic_ns() - t0;
}

void pipeline_warm_log() {
    if (!g_from_file) return;
    log("nvn/warm: %llu of %llu started ahead (%.1f ms on the replay thread), %zu still to start, %llu dropped (no usable .spv)",
        (unsigned long long)g_warmed, (unsigned long long)g_from_file, double(g_warm_ns) / 1e6, g_pending.size(),
        (unsigned long long)g_skipped);
}

}  // namespace nx::nvn
