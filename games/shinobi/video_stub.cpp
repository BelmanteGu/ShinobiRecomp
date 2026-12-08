// Videos without a decoder. Unity's VideoPlayer plays clips through the SDK's libmovie (nn::movie): the Extractor
// parses the container, a Decoder opens nvdrv (not emulated). libmovie is not linked here, so its imports are
// "missing import" no-ops, and the Extractor object the player allocates (0x10 bytes: a vtable pointer) has no
// vtable: the first virtual call jumped to 0. The constructor below gives it a vtable whose every entry fails (returns
// 1, nonzero = error), so the player reports the clip as unplayable and the game carries on without it (reference:
// games/castlevania/video_stub.cpp). NX_NO_VIDEO_STUB=1: off.
#include <cstdlib>

#include <nx/runtime.h>

namespace nx {

bool shinobi_video_enabled();               // video_libmovie.cpp: libmovie answered on the host (FFmpeg)
void shinobi_video_extractor_ctor(CPU& c);  //
void shinobi_video_track_count(CPU& c);     //
void shinobi_video_track_config(CPU& c);    //

namespace {

constexpr int kSlots = 64;

void movie_fail(CPU& c) { c.x[0] = 1; }

void extractor_ctor(CPU& c) {  // movie::Extractor::Extractor(ContainerType): x0 = this
    if (shinobi_video_enabled()) return shinobi_video_extractor_ctor(c);
    static uint64_t vtable = 0;
    if (!vtable) {
        vtable = kernel_alloc(8 * kSlots);
        uint64_t fail = hle_address("nx_movie_fail");
        for (int k = 0; k < kSlots; k++) st<uint64_t>(vtable + 8 * k, fail);
    }
    static int logged = 0;
    if (logged++ < 3) log("video: movie::Extractor created without a decoder (%s)", describe(c.x[30]).c_str());
    if (!std::getenv("NX_NO_VIDEO_STUB")) st<uint64_t>(c.x[0], vtable);
}

// The non-virtual GetTrackCount / GetTrackConfiguration imports: the decoder's when the video plays, else a failure.
void track_count(CPU& c) { shinobi_video_enabled() ? shinobi_video_track_count(c) : movie_fail(c); }
void track_config(CPU& c) { shinobi_video_enabled() ? shinobi_video_track_config(c) : movie_fail(c); }

}  // namespace

NX_HLE("_ZN5movie9Extractor13GetTrackCountEPi", track_count);
NX_HLE("_ZN5movie9Extractor21GetTrackConfigurationEiPNS_9MediaDataE", track_config);
NX_HLE("nx_movie_fail", movie_fail);
NX_HLE("_ZN5movie9ExtractorC1ENS_13ContainerTypeE", extractor_ctor);

}  // namespace nx
