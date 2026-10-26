// hwopus: the console's Opus decoder service (nn::audio::HardwareOpusDecoder). There is no libopus here: the decoder
// answers with the right sizes and silence (the PCM buffer is zero), which is all a muted or headless run needs, and
// keeps the game's audio threads timed as on the console. The packet is "u32 BE size, u32 BE final range, payload";
// the frame length comes from the Opus TOC byte (RFC 6716 section 3.1).
#include <algorithm>
#include <cstring>

#include "ipc.h"

namespace nx {
namespace {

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
    // DecodeInterleaved (old 0, WithPerf 4/6, current 8): in A/X: the packet; out B/C: PCM s16; raw out: consumed,
    // samples (+ time taken for the WithPerf ones).
    for (uint32_t cmd : {0u, 4u, 6u, 8u}) {
        s->cmds[cmd] = [rate, channels, cmd](IpcCtx& c) {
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
