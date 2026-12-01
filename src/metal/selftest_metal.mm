#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#include "sc3k_config.h"
#include "sc3k_metal.h"
#include "sc3k_runtime.h"

/* The bridge's win32hle dependencies, played by the test: a fake primary surface. */
static struct {
    std::vector<uint8_t> px;
    int w, h, pitch, bpp;
    uint32_t pal[256];
    unsigned seq;
    int blocks;
} g_dd;

extern "C" {
void (*hle_dd_primary_hook)(void);
int hle_dd_frame(const uint8_t **px, int *w, int *h, int *pitch, int *bpp, const uint32_t **palette, unsigned *seq) {
    if (g_dd.px.empty()) return 0;
    *px = g_dd.px.data(), *w = g_dd.w, *h = g_dd.h, *pitch = g_dd.pitch, *bpp = g_dd.bpp;
    *palette = g_dd.bpp == 8 ? g_dd.pal : nullptr;
    if (seq) *seq = g_dd.seq;
    return 1;
}
void hle_block_begin(void) {
    g_dd.blocks++;
}
void hle_block_end(void) {}
}

static int g_fail, g_pass;

#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        if (cond) {                                                                                                    \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                                       \
            fprintf(stderr, __VA_ARGS__);                                                                              \
            fputc('\n', stderr);                                                                                       \
        }                                                                                                              \
    } while (0)

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    const uint8_t *at(int x, int y) const { return &rgba[((size_t)y * (size_t)w + (size_t)x) * 4u]; }
};

static Image readback(sc3k_metal_presenter_t *p) {
    Image img;
    if (sc3k_metal_readback_rgba8(p, nullptr, 0, &img.w, &img.h) != 0) return img;
    img.rgba.resize((size_t)img.w * (size_t)img.h * 4u);
    if (sc3k_metal_readback_rgba8(p, img.rgba.data(), (int)img.rgba.size(), &img.w, &img.h) != 0) img.rgba.clear();
    return img;
}

static bool px_is(const Image &img, int x, int y, int r, int g, int b) {
    if (img.rgba.empty() || x >= img.w || y >= img.h) return false;
    const uint8_t *c = img.at(x, y);
    return c[0] == r && c[1] == g && c[2] == b && c[3] == 255;
}

static bool block_is(const Image &img, int x0, int y0, int w, int h, int r, int g, int b) {
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++)
            if (!px_is(img, x, y, r, g, b)) return false;
    return true;
}

static void test_invalid(void) {
    uint16_t px[4] = {};
    CHECK(sc3k_metal_upload_and_present(nullptr, px, 2, 2, 4, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == -1, "null presenter");
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    CHECK(p, "create headless");
    CHECK(sc3k_metal_readback_rgba8(p, nullptr, 0, nullptr, nullptr) == -1, "readback before any frame");
    CHECK(sc3k_metal_upload_and_present(p, px, 0, 2, 4, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == -1, "zero width");
    CHECK(sc3k_metal_upload_and_present(p, px, 2, 2, 2, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == -1, "short pitch");
    CHECK(sc3k_metal_upload_and_present(p, px, 2, 2, 4, (sc3k_pixel_fmt_t)9, 1, 0, 0, 0, 0) == -1, "bad format");
    CHECK(sc3k_metal_upload_and_present(p, nullptr, 2, 2, 4, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == -1, "null pixels");
    CHECK(sc3k_metal_upload_and_present(p, px, 20000, 2, 40000, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == -1, "huge width");
    CHECK(sc3k_metal_upload_and_present(p, px, 2, 2, 4, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == 0, "valid upload");
    uint8_t tiny[4];
    CHECK(sc3k_metal_readback_rgba8(p, tiny, 4, nullptr, nullptr) == -1, "readback into a short buffer");
    CHECK(sc3k_metal_dump_ppm(p, nullptr) == -1, "dump to null path");
    CHECK(strlen(sc3k_metal_device_name(p)) > 0, "device name");
    printf("  device: %s, MetalFX spatial: %s\n", sc3k_metal_device_name(p), sc3k_metal_has_metalfx(p) ? "yes" : "no");
    sc3k_metal_destroy(p);
    sc3k_metal_destroy(nullptr);
}

/* 4x2: red green blue white / magenta black cyan yellow, in each format's own encoding. */
static const int kRef[8][3] = {{255, 0, 0},   {0, 255, 0}, {0, 0, 255},   {255, 255, 255},
                               {255, 0, 255}, {0, 0, 0},   {0, 255, 255}, {255, 255, 0}};

static void check_ref(const Image &img, int scale, const char *what) {
    for (int i = 0; i < 8; i++) {
        int x = (i % 4) * scale, y = (i / 4) * scale;
        CHECK(block_is(img, x, y, scale, scale, kRef[i][0], kRef[i][1], kRef[i][2]), "%s: texel %d", what, i);
    }
}

static void test_formats(void) {
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    sc3k_metal_set_drawable_size(p, 8, 4);

    const uint16_t c565[8] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0xF81F, 0x0000, 0x07FF, 0xFFE0};
    CHECK(sc3k_metal_upload_and_present(p, c565, 4, 2, 8, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == 0, "565 present");
    Image img = readback(p);
    CHECK(img.w == 8 && img.h == 4, "565 target %dx%d", img.w, img.h);
    check_ref(img, 2, "RGB565 2x nearest");

    const uint16_t c555[8] = {0x7C00, 0x03E0, 0x001F, 0x7FFF, 0x7C1F, 0x0000, 0x03FF, 0x7FE0};
    CHECK(sc3k_metal_upload_and_present(p, c555, 4, 2, 8, SC3K_FMT_RGB555, 1, 0, 0, 0, 0) == 0, "555 present");
    check_ref(readback(p), 2, "RGB555");

    uint32_t pal[256] = {};
    const uint8_t idx[8] = {10, 20, 30, 40, 50, 60, 70, 80};
    for (int i = 0; i < 8; i++)
        pal[idx[i]] = (uint32_t)kRef[i][0] << 16 | (uint32_t)kRef[i][1] << 8 | (uint32_t)kRef[i][2];
    sc3k_metal_set_palette(p, pal);
    CHECK(sc3k_metal_upload_and_present(p, idx, 4, 2, 4, SC3K_FMT_INDEX8, 1, 0, 0, 0, 0) == 0, "index8 present");
    check_ref(readback(p), 2, "INDEX8");
    pal[10] = 0x00123456;
    sc3k_metal_set_palette(p, pal);
    CHECK(sc3k_metal_upload_and_present(p, idx, 4, 2, 4, SC3K_FMT_INDEX8, 1, 0, 0, 0, 0) == 0, "palette-only");
    CHECK(block_is(readback(p), 0, 0, 2, 2, 0x12, 0x34, 0x56), "palette change re-decodes with the same frame_seq");

    uint32_t x8888[8];
    for (int i = 0; i < 8; i++)
        x8888[i] = (uint32_t)kRef[i][0] << 16 | (uint32_t)kRef[i][1] << 8 | (uint32_t)kRef[i][2];
    CHECK(sc3k_metal_upload_and_present(p, x8888, 4, 2, 16, SC3K_FMT_XRGB8888, 1, 0, 0, 0, 0) == 0, "8888 present");
    check_ref(readback(p), 2, "XRGB8888 (X byte zero, alpha forced opaque)");

    std::vector<uint16_t> padded(2 * 7, 0xAAAA);
    for (int y = 0; y < 2; y++)
        memcpy(&padded[(size_t)y * 7], &c565[y * 4], 8);
    CHECK(sc3k_metal_upload_and_present(p, padded.data(), 4, 2, 14, SC3K_FMT_RGB565, 2, 0, 0, 0, 0) == 0, "pitch");
    check_ref(readback(p), 2, "RGB565 with padded pitch");
    sc3k_metal_destroy(p);
}

static void test_dirty_and_skip(void) {
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    std::vector<uint16_t> px(16 * 8, 0x001F);
    CHECK(sc3k_metal_upload_and_present(p, px.data(), 16, 8, 32, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == 0, "base frame");
    std::fill(px.begin(), px.end(), (uint16_t)0xF800);
    CHECK(sc3k_metal_upload_and_present(p, px.data(), 16, 8, 32, SC3K_FMT_RGB565, 2, 3, 2, 4, 3) == 0, "dirty");
    Image img = readback(p);
    CHECK(block_is(img, 3, 2, 4, 3, 255, 0, 0), "dirty rect uploaded");
    CHECK(px_is(img, 2, 2, 0, 0, 255) && px_is(img, 7, 2, 0, 0, 255) && px_is(img, 3, 1, 0, 0, 255) &&
              px_is(img, 3, 5, 0, 0, 255),
          "outside the dirty rect untouched");
    std::fill(px.begin(), px.end(), (uint16_t)0x07E0);
    CHECK(sc3k_metal_upload_and_present(p, px.data(), 16, 8, 32, SC3K_FMT_RGB565, 2, 0, 0, 0, 0) == 0, "same seq");
    img = readback(p);
    CHECK(px_is(img, 0, 0, 0, 0, 255) && px_is(img, 4, 3, 255, 0, 0), "unchanged frame_seq skips upload");
    CHECK(sc3k_metal_upload_and_present(p, px.data(), 16, 8, 32, SC3K_FMT_RGB565, 3, 14, 6, 9, 9) == 0, "clamped");
    img = readback(p);
    CHECK(block_is(img, 14, 6, 2, 2, 0, 255, 0) && px_is(img, 13, 6, 0, 0, 255), "dirty rect clamped at the edge");
    CHECK(sc3k_metal_upload_and_present(p, px.data(), 16, 8, 32, SC3K_FMT_RGB565, 4, 40, 40, 4, 4) == 0, "offscreen");
    CHECK(px_is(readback(p), 0, 0, 0, 0, 255), "fully offscreen dirty rect uploads nothing");
    CHECK(sc3k_metal_upload_and_present(p, px.data(), 16, 8, 32, SC3K_FMT_RGB565, 5, 0, 0, 0, 0) == 0, "full");
    CHECK(block_is(readback(p), 0, 0, 16, 8, 0, 255, 0), "dirty_w <= 0 uploads the whole surface");
    std::vector<uint16_t> big(32 * 8, 0xFFFF);
    CHECK(sc3k_metal_upload_and_present(p, big.data(), 32, 8, 64, SC3K_FMT_RGB565, 5, 0, 0, 1, 1) == 0, "resize");
    img = readback(p);
    CHECK(img.w == 32 && block_is(img, 0, 0, 32, 8, 255, 255, 255), "resize forces a full upload despite seq/dirty");
    sc3k_metal_destroy(p);
}

static void test_scaling(void) {
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    const uint16_t c565[8] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0xF81F, 0x0000, 0x07FF, 0xFFE0};
    sc3k_metal_set_drawable_size(p, 8, 8);
    sc3k_metal_upload_and_present(p, c565, 4, 2, 8, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    Image img = readback(p);
    CHECK(block_is(img, 0, 0, 8, 2, 0, 0, 0) && block_is(img, 0, 6, 8, 2, 0, 0, 0), "letterbox bars");
    CHECK(block_is(img, 0, 2, 2, 2, 255, 0, 0) && block_is(img, 6, 4, 2, 2, 255, 255, 0), "letterboxed picture");
    sc3k_metal_set_drawable_size(p, 16, 2);
    sc3k_metal_upload_and_present(p, c565, 4, 2, 8, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    img = readback(p);
    CHECK(block_is(img, 0, 0, 6, 2, 0, 0, 0) && block_is(img, 10, 0, 6, 2, 0, 0, 0), "pillarbox bars");
    CHECK(px_is(img, 6, 0, 255, 0, 0) && px_is(img, 9, 1, 255, 255, 0), "pillarboxed picture");

    const uint16_t bw[2] = {0x0000, 0xFFFF};
    sc3k_metal_set_drawable_size(p, 8, 4);
    sc3k_metal_upload_and_present(p, bw, 2, 1, 4, SC3K_FMT_RGB565, 2, 0, 0, 0, 0);
    img = readback(p);
    CHECK(px_is(img, 3, 1, 0, 0, 0) && px_is(img, 4, 1, 255, 255, 255), "nearest keeps a hard edge");
    sc3k_metal_set_scale_mode(p, SC3K_SCALE_LINEAR);
    sc3k_metal_upload_and_present(p, bw, 2, 1, 4, SC3K_FMT_RGB565, 2, 0, 0, 0, 0);
    img = readback(p);
    int mid = img.rgba.empty() ? 0 : img.at(3, 1)[0];
    CHECK(mid > 32 && mid < 224 && px_is(img, 0, 1, 0, 0, 0) && px_is(img, 7, 1, 255, 255, 255),
          "linear blends across the edge (got %d)", mid);

    sc3k_metal_set_scale_mode(p, SC3K_SCALE_METALFX);
    sc3k_metal_set_drawable_size(p, 4, 2);
    sc3k_metal_upload_and_present(p, c565, 4, 2, 8, SC3K_FMT_RGB565, 3, 0, 0, 0, 0);
    check_ref(readback(p), 1, "MetalFX at 1:1 falls back to an exact copy");
    std::vector<uint16_t> flat(64 * 64, 0x07E0);
    for (int y = 36; y < 64; y++)
        for (int x = 0; x < 64; x++)
            flat[(size_t)y * 64 + (size_t)x] = x < 32 ? 0x0000 : 0xFFFF;
    sc3k_metal_set_drawable_size(p, 128, 128);
    CHECK(sc3k_metal_upload_and_present(p, flat.data(), 64, 64, 128, SC3K_FMT_RGB565, 4, 0, 0, 0, 0) == 0, "fx up");
    img = readback(p);
    CHECK(img.w == 128 && img.h == 128, "MetalFX output size");
    int greenish = 0;
    for (int y = 8; y < 56; y++)
        for (int x = 8; x < 120; x++) {
            const uint8_t *c = img.at(x, y);
            greenish += c[1] > 200 && c[0] < 40 && c[2] < 40;
        }
    CHECK(greenish == 112 * 48, "%s upscale keeps a flat field flat (%d/%d)",
          sc3k_metal_has_metalfx(p) ? "MetalFX" : "bilinear fallback", greenish, 112 * 48);
    sc3k_metal_destroy(p);
}

static void test_metalfx_nearest_fallback(void) {
    setenv("SC3K_METALFX_UI", "nearest", 1);
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_METALFX);
    unsetenv("SC3K_METALFX_UI");
    const uint16_t bw[2] = {0x0000, 0xFFFF};
    sc3k_metal_set_drawable_size(p, 4, 2);
    CHECK(sc3k_metal_upload_and_present(p, bw, 2, 1, 4, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == 0,
          "MetalFX crisp fallback upload");
    Image img = readback(p);
    CHECK(px_is(img, 1, 0, 0, 0, 0) && px_is(img, 2, 0, 255, 255, 255),
          "SC3K_METALFX_UI=nearest bypasses MetalFX for a crisp full-frame fallback");
    sc3k_metal_destroy(p);
}

static void test_metalfx_ui_split(void) {
    unsetenv("SC3K_METALFX_UI");
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_METALFX);
    std::vector<uint16_t> px(256 * 192, 0x07E0);
    for (int y = 10; y < 12; y++)
        for (int x = 232; x < 238; x++)
            px[(size_t)y * 256 + (size_t)x] = x & 1 ? 0xFFFF : 0x0000;
    for (int y = 22; y < 24; y++)
        for (int x = 20; x < 24; x++)
            px[(size_t)y * 256 + (size_t)x] = x & 1 ? 0xFFFF : 0x0000;
    for (int y = 176; y < 182; y++)
        for (int x = 10; x < 12; x++)
            px[(size_t)y * 256 + (size_t)x] = y & 1 ? 0xFFFF : 0x0000;
    for (int y = 155; y < 157; y++)
        for (int x = 220; x < 222; x++)
            px[(size_t)y * 256 + (size_t)x] = x & 1 ? 0xFFFF : 0x0000;
    sc3k_gpu_glyph_t glyph = {};
    glyph.src_x = 20, glyph.src_y = 20, glyph.src_w = 4, glyph.src_h = 8, glyph.font_id = 99;
    sc3k_metal_set_glyph_overlay(p, &glyph, 1);
    sc3k_metal_set_world_view(p, 232, 176);
    sc3k_metal_set_drawable_size(p, 360, 270);
    CHECK(sc3k_metal_upload_and_present(p, px.data(), 256, 192, 512, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == 0,
          "MetalFX UI split upload");
    Image img = readback(p);
    if (sc3k_metal_has_metalfx(p)) {
        CHECK(px_is(img, 326, 14, 0, 0, 0) && px_is(img, 328, 14, 255, 255, 255),
              "right tool panel is nearest sampled at 1.40625x");
        CHECK(px_is(img, 28, 31, 0, 0, 0) && px_is(img, 30, 31, 255, 255, 255),
              "map text glyph rect is nearest composited");
        CHECK(px_is(img, 14, 248, 0, 0, 0) && px_is(img, 14, 249, 255, 255, 255),
              "bottom status bar is nearest sampled");
        CHECK(px_is(img, 309, 218, 0, 0, 0) && px_is(img, 311, 218, 255, 255, 255),
              "bottom-right minimap is nearest sampled");
    }
    sc3k_metal_destroy(p);
}

static bool ppm_token(FILE *f, std::string *out) {
    int c;
    do {
        c = fgetc(f);
        if (c == '#')
            while ((c = fgetc(f)) != EOF && c != '\n') {
            }
    } while (c != EOF && isspace(c));
    if (c == EOF) return false;
    out->clear();
    do {
        out->push_back((char)c);
        c = fgetc(f);
    } while (c != EOF && !isspace(c));
    return true;
}

static void capture_berlin_if_requested(void) {
    const char *input = getenv("SC3K_METAL_CAPTURE_PPM"), *dir = getenv("SC3K_METAL_CAPTURE_DIR");
    if (!input || !input[0]) return;
    if (!dir || !dir[0]) dir = "work/user/city_capture/presented";
    FILE *f = fopen(input, "rb");
    std::string token;
    int w = 0, h = 0, maxv = 0;
    bool ok = f && ppm_token(f, &token) && token == "P6" && ppm_token(f, &token) && (w = atoi(token.c_str())) > 0 &&
              ppm_token(f, &token) && (h = atoi(token.c_str())) > 0 && ppm_token(f, &token) &&
              (maxv = atoi(token.c_str())) == 255;
    if (!ok) {
        if (f) fclose(f);
        CHECK(false, "SC3K_METAL_CAPTURE_PPM is a readable P6 PPM");
        return;
    }
    std::vector<uint8_t> rgb((size_t)w * (size_t)h * 3u);
    ok = fread(rgb.data(), 1, rgb.size(), f) == rgb.size();
    fclose(f);
    if (!ok) {
        CHECK(false, "SC3K_METAL_CAPTURE_PPM contains all pixels");
        return;
    }
    std::vector<uint16_t> px((size_t)w * (size_t)h);
    for (size_t i = 0; i < px.size(); i++)
        px[i] = (uint16_t)(((uint16_t)(rgb[i * 3] >> 3) << 11) | ((uint16_t)(rgb[i * 3 + 1] >> 2) << 5) |
                           (rgb[i * 3 + 2] >> 3));
    std::vector<uint16_t> shifted(px.size(), 0);
    const int panel_x = w * 930 / 1024, minimap_x = w * 865 / 1024, minimap_y = h * 605 / 768;
    const int status_y = h * 705 / 768, dx = w * 32 / 1024;
    for (int y = 0; y < h; y++) {
        const int world_right = y < minimap_y ? panel_x : y < status_y ? minimap_x : 0;
        for (int x = world_right; x < w; x++)
            shifted[(size_t)y * (size_t)w + (size_t)x] = px[(size_t)y * (size_t)w + (size_t)x];
        for (int x = 0; x + dx < world_right; x++)
            shifted[(size_t)y * (size_t)w + (size_t)(x + dx)] = px[(size_t)y * (size_t)w + (size_t)x];
    }

    mkdir(dir, 0755);
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_METALFX);
    bool saved = p != nullptr;
    const int sizes[][2] = {{w * 2, h * 2}, {w * 45 / 32, h * 45 / 32}, {w * 25 / 16, h * 25 / 16}};
    const char *scale_names[] = {"2x", "1440x1080", "noninteger"};
    const uint16_t *frames[] = {px.data(), shifted.data()};
    const char *frame_names[] = {"static", "shifted"};
    for (int s = 0; saved && s < 3; s++) {
        sc3k_metal_set_drawable_size(p, sizes[s][0], sizes[s][1]);
        for (int i = 0; saved && i < 2; i++) {
            saved = sc3k_metal_upload_and_present(p, frames[i], w, h, w * 2, SC3K_FMT_RGB565, (uint32_t)(1 + s * 2 + i),
                                                  0, 0, 0, 0) == 0;
            char path[1024];
            snprintf(path, sizeof path, "%s/%s_%s.ppm", dir, frame_names[i], scale_names[s]);
            saved = saved && sc3k_metal_dump_ppm(p, path) == 0;
        }
    }
    CHECK(saved, "presented Berlin frames written to %s", dir);
    sc3k_metal_destroy(p);
}

static int red_of(const Image &img, int x, int y) {
    return img.rgba.empty() || x >= img.w || y >= img.h ? -1 : img.at(x, y)[0];
}

static void test_sharp_and_integer(void) {
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_SHARP);
    const uint16_t c565[8] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0xF81F, 0x0000, 0x07FF, 0xFFE0};
    sc3k_metal_set_drawable_size(p, 8, 4);
    sc3k_metal_set_sharpness(p, 0.0f);
    sc3k_metal_upload_and_present(p, c565, 4, 2, 8, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    check_ref(readback(p), 2, "sharp-bilinear at 2x is pixel-exact");
    sc3k_metal_set_sharpness(p, 1.0f);
    sc3k_metal_upload_and_present(p, c565, 4, 2, 8, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    check_ref(readback(p), 2, "CAS at full strength cannot ring past the neighbourhood");

    const uint16_t bw[2] = {0x0000, 0xFFFF};
    sc3k_metal_set_drawable_size(p, 5, 10);
    for (float sh : {0.0f, 1.0f}) {
        sc3k_metal_set_sharpness(p, sh);
        sc3k_metal_upload_and_present(p, bw, 2, 1, 4, SC3K_FMT_RGB565, 2, 0, 0, 0, 0);
        Image img = readback(p);
        int mid = red_of(img, 2, 4);
        CHECK(px_is(img, 0, 4, 0, 0, 0) && px_is(img, 1, 4, 0, 0, 0) && px_is(img, 3, 4, 255, 255, 255) &&
                  px_is(img, 4, 4, 255, 255, 255) && mid > 64 && mid < 192,
              "2.5x sharp (sharpness %.0f) blends only the one boundary column (mid %d)", sh, mid);
    }
    int vx, vy, vw, vh;
    sc3k_metal_get_viewport(p, &vx, &vy, &vw, &vh);
    CHECK(vx == 0 && vy == 3 && vw == 5 && vh == 3, "aspect viewport %d,%d %dx%d", vx, vy, vw, vh);

    sc3k_metal_set_scale_mode(p, SC3K_SCALE_INTEGER);
    sc3k_metal_set_drawable_size(p, 11, 7);
    sc3k_metal_upload_and_present(p, c565, 4, 2, 8, SC3K_FMT_RGB565, 3, 0, 0, 0, 0);
    sc3k_metal_get_viewport(p, &vx, &vy, &vw, &vh);
    CHECK(vx == 1 && vy == 1 && vw == 8 && vh == 4, "integer viewport %d,%d %dx%d", vx, vy, vw, vh);
    Image img = readback(p);
    CHECK(block_is(img, 1, 1, 2, 2, 255, 0, 0) && block_is(img, 7, 3, 2, 2, 255, 255, 0) &&
              block_is(img, 0, 0, 11, 1, 0, 0, 0) && block_is(img, 9, 0, 2, 7, 0, 0, 0),
          "integer 2x picture centred with black borders");
    sc3k_metal_set_drawable_size(p, 2, 2);
    sc3k_metal_get_viewport(p, &vx, &vy, &vw, &vh);
    CHECK(vw == 2 && vh == 1, "integer falls back to aspect fit below 1x (%dx%d)", vw, vh);
    sc3k_metal_set_scale_mode(p, (sc3k_scale_mode_t)42);
    sc3k_metal_set_drawable_size(p, 11, 7);
    sc3k_metal_get_viewport(p, &vx, &vy, &vw, &vh);
    CHECK(vw == 8, "invalid scale mode ignored");
    sc3k_metal_get_viewport(nullptr, &vx, &vy, &vw, &vh);
    CHECK(vx == 0 && vy == 0 && vw == 0 && vh == 0, "null presenter viewport is empty");
    sc3k_metal_destroy(p);
}

/* Every frame lands in a different ring slot with only its own dirty rows; the result must still be whole. */
static void test_ring_dirty(void) {
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    std::vector<uint16_t> px(16 * 8, 0x0000);
    CHECK(sc3k_metal_upload_and_present(p, px.data(), 16, 8, 32, SC3K_FMT_RGB565, 1, 0, 0, 0, 0) == 0, "ring base");
    const uint16_t colors[3] = {0xF800, 0x07E0, 0x001F};
    for (int y = 0; y < 8; y++) {
        std::fill(px.begin() + y * 16, px.begin() + (y + 1) * 16, colors[y % 3]);
        sc3k_metal_upload_and_present(p, px.data(), 16, 8, 32, SC3K_FMT_RGB565, (uint32_t)(2 + y), 0, y, 16, 1);
    }
    Image img = readback(p);
    bool ok = !img.rgba.empty();
    for (int y = 0; ok && y < 8; y++)
        ok = block_is(img, 0, y, 16, 1, y % 3 == 0 ? 255 : 0, y % 3 == 1 ? 255 : 0, y % 3 == 2 ? 255 : 0);
    CHECK(ok, "8 single-row frames across 3 ring slots accumulate every row");
    sc3k_metal_destroy(p);

    p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    uint32_t pal[256] = {};
    pal[1] = 0xFF0000, pal[2] = 0x00FF00;
    sc3k_metal_set_palette(p, pal);
    std::vector<uint8_t> idx(8 * 4, 1);
    sc3k_metal_upload_and_present(p, idx.data(), 8, 4, 8, SC3K_FMT_INDEX8, 1, 0, 0, 0, 0);
    for (int y = 0; y < 4; y++) {
        idx[(size_t)y * 8 + (size_t)y] = 2;
        sc3k_metal_upload_and_present(p, idx.data(), 8, 4, 8, SC3K_FMT_INDEX8, (uint32_t)(2 + y), 0, y, 8, 1);
    }
    pal[2] = 0x0000FF;
    sc3k_metal_set_palette(p, pal);
    sc3k_metal_upload_and_present(p, idx.data(), 8, 4, 8, SC3K_FMT_INDEX8, 5, 0, 0, 0, 0);
    img = readback(p);
    CHECK(px_is(img, 0, 0, 0, 0, 255) && px_is(img, 3, 3, 0, 0, 255) && px_is(img, 1, 0, 255, 0, 0) &&
              px_is(img, 7, 3, 255, 0, 0),
          "palette change after partial ring frames re-decodes the whole surface");
    sc3k_metal_destroy(p);
}

static int count_red(const Image &img, int x0, int y0, int w, int h, int min_r) {
    int n = 0;
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++) {
            const uint8_t *c = img.at(x, y);
            n += c[0] >= min_r && c[1] < 16 && c[2] < 16;
        }
    return n;
}

static void test_glyphs(void) {
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    sc3k_metal_set_drawable_size(p, 16, 16);
    std::vector<uint16_t> black(8 * 8, 0);
    uint8_t sheet[4 * 6] = {};
    sheet[0] = sheet[1] = 1;
    CHECK(sc3k_metal_register_font_sheet(p, 7, sheet, 4, 4, 6, 0, 0, nullptr) == 0, "register 1-bit sheet");
    CHECK(sc3k_metal_register_font_sheet(p, 8, nullptr, 4, 4, 4, 0, 0, nullptr) == -1, "null sheet");
    CHECK(sc3k_metal_register_font_sheet(p, 8, sheet, 4, 4, 3, 0, 0, nullptr) == -1, "short sheet pitch");
    CHECK(sc3k_metal_register_font_sheet(p, 8, sheet, 0, 4, 4, 0, 0, nullptr) == -1, "empty sheet");
    sc3k_gpu_glyph_t g = {};
    g.src_x = 2, g.src_y = 2, g.src_w = 2, g.src_h = 2, g.atlas_w = 2, g.atlas_h = 2;
    g.font_id = 7, g.fg_rgba = 0xFF0000FFu;
    sc3k_metal_set_glyph_overlay(p, &g, 1);
    sc3k_metal_upload_and_present(p, black.data(), 8, 8, 16, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    Image img = readback(p);
    CHECK(block_is(img, 4, 4, 4, 2, 255, 0, 0), "1-bit glyph row drawn at 2x in drawable pixels");
    CHECK(block_is(img, 4, 6, 4, 2, 0, 0, 0) && block_is(img, 0, 0, 16, 4, 0, 0, 0), "key index is transparent");

    g.fg_rgba = 0x800000FFu;
    sc3k_metal_set_glyph_overlay(p, &g, 1);
    sc3k_metal_upload_and_present(p, black.data(), 8, 8, 16, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    int r = red_of(readback(p), 5, 4);
    CHECK(r > 120 && r < 136, "fg alpha blends over the frame (%d)", r);

    uint8_t aa[8 * 8];
    memset(aa, 17, sizeof aa);
    for (int y = 1; y < 7; y++)
        memset(aa + y * 8 + 1, 1, 6);
    aa[0] = 0;
    CHECK(sc3k_metal_register_font_sheet(p, 9, aa, 8, 8, 8, 0, 1, nullptr) == 0, "register AA sheet");
    sc3k_gpu_glyph_t two[2] = {g, g};
    two[0].fg_rgba = 0xFF0000FFu;
    two[1] = two[0];
    two[1].font_id = 9, two[1].src_x = 0, two[1].src_y = 0, two[1].src_w = 4, two[1].src_h = 4;
    two[1].atlas_w = 8, two[1].atlas_h = 8, two[1].is_aa = 1;
    sc3k_metal_set_glyph_overlay(p, two, 2);
    sc3k_metal_upload_and_present(p, black.data(), 8, 8, 16, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    img = readback(p);
    CHECK(count_red(img, 2, 2, 4, 4, 250) == 16, "AA glyph interior is solid after Catmull-Rom + contrast");
    CHECK(red_of(img, 0, 0) < 8 && red_of(img, 7, 0) < 8, "AA ramp index 17 and the key stay clear");
    CHECK(block_is(img, 4, 4, 4, 2, 255, 0, 0), "second font batch drawn in the same pass");

    two[1].font_id = 99;
    sc3k_metal_set_glyph_overlay(p, two, 2);
    sc3k_metal_upload_and_present(p, black.data(), 8, 8, 16, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    img = readback(p);
    CHECK(count_red(img, 0, 0, 4, 4, 1) == 0 && block_is(img, 4, 4, 4, 2, 255, 0, 0), "unknown font id skipped");
    sc3k_metal_set_glyph_overlay(p, nullptr, 5);
    sc3k_metal_upload_and_present(p, black.data(), 8, 8, 16, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    CHECK(block_is(readback(p), 0, 0, 16, 16, 0, 0, 0), "clearing the overlay removes every glyph");

    int ok = 0;
    for (uint32_t id = 100; id < 120; id++)
        ok += sc3k_metal_register_font_sheet(p, id, sheet, 4, 4, 6, 0, 0, nullptr) == 0;
    CHECK(ok == 14, "16 sheet slots in total (%d of 20 new ids fit beside 2)", ok);
    CHECK(sc3k_metal_register_font_sheet(p, 7, sheet, 4, 4, 6, 0, 0, nullptr) == 0,
          "re-registering a known id replaces it");
    sc3k_metal_destroy(p);
}

/* A synthetic .fbf: printable ASCII rasterized 1-bit from Helvetica-Bold (key 16, ink 1, 16-pixel line), plus a
 * hollow box at 0x80 that no face should claim. */
struct Sheet {
    int w = 1024, h = 16;
    std::vector<uint8_t> px;
    sc3k_glyph_cell_t cells[256] = {};
};

static Sheet make_sheet(void) {
    Sheet s;
    s.px.assign((size_t)s.w * (size_t)s.h, 16);
    std::vector<uint8_t> a((size_t)s.w * (size_t)s.h, 0);
    CGContextRef ctx = CGBitmapContextCreate(a.data(), (size_t)s.w, (size_t)s.h, 8, (size_t)s.w, nullptr,
                                             (CGBitmapInfo)kCGImageAlphaOnly);
    CTFontRef font = CTFontCreateWithName(CFSTR("Helvetica-Bold"), 12.0, nullptr);
    CGContextSetShouldAntialias(ctx, false);
    int x = 1;
    for (int ch = 33; ch < 127; ch++) {
        UniChar u = (UniChar)ch;
        CGGlyph g;
        CTFontGetGlyphsForCharacters(font, &u, &g, 1);
        CGSize adv;
        CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &g, &adv, 1);
        const int w = (int)std::ceil(adv.width) + 1;
        CGPoint pos = CGPointMake(x, 4);
        CTFontDrawGlyphs(font, &g, &pos, 1, ctx);
        s.cells[ch] = {x, 0, x + w, s.h, w};
        x += w + 1;
    }
    s.cells[0x80] = {x, 0, x + 7, s.h, 8};
    for (int y = 3; y < 13; y++)
        for (int i = 0; i < 7; i++)
            if (y == 3 || y == 12 || i == 0 || i == 6) a[(size_t)y * (size_t)s.w + (size_t)(x + i)] = 255;
    CFRelease(font);
    CGContextRelease(ctx);
    for (size_t i = 0; i < a.size(); i++)
        if (a[i] >= 128) s.px[i] = 1;
    return s;
}

static int dark_px(const Image &img, int x0, int y0, int x1, int y1, int below) {
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            n += img.at(x, y)[0] < below;
    return n;
}

static int partial_px(const Image &img, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            n += img.at(x, y)[0] > 40 && img.at(x, y)[0] < 215;
    return n;
}

static void test_vector_glyphs(void) {
    const Sheet s = make_sheet();
    CHECK(!sc3k_vfont_create(nullptr, 4, 4, 4, 16, 0, s.cells), "vfont rejects a null sheet");
    CHECK(!sc3k_vfont_create(s.px.data(), s.w, s.h, s.w - 1, 16, 0, s.cells), "vfont rejects a short pitch");
    sc3k_vfont_t *vf = sc3k_vfont_create(s.px.data(), s.w, s.h, s.w, 16, 0, s.cells);
    const char *face = sc3k_vfont_face(vf);
    CHECK(face && sc3k_vfont_match(vf) > 0.62f, "a face matches the Helvetica-Bold sheet (%s %.3f)", face ? face : "-",
          (double)sc3k_vfont_match(vf));
    int letters = 0;
    for (int ch = 'A'; ch <= 'Z'; ch++)
        letters += sc3k_vfont_has(vf, ch) + sc3k_vfont_has(vf, ch + 32);
    CHECK(letters >= 50, "letters fitted as vectors (%d/52)", letters);
    CHECK(!sc3k_vfont_has(vf, 0x80) && !sc3k_vfont_has(vf, ' ') && !sc3k_vfont_has(vf, -1) && !sc3k_vfont_has(vf, 300),
          "box glyph, space and out-of-range codes stay bitmaps");
    int ew = 0, eh = 0;
    sc3k_vfont_entry_size(vf, 'H', 1.5f, 1.5f, 1, &ew, &eh);
    std::vector<uint8_t> buf((size_t)ew * (size_t)eh);
    CHECK(sc3k_vfont_raster(vf, 'H', 1.5f, 1.5f, 0.25f, 1, buf.data(), ew, eh) == 0, "raster 'H' at 1.5x");
    int ink = 0, part = 0;
    for (uint8_t v : buf)
        ink += v > 0, part += v > 0 && v < 255;
    CHECK(ink > 20 && part > 0, "'H' has ink with anti-aliased edges (%d ink, %d partial)", ink, part);
    CHECK(sc3k_vfont_raster(vf, 'H', 1.5f, 1.5f, 0.0f, 1, buf.data(), ew - 1, eh) == -1, "short entry buffer");
    CHECK(sc3k_vfont_raster(vf, 'H', 0.0f, 1.5f, 0.0f, 1, buf.data(), ew, eh) == -1, "zero scale");
    CHECK(sc3k_vfont_raster(vf, 0x80, 1.5f, 1.5f, 0.0f, 1, buf.data(), ew, eh) == -1, "bitmap-only glyph");
    sc3k_vfont_destroy(vf);

    std::vector<uint8_t> colour = s.px;
    for (int i = 0; i < 64; i++)
        colour[(size_t)i * 3u] = 40;
    vf = sc3k_vfont_create(colour.data(), s.w, s.h, s.w, 16, 1, s.cells);
    CHECK(vf && !sc3k_vfont_face(vf) && !sc3k_vfont_has(vf, 'H'), "multicolour sheets stay bitmaps");
    sc3k_vfont_destroy(vf);

    /* The game drew 'H' black into a white 64x32 frame at (10,8); its record names the character. */
    const sc3k_glyph_cell_t &c = s.cells['H'];
    const int cw = c.r - c.l;
    std::vector<uint16_t> frame(64 * 32, 0xFFFF);
    for (int y = 0; y < s.h; y++)
        for (int x = 0; x < cw; x++)
            if (s.px[(size_t)y * (size_t)s.w + (size_t)(c.l + x)] == 1)
                frame[(size_t)(8 + y) * 64 + (size_t)(10 + x)] = 0;
    sc3k_gpu_glyph_t g = {};
    g.src_x = 10, g.src_y = 8, g.src_w = (uint16_t)cw, g.src_h = (uint16_t)s.h;
    g.atlas_x = (uint16_t)c.l, g.atlas_y = 0, g.atlas_w = (uint16_t)cw, g.atlas_h = (uint16_t)s.h;
    g.font_id = 5, g.key_idx = 16, g.flags = (uint16_t)(SC3K_GLYPH_HAS_CHAR | 'H');
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    sc3k_metal_set_drawable_size(p, 90, 45);
    CHECK(sc3k_metal_register_font_sheet(p, 5, s.px.data(), s.w, s.h, s.w, 16, 0, s.cells) == 0, "register with cells");
    const int x0 = 13, y0 = 10, x1 = (int)std::ceil((10 + cw) * 1.40625) + 2, y1 = 36;

    g.fg_rgba = 0x00000000u;
    sc3k_metal_set_glyph_overlay(p, &g, 1);
    sc3k_metal_upload_and_present(p, frame.data(), 64, 32, 128, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    Image img = readback(p);
    CHECK(dark_px(img, x0, y0, x1, y1, 250) == 0, "vector mode erases the game's bitmap ink (%d left)",
          dark_px(img, x0, y0, x1, y1, 250));
    sc3k_metal_set_vector_glyphs(p, 0);
    sc3k_metal_upload_and_present(p, frame.data(), 64, 32, 128, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    img = readback(p);
    CHECK(dark_px(img, x0, y0, x1, y1, 8) > 20, "bitmap mode keeps the scaled bitmap ink");

    g.fg_rgba = 0xFF000000u;
    sc3k_metal_set_glyph_overlay(p, &g, 1);
    sc3k_metal_upload_and_present(p, frame.data(), 64, 32, 128, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    const int bitmap_partial = partial_px(readback(p), x0, y0, x1, y1);
    sc3k_metal_set_vector_glyphs(p, 1);
    sc3k_metal_upload_and_present(p, frame.data(), 64, 32, 128, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    img = readback(p);
    const int vec_ink = dark_px(img, x0, y0, x1, y1, 64), vec_partial = partial_px(img, x0, y0, x1, y1);
    CHECK(vec_ink > 20 && vec_partial > bitmap_partial, "vector 'H' drawn with AA edges (%d ink, %d vs %d partial)",
          vec_ink, vec_partial, bitmap_partial);
    CHECK(dark_px(img, 0, 0, 90, y0 - 1, 250) == 0 && dark_px(img, x1 + 1, 0, 90, 45, 250) == 0,
          "vector glyph stays inside its cell");

    g.src_w = (uint16_t)(cw / 2), g.atlas_w = g.src_w;
    sc3k_metal_set_glyph_overlay(p, &g, 1);
    sc3k_metal_upload_and_present(p, frame.data(), 64, 32, 128, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    img = readback(p);
    const int clip_x = (int)std::ceil((10 + cw / 2) * 1.40625);
    CHECK(dark_px(img, clip_x + 1, y0, 90, y1, 8) > 0 && dark_px(img, x0, y0, clip_x - 1, y1, 64) > 0,
          "a clipped record redraws only its visible half; the covered half keeps the frame's pixels");

    sc3k_metal_set_drawable_size(p, 64, 32);
    g.src_w = (uint16_t)cw, g.atlas_w = g.src_w;
    sc3k_metal_set_glyph_overlay(p, &g, 1);
    sc3k_metal_upload_and_present(p, frame.data(), 64, 32, 128, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    CHECK(partial_px(readback(p), 0, 0, 64, 32) == 0, "at 1:1 the pixel-exact bitmap glyph is kept");
    sc3k_metal_destroy(p);
}

static void test_ppm(const std::string &dir) {
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    const uint16_t c565[8] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0xF81F, 0x0000, 0x07FF, 0xFFE0};
    sc3k_metal_set_drawable_size(p, 8, 4);
    sc3k_metal_upload_and_present(p, c565, 4, 2, 8, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    std::string path = dir + "/selftest.ppm";
    CHECK(sc3k_metal_dump_ppm(p, path.c_str()) == 0, "dump ppm");
    FILE *f = fopen(path.c_str(), "rb");
    std::vector<uint8_t> data;
    if (f) {
        uint8_t buf[512];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0)
            data.insert(data.end(), buf, buf + n);
        fclose(f);
    }
    const char hdr[] = "P6\n8 4\n255\n";
    size_t hl = sizeof hdr - 1;
    CHECK(data.size() == hl + 8 * 4 * 3 && !memcmp(data.data(), hdr, hl), "ppm header and size (%zu)", data.size());
    Image img = readback(p);
    bool same = data.size() == hl + 96;
    for (int i = 0; same && i < 32; i++)
        same = !memcmp(&data[hl + (size_t)i * 3], &img.rgba[(size_t)i * 4], 3);
    CHECK(same, "ppm pixels match readback");
    sc3k_metal_destroy(p);
}

/* A photo is the picture inside the viewport: scaled as shown, without the bars a wider window adds. */
static void test_capture(void) {
    int w = -1, h = -1;
    CHECK(sc3k_metal_capture_rgba8(nullptr, &w, &h) == nullptr, "capture from a null presenter");
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    CHECK(sc3k_metal_capture_rgba8(p, &w, &h) == nullptr, "capture before any frame");
    const uint16_t c565[8] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0xF81F, 0x0000, 0x07FF, 0xFFE0};
    const int rgb[8][3] = {{255, 0, 0},   {0, 255, 0}, {0, 0, 255},   {255, 255, 255},
                           {255, 0, 255}, {0, 0, 0},   {0, 255, 255}, {255, 255, 0}};
    sc3k_metal_set_drawable_size(p, 14, 4);
    sc3k_metal_upload_and_present(p, c565, 4, 2, 8, SC3K_FMT_RGB565, 1, 0, 0, 0, 0);
    CHECK(px_is(readback(p), 0, 0, 0, 0, 0), "the presented frame is letterboxed");
    Image shot;
    uint8_t *rgba = sc3k_metal_capture_rgba8(p, &shot.w, &shot.h);
    CHECK(rgba && shot.w == 8 && shot.h == 4, "capture is the 2x picture alone (%dx%d)", shot.w, shot.h);
    if (rgba) shot.rgba.assign(rgba, rgba + (size_t)shot.w * (size_t)shot.h * 4u);
    free(rgba);
    bool same = !shot.rgba.empty();
    for (int i = 0; same && i < 8; i++)
        same = block_is(shot, i % 4 * 2, i / 4 * 2, 2, 2, rgb[i][0], rgb[i][1], rgb[i][2]);
    CHECK(same, "captured pixels are the scaled frame");
    int vx = 0, vw = 0;
    sc3k_metal_get_viewport(p, &vx, nullptr, &vw, nullptr);
    CHECK(vx == 3 && vw == 8, "a capture leaves the window's viewport alone (%d, %d)", vx, vw);
    sc3k_metal_destroy(p);
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void test_bridge(const std::string &dir) {
    sc3k_config_t *cfg = sc3k_config_global();
    sc3k_config_defaults(cfg);
    cfg->fps_cap = 0;
    snprintf(cfg->dump_frames, sizeof cfg->dump_frames, "1");
    snprintf(cfg->dump_dir, sizeof cfg->dump_dir, "%s/frames", dir.c_str());
    CHECK(sc3k_ddraw_bridge_tick() == -1, "tick without a presenter");
    sc3k_ddraw_bridge_register();
    CHECK(hle_dd_primary_hook != nullptr, "primary hook installed");
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    sc3k_ddraw_bridge_set_presenter(p);
    CHECK(sc3k_ddraw_bridge_tick() == 0, "nothing to show before a primary exists");

    g_dd.w = 8, g_dd.h = 4, g_dd.bpp = 8, g_dd.pitch = 12;
    g_dd.px.assign((size_t)g_dd.pitch * 4, 1);
    g_dd.pal[1] = 0x12u | 0x34u << 8 | 0x56u << 16 | 0x04u << 24;
    g_dd.pal[2] = 0xFFu;
    hle_dd_primary_hook();
    CHECK(sc3k_ddraw_bridge_tick() == 1, "first frame presented");
    Image img = readback(p);
    CHECK(img.w == 8 && block_is(img, 0, 0, 8, 4, 0x12, 0x34, 0x56), "PALETTEENTRY r,g,b,flags decoded to XRGB");
    CHECK(sc3k_ddraw_bridge_tick() == 0, "unchanged snapshot is not re-presented");

    g_dd.px[(size_t)g_dd.pitch * 2 + 3] = 2;
    hle_dd_primary_hook();
    CHECK(sc3k_ddraw_bridge_tick() == 1, "dirty row presented");
    img = readback(p);
    CHECK(px_is(img, 3, 2, 255, 0, 0) && px_is(img, 2, 2, 0x12, 0x34, 0x56), "row diff upload");
    sc3k_perf_stats_t st;
    sc3k_perf_get_stats(&st);
    CHECK(st.frames == 2 && st.dirty_frames == 1 && st.width == 8 && st.bpp == 8, "perf counters %llu/%llu",
          (unsigned long long)st.frames, (unsigned long long)st.dirty_frames);

    g_dd.pal[1] = 0xFFu << 8;
    hle_dd_primary_hook();
    CHECK(sc3k_ddraw_bridge_tick() == 1, "palette-only change presented");
    CHECK(px_is(readback(p), 0, 0, 0, 255, 0), "palette-only change visible");
    sc3k_perf_get_stats(&st);
    CHECK(st.skipped_frames == 1, "palette-only frame counted as an upload skip");
    std::string dumped = dir + "/frames/frame_00001.ppm";
    CHECK(access(dumped.c_str(), R_OK) == 0, "SC3K_DUMP_FRAMES wrote %s", dumped.c_str());

    std::vector<uint16_t> c16(16 * 2, 0xF800);
    g_dd.w = 16, g_dd.h = 2, g_dd.bpp = 16, g_dd.pitch = 32;
    g_dd.px.assign((const uint8_t *)c16.data(), (const uint8_t *)c16.data() + 64);
    hle_dd_primary_hook();
    CHECK(sc3k_ddraw_bridge_tick() == 1, "mode change presented");
    img = readback(p);
    CHECK(img.w == 16 && block_is(img, 0, 0, 16, 2, 255, 0, 0), "16bpp primary shown as RGB565");

    cfg->fps_cap = 50;
    uint64_t t0 = now_ns();
    int blocks = g_dd.blocks;
    for (int i = 0; i < 6; i++)
        hle_dd_primary_hook();
    double ms = (double)(now_ns() - t0) / 1e6;
    CHECK(ms >= 95.0 && ms < 400.0, "fps cap 50 paces 6 updates over >= 5 intervals (%.1f ms)", ms);
    CHECK(g_dd.blocks - blocks >= 5, "pacing releases the guest machine while asleep");

    char hud[256];
    sc3k_perf_format_hud(hud, sizeof hud);
    CHECK(strstr(hud, "fps") && strstr(hud, "16x2@16"), "hud: %s", hud);
    sc3k_ddraw_bridge_set_presenter(nullptr);
    sc3k_metal_destroy(p);
}

static bool wait_frames(uint64_t n) {
    for (int i = 0; i < 3000; i++) {
        sc3k_perf_stats_t st;
        sc3k_perf_get_stats(&st);
        if (st.frames >= n) return true;
        usleep(1000);
    }
    return false;
}

static uint64_t frames_now(void) {
    sc3k_perf_stats_t st;
    sc3k_perf_get_stats(&st);
    return st.frames;
}

static uint64_t stable_frames(void) {
    uint64_t previous = frames_now();
    int stable_ms = 0;
    for (int i = 0; i < 1000 && stable_ms < 40; i++) {
        usleep(1000);
        uint64_t current = frames_now();
        stable_ms = current == previous ? stable_ms + 1 : 0;
        previous = current;
    }
    return previous;
}

static void test_gpu_thread(void) {
    sc3k_config_t *cfg = sc3k_config_global();
    cfg->fps_cap = 0;
    cfg->dump_frames[0] = 0;
    sc3k_metal_presenter_t *p = sc3k_metal_create(nullptr, 1, SC3K_SCALE_NEAREST);
    sc3k_metal_set_drawable_size(p, 16, 16);
    sc3k_ddraw_bridge_set_presenter(p);
    sc3k_ddraw_bridge_start_gpu_thread();
    sc3k_ddraw_bridge_start_gpu_thread();
    uint64_t n = frames_now();
    CHECK(wait_frames(n + 1), "GPU thread re-presents the last frame for a new presenter");
    CHECK(sc3k_ddraw_bridge_tick() == 0, "tick is a no-op while the GPU thread presents");

    std::vector<uint16_t> c16(8 * 8, 0x07E0);
    g_dd.w = 8, g_dd.h = 8, g_dd.bpp = 16, g_dd.pitch = 16;
    g_dd.px.assign((const uint8_t *)c16.data(), (const uint8_t *)c16.data() + 128);
    n = frames_now();
    hle_dd_primary_hook();
    CHECK(wait_frames(n + 1), "GPU thread presents a new primary");
    Image img = readback(p);
    CHECK(img.w == 16 && block_is(img, 0, 0, 16, 16, 0, 255, 0), "GPU-thread frame content");

    for (int i = 0; i < 20; i++) {
        uint16_t v = (uint16_t)(i & 1 ? 0x001F : 0xF800);
        memcpy(&g_dd.px[(size_t)(i % 8) * 16], &v, 2);
        hle_dd_primary_hook();
    }
    uint8_t sheet[4] = {1, 1, 1, 1};
    sc3k_ddraw_bridge_register_font(3, sheet, 2, 2, 2, 0, 0, nullptr);
    CHECK(wait_frames(n + 1), "font upload completes before glyph synchronization check");
    sc3k_gpu_glyph_t g = {};
    g.src_x = 4, g.src_y = 4, g.src_w = 2, g.src_h = 2, g.atlas_w = 2, g.atlas_h = 2, g.font_id = 3;
    g.fg_rgba = 0xFFFFFFFFu;
    n = stable_frames();
    sc3k_ddraw_bridge_set_glyphs(&g, 1);
    usleep(20000);
    CHECK(frames_now() == n, "glyph overlay waits for its matching primary frame");
    hle_dd_primary_hook();
    CHECK(wait_frames(n + 1), "primary frame publishes its matching glyph overlay");
    usleep(20000);
    img = readback(p);
    bool rows = !img.rgba.empty();
    for (int y = 0; rows && y < 8; y++) {
        bool blue = ((y + 16 < 20 ? y + 16 : y + 8) & 1) != 0;
        rows = px_is(img, 0, y * 2, blue ? 0 : 255, 0, blue ? 255 : 0) && px_is(img, 2, y * 2, 0, 255, 0);
    }
    CHECK(rows, "burst of 20 mailbox snapshots coalesces to the latest rows");
    CHECK(block_is(img, 8, 8, 4, 4, 255, 255, 255), "bridge-registered font + glyphs drawn by the GPU thread");

    n = frames_now();
    sc3k_metal_set_drawable_size(p, 32, 32);
    sc3k_ddraw_bridge_notify_resize();
    CHECK(wait_frames(n + 1), "notify_resize re-presents");
    img = readback(p);
    CHECK(img.w == 32 && block_is(img, 16, 16, 8, 8, 255, 255, 255), "resized frame keeps the glyph overlay");

    sc3k_ddraw_bridge_set_glyphs(nullptr, 0);
    sc3k_ddraw_bridge_stop_gpu_thread();
    sc3k_ddraw_bridge_stop_gpu_thread();
    hle_dd_primary_hook();
    CHECK(sc3k_ddraw_bridge_tick() == 1, "after stop, tick presents synchronously again");
    CHECK(block_is(readback(p), 16, 16, 8, 8, 0, 255, 0), "cleared glyphs gone");
    sc3k_ddraw_bridge_register_font(4, nullptr, 2, 2, 2, 0, 0, nullptr);
    sc3k_ddraw_bridge_register_font(4, sheet, 2, 2, 1, 0, 0, nullptr);
    CHECK(sc3k_ddraw_bridge_tick() == 0, "invalid font registrations are ignored");
    sc3k_ddraw_bridge_set_presenter(nullptr);
    sc3k_metal_destroy(p);
}

int main(int argc, char **argv) {
    @autoreleasepool {
        std::string dir = argc > 1 ? argv[1] : ".";
        test_invalid();
        test_formats();
        test_dirty_and_skip();
        test_scaling();
        test_metalfx_nearest_fallback();
        test_metalfx_ui_split();
        capture_berlin_if_requested();
        test_sharp_and_integer();
        test_ring_dirty();
        test_glyphs();
        test_vector_glyphs();
        test_ppm(dir);
        test_capture();
        test_bridge(dir);
        test_gpu_thread();
        printf("selftest_metal: %d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
}
