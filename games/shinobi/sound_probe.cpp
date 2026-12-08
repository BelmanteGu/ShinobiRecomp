// Debug aid (NX_SOUND_TRACE=1): what the game asks of its sound, and what Wwise answers. The cutscene videos carry no
// audio track: their sound is Wwise's, posted by the game (VideoPlayerWidget._Play -> SoundManager.PlaySound with the
// VideoData's CinematicSoundID; the lines of dialogue -> SoundManager.PlayVoice("Voice_" + the subtitle's key)). Logged
// here: SoundManager.PlaySound / PlayMusic / PlayVoice and every AkSoundEngine.PostEvent overload, with the playing id
// Wwise returns (0: the event was refused, e.g. its bank is not loaded). Addresses: update v262144 (dump.cs).
#include <atomic>
#include <cstdlib>
#include <string>
#include <utility>

#include <nx/runtime.h>

namespace nx {
namespace {

std::atomic<int> g_lines{0};
constexpr int kMaxLines = 3000;

bool more() { return g_lines.fetch_add(1, std::memory_order_relaxed) < kMaxLines; }

std::string il2cpp_text(uint64_t str) {
    if (!str) return "(null)";
    int32_t n = ld<int32_t>(str + 0x10);
    std::string s;
    for (int32_t k = 0; k < n && k < 96; k++) {
        uint16_t ch = ld<uint16_t>(str + 0x14 + 2 * uint64_t(k));
        s += ch < 0x80 ? char(ch) : '?';
    }
    return s;
}

enum Kind { kSoundId, kMusicId, kVoiceKey, kEventId, kEventName };

struct Probe {
    uint64_t off;
    const char* name;
    Kind kind;
    Fn orig;
};

Probe g_probes[] = {
    {0x20F4430, "SoundManager.PlaySound", kSoundId, nullptr},
    {0x20F6140, "SoundManager.PlayMusic", kMusicId, nullptr},
    {0x20F8B50, "SoundManager.PlayVoice", kVoiceKey, nullptr},
    {0x1C11910, "AkSoundEngine.PostEvent(id, u64, flags, cb, cookie, ...)", kEventId, nullptr},
    {0x1C11A80, "AkSoundEngine.PostEvent(id, u64, flags, cb, cookie, n)", kEventId, nullptr},
    {0x1C11BE0, "AkSoundEngine.PostEvent(id, u64, flags, cb, cookie)", kEventId, nullptr},
    {0x1C11D10, "AkSoundEngine.PostEvent(id, u64)", kEventId, nullptr},
    {0x1C11DB0, "AkSoundEngine.PostEvent(name, u64, flags, cb, cookie, ...)", kEventName, nullptr},
    {0x1C11F40, "AkSoundEngine.PostEvent(name, u64, flags, cb, cookie, n)", kEventName, nullptr},
    {0x1C120C0, "AkSoundEngine.PostEvent(name, u64, flags, cb, cookie)", kEventName, nullptr},
    {0x1C12210, "AkSoundEngine.PostEvent(name, u64)", kEventName, nullptr},
    {0x1C20FD0, "AkSoundEngine.PostEvent(id, go, flags, cb, cookie, ...)", kEventId, nullptr},
    {0x1C21210, "AkSoundEngine.PostEvent(id, go, flags, cb, cookie, n)", kEventId, nullptr},
    {0x1C21440, "AkSoundEngine.PostEvent(id, go, flags, cb, cookie)", kEventId, nullptr},
    {0x1C21640, "AkSoundEngine.PostEvent(id, go)", kEventId, nullptr},
    {0x1C217B0, "AkSoundEngine.PostEvent(name, go, flags, cb, cookie, ...)", kEventName, nullptr},
    {0x1C21A00, "AkSoundEngine.PostEvent(name, go, flags, cb, cookie, n)", kEventName, nullptr},
    {0x1C21C40, "AkSoundEngine.PostEvent(name, go, flags, cb, cookie)", kEventName, nullptr},
    {0x1C21E50, "AkSoundEngine.PostEvent(name, go)", kEventName, nullptr},
};

template <int I>
void probe(CPU& c) {
    Probe& p = g_probes[I];
    const uint64_t a0 = c.x[0], a1 = c.x[1];
    std::string what;
    if (p.kind == kVoiceKey || p.kind == kEventName) what = "\"" + il2cpp_text(a0) + "\"";
    else what = std::to_string(uint32_t(a0));
    p.orig(c);
    if (!more()) return;
    if (p.kind == kSoundId || p.kind == kMusicId || p.kind == kVoiceKey)
        log("sound: %s(%s, %llx)", p.name, what.c_str(), (unsigned long long)a1);
    else
        log("sound: %s(%s, %llx) -> playing id %u%s", p.name, what.c_str(), (unsigned long long)a1, uint32_t(c.x[0]),
            uint32_t(c.x[0]) ? "" : " (REFUSED)");
}

template <int... I>
constexpr Fn probe_fn(int i, std::integer_sequence<int, I...>) {
    Fn fns[] = {probe<I>...};
    return fns[i];
}

}  // namespace

// From game::after_init, after the function table exists.
void shinobi_sound_probe_install() {
    if (!std::getenv("NX_SOUND_TRACE")) return;
    const LoadedModule* m = module_at(find_symbol("nnMain"));
    if (!m || !m->table) return;
    constexpr int n = int(sizeof g_probes / sizeof g_probes[0]);
    int ok = 0;
    for (int i = 0; i < n; i++) {
        Probe& p = g_probes[i];
        Fn& slot = m->table[p.off / 4];
        uint32_t first = ld<uint32_t>(m->base + p.off);
        if (!slot || (first & 0x1F000000u) == 0x10000000u) {  // not in the table, or starts with adr/adrp
            log("sound trace: %s (main+0x%llx) not hooked", p.name, (unsigned long long)p.off);
            continue;
        }
        p.orig = hook_original(m, p.off);
        slot = probe_fn(i, std::make_integer_sequence<int, sizeof g_probes / sizeof g_probes[0]>{});
        ok++;
    }
    log("sound trace: %d of %d sound entry points hooked", ok, n);
}

}  // namespace nx
