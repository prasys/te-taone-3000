#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <MetalFX/MetalFX.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mach-o/dyld.h>
#include <vector>

#include "sc3k_metal.h"
#include "sc3k_shaders_msl.h"

namespace {

constexpr int kMaxDim = 16384;
constexpr MTLPixelFormat kTargetFormat = MTLPixelFormatBGRA8Unorm;
constexpr MTLPixelFormat kDecodedFormat = MTLPixelFormatRGBA8Unorm;

struct DecodeParams {
    uint32_t origin[2];
    uint32_t size[2];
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

NSString *exe_dir() {
    char buf[4096];
    uint32_t n = sizeof buf;
    if (_NSGetExecutablePath(buf, &n) != 0) return nil;
    return [[NSString stringWithUTF8String:buf] stringByDeletingLastPathComponent];
}

} // namespace

struct sc3k_metal_presenter {
    id<MTLDevice> dev;
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> decode[4];
    id<MTLRenderPipelineState> present;
    id<MTLSamplerState> nearest, linear;
    id<MTLBuffer> palette;
    id<MTLTexture> src, decoded, target, fx_out;
    id<MTLFXSpatialScaler> fx;
    id<MTLCommandBuffer> inflight;
    CAMetalLayer *layer;
    MTLStorageMode cpu_storage;
    sc3k_scale_mode_t mode;
    sc3k_pixel_fmt_t fmt;
    int headless, has_frame, fx_supported;
    int draw_w, draw_h, src_w, src_h, fx_w, fx_h;
    uint32_t last_frame_seq, pal_gen, decoded_pal_gen;
    uint32_t pal[256];
    char name[128];
};

static void wait_idle(sc3k_metal_presenter_t *p) {
    if (p->inflight) [p->inflight waitUntilCompleted];
    p->inflight = nil;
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
        if (lib) return lib;
        fprintf(stderr, "[metal] %s: %s\n", url.path.UTF8String, err.localizedDescription.UTF8String);
    }
    MTLCompileOptions *opt = [MTLCompileOptions new];
    id<MTLLibrary> lib = [dev newLibraryWithSource:@(k_sc3k_shaders_msl) options:opt error:&err];
    if (!lib) fprintf(stderr, "[metal] shader compile failed: %s\n", err.localizedDescription.UTF8String);
    return lib;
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
    MTLRenderPipelineDescriptor *rd = [MTLRenderPipelineDescriptor new];
    rd.vertexFunction = [lib newFunctionWithName:@"sc3k_present_vs"];
    rd.fragmentFunction = [lib newFunctionWithName:@"sc3k_present_fs"];
    rd.colorAttachments[0].pixelFormat = kTargetFormat;
    p->present = [p->dev newRenderPipelineStateWithDescriptor:rd error:&err];
    if (!p->present) {
        fprintf(stderr, "[metal] present pipeline: %s\n", err.localizedDescription.UTF8String);
        return -1;
    }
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
        p->layer = headless ? nil : (__bridge CAMetalLayer *)ca_metal_layer_or_null;
        p->headless = p->layer == nil;
        p->mode = scale_mode;
        p->cpu_storage = p->dev.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
        p->palette = [p->dev newBufferWithLength:sizeof p->pal options:MTLResourceStorageModeShared];
        snprintf(p->name, sizeof p->name, "%s", p->dev.name.UTF8String);
        p->fx_supported =
            [MTLFXSpatialScalerDescriptor class] != nil && [MTLFXSpatialScalerDescriptor supportsDevice:p->dev];
        if (!p->queue || !p->palette || build_pipelines(p) != 0) {
            delete p;
            return nullptr;
        }
        memset(p->palette.contents, 0, sizeof p->pal);
        if (p->layer) {
            p->layer.device = p->dev;
            p->layer.pixelFormat = kTargetFormat;
            p->layer.framebufferOnly = YES;
        }
        return p;
    }
}

void sc3k_metal_destroy(sc3k_metal_presenter_t *p) {
    if (!p) return;
    @autoreleasepool {
        wait_idle(p);
        delete p;
    }
}

void sc3k_metal_set_scale_mode(sc3k_metal_presenter_t *p, sc3k_scale_mode_t mode) {
    if (p) p->mode = mode;
}

void sc3k_metal_set_drawable_size(sc3k_metal_presenter_t *p, int width_px, int height_px) {
    if (!p || width_px <= 0 || height_px <= 0 || width_px > kMaxDim || height_px > kMaxDim) return;
    p->draw_w = width_px;
    p->draw_h = height_px;
    if (p->layer) p->layer.drawableSize = CGSizeMake(width_px, height_px);
}

void sc3k_metal_set_palette(sc3k_metal_presenter_t *p, const uint32_t *xrgb256) {
    if (!p || !xrgb256 || !memcmp(p->pal, xrgb256, sizeof p->pal)) return;
    memcpy(p->pal, xrgb256, sizeof p->pal);
    p->pal_gen++;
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

static int ensure_source(sc3k_metal_presenter_t *p, int w, int h, sc3k_pixel_fmt_t fmt) {
    if (p->src && p->src_w == w && p->src_h == h && p->fmt == fmt) return 0;
    wait_idle(p);
    p->src = make_texture(p, source_format(fmt), w, h, MTLTextureUsageShaderRead, p->cpu_storage);
    p->decoded = make_texture(p, kDecodedFormat, w, h, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite,
                              MTLStorageModePrivate);
    p->src_w = w, p->src_h = h, p->fmt = fmt;
    p->has_frame = 0;
    p->fx = nil;
    return p->src && p->decoded ? 0 : -1;
}

static int ensure_target(sc3k_metal_presenter_t *p, int w, int h) {
    if (p->target && (int)p->target.width == w && (int)p->target.height == h) return 0;
    p->target = make_texture(p, kTargetFormat, w, h, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead,
                             MTLStorageModePrivate);
    return p->target ? 0 : -1;
}

/* Returns the texture the present pass should sample: MetalFX output when it upscales, else the decoded frame. */
static id<MTLTexture> encode_metalfx(sc3k_metal_presenter_t *p, id<MTLCommandBuffer> cb, const Viewport &vp) {
    if (p->mode != SC3K_SCALE_METALFX || !p->fx_supported || vp.w <= p->src_w || vp.h <= p->src_h) return nil;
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

static void encode_decode(sc3k_metal_presenter_t *p, id<MTLCommandBuffer> cb, int x, int y, int w, int h) {
    id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
    id<MTLComputePipelineState> ps = p->decode[p->fmt];
    DecodeParams prm = {{(uint32_t)x, (uint32_t)y}, {(uint32_t)w, (uint32_t)h}};
    [ce setComputePipelineState:ps];
    [ce setTexture:p->src atIndex:0];
    [ce setTexture:p->decoded atIndex:1];
    [ce setBytes:&prm length:sizeof prm atIndex:0];
    if (p->fmt == SC3K_FMT_INDEX8) [ce setBuffer:p->palette offset:0 atIndex:1];
    NSUInteger tw = ps.threadExecutionWidth, th = std::max<NSUInteger>(1, ps.maxTotalThreadsPerThreadgroup / tw);
    [ce dispatchThreads:MTLSizeMake((NSUInteger)w, (NSUInteger)h, 1) threadsPerThreadgroup:MTLSizeMake(tw, th, 1)];
    [ce endEncoding];
}

static void encode_present(sc3k_metal_presenter_t *p, id<MTLCommandBuffer> cb, id<MTLTexture> dst) {
    Viewport vp = fit(p->src_w, p->src_h, (int)dst.width, (int)dst.height);
    id<MTLTexture> scaled = encode_metalfx(p, cb, vp);
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = dst;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    id<MTLRenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:rp];
    [re setRenderPipelineState:p->present];
    [re setViewport:(MTLViewport){(double)vp.x, (double)vp.y, (double)vp.w, (double)vp.h, 0.0, 1.0}];
    [re setFragmentTexture:scaled ? scaled : p->decoded atIndex:0];
    bool smooth = !scaled && p->mode != SC3K_SCALE_NEAREST;
    [re setFragmentSamplerState:smooth ? p->linear : p->nearest atIndex:0];
    [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [re endEncoding];
}

int sc3k_metal_upload_and_present(sc3k_metal_presenter_t *p, const void *pixels, int width, int height, int pitch_bytes,
                                  sc3k_pixel_fmt_t fmt, uint32_t frame_seq, int dirty_x, int dirty_y, int dirty_w,
                                  int dirty_h) {
    int bpp = p ? bytes_per_pixel(fmt) : 0;
    if (!bpp || !pixels || width <= 0 || height <= 0 || width > kMaxDim || height > kMaxDim ||
        pitch_bytes < width * bpp)
        return -1;
    @autoreleasepool {
        if (ensure_source(p, width, height, fmt) != 0) return -1;
        int x0 = 0, y0 = 0, x1 = width, y1 = height;
        bool upload = !p->has_frame || frame_seq != p->last_frame_seq;
        if (upload && p->has_frame && dirty_w > 0 && dirty_h > 0) {
            x0 = std::max(0, dirty_x), y0 = std::max(0, dirty_y);
            x1 = std::min(width, dirty_x + dirty_w), y1 = std::min(height, dirty_y + dirty_h);
            upload = x0 < x1 && y0 < y1;
        }
        if (upload) {
            wait_idle(p);
            const uint8_t *row = (const uint8_t *)pixels + (size_t)y0 * (size_t)pitch_bytes + (size_t)x0 * (size_t)bpp;
            [p->src replaceRegion:MTLRegionMake2D((NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0),
                                                  (NSUInteger)(y1 - y0))
                      mipmapLevel:0
                        withBytes:row
                      bytesPerRow:(NSUInteger)pitch_bytes];
            p->has_frame = 1;
            p->last_frame_seq = frame_seq;
        }
        bool repalette = fmt == SC3K_FMT_INDEX8 && p->decoded_pal_gen != p->pal_gen;
        if (repalette) {
            wait_idle(p);
            memcpy(p->palette.contents, p->pal, sizeof p->pal);
            p->decoded_pal_gen = p->pal_gen;
            x0 = 0, y0 = 0, x1 = width, y1 = height;
        }

        id<MTLCommandBuffer> cb = [p->queue commandBuffer];
        if (upload || repalette) encode_decode(p, cb, x0, y0, x1 - x0, y1 - y0);
        id<CAMetalDrawable> drawable = nil;
        id<MTLTexture> dst = nil;
        if (p->layer) {
            drawable = [p->layer nextDrawable];
            dst = drawable.texture;
        } else if (ensure_target(p, p->draw_w > 0 ? p->draw_w : width, p->draw_h > 0 ? p->draw_h : height) == 0) {
            dst = p->target;
        }
        if (dst) encode_present(p, cb, dst);
        if (drawable) [cb presentDrawable:drawable];
        [cb commit];
        p->inflight = cb;
        return dst ? 0 : 1;
    }
}

int sc3k_metal_readback_rgba8(sc3k_metal_presenter_t *p, uint8_t *out_rgba, int max_bytes, int *out_w, int *out_h) {
    if (!p) return -1;
    @autoreleasepool {
        id<MTLTexture> t = p->headless ? p->target : (p->has_frame ? p->decoded : nil);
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
        p->inflight = nil;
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
