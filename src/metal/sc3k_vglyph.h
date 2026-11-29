#ifndef SC3K_VGLYPH_H
#define SC3K_VGLYPH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One .fbf cell: its rect in the sheet and the pen advance, in guest pixels. */
typedef struct {
    int32_t l, t, r, b, adv;
} sc3k_glyph_cell_t;

typedef struct sc3k_vfont sc3k_vfont_t;

/* Matches a vector face to an 8bpp .fbf sheet and fits every glyph to its bitmap ink box. Returns NULL only on
 * bad input; a sheet no face matches (icons, multicolour) still yields a font whose glyphs all report !has. */
sc3k_vfont_t *sc3k_vfont_create(const uint8_t *px8, int w, int h, int pitch, uint8_t key_idx, int is_aa,
                                const sc3k_glyph_cell_t *cells256);
void sc3k_vfont_destroy(sc3k_vfont_t *f);
const char *sc3k_vfont_face(const sc3k_vfont_t *f);
float sc3k_vfont_match(const sc3k_vfont_t *f);
int sc3k_vfont_has(const sc3k_vfont_t *f, int ch);
const sc3k_glyph_cell_t *sc3k_vfont_cell(const sc3k_vfont_t *f, int ch);

/* Coverage of ch's whole cell at sx x sy output pixels per guest pixel, the cell origin phase_x pixels right of
 * output column pad and on row pad. sc3k_vfont_entry_size gives the buffer that holds it. */
void sc3k_vfont_entry_size(const sc3k_vfont_t *f, int ch, float sx, float sy, int pad, int *w, int *h);
int sc3k_vfont_raster(const sc3k_vfont_t *f, int ch, float sx, float sy, float phase_x, int pad, uint8_t *out,
                      int out_w, int out_h);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_VGLYPH_H */
