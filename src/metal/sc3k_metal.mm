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

struct FontSheet {
    uint32_t font_id;
    id<MTLTexture> tex;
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
    id<MTLRenderPipelineState> present, glyph_pso;
    id<MTLSamplerState> nearest, linear;
    id<MTLTexture> src[kRing], ui_mask[kRing];
    id<MTLTexture> decoded, target, presented, fx_out;
    id<MTLBuffer> glyph_buf[kRing];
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
        if (lib && [lib newFunctionWithName:@"sc3k_glyph_fs"]) return lib;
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
    if (!p->present || !p->glyph_pso) return -1;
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
            ok = p->glyph_buf[i] != nil;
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
                                   int h, int pitch, uint8_t key_idx, int is_aa) {
    (void)key_idx, (void)is_aa;
    if (!p || !pixels_8bit || w <= 0 || h <= 0 || w > kMaxDim || h > kMaxDim || pitch < w) return -1;
    @autoreleasepool {
        id<MTLTexture> t = make_texture(p, MTLPixelFormatR8Uint, w, h, MTLTextureUsageShaderRead, p->cpu_storage);
        if (!t) return -1;
        [t replaceRegion:MTLRegionMake2D(0, 0, (NSUInteger)w, (NSUInteger)h)
             mipmapLevel:0
               withBytes:pixels_8bit
             bytesPerRow:(NSUInteger)pitch];
        std::lock_guard<std::mutex> g(p->mx);
        int i = 0;
        while (i < p->nfonts && p->fonts[i].font_id != font_id)
            i++;
        if (i == kMaxFonts) return -1;
        p->fonts[i] = {font_id, t};
        p->nfonts = std::max(p->nfonts, i + 1);
        return 0;
    }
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
    std::vector<id<MTLTexture>> batch_tex;
    std::vector<int> batch_start, batch_count;
    std::vector<uint8_t> ui_mask;
};

/* Snapshots settings and copies the glyph overlay into this slot's buffer, one batch per font sheet. */
static FrameState frame_state(sc3k_metal_presenter_t *p, int dw, int dh) {
    std::lock_guard<std::mutex> g(p->mx);
    FrameState fs;
    fs.mode = p->mode == SC3K_SCALE_METALFX && p->metalfx_ui_nearest ? SC3K_SCALE_NEAREST : p->mode;
    fs.sharpness = p->sharpness;
    fs.vp = layout(fs.mode, p->src_w, p->src_h, dw, dh);
    if (dw == p->draw_w && dh == p->draw_h) p->vp = fs.vp;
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
    int n = 0;
    for (size_t i = 0; i < p->glyphs.size();) {
        size_t j = i;
        while (j < p->glyphs.size() && p->glyphs[j].font_id == p->glyphs[i].font_id)
            j++;
        id<MTLTexture> tex = nil;
        for (int f = 0; f < p->nfonts && !tex; f++)
            if (p->fonts[f].font_id == p->glyphs[i].font_id) tex = p->fonts[f].tex;
        if (tex) {
            memcpy(dst + n, &p->glyphs[i], (j - i) * sizeof *dst);
            fs.batch_tex.push_back(tex);
            fs.batch_start.push_back(n);
            fs.batch_count.push_back((int)(j - i));
            n += (int)(j - i);
        }
        i = j;
    }
    return fs;
}

static void encode_present(sc3k_metal_presenter_t *p, id<MTLCommandBuffer> cb, id<MTLTexture> dst) {
    FrameState fs = frame_state(p, (int)dst.width, (int)dst.height);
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
    if (!fs.batch_tex.empty()) {
        [re setRenderPipelineState:p->glyph_pso];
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
    }
    [re endEncoding];
    if (!p->headless && p->capture_presented) {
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
        id<MTLBuffer> buf = [p->dev newBufferWithLength:need options:MTLResourceStorageModeShared];
        if (!buf) return -1;
        id<MTLCommandBuffer> cb = [p->queue commandBuffer];
        id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
        [be copyFromTexture:t
                         sourceSlice:0
                         sourceLevel:0
                        sourceOrigin:MTLOriginMake(0, 0, 0)
                          sourceSize:MTLSizeMake((NSUInteger)w, (NSUInteger)h, 1)
                            toBuffer:buf
                   destinationOffset:0
              destinationBytesPerRow:(NSUInteger)w * 4u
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
