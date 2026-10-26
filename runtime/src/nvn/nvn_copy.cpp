// NVN copies between textures (docs/NVN.md, N6). nvnCommandBufferCopyTextureToTexture(cmd, const NVNtexture* src,
// const NVNtextureView* srcView, const NVNcopyRegion* srcRegion, const NVNtexture* dst, const NVNtextureView* dstView,
// const NVNcopyRegion* dstRegion, int copyFlags) (Wonder's call sites). NVNcopyRegion {int x, y, z, width, height,
// depth}; for array textures z/depth are layers. Flags: 1 linear filter, 4/8/16 mirror x/y/z (2 selects the 2D
// engine: no difference here). Replayed as a vkCmdCopyImage when formats and sizes match, else a vkCmdBlitImage.
// Wonder copies its frame into a texture for screen transitions (the opening's cloud wipe).
// Copies within one image (another level or layer, or another rectangle of the same one: blur chains, mips, atlases;
// textures over one storage share an image since #36) are replayed with the image in GENERAL, as Vulkan allows when
// the regions do not overlap; overlapping ones are dropped (G10). NX_COPY_NO_SAME_IMAGE=1: all dropped, the old way.
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include <nx/game.h>

#include "nvn_pipeline.h"
#include "nvn_vk.h"

namespace nx::nvn {

using namespace vk;

namespace {

struct CopyInfo {
    ViewInfo src_view, dst_view;
    int32_t src[6] = {}, dst[6] = {};
    uint32_t flags = 0;
};

void CopyTextureToTexture(CPU& c) {
    CopyInfo info;
    info.src_view = read_view(c, c.x[2]);
    info.dst_view = read_view(c, c.x[5]);
    for (int k = 0; k < 6; k++) {
        info.src[k] = c.x[3] ? ld<int32_t>(c.x[3] + 4ull * k) : 0;
        info.dst[k] = c.x[6] ? ld<int32_t>(c.x[6] + 4ull * k) : 0;
    }
    info.flags = uint32_t(c.x[7]);
    Cmd cmd{Cmd::CopyTextureToTexture};
    cmd.a[0] = c.x[1], cmd.a[1] = c.x[4];
    record(c.x[0], cmd, &info, sizeof info);
}

// nvnCommandBufferCopyBufferToTexture(cmd, NVNbufferAddress src, const NVNtexture* dst, const NVNtextureView* dstView,
// const NVNcopyRegion* dstRegion, int flags). Castlevania uploads its water LUTs, atlas and water texture this way from
// a staging ring; as a logging stub every copy was lost (zero LUTs: black water bands, castlevania-recomp-log
// water-0610.md). The source is read now, at record time (the ring is reused), tightly packed rows of whole blocks, and
// handed to the texture like nvnTextureWriteTexels data (applied before its next use). Strided sources (SetCopyRowStride)
// and sources the GPU writes are not handled. Castlevania only; NX_CASTLEVANIA_BUFFER_TEXTURE=0 turns it off.

// NX_TRACE_TEXEL_WRITES=<width>x<height>: every texel write (WriteTexels, CopyBufferToTexture) into textures of that
// size, with the first data bytes (the video planes, docs/castlevania/studies/video-playback-1610.md).
inline bool trace_texel_writes(uint32_t w, uint32_t h) {
    static const char* e = std::getenv("NX_TRACE_TEXEL_WRITES");
    static uint32_t tw = 0, th = 0;
    static const bool parsed = e && std::sscanf(e, "%ux%u", &tw, &th) == 2;
    return parsed && w == tw && h == th;
}

// Textures holding a deferred copy whose source is still the guest's memory (under objects_lock()).
std::vector<uint64_t> g_deferred_copies;

}  // namespace

// The deferred copies' guest bytes are taken now: on submit (the game filled its staging ring before submitting) and
// before a memory pool is freed. Left to the replay, a copy into a texture that is not drawn again for a while (a
// stage's textures, uploaded while the next one loads) read the pool after the game had freed it: SIGSEGV on the
// replay thread "after a certain stage" (S23, 2026-10-16, docs/castlevania/studies/replay-crash-1610.md).
void resolve_deferred_copies() {
    std::vector<uint64_t> textures;
    {
        std::lock_guard lk(objects_lock());
        textures.swap(g_deferred_copies);
    }
    for (uint64_t texture : textures) {
        auto* t = get<Texture>(texture);  // takes the lock itself, as in CopyBufferToTexture
        if (!t) continue;
        std::lock_guard lk(objects_lock());
        for (auto& w : t->writes)
            if (w.source) w.data.assign(w.source, w.source + w.size), w.source = nullptr;
    }
}

namespace {

void CopyBufferToTexture(CPU& c) {
    static const bool on = [] {
        const char* e = std::getenv("NX_CASTLEVANIA_BUFFER_TEXTURE");
        return game::is_unity() && !(e && e[0] == '0');
    }();
    auto* t = on ? get<Texture>(c.x[2]) : nullptr;
    uint64_t region = c.x[4], off = 0;
    MemoryPool* pool = t && region ? pool_at_gpu(c.x[1], &off) : nullptr;
    static std::atomic<uint64_t> n{0};
    if (t && !pool && trace_texel_writes(t->width, t->height))
        log("nvn: texel write (CopyBufferToTexture) into %llx from %llx: pool NOT found", (unsigned long long)c.x[2],
            (unsigned long long)c.x[1]);
    if (!pool) {
        if (n++ < 5)
            log("nvn: CopyBufferToTexture %llx -> texture %llx not copied%s", (unsigned long long)c.x[1],
                (unsigned long long)c.x[2], on ? " (unknown texture or source)" : "");
        return;
    }
    ViewInfo v = read_view(c, c.x[3]);
    Texture::TexelWrite w;
    w.level = v.base_level;
    w.x = ld<uint32_t>(region), w.y = ld<uint32_t>(region + 4), w.z = ld<uint32_t>(region + 8);
    w.w = ld<uint32_t>(region + 12), w.h = ld<uint32_t>(region + 16), w.d = std::max(1u, ld<uint32_t>(region + 20));
    if (t->target != 2) w.z += v.min_layer;  // z counts from the view's first layer, as in write_texels (bats-1510.md)
    uint32_t bw = 1, bh = 1, bytes = 4;
    format_block(t->format, bw, bh, bytes);
    uint64_t size = uint64_t((w.w + bw - 1) / bw) * bytes * ((w.h + bh - 1) / bh) * w.d;
    if (!size || size > (64ull << 20)) return;
    const auto* src = reinterpret_cast<const uint8_t*>(pool_host(*pool, off));
    // Large copies are read when replayed. Unity's video player (GfxDevice upload of the NV12 planes, 1-2 MB a frame)
    // records the copy first and fills the staging ring after: read at record time, the planes held the ring's old
    // bytes (0x00 / 0x10), a flat purple picture (docs/castlevania/studies/video-playback-1610.md). Small copies (the
    // water LUTs and atlas this was written for) keep the record-time read. NX_COPY_DEFERRED_MIN=<bytes> moves the
    // threshold (0: never deferred).
    static const uint64_t deferred_min = [] {
        const char* e = std::getenv("NX_COPY_DEFERRED_MIN");
        return e ? std::strtoull(e, nullptr, 10) : 1000000ull;
    }();
    if (deferred_min && size >= deferred_min) {
        w.source = src, w.size = size;
        if (trace_texel_writes(t->width, t->height))
            log("nvn: texel write (CopyBufferToTexture) into %llx from %llx: %ux%u at %u,%u, %llu bytes, read at replay",
                (unsigned long long)c.x[2], (unsigned long long)c.x[1], w.w, w.h, w.x, w.y, (unsigned long long)size);
        std::lock_guard lk(objects_lock());
        t->writes.push_back(std::move(w));
        t->has_writes.store(true, std::memory_order_release);
        g_deferred_copies.push_back(c.x[2]);
        return;
    }
    w.data.assign(src, src + size);
    if (trace_texel_writes(t->width, t->height))
        log("nvn: texel write (CopyBufferToTexture) into %llx from %llx: %ux%u at %u,%u, %llu bytes: %02x %02x %02x %02x .. "
            "mid %02x %02x", (unsigned long long)c.x[2], (unsigned long long)c.x[1], w.w, w.h, w.x, w.y,
            (unsigned long long)size, w.data[0], w.data[1], w.data[2], w.data[3], w.data[size / 2], w.data[size / 2 + 1]);
    if (n++ < 20)
        log("nvn: CopyBufferToTexture into %llx (%ux%u fmt %#x): %ux%ux%u at %u,%u,%u level %u",
            (unsigned long long)c.x[2], t->width, t->height, t->format, w.w, w.h, w.d, w.x, w.y, w.z, w.level);
    std::lock_guard lk(objects_lock());
    t->writes.push_back(std::move(w));
    t->has_writes.store(true, std::memory_order_release);
}

bool compressed(VkFormat f) {
    return (f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK);
}

// A copy within one image keeps it GENERAL, where transition() records nothing: the writes before it (a pass,
// another copy) and the reads after it need a barrier of their own.
void general_barrier(VkCommandBuffer cb, const GpuImage& img) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img.image;
    b.subresourceRange = {img.aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &b);
}

// Half-open ranges [a0, a0 + an) and [b0, b0 + bn) intersect.
bool ranges_meet(int64_t a0, int64_t an, int64_t b0, int64_t bn) { return a0 < b0 + bn && b0 < a0 + an; }

uint64_t g_same_image = 0, g_same_overlap = 0;

}  // namespace

void replay_copy(VkCommandBuffer cb, const Cmd& c, const CmdList& list) {
    static const bool off = std::getenv("NX_NO_COPY") != nullptr;  // debug: skip texture copies
    if (off) return;
    if (c.blob >= list.blobs.size() || list.blobs[c.blob].size() != sizeof(CopyInfo)) return;
    CopyInfo info;
    std::memcpy(&info, list.blobs[c.blob].data(), sizeof info);
    GpuImage* src = ensure_contents(cb, c.a[0]);
    GpuImage* dst = ensure_contents(cb, c.a[1]);
    if (!src || !dst) return;
    bool same = src == dst;
    static const bool no_same = std::getenv("NX_COPY_NO_SAME_IMAGE") != nullptr;  // bisecting: the old way
    if (same && no_same) return;
    uint32_t sl = std::min(info.src_view.base_level, src->levels - 1), dl = std::min(info.dst_view.base_level, dst->levels - 1);
    bool s3d = src->view_type == VK_IMAGE_VIEW_TYPE_3D, d3d = dst->view_type == VK_IMAGE_VIEW_TYPE_3D;
    auto sub = [](const GpuImage& img, uint32_t level, int32_t z, int32_t depth, uint32_t view_layer, bool is3d) {
        VkImageAspectFlags aspect = img.aspect;
        uint32_t layer = is3d ? 0 : std::min<uint32_t>(uint32_t(std::max(z, 0)) + view_layer, img.layers - 1);
        uint32_t count = is3d ? 1 : std::clamp<uint32_t>(uint32_t(std::max(depth, 1)), 1, img.layers - layer);
        return VkImageSubresourceLayers{aspect, level, layer, count};
    };
    VkImageSubresourceLayers ss = sub(*src, sl, info.src[2], info.src[5], info.src_view.min_layer, s3d);
    VkImageSubresourceLayers ds = sub(*dst, dl, info.dst[2], info.dst[5], info.dst_view.min_layer, d3d);
    int32_t sw = std::max(info.src[3], 1), sh = std::max(info.src[4], 1);
    int32_t dw = std::max(info.dst[3], 1), dh = std::max(info.dst[4], 1);
    if (same) {
        // One subresource and layer range, and the rectangles (and 3D slices) meet: Vulkan forbids it, dropped.
        bool overlap = ss.mipLevel == ds.mipLevel &&
                       ranges_meet(ss.baseArrayLayer, ss.layerCount, ds.baseArrayLayer, ds.layerCount) &&
                       ranges_meet(info.src[0], sw, info.dst[0], dw) && ranges_meet(info.src[1], sh, info.dst[1], dh) &&
                       (!s3d || ranges_meet(info.src[2], std::max(info.src[5], 1), info.dst[2],
                                            std::max(info.dst[5], 1)));
        g_same_image++, g_same_overlap += overlap;
        if (g_same_image == 1 || g_same_image % 1000 == 0 || (overlap && g_same_overlap <= 5))
            log("nvn: %llu copies within one image (%llu overlapping, dropped); this one %llx level %u -> %u, "
                "layer %u -> %u%s",
                (unsigned long long)g_same_image, (unsigned long long)g_same_overlap, (unsigned long long)c.a[0],
                ss.mipLevel, ds.mipLevel, ss.baseArrayLayer, ds.baseArrayLayer, overlap ? " (overlapping)" : "");
        if (overlap) return;
    }
    static const bool trace_cubes = std::getenv("NX_TRACE_CUBES") != nullptr;
    static int cube_logs = 0;
    if (trace_cubes && (dst->view_type == VK_IMAGE_VIEW_TYPE_CUBE || dst->view_type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) &&
        cube_logs++ < 400)
        log("cubes: copy %llx -> %llx level %u layer %u+%u (z %d depth %d view layer %u) %dx%d", (unsigned long long)c.a[0],
            (unsigned long long)c.a[1], ds.mipLevel, ds.baseArrayLayer, ds.layerCount, info.dst[2], info.dst[5],
            info.dst_view.min_layer, info.dst[3], info.dst[4]);
    VkImageLayout sly = same ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkImageLayout dly = same ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    transition(cb, *src, sly);
    transition(cb, *dst, dly);
    if (same) general_barrier(cb, *src);
    bool mirror = info.flags & (4 | 8 | 16);
    if (src->format == dst->format && sw == dw && sh == dh && !mirror && ss.layerCount == ds.layerCount) {
        VkImageCopy r{};
        r.srcSubresource = ss, r.dstSubresource = ds;
        r.srcOffset = {info.src[0], info.src[1], s3d ? info.src[2] : 0};
        r.dstOffset = {info.dst[0], info.dst[1], d3d ? info.dst[2] : 0};
        r.extent = {uint32_t(sw), uint32_t(sh), s3d ? uint32_t(std::max(info.src[5], 1)) : 1u};
        p_vkCmdCopyImage(cb, src->image, sly, dst->image, dly, 1, &r);
    } else if (!compressed(src->format) && !compressed(dst->format) && src->aspect == dst->aspect) {
        VkImageBlit b{};
        b.srcSubresource = ss, b.dstSubresource = ds;
        ds.layerCount = ss.layerCount = std::min(ss.layerCount, ds.layerCount);
        b.srcSubresource.layerCount = b.dstSubresource.layerCount = ss.layerCount;
        b.srcOffsets[0] = {info.src[0], info.src[1], 0};
        b.srcOffsets[1] = {info.src[0] + sw, info.src[1] + sh, 1};
        b.dstOffsets[0] = {info.dst[0], info.dst[1], 0};
        b.dstOffsets[1] = {info.dst[0] + dw, info.dst[1] + dh, 1};
        if (info.flags & 4) std::swap(b.dstOffsets[0].x, b.dstOffsets[1].x);
        if (info.flags & 8) std::swap(b.dstOffsets[0].y, b.dstOffsets[1].y);
        bool linear = (info.flags & 1) && src->aspect == VK_IMAGE_ASPECT_COLOR_BIT;
        p_vkCmdBlitImage(cb, src->image, sly, dst->image, dly, 1, &b, linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    } else {
        static int logged = 0;
        if (logged++ < 5)
            log("nvn: copy %llx -> %llx not replayed (formats %d -> %d, %dx%d -> %dx%d)", (unsigned long long)c.a[0],
                (unsigned long long)c.a[1], int(src->format), int(dst->format), sw, sh, dw, dh);
        return;
    }
    if (same) general_barrier(cb, *dst);
    dst->rendered = true;  // GPU-written from now on
}

NX_HLE("nvnCommandBufferCopyTextureToTexture", CopyTextureToTexture);
NX_HLE("nvnCommandBufferCopyBufferToTexture", CopyBufferToTexture);

}  // namespace nx::nvn
