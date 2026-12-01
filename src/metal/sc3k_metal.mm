#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <MetalFX/MetalFX.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mach-o/dyld.h>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "sc3k_metal.h"
#include "sc3k_shaders_msl.h"

namespace {

constexpr int kMaxDim = 16384;
// These 1024x768 guest-layout anchors scale with the game surface, independent of drawable/Retina size.
constexpr int kMinimapW1024 = 160;
constexpr int kMinimapH768 = 164;
constexpr int kPanelW = 96;
constexpr int kStatusHSmall = 56;
constexpr int kStatusHLarge = 63;
constexpr MTLPixelFormat kTargetFormat = MTLPixelFormatBGRA8Unorm;
constexpr MTLPixelFormat kDecodedFormat = MTLPixelFormatRGBA8Unorm;

constexpr int kRing = 3;
constexpr int kMaxFonts = 16;
constexpr int kAtlasDim = 2048;
constexpr int kAtlasPad = 1;
constexpr int kPhases = 4;

struct DecodeParams {
    uint32_t origin[2];
    uint32_t size[2];
};

/* Layouts mirror sc3k_present_params / sc3k_glyph_params in sc3k_shaders.metal. */
struct alignas(8) PresentParams {
    float src_size[2];
    float dst_size[2];
    float sharpness;
    uint32_t mode;
    uint32_t ui_mask;
    uint32_t pad;
};

struct GlyphParams {
    float dst_size[2];
    float view_origin[2];
    float view_size[2];
    float src_size[2];
    float sharpness;
    float pad;
};

int bytes_per_pixel(sc3k_pixel_fmt_t fmt) {
    switch (fmt) {
    case SC3K_FMT_RGB565:
    case SC3K_FMT_RGB555:
        return 2;
    case SC3K_FMT_INDEX8:
        return 1;
    case SC3K_FMT_XRGB8888:
        return 4;
    }
    return 0;
}

MTLPixelFormat source_format(sc3k_pixel_fmt_t fmt) {
    switch (fmt) {
    case SC3K_FMT_RGB565:
    case SC3K_FMT_RGB555:
        return MTLPixelFormatR16Uint;
    case SC3K_FMT_INDEX8:
        return MTLPixelFormatR8Uint;
    case SC3K_FMT_XRGB8888:
        return MTLPixelFormatBGRA8Unorm;
    }
    return MTLPixelFormatInvalid;
}

struct Viewport {
    int x, y, w, h;
};

Viewport fit(int sw, int sh, int dw, int dh) {
    double s = std::fmin((double)dw / sw, (double)dh / sh);
    int w = std::max(1, (int)std::lround(sw * s));
    int h = std::max(1, (int)std::lround(sh * s));
    w = std::min(w, dw);
    h = std::min(h, dh);
    return {(dw - w) / 2, (dh - h) / 2, w, h};
}

Viewport layout(sc3k_scale_mode_t mode, int sw, int sh, int dw, int dh) {
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return {0, 0, 0, 0};
    if (mode != SC3K_SCALE_INTEGER || dw < sw || dh < sh) return fit(sw, sh, dw, dh);
    int k = std::max(1, std::min(dw / sw, dh / sh));
    return {(dw - sw * k) / 2, (dh - sh * k) / 2, sw * k, sh * k};
}

static_assert(sizeof(sc3k_gpu_glyph_t) == 28, "sc3k_gpu_glyph_t must match the MSL struct");

/* Mirrors sc3k_vglyph_t in sc3k_shaders.metal. */
struct alignas(16) VGlyphInst {
    float dst[4];
    float vis[4];
    int32_t atlas_delta[2];
    int32_t sheet_delta[2];
    uint16_t sheet_rect[4];
    uint32_t fg_rgba;
    uint32_t key;
};
static_assert(sizeof(VGlyphInst) == 64, "VGlyphInst must match the MSL struct");

struct FontSheet {
    uint32_t font_id;
    id<MTLTexture> tex;
    sc3k_vfont_t *vf = nullptr;
};

/* w == 0 caches a glyph that could not be rasterized. */
struct AtlasEntry {
    int x, y, w, h;
};

NSString *exe_dir() {
    char buf[4096];
    uint32_t n = sizeof buf;
    if (_NSGetExecutablePath(buf, &n) != 0) return nil;
    return [[NSString stringWithUTF8String:buf] stringByDeletingLastPathComponent];
}

} // namespace

/* present_mx serialises whole frames (GPU thread vs. readback); mx guards settings, fonts and glyphs, which
 * the main and guest threads change while a frame is encoding. Lock order: present_mx before mx. */
struct sc3k_metal_presenter {
    id<MTLDevice> dev;
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> decode[4];
    id<MTLRenderPipelineState> present, glyph_pso, vglyph_pso, vglyph_erase_pso;
    id<MTLSamplerState> nearest, linear;
    id<MTLTexture> src[kRing], ui_mask[kRing];
    id<MTLTexture> decoded, target, presented, fx_out;
    id<MTLBuffer> glyph_buf[kRing], vglyph_buf[kRing];
    id<MTLFXSpatialScaler> fx;
    dispatch_semaphore_t inflight_sem;
    CAMetalLayer *layer;
    MTLStorageMode cpu_storage;
    sc3k_pixel_fmt_t fmt;
    int headless, has_frame, fx_supported, metalfx_ui_nearest, capture_presented, slot;
    int src_w, src_h, fx_w, fx_h, world_w, world_h;
    uint32_t last_frame_seq, pal_gen, decoded_pal_gen;
    uint32_t pal[256];
    char name[128];

    std::mutex present_mx, mx;
    sc3k_scale_mode_t mode;
    float sharpness;
    int draw_w, draw_h;
    Viewport vp;
    FontSheet fonts[kMaxFonts];
    int nfonts;
    std::vector<sc3k_gpu_glyph_t> glyphs;
    /* Vector glyph atlas, rebuilt on a new output scale or when full; a frame in flight keeps the old texture. */
    int vector_glyphs = 1;
    id<MTLTexture> atlas;
    std::unordered_map<uint32_t, AtlasEntry> atlas_map;
    std::vector<uint8_t> atlas_scratch;
    float atlas_sx = 0.0f, atlas_sy = 0.0f;
    int atlas_x = 0, atlas_y = 0, atlas_row_h = 0;
    bool atlas_full = false;

    ~sc3k_metal_presenter() {
        for (FontSheet &f : fonts)
            sc3k_vfont_destroy(f.vf);
    }
};

static void wait_idle(sc3k_metal_presenter_t *p) {
    for (int i = 0; i < kRing; i++)
        dispatch_semaphore_wait(p->inflight_sem, DISPATCH_TIME_FOREVER);
    for (int i = 0; i < kRing; i++)
        dispatch_semaphore_signal(p->inflight_sem);
}

static void commit(sc3k_metal_presenter_t *p, id<MTLCommandBuffer> cb) {
    dispatch_semaphore_t sem = p->inflight_sem;
    [cb addCompletedHandler:^(id<MTLCommandBuffer>) {
      dispatch_semaphore_signal(sem);
    }];
    [cb commit];
}

static id<MTLLibrary> load_library(id<MTLDevice> dev) {
    NSError *err = nil;
    NSMutableArray<NSString *> *dirs = [NSMutableArray array];
    if (NSString *res = [[NSBundle mainBundle] resourcePath]) [dirs addObject:res];
    if (NSString *dir = exe_dir()) [dirs addObject:dir];
    for (NSString *dir in dirs) {
        NSURL *url = [NSURL fileURLWithPath:[dir stringByAppendingPathComponent:@"sc3k_shaders.metallib"]];
        if (![[NSFileManager defaultManager] fileExistsAtPath:url.path]) continue;
        id<MTLLibrary> lib = [dev newLibraryWithURL:url error:&err];
        if (lib && [lib newFunctionWithName:@"sc3k_vglyph_erase_fs"]) return lib;
        fprintf(stderr, "[metal] %s: %s\n", url.path.UTF8String,
                lib ? "stale (no glyph pipeline)" : err.localizedDescription.UTF8String);
    }
    MTLCompileOptions *opt = [MTLCompileOptions new];
    id<MTLLibrary> lib = [dev newLibraryWithSource:@(k_sc3k_shaders_msl) options:opt error:&err];
    if (!lib) fprintf(stderr, "[metal] shader compile failed: %s\n", err.localizedDescription.UTF8String);
    return lib;
}

static id<MTLRenderPipelineState> render_pso(sc3k_metal_presenter_t *p, id<MTLLibrary> lib, NSString *vs, NSString *fs,
                                             bool blend) {
    MTLRenderPipelineDescriptor *rd = [MTLRenderPipelineDescriptor new];
    rd.vertexFunction = [lib newFunctionWithName:vs];
    rd.fragmentFunction = [lib newFunctionWithName:fs];
    MTLRenderPipelineColorAttachmentDescriptor *ca = rd.colorAttachments[0];
    ca.pixelFormat = kTargetFormat;
    if (blend) {
        ca.blendingEnabled = YES;
        ca.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
        ca.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        ca.sourceAlphaBlendFactor = MTLBlendFactorOne;
        ca.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    }
    NSError *err = nil;
    id<MTLRenderPipelineState> ps = [p->dev newRenderPipelineStateWithDescriptor:rd error:&err];
    if (!ps) fprintf(stderr, "[metal] pipeline %s: %s\n", fs.UTF8String, err.localizedDescription.UTF8String);
    return ps;
}

static int build_pipelines(sc3k_metal_presenter_t *p) {
    id<MTLLibrary> lib = load_library(p->dev);
    if (!lib) return -1;
    static const char *const kernels[4] = {"sc3k_decode_rgb565", "sc3k_decode_rgb555", "sc3k_decode_index8",
                                           "sc3k_decode_xrgb8888"};
    NSError *err = nil;
    for (int i = 0; i < 4; i++) {
        id<MTLFunction> fn = [lib newFunctionWithName:@(kernels[i])];
        p->decode[i] = fn ? [p->dev newComputePipelineStateWithFunction:fn error:&err] : nil;
        if (!p->decode[i]) {
            fprintf(stderr, "[metal] pipeline %s: %s\n", kernels[i], err.localizedDescription.UTF8String);
            return -1;
        }
    }
    p->present = render_pso(p, lib, @"sc3k_present_vs", @"sc3k_present_fs", false);
    p->glyph_pso = render_pso(p, lib, @"sc3k_glyph_vs", @"sc3k_glyph_fs", true);
    p->vglyph_pso = render_pso(p, lib, @"sc3k_vglyph_vs", @"sc3k_vglyph_fs", true);
    p->vglyph_erase_pso = render_pso(p, lib, @"sc3k_vglyph_erase_vs", @"sc3k_vglyph_erase_fs", false);
    if (!p->present || !p->glyph_pso || !p->vglyph_pso || !p->vglyph_erase_pso) return -1;
    MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
    sd.sAddressMode = sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
    sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterNearest;
    p->nearest = [p->dev newSamplerStateWithDescriptor:sd];
    sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear;
    p->linear = [p->dev newSamplerStateWithDescriptor:sd];
    return p->nearest && p->linear ? 0 : -1;
}

sc3k_metal_presenter_t *sc3k_metal_create(void *ca_metal_layer_or_null, int headless, sc3k_scale_mode_t scale_mode) {
    @autoreleasepool {
        auto *p = new sc3k_metal_presenter();
        p->dev = MTLCreateSystemDefaultDevice();
        if (!p->dev) {
            fprintf(stderr, "[metal] no Metal device\n");
            delete p;
            return nullptr;
        }
        p->queue = [p->dev newCommandQueue];
        p->inflight_sem = dispatch_semaphore_create(kRing);
        p->layer = headless ? nil : (__bridge CAMetalLayer *)ca_metal_layer_or_null;
        p->headless = p->layer == nil;
        if (p->layer) p->layer.displaySyncEnabled = YES;
        p->mode = scale_mode;
        const char *metalfx_ui = getenv("SC3K_METALFX_UI");
        p->metalfx_ui_nearest = metalfx_ui && strcmp(metalfx_ui, "nearest") == 0;
        const char *capture_presented = getenv("SC3K_DUMP_PRESENTED");
        p->capture_presented = capture_presented && strcmp(capture_presented, "1") == 0;
        p->sharpness = 0.5f;
        p->cpu_storage = p->dev.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
        snprintf(p->name, sizeof p->name, "%s", p->dev.name.UTF8String);
        p->fx_supported =
            [MTLFXSpatialScalerDescriptor class] != nil && [MTLFXSpatialScalerDescriptor supportsDevice:p->dev];
        bool ok = p->queue && build_pipelines(p) == 0;
        for (int i = 0; ok && i < kRing; i++) {
            p->glyph_buf[i] = [p->dev newBufferWithLength:sizeof(sc3k_gpu_glyph_t) * SC3K_MAX_GPU_GLYPHS
                                                  options:MTLResourceStorageModeShared];
            p->vglyph_buf[i] = [p->dev newBufferWithLength:sizeof(VGlyphInst) * SC3K_MAX_GPU_GLYPHS
                                                   options:MTLResourceStorageModeShared];
            ok = p->glyph_buf[i] != nil && p->vglyph_buf[i] != nil;
        }
        if (!ok) {
            delete p;
            return nullptr;
        }
        if (p->layer) {
            p->layer.device = p->dev;
            p->layer.pixelFormat = kTargetFormat;
            p->layer.framebufferOnly = YES;
            p->layer.maximumDrawableCount = kRing;
            CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            if (cs) {
                p->layer.colorspace = cs;
                CGColorSpaceRelease(cs);
            }
        }
        return p;
    }
}

void sc3k_metal_destroy(sc3k_metal_presenter_t *p) {
    if (!p) return;
    @autoreleasepool {
        {
            std::lock_guard<std::mutex> g(p->present_mx);
            wait_idle(p);
        }
        delete p;
    }
}

static void relayout(sc3k_metal_presenter_t *p) {
    int dw = p->draw_w > 0 ? p->draw_w : p->src_w, dh = p->draw_h > 0 ? p->draw_h : p->src_h;
    p->vp = layout(p->mode, p->src_w, p->src_h, dw, dh);
}

void sc3k_metal_set_scale_mode(sc3k_metal_presenter_t *p, sc3k_scale_mode_t mode) {
    if (!p || (unsigned)mode > SC3K_SCALE_INTEGER) return;
    std::lock_guard<std::mutex> g(p->mx);
    p->mode = mode;
    relayout(p);
}

void sc3k_metal_set_sharpness(sc3k_metal_presenter_t *p, float sharpness) {
    if (!p || std::isnan(sharpness)) return;
    std::lock_guard<std::mutex> g(p->mx);
    p->sharpness = std::clamp(sharpness, 0.0f, 1.0f);
}

/* Main thread only: drawableSize is a CALayer property, so the GPU thread never touches it. */
void sc3k_metal_set_drawable_size(sc3k_metal_presenter_t *p, int width_px, int height_px) {
    if (!p || width_px <= 0 || height_px <= 0 || width_px > kMaxDim || height_px > kMaxDim) return;
    {
        std::lock_guard<std::mutex> g(p->mx);
        p->draw_w = width_px;
        p->draw_h = height_px;
        relayout(p);
    }
    if (p->layer) p->layer.drawableSize = CGSizeMake(width_px, height_px);
}

void sc3k_metal_set_world_view(sc3k_metal_presenter_t *p, int width_px, int height_px) {
    if (!p || width_px <= 0 || height_px <= 0) return;
    std::lock_guard<std::mutex> g(p->mx);
    p->world_w = std::clamp(width_px, 1, kMaxDim);
    p->world_h = std::clamp(height_px, 1, kMaxDim);
}

void sc3k_metal_set_palette(sc3k_metal_presenter_t *p, const uint32_t *xrgb256) {
    if (!p || !xrgb256) return;
    std::lock_guard<std::mutex> g(p->mx);
    if (!memcmp(p->pal, xrgb256, sizeof p->pal)) return;
    memcpy(p->pal, xrgb256, sizeof p->pal);
    p->pal_gen++;
}

void sc3k_metal_get_viewport(sc3k_metal_presenter_t *p, int *vx, int *vy, int *vw, int *vh) {
    Viewport v = {0, 0, 0, 0};
    if (p) {
        std::lock_guard<std::mutex> g(p->mx);
        v = p->vp;
    }
    if (vx) *vx = v.x;
    if (vy) *vy = v.y;
    if (vw) *vw = v.w;
    if (vh) *vh = v.h;
}

static id<MTLTexture> make_texture(sc3k_metal_presenter_t *p, MTLPixelFormat f, int w, int h, MTLTextureUsage usage,
                                   MTLStorageMode storage) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f
                                                                                 width:(NSUInteger)w
                                                                                height:(NSUInteger)h
                                                                             mipmapped:NO];
    d.usage = usage;
    d.storageMode = storage;
    return [p->dev newTextureWithDescriptor:d];
}

static void set_mask_rect(std::vector<uint8_t> *mask, int w, int h, int x0, int y0, int x1, int y1) {
    x0 = std::clamp(x0, 0, w), x1 = std::clamp(x1, 0, w);
    y0 = std::clamp(y0, 0, h), y1 = std::clamp(y1, 0, h);
    for (int y = y0; y < y1; y++)
        memset(mask->data() + (size_t)y * (size_t)w + (size_t)x0, 1, (size_t)(x1 - x0));
}

int sc3k_metal_register_font_sheet(sc3k_metal_presenter_t *p, uint32_t font_id, const uint8_t *pixels_8bit, int w,
                                   int h, int pitch, uint8_t key_idx, int is_aa, const sc3k_glyph_cell_t *cells256) {
    if (!p || !pixels_8bit || w <= 0 || h <= 0 || w > kMaxDim || h > kMaxDim || pitch < w) return -1;
    @autoreleasepool {
        id<MTLTexture> t = make_texture(p, MTLPixelFormatR8Uint, w, h, MTLTextureUsageShaderRead, p->cpu_storage);
        if (!t) return -1;
        [t replaceRegion:MTLRegionMake2D(0, 0, (NSUInteger)w, (NSUInteger)h)
             mipmapLevel:0
               withBytes:pixels_8bit
             bytesPerRow:(NSUInteger)pitch];
        /* Face matching takes milliseconds, so it runs before mx is taken. */
        sc3k_vfont_t *vf = cells256 ? sc3k_vfont_create(pixels_8bit, w, h, pitch, key_idx, is_aa, cells256) : nullptr;
        std::lock_guard<std::mutex> g(p->mx);
        int i = 0;
        while (i < p->nfonts && p->fonts[i].font_id != font_id)
            i++;
        if (i == kMaxFonts) {
            sc3k_vfont_destroy(vf);
            return -1;
        }
        sc3k_vfont_destroy(p->fonts[i].vf);
        p->fonts[i] = {font_id, t, vf};
        p->nfonts = std::max(p->nfonts, i + 1);
        p->atlas_full = true;
        return 0;
    }
}

void sc3k_metal_set_vector_glyphs(sc3k_metal_presenter_t *p, int enabled) {
    if (!p) return;
    std::lock_guard<std::mutex> g(p->mx);
    p->vector_glyphs = enabled != 0;
}

void sc3k_metal_set_glyph_overlay(sc3k_metal_presenter_t *p, const sc3k_gpu_glyph_t *glyphs, int count) {
    if (!p) return;
    count = glyphs ? std::clamp(count, 0, SC3K_MAX_GPU_GLYPHS) : 0;
    std::lock_guard<std::mutex> g(p->mx);
    p->glyphs.assign(glyphs, glyphs + count);
    std::stable_sort(p->glyphs.begin(), p->glyphs.end(),
                     [](const sc3k_gpu_glyph_t &a, const sc3k_gpu_glyph_t &b) { return a.font_id < b.font_id; });
}

static int ensure_source(sc3k_metal_presenter_t *p, int w, int h, sc3k_pixel_fmt_t fmt) {
    if (p->decoded && p->src_w == w && p->src_h == h && p->fmt == fmt) return 0;
    wait_idle(p);
    bool ok = true;
    for (int i = 0; i < kRing; i++) {
        p->src[i] = make_texture(p, source_format(fmt), w, h, MTLTextureUsageShaderRead, p->cpu_storage);
        p->ui_mask[i] = make_texture(p, MTLPixelFormatR8Uint, w, h, MTLTextureUsageShaderRead, p->cpu_storage);
        ok = ok && p->src[i] && p->ui_mask[i];
    }
    p->decoded = make_texture(p, kDecodedFormat, w, h, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite,
                              MTLStorageModePrivate);
    {
        std::lock_guard<std::mutex> g(p->mx);
        p->src_w = w, p->src_h = h;
        relayout(p);
    }
    p->fmt = fmt;
    p->has_frame = 0;
    p->fx = nil;
    return ok && p->decoded ? 0 : -1;
}

static int ensure_target(sc3k_metal_presenter_t *p, int w, int h) {
    if (p->target && (int)p->target.width == w && (int)p->target.height == h) return 0;
    wait_idle(p);
    p->target = make_texture(p, kTargetFormat, w, h, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead,
                             MTLStorageModePrivate);
    return p->target ? 0 : -1;
}

/* Returns the texture the present pass should sample: MetalFX output when it upscales, else the decoded frame. */
static id<MTLTexture> encode_metalfx(sc3k_metal_presenter_t *p, id<MTLCommandBuffer> cb, sc3k_scale_mode_t mode,
                                     const Viewport &vp) {
    if (mode != SC3K_SCALE_METALFX || !p->fx_supported || vp.w <= p->src_w || vp.h <= p->src_h) return nil;
    if (!p->fx || p->fx_w != vp.w || p->fx_h != vp.h) {
        MTLFXSpatialScalerDescriptor *d = [MTLFXSpatialScalerDescriptor new];
        d.inputWidth = (NSUInteger)p->src_w;
        d.inputHeight = (NSUInteger)p->src_h;
        d.outputWidth = (NSUInteger)vp.w;
        d.outputHeight = (NSUInteger)vp.h;
        d.colorTextureFormat = kDecodedFormat;
        d.outputTextureFormat = kDecodedFormat;
        d.colorProcessingMode = MTLFXSpatialScalerColorProcessingModePerceptual;
        p->fx = [d newSpatialScalerWithDevice:p->dev];
        if (!p->fx) return nil;
        p->fx_out = make_texture(p, kDecodedFormat, vp.w, vp.h, p->fx.outputTextureUsage | MTLTextureUsageShaderRead,
                                 MTLStorageModePrivate);
        p->fx_w = vp.w, p->fx_h = vp.h;
    }
    p->fx.colorTexture = p->decoded;
    p->fx.outputTexture = p->fx_out;
    p->fx.inputContentWidth = (NSUInteger)p->src_w;
    p->fx.inputContentHeight = (NSUInteger)p->src_h;
    [p->fx encodeToCommandBuffer:cb];
    return p->fx_out;
}

static void encode_decode(sc3k_metal_presenter_t *p, id<MTLCommandBuffer> cb, const uint32_t *pal, int x, int y, int w,
                          int h) {
    id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
    id<MTLComputePipelineState> ps = p->decode[p->fmt];
    DecodeParams prm = {{(uint32_t)x, (uint32_t)y}, {(uint32_t)w, (uint32_t)h}};
    [ce setComputePipelineState:ps];
    [ce setTexture:p->src[p->slot] atIndex:0];
    [ce setTexture:p->decoded atIndex:1];
    [ce setBytes:&prm length:sizeof prm atIndex:0];
    if (p->fmt == SC3K_FMT_INDEX8) [ce setBytes:pal length:256 * sizeof *pal atIndex:1];
    NSUInteger tw = ps.threadExecutionWidth, th = std::max<NSUInteger>(1, ps.maxTotalThreadsPerThreadgroup / tw);
    [ce dispatchThreads:MTLSizeMake((NSUInteger)w, (NSUInteger)h, 1) threadsPerThreadgroup:MTLSizeMake(tw, th, 1)];
    [ce endEncoding];
}

struct FrameState {
    sc3k_scale_mode_t mode;
    float sharpness;
    Viewport vp;
    std::vector<id<MTLTexture>> batch_tex, vbatch_tex;
    std::vector<int> batch_start, batch_count, vbatch_start, vbatch_count;
    int vcount = 0;
    id<MTLTexture> atlas;
    std::vector<uint8_t> ui_mask;
};

/* A fresh texture rather than a cleared one: frames still in flight keep sampling the old atlas. */
static void reset_atlas(sc3k_metal_presenter_t *p, float sx, float sy) {
    p->atlas = make_texture(p, MTLPixelFormatR8Unorm, kAtlasDim, kAtlasDim, MTLTextureUsageShaderRead, p->cpu_storage);
    p->atlas_map.clear();
    p->atlas_sx = sx, p->atlas_sy = sy;
    p->atlas_x = p->atlas_y = p->atlas_row_h = 0;
    p->atlas_full = false;
}

/* Shelf-packs ch's coverage at the current output scale on first use. nullptr means the atlas filled up this frame:
 * the glyph stays a bitmap and the next frame starts a fresh atlas. */
static const AtlasEntry *atlas_entry(sc3k_metal_presenter_t *p, int slot, int ch, int phase) {
    const uint32_t key = (uint32_t)slot << 16 | (uint32_t)ch << 8 | (uint32_t)phase;
    auto it = p->atlas_map.find(key);
    if (it != p->atlas_map.end()) return &it->second;
    const sc3k_vfont_t *vf = p->fonts[slot].vf;
    int w = 0, h = 0;
    sc3k_vfont_entry_size(vf, ch, p->atlas_sx, p->atlas_sy, kAtlasPad, &w, &h);
    if (w <= 0 || h <= 0 || w > kAtlasDim || h > kAtlasDim) return &(p->atlas_map[key] = {0, 0, 0, 0});
    if (p->atlas_x + w > kAtlasDim) p->atlas_x = 0, p->atlas_y += p->atlas_row_h, p->atlas_row_h = 0;
    if (p->atlas_y + h > kAtlasDim) {
        p->atlas_full = true;
        return nullptr;
    }
    p->atlas_scratch.resize((size_t)w * (size_t)h);
    if (sc3k_vfont_raster(vf, ch, p->atlas_sx, p->atlas_sy, (float)phase / kPhases, kAtlasPad, p->atlas_scratch.data(),
                          w, h) != 0)
        return &(p->atlas_map[key] = {0, 0, 0, 0});
    [p->atlas
        replaceRegion:MTLRegionMake2D((NSUInteger)p->atlas_x, (NSUInteger)p->atlas_y, (NSUInteger)w, (NSUInteger)h)
          mipmapLevel:0
            withBytes:p->atlas_scratch.data()
          bytesPerRow:(NSUInteger)w];
    const AtlasEntry e = {p->atlas_x, p->atlas_y, w, h};
    p->atlas_x += w, p->atlas_row_h = std::max(p->atlas_row_h, h);
    return &(p->atlas_map[key] = e);
}

/* Places ch's whole cell at the drawable position the game's cell maps to (origin snapped to a whole row and a
 * quarter column) and keeps only the record's visible part, widened by the AA pad on sides the cell is not clipped. */
static bool vector_instance(sc3k_metal_presenter_t *p, int slot, const sc3k_gpu_glyph_t &g, const Viewport &vp,
                            VGlyphInst *out) {
    const sc3k_vfont_t *vf = p->fonts[slot].vf;
    const int ch = g.flags & 0xFF;
    if (!(g.flags & SC3K_GLYPH_HAS_CHAR) || !sc3k_vfont_has(vf, ch) || !g.src_w || !g.src_h) return false;
    const sc3k_glyph_cell_t *c = sc3k_vfont_cell(vf, ch);
    const int ax = g.atlas_x, ay = g.atlas_y, ar = ax + g.atlas_w, ab = ay + g.atlas_h;
    if (ax < c->l || ay < c->t || ar > c->r || ab > c->b) return false;
    if (!p->atlas || p->atlas_full) return false;
    const float sx = p->atlas_sx, sy = p->atlas_sy;
    const float ox = (float)vp.x + (float)(g.src_x - (ax - c->l)) * sx;
    int ix = (int)std::floor(ox), phase = (int)std::lround((ox - (float)ix) * kPhases);
    if (phase == kPhases) ix++, phase = 0;
    const int oy = (int)std::lround((float)vp.y + (float)(g.src_y - (ay - c->t)) * sy);
    const AtlasEntry *e = atlas_entry(p, slot, ch, phase);
    if (!e || !e->w) return false;
    const float ex0 = (float)(ix - kAtlasPad), ey0 = (float)(oy - kAtlasPad);
    const float vis[4] = {(float)vp.x + (float)g.src_x * sx, (float)vp.y + (float)g.src_y * sy,
                          (float)vp.x + (float)(g.src_x + g.src_w) * sx, (float)vp.y + (float)(g.src_y + g.src_h) * sy};
    const float pad = (float)kAtlasPad;
    memcpy(out->vis, vis, sizeof vis);
    out->dst[0] = std::max(ex0, vis[0] - (ax == c->l ? pad : 0.0f));
    out->dst[1] = std::max(ey0, vis[1] - (ay == c->t ? pad : 0.0f));
    out->dst[2] = std::min(ex0 + (float)e->w, vis[2] + (ar == c->r ? pad : 0.0f));
    out->dst[3] = std::min(ey0 + (float)e->h, vis[3] + (ab == c->b ? pad : 0.0f));
    out->atlas_delta[0] = e->x - (ix - kAtlasPad), out->atlas_delta[1] = e->y - (oy - kAtlasPad);
    out->sheet_delta[0] = ax - g.src_x, out->sheet_delta[1] = ay - g.src_y;
    out->sheet_rect[0] = (uint16_t)ax, out->sheet_rect[1] = (uint16_t)ay;
    out->sheet_rect[2] = (uint16_t)ar, out->sheet_rect[3] = (uint16_t)ab;
    out->fg_rgba = g.fg_rgba, out->key = g.key_idx;
    return true;
}

/* Snapshots settings and copies the glyph overlay into this slot's buffer, one batch per font sheet. A capture
 * passes the viewport it sized its target from, so rounding can never lay the picture out a pixel differently. */
static FrameState frame_state(sc3k_metal_presenter_t *p, int dw, int dh, const Viewport *exact) {
    std::lock_guard<std::mutex> g(p->mx);
    FrameState fs;
    fs.mode = p->mode == SC3K_SCALE_METALFX && p->metalfx_ui_nearest ? SC3K_SCALE_NEAREST : p->mode;
    fs.sharpness = p->sharpness;
    fs.vp = exact ? *exact : layout(fs.mode, p->src_w, p->src_h, dw, dh);
    if (!exact && dw == p->draw_w && dh == p->draw_h) p->vp = fs.vp;
    if (fs.mode == SC3K_SCALE_METALFX) {
        fs.ui_mask.assign((size_t)p->src_w * (size_t)p->src_h, 0);
        const int status_h = p->src_w > 800 ? kStatusHLarge : kStatusHSmall;
        const int world_w = p->world_w > 0 ? std::min(p->world_w, p->src_w) : std::max(1, p->src_w - kPanelW);
        const int world_h =
            p->world_h > 0 ? std::min(p->world_h, p->src_h - status_h) : std::max(1, p->src_h - status_h);
        const int minimap_x = std::max(0, p->src_w - p->src_w * kMinimapW1024 / 1024);
        const int minimap_y = std::max(0, p->src_h - p->src_h * kMinimapH768 / 768);
        set_mask_rect(&fs.ui_mask, p->src_w, p->src_h, world_w, 0, p->src_w, p->src_h);
        set_mask_rect(&fs.ui_mask, p->src_w, p->src_h, 0, world_h, p->src_w, p->src_h);
        set_mask_rect(&fs.ui_mask, p->src_w, p->src_h, minimap_x, minimap_y, p->src_w, p->src_h);
        for (const sc3k_gpu_glyph_t &glyph : p->glyphs)
            set_mask_rect(&fs.ui_mask, p->src_w, p->src_h, (int)glyph.src_x - 1, (int)glyph.src_y - 1,
                          (int)glyph.src_x + glyph.src_w + 1, (int)glyph.src_y + glyph.src_h + 1);
    }
    auto *dst = (sc3k_gpu_glyph_t *)p->glyph_buf[p->slot].contents;
    auto *vdst = (VGlyphInst *)p->vglyph_buf[p->slot].contents;
    int n = 0;
    const float sx = (float)fs.vp.w / (float)std::max(p->src_w, 1), sy = (float)fs.vp.h / (float)std::max(p->src_h, 1);
    /* At 1:1 the game's bitmap glyphs are already pixel-exact. */
    const bool unit = std::fabs(sx - 1.0f) < 0.01f && std::fabs(sy - 1.0f) < 0.01f;
    const bool vector = p->vector_glyphs && fs.vp.w > 0 && fs.vp.h > 0 && !unit && !p->glyphs.empty();
    if (vector) {
        if (sx != p->atlas_sx || sy != p->atlas_sy || p->atlas_full || !p->atlas) reset_atlas(p, sx, sy);
    }
    for (size_t i = 0; i < p->glyphs.size();) {
        size_t j = i;
        while (j < p->glyphs.size() && p->glyphs[j].font_id == p->glyphs[i].font_id)
            j++;
        int slot = -1;
        for (int f = 0; f < p->nfonts && slot < 0; f++)
            if (p->fonts[f].font_id == p->glyphs[i].font_id && p->fonts[f].tex) slot = f;
        if (slot >= 0) {
            const int n0 = n, v0 = fs.vcount;
            for (size_t k = i; k < j; k++) {
                if (vector && p->fonts[slot].vf && vector_instance(p, slot, p->glyphs[k], fs.vp, vdst + fs.vcount))
                    fs.vcount++;
                else
                    dst[n++] = p->glyphs[k];
            }
            if (n > n0) {
                fs.batch_tex.push_back(p->fonts[slot].tex);
                fs.batch_start.push_back(n0);
                fs.batch_count.push_back(n - n0);
            }
            if (fs.vcount > v0) {
                fs.vbatch_tex.push_back(p->fonts[slot].tex);
                fs.vbatch_start.push_back(v0);
                fs.vbatch_count.push_back(fs.vcount - v0);
            }
        }
        i = j;
    }
    fs.atlas = p->atlas;
    return fs;
}

static void encode_present(sc3k_metal_presenter_t *p, id<MTLCommandBuffer> cb, id<MTLTexture> dst,
                           const Viewport *exact = nullptr) {
    FrameState fs = frame_state(p, (int)dst.width, (int)dst.height, exact);
    if (!fs.ui_mask.empty())
        [p->ui_mask[p->slot] replaceRegion:MTLRegionMake2D(0, 0, (NSUInteger)p->src_w, (NSUInteger)p->src_h)
                               mipmapLevel:0
                                 withBytes:fs.ui_mask.data()
                               bytesPerRow:(NSUInteger)p->src_w];
    const Viewport &vp = fs.vp;
    id<MTLTexture> scaled = encode_metalfx(p, cb, fs.mode, vp);
    id<MTLTexture> tex = scaled ? scaled : p->decoded;
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = dst;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    id<MTLRenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:rp];
    [re setRenderPipelineState:p->present];
    [re setViewport:(MTLViewport){(double)vp.x, (double)vp.y, (double)vp.w, (double)vp.h, 0.0, 1.0}];
    PresentParams prm = {{(float)tex.width, (float)tex.height},
                         {(float)vp.w, (float)vp.h},
                         fs.sharpness,
                         (uint32_t)fs.mode,
                         scaled ? 1u : 0u,
                         0u};
    [re setFragmentBytes:&prm length:sizeof prm atIndex:0];
    [re setFragmentTexture:tex atIndex:0];
    [re setFragmentTexture:p->ui_mask[p->slot] atIndex:2];
    [re setFragmentTexture:p->decoded atIndex:3];
    [re setFragmentSamplerState:p->nearest atIndex:0];
    [re setFragmentSamplerState:p->linear atIndex:1];
    [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    if (!fs.batch_tex.empty() || fs.vcount) {
        if (vp.x || vp.y || vp.w != (int)dst.width || vp.h != (int)dst.height)
            [re setViewport:(MTLViewport){0.0, 0.0, (double)dst.width, (double)dst.height, 0.0, 1.0}];
        GlyphParams gp = {{(float)dst.width, (float)dst.height},
                          {(float)vp.x, (float)vp.y},
                          {(float)vp.w, (float)vp.h},
                          {(float)p->src_w, (float)p->src_h},
                          fs.sharpness,
                          0.0f};
        [re setVertexBytes:&gp length:sizeof gp atIndex:1];
        [re setFragmentBytes:&gp length:sizeof gp atIndex:1];
        /* Erase the game's bitmap ink under vector glyphs first, so neither the scaled bitmap nor a neighbouring
         * fallback glyph drawn next is overwritten by it. */
        if (fs.vcount) {
            [re setRenderPipelineState:p->vglyph_erase_pso];
            [re setFragmentTexture:p->decoded atIndex:1];
            for (size_t b = 0; b < fs.vbatch_tex.size(); b++) {
                const NSUInteger off = (NSUInteger)fs.vbatch_start[b] * sizeof(VGlyphInst);
                [re setVertexBuffer:p->vglyph_buf[p->slot] offset:off atIndex:0];
                [re setFragmentBuffer:p->vglyph_buf[p->slot] offset:off atIndex:0];
                [re setFragmentTexture:fs.vbatch_tex[b] atIndex:0];
                [re drawPrimitives:MTLPrimitiveTypeTriangle
                       vertexStart:0
                       vertexCount:6
                     instanceCount:(NSUInteger)fs.vbatch_count[b]];
            }
        }
        if (!fs.batch_tex.empty()) [re setRenderPipelineState:p->glyph_pso];
        for (size_t b = 0; b < fs.batch_tex.size(); b++) {
            [re setVertexBuffer:p->glyph_buf[p->slot]
                         offset:(NSUInteger)fs.batch_start[b] * sizeof(sc3k_gpu_glyph_t)
                        atIndex:0];
            [re setFragmentTexture:fs.batch_tex[b] atIndex:0];
            [re drawPrimitives:MTLPrimitiveTypeTriangle
                   vertexStart:0
                   vertexCount:6
                 instanceCount:(NSUInteger)fs.batch_count[b]];
        }
        if (fs.vcount) {
            [re setRenderPipelineState:p->vglyph_pso];
            /* The validation layer rejects re-binding the buffer and offset the erase pass left bound. */
            const bool erase_at_zero = fs.vbatch_start.back() == 0;
            if (!erase_at_zero || !fs.batch_tex.empty()) [re setVertexBuffer:p->vglyph_buf[p->slot] offset:0 atIndex:0];
            if (!erase_at_zero) [re setFragmentBuffer:p->vglyph_buf[p->slot] offset:0 atIndex:0];
            [re setFragmentTexture:fs.atlas atIndex:0];
            [re drawPrimitives:MTLPrimitiveTypeTriangle
                   vertexStart:0
                   vertexCount:6
                 instanceCount:(NSUInteger)fs.vcount];
        }
    }
    [re endEncoding];
    if (!p->headless && p->capture_presented && !exact) {
        if (!p->presented || p->presented.width != dst.width || p->presented.height != dst.height) {
            MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kTargetFormat
                                                                                         width:dst.width
                                                                                        height:dst.height
                                                                                     mipmapped:NO];
            d.storageMode = MTLStorageModeShared;
            d.usage = MTLTextureUsageUnknown;
            p->presented = [p->dev newTextureWithDescriptor:d];
        }
        if (p->presented) {
            id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
            [be copyFromTexture:dst
                      sourceSlice:0
                      sourceLevel:0
                     sourceOrigin:MTLOriginMake(0, 0, 0)
                       sourceSize:MTLSizeMake(dst.width, dst.height, 1)
                        toTexture:p->presented
                 destinationSlice:0
                 destinationLevel:0
                destinationOrigin:MTLOriginMake(0, 0, 0)];
            [be endEncoding];
        }
    }
}

/* Each ring slot has its own source texture, so the CPU never overwrites rows a queued frame still reads. Only
 * the rows decoded this frame go into src[slot]; the persistent decoded texture accumulates them in queue order. */
int sc3k_metal_upload_and_present(sc3k_metal_presenter_t *p, const void *pixels, int width, int height, int pitch_bytes,
                                  sc3k_pixel_fmt_t fmt, uint32_t frame_seq, int dirty_x, int dirty_y, int dirty_w,
                                  int dirty_h) {
    int bpp = p ? bytes_per_pixel(fmt) : 0;
    if (!bpp || !pixels || width <= 0 || height <= 0 || width > kMaxDim || height > kMaxDim ||
        pitch_bytes < width * bpp)
        return -1;
    @autoreleasepool {
        std::lock_guard<std::mutex> frame(p->present_mx);
        if (ensure_source(p, width, height, fmt) != 0) return -1;
        int dw, dh;
        uint32_t pal[256];
        uint32_t pal_gen;
        {
            std::lock_guard<std::mutex> g(p->mx);
            dw = p->draw_w > 0 ? p->draw_w : width;
            dh = p->draw_h > 0 ? p->draw_h : height;
            memcpy(pal, p->pal, sizeof pal);
            pal_gen = p->pal_gen;
        }
        int x0 = 0, y0 = 0, x1 = width, y1 = height;
        bool decode = !p->has_frame || frame_seq != p->last_frame_seq;
        if (decode && p->has_frame && dirty_w > 0 && dirty_h > 0) {
            x0 = std::max(0, dirty_x), y0 = std::max(0, dirty_y);
            x1 = std::min(width, dirty_x + dirty_w), y1 = std::min(height, dirty_y + dirty_h);
            decode = x0 < x1 && y0 < y1;
        }
        p->has_frame = 1;
        p->last_frame_seq = frame_seq;
        if (fmt == SC3K_FMT_INDEX8 && p->decoded_pal_gen != pal_gen) {
            p->decoded_pal_gen = pal_gen;
            decode = true;
            x0 = 0, y0 = 0, x1 = width, y1 = height;
        }

        if (!p->layer && ensure_target(p, dw, dh) != 0) return 1;
        dispatch_semaphore_wait(p->inflight_sem, DISPATCH_TIME_FOREVER);
        p->slot = (p->slot + 1) % kRing;
        if (decode) {
            const uint8_t *row = (const uint8_t *)pixels + (size_t)y0 * (size_t)pitch_bytes + (size_t)x0 * (size_t)bpp;
            [p->src[p->slot] replaceRegion:MTLRegionMake2D((NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0),
                                                           (NSUInteger)(y1 - y0))
                               mipmapLevel:0
                                 withBytes:row
                               bytesPerRow:(NSUInteger)pitch_bytes];
        }
        id<MTLCommandBuffer> cb = [p->queue commandBuffer];
        if (decode) encode_decode(p, cb, pal, x0, y0, x1 - x0, y1 - y0);
        id<CAMetalDrawable> drawable = p->layer ? [p->layer nextDrawable] : nil;
        id<MTLTexture> dst = p->layer ? drawable.texture : p->target;
        if (dst) encode_present(p, cb, dst);
        if (drawable) [cb presentDrawable:drawable];
        commit(p, cb);
        return dst ? 0 : 1;
    }
}

/* Copies a BGRA8 or RGBA8 texture out as RGBA. Call with present_mx held and the queue idle. */
static int read_texture(sc3k_metal_presenter_t *p, id<MTLTexture> t, uint8_t *out_rgba) {
    const NSUInteger w = t.width, h = t.height, need = w * h * 4u;
    id<MTLBuffer> buf = [p->dev newBufferWithLength:need options:MTLResourceStorageModeShared];
    if (!buf) return -1;
    id<MTLCommandBuffer> cb = [p->queue commandBuffer];
    id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
    [be copyFromTexture:t
                     sourceSlice:0
                     sourceLevel:0
                    sourceOrigin:MTLOriginMake(0, 0, 0)
                      sourceSize:MTLSizeMake(w, h, 1)
                        toBuffer:buf
               destinationOffset:0
          destinationBytesPerRow:w * 4u
        destinationBytesPerImage:need];
    [be endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    const uint8_t *s = (const uint8_t *)buf.contents;
    bool bgra = t.pixelFormat == MTLPixelFormatBGRA8Unorm;
    for (size_t i = 0; i < need; i += 4) {
        out_rgba[i + 0] = s[i + (bgra ? 2 : 0)];
        out_rgba[i + 1] = s[i + 1];
        out_rgba[i + 2] = s[i + (bgra ? 0 : 2)];
        out_rgba[i + 3] = s[i + 3];
    }
    return 0;
}

int sc3k_metal_readback_rgba8(sc3k_metal_presenter_t *p, uint8_t *out_rgba, int max_bytes, int *out_w, int *out_h) {
    if (!p) return -1;
    @autoreleasepool {
        std::lock_guard<std::mutex> frame(p->present_mx);
        wait_idle(p);
        id<MTLTexture> t =
            p->headless ? p->target
                        : (p->capture_presented && p->presented ? p->presented : (p->has_frame ? p->decoded : nil));
        if (!t) return -1;
        int w = (int)t.width, h = (int)t.height;
        if (out_w) *out_w = w;
        if (out_h) *out_h = h;
        if (!out_rgba) return 0;
        size_t need = (size_t)w * (size_t)h * 4u;
        if (max_bytes < 0 || (size_t)max_bytes < need) return -1;
        return read_texture(p, t, out_rgba);
    }
}

/* The frame is drawn again, off screen, exactly as the window shows it: no drawable is read (a CAMetalLayer's
 * are framebuffer-only) and nothing is presented, so the game's pacing never sees it. */
uint8_t *sc3k_metal_capture_rgba8(sc3k_metal_presenter_t *p, int *out_w, int *out_h) {
    if (!p || !out_w || !out_h) return nullptr;
    @autoreleasepool {
        std::lock_guard<std::mutex> frame(p->present_mx);
        wait_idle(p);
        if (!p->has_frame || !p->decoded) return nullptr;
        Viewport vp;
        {
            std::lock_guard<std::mutex> g(p->mx);
            vp = layout(p->mode, p->src_w, p->src_h, p->draw_w > 0 ? p->draw_w : p->src_w,
                        p->draw_h > 0 ? p->draw_h : p->src_h);
        }
        if (vp.w <= 0 || vp.h <= 0) return nullptr;
        id<MTLTexture> shot =
            make_texture(p, kTargetFormat, vp.w, vp.h, MTLTextureUsageRenderTarget, MTLStorageModePrivate);
        auto *rgba = shot ? (uint8_t *)malloc((size_t)vp.w * (size_t)vp.h * 4u) : nullptr;
        if (!rgba) return nullptr;
        id<MTLCommandBuffer> cb = [p->queue commandBuffer];
        const Viewport whole = {0, 0, vp.w, vp.h};
        encode_present(p, cb, shot, &whole);
        [cb commit];
        if (read_texture(p, shot, rgba) != 0) {
            free(rgba);
            return nullptr;
        }
        *out_w = vp.w, *out_h = vp.h;
        return rgba;
    }
}

int sc3k_metal_dump_ppm(sc3k_metal_presenter_t *p, const char *path) {
    int w = 0, h = 0;
    if (!path || sc3k_metal_readback_rgba8(p, nullptr, 0, &w, &h) != 0) return -1;
    std::vector<uint8_t> rgba((size_t)w * (size_t)h * 4u);
    if (sc3k_metal_readback_rgba8(p, rgba.data(), (int)rgba.size(), &w, &h) != 0) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    std::vector<uint8_t> rgb((size_t)w * (size_t)h * 3u);
    for (size_t i = 0, j = 0; i < rgba.size(); i += 4, j += 3)
        memcpy(&rgb[j], &rgba[i], 3);
    int ok = fprintf(f, "P6\n%d %d\n255\n", w, h) > 0 && fwrite(rgb.data(), 1, rgb.size(), f) == rgb.size();
    return fclose(f) == 0 && ok ? 0 : -1;
}

const char *sc3k_metal_device_name(sc3k_metal_presenter_t *p) {
    return p ? p->name : "";
}

int sc3k_metal_has_metalfx(sc3k_metal_presenter_t *p) {
    return p ? p->fx_supported : 0;
}
