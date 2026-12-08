// The cutscene videos with picture and sound: libmovie answered on the host (NX_VIDEO=1; the stub stays the default).
// Study: reference/CastlevaniaRecomp/docs/castlevania/studies/video-1510.md. Shared by the demo and the full game (games/castlevania-full includes
// this file: same Unity 2022.3.62f2, same libmovie 19.3.16, the same 25 imports, the same media code 0x3340 further).
//
// libmovie (nn::movie, SDK 19.3.16) lives in subsdk0, which this build does not load. main imports 25 of its
// functions, and Unity's Switch media backend (main+0x1268000..0x1271000) drives two pimpl objects through their
// vtables: movie::Extractor (16 bytes: vtable, impl) and movie::Decoder (16 bytes: vtable, impl). Everything after
// the decoder is Unity's own: it uploads the NV12 planes of each video frame to two textures (R8 at w x h, RG8 at
// w/2 x h/2, GfxDevice vtable+0x398) and converts them in a shader into the VideoPlayer's render texture; it copies
// the PCM16 of the audio decoder into the AudioSampleProvider that the game's FmodVideoPlayerSound feeds to FMOD.
// So the host answers at the libmovie level:
//
//   * Extractor: a demuxer reading through the ClientStreamReader Unity hands to SetDataSource (vtable+0x78; the reader
//     reads the clip out of the Addressables bundle, LZ4 chunks and all).
//   * Decoder: h264 / aac decoders run synchronously inside SendInputBufferForDecode (and drained again in
//     ReleaseOutputBufferIndex) on the guest thread that calls them; frames go to guest output buffers (NV12, PCM16)
//     and Unity's DecoderEvents (four nn::os events: input available, output available, format changed, error) are
//     signalled through the guest nn::os::SignalEvent.
//   * Buffer and MediaData: their layout is libmovie's (Buffer: offset@0, size@4, owned@0x10, capacity@0x18,
//     data@0x28; MediaData: one pointer, here to a host key/value map).
//
// Two backends behind the same functions (exb_* / decb_*), picked at build time:
//   * Linux/macOS desktop: FFmpeg 8 loaded with dlopen (libavformat.so.62 / libavcodec.so.62 / libavutil.so.60); its
//     headers are only needed at build time (private/third_party/ffmpeg-8.0.1-headers, CMakeLists.txt). The mov
//     demuxer streams through the guest reader.
//   * Android: the NDK media API (libmediandk: AMediaExtractor, AMediaCodec, the phone's hardware H.264 decoder). The
//     clip is first copied through the guest reader into a memfd (AMediaExtractor reads on threads of its own, which
//     must not call guest code), then AMediaExtractor_setDataSourceFd.
// Without a backend, or when it fails to load, NX_VIDEO=1 logs why and the stub (video_stub.cpp) keeps the game going.
//
// Switches: NX_VIDEO=1 on / 0 off (unset: kVideoDefaultOn below), NX_VIDEO_TRACE=1, NX_VIDEO_THREADS=n (FFmpeg).
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <nx/runtime.h>

#if defined(__ANDROID__)
#define NX_VIDEO_NDK 1
#define NX_VIDEO_FFMPEG 0
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif !defined(_WIN32) && __has_include(<libavformat/avformat.h>) && __has_include(<libavcodec/avcodec.h>)
#define NX_VIDEO_NDK 0
#define NX_VIDEO_FFMPEG 1
#include <dlfcn.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/mathematics.h>
}
#else
#define NX_VIDEO_NDK 0
#define NX_VIDEO_FFMPEG 0
#endif
#define NX_VIDEO_BACKEND (NX_VIDEO_FFMPEG || NX_VIDEO_NDK)

namespace nx {

bool shinobi_video_enabled();

// Default when NX_VIDEO is not set. Stays false until the PC path has played a clip in the game; then true on Android
// (the target) and on the desktop.
constexpr bool kVideoDefaultOn = true;

namespace {

// ---- guest helpers --------------------------------------------------------------------------------------------

[[maybe_unused]] constexpr uint32_t kStatusOk = 0, kStatusError = 0x1000, kStatusEndOfStream = 0x2000;

// Calls guest `fn` with up to six arguments on context c and gives the caller's registers back.
uint64_t gcall(CPU& c, uint64_t fn, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t a3 = 0,
               uint64_t a4 = 0, uint64_t a5 = 0) {
    uint64_t saved[32];
    std::memcpy(saved, c.x, sizeof saved);
    c.x[0] = a0, c.x[1] = a1, c.x[2] = a2, c.x[3] = a3, c.x[4] = a4, c.x[5] = a5;
    call(c, fn);
    uint64_t r = c.x[0];
    std::memcpy(c.x, saved, sizeof saved);
    return r;
}

bool trace() {
    static const bool t = std::getenv("NX_VIDEO_TRACE") != nullptr;
    return t;
}

// Guest memory for the decoders' buffers: kernel_alloc never frees, so released blocks are kept by size and reused
// (one clip at a time needs ~30 MB).
std::mutex g_pool_lock;
std::multimap<uint64_t, uint64_t> g_pool;

uint64_t pool_get(uint64_t size) {
    size = (size + 0xFFF) & ~0xFFFull;
    std::lock_guard lk(g_pool_lock);
    auto it = g_pool.find(size);
    if (it != g_pool.end()) {
        uint64_t a = it->second;
        g_pool.erase(it);
        return a;
    }
    return kernel_alloc(size);
}

void pool_put(uint64_t addr, uint64_t size) {
    if (!addr) return;
    size = (size + 0xFFF) & ~0xFFFull;
    std::lock_guard lk(g_pool_lock);
    g_pool.emplace(size, addr);
}

// Strings handed to the guest (MediaData::FindString) live in guest memory, interned: the guest must not read the
// host heap (nx/cpu.h: guest memory never overlaps it).
uint64_t guest_string(const std::string& s) {
    static std::mutex lock;
    static std::map<std::string, uint64_t> interned;
    static uint64_t arena = 0, used = 0;
    constexpr uint64_t kArena = 0x10000;
    std::lock_guard lk(lock);
    auto it = interned.find(s);
    if (it != interned.end()) return it->second;
    uint64_t n = s.size() + 1;
    if (!arena || used + n > kArena) arena = kernel_alloc(kArena), used = 0;
    uint64_t a = arena + used;
    std::memcpy(reinterpret_cast<void*>(a), s.c_str(), n);
    used += (n + 7) & ~7ull;
    interned.emplace(s, a);
    return a;
}

std::string guest_cstr(uint64_t a, size_t max = 1024) {
    if (!a) return {};
    const char* p = reinterpret_cast<const char*>(a);
    return std::string(p, strnlen(p, max));
}

// ---- movie::MediaData -----------------------------------------------------------------------------------------
// The guest object is one pointer (libmovie's MediaData() allocates its impl and stores it at +0); here it points to
// a host map. Unity only reads it (Find*), copies it and hands it back to Configure: every accessor is an import.

struct MdValue {
    enum Kind { kInt32, kInt64, kString, kRect } kind = kInt32;
    int64_t i = 0;
    std::string s;
    int32_t rect[4] = {};
};
using MediaMap = std::map<std::string, MdValue>;

MediaMap* md(uint64_t obj) {
    if (!obj) return nullptr;
    auto* m = reinterpret_cast<MediaMap*>(ld<uint64_t>(obj));
    if (!m) {
        m = new MediaMap();
        st<uint64_t>(obj, reinterpret_cast<uint64_t>(m));
    }
    return m;
}

void md_set_i32(uint64_t obj, const char* k, int32_t v) {
    if (MediaMap* m = md(obj)) (*m)[k] = MdValue{MdValue::kInt32, v, {}, {}};
}
void md_set_i64(uint64_t obj, const char* k, int64_t v) {
    if (MediaMap* m = md(obj)) (*m)[k] = MdValue{MdValue::kInt64, v, {}, {}};
}
void md_set_str(uint64_t obj, const char* k, const std::string& v) {
    if (MediaMap* m = md(obj)) (*m)[k] = MdValue{MdValue::kString, 0, v, {}};
}

const MdValue* md_find(uint64_t obj, uint64_t key) {
    MediaMap* m = md(obj);
    if (!m || !key) return nullptr;
    auto it = m->find(guest_cstr(key, 128));
    return it == m->end() ? nullptr : &it->second;
}

void md_ctor(CPU& c) {
    if (c.x[0]) st<uint64_t>(c.x[0], reinterpret_cast<uint64_t>(new MediaMap()));
}
void md_dtor(CPU& c) {
    if (!c.x[0]) return;
    delete reinterpret_cast<MediaMap*>(ld<uint64_t>(c.x[0]));
    st<uint64_t>(c.x[0], 0);
}
void md_copy_ctor(CPU& c) {  // MediaData(const MediaData&)
    MediaMap* src = c.x[1] ? md(c.x[1]) : nullptr;
    if (c.x[0]) st<uint64_t>(c.x[0], reinterpret_cast<uint64_t>(src ? new MediaMap(*src) : new MediaMap()));
}
void md_assign(CPU& c) {  // MediaData& operator=(const MediaData&)
    MediaMap* dst = md(c.x[0]);
    MediaMap* src = c.x[1] ? md(c.x[1]) : nullptr;
    if (dst && src && dst != src) *dst = *src;
}
void md_clear(CPU& c) {
    if (MediaMap* m = md(c.x[0])) m->clear();
}
void md_find_i32(CPU& c) {  // bool FindInt32(const char*, int*) const
    const MdValue* v = md_find(c.x[0], c.x[1]);
    bool ok = v && (v->kind == MdValue::kInt32 || v->kind == MdValue::kInt64);
    if (ok && c.x[2]) st<int32_t>(c.x[2], int32_t(v->i));
    c.x[0] = ok;
}
void md_find_i64(CPU& c) {  // bool FindInt64(const char*, long*) const
    const MdValue* v = md_find(c.x[0], c.x[1]);
    bool ok = v && (v->kind == MdValue::kInt32 || v->kind == MdValue::kInt64);
    if (ok && c.x[2]) st<int64_t>(c.x[2], v->i);
    c.x[0] = ok;
}
void md_find_str(CPU& c) {  // bool FindString(const char*, const char**) const
    const MdValue* v = md_find(c.x[0], c.x[1]);
    bool ok = v && v->kind == MdValue::kString;
    if (ok && c.x[2]) st<uint64_t>(c.x[2], guest_string(v->s));
    c.x[0] = ok;
}
void md_find_rect(CPU& c) {  // bool FindRect(const char*, int* left, int* top, int* right, int* bottom) const
    const MdValue* v = md_find(c.x[0], c.x[1]);
    bool ok = v && v->kind == MdValue::kRect;
    if (ok)
        for (int k = 0; k < 4; k++)
            if (c.x[2 + k]) st<int32_t>(c.x[2 + k], v->rect[k]);
    c.x[0] = ok;
}

// ---- movie::Buffer --------------------------------------------------------------------------------------------
// libmovie's layout (subsdk0 Buffer::Buffer / SetRange / Data / SetDataAndCapacity): int offset @0, int size @4,
// bool owned @0x10, u64 capacity @0x18, data pointer @0x28; 0x40 bytes. Data() is data + offset.

constexpr uint64_t kBufOffset = 0, kBufSize = 4, kBufOwned = 0x10, kBufCapacity = 0x18, kBufData = 0x28;

void buf_set(uint64_t b, uint64_t data, uint64_t capacity, int32_t offset, int32_t size) {
    st<uint64_t>(b + kBufData, data);
    st<uint64_t>(b + kBufCapacity, capacity);
    st<uint8_t>(b + kBufOwned, 0);
    st<int32_t>(b + kBufOffset, offset);
    st<int32_t>(b + kBufSize, size);
}

void buf_ctor(CPU& c) {
    if (c.x[0]) std::memset(reinterpret_cast<void*>(c.x[0]), 0, 0x40);
}
void buf_dtor(CPU& c) {
    if (c.x[0]) st<uint64_t>(c.x[0] + kBufData, 0);  // never owned here
}
void buf_set_range(CPU& c) {
    st<int32_t>(c.x[0] + kBufOffset, int32_t(c.x[1]));
    st<int32_t>(c.x[0] + kBufSize, int32_t(c.x[2]));
}
void buf_size(CPU& c) { c.x[0] = uint32_t(ld<int32_t>(c.x[0] + kBufSize)); }
void buf_offset(CPU& c) { c.x[0] = uint32_t(ld<int32_t>(c.x[0] + kBufOffset)); }
void buf_data(CPU& c) { c.x[0] = ld<uint64_t>(c.x[0] + kBufData) + int64_t(ld<int32_t>(c.x[0] + kBufOffset)); }
void buf_set_data(CPU& c) {  // SetDataAndCapacity(void*, unsigned long)
    st<uint64_t>(c.x[0] + kBufData, c.x[1]);
    st<uint64_t>(c.x[0] + kBufCapacity, c.x[2]);
    st<uint8_t>(c.x[0] + kBufOwned, 0);
}

// ---- library-wide calls ---------------------------------------------------------------------------------------

void movie_zero(CPU& c) { c.x[0] = 0; }            // SetAllocator, SetCoreMask: nothing to set up on the host
void movie_thread_priority(CPU& c) { c.x[0] = 16; }  // nn::os default priority, only passed back to Decoder()


#if NX_VIDEO_BACKEND

// ---- shared state ---------------------------------------------------------------------------------------------

struct ExtractorHost;
struct DecoderHost;

#if NX_VIDEO_FFMPEG
struct ExBackend {
    AVFormatContext* fmt = nullptr;
    AVIOContext* io = nullptr;
    AVPacket* pkt = nullptr;
};
struct DecBackend {
    AVCodecContext* ctx = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;
};
#else
struct ExBackend {
    AMediaExtractor* ex = nullptr;
    int fd = -1;
};
struct DecBackend {
    AMediaCodec* codec = nullptr;
    int64_t queued = 0, received = 0;  // inputs given to the codec, outputs taken from it (in flight: the difference)
    // The current output format (INFO_OUTPUT_FORMAT_CHANGED).
    int32_t color = 0, stride = 0, slice = 0, crop[4] = {0, 0, -1, -1}, pcm = 2;
    int32_t fw = 0, fh = 0;
    bool logged_format = false;
};
#endif

// ClientStreamReader (Unity's, from subsdk0 android::FileSource): vtable +0x10 bool Open(path, void** handle),
// +0x18 size_t ReadAt(handle, offset, buffer, size), +0x20 bool Close(handle), +0x28 GetSize(handle, int64*).
constexpr uint64_t kScratch = 0x100000;

struct ExtractorHost {
    std::recursive_mutex m;
    uint64_t reader = 0, handle = 0, scratch = 0;
    int64_t size = -1, pos = 0, duration = 0;  // duration: the longest track, microseconds
    bool open = false, have = false, eof = false;
    int ntracks = 0;
    std::vector<bool> selected;
    std::string path;
    int cur_track = -1;  // the current sample (have)
    int64_t cur_us = 0;
    uint64_t n_ticks = 0, n_samples[8] = {};  // Unity's demux steps and samples read per track (NX_VIDEO_TRACE rates)
    double last_rates_ms = 0;
    bool cur_key = false;
    ExBackend bk;
};

uint64_t reader_fn(uint64_t reader, int slot) { return ld<uint64_t>(ld<uint64_t>(reader) + slot); }

// Reads [off, off + n) of the clip through the guest reader (on the calling guest thread). Returns the bytes read.
int64_t reader_read(ExtractorHost* e, CPU& c, int64_t off, uint8_t* dst, int64_t n) {
    int64_t total = 0;
    while (total < n) {
        uint64_t want = std::min<uint64_t>(uint64_t(n - total), kScratch);
        uint64_t got = gcall(c, reader_fn(e->reader, 0x18), e->reader, e->handle, uint64_t(off + total), e->scratch, want);
        if (int64_t(got) <= 0) break;
        got = std::min(got, want);
        std::memcpy(dst + total, reinterpret_cast<const void*>(e->scratch), got);
        total += int64_t(got);
        if (got < want) break;
    }
    return total;
}

enum DecEvent { kEvInput = 0, kEvOutput = 1, kEvFormat = 2, kEvError = 3 };

struct OutFrame {
    std::vector<uint8_t> data;
    int64_t pts = 0;
    uint32_t flags = 0;  // 4: end of stream
};

// DecoderType (Unity, main+0x126e780): 1 AVC, 2 VP8, 3 VP9, 4 AAC, 5 Vorbis. DecoderOutputFormat: Unity asks 4 for
// video (NV12 in a CPU buffer, read with width/height/nv12-y-stride/nv12-y-offset/nv12-uv-offset/slice-height) and 1
// for audio (PCM16 interleaved, channel-count/sample-rate). DecoderEvents: four nn::os::EventType*, signalled for
// [0] input buffer available, [1] output buffer available, [2] format changed, [3] error (main+0x126c764).
//
// Unity acquires every ready output at once (main+0x126c5a0) and releases each one right after GetOutputBuffer,
// BEFORE it uploads or copies the data (main+0x126cae4). So a released slot goes to the back of a FIFO and is
// refilled last: the data Unity is still reading stays put for the next kOut-1 frames.
// Video buffering (reference/CastlevaniaRecomp/docs/castlevania/studies/video-playback-1610.md section 4.3): NX_VIDEO_OUT_SLOTS output buffers
// handed to Unity (default 12; the first version had 6) and NX_VIDEO_AHEAD decoded video frames kept host-side before
// input stops (default 8; was 2). With 6/2 the clip's interleave (~10 video samples, then the audio of that third of a
// second) blocked the audio behind video that could not go in: 27 audio underruns per 1000 frames in the model, 2 at
// 12/8. 12 x 3.1 MB of guest memory at 1080p.
size_t env_int(const char* name, size_t def) {
    const char* v = std::getenv(name);
    return v && *v ? size_t(std::strtoul(v, nullptr, 10)) : def;
}

struct DecoderHost {
    std::mutex m;
    int type = 0, outfmt = 0;
    uint64_t events[4] = {};
    bool cap_lifted = false;  // frame_cap_lift(true) was called for this decoder (a video one, configured)
    bool opened = false, video = false, started = false, eos_in = false, eos_out = false, format_sent = false,
         format_due = false;
    int width = 0, height = 0, channels = 0, rate = 0;
    uint64_t in_cap = 0, out_cap = 0;
    std::vector<uint64_t> in, out;
    std::vector<uint32_t> out_size;
    std::vector<int64_t> out_pts;
    std::vector<uint32_t> out_flags;
    int64_t last_pts = 0;  // pts of the last output pushed (the end-of-stream output follows it)
    std::deque<int> free_in, free_out, ready;
    std::deque<OutFrame> pending;
    uint64_t frames = 0;
    uint64_t n_acq = 0, n_get = 0, n_rel = 0, n_fmt = 0;  // Unity's calls (NX_VIDEO_TRACE summaries)
    uint64_t n_refused_pending = 0, n_refused_empty = 0;  // AcquireInputBufferIndex answered "none": why
    ExtractorHost* source = nullptr;
    DecBackend bk;
    size_t max_pending() const { return video ? env_int("NX_VIDEO_AHEAD", 8) : 8; }
    bool can_accept() const { return started && !eos_in && pending.size() < max_pending(); }
};

// Called by the backends for each decoded frame.
void note_video_size(DecoderHost* d, int w, int h) {
    if (w != d->width || h != d->height) d->width = w, d->height = h, d->format_sent = false;
}
void note_audio_format(DecoderHost* d, int ch, int rate) {
    if (ch != d->channels || rate != d->rate) d->channels = ch, d->rate = rate, d->format_sent = false;
}
void push_frame(DecoderHost* d, OutFrame&& f) {
    d->frames++;
    d->last_pts = f.pts;
    d->pending.push_back(std::move(f));
}
void push_eos(DecoderHost* d) {
    if (d->eos_out) return;
    OutFrame f;
    f.flags = 4;
    // Unity orders the outputs by time: an end-of-stream output stamped 0 is a frame from the past and is dropped, so
    // it is stamped just after the last frame, like the end-of-stream buffer of a real codec.
    f.pts = d->last_pts + (d->video ? 33333 : 0);
    d->pending.push_back(std::move(f));
    d->eos_out = true;
}

int16_t pcm_clip(float s) { return int16_t(std::clamp(s * 32767.0f, -32768.0f, 32767.0f)); }

// ---- backend interface ----------------------------------------------------------------------------------------
// Extractor (e->m held): open after the reader is open (sets ntracks, duration); track info into a MediaData;
// select; seek; next (the current sample of a selected track into cur_*; false at the end); copy it; drop it.
// Decoder (d->m held; open also under e->m): open from a track; send a sample; end of input; drain decoded frames
// into pending (final: wait for the end-of-stream output); flush; close.

bool bk_load();
bool exb_open(ExtractorHost* e, CPU& c);
void exb_close(ExtractorHost* e);
bool exb_track(ExtractorHost* e, int i, uint64_t mdobj);
void exb_select(ExtractorHost* e, int i, bool on);
bool exb_seek(ExtractorHost* e, int64_t us);
bool exb_next(ExtractorHost* e);
int64_t exb_copy(ExtractorHost* e, uint8_t* dst, uint64_t cap);  // -1: does not fit
void exb_drop(ExtractorHost* e);
bool decb_open(DecoderHost* d, ExtractorHost* e, int track);
void decb_send(DecoderHost* d, const uint8_t* data, int size, int64_t us);
void decb_eos(DecoderHost* d);
void decb_drain(DecoderHost* d, bool final);
void decb_flush(DecoderHost* d);
void decb_close(DecoderHost* d);

#if NX_VIDEO_FFMPEG

// ---- backend: FFmpeg through dlopen ---------------------------------------------------------------------------

struct Av {
#define NX_AV_FN(name) decltype(&::name) name = nullptr;
#define NX_AV_LIST(X)                                                                                                \
    X(avformat_alloc_context) X(avformat_open_input) X(avformat_close_input) X(av_read_frame) X(av_seek_frame)       \
    X(avio_alloc_context) X(avio_context_free) X(avcodec_find_decoder) X(avcodec_alloc_context3)                     \
    X(avcodec_parameters_to_context) X(avcodec_open2) X(avcodec_send_packet) X(avcodec_receive_frame)                \
    X(avcodec_flush_buffers) X(avcodec_free_context) X(av_packet_alloc) X(av_packet_free) X(av_packet_unref)         \
    X(av_new_packet) X(av_malloc) X(av_free) X(av_frame_alloc) X(av_frame_free) X(av_frame_unref) X(av_dict_get)     \
    X(av_rescale_q) X(av_log_set_level) X(av_strerror)
    NX_AV_LIST(NX_AV_FN)
#undef NX_AV_FN
    bool ok = false;
};

const Av& av() {
    static const Av a = [] {
        Av r;
        // Linux sonames, then macOS (Homebrew: FFmpeg 8 is .60/.62/.62, FFmpeg 9 is .61/.63/.63).
        const char* libs[][7] = {{"libavutil.so.60", "libavutil.so", "libavutil.60.dylib", "libavutil.61.dylib",
                                  "/opt/homebrew/lib/libavutil.dylib", nullptr},
                                 {"libavcodec.so.62", "libavcodec.so", "libavcodec.62.dylib", "libavcodec.63.dylib",
                                  "/opt/homebrew/lib/libavcodec.dylib", nullptr},
                                 {"libavformat.so.62", "libavformat.so", "libavformat.62.dylib", "libavformat.63.dylib",
                                  "/opt/homebrew/lib/libavformat.dylib", nullptr}};
        void* h[3] = {};
        for (int i = 0; i < 3; i++) {
            for (int k = 0; libs[i][k] && !h[i]; k++) h[i] = dlopen(libs[i][k], RTLD_NOW | RTLD_GLOBAL);
            if (!h[i]) {
                log("video: %s not found (%s): FFmpeg 8 is needed for NX_VIDEO=1", libs[i][0], dlerror());
                return r;
            }
        }
        bool all = true;
        auto sym = [&](const char* name) -> void* {
            for (void* lib : h)
                if (void* p = dlsym(lib, name)) return p;
            log("video: FFmpeg symbol %s missing", name);
            all = false;
            return nullptr;
        };
#define NX_AV_LOAD(name) r.name = reinterpret_cast<decltype(r.name)>(sym(#name));
        NX_AV_LIST(NX_AV_LOAD)
#undef NX_AV_LOAD
        r.ok = all;
        if (all) {
            r.av_log_set_level(trace() ? AV_LOG_WARNING : AV_LOG_ERROR);
            log("video: FFmpeg loaded (avformat %s, avcodec %s)", libs[2][0], libs[1][0]);
        }
        return r;
    }();
    return a;
}

bool bk_load() { return av().ok; }

std::string av_err(int e) {
    char b[128] = {};
    if (av().av_strerror) av().av_strerror(e, b, sizeof b);
    return b;
}

constexpr AVRational kUs = {1, 1000000};

int io_read(void* opaque, uint8_t* buf, int n) {
    auto* e = static_cast<ExtractorHost*>(opaque);
    int64_t got = reader_read(e, current_cpu(), e->pos, buf, n);
    e->pos += got;
    return got > 0 ? int(got) : AVERROR_EOF;
}

int64_t io_seek(void* opaque, int64_t off, int whence) {
    auto* e = static_cast<ExtractorHost*>(opaque);
    switch (whence & ~AVSEEK_FORCE) {
    case AVSEEK_SIZE: return e->size;
    case SEEK_SET: e->pos = off; break;
    case SEEK_CUR: e->pos += off; break;
    case SEEK_END:
        if (e->size < 0) return -1;
        e->pos = e->size + off;
        break;
    default: return -1;
    }
    return e->pos;
}

bool exb_open(ExtractorHost* e, CPU&) {
    e->pos = 0;
    constexpr int kIoBuf = 0x10000;
    auto* iobuf = static_cast<unsigned char*>(av().av_malloc(kIoBuf));
    e->bk.io = av().avio_alloc_context(iobuf, kIoBuf, 0, e, io_read, nullptr, io_seek);
    e->bk.fmt = av().avformat_alloc_context();
    e->bk.fmt->pb = e->bk.io;
    e->bk.fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    int r = av().avformat_open_input(&e->bk.fmt, e->path.c_str(), nullptr, nullptr);
    if (r < 0) {
        log("video: avformat_open_input(\"%s\", %lld bytes) failed: %s", e->path.c_str(), (long long)e->size,
            av_err(r).c_str());
        e->bk.fmt = nullptr;  // freed by avformat_open_input on failure
        return false;
    }
    e->bk.pkt = av().av_packet_alloc();
    e->ntracks = int(e->bk.fmt->nb_streams);
    e->duration = e->bk.fmt->duration > 0 ? e->bk.fmt->duration : 0;
    for (unsigned i = 0; i < e->bk.fmt->nb_streams; i++) {
        AVStream* s = e->bk.fmt->streams[i];
        s->discard = AVDISCARD_ALL;  // nothing is read until SelectTrack
        if (s->duration > 0) e->duration = std::max(e->duration, av().av_rescale_q(s->duration, s->time_base, kUs));
    }
    return true;
}

void exb_close(ExtractorHost* e) {
    if (e->bk.pkt) av().av_packet_free(&e->bk.pkt);
    if (e->bk.fmt) av().avformat_close_input(&e->bk.fmt);
    if (e->bk.io) {
        av().av_free(e->bk.io->buffer);
        av().avio_context_free(&e->bk.io);
    }
}

bool exb_track(ExtractorHost* e, int i, uint64_t out) {
    AVStream* s = e->bk.fmt->streams[i];
    AVCodecParameters* p = s->codecpar;
    std::string mime = "application/octet-stream";
    if (p->codec_id == AV_CODEC_ID_H264) mime = "video/avc";
    else if (p->codec_id == AV_CODEC_ID_VP8) mime = "video/x-vnd.on2.vp8";
    else if (p->codec_id == AV_CODEC_ID_VP9) mime = "video/x-vnd.on2.vp9";
    else if (p->codec_id == AV_CODEC_ID_AAC) mime = "audio/mp4a-latm";
    else if (p->codec_id == AV_CODEC_ID_VORBIS) mime = "audio/vorbis";
    md_set_str(out, "mime", mime);
    int64_t dur = s->duration != AV_NOPTS_VALUE && s->duration > 0 ? av().av_rescale_q(s->duration, s->time_base, kUs)
                                                                    : e->duration;
    md_set_i64(out, "durationUs", dur);
    if (p->bit_rate > 0) md_set_i32(out, "bit-rate", int32_t(std::min<int64_t>(p->bit_rate, INT32_MAX)));
    if (p->codec_type == AVMEDIA_TYPE_VIDEO) {
        md_set_i32(out, "width", p->width);
        md_set_i32(out, "height", p->height);
        AVRational fr = s->avg_frame_rate.num > 0 ? s->avg_frame_rate : s->r_frame_rate;
        if (fr.num > 0 && fr.den > 0) md_set_i32(out, "frame-rate", (fr.num + fr.den / 2) / fr.den);
    } else if (p->codec_type == AVMEDIA_TYPE_AUDIO) {
        md_set_i32(out, "channel-count", p->ch_layout.nb_channels);
        md_set_i32(out, "sample-rate", p->sample_rate);
    }
    if (AVDictionaryEntry* lang = av().av_dict_get(s->metadata, "language", nullptr, 0))
        md_set_str(out, "media-language", lang->value);
    return true;
}

void exb_select(ExtractorHost* e, int i, bool on) { e->bk.fmt->streams[i]->discard = on ? AVDISCARD_DEFAULT : AVDISCARD_ALL; }

bool exb_seek(ExtractorHost* e, int64_t us) {
    if (e->have) av().av_packet_unref(e->bk.pkt);
    int r = av().av_seek_frame(e->bk.fmt, -1, us, AVSEEK_FLAG_BACKWARD);  // -1: AV_TIME_BASE (microseconds)
    if (r < 0) log("video: av_seek_frame: %s", av_err(r).c_str());
    return r >= 0;
}

bool exb_next(ExtractorHost* e) {
    AVPacket* p = e->bk.pkt;
    for (;;) {
        int r = av().av_read_frame(e->bk.fmt, p);
        if (r < 0) {
            if (trace()) log("video: av_read_frame: %s", av_err(r).c_str());
            return false;
        }
        if (p->stream_index >= 0 && size_t(p->stream_index) < e->selected.size() && e->selected[p->stream_index]) break;
        av().av_packet_unref(p);
    }
    AVStream* s = e->bk.fmt->streams[p->stream_index];
    int64_t t = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
    e->cur_track = p->stream_index;
    e->cur_us = t == AV_NOPTS_VALUE ? 0 : av().av_rescale_q(t, s->time_base, kUs);
    e->cur_key = (p->flags & AV_PKT_FLAG_KEY) != 0;
    return true;
}

int64_t exb_copy(ExtractorHost* e, uint8_t* dst, uint64_t cap) {
    if (uint64_t(e->bk.pkt->size) > cap) return -1;
    std::memcpy(dst, e->bk.pkt->data, size_t(e->bk.pkt->size));
    return e->bk.pkt->size;
}

void exb_drop(ExtractorHost* e) { av().av_packet_unref(e->bk.pkt); }

void to_nv12(const AVFrame* f, uint8_t* dst, int w, int h) {
    for (int y = 0; y < h; y++) std::memcpy(dst + size_t(y) * w, f->data[0] + size_t(y) * f->linesize[0], w);
    uint8_t* uv = dst + size_t(w) * h;
    int cw = (w + 1) / 2, ch = (h + 1) / 2;
    if (f->format == AV_PIX_FMT_NV12) {
        for (int y = 0; y < ch; y++) std::memcpy(uv + size_t(y) * cw * 2, f->data[1] + size_t(y) * f->linesize[1], cw * 2);
        return;
    }
    for (int y = 0; y < ch; y++) {
        const uint8_t* u = f->data[1] + size_t(y) * f->linesize[1];
        const uint8_t* v = f->data[2] + size_t(y) * f->linesize[2];
        uint8_t* o = uv + size_t(y) * cw * 2;
        for (int x = 0; x < cw; x++) o[2 * x] = u[x], o[2 * x + 1] = v[x];
    }
}

void to_pcm16(const AVFrame* f, std::vector<uint8_t>& out) {
    int ch = f->ch_layout.nb_channels, n = f->nb_samples;
    out.resize(size_t(ch) * n * 2);
    auto* o = reinterpret_cast<int16_t*>(out.data());
    switch (f->format) {
    case AV_SAMPLE_FMT_FLTP:
        for (int i = 0; i < n; i++)
            for (int k = 0; k < ch; k++) o[i * ch + k] = pcm_clip(reinterpret_cast<const float*>(f->extended_data[k])[i]);
        break;
    case AV_SAMPLE_FMT_FLT:
        for (int i = 0; i < n * ch; i++) o[i] = pcm_clip(reinterpret_cast<const float*>(f->data[0])[i]);
        break;
    case AV_SAMPLE_FMT_S16P:
        for (int i = 0; i < n; i++)
            for (int k = 0; k < ch; k++) o[i * ch + k] = reinterpret_cast<const int16_t*>(f->extended_data[k])[i];
        break;
    case AV_SAMPLE_FMT_S16: std::memcpy(o, f->data[0], out.size()); break;
    default: std::memset(o, 0, out.size()); break;
    }
}

bool decb_open(DecoderHost* d, ExtractorHost* e, int track) {
    AVCodecParameters* p = e->bk.fmt->streams[track]->codecpar;
    const AVCodec* codec = av().avcodec_find_decoder(p->codec_id);
    if (!codec) {
        log("video: no FFmpeg decoder for codec %d", int(p->codec_id));
        return false;
    }
    d->bk.ctx = av().avcodec_alloc_context3(codec);
    av().avcodec_parameters_to_context(d->bk.ctx, p);
    d->bk.ctx->pkt_timebase = kUs;
    d->video = p->codec_type == AVMEDIA_TYPE_VIDEO;
    if (d->video) {
        static const int threads = [] {
            const char* t = std::getenv("NX_VIDEO_THREADS");
            return t ? std::atoi(t) : 1;  // 1: no frame delay; 1080p30 baseline costs ~8 ms a frame
        }();
        d->bk.ctx->thread_count = threads;
    }
    int r = av().avcodec_open2(d->bk.ctx, codec, nullptr);
    if (r < 0) {
        log("video: avcodec_open2(%s) failed: %s", codec->name, av_err(r).c_str());
        av().avcodec_free_context(&d->bk.ctx);
        return false;
    }
    d->bk.frame = av().av_frame_alloc();
    d->bk.pkt = av().av_packet_alloc();
    d->width = p->width, d->height = p->height;
    d->channels = p->ch_layout.nb_channels, d->rate = p->sample_rate;
    log("video: FFmpeg decoder %s", codec->name);
    return true;
}

void decb_drain(DecoderHost* d, bool) {
    for (;;) {
        int r = av().avcodec_receive_frame(d->bk.ctx, d->bk.frame);
        if (r == AVERROR(EAGAIN)) return;
        if (r < 0) {  // AVERROR_EOF after the flush: the end-of-stream marker
            if (d->eos_in) push_eos(d);
            return;
        }
        AVFrame* fr = d->bk.frame;
        OutFrame f;
        int64_t t = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp : fr->pts;
        f.pts = t == AV_NOPTS_VALUE ? 0 : t;  // pkt_timebase is microseconds
        if (d->video) {
            note_video_size(d, fr->width, fr->height);
            f.data.resize(size_t(fr->width) * fr->height + size_t((fr->width + 1) / 2) * ((fr->height + 1) / 2) * 2);
            to_nv12(fr, f.data.data(), fr->width, fr->height);
        } else {
            note_audio_format(d, fr->ch_layout.nb_channels, fr->sample_rate);
            to_pcm16(fr, f.data);
        }
        av().av_frame_unref(fr);
        push_frame(d, std::move(f));
    }
}

void decb_send(DecoderHost* d, const uint8_t* data, int size, int64_t us) {
    av().av_new_packet(d->bk.pkt, size);
    std::memcpy(d->bk.pkt->data, data, size_t(size));
    d->bk.pkt->pts = d->bk.pkt->dts = us;
    int s = av().avcodec_send_packet(d->bk.ctx, d->bk.pkt);
    if (s == AVERROR(EAGAIN)) {  // the codec is full: take its frames, then it takes the packet
        decb_drain(d, false);
        s = av().avcodec_send_packet(d->bk.ctx, d->bk.pkt);
    }
    av().av_packet_unref(d->bk.pkt);
    if (s < 0 && trace()) log("video: avcodec_send_packet: %s", av_err(s).c_str());
}

void decb_eos(DecoderHost* d) { av().avcodec_send_packet(d->bk.ctx, nullptr); }
void decb_flush(DecoderHost* d) { av().avcodec_flush_buffers(d->bk.ctx); }

void decb_close(DecoderHost* d) {
    if (d->bk.frame) av().av_frame_free(&d->bk.frame);
    if (d->bk.pkt) av().av_packet_free(&d->bk.pkt);
    if (d->bk.ctx) av().avcodec_free_context(&d->bk.ctx);
}

#else  // NX_VIDEO_NDK

// ---- backend: Android NDK media (libmediandk) -----------------------------------------------------------------
// Keys are spelled out (not AMEDIAFORMAT_KEY_*: those are variables of newer API levels).

bool bk_load() { return true; }

constexpr int32_t kColorYUV420Planar = 19, kColorYUV420PackedPlanar = 20, kColorYUV420SemiPlanar = 21,
                  kColorQcomVenusNV12 = 0x7FA30C04;  // QOMX_COLOR_FORMATYUV420PackedSemiPlanar32m (Snapdragon)

bool exb_open(ExtractorHost* e, CPU& c) {
    if (e->size <= 0) {
        log("video: the reader gave no size: cannot copy the clip");
        return false;
    }
    // AMediaExtractor reads on threads of its own (they cannot call the guest reader): the clip goes to a memfd.
    auto t0 = std::chrono::steady_clock::now();
    int fd = int(syscall(__NR_memfd_create, "nx-video", 0));
    if (fd < 0) {
        log("video: memfd_create failed (%d)", errno);
        return false;
    }
    std::vector<uint8_t> chunk(kScratch);
    int64_t off = 0;
    while (off < e->size) {
        int64_t n = reader_read(e, c, off, chunk.data(), std::min<int64_t>(int64_t(kScratch), e->size - off));
        if (n <= 0) break;
        for (int64_t w = 0; w < n;) {
            ssize_t k = write(fd, chunk.data() + w, size_t(n - w));
            if (k <= 0) {
                log("video: memfd write failed (%d)", errno);
                close(fd);
                return false;
            }
            w += k;
        }
        off += n;
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    log("video: clip copied to a memfd: %lld of %lld bytes in %.0f ms", (long long)off, (long long)e->size, ms);
    if (off < e->size) {
        close(fd);
        return false;
    }
    e->bk.fd = fd;
    e->bk.ex = AMediaExtractor_new();
    media_status_t st = AMediaExtractor_setDataSourceFd(e->bk.ex, fd, 0, off);
    if (st != AMEDIA_OK) {
        log("video: AMediaExtractor_setDataSourceFd failed (%d)", int(st));
        return false;
    }
    e->ntracks = int(AMediaExtractor_getTrackCount(e->bk.ex));
    e->duration = 0;
    for (int i = 0; i < e->ntracks; i++) {
        AMediaFormat* f = AMediaExtractor_getTrackFormat(e->bk.ex, size_t(i));
        int64_t d = 0;
        if (f && AMediaFormat_getInt64(f, "durationUs", &d)) e->duration = std::max(e->duration, d);
        if (f) AMediaFormat_delete(f);
    }
    return true;
}

void exb_close(ExtractorHost* e) {
    if (e->bk.ex) AMediaExtractor_delete(e->bk.ex);
    e->bk.ex = nullptr;
    if (e->bk.fd >= 0) close(e->bk.fd);
    e->bk.fd = -1;
}

bool exb_track(ExtractorHost* e, int i, uint64_t out) {
    AMediaFormat* f = AMediaExtractor_getTrackFormat(e->bk.ex, size_t(i));
    if (!f) return false;
    const char* s = nullptr;
    int32_t v = 0;
    int64_t l = 0;
    if (AMediaFormat_getString(f, "mime", &s) && s) md_set_str(out, "mime", s);
    md_set_i64(out, "durationUs", AMediaFormat_getInt64(f, "durationUs", &l) ? l : e->duration);
    // The keys the FFmpeg backend always fills. A WebM track (the game's VP8 clips) has no frame-rate, bit-rate or language
    // on the NDK extractor, and Unity drops the clip right after Decoder::Start without them (the cutscene never shows).
    const bool video = AMediaFormat_getString(f, "mime", &s) && s && !std::strncmp(s, "video/", 6);
    if (AMediaFormat_getInt32(f, "bitrate", &v)) md_set_i32(out, "bit-rate", v);
    else if (e->duration > 0 && e->bk.fd >= 0) {
        struct stat sb{};
        if (fstat(e->bk.fd, &sb) == 0) md_set_i32(out, "bit-rate", int32_t(std::min<int64_t>(int64_t(sb.st_size) * 8000000 / e->duration, INT32_MAX)));
    }
    for (const char* k : {"width", "height", "frame-rate", "channel-count", "sample-rate"})
        if (AMediaFormat_getInt32(f, k, &v)) md_set_i32(out, k, v);
        else if (video && !std::strcmp(k, "frame-rate")) md_set_i32(out, k, 30);
    if (AMediaFormat_getString(f, "language", &s) && s) md_set_str(out, "media-language", s);
    else md_set_str(out, "media-language", "eng");
    AMediaFormat_delete(f);
    return true;
}

void exb_select(ExtractorHost* e, int i, bool on) {
    if (on) AMediaExtractor_selectTrack(e->bk.ex, size_t(i));
    else AMediaExtractor_unselectTrack(e->bk.ex, size_t(i));
}

bool exb_seek(ExtractorHost* e, int64_t us) {
    return AMediaExtractor_seekTo(e->bk.ex, us, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC) == AMEDIA_OK;
}

// AMediaExtractor's position is the current sample: next only reads it, drop advances.
bool exb_next(ExtractorHost* e) {
    ssize_t t = AMediaExtractor_getSampleTrackIndex(e->bk.ex);
    if (t < 0) return false;
    e->cur_track = int(t);
    e->cur_us = AMediaExtractor_getSampleTime(e->bk.ex);
    e->cur_key = (AMediaExtractor_getSampleFlags(e->bk.ex) & AMEDIAEXTRACTOR_SAMPLE_FLAG_SYNC) != 0;
    return true;
}

int64_t exb_copy(ExtractorHost* e, uint8_t* dst, uint64_t cap) {
    ssize_t n = AMediaExtractor_readSampleData(e->bk.ex, dst, size_t(cap));
    return n < 0 ? -1 : int64_t(n);
}

void exb_drop(ExtractorHost* e) { AMediaExtractor_advance(e->bk.ex); }

bool decb_open(DecoderHost* d, ExtractorHost* e, int track) {
    AMediaFormat* f = AMediaExtractor_getTrackFormat(e->bk.ex, size_t(track));
    const char* mime = nullptr;
    if (!f || !AMediaFormat_getString(f, "mime", &mime) || !mime) {
        if (f) AMediaFormat_delete(f);
        return false;
    }
    std::string m = mime;
    d->video = m.rfind("video/", 0) == 0;
    int32_t v = 0;
    if (AMediaFormat_getInt32(f, "width", &v)) d->width = v;
    if (AMediaFormat_getInt32(f, "height", &v)) d->height = v;
    if (AMediaFormat_getInt32(f, "channel-count", &v)) d->channels = v;
    if (AMediaFormat_getInt32(f, "sample-rate", &v)) d->rate = v;
    d->bk.fw = d->width, d->bk.fh = d->height;
    d->bk.stride = d->width, d->bk.slice = d->height;
    d->bk.crop[0] = 0, d->bk.crop[1] = 0, d->bk.crop[2] = d->width - 1, d->bk.crop[3] = d->height - 1;
    media_status_t st = AMEDIA_ERROR_UNKNOWN;
    // Video: ask for NV12 in byte buffers; a decoder that refuses it is configured again with its own choice.
    for (int attempt = d->video ? 0 : 1; attempt < 2 && st != AMEDIA_OK; attempt++) {
        if (d->bk.codec) AMediaCodec_delete(d->bk.codec);
        d->bk.codec = AMediaCodec_createDecoderByType(m.c_str());
        if (!d->bk.codec) break;
        if (attempt == 0) AMediaFormat_setInt32(f, "color-format", kColorYUV420SemiPlanar);
        st = AMediaCodec_configure(d->bk.codec, f, nullptr, nullptr, 0);
        if (st != AMEDIA_OK) log("video: AMediaCodec_configure(%s, attempt %d) failed (%d)", m.c_str(), attempt, int(st));
    }
    AMediaFormat_delete(f);
    if (!d->bk.codec || st != AMEDIA_OK || AMediaCodec_start(d->bk.codec) != AMEDIA_OK) {
        log("video: no working AMediaCodec decoder for %s", m.c_str());
        if (d->bk.codec) AMediaCodec_delete(d->bk.codec);
        d->bk.codec = nullptr;
        return false;
    }
    char* name = nullptr;
    if (AMediaCodec_getName(d->bk.codec, &name) == AMEDIA_OK && name) {
        log("video: AMediaCodec decoder %s for %s", name, m.c_str());
        AMediaCodec_releaseName(d->bk.codec, name);
    }
    return true;
}

void ndk_read_format(DecoderHost* d) {
    AMediaFormat* f = AMediaCodec_getOutputFormat(d->bk.codec);
    if (!f) return;
    DecBackend& b = d->bk;
    int32_t v = 0;
    if (AMediaFormat_getInt32(f, "width", &v)) b.fw = v;
    if (AMediaFormat_getInt32(f, "height", &v)) b.fh = v;
    b.stride = AMediaFormat_getInt32(f, "stride", &v) && v > 0 ? v : b.fw;
    b.slice = AMediaFormat_getInt32(f, "slice-height", &v) && v > 0 ? v : b.fh;
    if (AMediaFormat_getInt32(f, "color-format", &v)) b.color = v;
    int32_t l, t, r, bo;
    if (AMediaFormat_getRect(f, "crop", &l, &t, &r, &bo)) b.crop[0] = l, b.crop[1] = t, b.crop[2] = r, b.crop[3] = bo;
    else b.crop[0] = 0, b.crop[1] = 0, b.crop[2] = b.fw - 1, b.crop[3] = b.fh - 1;
    if (AMediaFormat_getInt32(f, "pcm-encoding", &v)) b.pcm = v;
    if (!d->video) {
        int32_t ch = d->channels, rate = d->rate;
        AMediaFormat_getInt32(f, "channel-count", &ch);
        AMediaFormat_getInt32(f, "sample-rate", &rate);
        note_audio_format(d, ch, rate);
    }
    log("video: AMediaCodec output format: %s", AMediaFormat_toString(f));
    AMediaFormat_delete(f);
}

// One decoded video buffer -> tight NV12 of the crop rectangle.
bool ndk_video_frame(DecoderHost* d, const uint8_t* buf, size_t size, OutFrame& f) {
    const DecBackend& b = d->bk;
    int l = b.crop[0] & ~1, t = b.crop[1] & ~1;
    int w = b.crop[2] - b.crop[0] + 1, h = b.crop[3] - b.crop[1] + 1;
    if (w <= 0 || h <= 0) w = b.fw, h = b.fh, l = 0, t = 0;
    size_t stride = size_t(b.stride), slice = size_t(b.slice);
    bool planar = b.color == kColorYUV420Planar || b.color == kColorYUV420PackedPlanar;
    size_t uv_off = stride * slice;
    if (b.color == kColorQcomVenusNV12) uv_off = (uv_off + 4095) & ~size_t(4095);
    size_t cw = size_t(w + 1) / 2, ch = size_t(h + 1) / 2;
    size_t need = planar ? uv_off + (stride / 2) * (slice / 2) + (stride / 2) * (size_t(t / 2) + ch)
                         : uv_off + stride * (size_t(t / 2) + ch);
    if (need > size) {
        static int warned = 0;
        if (warned++ < 4)
            log("video: decoded buffer too small (%zu < %zu: color %#x, %dx%d stride %zu slice %zu)", size, need,
                b.color, b.fw, b.fh, stride, slice);
        return false;
    }
    note_video_size(d, w, h);
    f.data.resize(size_t(w) * h + cw * ch * 2);
    uint8_t* y = f.data.data();
    for (int r = 0; r < h; r++) std::memcpy(y + size_t(r) * w, buf + (size_t(t) + r) * stride + l, size_t(w));
    uint8_t* uv = y + size_t(w) * h;
    if (!planar) {
        for (size_t r = 0; r < ch; r++) std::memcpy(uv + r * cw * 2, buf + uv_off + (size_t(t / 2) + r) * stride + l, cw * 2);
    } else {
        size_t cs = stride / 2, v_off = uv_off + cs * (slice / 2);
        for (size_t r = 0; r < ch; r++) {
            const uint8_t* u = buf + uv_off + (size_t(t / 2) + r) * cs + l / 2;
            const uint8_t* v = buf + v_off + (size_t(t / 2) + r) * cs + l / 2;
            uint8_t* o = uv + r * cw * 2;
            for (size_t x = 0; x < cw; x++) o[2 * x] = u[x], o[2 * x + 1] = v[x];
        }
    }
    if (!d->bk.logged_format) {
        d->bk.logged_format = true;
        log("video: first decoded frame: color %#x (%s), %dx%d, stride %zu, slice %zu, crop %d,%d %dx%d", b.color,
            planar ? "planar, converted" : "semi-planar", b.fw, b.fh, stride, slice, l, t, w, h);
    }
    return true;
}

void decb_drain(DecoderHost* d, bool final) {
    // Hardware decoders answer late: when many inputs are in flight (or at the end) wait a little for outputs.
    int waits = 0;
    for (int n = 0; n < 64;) {
        int64_t inflight = d->bk.queued - d->bk.received;
        int64_t timeout = final && !d->eos_out ? 10000 : (inflight > (d->video ? 4 : 8) && waits < 2 ? 5000 : 0);
        AMediaCodecBufferInfo info{};
        ssize_t idx = AMediaCodec_dequeueOutputBuffer(d->bk.codec, &info, timeout);
        if (idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            ndk_read_format(d);
            continue;
        }
        if (idx == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
        if (idx < 0) {  // AMEDIACODEC_INFO_TRY_AGAIN_LATER
            if (final && !d->eos_out && ++waits < 200) continue;  // up to ~2 s for the end of stream
            if (!final && timeout && ++waits < 2) continue;
            return;
        }
        n++;
        d->bk.received++;
        size_t cap = 0;
        uint8_t* buf = AMediaCodec_getOutputBuffer(d->bk.codec, size_t(idx), &cap);
        if (buf && info.size > 0 && size_t(info.offset) + size_t(info.size) <= cap) {
            OutFrame f;
            f.pts = info.presentationTimeUs;
            bool ok = true;
            if (d->video) {
                ok = ndk_video_frame(d, buf + info.offset, size_t(info.size), f);
            } else if (d->bk.pcm == 4) {  // float
                size_t n_s = size_t(info.size) / 4;
                f.data.resize(n_s * 2);
                auto* o = reinterpret_cast<int16_t*>(f.data.data());
                const auto* in = reinterpret_cast<const float*>(buf + info.offset);
                for (size_t k = 0; k < n_s; k++) o[k] = pcm_clip(in[k]);
            } else {
                f.data.assign(buf + info.offset, buf + info.offset + info.size);
            }
            if (ok) push_frame(d, std::move(f));
        }
        AMediaCodec_releaseOutputBuffer(d->bk.codec, size_t(idx), false);
        if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
            push_eos(d);
            return;
        }
    }
}

// An input buffer of the codec, waiting for it (and taking outputs meanwhile) up to ~200 ms.
ssize_t ndk_input(DecoderHost* d) {
    for (int k = 0; k < 40; k++) {
        ssize_t i = AMediaCodec_dequeueInputBuffer(d->bk.codec, k ? 5000 : 0);
        if (i >= 0) return i;
        decb_drain(d, false);
    }
    log("video: the codec gave no input buffer for 200 ms (%s)", d->video ? "video" : "audio");
    return -1;
}

void decb_send(DecoderHost* d, const uint8_t* data, int size, int64_t us) {
    ssize_t i = ndk_input(d);
    if (i < 0) return;
    size_t cap = 0;
    uint8_t* in = AMediaCodec_getInputBuffer(d->bk.codec, size_t(i), &cap);
    size_t n = std::min(cap, size_t(size));
    if (n < size_t(size)) log("video: sample of %d bytes cut to the codec's input buffer (%zu)", size, cap);
    if (in) std::memcpy(in, data, n);
    AMediaCodec_queueInputBuffer(d->bk.codec, size_t(i), 0, n, uint64_t(us), 0);
    d->bk.queued++;
}

void decb_eos(DecoderHost* d) {
    ssize_t i = ndk_input(d);
    if (i >= 0) AMediaCodec_queueInputBuffer(d->bk.codec, size_t(i), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
}

void decb_flush(DecoderHost* d) {
    AMediaCodec_flush(d->bk.codec);
    d->bk.queued = d->bk.received = 0;
}

void decb_close(DecoderHost* d) {
    if (!d->bk.codec) return;
    AMediaCodec_stop(d->bk.codec);
    AMediaCodec_delete(d->bk.codec);
    d->bk.codec = nullptr;
}

#endif  // backends

// ---- the Extractor (common) -----------------------------------------------------------------------------------

ExtractorHost* ex(uint64_t obj) { return reinterpret_cast<ExtractorHost*>(ld<uint64_t>(obj + 8)); }

void decoders_end_of_input(ExtractorHost* e);  // below, with the Decoder
void log_rates(ExtractorHost* e);              // below (NX_VIDEO_TRACE, once a second)
void unlink_extractor(ExtractorHost* e);       //

// The current sample (have) or eof. At the end of the data the decoders fed from this extractor are flushed: Unity
// never sends an end-of-stream input itself (GetTrackIndexForAvailableData answers Status_EndOfStream and its demux
// loop just returns, main+0x126f1a0), so without this a decoder's last frames would stay inside it.
void ex_fetch(ExtractorHost* e) {
    if (e->have || e->eof || !e->open) return;
    if (exb_next(e)) {
        e->have = true;
        return;
    }
    e->eof = true;
    log("video: extractor end of data");
    decoders_end_of_input(e);
}

void ex_close(ExtractorHost* e, CPU& c) {
    exb_close(e);
    e->open = e->have = false;
    if (e->reader && e->handle) gcall(c, reader_fn(e->reader, 0x20), e->reader, e->handle);
    e->handle = 0;
    pool_put(e->scratch, kScratch);
    e->scratch = 0;
}

// SetDataSource(ClientStreamReader*, const char* path)
void ex_set_source_reader(CPU& c) {
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    e->reader = c.x[1];
    e->path = guest_cstr(c.x[2]);
    log("video: Extractor::SetDataSource(reader %llx, \"%s\")", (unsigned long long)e->reader, e->path.c_str());
    if (!e->reader) {
        c.x[0] = kStatusError;
        return;
    }
    uint64_t hslot = kernel_alloc(0x1000);  // small out-parameters for the reader (one page, per source)
    st<uint64_t>(hslot, 0);
    uint64_t opened = gcall(c, reader_fn(e->reader, 0x10), e->reader, c.x[2], hslot);
    e->handle = ld<uint64_t>(hslot);
    if (!(opened & 1) || !e->handle) {
        log("video: ClientStreamReader::Open failed (%llu)", (unsigned long long)opened);
        c.x[0] = kStatusError;
        return;
    }
    st<int64_t>(hslot + 8, -1);
    gcall(c, reader_fn(e->reader, 0x28), e->reader, e->handle, hslot + 8);
    e->size = ld<int64_t>(hslot + 8);
    e->scratch = pool_get(kScratch);
    if (!exb_open(e, c)) {
        exb_close(e);
        c.x[0] = kStatusError;
        return;
    }
    e->open = true;
    e->selected.assign(size_t(e->ntracks), false);
    log("video: opened \"%s\" (%lld bytes, %d tracks, %.2f s)", e->path.c_str(), (long long)e->size, e->ntracks,
        e->duration / 1e6);
    c.x[0] = kStatusOk;
}

void ex_set_source_fail(CPU& c) {  // SetDataSource(const char*) / SetDataSource(const void*, int): not used by Unity
    log("video: Extractor::%s not implemented", hle_current_name());
    c.x[0] = kStatusError;
}

void ex_track_count(CPU& c) {  // GetTrackCount(int*)
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    if (c.x[1]) st<int32_t>(c.x[1], e->open ? e->ntracks : 0);
    c.x[0] = e->open ? kStatusOk : kStatusError;
}

void ex_track_config(CPU& c) {  // GetTrackConfiguration(int, MediaData*)
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    int i = int32_t(c.x[1]);
    uint64_t out = c.x[2];
    if (!e->open || i < 0 || i >= e->ntracks || !out || !exb_track(e, i, out)) {
        c.x[0] = kStatusError;
        return;
    }
    // For Decoder::Configure (the MediaData is copied to it): which demuxer track holds the codec parameters.
    md_set_i64(out, "x-nx-extractor", int64_t(reinterpret_cast<uintptr_t>(e)));
    md_set_i32(out, "x-nx-track", i);
    if (MediaMap* m = md(out)) {
        auto get = [&](const char* k) { auto it = m->find(k); return it == m->end() ? MdValue{} : it->second; };
        log("video: track %d: %s %dx%d %d ch %d Hz, %.2f s, language %s", i, get("mime").s.c_str(), int(get("width").i),
            int(get("height").i), int(get("channel-count").i), int(get("sample-rate").i), get("durationUs").i / 1e6,
            get("media-language").s.empty() ? "-" : get("media-language").s.c_str());
    }
    c.x[0] = kStatusOk;
}

void ex_select(CPU& c, bool on) {
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    int i = int32_t(c.x[1]);
    if (!e->open || i < 0 || size_t(i) >= e->selected.size()) {
        c.x[0] = kStatusError;
        return;
    }
    e->selected[i] = on;
    exb_select(e, i, on);
    if (trace()) log("video: %s track %d", on ? "select" : "unselect", i);
    c.x[0] = kStatusOk;
}
void ex_select_track(CPU& c) { ex_select(c, true); }
void ex_unselect_track(CPU& c) { ex_select(c, false); }

void ex_seek(CPU& c) {  // SeekTo(long us)
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    int64_t us = int64_t(c.x[1]);
    if (!e->open) {
        c.x[0] = kStatusError;
        return;
    }
    bool ok = exb_seek(e, us);
    e->have = false;
    e->eof = false;
    log("video: Extractor::SeekTo(%.3f s) -> %s", us / 1e6, ok ? "ok" : "failed");
    c.x[0] = ok ? kStatusOk : kStatusError;
}

void ex_track_index(CPU& c) {  // GetTrackIndexForAvailableData(unsigned long*)
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    e->n_ticks++;
    if (trace()) log_rates(e);
    ex_fetch(e);
    if (!e->have) {
        c.x[0] = e->open ? kStatusEndOfStream : kStatusError;
        return;
    }
    if (c.x[1]) st<uint64_t>(c.x[1], uint64_t(e->cur_track));
    c.x[0] = kStatusOk;
}

void ex_read(CPU& c) {  // Read(Buffer*): the sample into the decoder's input buffer, range (0, size)
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    uint64_t b = c.x[1];
    ex_fetch(e);
    if (!e->have || !b) {
        if (b) st<int32_t>(b + kBufSize, 0);
        c.x[0] = e->have ? kStatusError : kStatusEndOfStream;
        return;
    }
    uint64_t data = ld<uint64_t>(b + kBufData), cap = ld<uint64_t>(b + kBufCapacity);
    int64_t n = data ? exb_copy(e, reinterpret_cast<uint8_t*>(data), cap) : -1;
    if (n < 0) {
        log("video: the sample does not fit the input buffer (%llu bytes)", (unsigned long long)cap);
        st<int32_t>(b + kBufSize, 0);
        c.x[0] = kStatusError;
        return;
    }
    st<int32_t>(b + kBufOffset, 0);
    st<int32_t>(b + kBufSize, int32_t(n));
    if (e->cur_track >= 0 && e->cur_track < 8) e->n_samples[e->cur_track]++;
    c.x[0] = kStatusOk;
}

void ex_advance(CPU& c) {
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    if (e->have) exb_drop(e);
    e->have = false;
    c.x[0] = kStatusOk;
}

void ex_sample_time(CPU& c) {  // GetSampleTime(long*)
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    ex_fetch(e);
    if (!e->have) {
        c.x[0] = e->open ? kStatusEndOfStream : kStatusError;
        return;
    }
    if (c.x[1]) st<int64_t>(c.x[1], e->cur_us);
    c.x[0] = kStatusOk;
}

void ex_sample_meta(CPU& c) {  // GetSampleMetaData(MediaData*)
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    ex_fetch(e);
    if (!e->have) {
        c.x[0] = kStatusEndOfStream;
        return;
    }
    if (c.x[1]) {
        md_set_i64(c.x[1], "timeUs", e->cur_us);
        md_set_i32(c.x[1], "is-sync-frame", e->cur_key ? 1 : 0);
    }
    c.x[0] = kStatusOk;
}

void ex_buffered_range(CPU& c) {  // GetBufferedRange(long* start, long* end): everything is local
    ExtractorHost* e = ex(c.x[0]);
    std::lock_guard lk(e->m);
    if (c.x[1]) st<int64_t>(c.x[1], 0);
    if (c.x[2]) st<int64_t>(c.x[2], e->duration);
    c.x[0] = kStatusOk;
}

void ex_dtor(CPU& c) {
    if (!c.x[0]) return;
    ExtractorHost* e = ex(c.x[0]);
    if (e) {
        unlink_extractor(e);
        {
            std::lock_guard lk(e->m);
            ex_close(e, c);
        }
        delete e;
    }
    st<uint64_t>(c.x[0] + 8, 0);
    log("video: Extractor %llx destroyed", (unsigned long long)c.x[0]);
}

std::atomic<bool> g_eos_seen{false};  // set when Unity acquires the end-of-stream output (NX_VIDEO_TRACE: what follows)

template <HleFn F>
void traced(CPU& c) {
    static std::atomic<int> early{0};  // NX_VIDEO_TRACE: the first calls too, to see what Unity asks before the first frame
    if (trace() && g_eos_seen.load(std::memory_order_relaxed))
        log("video: after end of stream: %s from %s", hle_current_name(), describe(c.x[30]).c_str());
    else if (trace() && early.fetch_add(1) < 300)
        log("video: call %s from %s", hle_current_name(), describe(c.x[30]).c_str());
    F(c);
}

uint64_t extractor_vtable() {
    static const uint64_t t = [] {
        struct Slot {
            const char* name;
            HleFn fn;
        };
        static const Slot slots[] = {
            {"nx_movie_Extractor_dtor", traced<ex_dtor>},
            {"nx_movie_Extractor_dtor_delete", traced<ex_dtor>},
            {"nx_movie_Extractor_SetDataSource_path", traced<ex_set_source_fail>},
            {"nx_movie_Extractor_SetDataSource_memory", traced<ex_set_source_fail>},
            {"nx_movie_Extractor_GetTrackCount", traced<ex_track_count>},
            {"nx_movie_Extractor_GetTrackConfiguration", traced<ex_track_config>},
            {"nx_movie_Extractor_SelectTrack", traced<ex_select_track>},
            {"nx_movie_Extractor_UnselectTrack", traced<ex_unselect_track>},
            {"nx_movie_Extractor_SeekTo", traced<ex_seek>},
            {"nx_movie_Extractor_GetTrackIndexForAvailableData", traced<ex_track_index>},
            {"nx_movie_Extractor_Read", traced<ex_read>},
            {"nx_movie_Extractor_Advance", traced<ex_advance>},
            {"nx_movie_Extractor_GetSampleTime", traced<ex_sample_time>},
            {"nx_movie_Extractor_GetSampleMetaData", traced<ex_sample_meta>},
            {"nx_movie_Extractor_GetBufferedRange", traced<ex_buffered_range>},
            {"nx_movie_Extractor_SetDataSource_reader", traced<ex_set_source_reader>},
        };
        uint64_t v = kernel_alloc(sizeof slots / sizeof slots[0] * 8);
        for (size_t k = 0; k < sizeof slots / sizeof slots[0]; k++)
            st<uint64_t>(v + k * 8, hle_address_or(slots[k].name, slots[k].fn));
        return v;
    }();
    return t;
}

// ---- the Decoder (common) -------------------------------------------------------------------------------------

DecoderHost* dec(uint64_t obj) { return reinterpret_cast<DecoderHost*>(ld<uint64_t>(obj + 8)); }

uint64_t signal_event_fn() {
    static const uint64_t f = find_symbol("_ZN2nn2os11SignalEventEPNS0_9EventTypeE");
    return f;
}

// Which events to raise once the decoder lock is dropped.
struct Raise {
    bool ev[4] = {};
    void fire(CPU& c, DecoderHost* d) const {
        uint64_t fn = signal_event_fn();
        for (int k = 0; k < 4; k++)
            if (ev[k] && d->events[k] && fn) gcall(c, fn, d->events[k]);
    }
};

// Pending frames -> free output slots -> ready, and which events that raises. A format change is announced alone:
// its frames move to ready at the next call, after Unity has asked for the new format.
void dec_pump(DecoderHost* d, Raise& r) {
    if (!d->pending.empty() && !d->format_sent && !(d->pending.front().flags & 4) && d->pending.front().data.size()) {
        if (!d->format_due) {
            d->format_due = true;
            r.ev[kEvFormat] = true;
            return;
        }
        d->format_sent = true;
        d->format_due = false;
    }
    while (!d->pending.empty() && !d->free_out.empty()) {
        OutFrame& f = d->pending.front();
        int slot = d->free_out.front();
        d->free_out.pop_front();
        size_t n = std::min<size_t>(f.data.size(), d->out_cap);
        if (n) std::memcpy(reinterpret_cast<void*>(d->out[slot]), f.data.data(), n);
        d->out_size[slot] = uint32_t(n);
        d->out_pts[slot] = f.pts;
        d->out_flags[slot] = f.flags;
        d->ready.push_back(slot);
        d->pending.pop_front();
    }
    if (!d->ready.empty()) r.ev[kEvOutput] = true;
    if (d->can_accept() && !d->free_in.empty()) r.ev[kEvInput] = true;
}

void dec_format(DecoderHost* d, uint64_t mdobj) {
    if (!mdobj) return;
    if (d->video) {
        md_set_str(mdobj, "mime", "video/raw");
        md_set_i32(mdobj, "width", d->width);
        md_set_i32(mdobj, "height", d->height);
        md_set_i32(mdobj, "nv12-y-stride", d->width);
        md_set_i32(mdobj, "nv12-y-offset", 0);
        md_set_i32(mdobj, "nv12-uv-offset", d->width * d->height);
        md_set_i32(mdobj, "slice-height", d->height);
        md_set_i32(mdobj, "stride", d->width);
    } else {
        md_set_str(mdobj, "mime", "audio/raw");
        md_set_i32(mdobj, "channel-count", d->channels);
        md_set_i32(mdobj, "sample-rate", d->rate);
    }
}

// Which decoders each extractor feeds (for the end of the data).
std::mutex g_links_lock;
std::multimap<ExtractorHost*, DecoderHost*> g_links;

void unlink_decoder(DecoderHost* d) {
    std::lock_guard lk(g_links_lock);
    for (auto it = g_links.begin(); it != g_links.end();) it = it->second == d ? g_links.erase(it) : std::next(it);
}

void unlink_extractor(ExtractorHost* e) {
    std::lock_guard lk(g_links_lock);
    g_links.erase(e);
}

void decoders_end_of_input(ExtractorHost* e) {  // e->m held
    std::vector<DecoderHost*> ds;
    {
        std::lock_guard lk(g_links_lock);
        for (auto [it, end] = g_links.equal_range(e); it != end; ++it) ds.push_back(it->second);
    }
    for (DecoderHost* d : ds) {
        Raise r;
        {
            std::lock_guard lk(d->m);
            if (!d->opened || d->eos_in) continue;
            d->eos_in = true;
            decb_eos(d);
            decb_drain(d, true);
            dec_pump(d, r);
            log("video: decoder %s: end of input after %llu frames, %zu pending", d->video ? "video" : "audio",
                (unsigned long long)d->frames, d->pending.size());
        }
        r.fire(current_cpu(), d);
    }
}

void dec_configure(CPU& c) {  // Configure(MediaData*)
    DecoderHost* d = dec(c.x[0]);
    uint64_t mdobj = c.x[1];
    MediaMap* m = mdobj ? md(mdobj) : nullptr;
    auto get = [&](const char* k, int64_t def) -> int64_t {
        if (!m) return def;
        auto it = m->find(k);
        return it == m->end() ? def : it->second.i;
    };
    auto* e = reinterpret_cast<ExtractorHost*>(uintptr_t(get("x-nx-extractor", 0)));
    int track = int(get("x-nx-track", -1));
    if (!e || track < 0) {
        log("video: Decoder::Configure without a host track (the MediaData is not from this extractor)");
        c.x[0] = kStatusError;
        return;
    }
    std::lock_guard elk(e->m);  // always extractor, then decoder (decoders_end_of_input)
    std::lock_guard lk(d->m);
    if (!e->open || track >= e->ntracks || d->opened || !decb_open(d, e, track)) {
        c.x[0] = kStatusError;
        return;
    }
    d->opened = true;
    if (d->video && !d->cap_lifted) d->cap_lifted = true, frame_cap_lift(true);  // nvn_queue.cpp: no 30 fps cap meanwhile
    int n_in = 4, n_out = d->video ? int(std::clamp<size_t>(env_int("NX_VIDEO_OUT_SLOTS", 12), 2, 64)) : 16;
    d->in_cap = d->video ? std::max<uint64_t>(2u << 20, uint64_t(d->width) * d->height) : 0x10000;
    d->out_cap = d->video ? uint64_t(d->width) * d->height * 3 / 2 + 0x1000 : 0x10000;
    for (int k = 0; k < n_in; k++) d->in.push_back(pool_get(d->in_cap)), d->free_in.push_back(k);
    for (int k = 0; k < n_out; k++) d->out.push_back(pool_get(d->out_cap)), d->free_out.push_back(k);
    d->out_size.assign(n_out, 0), d->out_pts.assign(n_out, 0), d->out_flags.assign(n_out, 0);
    d->source = e;
    {
        std::lock_guard llk(g_links_lock);
        g_links.emplace(e, d);
    }
    log("video: Decoder %llx configured (type %d, output %d), track %d, %dx%d %d ch %d Hz, %d in x %llu B, %d out x "
        "%llu B",
        (unsigned long long)c.x[0], d->type, d->outfmt, track, d->width, d->height, d->channels, d->rate, n_in,
        (unsigned long long)d->in_cap, n_out, (unsigned long long)d->out_cap);
    c.x[0] = kStatusOk;
}

void dec_register_events(CPU& c) {  // RegisterClientEvents(DecoderEvents*)
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    for (int k = 0; k < 4; k++) d->events[k] = c.x[1] ? ld<uint64_t>(c.x[1] + k * 8) : 0;
    c.x[0] = kStatusOk;
}

void dec_get_format(CPU& c) {  // GetOutputFormat(MediaData*)
    DecoderHost* d = dec(c.x[0]);
    Raise r;
    {
        std::lock_guard lk(d->m);
        d->n_fmt++;
        if (trace()) log("video: Unity asks the %s output format (%dx%d %d ch %d Hz)", d->video ? "video" : "audio",
                         d->width, d->height, d->channels, d->rate);
        dec_format(d, c.x[1]);
        if (d->format_due) dec_pump(d, r);  // Unity has the format: the frames behind it can go
    }
    r.fire(c, d);
    c.x[0] = kStatusOk;
}

void dec_start(CPU& c) {
    DecoderHost* d = dec(c.x[0]);
    Raise r;
    {
        std::lock_guard lk(d->m);
        d->started = d->opened;
        if (d->started) dec_pump(d, r);
    }
    r.fire(c, d);
    c.x[0] = d->opened ? kStatusOk : kStatusError;
}

void dec_stop(CPU& c) {
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    d->started = false;
    c.x[0] = kStatusOk;
}

void dec_flush_locked(DecoderHost* d) {
    if (d->opened) decb_flush(d);
    d->pending.clear();
    d->ready.clear();
    d->free_in.clear(), d->free_out.clear();
    for (size_t k = 0; k < d->in.size(); k++) d->free_in.push_back(int(k));
    for (size_t k = 0; k < d->out.size(); k++) d->free_out.push_back(int(k));
    d->eos_in = d->eos_out = false;
    d->format_due = false;
}

double now_ms() {
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return duration<double, std::milli>(steady_clock::now() - t0).count();
}

// Once a second (NX_VIDEO_TRACE): how often Unity's demux loop runs (one sample per GetTrackIndexForAvailableData,
// main+0x126f1a0), samples per track, and per decoder what is decoded, waiting, ready, held by Unity, refused.
void log_rates(ExtractorHost* e) {  // e->m held
    static thread_local uint64_t last_ticks = 0;
    double now = std::max(now_ms(), 0.001);
    if (!e->last_rates_ms) {
        e->last_rates_ms = now, last_ticks = e->n_ticks;
        return;
    }
    if (now - e->last_rates_ms < 1000) return;
    double dt = (now - e->last_rates_ms) / 1000;
    e->last_rates_ms = now;
    log("video: rates at %.0f ms: demux steps %.1f/s, samples read %llu/%llu/%llu (tracks 0/1/2, total)", now,
        (e->n_ticks - last_ticks) / dt, (unsigned long long)e->n_samples[0], (unsigned long long)e->n_samples[1],
        (unsigned long long)e->n_samples[2]);
    last_ticks = e->n_ticks;
    std::vector<DecoderHost*> ds;
    {
        std::lock_guard lk(g_links_lock);
        for (auto [it, end] = g_links.equal_range(e); it != end; ++it) ds.push_back(it->second);
    }
    for (DecoderHost* d : ds) {
        std::lock_guard lk(d->m);
        log("video:   %s: decoded %llu, pending %zu, ready %zu, held by Unity %lld, free out %zu, got %llu, "
            "input refused %llu (pending full) %llu (no input buffer)",
            d->video ? "video" : "audio", (unsigned long long)d->frames, d->pending.size(), d->ready.size(),
            (long long)(d->n_acq - d->n_rel), d->free_out.size(), (unsigned long long)d->n_get,
            (unsigned long long)d->n_refused_pending, (unsigned long long)d->n_refused_empty);
    }
}

void dec_flush(CPU& c) {
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    if (trace())
        log("video: Decoder %llx (%s) flushed at %.0f ms: %llu frames decoded, Unity acquired %llu, got %llu, released "
            "%llu, formats %llu; %zu pending, %zu ready",
            (unsigned long long)c.x[0], d->video ? "video" : "audio", now_ms(), (unsigned long long)d->frames,
            (unsigned long long)d->n_acq, (unsigned long long)d->n_get, (unsigned long long)d->n_rel,
            (unsigned long long)d->n_fmt, d->pending.size(), d->ready.size());
    dec_flush_locked(d);
    c.x[0] = kStatusOk;
}

void dec_reset(CPU& c) {
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    dec_flush_locked(d);
    d->started = false;
    c.x[0] = kStatusOk;
}

void dec_acquire_input(CPU& c) {  // AcquireInputBufferIndex(int* index, int* remaining)
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    if (!d->can_accept() || d->free_in.empty()) {
        if (d->started && !d->eos_in && d->pending.size() >= d->max_pending()) d->n_refused_pending++;
        else if (d->free_in.empty()) d->n_refused_empty++;
        if (c.x[2]) st<int32_t>(c.x[2], 0);
        c.x[0] = kStatusError;
        return;
    }
    int idx = d->free_in.front();
    d->free_in.pop_front();
    if (c.x[1]) st<int32_t>(c.x[1], idx);
    if (c.x[2]) st<int32_t>(c.x[2], d->can_accept() ? int32_t(d->free_in.size()) : 0);
    c.x[0] = kStatusOk;
}

void dec_get_input(CPU& c) {  // GetInputBuffer(int, Buffer*)
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    int idx = int32_t(c.x[1]);
    if (idx < 0 || size_t(idx) >= d->in.size() || !c.x[2]) {
        c.x[0] = kStatusError;
        return;
    }
    buf_set(c.x[2], d->in[idx], d->in_cap, 0, 0);
    c.x[0] = kStatusOk;
}

// SendInputBufferForDecode(int index, int offset, int size, long timeUs, unsigned flags): decoded right here.
void dec_send_input(CPU& c) {
    DecoderHost* d = dec(c.x[0]);
    int idx = int32_t(c.x[1]), off = int32_t(c.x[2]), size = int32_t(c.x[3]);
    int64_t us = int64_t(c.x[4]);
    uint32_t flags = uint32_t(c.x[5]);
    Raise r;
    {
        std::lock_guard lk(d->m);
        if (idx < 0 || size_t(idx) >= d->in.size() || !d->opened) {
            c.x[0] = kStatusError;
            return;
        }
        if (size > 0 && off >= 0 && uint64_t(off) + size <= d->in_cap)
            decb_send(d, reinterpret_cast<const uint8_t*>(d->in[idx] + off), size, us);
        if ((flags & 4) && !d->eos_in) {  // end of stream: the last output carries the flag
            d->eos_in = true;
            decb_eos(d);
        }
        decb_drain(d, d->eos_in);
        d->free_in.push_back(idx);
        dec_pump(d, r);
        if (trace() && (d->frames < 4 || (flags & 4)))
            log("video: decoder %llx in #%d %d B @%.3f s flags %u -> %llu frames, %zu pending, %zu ready",
                (unsigned long long)c.x[0], idx, size, us / 1e6, flags, (unsigned long long)d->frames, d->pending.size(),
                d->ready.size());
    }
    r.fire(c, d);
    c.x[0] = kStatusOk;
}

// AcquireOutputBufferIndex(int* index, long* timeUs, unsigned* flags, int* remaining)
void dec_acquire_output(CPU& c) {
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    if (d->ready.empty()) {
        if (c.x[4]) st<int32_t>(c.x[4], 0);
        c.x[0] = kStatusError;
        return;
    }
    int slot = d->ready.front();
    d->ready.pop_front();
    if (trace() && d->video && (d->n_acq < 12 || d->n_acq % 300 == 0 || (d->out_flags[slot] & 4)))
        log("video: Unity acquires video slot %d pts %.3f s flags %u size %u at %.0f ms", slot, d->out_pts[slot] / 1e6,
            d->out_flags[slot], d->out_size[slot], now_ms());
    d->n_acq++;
    if (c.x[1]) st<int32_t>(c.x[1], slot);
    if (c.x[2]) st<int64_t>(c.x[2], d->out_pts[slot]);
    if (c.x[3]) st<uint32_t>(c.x[3], d->out_flags[slot]);
    if ((d->out_flags[slot] & 4) && trace()) {
        g_eos_seen = true;
        log("video: end-of-stream output acquired by %s", describe(c.x[30]).c_str());
    }
    if (c.x[4]) st<int32_t>(c.x[4], int32_t(d->ready.size()));
    c.x[0] = kStatusOk;
}

void dec_get_output_md(CPU& c) {  // GetOutputBuffer(int, Buffer*, MediaData*)
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    int slot = int32_t(c.x[1]);
    if (slot < 0 || size_t(slot) >= d->out.size() || !c.x[2]) {
        c.x[0] = kStatusError;
        return;
    }
    // The caller's Buffer may bring its own memory: Unity's video path (main+0x126d6e8) memaligns w*h*3/2 bytes, hands
    // them over with SetDataAndCapacity and uploads the planes from that memory, not from the Buffer afterwards. So the
    // frame is copied into it (libmovie's GetOutputBuffer copies too). Pointing the Buffer at our slot instead left
    // Unity's memory zero: a flat purple picture. Without memory of its own (the audio path) it gets our slot.
    uint64_t own = ld<uint64_t>(c.x[2] + kBufData), own_cap = ld<uint64_t>(c.x[2] + kBufCapacity);
    uint32_t n = d->out_size[slot];
    for (uint64_t a : d->out)  // a Buffer we filled before still names one of our slots: not the caller's memory
        if (own >= a && own < a + d->out_cap) own = 0;
    for (uint64_t a : d->in)
        if (own >= a && own < a + d->in_cap) own = 0;
    if (own && own_cap >= n) {
        std::memcpy(reinterpret_cast<void*>(own), reinterpret_cast<const void*>(d->out[slot]), n);
        st<int32_t>(c.x[2] + kBufOffset, 0);
        st<int32_t>(c.x[2] + kBufSize, int32_t(n));
    } else {
        buf_set(c.x[2], d->out[slot], d->out_cap, 0, int32_t(n));
    }
    dec_format(d, c.x[3]);
    if (trace() && d->video && (d->n_get < 12 || d->n_get % 300 == 0))
        log("video: Unity gets video slot %d (%u B, pts %.3f s) at %.0f ms", slot, d->out_size[slot],
            d->out_pts[slot] / 1e6, now_ms());
    d->n_get++;
    c.x[0] = kStatusOk;
}

void dec_get_output(CPU& c) {  // GetOutputBuffer(int, Buffer*)
    c.x[3] = 0;
    dec_get_output_md(c);
}

void dec_get_output_format(CPU& c) {  // GetOutputBufferFormat(int, MediaData*)
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    dec_format(d, c.x[2]);
    c.x[0] = kStatusOk;
}

void dec_output_size(CPU& c) {  // GetOutputBufferSize(int*, int*): capacity and count (not seen used by Unity)
    DecoderHost* d = dec(c.x[0]);
    std::lock_guard lk(d->m);
    if (c.x[1]) st<int32_t>(c.x[1], int32_t(d->out_cap));
    if (c.x[2]) st<int32_t>(c.x[2], int32_t(d->out.size()));
    c.x[0] = kStatusOk;
}

void dec_release_output(CPU& c) {  // ReleaseOutputBufferIndex(int)
    DecoderHost* d = dec(c.x[0]);
    int slot = int32_t(c.x[1]);
    Raise r;
    {
        std::lock_guard lk(d->m);
        d->n_rel++;
        if (slot >= 0 && size_t(slot) < d->out.size() &&
            std::find(d->free_out.begin(), d->free_out.end(), slot) == d->free_out.end() &&
            std::find(d->ready.begin(), d->ready.end(), slot) == d->ready.end())
            d->free_out.push_back(slot);  // the back of the FIFO: Unity still reads it
        if (d->opened) decb_drain(d, false);  // frames a hardware codec finished since the last input
        dec_pump(d, r);
    }
    r.fire(c, d);
    c.x[0] = kStatusOk;
}

void dec_last_error(CPU& c) { c.x[0] = kStatusOk; }

void dec_dtor(CPU& c) {
    if (!c.x[0]) return;
    if (DecoderHost* d = dec(c.x[0])) {
        unlink_decoder(d);
        {
            std::lock_guard lk(d->m);
            if (d->opened) decb_close(d);
            for (uint64_t a : d->in) pool_put(a, d->in_cap);
            for (uint64_t a : d->out) pool_put(a, d->out_cap);
            log("video: Decoder %llx destroyed after %llu frames", (unsigned long long)c.x[0],
                (unsigned long long)d->frames);
            if (d->cap_lifted) d->cap_lifted = false, frame_cap_lift(false);
        }
        delete d;
    }
    st<uint64_t>(c.x[0] + 8, 0);
}

uint64_t decoder_vtable() {
    static const uint64_t t = [] {
        struct Slot {
            const char* name;
            HleFn fn;
        };
        static const Slot slots[] = {
            {"nx_movie_Decoder_dtor", traced<dec_dtor>},
            {"nx_movie_Decoder_dtor_delete", traced<dec_dtor>},
            {"nx_movie_Decoder_Configure", traced<dec_configure>},
            {"nx_movie_Decoder_RegisterClientEvents", traced<dec_register_events>},
            {"nx_movie_Decoder_GetOutputFormat", traced<dec_get_format>},
            {"nx_movie_Decoder_Start", traced<dec_start>},
            {"nx_movie_Decoder_Stop", traced<dec_stop>},
            {"nx_movie_Decoder_Reset", traced<dec_reset>},
            {"nx_movie_Decoder_Flush", traced<dec_flush>},
            {"nx_movie_Decoder_AcquireInputBufferIndex", traced<dec_acquire_input>},
            {"nx_movie_Decoder_GetInputBuffer", traced<dec_get_input>},
            {"nx_movie_Decoder_SendInputBufferForDecode", traced<dec_send_input>},
            {"nx_movie_Decoder_AcquireOutputBufferIndex", traced<dec_acquire_output>},
            {"nx_movie_Decoder_GetOutputBuffer", traced<dec_get_output>},
            {"nx_movie_Decoder_GetOutputBufferSize", traced<dec_output_size>},
            {"nx_movie_Decoder_ReleaseOutputBufferIndex", traced<dec_release_output>},
            {"nx_movie_Decoder_GetLastError", traced<dec_last_error>},
            {"nx_movie_Decoder_GetOutputBuffer_format", traced<dec_get_output_md>},
            {"nx_movie_Decoder_GetOutputBufferFormat", traced<dec_get_output_format>},
        };
        uint64_t v = kernel_alloc(sizeof slots / sizeof slots[0] * 8);
        for (size_t k = 0; k < sizeof slots / sizeof slots[0]; k++)
            st<uint64_t>(v + k * 8, hle_address_or(slots[k].name, slots[k].fn));
        return v;
    }();
    return t;
}

#endif  // NX_VIDEO_BACKEND

// Every virtual of a stand-in object fails (x0 = 1, not movie::Status_Success).
void virtual_fail(CPU& c) { c.x[0] = 1; }

uint64_t failing_vtable() {
    static const uint64_t t = [] {
        constexpr int kSlots = 64;
        uint64_t fail = hle_address_or("nx_movie_virtual_fail", virtual_fail);
        uint64_t v = kernel_alloc(kSlots * 8);
        for (int k = 0; k < kSlots; k++) st<uint64_t>(v + k * 8, fail);
        return v;
    }();
    return t;
}

// movie::Decoder::Decoder(DecoderType, DecoderOutputFormat, DecoderMode, int priority)
void decoder_ctor(CPU& c) {
    uint64_t self = c.x[0];
    if (!self) return;
#if NX_VIDEO_BACKEND
    if (shinobi_video_enabled()) {
        auto* d = new DecoderHost();
        d->type = int32_t(c.x[1]);
        d->outfmt = int32_t(c.x[2]);
        st<uint64_t>(self, decoder_vtable());
        st<uint64_t>(self + 8, reinterpret_cast<uint64_t>(d));
        log("video: Decoder %llx (type %d, output format %d, mode %d, priority %d)", (unsigned long long)self,
            int32_t(c.x[1]), int32_t(c.x[2]), int32_t(c.x[3]), int32_t(c.x[4]));
        return;
    }
#endif
    log("video: movie::Decoder %llx constructed with failing virtuals (video not enabled)", (unsigned long long)self);
    st<uint64_t>(self, failing_vtable());
    st<uint64_t>(self + 8, 0);
}

}  // namespace

bool shinobi_video_enabled() {
    static const bool on = [] {
        const char* v = std::getenv("NX_VIDEO");
        bool want = v ? *v == '1' : kVideoDefaultOn;
        if (!want) return false;
#if NX_VIDEO_BACKEND
        if (!bk_load()) {
            log("video: NX_VIDEO=1 but the decoder backend did not load: the stub plays instead");
            return false;
        }
        log("video: libmovie answered on the host (%s)", NX_VIDEO_NDK ? "Android NDK media" : "FFmpeg");
        return true;
#else
        log("video: NX_VIDEO=1 but this build has no decoder backend (FFmpeg headers: "
            "private/third_party/ffmpeg-8.0.1-headers): the stub plays instead");
        return false;
#endif
    }();
    return on;
}

// movie::Extractor::Extractor(ContainerType), from video_stub.cpp when the video is enabled.
void shinobi_video_extractor_ctor(CPU& c) {
    uint64_t self = c.x[0];
    if (!self) return;
#if NX_VIDEO_BACKEND
    st<uint64_t>(self, extractor_vtable());
    st<uint64_t>(self + 8, reinterpret_cast<uint64_t>(new ExtractorHost()));
    log("video: Extractor %llx (container type %d)", (unsigned long long)self, int32_t(c.x[1]));
#else
    st<uint64_t>(self, failing_vtable());
    st<uint64_t>(self + 8, 0);
#endif
}

// The non-virtual GetTrackCount / GetTrackConfiguration imports (UnityEngine.Switch.SwitchVideoPlayer, main+0xcb485c).
void shinobi_video_track_count(CPU& c) {
#if NX_VIDEO_BACKEND
    if (ld<uint64_t>(c.x[0]) == extractor_vtable()) return ex_track_count(c);
#endif
    c.x[0] = 1;
}
void shinobi_video_track_config(CPU& c) {
#if NX_VIDEO_BACKEND
    if (ld<uint64_t>(c.x[0]) == extractor_vtable()) return ex_track_config(c);
#endif
    c.x[0] = 1;
}

namespace {

// The non-virtual SetDataSource(const char*) and ~Extractor() imports (SwitchVideoPlayer path, main+0xcb4800/0xcb482c).
void extractor_set_source_path(CPU& c) {
#if NX_VIDEO_BACKEND
    if (c.x[0] && ld<uint64_t>(c.x[0]) == extractor_vtable()) return ex_set_source_fail(c);
#endif
    c.x[0] = 1;
}
void extractor_dtor([[maybe_unused]] CPU& c) {
#if NX_VIDEO_BACKEND
    if (c.x[0] && ld<uint64_t>(c.x[0]) == extractor_vtable()) return ex_dtor(c);
#endif
}

}  // namespace
}  // namespace nx

// libmovie imports main makes (main's dynamic symbols; the Extractor constructor and the two track queries are in
// video_stub.cpp, which forwards them here when NX_VIDEO=1). Buffer and MediaData are plain data in either mode.
NX_HLE("_ZN5movie12SetAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", nx::movie_zero);
NX_HLE("_ZN5movie11SetCoreMaskEm", nx::movie_zero);
NX_HLE("_ZN5movie17GetThreadPriorityEv", nx::movie_thread_priority);
NX_HLE("_ZN5movie7DecoderC1ENS_11DecoderTypeENS_19DecoderOutputFormatENS_11DecoderModeEi", nx::decoder_ctor);
NX_HLE("_ZN5movie9Extractor13SetDataSourceEPKc", nx::extractor_set_source_path);
NX_HLE("_ZN5movie9ExtractorD1Ev", nx::extractor_dtor);
NX_HLE("_ZN5movie6BufferC1Ev", nx::buf_ctor);
NX_HLE("_ZN5movie6BufferD1Ev", nx::buf_dtor);
NX_HLE("_ZN5movie6Buffer8SetRangeEii", nx::buf_set_range);
NX_HLE("_ZNK5movie6Buffer4SizeEv", nx::buf_size);
NX_HLE("_ZNK5movie6Buffer6OffsetEv", nx::buf_offset);
NX_HLE("_ZNK5movie6Buffer4DataEv", nx::buf_data);
NX_HLE("_ZN5movie6Buffer18SetDataAndCapacityEPvm", nx::buf_set_data);
NX_HLE("_ZN5movie9MediaDataC1Ev", nx::md_ctor);
NX_HLE("_ZN5movie9MediaDataD1Ev", nx::md_dtor);
NX_HLE("_ZN5movie9MediaDataC1ERKS0_", nx::md_copy_ctor);
NX_HLE("_ZN5movie9MediaDataaSERKS0_", nx::md_assign);
NX_HLE("_ZN5movie9MediaData5ClearEv", nx::md_clear);
NX_HLE("_ZNK5movie9MediaData9FindInt32EPKcPi", nx::md_find_i32);
NX_HLE("_ZNK5movie9MediaData9FindInt64EPKcPl", nx::md_find_i64);
NX_HLE("_ZNK5movie9MediaData10FindStringEPKcPS2_", nx::md_find_str);
NX_HLE("_ZNK5movie9MediaData8FindRectEPKcPiS3_S3_S3_", nx::md_find_rect);

namespace nx {
namespace {

// VideoPlayer.Play (v262144): skipOnDrop off first. The game's players have m_SkipOnDrop = 1 with a free-running clock:
// a frame presented late makes Unity seek ahead to the clock, and every seek restarts the VP8 decode at a key frame
// (more delay, the next seek). The cutscenes' sound is Wwise's, not the clip's, so holding a frame costs nothing heard.
constexpr uint64_t kVideoPlay = 0x3EBC830, kSetSkipOnDrop = 0x3EBCF60;
Fn g_play_orig = nullptr;
uint64_t g_main_base = 0;

void video_play(CPU& c) {
    if (c.x[0]) gcall(c, g_main_base + kSetSkipOnDrop, c.x[0], 0, 0);
    g_play_orig(c);
}

}  // namespace

// From game::after_init (the function table exists). NX_VIDEO_SKIP_ON_DROP=1: the game's own setting.
void shinobi_video_hooks_install() {
    if (!shinobi_video_enabled() || (std::getenv("NX_VIDEO_SKIP_ON_DROP") && std::getenv("NX_VIDEO_SKIP_ON_DROP")[0] == '1'))
        return;
    const LoadedModule* m = module_at(find_symbol("nnMain"));
    if (!m || !m->table || !m->table[kVideoPlay / 4] || (ld<uint32_t>(m->base + kVideoPlay) & 0x1F000000u) == 0x10000000u) {
        log("video: VideoPlayer.Play not hooked (skipOnDrop stays the game's)");
        return;
    }
    g_main_base = m->base;
    g_play_orig = hook_original(m, kVideoPlay);
    m->table[kVideoPlay / 4] = video_play;
    log("video: VideoPlayer.Play wrapped: skipOnDrop off for every clip");
}

}  // namespace nx
