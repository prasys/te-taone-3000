#include "sc3k_config.h"
#include "sc3k_runtime.h"
#include "win32hle.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* SC3U's Win32 surface that the SDL3 build of win32hle lacks (gdidc.c,
 * dsound.c, screen.c are SDL2 and excluded): GDI DCs and fonts, cursors from
 * .cur files, scroll bars, IMM32, an offline WSOCK32, MSVCRT's never-taken
 * W/console KERNEL32 paths, and the C:\SC3K\Apps install path. */

#define ERROR_CALL_NOT_IMPLEMENTED 120u
#define INVALID_HANDLE 0xFFFFFFFFu

/* ---- paths ----
 * The guest sees C:\SC3K\Apps. C: is a real directory under the user dir
 * holding an SC3K link to the game, and is also the overlay base, so every
 * write the guest makes below C:\ (saves, caches, .ini) lands in
 * <user>/overlay and the game directory is only ever read. */
static int is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static void make_dir(const char *p) {
    if (mkdir(p, 0755) != 0 && errno != EEXIST) fprintf(stderr, "[sc3k] mkdir %s: %s\n", p, strerror(errno));
}

static void make_link(const char *target, const char *at) {
    char cur[1024];
    ssize_t n = readlink(at, cur, sizeof cur - 1);
    if (n >= 0) {
        cur[n] = 0;
        if (!strcmp(cur, target)) return;
        unlink(at);
    }
    if (symlink(target, at) != 0) fprintf(stderr, "[sc3k] symlink %s -> %s: %s\n", at, target, strerror(errno));
}

static void map_paths(void) {
    const char *game = sc3k_game_dir(), *user = sc3k_user_dir();
    if (!game || !user || !game[0] || !user[0]) return;
    char gabs[1024], drive[1024], sc3k[1100], apps[1200], overlay[1024];
    if (!realpath(game, gabs)) snprintf(gabs, sizeof gabs, "%s", game);
    snprintf(drive, sizeof drive, "%s/drive_c", user);
    snprintf(sc3k, sizeof sc3k, "%s/SC3K", drive);
    snprintf(overlay, sizeof overlay, "%s/overlay", user);
    make_dir(user);
    make_dir(drive);
    make_dir(overlay);
    snprintf(apps, sizeof apps, "%s/Apps", gabs);
    if (is_dir(apps)) {
        make_link(gabs, sc3k);
    } else {
        make_dir(sc3k);
        snprintf(apps, sizeof apps, "%s/Apps", sc3k);
        make_link(gabs, apps);
    }
    hle_set_drive('C', drive);
    hle_set_overlay(drive, overlay);
    snprintf(apps, sizeof apps, "%s/Apps", sc3k);
    if (chdir(apps) != 0) fprintf(stderr, "[sc3k] chdir %s: %s\n", apps, strerror(errno));
}

/* ---- MSVCRT's KERNEL32 imports on paths SC3K never takes ----
 * A stdcall stub must purge its own arguments, so each carries its count. */
#define FAIL_STUB(fn, argc, rv)                                                                                        \
    static void fn(void) {                                                                                             \
        hle_set_last_error(ERROR_CALL_NOT_IMPLEMENTED);                                                                \
        RET(rv, argc);                                                                                                 \
    }
FAIL_STUB(f_Beep, 2, 0)
FAIL_STUB(f_CreateDirectoryW, 2, 0)
FAIL_STUB(f_CreateFileW, 7, INVALID_HANDLE)
FAIL_STUB(f_CreatePipe, 4, 0)
FAIL_STUB(f_CreateProcessW, 10, 0)
FAIL_STUB(f_DeleteFileW, 1, 0)
FAIL_STUB(f_FindFirstFileW, 2, INVALID_HANDLE)
FAIL_STUB(f_FindNextFileW, 2, 0)
FAIL_STUB(f_GetCommandLineW, 0, 0)
FAIL_STUB(f_GetCurrentDirectoryW, 2, 0)
FAIL_STUB(f_GetDriveTypeW, 1, 0)
FAIL_STUB(f_GetFileAttributesW, 1, INVALID_HANDLE)
FAIL_STUB(f_GetFullPathNameW, 4, 0)
FAIL_STUB(f_GetModuleFileNameW, 3, 0)
FAIL_STUB(f_HeapCompact, 2, 0)
FAIL_STUB(f_HeapWalk, 2, 0)
FAIL_STUB(f_MoveFileW, 2, 0)
FAIL_STUB(f_PeekNamedPipe, 6, 0)
FAIL_STUB(f_ReadConsoleA, 5, 0)
FAIL_STUB(f_RemoveDirectoryW, 1, 0)
FAIL_STUB(f_SetCurrentDirectoryW, 1, 0)
FAIL_STUB(f_SetEnvironmentVariableW, 2, 0)
FAIL_STUB(f_SetFileAttributesW, 2, 0)
FAIL_STUB(f_SetLocalTime, 1, 0)

/* ---- GDI objects ----
 * Host-side records behind 0x0DC1xxxx handles. A DC draws into a selected
 * bitmap or a DirectDraw surface's pixels (hle_gdi_surface_dc). SC3K draws
 * its UI text from its own .fbf sheets; GDI text here keeps metrics exact and
 * fills opaque backgrounds, but draws no glyphs. */
enum { GO_DC = 1, GO_BITMAP, GO_FONT, GO_PALETTE, GO_STOCK };
#define GDI_BASE 0x0DC10000u
#define GDI_MAX 4096
#define OPAQUE 2
#define ETO_OPAQUE 2u
#define CLR_INVALID 0xFFFFFFFFu

typedef struct {
    int type, stock, temp;
    uint32_t bitmap, font, palette, text_color, bk_color;
    int bk_mode, map_mode;
    uint8_t *px;
    int w, h, pitch, bpp, bottom_up, dib;
    int height, weight, italic;
    uint32_t pal[256];
    int npal;
} gobj_t;

static gobj_t *g_obj[GDI_MAX];
static uint32_t g_stock[20];

static uint32_t obj_new(int type) {
    for (int i = 1; i < GDI_MAX; i++)
        if (!g_obj[i]) {
            g_obj[i] = (gobj_t *)calloc(1, sizeof(gobj_t));
            g_obj[i]->type = type;
            return GDI_BASE + 4u * (uint32_t)i;
        }
    return 0;
}

static gobj_t *obj(uint32_t h, int type) {
    uint32_t i = (h - GDI_BASE) / 4u;
    if (h < GDI_BASE || (h & 3u) || i >= GDI_MAX || !g_obj[i]) return NULL;
    return type && g_obj[i]->type != type ? NULL : g_obj[i];
}

static void obj_free(uint32_t h) {
    uint32_t i = (h - GDI_BASE) / 4u;
    free(g_obj[i]);
    g_obj[i] = NULL;
}

static uint32_t font_new(int height, int weight, int italic) {
    uint32_t h = obj_new(GO_FONT);
    gobj_t *f = obj(h, GO_FONT);
    if (!f) return 0;
    f->height = height < 0 ? -height : height ? height : 16;
    f->weight = weight ? weight : 400;
    f->italic = italic;
    return h;
}

static uint32_t stock(uint32_t i) {
    if (i >= sizeof g_stock / sizeof *g_stock) return 0;
    if (g_stock[i]) return g_stock[i];
    uint32_t h =
        i >= 10 && i <= 17 && i != 15 ? font_new(i == 17 ? 13 : 16, 400, 0) : obj_new(i == 15 ? GO_PALETTE : GO_STOCK);
    gobj_t *o = obj(h, 0);
    if (o) o->stock = 1;
    return g_stock[i] = h;
}

static uint32_t dc_new(uint8_t *px, int w, int h, int pitch, int bpp) {
    uint32_t hdc = obj_new(GO_DC);
    gobj_t *d = obj(hdc, GO_DC);
    if (!d) return 0;
    d->px = px, d->w = w, d->h = h, d->pitch = pitch, d->bpp = bpp ? bpp : 16;
    d->font = stock(13);
    d->palette = stock(15);
    d->text_color = 0, d->bk_color = 0xFFFFFFu, d->bk_mode = OPAQUE, d->map_mode = 1;
    return hdc;
}

uint32_t hle_gdi_surface_dc(uint8_t *px, int w, int h, int pitch, int bpp) {
    uint32_t hdc = dc_new(px, w, h, pitch, bpp);
    gobj_t *d = obj(hdc, GO_DC);
    if (d) d->temp = 1;
    return hdc;
}
void hle_gdi_release_dc(uint32_t hdc) {
    gobj_t *d = obj(hdc, GO_DC);
    if (d && d->temp) obj_free(hdc);
}
uint32_t hle_gdi_window_dc(void) {
    return 0;
}
/* The guest's desktop is the start size, so hle_dd_modes enumerates it and SC3U accepts -r<W>x<H>. */
static int g_desk_w, g_desk_h;
int hle_screen_desktop(int *w, int *h) {
    if (w) *w = g_desk_w;
    if (h) *h = g_desk_h;
    return g_desk_w > 0;
}

uint32_t hle_gdi_make_dib(int w, int h, int bpp, uint8_t *bits, int topdown, const uint32_t *ctab, int ncolors,
                          int is555) {
    (void)is555;
    uint32_t hb = obj_new(GO_BITMAP);
    gobj_t *b = obj(hb, GO_BITMAP);
    if (!b) return 0;
    b->px = bits, b->w = w, b->h = h, b->bpp = bpp, b->pitch = (w * bpp + 31) / 32 * 4;
    b->bottom_up = !topdown, b->dib = 1;
    b->npal = ctab ? (ncolors > 256 ? 256 : ncolors) : 0;
    if (b->npal) memcpy(b->pal, ctab, (size_t)b->npal * 4u);
    return hb;
}
int hle_gdi_dib_delete(uint32_t h);

static uint8_t *row_of(const gobj_t *d, int y) {
    return d->px + (size_t)(d->bottom_up ? d->h - 1 - y : y) * (size_t)d->pitch;
}

static uint32_t to_pixel(const gobj_t *d, uint32_t c) {
    uint32_t r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
    if (d->bpp == 16) return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
    if (d->bpp >= 24) return r << 16 | g << 8 | b;
    return 0;
}

static void fill_rect(const gobj_t *d, int l, int t, int r, int b, uint32_t color) {
    if (!d->px) return;
    l = l < 0 ? 0 : l, t = t < 0 ? 0 : t, r = r > d->w ? d->w : r, b = b > d->h ? d->h : b;
    uint32_t px = to_pixel(d, color);
    int bytes = d->bpp / 8;
    for (int y = t; y < b; y++) {
        uint8_t *row = row_of(d, y);
        for (int x = l; x < r; x++)
            memcpy(row + x * bytes, &px, (size_t)(bytes ? bytes : 1));
    }
}

static const gobj_t *dc_font(uint32_t hdc) {
    const gobj_t *d = obj(hdc, GO_DC);
    const gobj_t *f = d ? obj(d->font, GO_FONT) : NULL;
    return f ? f : obj(stock(13), GO_FONT);
}
static int char_width(const gobj_t *f, uint32_t c) {
    int w = (f->height + 1) / 2 + (f->weight >= 700 ? 1 : 0);
    return c < 32 ? 0 : w < 1 ? 1 : w;
}

static void g_CreateCompatibleDC(void) {
    RET(dc_new(NULL, 1, 1, 2, 16), 1);
}
static void g_DeleteDC(void) {
    if (!obj(A32(0), GO_DC)) RET(0, 1);
    obj_free(A32(0));
    RET(1, 1);
}
static void g_CreateCompatibleBitmap(void) {
    int w = (int)A32(1), h = (int)A32(2);
    const gobj_t *d = obj(A32(0), GO_DC);
    int bpp = d && d->bpp > 8 ? d->bpp : 16;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) RET(0, 3);
    uint32_t hb = obj_new(GO_BITMAP);
    gobj_t *b = obj(hb, GO_BITMAP);
    if (!b) RET(0, 3);
    b->w = w, b->h = h, b->bpp = bpp, b->pitch = (w * bpp + 31) / 32 * 4;
    b->px = (uint8_t *)hle_alloc((uint32_t)(b->pitch * h));
    RET(hb, 3);
}
static void g_SelectObject(void) {
    gobj_t *d = obj(A32(0), GO_DC), *o = obj(A32(1), 0);
    if (!d || !o) RET(0, 2);
    uint32_t prev = 0;
    if (o->type == GO_BITMAP) {
        prev = d->bitmap, d->bitmap = A32(1);
        d->px = o->px, d->w = o->w, d->h = o->h, d->pitch = o->pitch, d->bpp = o->bpp, d->bottom_up = o->bottom_up;
    } else if (o->type == GO_FONT) {
        prev = d->font, d->font = A32(1);
    } else {
        prev = stock(o->type == GO_PALETTE ? 15 : 0);
    }
    RET(prev ? prev : stock(0), 2);
}
static void g_DeleteObject(void) {
    gobj_t *o = obj(A32(0), 0);
    if (!o || o->type == GO_DC) RET(0, 1);
    if (o->stock) RET(1, 1);
    if (o->type == GO_BITMAP && o->dib) hle_gdi_dib_delete(A32(0));
    if (o->type == GO_BITMAP && !o->dib) hle_free(o->px);
    obj_free(A32(0));
    RET(1, 1);
}
static void g_GetStockObject(void) {
    RET(stock(A32(0)), 1);
}

/* CreateFontA(height, width, esc, orient, weight, italic, underline, strike, charset, out, clip, quality, pitch, face) */
static void g_CreateFontA(void) {
    RET(font_new((int)A32(0), (int)A32(4), (int)A32(5)), 14);
}
/* LOGFONTA: lfHeight +0, lfWeight +16, lfItalic +20 */
static void g_CreateFontIndirectA(void) {
    uint32_t lf = A32(0);
    RET(lf ? font_new((int)MEM32(lf), (int)MEM32(lf + 16), MEM8(lf + 20)) : 0u, 1);
}
/* TEXTMETRICA: 11 LONGs, 4 chars, 5 bytes (56 bytes) */
static void g_GetTextMetricsA(void) {
    const gobj_t *f = dc_font(A32(0));
    uint32_t tm = A32(1);
    if (!tm || !f) RET(0, 2);
    memset(hle_ptr(tm), 0, 56);
    int h = f->height, asc = h * 4 / 5, aw = char_width(f, 'x');
    int32_t v[11] = {h, asc, h - asc, 0, 0, aw, aw, f->weight, 0, 96, 96};
    memcpy(hle_ptr(tm), v, sizeof v);
    MEM8(tm + 44) = 32, MEM8(tm + 45) = 255, MEM8(tm + 46) = '?', MEM8(tm + 47) = 32;
    MEM8(tm + 48) = (uint8_t)f->italic, MEM8(tm + 51) = 0x30;
    RET(1, 2);
}
static void g_GetCharWidthA(void) {
    const gobj_t *f = dc_font(A32(0));
    uint32_t first = A32(1), last = A32(2), out = A32(3);
    if (!f || !out || last < first || last > 0xFFFFu) RET(0, 4);
    for (uint32_t c = first; c <= last; c++)
        MEM32(out + 4 * (c - first)) = (uint32_t)char_width(f, c);
    RET(1, 4);
}
/* ABC: int abcA, UINT abcB, int abcC */
static void g_GetCharABCWidthsA(void) {
    const gobj_t *f = dc_font(A32(0));
    uint32_t first = A32(1), last = A32(2), out = A32(3);
    if (!f || !out || last < first || last > 0xFFFFu) RET(0, 4);
    for (uint32_t c = first; c <= last; c++) {
        uint32_t e = out + 12 * (c - first);
        MEM32(e) = 0, MEM32(e + 4) = (uint32_t)char_width(f, c), MEM32(e + 8) = 0;
    }
    RET(1, 4);
}
static int text_width(uint32_t hdc, const char *s, int n) {
    const gobj_t *f = dc_font(hdc);
    int w = 0;
    for (int i = 0; s && i < n; i++)
        w += char_width(f, (uint8_t)s[i]);
    return w;
}
static void g_TextOutA(void) {
    gobj_t *d = obj(A32(0), GO_DC);
    if (!d) RET(0, 5);
    int x = (int)A32(1), y = (int)A32(2), n = (int)A32(4);
    if (d->bk_mode == OPAQUE)
        fill_rect(d, x, y, x + text_width(A32(0), ASTR(3), n), y + dc_font(A32(0))->height, d->bk_color);
    RET(1, 5);
}
/* ExtTextOutA(hdc, x, y, options, rect, str, n, dx) */
static void g_ExtTextOutA(void) {
    gobj_t *d = obj(A32(0), GO_DC);
    uint32_t r = A32(4);
    if (!d) RET(0, 8);
    if ((A32(3) & ETO_OPAQUE) && r)
        fill_rect(d, (int)MEM32(r), (int)MEM32(r + 4), (int)MEM32(r + 8), (int)MEM32(r + 12), d->bk_color);
    RET(1, 8);
}
static uint32_t dc_set(uint32_t hdc, int which, uint32_t v) {
    gobj_t *d = obj(hdc, GO_DC);
    if (!d) return which == 0 || which == 1 ? CLR_INVALID : 0;
    uint32_t *f = which == 0 ? &d->text_color : which == 1 ? &d->bk_color : NULL;
    int *i = which == 2 ? &d->bk_mode : which == 3 ? &d->map_mode : NULL;
    uint32_t prev = f ? *f : (uint32_t)*i;
    if (f)
        *f = v & 0xFFFFFFu;
    else
        *i = (int)v;
    return prev;
}
static void g_SetTextColor(void) {
    RET(dc_set(A32(0), 0, A32(1)), 2);
}
static void g_SetBkColor(void) {
    RET(dc_set(A32(0), 1, A32(1)), 2);
}
static void g_SetBkMode(void) {
    RET(dc_set(A32(0), 2, A32(1)), 2);
}
static void g_SetMapMode(void) {
    RET(dc_set(A32(0), 3, A32(1)), 2);
}
static void g_GetPixel(void) {
    const gobj_t *d = obj(A32(0), GO_DC);
    int x = (int)A32(1), y = (int)A32(2);
    if (!d || !d->px || x < 0 || y < 0 || x >= d->w || y >= d->h) RET(CLR_INVALID, 3);
    const uint8_t *p = row_of(d, y) + x * (d->bpp / 8);
    uint32_t c = 0;
    if (d->bpp == 16) {
        uint32_t v = (uint32_t)p[0] | (uint32_t)p[1] << 8;
        c = (v >> 11) << 3 | ((v >> 5) & 63u) << 2 << 8 | (v & 31u) << 3 << 16;
    } else if (d->bpp >= 24) {
        c = (uint32_t)p[2] | (uint32_t)p[1] << 8 | (uint32_t)p[0] << 16;
    } else if (d->bpp == 8) {
        const gobj_t *b = obj(d->bitmap, GO_BITMAP);
        c = b && p[0] < b->npal ? (b->pal[p[0]] >> 16 & 0xFF) | (b->pal[p[0]] & 0xFF00) | (b->pal[p[0]] & 0xFF) << 16
                                : p[0];
    }
    RET(c, 3);
}
/* LOGPALETTE: palVersion u16, palNumEntries u16, PALETTEENTRY[] */
static void g_CreatePalette(void) {
    uint32_t lp = A32(0);
    uint32_t h = lp ? obj_new(GO_PALETTE) : 0;
    gobj_t *p = obj(h, GO_PALETTE);
    if (!p) RET(0, 1);
    p->npal = MEM16(lp + 2) > 256 ? 256 : MEM16(lp + 2);
    memcpy(p->pal, hle_ptr(lp + 4), (size_t)p->npal * 4u);
    RET(h, 1);
}
static void g_SelectPalette(void) {
    gobj_t *d = obj(A32(0), GO_DC);
    if (!d || !obj(A32(1), GO_PALETTE)) RET(0, 3);
    uint32_t prev = d->palette;
    d->palette = A32(1);
    RET(prev, 3);
}
static void g_RealizePalette(void) {
    const gobj_t *d = obj(A32(0), GO_DC);
    const gobj_t *p = d ? obj(d->palette, GO_PALETTE) : NULL;
    RET(p ? (uint32_t)p->npal : 0u, 1);
}
static void g_UnrealizeObject(void) {
    RET(obj(A32(0), 0) ? 1u : 0u, 1);
}
static void g_GetSystemPaletteEntries(void) {
    RET(0, 4);
}
static void g_GetSystemPaletteUse(void) {
    RET(1, 1);
}
/* The DirectDraw mode, never the host's 32bpp desktop: SC3K picks its RGB565 path from BITSPIXEL. */
static void g_GetDeviceCaps(void) {
    int w, h, bpp;
    hle_dd_mode(&w, &h, &bpp);
    uint32_t v = 0;
    switch (A32(1)) {
    case 8:
        v = (uint32_t)w;
        break;
    case 10:
        v = (uint32_t)h;
        break;
    case 12:
        v = 16;
        break;
    case 14:
        v = 1;
        break;
    case 24:
        v = 0xFFFFFFFFu;
        break;
    case 88:
    case 90:
        v = 96;
        break;
    default:
        v = 0;
        break;
    }
    RET(v, 2);
}

/* ---- USER32 ---- */
static void u_GetDC(void) {
    uint32_t dc = hle_gdi_window_dc();
    RET(dc ? dc : hle_gdi_surface_dc(NULL, 1, 1, 2, 16), 1);
}
static void u_ReleaseDC(void) {
    hle_gdi_release_dc(A32(1));
    RET(1, 2);
}
static void u_FindWindowExA(void) {
    RET(0, 4);
}
static void u_GetDoubleClickTime(void) {
    RET(500, 0);
}
static void u_GetScrollPos(void) {
    RET(0, 2);
}
static void u_GetScrollRange(void) {
    if (A32(2)) MEM32(A32(2)) = 0;
    if (A32(3)) MEM32(A32(3)) = 0;
    RET(1, 4);
}
static void u_SetScrollPos(void) {
    RET(0, 4);
}
static void u_SetScrollRange(void) {
    RET(1, 5);
}
static void u_ShowScrollBar(void) {
    RET(1, 3);
}
/* SystemParametersInfoA(action, uiParam, pvParam, winIni) */
static void u_SystemParametersInfoA(void) {
    uint32_t action = A32(0), pv = A32(2);
    if (action == 0x30u && pv) {
        int w, h, bpp;
        hle_dd_mode(&w, &h, &bpp);
        MEM32(pv) = 0, MEM32(pv + 4) = 0, MEM32(pv + 8) = (uint32_t)w, MEM32(pv + 12) = (uint32_t)h;
    } else if (pv && (action & 1u) == 0u && action < 0x2000u) {
        MEM32(pv) = 0;
    }
    RET(1, 4);
}
/* EnumThreadWindows(tid, WNDENUMPROC, lParam): the game owns one top-level window. */
static void u_EnumThreadWindows(void) {
    uint32_t hwnd = hle_first_hwnd();
    if (hwnd && A32(1)) {
        uint32_t args[2] = {hwnd, A32(2)};
        hle_call_guest(A32(1), 2, args);
    }
    RET(1, 3);
}
static void i_ImmGetDefaultIMEWnd(void) {
    RET(0, 1);
}

/* ---- cursors from .cur files ----
 * ICONDIR {0, type 2, count}, then 16-byte entries (hotspot at +4/+6, size
 * +8, offset +12); the image is a BITMAPINFOHEADER of doubled height, an
 * optional colour table, the XOR bitmap and the 1bpp AND mask, bottom-up. */
#define CUR_BASE 0x1C200000u
#define CUR_MAX 256
typedef struct {
    char path[260];
    int w, h, hx, hy;
    uint32_t *argb;
} cursor_t;
static cursor_t g_cur[CUR_MAX];
static int g_ncur;
static recomp_func_t g_orig_set_cursor, g_orig_show_cursor;
static uint32_t g_applied = 1;
static int g_applied_shown = -1;

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint32_t)p[0] | (uint32_t)p[1] << 8);
}

static uint32_t xor_color(const uint8_t *row, int x, int bpp, const uint8_t *pal) {
    if (bpp == 32) return rd32(row + 4 * x);
    if (bpp == 24) return 0xFF000000u | (uint32_t)row[3 * x + 2] << 16 | (uint32_t)row[3 * x + 1] << 8 | row[3 * x];
    unsigned ux = (unsigned)x;
    unsigned idx = bpp == 8   ? row[x]
                   : bpp == 4 ? ((unsigned)row[ux / 2u] >> (ux % 2u ? 0u : 4u)) & 15u
                              : ((unsigned)row[ux / 8u] >> (7u - ux % 8u)) & 1u;
    const uint8_t *c = pal + 4 * idx;
    return 0xFF000000u | (uint32_t)c[2] << 16 | (uint32_t)c[1] << 8 | c[0];
}

static int decode_cur(const uint8_t *f, size_t n, uint32_t **argb, int *w, int *h, int *hx, int *hy) {
    if (n < 22 || rd16(f) != 0 || (rd16(f + 2) != 2 && rd16(f + 2) != 1) || !rd16(f + 4)) return 0;
    uint32_t off = rd32(f + 6 + 12);
    if (off + 40 > n) return 0;
    const uint8_t *bih = f + off;
    int bw = (int)rd32(bih + 4), bh = (int)rd32(bih + 8) / 2, bpp = rd16(bih + 14);
    if (rd32(bih) < 40 || bw <= 0 || bh <= 0 || bw > 256 || bh > 256 || rd32(bih + 16) != 0) return 0;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return 0;
    uint32_t colors = bpp <= 8 ? (rd32(bih + 32) ? rd32(bih + 32) : 1u << (unsigned)bpp) : 0u;
    const uint8_t *pal = bih + rd32(bih), *xb = pal + 4 * colors;
    size_t xs = ((size_t)bw * (size_t)bpp + 31u) / 32u * 4u, as = ((size_t)bw + 31u) / 32u * 4u;
    const uint8_t *ab = xb + xs * (size_t)bh;
    if (ab + as * (size_t)bh > f + n) return 0;
    uint32_t *out = (uint32_t *)malloc((size_t)bw * (size_t)bh * 4u);
    if (!out) return 0;
    int has_alpha = 0;
    for (int y = 0; bpp == 32 && y < bh && !has_alpha; y++)
        for (int x = 0; x < bw; x++)
            if (xb[xs * (size_t)y + 4u * (size_t)x + 3] != 0) has_alpha = 1;
    for (int y = 0; y < bh; y++) {
        const uint8_t *xr = xb + xs * (size_t)(bh - 1 - y), *ar = ab + as * (size_t)(bh - 1 - y);
        for (int x = 0; x < bw; x++) {
            uint32_t c = xor_color(xr, x, bpp, pal);
            unsigned masked = ((unsigned)ar[(unsigned)x / 8u] >> (7u - (unsigned)x % 8u)) & 1u;
            if (has_alpha)
                out[y * bw + x] = c;
            else if (!masked)
                out[y * bw + x] = 0xFF000000u | c;
            else
                out[y * bw + x] = c & 0xFFFFFFu ? 0xFF000000u : 0u;
        }
    }
    *argb = out, *w = bw, *h = bh;
    *hx = rd16(f + 6 + 4), *hy = rd16(f + 6 + 6);
    return 1;
}

static uint32_t load_cursor_file(const char *guest) {
    for (int i = 0; i < g_ncur; i++)
        if (!strcasecmp(g_cur[i].path, guest)) return CUR_BASE + (uint32_t)i;
    char host[1024];
    if (g_ncur == CUR_MAX || !hle_host_path(guest, host, sizeof host)) return 0;
    FILE *fp = fopen(host, "rb");
    if (!fp) return 0;
    uint8_t buf[70000];
    size_t n = fread(buf, 1, sizeof buf, fp);
    fclose(fp);
    cursor_t *c = &g_cur[g_ncur];
    if (!decode_cur(buf, n, &c->argb, &c->w, &c->h, &c->hx, &c->hy)) return 0;
    snprintf(c->path, sizeof c->path, "%s", guest);
    return CUR_BASE + (uint32_t)g_ncur++;
}

static void u_LoadCursorFromFileA(void) {
    uint32_t h = ASTR(0) ? load_cursor_file(ASTR(0)) : 0;
    if (!h) hle_set_last_error(2u);
    RET(h, 1);
}

/* Host cursor calls may hop to thread 0, so the machine is released around them. */
static void apply_cursor(uint32_t h, int shown) {
    if (h == g_applied && shown == g_applied_shown) return;
    g_applied = h, g_applied_shown = shown;
    uint32_t i = h - CUR_BASE;
    static const uint32_t clear = 0;
    hle_block_begin();
    if (!shown || !h)
        sc3k_host_set_cursor_argb(&clear, 1, 1, 0, 0);
    else if (h >= CUR_BASE && i < (uint32_t)g_ncur)
        sc3k_host_set_cursor_argb(g_cur[i].argb, g_cur[i].w, g_cur[i].h, g_cur[i].hx, g_cur[i].hy);
    else
        sc3k_host_set_default_cursor();
    hle_block_end();
}
static void u_SetCursor(void) {
    apply_cursor(A32(0), hle_cursor_shown());
    g_orig_set_cursor();
}
static void u_ShowCursor(void) {
    g_orig_show_cursor();
    uint32_t eax = g_eax;
    apply_cursor(hle_current_cursor(), hle_cursor_shown());
    g_eax = eax;
}

/* ---- WSOCK32, offline ----
 * The servers SC3U's chat, news and CityExchange talk to are long gone:
 * Winsock starts, names never resolve and no socket is ever made, so every
 * socket call sees an invalid socket. WSAAsyncSelect succeeds with no events. */
#define WSAEINVAL 10022u
#define WSAENOTSOCK 10038u
#define WSAENETDOWN 10050u
#define WSAHOST_NOT_FOUND 11001u
#define SOCKET_ERROR 0xFFFFFFFFu
static uint32_t g_wsa_err;
static void wsa_fail(uint32_t err) {
    g_wsa_err = err;
    hle_set_last_error(err);
}
/* WSADATA: wVersion, wHighVersion, szDescription[257], szSystemStatus[129], iMaxSockets, iMaxUdpDg, lpVendorInfo */
static void w_WSAStartup(void) {
    uint32_t d = A32(1);
    if (d) {
        memset(hle_ptr(d), 0, 400);
        MEM16(d) = (uint16_t)A32(0), MEM16(d + 2) = 0x0101;
        snprintf((char *)hle_ptr(d + 4), 257, "WinSock offline");
        snprintf((char *)hle_ptr(d + 261), 129, "Offline");
    }
    RET(0, 2);
}
static void w_WSACleanup(void) {
    RET(0, 0);
}
static void w_WSAGetLastError(void) {
    RET(g_wsa_err, 0);
}
static void w_WSAAsyncSelect(void) {
    RET(0, 4);
}
/* fd_set: u_int fd_count, SOCKET fd_array[64] */
static void w_WSAFDIsSet(void) {
    uint32_t s = A32(0), set = A32(1), n = set ? MEM32(set) : 0u;
    for (uint32_t i = 0; i < n && i < 64; i++)
        if (MEM32(set + 4 + 4 * i) == s) RET(1, 2);
    RET(0, 2);
}
static void w_socket(void) {
    wsa_fail(WSAENETDOWN);
    RET(SOCKET_ERROR, 3);
}
static void w_gethostbyname(void) {
    wsa_fail(WSAHOST_NOT_FOUND);
    RET(0, 1);
}
static void w_gethostname(void) {
    if (!ASTR(0) || A32(1) < 10u) {
        wsa_fail(WSAEINVAL);
        RET(SOCKET_ERROR, 2);
    }
    snprintf(ASTR(0), A32(1), "localhost");
    RET(0, 2);
}
static void w_select(void) {
    wsa_fail(WSAEINVAL);
    RET(SOCKET_ERROR, 5);
}
static void w_inet_addr(void) {
    const char *s = ASTR(0);
    uint32_t addr = 0;
    for (int i = 0; s && i < 4; i++) {
        char *end;
        if (*s < '0' || *s > '9') RET(0xFFFFFFFFu, 1);
        unsigned long v = strtoul(s, &end, 10);
        if (v > 255 || *end != (i < 3 ? '.' : '\0')) RET(0xFFFFFFFFu, 1);
        addr |= (uint32_t)v << (8u * (unsigned)i);
        s = end + 1;
    }
    if (!s) RET(0xFFFFFFFFu, 1);
    RET(addr, 1);
}
static void w_inet_ntoa(void) {
    static uint32_t buf;
    if (!buf) buf = hle_va(hle_alloc(16));
    uint32_t a = A32(0);
    snprintf((char *)hle_ptr(buf), 16, "%u.%u.%u.%u", a & 255, a >> 8 & 255, a >> 16 & 255, a >> 24);
    RET(buf, 1);
}
#define NOTSOCK(fn, argc)                                                                                              \
    static void fn(void) {                                                                                             \
        wsa_fail(WSAENOTSOCK);                                                                                         \
        RET(SOCKET_ERROR, argc);                                                                                       \
    }
NOTSOCK(w_accept, 3)
NOTSOCK(w_bind, 3)
NOTSOCK(w_closesocket, 1)
NOTSOCK(w_connect, 3)
NOTSOCK(w_getpeername, 3)
NOTSOCK(w_getsockname, 3)
NOTSOCK(w_getsockopt, 5)
NOTSOCK(w_ioctlsocket, 3)
NOTSOCK(w_listen, 2)
NOTSOCK(w_recv, 4)
NOTSOCK(w_recvfrom, 6)
NOTSOCK(w_send, 4)
NOTSOCK(w_sendto, 6)
NOTSOCK(w_setsockopt, 5)
NOTSOCK(w_shutdown, 2)

#define WS(ord, name, fn)                                                                                              \
    {"wsock32.dll#" #ord, fn}, {                                                                                       \
        name, fn                                                                                                       \
    }
static const win32hle_shim g_wsock[] = {
    WS(1, "accept", w_accept),
    WS(2, "bind", w_bind),
    WS(3, "closesocket", w_closesocket),
    WS(4, "connect", w_connect),
    WS(5, "getpeername", w_getpeername),
    WS(6, "getsockname", w_getsockname),
    WS(7, "getsockopt", w_getsockopt),
    WS(10, "inet_addr", w_inet_addr),
    WS(11, "inet_ntoa", w_inet_ntoa),
    WS(12, "ioctlsocket", w_ioctlsocket),
    WS(13, "listen", w_listen),
    WS(16, "recv", w_recv),
    WS(17, "recvfrom", w_recvfrom),
    WS(18, "select", w_select),
    WS(19, "send", w_send),
    WS(20, "sendto", w_sendto),
    WS(21, "setsockopt", w_setsockopt),
    WS(22, "shutdown", w_shutdown),
    WS(23, "socket", w_socket),
    WS(52, "gethostbyname", w_gethostbyname),
    WS(57, "gethostname", w_gethostname),
    WS(101, "WSAAsyncSelect", w_WSAAsyncSelect),
    WS(111, "WSAGetLastError", w_WSAGetLastError),
    WS(115, "WSAStartup", w_WSAStartup),
    WS(116, "WSACleanup", w_WSACleanup),
    WS(151, "__WSAFDIsSet", w_WSAFDIsSet),
    {0, 0},
};

const win32hle_shim win32hle_gdidc[] = {
    {"CreateCompatibleDC", g_CreateCompatibleDC},
    {"CreateCompatibleBitmap", g_CreateCompatibleBitmap},
    {"DeleteDC", g_DeleteDC},
    {"SelectObject", g_SelectObject},
    {"DeleteObject", g_DeleteObject},
    {"GetStockObject", g_GetStockObject},
    {"CreateFontA", g_CreateFontA},
    {"CreateFontIndirectA", g_CreateFontIndirectA},
    {"GetTextMetricsA", g_GetTextMetricsA},
    {"GetCharWidthA", g_GetCharWidthA},
    {"GetCharWidth32A", g_GetCharWidthA},
    {"GetCharABCWidthsA", g_GetCharABCWidthsA},
    {"TextOutA", g_TextOutA},
    {"ExtTextOutA", g_ExtTextOutA},
    {"SetTextColor", g_SetTextColor},
    {"SetBkColor", g_SetBkColor},
    {"SetBkMode", g_SetBkMode},
    {"SetMapMode", g_SetMapMode},
    {"GetPixel", g_GetPixel},
    {"CreatePalette", g_CreatePalette},
    {"SelectPalette", g_SelectPalette},
    {"RealizePalette", g_RealizePalette},
    {"UnrealizeObject", g_UnrealizeObject},
    {"GetSystemPaletteEntries", g_GetSystemPaletteEntries},
    {"GetSystemPaletteUse", g_GetSystemPaletteUse},
    {"GetDeviceCaps", g_GetDeviceCaps},
    {"GetDC", u_GetDC},
    {"ReleaseDC", u_ReleaseDC},
    {0, 0},
};

/* ---- SHELL32 ----
 * SC3U's exchange button opens url:file://...\Res/Text/<lang>/Publish.html, a
 * launcher page for the long-dead simcity.com exchange; the SC3000 files live on
 * at Simtropolis. Apart from that page, only http(s) URLs leave the guest. */
#define SC3K_EXCHANGE_URL "https://community.simtropolis.com/files/category/41-simcity-3000-files/"
#define SE_ERR_ACCESSDENIED 5u
#define SE_ERR_NOASSOC 31u

static int url_host_is(const char *url, const char *domain) {
    const char *h = strstr(url, "://");
    if (!h) return 0;
    h += 3;
    size_t n = strcspn(h, "/:?#"), d = strlen(domain);
    if (n < d || strncasecmp(h + n - d, domain, d) != 0) return 0;
    return n == d || h[n - d - 1] == '.';
}

int sc3k_shell_url(const char *file, char *out, size_t n) {
    if (!file || !out || !n) return 0;
    if (!strncasecmp(file, "url:", 4)) file += 4;
    if (!strncasecmp(file, "file://", 7)) {
        const char *base = file + strlen(file);
        while (base > file && base[-1] != '/' && base[-1] != '\\')
            base--;
        return strcasecmp(base, "Publish.html") == 0 && snprintf(out, n, "%s", SC3K_EXCHANGE_URL) < (int)n;
    }
    if (strncasecmp(file, "http://", 7) != 0 && strncasecmp(file, "https://", 8) != 0) return 0;
    for (const char *c = file; *c; c++)
        if ((unsigned char)*c <= ' ' || *c == '"' || (unsigned char)*c >= 0x7F) return 0;
    const char *url = url_host_is(file, "simcity.com") ? SC3K_EXCHANGE_URL : file;
    return snprintf(out, n, "%s", url) < (int)n;
}

static void s_ShellExecuteA(void) {
    const char *op = ASTR(1), *file = ASTR(2);
    char url[1024];
    if (op && *op && strcasecmp(op, "open") != 0) RET(SE_ERR_NOASSOC, 6);
    if (!sc3k_shell_url(file, url, sizeof url)) {
        fprintf(stderr, "[shell32] ShellExecuteA(%s): refused\n", file ? file : "");
        RET(SE_ERR_NOASSOC, 6);
    }
    hle_block_begin();
    int ok = sc3k_host_open_url(url);
    hle_block_end();
    fprintf(stderr, "[shell32] open %s -> %s\n", file, ok ? url : "failed");
    RET(ok ? 42u : SE_ERR_ACCESSDENIED, 6);
}

static const win32hle_shim g_ext[] = {
    {"Beep", f_Beep},
    {"CreateDirectoryW", f_CreateDirectoryW},
    {"CreateFileW", f_CreateFileW},
    {"CreatePipe", f_CreatePipe},
    {"CreateProcessW", f_CreateProcessW},
    {"DeleteFileW", f_DeleteFileW},
    {"FindFirstFileW", f_FindFirstFileW},
    {"FindNextFileW", f_FindNextFileW},
    {"GetCommandLineW", f_GetCommandLineW},
    {"GetCurrentDirectoryW", f_GetCurrentDirectoryW},
    {"GetDriveTypeW", f_GetDriveTypeW},
    {"GetFileAttributesW", f_GetFileAttributesW},
    {"GetFullPathNameW", f_GetFullPathNameW},
    {"GetModuleFileNameW", f_GetModuleFileNameW},
    {"HeapCompact", f_HeapCompact},
    {"HeapWalk", f_HeapWalk},
    {"MoveFileW", f_MoveFileW},
    {"PeekNamedPipe", f_PeekNamedPipe},
    {"ReadConsoleA", f_ReadConsoleA},
    {"RemoveDirectoryW", f_RemoveDirectoryW},
    {"SetCurrentDirectoryW", f_SetCurrentDirectoryW},
    {"SetEnvironmentVariableW", f_SetEnvironmentVariableW},
    {"SetFileAttributesW", f_SetFileAttributesW},
    {"SetLocalTime", f_SetLocalTime},
    {"FindWindowExA", u_FindWindowExA},
    {"GetDoubleClickTime", u_GetDoubleClickTime},
    {"GetScrollPos", u_GetScrollPos},
    {"GetScrollRange", u_GetScrollRange},
    {"SetScrollPos", u_SetScrollPos},
    {"SetScrollRange", u_SetScrollRange},
    {"ShowScrollBar", u_ShowScrollBar},
    {"SystemParametersInfoA", u_SystemParametersInfoA},
    {"EnumThreadWindows", u_EnumThreadWindows},
    {"LoadCursorFromFileA", u_LoadCursorFromFileA},
    {"ImmGetDefaultIMEWnd", i_ImmGetDefaultIMEWnd},
    {"ShellExecuteA", s_ShellExecuteA},
    {0, 0},
};

static const win32hle_shim g_cursor_ovr[] = {
    {"SetCursor", u_SetCursor},
    {"ShowCursor", u_ShowCursor},
    {0, 0},
};

static char g_cmdline[256];

/* Seed GOG install registry entries and -r<W>x<H> cmdline so SC3U 2.0.949 does not call SetDisplayMode(0, 0, 16).
 * SC3U only takes a -r size its EnumDisplayModes offers; any other stays windowed on a 640x480 primary. */
static void seed_host_env(void) {
    const sc3k_config_t *cfg = sc3k_config_global();
    int sw = 0, sh = 0;
    sc3k_config_start_size(cfg, &sw, &sh);
    if (cfg && cfg->start_w > 0 && cfg->start_h > 0)
        fprintf(stderr, "[res] requested %dx%d -> using %dx%d\n", cfg->start_w, cfg->start_h, sw, sh);
    else
        fprintf(stderr, "[res] requested match display -> using %dx%d\n", sw, sh);
    snprintf(g_cmdline, sizeof g_cmdline, "\"C:\\SC3K\\Apps\\SC3U.exe\" -r%dx%d%s", sw, sh,
             (cfg && cfg->skip_intro) ? " -intro:off" : "");
    hle_set_command_line(g_cmdline);
    hle_set_screen_size(sw, sh);
    g_desk_w = sw, g_desk_h = sh;

    static const char k_sc3u[] = "Software\\Electronic Arts\\Maxis\\SimCity 3000 Unlimited";
    hle_reg_set_string(0x80000002u, k_sc3u, "InstalledPath", "C:\\SC3K\\Apps");
    hle_reg_set_string(0x80000002u, k_sc3u, "ScenarioCreator",
                       "C:\\SC3K\\Apps\\ScenarioCreator\\SimCity Scenario Creator 97.mde");
    hle_reg_set_string(0x80000002u, k_sc3u, "Country", "US");

    const char *user = sc3k_user_dir();
    if (user && user[0]) {
        static char reg_path[1024];
        snprintf(reg_path, sizeof reg_path, "%s/sc3k_registry.ini", user);
        hle_reg_load(reg_path);
    }

    /* The game writes the whole registry back, so an earlier choice would outlive a return to Automatic. */
    hle_reg_set_dword(0x80000002u, k_sc3u, "Language", 0x00000409u);
    sc3k_language_t lang = cfg ? cfg->language : SC3K_LANGUAGE_AUTO;
    sc3k_language_t chosen = sc3k_config_effective_language(lang, sc3k_game_dir());
    if (chosen != lang) {
        const char *name = sc3k_config_language_name(lang);
        const char *folder = sc3k_config_language_folder(lang);
        fprintf(stderr, "[lang] %s is not installed (Apps/Res/Text/%s/SC3StringsApp.IXF); falling back to automatic\n",
                name ? name : "unknown", folder ? folder : "?");
    } else if (chosen != SC3K_LANGUAGE_AUTO) {
        int number = sc3k_config_language_number(chosen);
        hle_reg_set_dword(0x80000002u, k_sc3u, "Language", (uint32_t)number);
        fprintf(stderr, "[lang] %s -> registry Language %d\n", sc3k_config_language_name(chosen), number);
    }
}

void sc3k_win32_ext_register(void) {
    static int done;
    if (done) return;
    done = 1;
    map_paths();
    seed_host_env();
    win32hle_register_override(g_ext);
    win32hle_register_override(win32hle_gdidc);
    win32hle_register_override(g_wsock);
    win32hle_register_override(win32hle_kernel32_apc);
    g_orig_set_cursor = hle_shim_fn("SetCursor");
    g_orig_show_cursor = hle_shim_fn("ShowCursor");
    if (!g_orig_set_cursor || !g_orig_show_cursor) hle_fatal("sc3k_win32_ext_register: register win32hle_user32 first");
    win32hle_register_override(g_cursor_ovr);
}
