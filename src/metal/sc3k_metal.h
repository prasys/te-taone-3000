#ifndef SC3K_METAL_H
#define SC3K_METAL_H

#include "sc3k_config.h"
#include "sc3k_vglyph.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SC3K_FMT_RGB565 = 0,
    SC3K_FMT_RGB555 = 1,
    SC3K_FMT_INDEX8 = 2,
    SC3K_FMT_XRGB8888 = 3,
} sc3k_pixel_fmt_t;

typedef struct sc3k_metal_presenter sc3k_metal_presenter_t;

#define SC3K_MAX_GPU_GLYPHS 4096

/* fg_rgba packs R | (G << 8) | (B << 16) | (A << 24) (0xAABBGGRR, low byte red). With SC3K_GLYPH_HAS_CHAR set,
 * the low byte of flags is the character, which lets the presenter swap in a vector glyph. */
#define SC3K_GLYPH_HAS_CHAR 0x100u
typedef struct {
    uint16_t src_x, src_y, src_w, src_h;
    uint16_t atlas_x, atlas_y, atlas_w, atlas_h;
    uint32_t font_id;
    uint32_t fg_rgba;
    uint8_t is_aa;
    uint8_t key_idx;
    uint16_t flags;
} sc3k_gpu_glyph_t;

sc3k_metal_presenter_t *sc3k_metal_create(void *ca_metal_layer_or_null, int headless, sc3k_scale_mode_t scale_mode);
void sc3k_metal_destroy(sc3k_metal_presenter_t *p);

void sc3k_metal_set_scale_mode(sc3k_metal_presenter_t *p, sc3k_scale_mode_t mode);
void sc3k_metal_set_sharpness(sc3k_metal_presenter_t *p, float sharpness);
void sc3k_metal_set_drawable_size(sc3k_metal_presenter_t *p, int width_px, int height_px);
void sc3k_metal_set_world_view(sc3k_metal_presenter_t *p, int width_px, int height_px);
void sc3k_metal_set_palette(sc3k_metal_presenter_t *p, const uint32_t *xrgb256);
void sc3k_metal_get_viewport(sc3k_metal_presenter_t *p, int *vx, int *vy, int *vw, int *vh);
/* cells256 (nullable) is the sheet's .fbf cell table; without it the font is only ever drawn as bitmaps. */
int sc3k_metal_register_font_sheet(sc3k_metal_presenter_t *p, uint32_t font_id, const uint8_t *pixels_8bit, int w,
                                   int h, int pitch, uint8_t key_idx, int is_aa, const sc3k_glyph_cell_t *cells256);
void sc3k_metal_set_vector_glyphs(sc3k_metal_presenter_t *p, int enabled);
void sc3k_metal_set_glyph_overlay(sc3k_metal_presenter_t *p, const sc3k_gpu_glyph_t *glyphs, int count);

/* Uploads source framebuffer and renders to CAMetalLayer or offscreen target.
 * dirty_w <= 0 uploads the full surface; matching frame_seq skips re-upload. */
int sc3k_metal_upload_and_present(sc3k_metal_presenter_t *p, const void *pixels, int width, int height, int pitch_bytes,
                                  sc3k_pixel_fmt_t fmt, uint32_t frame_seq, int dirty_x, int dirty_y, int dirty_w,
                                  int dirty_h);

int sc3k_metal_readback_rgba8(sc3k_metal_presenter_t *p, uint8_t *out_rgba, int max_bytes, int *out_w, int *out_h);
int sc3k_metal_dump_ppm(sc3k_metal_presenter_t *p, const char *path);
/* The last frame as the window shows it (scale mode, sharpening, vector text) without the letterbox bars, as
 * malloc'd RGBA8 the caller frees; NULL before the first frame. Any thread. */
uint8_t *sc3k_metal_capture_rgba8(sc3k_metal_presenter_t *p, int *out_w, int *out_h);

const char *sc3k_metal_device_name(sc3k_metal_presenter_t *p);
int sc3k_metal_has_metalfx(sc3k_metal_presenter_t *p);

/* Connects win32hle DirectDraw primary surface state to Metal presentation */
void sc3k_ddraw_bridge_set_presenter(sc3k_metal_presenter_t *p);
int sc3k_ddraw_bridge_tick(void);
void sc3k_ddraw_bridge_start_gpu_thread(void);
void sc3k_ddraw_bridge_stop_gpu_thread(void);
void sc3k_ddraw_bridge_notify_resize(void);
void sc3k_ddraw_bridge_register_font(uint32_t font_id, const uint8_t *px8, int w, int h, int pitch, uint8_t key_idx,
                                     int is_aa, const sc3k_glyph_cell_t *cells256);
void sc3k_ddraw_bridge_set_glyphs(const sc3k_gpu_glyph_t *glyphs, int count);
void sc3k_ddraw_bridge_set_world_view(int width_px, int height_px);
void sc3k_ddraw_bridge_set_fps_cap(int cap);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_METAL_H */
