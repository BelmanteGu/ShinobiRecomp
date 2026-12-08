// Persistent copies of the buffers draws read, across submits (from FighterZRecomp 2b08e0b; its study docs/studies/a32-research-1203.md, item 1).
//
// The upload ring is reused every submit (nvn_dedup.cpp dedups within one), so a buffer the game never touches again
// (a character's vertices read as a texel buffer, 125,550 texels) was copied from guest memory every drawn frame:
// 11.3 MB per drawn frame on the Galaxy A32, a third of the render thread in memcpy. Here a buffer of 16 KB or more
// gets a GPU buffer of its own and a CPU shadow of its bytes. When a draw binds it again the guest bytes are compared
// with the shadow: the same, the GPU copy serves as is; changed, the 256-byte chunks that differ are patched in if no
// submit in flight still reads the copy, else the draw takes a ring copy as before. As ACNH-Universal PR #300 (after
// Timqt/d2r-android's nvn_vulkan_delta.inc, MIT). Copies unused for 600 submits are freed; at most 96 MB (48 MB under
// 6 GB of RAM). NX_PERSIST=0 turns it off.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#include "nvn_vk.h"
#include "platform.h"

namespace nx::nvn {

using namespace vk;

namespace {

struct Copy {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* map = nullptr;
    uint64_t size = 0, padded = 0, used = 0;  // used: the last submit serial that bound it
    std::vector<uint8_t> shadow;
    int watch = -1;      // write_watch.cpp slot: the bytes are only compared again after the game wrote them
    bool dirty = false;  // written, not yet compared (a draw took a ring copy while the GPU still read this one)
};
struct Key {
    const uint8_t* p;
    uint64_t size;
    bool operator==(const Key& o) const { return p == o.p && size == o.size; }
};
struct KeyHash {
    size_t operator()(const Key& k) const { return std::hash<uintptr_t>()(uintptr_t(k.p) ^ k.size * 0x9E3779B97F4A7C15ull); }
};
std::unordered_map<Key, Copy, KeyHash> g_copies;
uint64_t g_bytes = 0, g_hits = 0, g_patched = 0, g_fallback = 0, g_made = 0, g_patch_bytes = 0, g_clean = 0;

// NX_PERSIST=0/1. Default: on everywhere but Android, where the write-fault path (platform_android.cpp on_fault) is
// still to be checked on a phone with this game (2026-12-04: measured on the PC stand-in only, upload 9 -> 3.6 MB).
bool enabled() {
    static const bool on = [] {
        if (const char* e = std::getenv("NX_PERSIST")) return e[0] == '1';
#if defined(__ANDROID__)
        return false;
#else
        return true;
#endif
    }();
    return on;
}
bool low_memory_device() {  // under 6 GB of RAM (the Galaxy A32: 3.6 GB)
    static const bool low = [] {
#if defined(_WIN32)
        return false;
#else
        long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
        return pages > 0 && size > 0 && double(pages) * double(size) < 6e9;
#endif
    }();
    return low;
}
uint64_t budget() { return low_memory_device() ? 48ull << 20 : 96ull << 20; }

void destroy(Copy& c) {
    if (c.watch >= 0) plat::write_watch_remove_slot(c.watch);
    p_vkDestroyBuffer(vk_device(), c.buffer, nullptr);
    p_vkFreeMemory(vk_device(), c.memory, nullptr);
    g_bytes -= c.padded;
}

// Frees copies no submit in flight reads and none bound for 600 submits (all retired ones when over budget).
void evict(uint64_t now, uint64_t completed, bool all_retired) {
    for (auto it = g_copies.begin(); it != g_copies.end();) {
        Copy& c = it->second;
        if (c.used <= completed && (all_retired || now - c.used > 600)) destroy(c), it = g_copies.erase(it);
        else ++it;
    }
}

bool make(const uint8_t* p, uint64_t size, uint64_t padded, Copy& c) {
    VkDevice d = vk_device();
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = padded;
    bi.usage = kUploadUsage;
    if (p_vkCreateBuffer(d, &bi, nullptr, &c.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    p_vkGetBufferMemoryRequirements(d, c.buffer, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = upload_memory_type(req.memoryTypeBits);  // coherent: patches need no flush
    void* m = nullptr;
    if (p_vkAllocateMemory(d, &ai, nullptr, &c.memory) != VK_SUCCESS || p_vkBindBufferMemory(d, c.buffer, c.memory, 0) ||
        p_vkMapMemory(d, c.memory, 0, VK_WHOLE_SIZE, 0, &m) != VK_SUCCESS) {
        p_vkDestroyBuffer(d, c.buffer, nullptr);
        if (c.memory) p_vkFreeMemory(d, c.memory, nullptr);
        return false;
    }
    c.map = static_cast<uint8_t*>(m), c.size = size, c.padded = padded;
    c.shadow.assign(p, p + size);
    c.watch = plat::write_watch_add_slot(uint64_t(uintptr_t(p)), size);
    std::memcpy(c.map, p, size);
    if (padded > size) std::memset(c.map + size, 0, padded - size);
    g_bytes += padded, g_made++;
    return true;
}

}  // namespace

bool persist_upload(const uint8_t* p, uint64_t size, uint64_t padded, uint64_t align, Upload& out) {
    if (!enabled() || size < (16u << 10) || align > 256) return false;
    const uint64_t now = gpu_serial() + 1, completed = frame_completed();
    auto it = g_copies.find({p, size});
    if (it == g_copies.end()) {
        if (g_bytes + padded > budget()) evict(now, completed, true);
        if (g_bytes + padded > budget()) return false;
        Copy c;
        if (!make(p, size, padded, c)) return false;
        it = g_copies.emplace(Key{p, size}, std::move(c)).first;
    } else {
        Copy& c = it->second;
        // Watched: compared only when the game wrote into its pages since the last look (no read of the guest bytes).
        if (c.watch >= 0 && plat::write_watch_take_slot(c.watch)) c.dirty = true;
        if (c.watch >= 0 && !c.dirty) {
            g_hits++, g_clean++;
        } else if (std::memcmp(c.shadow.data(), p, size) != 0) {
            if (c.used > completed) return g_fallback++, false;  // a submit in flight reads it: a ring copy instead
            c.dirty = false;
            for (uint64_t k = 0; k < size; k += 256) {
                const uint64_t n = std::min<uint64_t>(256, size - k);
                if (std::memcmp(c.shadow.data() + k, p + k, n) == 0) continue;
                std::memcpy(c.shadow.data() + k, p + k, n), std::memcpy(c.map + k, p + k, n), g_patch_bytes += n;
            }
            g_patched++;
        } else {
            c.dirty = false;
            g_hits++;
        }
    }
    Copy& c = it->second;
    c.used = now;
    out = {c.buffer, 0, c.map};
    static uint64_t calls = 0;
    if (++calls % 20000 == 0) {
        log("nvn: persistent copies: %zu (%.1f MB), %llu hits (%llu unwritten, not compared), %llu patched (%.1f MB), "
            "%llu in flight (ring), %llu made", g_copies.size(), double(g_bytes) / 1e6, (unsigned long long)g_hits,
            (unsigned long long)g_clean, (unsigned long long)g_patched, double(g_patch_bytes) / 1e6,
            (unsigned long long)g_fallback, (unsigned long long)g_made);
        g_hits = g_patched = g_fallback = g_made = g_patch_bytes = g_clean = 0;
        evict(now, completed, false);
    }
    return true;
}

}  // namespace nx::nvn
