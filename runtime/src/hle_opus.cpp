// hwopus: the console's Opus decoder service (nn::audio::HardwareOpusDecoder). The host's libopus (dlopen'ed: no
// headers needed, the API used is four stable functions) decodes the packets; without it the decoder answers with the
// right sizes and silence (the PCM buffer is zero), which keeps the game's audio threads timed as on the console. The packet is "u32 BE size, u32 BE final range, payload";
// the frame length comes from the Opus TOC byte (RFC 6716 section 3.1).
#include <algorithm>
#include <cstring>
#include <mutex>

#ifndef _WIN32
#include <dlfcn.h>
#endif

#include "ipc.h"

#ifdef NX_STATIC_OPUS
#include <opus.h>
#endif

namespace nx {
namespace {

// libopus, found at run time. opus_decoder_create / opus_decode / opus_decoder_destroy / opus_decoder_ctl.
struct OpusApi {
    void* (*create)(int32_t, int, int*) = nullptr;
    int (*decode)(void*, const unsigned char*, int32_t, int16_t*, int, int) = nullptr;
    void (*destroy)(void*) = nullptr;
    bool ok = false;
};

const OpusApi& opus_api() {
    static OpusApi api;
    static std::once_flag once;
    std::call_once(once, [] {
#ifdef NX_STATIC_OPUS  // Android: libopus is linked into the app
        api.create = [](int32_t r, int c, int* e) -> void* { return opus_decoder_create(r, c, e); };
        api.decode = [](void* d, const unsigned char* p, int32_t n, int16_t* o, int f, int fec) {
            return opus_decode(static_cast<OpusDecoder*>(d), p, n, o, f, fec);
        };
        api.destroy = [](void* d) { opus_decoder_destroy(static_cast<OpusDecoder*>(d)); };
        api.ok = true;
#elif !defined(_WIN32)
        for (const char* name : {"libopus.so.0", "libopus.0.dylib", "libopus.so"}) {
            if (void* h = dlopen(name, RTLD_NOW)) {
                api.create = reinterpret_cast<decltype(api.create)>(dlsym(h, "opus_decoder_create"));
                api.decode = reinterpret_cast<decltype(api.decode)>(dlsym(h, "opus_decode"));
                api.destroy = reinterpret_cast<decltype(api.destroy)>(dlsym(h, "opus_decoder_destroy"));
                api.ok = api.create && api.decode && api.destroy;
                if (api.ok) break;
            }
        }
#endif
        log("hwopus: %s", api.ok ? "decoding with the host's libopus" : "no libopus, the decoder answers silence");
    });
    return api;
}

// One decoder state, freed with the service object.
struct OpusState {
    void* dec = nullptr;
    ~OpusState() {
        if (dec) opus_api().destroy(dec);
    }
};

// Samples per channel in one packet at `rate` Hz, from its TOC byte and frame-count code.
uint32_t packet_samples(const uint8_t* p, size_t size, uint32_t rate) {
    if (size < 1) return 0;
    unsigned config = p[0] >> 3, code = p[0] & 3;
    double ms;
    if (config < 12) ms = (double[]){10, 20, 40, 60}[config & 3];
    else if (config < 16) ms = (config & 1) ? 20 : 10;
    else ms = (double[]){2.5, 5, 10, 20}[config & 3];
    unsigned frames = code == 0 ? 1 : code == 3 ? (size > 1 ? p[1] & 0x3f : 1) : 2;
    return uint32_t(ms * frames * rate / 1000.0);
}

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

std::shared_ptr<Service> make_decoder(uint32_t rate, uint32_t channels) {
    auto s = std::make_shared<Service>("IHardwareOpusDecoder");
    auto state = std::make_shared<OpusState>();
    if (const OpusApi& api = opus_api(); api.ok && (rate == 8000 || rate == 12000 || rate == 16000 || rate == 24000 || rate == 48000)) {
        int err = 0;
        state->dec = api.create(int32_t(rate), int(channels), &err);
        if (err) state->dec = nullptr;
    }
    // DecodeInterleaved (old 0, WithPerf 4/6, current 8): in A/X: the packet; out B/C: PCM s16; raw out: consumed,
    // samples (+ time taken for the WithPerf ones).
    for (uint32_t cmd : {0u, 4u, 6u, 8u}) {
        s->cmds[cmd] = [rate, channels, cmd, state](IpcCtx& c) {
            Buffer in = c.in_buf(0), out = c.out_buf(0);
            uint32_t consumed = 0, samples = 0;
            if (in.addr && in.size >= 8) {
                const auto* p = reinterpret_cast<const uint8_t*>(in.addr);
                uint32_t payload = be32(p);
                consumed = 8 + payload;
                samples = packet_samples(p + 8, std::min<uint64_t>(payload, in.size - 8), rate);
            }
            uint64_t bytes = std::min<uint64_t>(out.size, uint64_t(samples) * channels * 2);
            if (out.addr && bytes) std::memset(reinterpret_cast<void*>(out.addr), 0, bytes);
            if (state->dec && out.addr && samples && in.addr && in.size >= 8) {
                const auto* p = reinterpret_cast<const uint8_t*>(in.addr);
                const uint32_t payload = uint32_t(std::min<uint64_t>(be32(p), in.size - 8));
                int n = opus_api().decode(state->dec, p + 8, int32_t(payload), reinterpret_cast<int16_t*>(out.addr),
                                          int(std::min<uint64_t>(out.size / (channels * 2), samples)), 0);
                if (n > 0) samples = uint32_t(n);
            }
            c.push<int32_t>(int32_t(consumed));
            c.push<int32_t>(int32_t(samples));
            if (cmd == 4 || cmd == 6) c.push<uint64_t>(0);
            return 0u;
        };
    }
    s->cmds[1] = [](IpcCtx&) { return 0u; };  // SetContext
    return s;
}

// Work buffer size: what the decoder would ask the caller to provide; any plausible size works for a decoder that
// keeps no state.
constexpr uint32_t kWorkBuffer = 0x10000;

}  // namespace

ServiceRegistrar r_hwopus("hwopus", [] {
    auto s = std::make_shared<Service>("hwopus");
    // 0 OpenHardwareOpusDecoder, 4 ...Ex: in {u32 sample_rate, u32 channel_count, ...}.
    for (uint32_t cmd : {0u, 4u}) {
        s->cmds[cmd] = [](IpcCtx& c) {
            c.push_object(make_decoder(c.arg<uint32_t>(0) ? c.arg<uint32_t>(0) : 48000, std::max(1u, c.arg<uint32_t>(4))));
            return 0u;
        };
    }
    // 1 GetWorkBufferSize, 5 ...Ex, 8 ...ExEx; 3, 7 and 9 for multistream.
    for (uint32_t cmd : {1u, 3u, 5u, 7u, 8u, 9u}) s->cmds[cmd] = [](IpcCtx& c) { c.push<uint32_t>(kWorkBuffer); return 0u; };
    // 2 OpenHardwareOpusDecoderForMultiStream, 6 ...Ex: in {u32 sample_rate, u8 channel_count, ...}.
    for (uint32_t cmd : {2u, 6u}) {
        s->cmds[cmd] = [](IpcCtx& c) {
            c.push_object(make_decoder(c.arg<uint32_t>(0) ? c.arg<uint32_t>(0) : 48000,
                                       std::max(1u, uint32_t(c.arg<uint8_t>(4)))));
            return 0u;
        };
    }
    return s;
});

}  // namespace nx
