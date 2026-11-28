#ifndef SC3K_METAL_H
#define SC3K_METAL_H

#include "sc3k_config.h"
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

sc3k_metal_presenter_t *sc3k_metal_create(void *ca_metal_layer_or_null, int headless, sc3k_scale_mode_t scale_mode);
void sc3k_metal_destroy(sc3k_metal_presenter_t *p);

void sc3k_metal_set_scale_mode(sc3k_metal_presenter_t *p, sc3k_scale_mode_t mode);
void sc3k_metal_set_drawable_size(sc3k_metal_presenter_t *p, int width_px, int height_px);
void sc3k_metal_set_palette(sc3k_metal_presenter_t *p, const uint32_t *xrgb256);

/* Uploads source framebuffer and renders to CAMetalLayer or offscreen target.
 * dirty_w <= 0 uploads the full surface; matching frame_seq skips re-upload. */
int sc3k_metal_upload_and_present(sc3k_metal_presenter_t *p, const void *pixels, int width, int height, int pitch_bytes,
                                  sc3k_pixel_fmt_t fmt, uint32_t frame_seq, int dirty_x, int dirty_y, int dirty_w,
                                  int dirty_h);

int sc3k_metal_readback_rgba8(sc3k_metal_presenter_t *p, uint8_t *out_rgba, int max_bytes, int *out_w, int *out_h);
int sc3k_metal_dump_ppm(sc3k_metal_presenter_t *p, const char *path);

const char *sc3k_metal_device_name(sc3k_metal_presenter_t *p);
int sc3k_metal_has_metalfx(sc3k_metal_presenter_t *p);

/* Connects win32hle DirectDraw primary surface state to Metal presentation */
void sc3k_ddraw_bridge_set_presenter(sc3k_metal_presenter_t *p);
int sc3k_ddraw_bridge_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_METAL_H */
