// Texture incarnations (nvn.h, docs/nvn/DEBUG.md #55). A submit is replayed on the thread that submits it (or the
// replay thread) while the game's other threads keep calling nvnTextureInitialize / nvnTextureFinalize: Wonder
// re-initializes the structs of its dynamic-resolution targets every frame with new sizes and memory. Looked up by
// guest address, one texture could then change in the middle of a replay: a pass rendered into the old image and a
// later draw sampled the new one (fresh, stale), or sizes no longer matched (the intermittent horizon band).
//
// Every change of a texture's registry entry records the object it retires, with an epoch, under objects_lock. A
// replay takes a mark (the epoch) when it begins, and its lookups return the object that was current at the mark: the
// one retired by the first change after it, else the current one. Retired objects are deferred objects, freed by
// drain_objects under the GPU lock (no replay then), which forgets the records at the same time.
//
// Thread roles: game threads (HLE procs: Initialize/Finalize, getters, pool registration, recording) never set a mark
// and see the current object; only gpu_submit sets one, for its own thread. Lock order is unchanged: the GPU lock,
// then objects_lock; nothing here waits for the GPU lock.
#include <string>
#include <algorithm>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <map>
#include <utility>
#include <vector>

#include <nx/game.h>

#include "nvn.h"

namespace nx::nvn {

namespace {

std::atomic<uint64_t> g_epoch{1};  // bumped under objects_lock (alone) by each recorded change
// guest -> (epoch of the change, object it retired; null: there was none), in epoch order. Under objects_lock.
std::unordered_map<uint64_t, std::vector<std::pair<uint64_t, Object*>>> g_retired;
std::atomic<uint64_t> g_resolved_old{0};  // replay lookups answered with a retired incarnation

}  // namespace

bool texture_race_old() {
    static const bool old = [] {
        const char* e = std::getenv("NX_TEXTURE_RACE_OLD");
        return e && e[0] == '1';
    }();
    return old;
}

bool mark_empty_old() {
    static const bool on = std::getenv("NX_MARK_EMPTY_OLD") != nullptr;
    return on;
}

void note_replaced(uint64_t guest) {
    if (texture_race_old()) return;
    auto it = objects().find(guest);
    Object* current = it == objects().end() ? nullptr : it->second.get();
    g_retired[guest].push_back({g_epoch.fetch_add(1, std::memory_order_acq_rel) + 1, current});
}

// ---- copies of texture and sampler structs (nvn.h) ----------------------------------------------------------------
namespace {
constexpr uint64_t kCopyMagic = 0x4449595043584Eull;  // "NXCPYID"
constexpr uint64_t kCopyKeyBit = 0xC000000000000000ull;  // host key of a tagged texture: kCopyKeyBit | id
std::unordered_map<uint64_t, uint64_t> g_copy_home;     // id -> the address the struct was initialized at (objects lock)
std::atomic<uint64_t> g_copy_id{1};
}  // namespace

bool copies_wanted() {
    static const bool on = std::string(game::kInfo.id) != "wonder" && !std::getenv("NX_NO_COPY_TAGS");
    return on;
}

uint64_t tag_object_locked(uint64_t guest) {  // under objects_lock
    if (!copies_wanted() || !guest) return 0;
    uint64_t id = g_copy_id.fetch_add(1);
    st<uint64_t>(guest, kCopyMagic);
    st<uint64_t>(guest + 8, id);
    g_copy_home[id] = guest;
    return id;
}

uint64_t tag_object(uint64_t guest) {
    if (!copies_wanted() || !guest) return 0;
    std::lock_guard lk(objects_lock());
    return tag_object_locked(guest);
}

uint64_t copy_home(uint64_t guest) {
    if (!copies_wanted() || guest <= 0x10000 || (guest & 7) || ld<uint64_t>(guest) != kCopyMagic) return guest;
    std::lock_guard lk(objects_lock());
    uint64_t id = ld<uint64_t>(guest + 8);
    return g_copy_home.count(id) ? (kCopyKeyBit | id) : guest;  // a host key: find_object resolves it (live, or stashed)
}

// Textures with a tag that lose their address (the stack struct a target was initialized in is reused long before the
// RenderBuffer holding a copy of it is gone) move to a host key; the oldest of kStashMax go for good.
constexpr uint64_t kCopyKey = kCopyKeyBit;
constexpr size_t kStashMax = 8192;
std::atomic<uint64_t> g_stash_clock{0};
std::deque<uint64_t> g_stash;  // ids, oldest first (objects lock)

bool stash_retiring(std::unique_ptr<Object>& o) {  // under objects_lock; true: taken
    auto* t = dynamic_cast<Texture*>(o.get());
    if (t && !t->copy_id && copies_wanted()) {
        static std::atomic<uint64_t> untagged{0};
        uint64_t n = untagged.fetch_add(1) + 1;
        if (n == 1 || n % 5000 == 0) log("nvn: %llu retired textures carried no tag (%ux%u)", (unsigned long long)n, t->width, t->height);
    }
    if (!t || !t->copy_id || !copies_wanted()) return false;
    uint64_t id = t->copy_id;
    objects()[kCopyKey | id] = std::move(o);
    g_stash.push_back(id);
    g_stash_clock.fetch_add(1, std::memory_order_relaxed);
    for (size_t scans = g_stash.size(); g_stash.size() > kStashMax && scans; scans--) {
        uint64_t oldest = g_stash.front();
        g_stash.pop_front();
        auto old = objects().find(kCopyKey | oldest);
        if (old == objects().end()) continue;
        auto* ot = dynamic_cast<Texture*>(old->second.get());
        // Resolved lately (a RenderBuffer's copy still names it): kept, the churn of temporaries goes first.
        if (ot && g_stash_clock.load() - ot->copy_touch.load() < 20000) {
            g_stash.push_back(oldest);
            continue;
        }
        if (ot) ot->copy_id = 0;  // really gone now
        std::unique_ptr<Object> dead = std::move(old->second);
        objects().erase(old);
        defer_object(std::move(dead));
    }
    return true;
}

Object* find_copy(uint64_t guest, uint64_t mark) {
    if (guest < 0x10000 || guest >= 0x1000000000ull) return nullptr;  // host keys (pool snapshots), not guest memory
    if (ld<uint64_t>(guest) != kCopyMagic) return nullptr;
    uint64_t id = ld<uint64_t>(guest + 8);
    auto it = g_copy_home.find(id);
    if (it == g_copy_home.end() || it->second == guest) return nullptr;
    static std::atomic<uint64_t> n{0};
    if (n.fetch_add(1) == 0) log("nvn: first struct copy resolved (%llx -> %llx)", (unsigned long long)guest, (unsigned long long)it->second);
    Object* home = find_object(it->second, mark);
    if (auto* t = dynamic_cast<Texture*>(home); t && t->copy_id == id) return home;
    if (home && !dynamic_cast<Texture*>(home)) return home;  // a sampler: no stash
    auto s = objects().find(kCopyKey | id);
    return s == objects().end() ? home : s->second.get();
}

Object* find_object(uint64_t guest, uint64_t mark) {
    if ((guest & 0xF000000000000000ull) == kCopyKeyBit) {  // a tagged texture by id: where it lives now, or its stash
        uint64_t id = guest & 0x0FFFFFFFFFFFFFFFull;
        auto h = g_copy_home.find(id);
        if (h != g_copy_home.end()) {
            Object* live = find_object(h->second, mark);
            if (auto* t = dynamic_cast<Texture*>(live); t && t->copy_id == id) return live;
        }
        auto s = objects().find(guest);
        if (s == objects().end()) {
            static std::atomic<int> shown{0};
            if (shown.fetch_add(1) < 10) {
                Object* live = h != g_copy_home.end() ? find_object(h->second, mark) : nullptr;
                auto* lt = dynamic_cast<Texture*>(live);
                log("nvn: tagged texture %llx is nowhere: home %llx live %p (id %llx, %ux%u) mark %llu", (unsigned long long)id,
                    (unsigned long long)(h != g_copy_home.end() ? h->second : 0), (void*)live, (unsigned long long)(lt ? lt->copy_id : 0),
                    lt ? lt->width : 0, lt ? lt->height : 0, (unsigned long long)mark);
            }
            return nullptr;
        }
        if (auto* t = dynamic_cast<Texture*>(s->second.get())) t->copy_touch.store(g_stash_clock.load(std::memory_order_relaxed));
        return s->second.get();
    }
    auto it = objects().find(guest);
    Object* current = it == objects().end() ? nullptr : it->second.get();
    if (!mark || g_retired.empty()) return current;
    auto h = g_retired.find(guest);
    if (h == g_retired.end()) return current;
    for (auto& [epoch, object] : h->second)
        if (epoch > mark) {  // the first change after the mark retired what the replay must see
            // Created after the mark (null then) and before the replay: the object the lists mean (DEBUG.md #64).
            if (!object && !mark_empty_old()) return current;
            if (object != current) {
                uint64_t n = g_resolved_old.fetch_add(1, std::memory_order_relaxed) + 1;
                if (n == 1 || n == 100 || n % 10000 == 0)
                    log("nvn: %llu replay lookups resolved a texture re-initialized or finalized mid-replay (%llx)",
                        (unsigned long long)n, (unsigned long long)guest);
            }
            return object;
        }
    return current;
}

namespace {
// (pool, id) -> (epoch of the change, the entry before it), in epoch order. Under objects_lock.
std::map<std::pair<uint64_t, uint32_t>, std::vector<std::pair<uint64_t, PoolEntry>>> g_pool_changes;
std::atomic<uint64_t> g_pool_old{0};
}  // namespace

void note_pool_change(uint64_t pool, uint32_t id, const PoolEntry& before) {
    if (texture_race_old()) return;
    g_pool_changes[{pool, id}].push_back({g_epoch.fetch_add(1, std::memory_order_acq_rel) + 1, before});
}

bool pool_entry_at(uint64_t pool, uint32_t id, uint64_t mark, PoolEntry& out) {
    if (!mark || g_pool_changes.empty()) return false;
    auto h = g_pool_changes.find({pool, id});
    if (h == g_pool_changes.end()) return false;
    for (auto& [epoch, entry] : h->second)
        if (epoch > mark) {
            out = entry;
            uint64_t n = g_pool_old.fetch_add(1, std::memory_order_relaxed) + 1;
            if (n == 1 || n % 100000 == 0)
                log("nvn: %llu replay lookups resolved a pool slot registered again mid-replay", (unsigned long long)n);
            return true;
        }
    return false;
}

namespace {
std::map<std::pair<uint64_t, uint32_t>, std::vector<std::pair<uint64_t, SamplerSlot>>> g_sampler_changes;
}  // namespace

void note_sampler_change(uint64_t pool, uint32_t id, const SamplerSlot& before) {
    if (texture_race_old()) return;
    g_sampler_changes[{pool, id}].push_back({g_epoch.fetch_add(1, std::memory_order_acq_rel) + 1, before});
}

bool sampler_entry_at(uint64_t pool, uint32_t id, uint64_t mark, SamplerSlot& out) {
    if (!mark || g_sampler_changes.empty()) return false;
    auto h = g_sampler_changes.find({pool, id});
    if (h == g_sampler_changes.end()) return false;
    for (auto& [epoch, entry] : h->second)
        if (epoch > mark) return out = entry, true;
    return false;
}

void purge_incarnations(uint64_t upto) {
    auto trim = [upto](auto& map) {
        for (auto it = map.begin(); it != map.end();) {
            auto& v = it->second;
            v.erase(std::remove_if(v.begin(), v.end(), [upto](auto& r) { return r.first <= upto; }), v.end());
            it = v.empty() ? map.erase(it) : std::next(it);
        }
    };
    trim(g_retired), trim(g_pool_changes), trim(g_sampler_changes);
}

namespace {
std::atomic<uint64_t> g_floor{UINT64_MAX};  // the last replay's mark (everything, until a replay sets one)
}
uint64_t current_epoch() { return g_epoch.load(std::memory_order_acquire); }
uint64_t replay_floor() { return g_floor.load(std::memory_order_acquire); }

// The mark is the epoch at which the submit's command lists ended recording, not the submit's start: the game's
// recording thread runs ahead of the submit thread (by more than a frame when our replay is slower than 60 fps), so by
// the time a submit starts, the next frames' textures and pool slots are already there (DEBUG.md #57).
// NX_MARK_AT_SUBMIT=1: the mark at the submit's start (#55's).
ReplayScope::ReplayScope(uint64_t lists_epoch) {
    if (texture_race_old()) {
        g_floor = UINT64_MAX;
        drain_objects();
        return;
    }
    static const bool at_submit = std::getenv("NX_MARK_AT_SUBMIT") != nullptr;
    uint64_t now;
    {
        std::shared_lock lk(objects_lock());  // orders the mark against the recorded changes (made under the lock alone)
        now = g_epoch.load(std::memory_order_acquire);
    }
    uint64_t mark = lists_epoch && !at_submit ? std::min(lists_epoch, now) : now;
    uint64_t floor = g_floor.load();
    if (floor != UINT64_MAX && mark < floor) mark = floor;  // never back: older records are gone
    g_floor = mark;
    drain_objects();
    t_replay_mark = mark;
    static std::atomic<uint64_t> serial{0};
    t_replay_serial = ++serial;
}

ReplayScope::~ReplayScope() { t_replay_mark = 0, t_replay_serial = 0; }

bool resolve_cache_on() {
    static const bool on = [] {
        const char* e = std::getenv("NX_RESOLVE_CACHE");
        return !(e && e[0] == '0');
    }();
    return on;
}

}  // namespace nx::nvn
