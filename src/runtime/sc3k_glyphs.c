/* GPU text: every glyph the game draws (GZServiceD DrawGlyph) is recorded against its DirectDraw surface, the
 * records follow the pixels through Blt/BltFast (1:1 copies, the ticker's self-scroll) and die under opaque
 * blits and fills, and the primary's records go to the Metal presenter as sc3k_gpu_glyph_t. Recording runs on the
 * guest thread; a live settings change re-sends the primary from thread 0, so g_glyph_mx guards all state here and
 * thread 0 reads the primary's VA latched by the guest, never guest memory. Lock order: g_glyph_mx, then the
 * bridge's own lock (which never calls back here). */
#include "sc3k_config.h"
#include "sc3k_metal.h"
#include "sc3k_mods.h"
#include "win32hle.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FONTS 16
#define MAX_SURFS 64
#define MAX_RECS 4096
#define KNOWN_SURFS 256

typedef struct {
    uint32_t font, sheet, tab;
    int ok, w, h;
    uint8_t key, aa;
} gfont_t;

typedef struct {
    int32_t x0, y0;  /* the glyph cell's origin on the surface */
    int32_t c[4];    /* the part still visible: left, top, right, bottom */
    uint16_t sx, sy; /* the cell's origin in the font sheet */
    uint32_t font_id, fg, batch;
    uint32_t sum; /* hash of the surface pixels under c once they landed; 0 until then */
    uint8_t aa, key, ch, recheck;
} grec_t;

typedef struct {
    uint32_t surf, used;
    int n, cap, unsummed;
    grec_t *r;
} gsurf_t;

static gfont_t g_fonts[MAX_FONTS];
static int g_nfonts;
static gsurf_t g_surfs[MAX_SURFS];
static uint32_t g_tick, g_batch, g_last_surf;
static int32_t g_last_x, g_last_y;
static int g_installed;
static uint32_t g_primary_surf;
static sc3k_gpu_glyph_t g_out[SC3K_MAX_GPU_GLYPHS];
static pthread_mutex_t g_glyph_mx = PTHREAD_MUTEX_INITIALIZER;

/* SC3K_GLYPH_TRACE=1 (or a line cap): which surfaces gain records and which blits copy them (capped, stderr). */
static int trace_on(void) {
    static long left = -1;
    if (left < 0) {
        const char *e = getenv("SC3K_GLYPH_TRACE");
        const long cap = e ? strtol(e, NULL, 10) : 0;
        left = e ? (cap > 1 ? cap : 4000) : 0;
    }
    if (left <= 0) return 0;
    left--;
    return 1;
}

static gsurf_t *surf_rec(uint32_t surf, int make) {
    int lru = -1;
    for (int i = 0; i < MAX_SURFS; i++)
        if (g_surfs[i].surf == surf) return g_surfs[i].used = ++g_tick, &g_surfs[i];
    if (!make) return NULL;
    for (int i = 0; i < MAX_SURFS; i++) {
        if (!g_surfs[i].surf) {
            lru = i;
            break;
        }
        if (lru < 0 || g_surfs[i].used < g_surfs[lru].used) lru = i;
    }
    g_surfs[lru].surf = surf, g_surfs[lru].n = 0, g_surfs[lru].unsummed = 0, g_surfs[lru].used = ++g_tick;
    return &g_surfs[lru];
}

static grec_t *push_rec(gsurf_t *s) {
    if (s->n < 0 || s->n > s->cap) return NULL;
    if (s->n == s->cap) {
        if (s->cap >= MAX_RECS && s->r) {
            const int k = s->n / 2;
            memmove(s->r, s->r + k, (size_t)(s->n - k) * sizeof *s->r);
            s->n -= k;
        } else {
            const int nc = s->cap ? s->cap * 2 : 64;
            grec_t *p = (grec_t *)realloc(s->r, (size_t)nc * sizeof *p);
            if (!p) return NULL;
            s->r = p, s->cap = nc;
        }
    }
    return &s->r[s->n++];
}

static int32_t imax(int32_t a, int32_t b) {
    return a > b ? a : b;
}
static int32_t imin(int32_t a, int32_t b) {
    return a < b ? a : b;
}

static int rect_empty(const int32_t *r) {
    return r[2] <= r[0] || r[3] <= r[1];
}

/* FNV-1a over the pixels under r; never 0, so 0 can mean "not taken yet". Unreadable or odd formats hash to 1. */
static uint32_t pixel_sum(uint32_t surf, const int32_t *r) {
    uint8_t *px;
    int w, h, pitch, bpp;
    if (!hle_dd_surface_pixels(surf, &px, &w, &h, &pitch, &bpp) || !px || bpp % 8 || bpp < 8 || bpp > 32) return 1u;
    const int32_t l = imax(r[0], 0), t = imax(r[1], 0), rr = imin(r[2], w), b = imin(r[3], h);
    uint32_t hsh = 2166136261u;
    for (int32_t y = t; y < b; y++) {
        const uint8_t *p = px + (size_t)y * (size_t)pitch + (size_t)l * (size_t)(bpp / 8);
        for (size_t i = 0, n = (size_t)(rr > l ? rr - l : 0) * (size_t)(bpp / 8); i < n; i++)
            hsh = (hsh ^ p[i]) * 16777619u;
    }
    return hsh ? hsh : 1u;
}

/* Records are hashed only after their pixels are written: a draw or copy marks the surface, and the next hook call
 * (the guest has finished that write by then) takes the sums. */
static void take_sums(void) {
    for (int i = 0; i < MAX_SURFS; i++) {
        gsurf_t *s = &g_surfs[i];
        if (!s->surf || !s->unsummed) continue;
        int k = 0;
        for (int j = 0; j < s->n; j++) {
            grec_t *g = &s->r[j];
            if (!g->sum)
                g->sum = pixel_sum(s->surf, g->c);
            else if (g->recheck && pixel_sum(s->surf, g->c) != g->sum)
                continue;
            g->recheck = 0;
            s->r[k++] = *g;
        }
        s->n = k;
        s->unsummed = 0;
    }
}

/* SC3U also rewrites surfaces the tracker never sees (Lock + CPU renderer, a surface re-created at a freed VA), so a
 * record whose pixels changed is stale: dropping it only falls back to the game's own bitmap text. */
static void drop_stale(gsurf_t *s, const int32_t *rc) {
    int k = 0;
    for (int i = 0; i < s->n; i++) {
        const grec_t *g = &s->r[i];
        const int hit = rc[0] < g->c[2] && rc[2] > g->c[0] && rc[1] < g->c[3] && rc[3] > g->c[1];
        if (hit && g->sum && pixel_sum(s->surf, g->c) != g->sum) continue;
        s->r[k++] = *g;
    }
    s->n = k;
}

/* A keyed copy leaves key pixels alone, so records under it may survive, be partly painted over, or not: decide
 * from their pixels once the copy has landed. */
static void recheck_under(gsurf_t *s, const int32_t *rc) {
    for (int i = 0; i < s->n; i++) {
        grec_t *g = &s->r[i];
        if (rc[0] < g->c[2] && rc[2] > g->c[0] && rc[1] < g->c[3] && rc[3] > g->c[1]) g->recheck = 1, s->unsummed = 1;
    }
}

/* An opaque cover over rc: records it hides fully go, a side it covers is trimmed off the visible part. */
static void cover(gsurf_t *s, const int32_t *rc) {
    int k = 0;
    for (int i = 0; i < s->n; i++) {
        grec_t *g = &s->r[i];
        int32_t *c = g->c;
        const int inside_x = rc[0] <= c[0] && rc[2] >= c[2], inside_y = rc[1] <= c[1] && rc[3] >= c[3];
        const int hit = rc[0] < c[2] && rc[2] > c[0] && rc[1] < c[3] && rc[3] > c[1];
        if (hit && inside_x && inside_y) continue;
        if (hit && inside_y) {
            if (rc[0] <= c[0])
                c[0] = rc[2];
            else if (rc[2] >= c[2])
                c[2] = rc[0];
        } else if (hit && inside_x) {
            if (rc[1] <= c[1])
                c[1] = rc[3];
            else if (rc[3] >= c[3])
                c[3] = rc[1];
        }
        if (rect_empty(c)) continue;
        if (hit && g->sum) g->sum = pixel_sum(s->surf, c);
        s->r[k++] = *g;
    }
    s->n = k;
}

static int font_index(uint32_t font) {
    const uint32_t sheet = MEM32(font + 0x34u), tab = MEM32(font + 0x14u);
    if (!sheet || !tab) return -1;
    int i = 0;
    while (i < g_nfonts && g_fonts[i].font != font)
        i++;
    if (i < g_nfonts && g_fonts[i].sheet == sheet && g_fonts[i].tab == tab) return g_fonts[i].ok ? i : -1;
    if (i == g_nfonts) {
        if (g_nfonts == MAX_FONTS) return -1;
        g_nfonts++;
    }
    gfont_t *f = &g_fonts[i];
    *f = (gfont_t){font, sheet, tab, 0, 0, 0, 0, 0};
    const uint32_t sub = MEM32(sheet + 0x44u);
    uint8_t *px = NULL;
    int w = 0, h = 0, pitch = 0, bpp = 0;
    if (!sub || !hle_dd_surface_pixels(MEM32(sub + 4u), &px, &w, &h, &pitch, &bpp) || bpp != 8 || w <= 0 || h <= 0)
        return -1;
    int used[256] = {0}, distinct = 0;
    f->key = px[0];
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            used[px[(size_t)y * (size_t)pitch + (size_t)x]] = 1;
    for (int v = 0; v < 256; v++)
        distinct += used[v] && v != f->key;
    f->aa = distinct > 2;
    f->w = w, f->h = h, f->ok = 1;
    sc3k_glyph_cell_t cells[256];
    const int have_cells = hle_vm_readable_bytes(tab) >= 256u * 20u;
    for (uint32_t c = 0; have_cells && c < 256u; c++) {
        const uint32_t e = tab + c * 20u;
        cells[c] = (sc3k_glyph_cell_t){(int32_t)MEM32(e), (int32_t)MEM32(e + 4u), (int32_t)MEM32(e + 8u),
                                       (int32_t)MEM32(e + 12u), (int32_t)MEM32(e + 16u)};
    }
    sc3k_ddraw_bridge_register_font(font, px, w, h, pitch, f->key, f->aa, have_cells ? cells : NULL);
    return i;
}

/* palette font+0x20: 16-bit entries at +0x10, entry 1 the text colour (RGB565) */
static uint32_t text_rgba(uint32_t font) {
    const uint32_t pal = MEM32(font + 0x20u);
    if (!pal || MEM32(pal + 0xCu) != 16u || MEM32(pal + 8u) < 2u || !MEM32(pal + 0x10u)) return 0xFFFFFFFFu;
    const uint32_t c = MEM16(MEM32(pal + 0x10u) + 2u);
    const uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u;
    return 0xFF000000u | ((b << 3 | b >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (r << 3 | r >> 2);
}

static int fill_primary_out_locked(void) {
    int n = 0;
    if (sc3k_config_global()->gpu_glyphs && g_primary_surf) {
        const gsurf_t *s = surf_rec(g_primary_surf, 0);
        for (int i = 0; s && i < s->n && n < SC3K_MAX_GPU_GLYPHS; i++) {
            const grec_t *g = &s->r[i];
            if (g->c[0] < 0 || g->c[1] < 0) continue;
            sc3k_gpu_glyph_t *o = &g_out[n++];
            memset(o, 0, sizeof *o);
            o->src_x = (uint16_t)g->c[0], o->src_y = (uint16_t)g->c[1];
            o->src_w = (uint16_t)(g->c[2] - g->c[0]), o->src_h = (uint16_t)(g->c[3] - g->c[1]);
            o->atlas_x = (uint16_t)(g->sx + (g->c[0] - g->x0)), o->atlas_y = (uint16_t)(g->sy + (g->c[1] - g->y0));
            o->atlas_w = o->src_w, o->atlas_h = o->src_h;
            o->font_id = g->font_id, o->fg_rgba = g->fg, o->is_aa = g->aa, o->key_idx = g->key;
            o->flags = (uint16_t)(SC3K_GLYPH_HAS_CHAR | g->ch);
        }
    }
    return n;
}

static void push_primary_locked(void) {
    sc3k_ddraw_bridge_set_glyphs(g_out, fill_primary_out_locked());
}

/* The same text keyed onto the same place every frame must not stack up copies of itself. */
static int has_rec(const gsurf_t *s, const grec_t *g) {
    for (int i = 0; i < s->n; i++) {
        const grec_t *h = &s->r[i];
        if (h->x0 == g->x0 && h->y0 == g->y0 && h->sx == g->sx && h->sy == g->sy && h->font_id == g->font_id &&
            !memcmp(h->c, g->c, sizeof h->c))
            return 1;
    }
    return 0;
}

static void copy_recs(gsurf_t *ds, const gsurf_t *ss, const int32_t *src, int32_t ox, int32_t oy, const int32_t *dst) {
    const int n = ss->n;
    grec_t *tmp = n ? (grec_t *)malloc((size_t)n * sizeof *tmp) : NULL;
    if (n && !tmp) return;
    if (n) memcpy(tmp, ss->r, (size_t)n * sizeof *tmp);
    for (int i = 0; i < n; i++) {
        grec_t g = tmp[i];
        g.x0 += ox, g.y0 += oy;
        g.c[0] = imax(imax(g.c[0], src[0]) + ox, dst[0]);
        g.c[1] = imax(imax(g.c[1], src[1]) + oy, dst[1]);
        g.c[2] = imin(imin(g.c[2], src[2]) + ox, dst[2]);
        g.c[3] = imin(imin(g.c[3], src[3]) + oy, dst[3]);
        if (rect_empty(g.c) || has_rec(ds, &g)) continue;
        g.sum = 0, g.recheck = 0;
        grec_t *r = push_rec(ds);
        if (r) *r = g, ds->unsummed = 1;
    }
    free(tmp);
}

/* Called before the blit writes, so for a self-copy the source still holds what is about to be copied. */
static int src_key_free(uint32_t src, const uint32_t *key, int32_t l, int32_t t, int32_t r, int32_t b) {
    uint8_t *px;
    int w, h, pitch, bpp;
    if (!hle_dd_surface_pixels(src, &px, &w, &h, &pitch, &bpp) || !px || (bpp != 8 && bpp != 16) || l < 0 || t < 0 ||
        r > w || b > h || r <= l || b <= t)
        return 0;
    const uint32_t lo = key[0], hi = key[1];
    for (int32_t y = t; y < b; y++) {
        const uint8_t *row = px + (size_t)y * (size_t)pitch;
        for (int32_t x = l; x < r; x++) {
            const uint32_t v = bpp == 8 ? row[x] : (uint32_t)((const uint16_t *)(const void *)row)[x];
            if (v >= lo && v <= hi) return 0;
        }
    }
    return 1;
}

/* A keyed copy still overwrites every pixel whose source is not the key. The ticker scrolls its opaque strip with a
 * keyed self-Blt; treating that as transparent left each step's records behind and the overlay smeared. */
static void cover_keyed(gsurf_t *ds, uint32_t src, const uint32_t *key, const int32_t *drc, int32_t ox, int32_t oy) {
    const int n = ds->n;
    int32_t (*hit)[4] = n ? malloc((size_t)n * sizeof *hit) : NULL;
    if (!hit) return;
    int k = 0;
    for (int i = 0; i < n; i++) {
        const int32_t *c = ds->r[i].c;
        const int32_t l = imax(c[0], drc[0]), t = imax(c[1], drc[1]), r = imin(c[2], drc[2]), b = imin(c[3], drc[3]);
        if (r > l && b > t && src_key_free(src, key, l - ox, t - oy, r - ox, b - oy))
            hit[k][0] = l, hit[k][1] = t, hit[k][2] = r, hit[k][3] = b, k++;
    }
    for (int i = 0; i < k; i++)
        cover(ds, hit[i]);
    free(hit);
}

static void glyph_blt_locked(uint32_t dst, int dl, int dt, int dr, int db, uint32_t src, int sl, int st, int sr, int sb,
                             int keyed, const uint32_t *key, int is_fill) {
    const int32_t drc[4] = {dl, dt, dr, db}, src_rc[4] = {sl, st, sr, sb};
    gsurf_t *ds = surf_rec(dst, 0);
    gsurf_t *ss = src ? surf_rec(src, 0) : NULL;
    const int one_to_one = !is_fill && dr - dl == sr - sl && db - dt == sb - st;
    if (one_to_one && ss && ss->n) drop_stale(ss, src_rc);
    if (!ds && !(one_to_one && ss && ss->n)) return;
    if (!ds) ds = surf_rec(dst, 1);
    if (ss == ds && one_to_one) {
        gsurf_t moved = {0, 0, 0, 0, 0, NULL};
        copy_recs(&moved, ss, src_rc, dl - sl, dt - st, drc);
        if (!keyed)
            cover(ds, drc);
        else
            cover_keyed(ds, src, key, drc, dl - sl, dt - st), recheck_under(ds, drc);
        for (int i = 0; i < moved.n; i++) {
            grec_t *r = push_rec(ds);
            if (r) *r = moved.r[i], ds->unsummed = 1;
        }
        free(moved.r);
    } else {
        if (is_fill || !keyed)
            cover(ds, drc);
        else
            recheck_under(ds, drc);
        if (keyed && !is_fill && one_to_one) cover_keyed(ds, src, key, drc, dl - sl, dt - st);
        if (one_to_one && ss && ss->n) copy_recs(ds, ss, src_rc, dl - sl, dt - st, drc);
    }
    if (ss && ss->n && trace_on())
        fprintf(stderr, "[glyph] blt %08X(%d,%d,%d,%d) -> %08X(%d,%d,%d,%d) keyed=%d 1:1=%d src_recs=%d dst_recs=%d\n",
                src, sl, st, sr, sb, dst, dl, dt, dr, db, keyed, one_to_one, ss->n, ds->n);
}

static void glyph_blt(uint32_t dst, int dl, int dt, int dr, int db, uint32_t src, int sl, int st, int sr, int sb,
                      int keyed, uint32_t key_lo, uint32_t key_hi, int is_fill) {
    const uint32_t key[2] = {key_lo, key_hi < key_lo ? key_lo : key_hi};
    const uint32_t primary = hle_dd_primary_surface_va();
    pthread_mutex_lock(&g_glyph_mx);
    g_primary_surf = primary;
    take_sums();
    glyph_blt_locked(dst, dl, dt, dr, db, src, sl, st, sr, sb, keyed, key, is_fill);
    if (dst == primary) push_primary_locked();
    pthread_mutex_unlock(&g_glyph_mx);
}

void sc3k_glyphs_init(void) {
    pthread_mutex_lock(&g_glyph_mx);
    if (!g_installed) {
        g_installed = 1;
        hle_dd_glyph_blt_hook = glyph_blt;
    }
    pthread_mutex_unlock(&g_glyph_mx);
}

void sc3k_glyphs_on_primary_present(void) {
    pthread_mutex_lock(&g_glyph_mx);
    if (g_installed) push_primary_locked();
    pthread_mutex_unlock(&g_glyph_mx);
}

void sc3k_glyphs_capture_world_view(uint32_t iso_va) {
    if (!iso_va || hle_vm_readable_bytes(iso_va) < 0x28u) return;
    const uint32_t w = MEM32(iso_va + 0x20u), h = MEM32(iso_va + 0x24u);
    if (!w || !h || w > 16384u || h > 16384u) return;
    sc3k_ddraw_bridge_set_world_view((int)w, (int)h);
}

static void record_draw_locked(uint32_t font_va, uint32_t raster_va, int32_t x, int32_t y, uint32_t ch) {
    const uint32_t sub = MEM32(raster_va + 0x44u);
    const uint32_t surf = sub ? MEM32(sub + 4u) : 0;
    uint8_t *px;
    int sw, sh, sp, sb;
    if (!surf || !hle_dd_surface_pixels(surf, &px, &sw, &sh, &sp, &sb)) return;
    const int fi = font_index(font_va);
    if (fi < 0) return;
    const gfont_t *f = &g_fonts[fi];
    const uint32_t cell = f->tab + (ch & 0xFFu) * 20u;
    const int32_t l = (int32_t)MEM32(cell), t = (int32_t)MEM32(cell + 4u);
    const int32_t r = (int32_t)MEM32(cell + 8u), b = (int32_t)MEM32(cell + 12u);
    if (l < 0 || t < 0 || r > f->w || b > f->h || r <= l || b <= t) return;
    if (surf != g_last_surf || y != g_last_y || x < g_last_x) g_batch++;
    g_last_surf = surf, g_last_x = x, g_last_y = y;
    gsurf_t *s = surf_rec(surf, 1);
    const int32_t rc[4] = {x, y, x + (r - l), y + (b - t)};
    int k = 0;
    for (int i = 0; i < s->n; i++) {
        const grec_t *g = &s->r[i];
        if (g->batch != g_batch && rc[0] < g->c[2] && rc[2] > g->c[0] && rc[1] < g->c[3] && rc[3] > g->c[1]) continue;
        s->r[k++] = *g;
    }
    s->n = k;
    grec_t *g = push_rec(s);
    if (!g) return;
    *g = (grec_t){rc[0],
                  rc[1],
                  {rc[0], rc[1], rc[2], rc[3]},
                  (uint16_t)l,
                  (uint16_t)t,
                  font_va,
                  text_rgba(font_va),
                  g_batch,
                  0,
                  f->aa,
                  f->key,
                  (uint8_t)ch,
                  0};
    s->unsummed = 1;
    if (trace_on())
        fprintf(stderr, "[glyph] draw '%c' on %08X (%dx%d) at %d,%d recs=%d\n",
                (int)(ch & 0x7Fu) >= 32 ? (int)(ch & 0x7Fu) : '?', surf, sw, sh, x, y, s->n);
    if (surf == g_primary_surf) push_primary_locked();
}

void sc3k_glyphs_record_draw(uint32_t font_va, uint32_t raster_va, int32_t x, int32_t y, uint32_t ch) {
    if (!sc3k_config_global()->gpu_glyphs || !font_va || !raster_va) return;
    sc3k_glyphs_init();
    const uint32_t primary = hle_dd_primary_surface_va();
    pthread_mutex_lock(&g_glyph_mx);
    g_primary_surf = primary;
    take_sums();
    record_draw_locked(font_va, raster_va, x, y, ch);
    pthread_mutex_unlock(&g_glyph_mx);
}
