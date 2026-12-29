/* selftest_mods: the engine mods (sc3k_mods.c), GPU glyph tracking (sc3k_glyphs.c) and Modern Camera input
 * (sc3k_input.c) against win32hle guest memory, with fake lifted functions standing in for the game's. */
#include "sc3k_config.h"
#include "sc3k_metal.h"
#include "sc3k_mods.h"
#include "sc3k_runtime.h"
#include "win32hle.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void sc3k_input_register(void);

static int g_pass, g_fail;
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

static void section(const char *name) {
    printf("-- %s\n", name);
}

/* ---- host stubs: viewport, presenter bridge ---- */
static int g_vp[6];
int sc3k_host_get_viewport(int *vx, int *vy, int *vw, int *vh, int *draw_w, int *draw_h) {
    *vx = g_vp[0], *vy = g_vp[1], *vw = g_vp[2], *vh = g_vp[3], *draw_w = g_vp[4], *draw_h = g_vp[5];
    return g_vp[2] > 0;
}

const char *sc3k_game_dir(void) {
    return "";
}
const char *sc3k_user_dir(void) {
    return "";
}
void sc3k_host_set_default_cursor(void) {}
int sc3k_host_open_url(const char *url) {
    (void)url;
    return 0;
}
void sc3k_host_set_cursor_argb(const uint32_t *argb, int w, int h, int hot_x, int hot_y) {
    (void)argb, (void)w, (void)h, (void)hot_x, (void)hot_y;
}

static int g_fonts_registered, g_font_w, g_font_key;
static uint32_t g_font_id;
static sc3k_glyph_cell_t g_font_cell_b;
void sc3k_ddraw_bridge_register_font(uint32_t font_id, const uint8_t *px8, int w, int h, int pitch, uint8_t key_idx,
                                     int is_aa, const sc3k_glyph_cell_t *cells256) {
    (void)px8, (void)h, (void)pitch, (void)is_aa;
    g_fonts_registered++, g_font_id = font_id, g_font_w = w, g_font_key = key_idx;
    g_font_cell_b = cells256 ? cells256['B'] : (sc3k_glyph_cell_t){-1, -1, -1, -1, -1};
}

static sc3k_gpu_glyph_t g_glyphs[SC3K_MAX_GPU_GLYPHS];
static int g_nglyphs, g_glyph_pushes;
static int g_world_w, g_world_h;
void sc3k_ddraw_bridge_set_glyphs(const sc3k_gpu_glyph_t *glyphs, int count) {
    memcpy(g_glyphs, glyphs, (size_t)count * sizeof *glyphs);
    g_nglyphs = count, g_glyph_pushes++;
}
void sc3k_ddraw_bridge_set_world_view(int width, int height) {
    g_world_w = width, g_world_h = height;
}

/* ---- fake lifted functions (thiscall, callee pops) ---- */
#define VA_PICK 0x00B9902Fu
#define VA_LOCK 0x00DF0000u
#define VA_UNLOCK 0x00DF0010u
#define VA_VT78 0x00DF0020u
static int g_locks, g_unlocks, g_vt78_calls;
static uint32_t g_vt78_args[5];

/* a map that covers screen [0, 1000) x [0, 800): tile = point / 10 */
static void f_pick(void) {
    const int32_t sx = (int32_t)A32(0), sy = (int32_t)A32(1);
    const int hit = sx >= 0 && sx < 1000 && sy >= 0 && sy < 800;
    if (hit) MEM32(A32(2)) = (uint32_t)(sx / 10), MEM32(A32(3)) = (uint32_t)(sy / 10);
    RET(hit, 7);
}
static void f_lock(void) {
    g_locks++;
    RETV(0);
}
static void f_unlock(void) {
    g_unlocks++;
    RETV(0);
}
static void f_vt78(void) {
    for (int i = 0; i < 5; i++)
        g_vt78_args[i] = A32(i);
    g_vt78_calls++;
    RETV(5);
}

static uint32_t g_city_year, g_date_calls;
static void f_get_date(void) {
    g_date_calls++;
    MEM32(A32(0)) = 1u, MEM32(A32(1)) = 2u, MEM32(A32(2)) = g_city_year;
    RETV(3);
}

/* ---- landmark effects: fakes at the real dense addresses ---- */
#define VA_CB_TYPES 0x0040CB70u
#define VA_CB_HIER 0x0040CC08u
#define VA_APP_CACHE 0x0040632Eu
#define VA_APP_GETTER 0x00849E7Eu
#define VA_CB_POLL 0x009B564Au
#define VA_IDS_GETTER 0x009FBEADu
#define VA_CB_AURA 0x00A620A3u
#define VA_CACHE_VT 0x00A4FB44u
#define VA_CB_LAND 0x00B1C532u
#define VA_CB_VALVE 0x00B2E4ADu
#define VA_CB_CRIME 0x00B6689Eu
#define VA_CACHE_OPEN 0x00DF0100u
#define VA_IT_RELEASE 0x00DF0110u
#define VA_IT_NEXT 0x00DF0120u
#define VA_ATTRIB_KEY 0x00DF0130u
#define VA_IDS_FIND 0x00DF0140u
#define LM_MAX_ATTRIBS 12

static struct {
    int calls, bad, walked, released, opened;
    uint32_t ctx, vtable;
    uint64_t digest;
    char first_key[16], first_value[80], last_value[80];
    uint32_t app, ids, it, attribs[LM_MAX_ATTRIBS], deny_type;
    int nattribs, next;
} g_lm;

static const char *lm_guest_str(uint32_t str) {
    const uint32_t b = MEM32(str + 4u), e = MEM32(str + 8u);
    if (MEM32(str) != g_lm.vtable || MEM32(str + 16u) || e < b || MEM32(str + 12u) != e + 1u || MEM8(e)) g_lm.bad++;
    return (const char *)hle_ptr(b);
}
static void f_lm_row(void) {
    char line[128];
    const char *k = lm_guest_str(A32(0)), *v = lm_guest_str(A32(1));
    if (A32(2) != g_lm.ctx) g_lm.bad++;
    if (!g_lm.calls++)
        snprintf(g_lm.first_key, sizeof g_lm.first_key, "%s", k),
            snprintf(g_lm.first_value, sizeof g_lm.first_value, "%s", v);
    snprintf(g_lm.last_value, sizeof g_lm.last_value, "%s", v);
    snprintf(line, sizeof line, "%s=%s\n", k, v);
    for (const char *p = line; *p; p++)
        g_lm.digest = (g_lm.digest ^ (uint8_t)*p) * 0x100000001B3ull;
    g_ecx = 0xDEADu, g_ebx = 0xDEADu; /* a callback may leave anything behind */
    RETV(0);
}
static void f_lm_app(void) {
    RET(g_lm.app, 0);
}
static void f_lm_cache(void) {
    RET(MEM32(MEM32(g_ecx + 0xACu)), 0);
}
static void f_lm_ids_getter(void) {
    RET(g_lm.ids, 0);
}
static void f_lm_open(void) {
    g_lm.opened++, g_lm.next = 0;
    RET(g_lm.it, 0);
}
static void f_lm_next(void) {
    const uint32_t a = g_lm.next < g_lm.nattribs ? g_lm.attribs[g_lm.next++] : 0;
    g_lm.walked += a != 0;
    RET(a, 0);
}
static void f_lm_release(void) {
    g_lm.released++;
    RETV(0);
}
static void f_lm_key(void) {
    RET(MEM32(g_ecx + 0x20u), 0);
}
static uint32_t lm_agent(uint32_t type) {
    return 0x05000000u + type;
}
static void f_lm_find(void) {
    RET(A32(0) == g_lm.deny_type ? 0u : lm_agent(A32(0)), 1);
}

const recomp_dispatch_entry_t recomp_dispatch_table[] = {
    /* ascending: recomp_lookup searches it */
    {VA_APP_CACHE, f_lm_cache},
    {VA_CB_TYPES, f_lm_row},
    {VA_CB_HIER, f_lm_row},
    {0x007D52FDu, f_get_date},
    {VA_APP_GETTER, f_lm_app},
    {VA_CB_POLL, f_lm_row},
    {VA_IDS_GETTER, f_lm_ids_getter},
    {VA_CB_AURA, f_lm_row},
    {VA_CB_LAND, f_lm_row},
    {VA_CB_VALVE, f_lm_row},
    {VA_CB_CRIME, f_lm_row},
    {VA_PICK, f_pick},
    {VA_LOCK, f_lock},
    {VA_UNLOCK, f_unlock},
    {VA_VT78, f_vt78},
    {VA_CACHE_OPEN, f_lm_open},
    {VA_IT_RELEASE, f_lm_release},
    {VA_IT_NEXT, f_lm_next},
    {VA_ATTRIB_KEY, f_lm_key},
    {VA_IDS_FIND, f_lm_find},
};
const uint32_t recomp_dispatch_count = sizeof recomp_dispatch_table / sizeof *recomp_dispatch_table;

/* ---- calling shims from the host ---- */
static uint32_t call_va(uint32_t va, int nargs, const uint32_t *args) {
    mach_enter();
    const uint32_t sp = g_esp;
    for (int i = nargs - 1; i >= 0; i--)
        PUSH32(g_esp, args[i]);
    PUSH32(g_esp, RECOMP_RETADDR);
    recomp_func_t f = recomp_lookup_import(va);
    if (!f) f = recomp_lookup(va);
    if (!f) hle_fatal("selftest_mods: nothing at 0x%08X", va);
    f();
    const uint32_t eax = g_eax;
    g_esp = sp;
    mach_leave();
    return eax;
}

static uint32_t api(const char *dll, const char *name, int nargs, ...) {
    uint32_t args[16];
    va_list ap;
    va_start(ap, nargs);
    for (int i = 0; i < nargs; i++)
        args[i] = va_arg(ap, uint32_t);
    va_end(ap);
    const uint32_t va = hle_resolve_import2(dll, name, 0, 0);
    if (!va) hle_fatal("selftest_mods: %s!%s unresolved", dll, name);
    return call_va(va, nargs, args);
}

static uint32_t method(uint32_t obj, int slot, int nargs, ...) {
    uint32_t args[16];
    va_list ap;
    args[0] = obj;
    va_start(ap, nargs);
    for (int i = 1; i <= nargs; i++)
        args[i] = va_arg(ap, uint32_t);
    va_end(ap);
    return call_va(MEM32(MEM32(obj) + 4u * (uint32_t)slot), nargs + 1, args);
}

static uint32_t galloc(uint32_t n) {
    void *p = hle_alloc(n);
    if (!p) hle_fatal("selftest_mods: hle_alloc(%u)", n);
    memset(p, 0, n);
    return hle_va(p);
}

static uint32_t grect(int l, int t, int r, int b) {
    const uint32_t p = galloc(16);
    MEM32(p) = (uint32_t)l, MEM32(p + 4) = (uint32_t)t, MEM32(p + 8) = (uint32_t)r, MEM32(p + 12) = (uint32_t)b;
    return p;
}

/* ---- QFS24 ---- */

static uint32_t g_qp;
static void q8(uint32_t v) {
    MEM8(g_qp++) = (uint8_t)v;
}

/* The control-byte stream of n output bytes from long copies plus every short form; returns its true size. */
static uint32_t build_qfs(uint32_t s, uint32_t target) {
    g_qp = s;
    q8(0x10), q8(0xFB), q8(0), q8(0), q8(0);
    uint32_t total = 0;
    q8(0x0D), q8(0), q8(0xAA);
    total += 1 + 6;
    q8(0x81), q8(0x40), q8(0), q8(0xBB);
    total += 1 + 5;
    q8(0xE1);
    for (int i = 0; i < 8; i++)
        q8(0xCC);
    total += 8;
    while (total + 1028u <= target) {
        q8(0xCC), q8(0), q8(0), q8(0xFF);
        total += 1028u;
    }
    q8(0xFD), q8(0xDD);
    total += 1;
    MEM8(s + 2) = (uint8_t)(total >> 16), MEM8(s + 3) = (uint8_t)(total >> 8), MEM8(s + 4) = (uint8_t)total;
    return total;
}

static void test_qfs24(sc3k_config_t *cfg) {
    section("QFS24: true RefPack size past 16 MB");
    const uint32_t s = galloc(0x30000), dst = galloc(16);
    const uint32_t big = build_qfs(s, 24134028u), declared = big & 0xFFFFFFu;
    CHECK(big > 0x1000000u, "stream is %u bytes", big);
    CHECK(sc3k_mod_qfs24_decompress(s, dst, declared) == big, "decompress reports %u",
          sc3k_mod_qfs24_decompress(s, dst, declared));
    CHECK(sc3k_mod_qfs24_size(s, declared) == big, "size reports the true size");
    CHECK(sc3k_mod_qfs24_size(s, declared ^ 1u) == (declared ^ 1u), "a mismatching declaration is kept");
    const uint32_t small = build_qfs(s, 100000u);
    CHECK(sc3k_mod_qfs24_size(s, small) == small, "under 16 MB unchanged (%u)", small);
    cfg->big_city_enabled = 0;
    build_qfs(s, 24134028u);
    CHECK(sc3k_mod_qfs24_size(s, declared) == declared, "big cities off: stock size");
    cfg->big_city_enabled = 1;
}

#define VA_UNMAPPED 0x44440000u
#define VA_EDGE 0x6EEE0000u

/* Copies to just under the 256 MB output cap, then literal-only blocks across it, then a matching stop. */
static uint32_t build_qfs_over_cap(uint32_t s) {
    g_qp = s;
    q8(0x10), q8(0xFB), q8(0), q8(0), q8(0);
    uint64_t total = 0;
    while (total + 1028u < 0x10000000ull) {
        q8(0xCC), q8(0), q8(0), q8(0xFF);
        total += 1028u;
    }
    while (total <= 0x10000000ull) {
        q8(0xFB);
        for (int i = 0; i < 112; i++)
            q8(0xEE);
        total += 112u;
    }
    q8(0xFC);
    const uint32_t low = (uint32_t)total & 0xFFFFFFu;
    MEM8(s + 2) = (uint8_t)(low >> 16), MEM8(s + 3) = (uint8_t)(low >> 8), MEM8(s + 4) = (uint8_t)low;
    return low;
}

static void test_qfs24_bounds(void) {
    section("QFS24: unmapped, bad magic, truncated at a reservation's end, output cap");
    CHECK(hle_vm_readable_bytes(VA_UNMAPPED) == 0u, "0x%08X is unmapped", VA_UNMAPPED);
    CHECK(sc3k_mod_qfs24_size(VA_UNMAPPED, 1234u) == 1234u, "unmapped stream keeps the declaration");
    const uint32_t s = galloc(64);
    MEM8(s) = 0x10, MEM8(s + 1) = 0xFC, MEM8(s + 5) = 0xFC;
    CHECK(sc3k_mod_qfs24_size(s, 1u) == 1u, "bad magic 0x10FC keeps the declaration");
    MEM8(s) = 0x90, MEM8(s + 1) = 0xFB;
    CHECK(sc3k_mod_qfs24_size(s, 7u) == 7u, "bad magic 0x90FB keeps the declaration");

    const uint32_t r = hle_vm_reserve(VA_EDGE, 0x10000u);
    CHECK(r == VA_EDGE && hle_vm_readable_bytes(r) == 0x10000u && hle_vm_readable_bytes(r + 0x10000u) == 0u,
          "a lone 64 KB reservation (%u readable)", hle_vm_readable_bytes(r));
    if (r == VA_EDGE) {
        const uint32_t e = r + 0x10000u - 16u;
        g_qp = e;
        q8(0x10), q8(0xFB), q8(0), q8(0), q8(10);
        for (int i = 0; i < 4; i++)
            q8(0x00), q8(0x00);
        q8(0xC0), q8(0), q8(0);
        CHECK(g_qp == r + 0x10000u, "stream ends exactly at the reservation");
        CHECK(sc3k_mod_qfs24_size(e, 10u) == 10u, "a 4-byte op cut by the page edge: no fault, declaration kept");
        MEM8(r + 0x10000u - 3u) = 0x80;
        CHECK(sc3k_mod_qfs24_size(e, 10u) == 10u, "a 3-byte op cut by the page edge too");
        MEM8(r + 0x10000u - 3u) = 0xE0;
        CHECK(sc3k_mod_qfs24_size(e, 10u) == 10u, "a literal block cut by the page edge too");
        hle_vm_release(r, 0x10000u);
        CHECK(hle_vm_readable_bytes(r) == 0u, "released");
    }

    const uint32_t big = galloc(0x120000u);
    const uint32_t low = build_qfs_over_cap(big);
    CHECK(g_qp - big < 0x120000u, "over-cap stream is %u bytes", g_qp - big);
    CHECK(sc3k_mod_qfs24_size(big, low) == low, "literal run past 256 MB output keeps the declaration");
}

/* ---- TRAVERSE ---- */

static int traverse_all(uint32_t t, uint32_t ox, uint32_t oy, int side, uint8_t *seen, uint32_t *visits) {
    uint32_t rv = 0;
    *visits = 0;
    while (sc3k_mod_rci_traverse_next(t, ox, oy, &rv) && rv) {
        const uint32_t x = MEM32(ox), y = MEM32(oy);
        if (x >= (uint32_t)side || y >= (uint32_t)side || seen[y * (uint32_t)side + x]) return 0;
        seen[y * (uint32_t)side + x] = 1;
        (*visits)++;
    }
    return 1;
}

static void test_traverse(void) {
    section("TRAVERSE: every tile of a 512x512 map, once per pass");
    const uint32_t t = galloc(0x40), ox = galloc(4), oy = galloc(4);
    MEM32(t + 0x14) = 511, MEM32(t + 0x18) = 511;
    uint8_t *seen = (uint8_t *)calloc(512u * 512u, 1);
    uint32_t visits = 0;
    CHECK(traverse_all(t, ox, oy, 512, seen, &visits) && visits == 512u * 512u, "visited %u distinct tiles", visits);
    CHECK(MEM8(t) == 2 && MEM32(t + 0x2C) == 512u * 512u, "pass finished (state %u)", MEM8(t));
    uint32_t rv = 7;
    CHECK(sc3k_mod_rci_traverse_next(t, ox, oy, &rv) && rv == 0, "finished pass answers 0");
    MEM8(t) = 0, MEM32(t + 0x2C) = 0;
    memset(seen, 0, 512u * 512u);
    CHECK(traverse_all(t, ox, oy, 512, seen, &visits) && visits == 512u * 512u, "second pass complete too");
    free(seen);
    MEM8(t) = 0, MEM32(t + 0x2C) = 0, MEM32(t + 0x14) = 255, MEM32(t + 0x18) = 255;
    CHECK(!sc3k_mod_rci_traverse_next(t, ox, oy, &rv), "256x256 left to the game");
    MEM32(t + 0x14) = 511, MEM32(t + 4) = 1;
    CHECK(!sc3k_mod_rci_traverse_next(t, ox, oy, &rv), "stride mode left to the game");
    MEM32(t + 4) = 0, MEM32(t + 0x2C) = 0;
    MEM32(t + 0x0C) = (uint32_t)INT32_MIN, MEM32(t + 0x10) = (uint32_t)INT32_MIN;
    MEM32(t + 0x14) = (uint32_t)INT32_MAX, MEM32(t + 0x18) = (uint32_t)INT32_MAX;
    rv = 7;
    CHECK(!sc3k_mod_rci_traverse_next(t, ox, oy, &rv) && rv == 7u, "INT32_MIN..INT32_MAX extents rejected");
    MEM32(t + 0x0C) = 0, MEM32(t + 0x10) = 0, MEM32(t + 0x14) = 4999, MEM32(t + 0x18) = 4999;
    CHECK(!sc3k_mod_rci_traverse_next(t, ox, oy, &rv) && rv == 7u, "5000x5000 grid rejected");
    MEM32(t + 0x14) = 4095, MEM32(t + 0x18) = 4095;
    CHECK(sc3k_mod_rci_traverse_next(t, ox, oy, &rv) && rv == 1u && MEM32(ox) < 4096u && MEM32(oy) < 4096u,
          "4096x4096 still walked");
    CHECK(!sc3k_mod_rci_traverse_next(0u, ox, oy, &rv) && !sc3k_mod_rci_traverse_next(t, 0u, oy, &rv) &&
              !sc3k_mod_rci_traverse_next(t, ox, oy, NULL),
          "null arguments rejected");
}

/* ---- ECOCURSOR ---- */

static void eco_setup(uint32_t c, uint32_t vec, int side, int shuffled) {
    memset(hle_ptr(c), 0, 0x40);
    MEM32(c + 0x14) = (uint32_t)side - 1, MEM32(c + 0x18) = (uint32_t)side - 1;
    const uint32_t n = (uint32_t)side * (uint32_t)side;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t x = i / (uint32_t)side, z = i % (uint32_t)side;
        MEM16(vec + 2 * i) = (uint16_t)((z & 0xFF) | (x & 0xFF) << 8);
    }
    if (shuffled) MEM16(vec) = MEM16(vec + 2), MEM16(vec + 2) = 0;
    MEM32(c + 0x20) = vec, MEM32(c + 0x24) = vec + 2 * n;
}

static void test_ecocursor(void) {
    section("ECOCURSOR: full 16-bit coordinates on a 512-cell grid");
    const uint32_t c = galloc(0x40), vec = galloc(512u * 512u * 2u), ox = galloc(4), oz = galloc(4);
    eco_setup(c, vec, 512, 0);
    sc3k_mod_eco_cursor_build(c);
    uint32_t rv = 0, n = 0, order = 1;
    while (sc3k_mod_eco_cursor_next(c, ox, oz, &rv) && rv) {
        order &= MEM32(ox) == n / 512u && MEM32(oz) == n % 512u;
        n++;
    }
    CHECK(n == 512u * 512u && order, "raster order, %u cells, x up to 511", n);
    eco_setup(c, vec, 512, 1);
    sc3k_mod_eco_cursor_build(c);
    uint8_t *seen = (uint8_t *)calloc(512u * 512u, 1);
    uint32_t distinct = 0, in_order = 0;
    n = 0;
    while (sc3k_mod_eco_cursor_next(c, ox, oz, &rv) && rv) {
        const uint32_t k = MEM32(ox) * 512u + MEM32(oz);
        distinct += k < 512u * 512u && !seen[k];
        if (k < 512u * 512u) seen[k] = 1;
        in_order += k == n++;
    }
    free(seen);
    CHECK(distinct == 512u * 512u && in_order < 1000u, "shuffled with the game: %u distinct, %u in place", distinct,
          in_order);
    eco_setup(c, vec, 256, 0);
    sc3k_mod_eco_cursor_build(c);
    CHECK(!sc3k_mod_eco_cursor_next(c, ox, oz, &rv), "256 grid left to the game");

    static const int32_t bad[][4] = {
        {-5, 0, 511, 511}, {0, -1, 511, 511}, {0, 0, INT32_MAX, 511}, {0, 0, 4999, 4999}, {300, 0, 299, 511}};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        eco_setup(c, vec, 512, 0);
        sc3k_mod_eco_cursor_build(c);
        MEM32(c + 0x0C) = (uint32_t)bad[i][0], MEM32(c + 0x10) = (uint32_t)bad[i][1];
        MEM32(c + 0x14) = (uint32_t)bad[i][2], MEM32(c + 0x18) = (uint32_t)bad[i][3];
        sc3k_mod_eco_cursor_build(c);
        CHECK(!sc3k_mod_eco_cursor_next(c, ox, oz, &rv), "extent (%d,%d)-(%d,%d) clears the list", bad[i][0], bad[i][1],
              bad[i][2], bad[i][3]);
    }
    static const uint32_t vecs[][2] = {{0u, 0x1000u}, {0x2000u, 0x1000u}, {VA_UNMAPPED, VA_UNMAPPED + 0x80000u}};
    for (size_t i = 0; i < sizeof vecs / sizeof vecs[0]; i++) {
        eco_setup(c, vec, 512, 0);
        MEM32(c + 0x20) = vecs[i][0], MEM32(c + 0x24) = vecs[i][1];
        sc3k_mod_eco_cursor_build(c);
        n = 0, order = 1;
        while (sc3k_mod_eco_cursor_next(c, ox, oz, &rv) && rv) {
            order &= MEM32(ox) == n / 512u && MEM32(oz) == n % 512u;
            n++;
        }
        CHECK(n == 512u * 512u && order, "corrupt game list 0x%08X..0x%08X: raster order, no read", vecs[i][0],
              vecs[i][1]);
    }
    sc3k_mod_eco_cursor_build(0u);
}

/* ---- GRIDCAP ---- */

static void test_gridcap(void) {
    section("GRIDCAP: power 600 / water 500 scale with width / 128 above 256");
    const uint32_t l = galloc(0x40);
    MEM32(l + 0x28) = 256, MEM16(l + 8) = 256;
    CHECK(sc3k_mod_power_cap(l) == 600u && sc3k_mod_water_cap(l) == 500u, "256 stock");
    MEM32(l + 0x28) = 1024, MEM16(l + 8) = 512;
    CHECK(sc3k_mod_power_cap(l) == 4800u && sc3k_mod_water_cap(l) == 2000u, "power %u water %u", sc3k_mod_power_cap(l),
          sc3k_mod_water_cap(l));
}

/* ---- LIST_COUNT / LIST_FIND ---- */

#define RL_N 100000u
static uint32_t rl_push_back(uint32_t list, uint32_t pool, uint32_t i, uint32_t val) {
    const uint32_t head = MEM32(list), node = pool + 12u * i, last = MEM32(head + 4);
    MEM32(node) = head, MEM32(node + 4) = last, MEM32(node + 8) = val;
    MEM32(last) = node, MEM32(head + 4) = node;
    return node;
}
static void rl_erase(uint32_t node) {
    const uint32_t n = MEM32(node), p = MEM32(node + 4);
    MEM32(p) = n, MEM32(n + 4) = p;
}

static void test_reglist(void) {
    section("LIST_COUNT / LIST_FIND: O(1) registry add, find, remove, clear");
    const uint32_t list = galloc(4), head = galloc(12), pool = galloc(12u * (RL_N + 8u));
    MEM32(list) = head, MEM32(head) = head, MEM32(head + 4) = head;
    CHECK(sc3k_mod_reg_list_count(list) == 0, "empty count 0");
    rl_push_back(list, pool, 0, 0x5000000u);
    CHECK(sc3k_mod_reg_list_count(list) == 1, "one node count 1");
    for (uint32_t i = 1; i < RL_N; i++)
        rl_push_back(list, pool, i, 0x5000000u + i * 16u);
    CHECK(sc3k_mod_reg_list_count(list) == 2, "many nodes count min(n, 2)");
    CHECK(sc3k_mod_reg_list_find(list, 0x5000000u + 77777u * 16u) == pool + 12u * 77777u, "first find indexes");
    rl_erase(pool + 12u * 77777u);
    const uint64_t t0 = hle_mono_ns();
    int ok = 1;
    for (uint32_t i = 0; i < 20000u; i++) {
        const uint32_t k = (i * 7919u) % RL_N;
        if (k == 77777u) continue;
        const uint32_t node = sc3k_mod_reg_list_find(list, 0x5000000u + k * 16u);
        ok &= node == pool + 12u * k;
        if (node) rl_erase(node), rl_push_back(list, pool, k, 0x5000000u + k * 16u);
        if (node) sc3k_mod_reg_list_on_add(list, MEM32(head + 4));
    }
    const double ms = (double)(hle_mono_ns() - t0) / 1e6;
    CHECK(ok, "20000 finds/removes/re-adds return the right node");
    CHECK(ms < 2000.0, "20000 indexed finds in %.1f ms", ms);
    CHECK(sc3k_mod_reg_list_find(list, 0x5000000u + 77777u * 16u) == 0, "removed value absent");
    CHECK(sc3k_mod_reg_list_find(list, 0x7000000u) == 0, "never-added value absent");
    const uint32_t extra = rl_push_back(list, pool, RL_N, 0x7000000u);
    sc3k_mod_reg_list_on_add(list, extra);
    CHECK(sc3k_mod_reg_list_find(list, 0x7000000u) == extra, "on_add indexes push_back");
    rl_erase(extra);
    const uint32_t stale = 0x5000000u + 5u * 16u;
    MEM32(pool + 12u * 5u + 8u) = 0x7100000u;
    CHECK(sc3k_mod_reg_list_find(list, stale) == 0, "a stale cache hit is not trusted");
    CHECK(sc3k_mod_reg_list_find(list, 0x7100000u) == pool + 12u * 5u, "rebuilt index finds the changed value");
    rl_push_back(list, pool, RL_N + 1u, 0x5000000u + 9u * 16u);
    sc3k_mod_reg_list_clear(list);
    const uint32_t dup = sc3k_mod_reg_list_find(list, 0x5000000u + 9u * 16u);
    CHECK(dup == pool + 12u * 9u, "duplicate values fall back to the front-first walk");
}

/* ---- SPRJOURNAL ---- */

static void test_sprjournal(sc3k_config_t *cfg) {
    section("SPRJOURNAL: 11-bit x/y records, applied to cells and the live zoom");
    sc3k_mods_apply_config(cfg);
    const uint32_t r = sc3k_mod_spr_journal_pack(2, 1000, 700, 3);
    CHECK((r & 3u) == 2u && ((r >> 2) & 7u) == 3u && ((r >> 5) & 0x7FFu) == 1000u && ((r >> 16) & 0x7FFu) == 700u,
          "pack 0x%08X", r);
    const uint32_t iso = galloc(0x480), vt = galloc(0x100), lvt = galloc(0x10), cols = galloc(4u * 1024u);
    const uint32_t cells = galloc(1024u * 0x14u), vec = galloc(64);
    MEM32(iso) = vt, MEM32(vt + 0x78) = VA_VT78;
    MEM32(iso + 0x46C) = lvt, MEM32(lvt + 4) = VA_LOCK, MEM32(lvt + 8) = VA_UNLOCK;
    MEM32(iso + 0x14) = 1024, MEM32(iso + 0x18) = 1024, MEM32(iso + 0x28) = 1, MEM32(iso + 0x24) = cols;
    MEM32(cols + 4u * 900u) = cells;
    for (uint32_t z = 0; z < 5; z++)
        MEM32(0x00BF24F0u + 4u * z) = 1u << z;
    MEM16(cells + 600u * 0x14u + 0x10u) = 0x10;
    MEM32(vec) = sc3k_mod_spr_journal_pack(2, 900, 800, 2);
    MEM32(vec + 4) = sc3k_mod_spr_journal_pack(0, 900, 600, 4);
    MEM32(vec + 8) = sc3k_mod_spr_journal_pack(2, 1000, 1001, 1);
    MEM32(vec + 12) = sc3k_mod_spr_journal_pack(2, 2000, 5, 0);
    MEM32(iso + 0x448) = vec, MEM32(iso + 0x44C) = vec + 16;
    mach_enter();
    g_esp = galloc(0x1000) + 0xF00u;
    const int applied = sc3k_mod_spr_journal_apply(iso);
    mach_leave();
    CHECK(applied && g_locks == 1 && g_unlocks == 1, "applied under the iso lock");
    CHECK(MEM16(cells + 800u * 0x14u + 0x10u) == 0x4 && MEM16(cells + 600u * 0x14u + 0x10u) == 0,
          "cell flags set 0x%X / cleared 0x%X", MEM16(cells + 800u * 0x14u + 0x10u),
          MEM16(cells + 600u * 0x14u + 0x10u));
    CHECK(g_vt78_calls == 1 && g_vt78_args[0] == 1000u && g_vt78_args[1] == 1001u && g_vt78_args[3] == 8u,
          "live zoom via vt+0x78 (%d calls)", g_vt78_calls);
    CHECK(MEM32(iso + 0x44C) == MEM32(iso + 0x448), "journal emptied");
    cfg->big_city_enabled = 0;
    sc3k_mods_apply_config(cfg);
    CHECK(sc3k_mod_spr_journal_pack(2, 0x12, 0x34, 3) == 0x03341202u, "stock byte records when off");
    CHECK(!sc3k_mod_spr_journal_apply(iso), "stock apply when off");
    cfg->big_city_enabled = 1;
    sc3k_mods_apply_config(cfg);
}

/* ---- camera, sim QoL, SIMSPR .rdata ---- */

static void test_camera(sc3k_config_t *cfg) {
    section("OVERSCROLL + edge slide, drag feel, arrows kept, SIMSPR scroll steps");
    const uint32_t view = galloc(0x200), frame = galloc(0x40);
    MEM32(view + 0x158) = galloc(0x40), MEM32(view + 0x20) = 704, MEM32(view + 0x24) = 544;
    mach_enter();
    g_esp = galloc(0x1000) + 0xF00u, g_ebp = frame + 0x20u;
    float dx = 700.0f, dy = 0.0f;
    CHECK(sc3k_mod_cam_translate_overscroll(view, &dx, &dy) && dx == 700.0f, "75%% overscroll accepts a probe");
    CHECK(MEM32(frame + 0x28) == 87u, "centre tile from the probe (%u)", MEM32(frame + 0x28));
    dx = 1000.0f, dy = 0.0f;
    const int slid = sc3k_mod_cam_translate_overscroll(view, &dx, &dy);
    CHECK(slid && dx > 0.0f && dx < 1000.0f && fabsf(dy) > 0.0f, "blocked push slides along the edge (%.0f, %.0f)",
          (double)dx, (double)dy);
    dx = 5000.0f, dy = 5000.0f;
    CHECK(!sc3k_mod_cam_translate_overscroll(view, &dx, &dy), "nothing to slide along: refused");
    cfg->camera_overscroll = 50;
    dx = 700.0f, dy = 0.0f;
    CHECK(!sc3k_mod_cam_translate_overscroll(view, &dx, &dy), "overscroll 50 = stock refusal");
    cfg->camera_overscroll = 75;
    mach_leave();

    CHECK(sc3k_mod_cam_drag_divisor() == -cfg->camera_drag_divisor, "drag divisor %d", sc3k_mod_cam_drag_divisor());
    MEM8(view + 0x177) = 1;
    hle_input_key(1, 0x26, 0x48);
    sc3k_mod_cam_drag_keep_arrows(view);
    CHECK(MEM8(view + 0x1E1) == 1 && MEM8(view + 0x1E2) == 0, "held up arrow re-latched");
    hle_input_key(0, 0x26, 0x48);

    const uint32_t spr = 0x00B90000u;
    for (int i = 0; i < 5; i++) {
        const float v = 32.0f;
        memcpy(hle_ptr(spr + 0x67690u + 4u * (uint32_t)i), &v, 4);
    }
    const float dz0 = 12.0f;
    memcpy(hle_ptr(spr + 0x676A4u), &dz0, 4);
    hle_module_register_lifted("C:\\SC3K\\Apps\\SIMSPR.DLL", spr, 0x80000u, 0, 0, 0, 0);
    cfg->camera_scroll_speed = 24.0f, cfg->camera_drag_deadzone = 4.0f;
    sc3k_mods_apply_config(cfg);
    float st[5], dz;
    memcpy(st, hle_ptr(spr + 0x67690u), sizeof st);
    memcpy(&dz, hle_ptr(spr + 0x676A4u), 4);
    CHECK(st[0] == 24.0f && st[4] == 24.0f && dz == 4.0f, "scroll steps %.0f, dead zone %.0f", (double)st[0],
          (double)dz);
    const float bad = NAN;
    memcpy(hle_ptr(spr + 0x67690u), &bad, 4);
    cfg->camera_scroll_speed = 40.0f;
    sc3k_mods_apply_config(cfg);
    memcpy(st, hle_ptr(spr + 0x67690u), sizeof st);
    CHECK(st[1] == 24.0f, "unexpected .rdata left alone");
}

static void test_sim(sc3k_config_t *cfg) {
    section("SIMRUN, clock, LVWRAP, SIRENS, Big City sizes");
    cfg->sim_siren_fix = 1;
    CHECK(sc3k_mod_sim_run_while_scrolling() && sc3k_mod_sim_scroll_anim_rate() == 60.0, "run while scrolling");
    cfg->sim_run_while_scrolling = 0;
    CHECK(sc3k_mod_sim_scroll_anim_rate() == 0.0, "stock scroll rate 0");
    cfg->sim_run_while_scrolling = 1;
    CHECK(sc3k_mod_sim_clock_ms() == 50u, "clock 50 ms");
    cfg->sim_clock_ms = 0;
    CHECK(sc3k_mod_sim_clock_ms() == 1000u, "clock 0 = stock 1000");
    cfg->sim_clock_ms = 10;
    CHECK(sc3k_mod_sim_clock_ms() == 50u, "clock floor 50");
    cfg->sim_clock_ms = 50;
    CHECK(sc3k_mod_spr_budget() == 40.0f && sc3k_mod_spr_sleep_us() == 1000u, "sprite loader defaults");
    cfg->spr_budget = 400.0f;
    cfg->spr_sleep_us = -1;
    CHECK(sc3k_mod_spr_budget() == 40.0f && sc3k_mod_spr_sleep_us() == 1000u, "sprite loader clamp fallback");
    cfg->spr_budget = 75.0f;
    cfg->spr_sleep_us = 500;
    CHECK(sc3k_mod_spr_budget() == 75.0f && sc3k_mod_spr_sleep_us() == 500u, "sprite loader configured values");
    cfg->spr_budget = 0.0f;
    cfg->spr_sleep_us = 0;
    CHECK(sc3k_mod_spr_budget() == 5.0f && sc3k_mod_spr_sleep_us() == 20000u, "zero restores stock loader pacing");
    cfg->spr_budget = 40.0f;
    cfg->spr_sleep_us = 1000;
    CHECK(sc3k_mod_hwy_speed(2.0f) == 3.0f, "highway speed factor");
    cfg->hwy_speed = 8.0f;
    CHECK(sc3k_mod_hwy_speed(2.0f) == 3.0f, "highway factor clamp fallback");
    cfg->hwy_speed = 1.5f;
    CHECK(!sc3k_mod_nopause_city_view(1), "nopause off preserves city hold");
    cfg->sim_nopause = 1;
    CHECK(sc3k_mod_nopause_window(1) && sc3k_mod_nopause_city_view(1), "nopause window hold tracked");
    cfg->sim_nopause = 0;
    CHECK(sc3k_mod_nopause_window(0) && sc3k_mod_nopause_city_view(0),
          "nopause close balances skipped holds after toggle");
    CHECK(!sc3k_mod_nopause_window(0) && !sc3k_mod_nopause_city_view(0), "unpaired release remains stock");
    CHECK(sc3k_mod_lv_avg_clamp(300u * 10u, 10u) == 255u && sc3k_mod_lv_avg_clamp(2000u, 10u) == 200u, "LV capped");
    cfg->sim_lv_wrap_fix = 0;
    CHECK((uint8_t)sc3k_mod_lv_avg_clamp(3000u, 10u) == 44u, "LV stock wraps");
    cfg->sim_lv_wrap_fix = 1;
    CHECK(sc3k_mod_lv_avg_clamp(5u, 0u) == 0u, "LV zero count");
    int grants = 0, other = 0;
    for (int i = 0; i < 20000; i++) {
        const uint32_t t = sc3k_mod_siren_threshold();
        grants += t == 0u, other += t != 0u && t != 100u;
    }
    CHECK(grants == 1 && !other, "one siren in 20000 rolls inside the 30 s cooldown (%d)", grants);
    cfg->sim_siren_fix = 0;
    CHECK(sc3k_mod_siren_threshold() == 0x50u, "sirens stock 0x50");
    cfg->sim_siren_fix = 1;
    CHECK(sc3k_mod_dstr256_clamp(0u) == 0u && sc3k_mod_dstr256_clamp(256u) == 256u &&
              sc3k_mod_dstr256_clamp(1024u) == 256u,
          "disaster scan clamp at 256");
    CHECK(sc3k_mod_churn_value(0u, 17u) == 17u && sc3k_mod_churn_value(1u, 17u) == 17u &&
              sc3k_mod_churn_value(2u, 17u) == 17u,
          "churn defaults preserve game values");
    cfg->sim_no_churn = 1;
    CHECK(sc3k_mod_churn_value(0u, 17u) == 0u && sc3k_mod_churn_value(1u, 17u) == 17u &&
              sc3k_mod_churn_value(2u, 17u) == 17u,
          "no churn only disables anarchy redevelopment");
    cfg->sim_no_churn = 0;
    CHECK(!sc3k_mod_abandon_gentle_hold(-2000, -2000, 2000, 25), "gentle threshold includes demand below cutoff");
    CHECK(sc3k_mod_abandon_gentle_hold(-1000, -2000, 2000, 25), "gentle holds at default quarter range cutoff");
    CHECK(sc3k_mod_abandon_gentle_hold(0, -2000, 2000, 50), "gentle holds at stock half range cutoff");
    CHECK(!sc3k_mod_abandon_gentle_hold(-1, -2000, 2000, 0), "zero gentle share never holds negative demand");
    CHECK(sc3k_mod_abandon_gentle_hold(2000, -2000, 2000, 100), "full gentle share holds through valve maximum");
    CHECK(!sc3k_mod_abandon_gentle_hold(0, 10, -10, 50), "invalid valve range does not hold");
    const uint32_t siren_actor = galloc(0xB8u), siren_vehicle_a = 0x12000100u, siren_vehicle_b = 0x12000200u;
    MEM32(siren_actor + 0x38u) = 0u, MEM32(siren_actor + 0x90u) = 0xBADu;
    sc3k_mod_siren_state(siren_actor, siren_vehicle_a, 2u);
    sc3k_mod_siren_state(siren_actor, siren_vehicle_b, 1u);
    sc3k_mod_siren_position(siren_actor, siren_vehicle_a);
    CHECK(MEM32(siren_actor + 0x90u) == 2u, "siren state restored for vehicle A");
    sc3k_mod_siren_position(siren_actor, siren_vehicle_b);
    CHECK(MEM32(siren_actor + 0x90u) == 1u, "siren state isolated for vehicle B");
    sc3k_mod_siren_remove(siren_actor, siren_vehicle_a);
    sc3k_mod_siren_position(siren_actor, siren_vehicle_a);
    CHECK(MEM32(siren_actor + 0x90u) == 0u, "removed vehicle has no siren state");
    sc3k_mod_siren_state(siren_actor, siren_vehicle_b, 0u);
    sc3k_mod_siren_position(siren_actor, siren_vehicle_b);
    CHECK(MEM32(siren_actor + 0x90u) == 0u, "zero state clears vehicle entry");
    MEM32(siren_actor + 0x38u) = 1u;
    MEM32(siren_actor + 0x90u) = 0xBADu;
    sc3k_mod_siren_position(siren_actor, siren_vehicle_a);
    CHECK(MEM32(siren_actor + 0x90u) == 0xBADu, "non-siren actor is untouched");
    MEM32(siren_actor + 0x38u) = 0u;
    cfg->sim_siren_fix = 0;
    sc3k_mod_siren_position(siren_actor, siren_vehicle_b);
    CHECK(MEM32(siren_actor + 0x90u) == 0xBADu, "siren setting off preserves the stock latch");
    cfg->sim_siren_fix = 1;
    const uint32_t tick = galloc(0x120);
    MEM32(tick + 0x110) = 2u, MEM32(tick + 0x114) = 50u;
    sc3k_mod_ticker_paint(tick);
    CHECK(MEM32(tick + 0x110) == 2u && MEM32(tick + 0x114) == 50u, "ticker stock 2 px / 50 ms by default");
    cfg->ticker_smooth = 1;
    sc3k_mod_ticker_paint(tick);
    CHECK(MEM32(tick + 0x110) == 1u && MEM32(tick + 0x114) == 0u, "smooth ticker: 1 px every paint");
    cfg->ticker_smooth = 0;
    sc3k_mod_ticker_paint(tick);
    CHECK(MEM32(tick + 0x110) == 2u && MEM32(tick + 0x114) == 50u, "smooth off restores stock");
    cfg->ticker_smooth = 1;
    MEM32(tick + 0x110) = 3u;
    sc3k_mod_ticker_paint(tick);
    sc3k_mod_ticker_paint(0u);
    CHECK(MEM32(tick + 0x110) == 3u && MEM32(tick + 0x114) == 50u, "non-stock ticker left alone");
    cfg->ticker_smooth = 0;
    CHECK(sc3k_mod_dirt_depth(1023) == 9u && sc3k_mod_river_samples(0) == 0x1000u && sc3k_mod_river_shift(0) == 12u &&
              sc3k_mod_river_alloc_bytes(0) == 0x8000u,
          "1024 terrain: depth 9, 4096 river samples");
    CHECK(sc3k_mod_dirt_depth(255) == 8u && sc3k_mod_river_samples(0) == 0x400u && sc3k_mod_river_shift(0) == 10u,
          "256 terrain stock");
    CHECK(sc3k_mod_clamp_z(1024) == 256u && sc3k_mod_clamp_z(192) == 192u, "vertical extent clamp");
    cfg->big_city_size = 700;
    CHECK(sc3k_mod_largest_map_size() == 640u, "New City size snapped to %u", sc3k_mod_largest_map_size());
    cfg->big_city_enabled = 0;
    CHECK(sc3k_mod_largest_map_size() == 256u, "Big Cities off: 256");
    cfg->big_city_enabled = 1, cfg->big_city_size = 512;
}

/* ---- modern trains and the disaster-layer field ---- */

/* The three redirected reads, in CreateATrain's order, as the hooked shard performs them. */
static uint32_t train_pick(uint32_t attrib, uint32_t *count) {
    const uint32_t last = sc3k_trains_types_last(MEM32(attrib + 0x24));
    const uint32_t first = sc3k_trains_types_first(MEM32(attrib + 0x20));
    *count = (last - first) / 0x34u;
    return sc3k_trains_types_pick(MEM32(attrib + 0x20));
}

static int modern_for(uint32_t producer, uint32_t attrib) {
    uint32_t n = 0;
    sc3k_trains_begin(producer);
    const int modern = train_pick(attrib, &n) != MEM32(attrib + 0x20);
    sc3k_trains_end();
    return modern;
}

/* A {first, last, end} list of a train type holds exactly these ids. */
static int list_is(uint32_t vec, int n, const uint32_t *ids) {
    const uint32_t first = MEM32(vec), last = MEM32(vec + 4);
    if (last - first != 4u * (uint32_t)n || MEM32(vec + 8) != last) return 0;
    for (int i = 0; i < n; i++)
        if (MEM32(first + 4u * (uint32_t)i) != ids[i]) return 0;
    return 1;
}

static void test_trains(void) {
    section("modern trains: redirected type table, lead sound, malformed data");
    if (!hle_vm_reserve(0x004F0000u, 0x20000u)) hle_fatal("selftest_mods: app pointer page not reservable");
    const uint32_t app = galloc(0x4C), city = galloc(4), prod = galloc(0x28), attrib = galloc(0x30);
    const uint32_t stock = galloc(4u * 0x34u), desc = galloc(0x40);
    MEM32(0x004FA86Cu) = app, MEM32(app + 0x48) = city, MEM32(city) = 0x007E3260u;
    MEM32(0x007E3260u + 0x1E4u) = 0x007D52FDu;
    MEM32(prod + 4) = attrib;
    MEM32(attrib + 0x20) = stock, MEM32(attrib + 0x24) = stock + 4u * 0x34u, MEM32(attrib + 0x28) = stock + 4u * 0x34u;
    for (uint32_t t = 0; t < 4u; t++)
        MEM32(stock + t * 0x34u) = 59u;
    MEM32(desc + 0x30) = 169u;
    g_esp = galloc(0x1000) + 0xF00u;
    g_city_year = 2000u;

    sc3k_trains_set(0, 0);
    CHECK(!modern_for(prod, attrib) && g_date_calls == 0u, "off: stock, no guest call");
    sc3k_trains_begin(prod);
    sc3k_trains_vehicle_init(0x12340000u, desc);
    sc3k_trains_end();
    CHECK(sc3k_trains_sound(0x12340000u, 169u) == 169u, "off: subway sound stays 169");

    sc3k_trains_set(1, 1960);
    uint32_t attr_before[12], n = 0;
    memcpy(attr_before, hle_ptr(attrib), sizeof attr_before);
    const uint32_t sp = g_esp;
    sc3k_trains_begin(prod);
    const uint32_t table = train_pick(attrib, &n);
    CHECK(table != stock && n == 4u && g_esp == sp, "year 2000: four modern types, guest esp kept");
    static const uint32_t emu[] = {92}, frc1[] = {68, 91, 58}, frb1[] = {63, 64}, frc2[] = {68, 58, 91};
    for (uint32_t t = 0; t < 4u; t++)
        CHECK(MEM32(table + t * 0x34u) == 89u, "type %u is led by 89", t);
    for (uint32_t t = 0; t < 2u; t++) {
        const uint32_t e = table + t * 0x34u;
        CHECK(list_is(e + 4, 1, emu) && list_is(e + 0x10, 1, emu) && !MEM32(e + 0x1C) && !MEM32(e + 0x28),
              "type %u is a multiple unit", t);
    }
    CHECK(!MEM32(table + 2 * 0x34 + 4) && list_is(table + 2 * 0x34 + 0x10, 2, frb1) &&
              list_is(table + 2 * 0x34 + 0x1C, 3, frc1) && !MEM32(table + 2 * 0x34 + 0x28),
          "freight with vans, no tender or caboose");
    CHECK(!MEM32(table + 3 * 0x34 + 4) && !MEM32(table + 3 * 0x34 + 0x10) &&
              list_is(table + 3 * 0x34 + 0x1C, 3, frc2) && !MEM32(table + 3 * 0x34 + 0x28),
          "open freight");
    CHECK(!memcmp(attr_before, hle_ptr(attrib), sizeof attr_before), "the producer attrib is never written");

    const uint32_t lead = 0x12340000u, car = 0x12340200u;
    sc3k_trains_vehicle_init(lead, desc);
    sc3k_trains_vehicle_init(car, desc);
    sc3k_trains_end();
    CHECK(sc3k_trains_sound(lead, 169u) == 150u, "modern lead sounds like a train");
    CHECK(sc3k_trains_sound(car, 169u) == 169u, "trailing unit stays silent");
    CHECK(sc3k_trains_sound(lead, 150u) == 150u && sc3k_trains_sound(lead, 7u) == 7u, "other ids untouched");
    n = 0;
    CHECK(train_pick(attrib, &n) == stock && n == 4u, "outside CreateATrain the reads are stock");
    sc3k_trains_set(0, 1960);
    CHECK(sc3k_trains_sound(lead, 169u) == 150u && !modern_for(prod, attrib),
          "live off: new trains stock, a running lead keeps one id");
    sc3k_trains_vehicle_init(lead, desc);
    CHECK(sc3k_trains_sound(lead, 169u) == 169u, "a reused address is retagged at init");
    sc3k_trains_set(1, 1960);
    sc3k_trains_begin(prod);
    train_pick(attrib, &n);
    sc3k_trains_vehicle_init(lead, desc);
    sc3k_trains_end();
    sc3k_trains_vehicle_shutdown(lead);
    CHECK(sc3k_trains_sound(lead, 169u) == 169u, "shutdown forgets the lead");
    /* A throw past CreateATrain skips sc3k_trains_end: the next call must start clean. */
    sc3k_trains_begin(prod);
    train_pick(attrib, &n);
    sc3k_trains_begin(0u);
    sc3k_trains_vehicle_init(car, desc);
    CHECK(sc3k_trains_sound(car, 169u) == 169u && train_pick(attrib, &n) == stock, "unwound call leaves no state");

    g_city_year = 1959u;
    CHECK(!modern_for(prod, attrib), "before the cut-off: stock");
    g_city_year = 1960u;
    CHECK(modern_for(prod, attrib), "at the cut-off: modern");
    sc3k_trains_set(1, 2050);
    CHECK(!modern_for(prod, attrib), "a later cut-off applies live");
    sc3k_trains_set(1, 0);
    CHECK(modern_for(prod, attrib), "year 0 means 1960");

    MEM32(stock + 0x34u) = 89u;
    CHECK(!modern_for(prod, attrib), "subway or mixed producer: stock");
    MEM32(stock + 0x34u) = 59u;
    MEM32(attrib + 0x24) = stock + 0x35u;
    CHECK(!modern_for(prod, attrib), "ragged vector: stock");
    MEM32(attrib + 0x24) = stock;
    CHECK(!modern_for(prod, attrib), "empty vector: stock");
    MEM32(attrib + 0x24) = stock + 65u * 0x34u;
    CHECK(!modern_for(prod, attrib), "oversized vector: stock");
    MEM32(attrib + 0x24) = stock + 4u * 0x34u;
    MEM32(prod + 4) = 0xF0000000u;
    CHECK(!modern_for(prod, attrib), "unmapped attrib: stock");
    MEM32(prod + 4) = attrib;
    MEM32(city) = 0x007E3264u;
    CHECK(!modern_for(prod, attrib), "unknown city vtable: stock");
    MEM32(city) = 0x007E3260u;
    MEM32(app + 0x48) = 0u;
    CHECK(!modern_for(prod, attrib), "no city: stock");
    MEM32(app + 0x48) = city;
    MEM32(0x004FA86Cu) = 0xF0000000u;
    CHECK(!modern_for(prod, attrib), "unmapped app: stock");
    MEM32(0x004FA86Cu) = app;
    sc3k_trains_begin(prod);
    train_pick(attrib, &n);
    sc3k_trains_vehicle_init(car, 0xF0000000u);
    sc3k_trains_end();
    CHECK(sc3k_trains_sound(car, 169u) == 169u, "unmapped descriptor: not tagged");
    sc3k_trains_set(0, 0);

    const uint32_t layer = galloc(0xC0);
    MEM32(layer + 0xB4) = 0x11u, MEM32(layer + 0xB8) = 0xDEADBEEFu, MEM32(layer + 0xBC) = 0x22u;
    sc3k_mod_disaster_layer_init(layer);
    CHECK(MEM32(layer + 0xB8) == 0u && MEM32(layer + 0xB4) == 0x11u && MEM32(layer + 0xBC) == 0x22u,
          "disaster layer +0xb8 zeroed, neighbours kept");
    sc3k_mod_disaster_layer_init(0u);
    sc3k_mod_disaster_layer_init(0xF0000000u);
}

/* ---- edit focus ---- */

static void test_focus(void) {
    section("edit-box focus through GZGraphicD -> sink -> focused child");
    const uint32_t win = galloc(0x40), sink = galloc(0x40), f = galloc(0x120);
    MEM32(0x00670000u + 0x6CDB8u) = win;
    MEM32(win) = 0x00670000u + 0x1F740u, MEM32(win + 0x30) = sink;
    MEM32(sink) = 0x006E0000u + 0x2DB80u, MEM32(sink + 0x2C) = f;
    MEM32(f) = 0x006E0000u + 0x2BF10u;
    CHECK(sc3k_mods_text_field_focused(), "GZWIND edit box always text");
    MEM32(f) = 0x00C10000u + 0xA5F7Cu;
    CHECK(!sc3k_mods_text_field_focused(), "SIMUI field without its caret flag");
    MEM8(f + 0x111) = 1;
    CHECK(sc3k_mods_text_field_focused(), "SIMUI field with +0x111");
    MEM32(f) = 0x00C10000u + 0x1234u;
    CHECK(!sc3k_mods_text_field_focused(), "other window: not text");
    MEM32(f) = 0x00C10000u + 0xA5F7Cu, MEM32(win) = 0x1234u;
    CHECK(!sc3k_mods_text_field_focused(), "unknown root window: not text");
    MEM32(win) = 0x00670000u + 0x1F740u;
}

static void set_focus(int on) {
    MEM8(MEM32(MEM32(MEM32(0x00670000u + 0x6CDB8u) + 0x30) + 0x2C) + 0x111) = (uint8_t)on;
}

/* ---- glyphs ---- */

static uint32_t dd_surface(uint32_t dd, int w, int h, int bpp, uint32_t caps) {
    const uint32_t desc = galloc(108), out = galloc(4);
    MEM32(desc) = 108, MEM32(desc + 4) = caps == 0x200u ? 1u : 7u, MEM32(desc + 8) = (uint32_t)h;
    MEM32(desc + 12) = (uint32_t)w, MEM32(desc + 104) = caps;
    if (bpp == 8) MEM32(desc + 4) |= 0x1000u, MEM32(desc + 72) = 32, MEM32(desc + 76) = 0x60, MEM32(desc + 84) = 8;
    return method(dd, 6, 3, desc, out, 0u) == 0 ? MEM32(out) : 0;
}

static uint32_t raster_of(uint32_t surf) {
    const uint32_t r = galloc(0x48), sub = galloc(8);
    MEM32(r + 0x44) = sub, MEM32(sub + 4) = surf;
    return r;
}

static const sc3k_gpu_glyph_t *glyph_at(int x, int y) {
    for (int i = 0; i < g_nglyphs; i++)
        if (g_glyphs[i].src_x == x && g_glyphs[i].src_y == y) return &g_glyphs[i];
    return NULL;
}

/* Stands in for the bridge's snapshot: the glyph list it sees must match the pixels just written. */
static int g_hook_glyph_x, g_hook_saw;
static void note_primary_glyph(void) {
    if (g_hook_saw) return;
    g_hook_saw = g_hook_glyph_x >= 0 ? glyph_at(g_hook_glyph_x, 40) != NULL : g_nglyphs == 0;
    g_hook_saw = g_hook_saw ? 1 : -1;
}

static void *present_from_host(void *arg) {
    const int rounds = *(const int *)arg;
    for (int i = 0; i < rounds; i++)
        sc3k_glyphs_on_primary_present();
    return NULL;
}

static void run_present_thread(int rounds) {
    pthread_t th;
    if (pthread_create(&th, NULL, present_from_host, &rounds) == 0) pthread_join(th, NULL);
}

/* A live settings change re-sends the primary from thread 0 while the guest keeps drawing. */
static void test_glyph_live_refresh(uint32_t font, uint32_t prim) {
    const uint32_t on_prim = raster_of(prim);
    sc3k_glyphs_record_draw(font, on_prim, 100, 100, 'A');
    CHECK(glyph_at(100, 100) != NULL, "a glyph drawn straight onto the primary");
    sc3k_config_t *cfg = sc3k_config_global();
    cfg->gpu_glyphs = 0;
    run_present_thread(1);
    CHECK(g_nglyphs == 0, "toggled off from another thread: presenter cleared (%d)", g_nglyphs);
    cfg->gpu_glyphs = 1;
    run_present_thread(1);
    CHECK(g_nglyphs == 1 && glyph_at(100, 100), "toggled on from another thread: primary re-sent (%d)", g_nglyphs);
    pthread_t th;
    int rounds = 2000;
    const int started = pthread_create(&th, NULL, present_from_host, &rounds) == 0;
    for (int i = 0; i < 2000; i++)
        sc3k_glyphs_record_draw(font, on_prim, 100 + (i & 7) * 8, 100, 'A');
    if (started) pthread_join(th, NULL);
    sc3k_glyphs_on_primary_present();
    CHECK(started && g_nglyphs >= 1 && glyph_at(100, 100), "concurrent draw + host refresh stays consistent (%d)",
          g_nglyphs);
}

static void fill16(uint32_t surf, int l, int t, int r, int b, uint32_t c) {
    const uint32_t fx = galloc(100);
    MEM32(fx) = 100, MEM32(fx + 80) = c;
    method(surf, 5, 5, grect(l, t, r, b), 0u, 0u, 0x400u, fx);
}

/* The ticker scrolls its opaque strip with a colour-keyed self-BltFast: the records it scrolls over must go. */
static void test_glyph_keyed_scroll(uint32_t dd, uint32_t font, uint32_t prim, uint32_t back) {
    const uint32_t ck = galloc(8);
    MEM32(ck) = 0xF81Fu, MEM32(ck + 4) = 0xF81Fu;
    method(back, 29, 2, 8u, ck);
    fill16(back, 0, 0, 640, 480, 0u);
    const uint32_t dst = raster_of(back);
    sc3k_glyphs_record_draw(font, dst, 300, 200, 'A');
    for (int i = 0; i < 4; i++)
        method(back, 7, 5, 0u, 200u, back, grect(2, 200, 400, 212), 1u);
    method(prim, 5, 5, grect(0, 0, 640, 480), back, grect(0, 0, 640, 480), 0u, 0u);
    CHECK(glyph_at(292, 200) && g_nglyphs == 1, "keyed self-scroll over opaque pixels moves A (%d glyphs)", g_nglyphs);

    fill16(back, 500, 300, 600, 312, 0xF81Fu);
    sc3k_glyphs_record_draw(font, dst, 100, 300, 'B');
    method(back, 7, 5, 100u, 300u, back, grect(500, 300, 600, 312), 1u);
    method(prim, 5, 5, grect(0, 0, 640, 480), back, grect(0, 0, 640, 480), 0u, 0u);
    CHECK(glyph_at(100, 300) != NULL, "a keyed copy of key-coloured pixels leaves B visible");

    /* The live ticker: a self-Blt keyed by DDBLT_KEYSRCOVERRIDE on a surface without a colour key of its own. */
    const uint32_t strip = dd_surface(dd, 64, 14, 16, 0x40u), fx = galloc(100);
    MEM32(fx) = 100, MEM32(fx + 92) = 0xF81Fu, MEM32(fx + 96) = 0xF81Fu;
    fill16(strip, 0, 0, 64, 14, 0u);
    sc3k_glyphs_record_draw(font, raster_of(strip), 40, 0, 'A');
    for (int i = 0; i < 4; i++)
        method(strip, 5, 5, grect(0, 0, 62, 14), strip, grect(2, 0, 64, 14), 0x10000u, fx);
    method(prim, 5, 5, grect(0, 100, 64, 114), strip, grect(0, 0, 64, 14), 0u, 0u);
    CHECK(glyph_at(32, 100) && !glyph_at(40, 100) && !glyph_at(34, 100), "override-keyed ticker scroll leaves one A");
    fill16(back, 0, 0, 640, 480, 0u);
}

/* The Query-tool bug: text drawn on a scratch surface that the CPU renderer later rewrites through Lock/Unlock, then
 * blitted keyed across the map in tiles. The stale records must not follow those copies onto the primary. */
static void test_glyph_scratch_rewrite(uint32_t dd, uint32_t font, uint32_t prim) {
    const uint32_t scratch = dd_surface(dd, 128, 64, 16, 0x40u), desc = galloc(124);
    fill16(scratch, 0, 0, 128, 64, 0x1111u);
    fill16(prim, 0, 0, 640, 480, 0u);
    const uint32_t raster = raster_of(scratch);
    for (int i = 0; i < 5; i++)
        sc3k_glyphs_record_draw(font, raster, 20 + i * 8, 20, 'A');
    method(prim, 7, 5, 0u, 0u, scratch, grect(0, 0, 128, 64), 1u);
    CHECK(g_nglyphs == 5, "fresh text on the scratch reaches the primary (%d)", g_nglyphs);

    MEM32(desc) = 124;
    CHECK(method(scratch, 25, 5, 0u, desc, 1u, 0u) == 0, "Lock scratch");
    const uint32_t bits = MEM32(desc + 36), pitch = MEM32(desc + 16);
    for (uint32_t y = 0; y < 64; y++)
        for (uint32_t x = 0; x < 128; x++)
            MEM16(bits + y * pitch + x * 2u) = (uint16_t)(0x2000u + x + y);
    method(scratch, 32, 2, 0u);
    for (int ty = 0; ty < 4; ty++)
        for (int tx = 0; tx < 5; tx++)
            method(prim, 7, 5, (uint32_t)(tx * 128), (uint32_t)(ty * 64), scratch, grect(0, 0, 128, 64), 1u);
    CHECK(g_nglyphs == 0, "tiles of the rewritten scratch carry no stale text (%d glyphs)", g_nglyphs);
    sc3k_glyphs_record_draw(font, raster, 20, 20, 'B');
    method(prim, 7, 5, 0u, 0u, scratch, grect(0, 0, 128, 64), 1u);
    CHECK(g_nglyphs == 1 && glyph_at(20, 20), "text drawn again afterwards is tracked again");
    fill16(prim, 0, 0, 640, 480, 0u);
}

/* Zone/budget menus: text on a popup surface that is released and re-created (often at the same VA) as a map
 * scratch, filled by the CPU renderer and blitted colour-keyed tile by tile. */
static void test_glyph_popup_reused(uint32_t dd, uint32_t font, uint32_t prim) {
    uint32_t menu = dd_surface(dd, 256, 128, 16, 0x40u);
    fill16(menu, 0, 0, 256, 128, 0x3333u);
    for (int line = 0; line < 3; line++)
        for (int i = 0; i < 6; i++)
            sc3k_glyphs_record_draw(font, raster_of(menu), 10 + i * 8, 10 + line * 16, 'A');
    fill16(prim, 0, 0, 640, 480, 0u);
    method(prim, 7, 5, 0u, 0u, menu, grect(0, 0, 256, 128), 0u);
    CHECK(g_nglyphs == 18, "menu text shows (%d)", g_nglyphs);
    const uint32_t old = menu;
    method(menu, 2, 1);
    menu = dd_surface(dd, 256, 128, 16, 0x40u);
    const uint32_t ck = galloc(8), desc = galloc(124);
    MEM32(ck) = 0xF81Fu, MEM32(ck + 4) = 0xF81Fu;
    method(menu, 29, 2, 8u, ck);
    MEM32(desc) = 124;
    method(menu, 25, 5, 0u, desc, 1u, 0u);
    for (uint32_t y = 0; y < 128; y++)
        for (uint32_t x = 0; x < 256; x++)
            MEM16(MEM32(desc + 36) + y * MEM32(desc + 16) + x * 2u) = (uint16_t)((x + y) & 1u ? 0xF81Fu : 0x0400u + x);
    method(menu, 32, 2, 0u);
    for (int ty = 0; ty < 3; ty++)
        for (int tx = 0; tx < 2; tx++)
            method(prim, 7, 5, (uint32_t)(tx * 256), (uint32_t)(ty * 128), menu, grect(0, 0, 256, 128), 1u);
    CHECK(g_nglyphs == 0, "re-created popup (same VA: %d) tiled over the map carries no menu text (%d glyphs)",
          menu == old, g_nglyphs);
    fill16(prim, 0, 0, 640, 480, 0u);
}

static void test_glyphs(void) {
    section("GPU glyphs: DrawGlyph records follow Blts to the primary");
    const uint32_t view = galloc(0x28);
    MEM32(view + 0x20) = 704, MEM32(view + 0x24) = 544;
    sc3k_glyphs_capture_world_view(view);
    CHECK(g_world_w == 704 && g_world_h == 544, "SIMSPR view dimensions forwarded to Metal (%d x %d)", g_world_w,
          g_world_h);
    MEM32(view + 0x20) = 20000;
    sc3k_glyphs_capture_world_view(view);
    CHECK(g_world_w == 704 && g_world_h == 544, "invalid SIMSPR dimensions ignored");
    const uint32_t out = galloc(4);
    CHECK(api("ddraw.dll", "DirectDrawCreate", 3, 0u, out, 0u) == 0, "DirectDrawCreate");
    const uint32_t dd = MEM32(out);
    method(dd, 21, 3, 640u, 480u, 16u);
    const uint32_t prim = dd_surface(dd, 0, 0, 16, 0x200u), back = dd_surface(dd, 640, 480, 16, 0x40u);
    const uint32_t sheet_dd = dd_surface(dd, 64, 16, 8, 0x40u);
    CHECK(prim && back && sheet_dd && hle_dd_primary_surface_va() == prim, "surfaces");
    uint8_t *spx;
    int w, h, pitch, bpp;
    hle_dd_surface_pixels(sheet_dd, &spx, &w, &h, &pitch, &bpp);
    memset(spx, 0, (size_t)pitch * (size_t)h);
    for (int i = 1; i < 6; i++)
        spx[i * pitch + 2] = (uint8_t)i;
    const uint32_t font = galloc(0x40), tab = galloc(256 * 20), pal = galloc(0x14), pe = galloc(64);
    MEM32(font + 0x14) = tab, MEM32(font + 0x20) = pal, MEM32(font + 0x34) = raster_of(sheet_dd);
    MEM32(pal + 8) = 17, MEM32(pal + 0xC) = 16, MEM32(pal + 0x10) = pe, MEM16(pe + 2) = 0xF800;
    MEM32(tab + 'A' * 20 + 8) = 8, MEM32(tab + 'A' * 20 + 12) = 12;
    MEM32(tab + 'B' * 20) = 8, MEM32(tab + 'B' * 20 + 8) = 16, MEM32(tab + 'B' * 20 + 12) = 12;
    const uint32_t dst = raster_of(back);

    sc3k_glyphs_record_draw(font, dst, 10, 20, 'A');
    sc3k_glyphs_record_draw(font, dst, 50, 40, 'B');
    CHECK(g_fonts_registered == 1 && g_font_id == font && g_font_w == 64 && g_font_key == 0, "font sheet registered");
    CHECK(g_font_cell_b.l == 8 && g_font_cell_b.t == 0 && g_font_cell_b.r == 16 && g_font_cell_b.b == 12,
          "font cell table forwarded with the sheet ('B' %d,%d-%d,%d)", g_font_cell_b.l, g_font_cell_b.t,
          g_font_cell_b.r, g_font_cell_b.b);
    method(prim, 5, 5, grect(0, 0, 640, 480), back, grect(0, 0, 640, 480), 0u, 0u);
    const sc3k_gpu_glyph_t *a = glyph_at(10, 20);
    CHECK(g_nglyphs == 2 && a && a->src_w == 8 && a->src_h == 12 && a->atlas_x == 0 && a->fg_rgba == 0xFF0000FFu &&
              a->font_id == font && a->is_aa && a->flags == (SC3K_GLYPH_HAS_CHAR | 'A'),
          "two glyphs on the primary (%d), red, anti-aliased, tagged with their character", g_nglyphs);

    method(back, 7, 5, 0u, 40u, back, grect(2, 40, 100, 52), 0u);
    method(prim, 5, 5, grect(0, 0, 640, 480), back, grect(0, 0, 640, 480), 0u, 0u);
    const sc3k_gpu_glyph_t *b = glyph_at(48, 40);
    CHECK(b && b->atlas_x == 8 && !glyph_at(50, 40), "ticker self-scroll moved B to x 48");

    void (*const prev_hook)(void) = hle_dd_primary_hook;
    hle_dd_primary_hook = note_primary_glyph;
    g_hook_glyph_x = 46, g_hook_saw = 0;
    method(prim, 7, 5, 0u, 40u, prim, grect(2, 40, 100, 52), 0u);
    CHECK(g_hook_saw == 1, "the frame snapshot of a primary scroll already carries the moved glyph");
    g_hook_glyph_x = -1, g_hook_saw = 0;
    method(prim, 5, 5, grect(0, 0, 640, 480), 0u, 0u, 0x400u, galloc(100));
    CHECK(g_hook_saw == 1, "the frame snapshot of a primary fill already lacks the covered glyph");
    hle_dd_primary_hook = prev_hook;

    const uint32_t fx = galloc(100);
    MEM32(fx) = 100, MEM32(fx + 80) = 0x1234;
    method(back, 5, 5, grect(48, 30, 52, 60), 0u, 0u, 0x400u, fx);
    method(prim, 5, 5, grect(0, 0, 640, 480), back, grect(0, 0, 640, 480), 0u, 0u);
    b = glyph_at(52, 40);
    CHECK(b && b->src_w == 4 && b->atlas_x == 12, "fill over its left half trims B");
    method(back, 5, 5, grect(0, 0, 320, 240), 0u, 0u, 0x400u, fx);
    method(prim, 5, 5, grect(0, 0, 640, 480), back, grect(0, 0, 640, 480), 0u, 0u);
    CHECK(g_nglyphs == 0, "an opaque fill drops what it covers (%d left)", g_nglyphs);
    test_glyph_live_refresh(font, prim);
    test_glyph_keyed_scroll(dd, font, prim, back);
    test_glyph_scratch_rewrite(dd, font, prim);
    test_glyph_popup_reused(dd, font, prim);
}

/* ---- Modern Camera input ---- */

static SDL_Event key_ev(SDL_Scancode sc, int down) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.scancode = sc;
    return e;
}

static void pump(void) {
    api("user32.dll", "GetAsyncKeyState", 1, 0u);
}

/* Longer than sc3k_input.c's PAN_MS_MAX: a sideways pan must be over by then. */
#define PAN_MS_LIMIT 200

/* One guest frame: drain the queue, then let PeekMessage's empty pass run the input pump hook. */
static void guest_frame(void) {
    static uint32_t msg;
    if (!msg) msg = galloc(0x40);
    while (api("user32.dll", "PeekMessageA", 5, msg, 0u, 0u, 0u, 1u)) {
    }
}

static void test_input(sc3k_config_t *cfg) {
    section("Modern Camera: WASD/QE, M3 drag, smooth wheel zoom, sideways pan, viewport mouse mapping");
    sc3k_input_register();
    set_focus(0);
    MEM32(MEM32(MEM32(0x00670000u + 0x6CDB8u) + 0x30) + 0x2C) = galloc(0x120);
    MEM32(MEM32(MEM32(MEM32(0x00670000u + 0x6CDB8u) + 0x30) + 0x2C)) = 0x00C10000u + 0xA5F7Cu;
    SDL_Event e = key_ev(SDL_SCANCODE_W, 1);
    sc3k_input_handle_sdl_event(&e);
    pump();
    CHECK((hle_input_vk(0x26) & 0x80) && !(hle_input_vk('W') & 0x80), "W pans as the up arrow");
    set_focus(1);
    pump();
    CHECK(!(hle_input_vk(0x26) & 0x80), "focus into an edit box releases the arrow");
    e = key_ev(SDL_SCANCODE_W, 0);
    sc3k_input_handle_sdl_event(&e);
    e = key_ev(SDL_SCANCODE_A, 1);
    sc3k_input_handle_sdl_event(&e);
    pump();
    CHECK((hle_input_vk('A') & 0x80) && !(hle_input_vk(0x25) & 0x80), "typing A in an edit box stays A");
    e = key_ev(SDL_SCANCODE_A, 0);
    sc3k_input_handle_sdl_event(&e);
    set_focus(0);
    e = key_ev(SDL_SCANCODE_E, 1);
    sc3k_input_handle_sdl_event(&e);
    pump();
    CHECK((hle_input_vk(0x22) & 0x80) && !(hle_input_vk('A') & 0x80), "E rotates as PageDown");
    e = key_ev(SDL_SCANCODE_E, 0);
    sc3k_input_handle_sdl_event(&e);
    pump();
    CHECK(!(hle_input_vk(0x22) & 0x80), "E release matches");

    SDL_Event m;
    memset(&m, 0, sizeof m);
    m.type = SDL_EVENT_MOUSE_BUTTON_DOWN, m.button.button = SDL_BUTTON_MIDDLE;
    sc3k_input_handle_sdl_event(&m);
    pump();
    CHECK(hle_input_vk(0x02) & 0x80, "middle button drags as the right button");
    m.type = SDL_EVENT_MOUSE_BUTTON_UP;
    sc3k_input_handle_sdl_event(&m);
    pump();
    CHECK(!(hle_input_vk(0x02) & 0x80), "middle release ends the drag");

    const uint8_t t0 = hle_input_vk(0x6B) & 1u;
    memset(&m, 0, sizeof m);
    m.type = SDL_EVENT_MOUSE_WHEEL, m.wheel.y = 0.4f;
    for (int i = 0; i < 3; i++)
        sc3k_input_handle_sdl_event(&m);
    pump();
    CHECK((hle_input_vk(0x6B) & 1u) != t0 && !(hle_input_vk(0x6B) & 0x80), "1.2 trackpad notches = one zoom-in tap");
    const uint8_t t1 = hle_input_vk(0x6D) & 1u;
    m.wheel.y = -1.5f;
    sc3k_input_handle_sdl_event(&m);
    pump();
    CHECK((hle_input_vk(0x6D) & 1u) != t1, "a notch and a half down = zoom-out tap");

    const uint8_t z0 = hle_input_vk(0x6B) & 1u, z1 = hle_input_vk(0x6D) & 1u;
    memset(&m, 0, sizeof m);
    m.type = SDL_EVENT_MOUSE_WHEEL, m.wheel.x = 0.4f;
    for (int i = 0; i < 3; i++)
        sc3k_input_handle_sdl_event(&m);
    CHECK(!(hle_input_vk(0x27) & 0x80), "a sideways notch holds no arrow before the frame that drains it");
    guest_frame();
    CHECK(api("user32.dll", "GetAsyncKeyState", 1, 0x27u) & 0x8000u,
          "the camera polls Right down after a sideways notch");
    guest_frame();
    guest_frame();
    CHECK(hle_input_vk(0x27) & 0x80, "the pan is still held two frames later, so the view moves while it lasts");
    SDL_Delay(PAN_MS_LIMIT);
    guest_frame();
    CHECK(!(hle_input_vk(0x27) & 0x80), "the pan releases itself once its time is up");

    m.wheel.x = -1.0f;
    sc3k_input_handle_sdl_event(&m);
    guest_frame();
    CHECK((hle_input_vk(0x25) & 0x80) && !(hle_input_vk(0x27) & 0x80), "a notch left holds Left and drops Right");
    m.wheel.x = -1.0f, m.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
    sc3k_input_handle_sdl_event(&m);
    guest_frame();
    CHECK((hle_input_vk(0x27) & 0x80) && !(hle_input_vk(0x25) & 0x80), "a flipped notch holds Right instead");

    /* a live swipe must keep the arrow down on every frame, not blink it per notch */
    int held = 0;
    for (int i = 0; i < 12; i++) {
        m.wheel.direction = SDL_MOUSEWHEEL_NORMAL, m.wheel.x = 0.1f;
        sc3k_input_handle_sdl_event(&m);
        guest_frame();
        if (api("user32.dll", "GetAsyncKeyState", 1, 0x27u) & 0x8000u) held++;
    }
    CHECK(held == 12, "a swipe holds Right across every one of 12 frames (%d)", held);
    SDL_Delay(PAN_MS_LIMIT);
    guest_frame();
    CHECK(!(hle_input_vk(0x27) & 0x80), "the swipe ends: Right is up again once its time is up");
    CHECK((hle_input_vk(0x6B) & 1u) == z0 && (hle_input_vk(0x6D) & 1u) == z1, "sideways scroll never zooms");

    /* the hold never lifts an arrow the user is holding */
    e = key_ev(SDL_SCANCODE_RIGHT, 1);
    sc3k_input_handle_sdl_event(&e);
    pump();
    CHECK(hle_input_vk(0x27) & 0x80, "the user's Right is down");
    m.wheel.x = -1.0f;
    sc3k_input_handle_sdl_event(&m);
    guest_frame();
    CHECK((hle_input_vk(0x25) & 0x80) && (hle_input_vk(0x27) & 0x80), "a left pan holds Left beside the user's Right");
    SDL_Delay(PAN_MS_LIMIT);
    guest_frame();
    CHECK(hle_input_vk(0x27) & 0x80, "an expired left pan leaves the user's Right held");
    CHECK(!(hle_input_vk(0x25) & 0x80), "and its own Left still ends");
    e = key_ev(SDL_SCANCODE_RIGHT, 0);
    sc3k_input_handle_sdl_event(&e);
    pump();
    CHECK(!(hle_input_vk(0x27) & 0x80), "Right is up on the user's own release");

    /* A and D alias Left and Right: a wheel pan must never press over them nor lift them. */
    e = key_ev(SDL_SCANCODE_A, 1);
    sc3k_input_handle_sdl_event(&e);
    guest_frame();
    guest_frame();
    CHECK(api("user32.dll", "GetAsyncKeyState", 1, 0x25u) & 0x8000u, "A stays VK_LEFT down across frames");
    m.wheel.x = -1.0f;
    sc3k_input_handle_sdl_event(&m); /* a left pan shares A's arrow */
    guest_frame();
    CHECK(hle_input_vk(0x25) & 0x80, "a left pan beside A keeps Left down");
    SDL_Delay(PAN_MS_LIMIT);
    guest_frame();
    CHECK(api("user32.dll", "GetAsyncKeyState", 1, 0x25u) & 0x8000u, "the pan ending does not lift A's Left");
    e = key_ev(SDL_SCANCODE_A, 0);
    sc3k_input_handle_sdl_event(&e);
    guest_frame();
    CHECK(!(hle_input_vk(0x25) & 0x80), "A's own release ends Left");

    e = key_ev(SDL_SCANCODE_D, 1);
    sc3k_input_handle_sdl_event(&e);
    guest_frame();
    m.wheel.x = 1.0f;
    sc3k_input_handle_sdl_event(&m); /* a right pan shares D's arrow */
    guest_frame();
    SDL_Delay(PAN_MS_LIMIT);
    guest_frame();
    CHECK(api("user32.dll", "GetAsyncKeyState", 1, 0x27u) & 0x8000u, "D's Right survives its own pan ending");
    CHECK(!(hle_input_vk(0x25) & 0x80), "and no Left arrow is left behind");
    e = key_ev(SDL_SCANCODE_D, 0);
    sc3k_input_handle_sdl_event(&e);
    guest_frame();
    CHECK(!(hle_input_vk(0x27) & 0x80), "D's own release ends Right");

    /* a pan the other way presses its own arrow and leaves A alone */
    e = key_ev(SDL_SCANCODE_A, 1);
    sc3k_input_handle_sdl_event(&e);
    guest_frame();
    m.wheel.x = 1.0f;
    sc3k_input_handle_sdl_event(&m);
    guest_frame();
    CHECK((hle_input_vk(0x25) & 0x80) && (hle_input_vk(0x27) & 0x80), "A's Left holds while a right pan presses Right");
    SDL_Delay(PAN_MS_LIMIT);
    guest_frame();
    CHECK((hle_input_vk(0x25) & 0x80) && !(hle_input_vk(0x27) & 0x80), "the right pan ends and A's Left remains");
    e = key_ev(SDL_SCANCODE_A, 0);
    sc3k_input_handle_sdl_event(&e);
    guest_frame();
    CHECK(!(hle_input_vk(0x25) & 0x80), "A's release still ends Left after the pan");

    SDL_Window *win = SDL_CreateWindow("selftest_mods", 1000, 800, 0);
    CHECK(win != NULL, "SDL window: %s", SDL_GetError());
    if (win) {
        int gw, gh, gb;
        hle_dd_mode(&gw, &gh, &gb);
        g_vp[0] = 200, g_vp[1] = 200, g_vp[2] = 1600, g_vp[3] = 1200, g_vp[4] = 2000, g_vp[5] = 1600;
        memset(&m, 0, sizeof m);
        m.type = SDL_EVENT_MOUSE_MOTION, m.motion.windowID = SDL_GetWindowID(win);
        m.motion.x = 500.0f, m.motion.y = 400.0f;
        sc3k_input_handle_sdl_event(&m);
        pump();
        int x, y;
        hle_input_position(&x, &y);
        CHECK(x == gw / 2 && y == gh / 2, "HiDPI viewport centre -> guest (%d, %d) of %dx%d", x, y, gw, gh);
        m.motion.x = 100.0f, m.motion.y = 100.0f;
        sc3k_input_handle_sdl_event(&m);
        pump();
        hle_input_position(&x, &y);
        CHECK(x == 0 && y == 0, "viewport corner -> (0, 0), got (%d, %d)", x, y);
        g_vp[2] = 0;
        m.motion.x = 500.0f, m.motion.y = 400.0f;
        sc3k_input_handle_sdl_event(&m);
        pump();
        hle_input_position(&x, &y);
        CHECK(x == gw / 2 && y == gh / 2, "no viewport: aspect-fit fallback (%d, %d)", x, y);
        SDL_DestroyWindow(win);
    }
    memset(&m, 0, sizeof m);
    m.type = SDL_EVENT_MOUSE_WHEEL, m.wheel.x = 2.0f;
    sc3k_input_handle_sdl_event(&m);
    guest_frame();
    CHECK(hle_input_vk(0x27) & 0x80, "a sideways notch holds Right before an edit box takes focus");
    set_focus(1);
    guest_frame();
    CHECK(!(hle_input_vk(0x27) & 0x80), "typing in an edit box drops the sideways pan");
    set_focus(0);
    cfg->modern_camera = 0;
    e = key_ev(SDL_SCANCODE_W, 1);
    sc3k_input_handle_sdl_event(&e);
    pump();
    CHECK((hle_input_vk('W') & 0x80) && !(hle_input_vk(0x26) & 0x80), "Modern Camera off: W is W");
    e = key_ev(SDL_SCANCODE_W, 0);
    sc3k_input_handle_sdl_event(&e);
    pump();
    /* queued while the camera was on, drained while it is off: the guest must ignore it */
    cfg->modern_camera = 1;
    m.wheel.x = 2.0f;
    sc3k_input_handle_sdl_event(&m);
    cfg->modern_camera = 0;
    guest_frame();
    CHECK(!(hle_input_vk(0x27) & 0x80), "Modern Camera off: a queued sideways notch holds no arrow");
    cfg->modern_camera = 1;
}

static void send_ev(Uint32 type) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    sc3k_input_handle_sdl_event(&e);
}

static void send_wheel(float y) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = SDL_EVENT_MOUSE_WHEEL, e.wheel.y = y;
    sc3k_input_handle_sdl_event(&e);
}

static void send_wheel_x(float x) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = SDL_EVENT_MOUSE_WHEEL, e.wheel.x = x;
    sc3k_input_handle_sdl_event(&e);
}

static void send_key(SDL_Scancode sc, int down) {
    SDL_Event e = key_ev(sc, down);
    sc3k_input_handle_sdl_event(&e);
}

static void test_focus_loss(void) {
    section("Focus loss releases held keys, the M3 drag and the wheel fractions");
    set_focus(0);
    SDL_Event m;
    memset(&m, 0, sizeof m);
    m.type = SDL_EVENT_MOUSE_BUTTON_DOWN, m.button.button = SDL_BUTTON_MIDDLE;
    sc3k_input_handle_sdl_event(&m);
    send_key(SDL_SCANCODE_W, 1);
    send_key(SDL_SCANCODE_LEFT, 1);
    send_wheel(0.7f);
    pump();
    CHECK((hle_input_vk(0x02) & 0x80) && (hle_input_vk(0x26) & 0x80) && (hle_input_vk(0x25) & 0x80),
          "M3, W and Left held");
    send_ev(SDL_EVENT_WINDOW_FOCUS_LOST);
    pump();
    CHECK(!(hle_input_vk(0x02) & 0x80), "M3 drag released (VK_RBUTTON up)");
    CHECK(!(hle_input_vk(0x26) & 0x80), "W camera pan released (VK_UP up)");
    CHECK(!(hle_input_vk(0x25) & 0x80), "Left arrow released (VK_LEFT up)");
    const uint8_t t0 = hle_input_vk(0x6B) & 1u;
    send_wheel(0.5f);
    pump();
    CHECK((hle_input_vk(0x6B) & 1u) == t0, "the 0.7 wheel fraction was dropped: 0.5 more is no zoom tap");
    send_wheel(0.5f);
    pump();
    CHECK((hle_input_vk(0x6B) & 1u) != t0, "a fresh full notch still zooms");
    send_wheel_x(1.0f);
    guest_frame();
    CHECK(hle_input_vk(0x27) & 0x80, "a sideways notch holds Right");
    send_ev(SDL_EVENT_WINDOW_FOCUS_LOST);
    pump();
    CHECK(!(hle_input_vk(0x27) & 0x80), "focus loss drops the sideways pan and the frames it owed");
    send_wheel_x(0.9f);
    send_ev(SDL_EVENT_WINDOW_FOCUS_LOST);
    send_wheel_x(0.2f);
    guest_frame();
    /* a notch would pan for PAN_MS_MAX's best part; the dropped fraction leaves only the short swipe tail */
    SDL_Delay(50);
    guest_frame();
    CHECK(!(hle_input_vk(0x27) & 0x80), "the 0.9 sideways fraction was dropped: 0.2 more is no notch");
    send_wheel_x(1.0f);
    guest_frame();
    CHECK(hle_input_vk(0x27) & 0x80, "a fresh full sideways notch still pans");
    SDL_Delay(PAN_MS_LIMIT);
    guest_frame();
    CHECK(!(hle_input_vk(0x27) & 0x80), "and the fresh pan ends on its own");
    send_key(SDL_SCANCODE_W, 0);
    send_key(SDL_SCANCODE_LEFT, 0);
    m.type = SDL_EVENT_MOUSE_BUTTON_UP;
    sc3k_input_handle_sdl_event(&m);
    pump();

    set_focus(1);
    send_key(SDL_SCANCODE_A, 1);
    pump();
    CHECK(hle_input_vk('A') & 0x80, "A held as a letter in an edit box");
    send_ev(SDL_EVENT_WINDOW_FOCUS_LOST);
    pump();
    CHECK(!(hle_input_vk('A') & 0x80), "focus loss releases the letter-mapped camera key");
    send_key(SDL_SCANCODE_A, 0);
    set_focus(0);

    static const Uint32 hide[] = {SDL_EVENT_WINDOW_MINIMIZED, SDL_EVENT_WINDOW_HIDDEN};
    for (size_t i = 0; i < sizeof hide / sizeof hide[0]; i++) {
        send_key(SDL_SCANCODE_D, 1);
        pump();
        send_ev(hide[i]);
        pump();
        CHECK(!(hle_input_vk(0x27) & 0x80), "window event 0x%X releases D", (unsigned)hide[i]);
        send_key(SDL_SCANCODE_D, 0);
    }

    send_key(SDL_SCANCODE_S, 1);
    pump();
    memset(&m, 0, sizeof m);
    m.type = SDL_EVENT_MOUSE_MOTION, m.motion.x = 5.0f, m.motion.y = 5.0f;
    for (int i = 0; i < 600; i++)
        sc3k_input_handle_sdl_event(&m);
    send_ev(SDL_EVENT_WINDOW_FOCUS_LOST);
    pump();
    CHECK(!(hle_input_vk(0x28) & 0x80), "reset survives a full input queue");
    send_key(SDL_SCANCODE_S, 0);
    pump();
}

/* ---- landmark effects ---- */

static const struct {
    uint32_t callback, vtable;
    int rows;
    uint64_t digest; /* FNV-1a of "type=value\n" over upstream lmbuff_pack.py's rows for that file */
} k_lm_site[SC3K_LM_SITES] = {
    {VA_CB_TYPES, 0x004CF4C4u, 45, 0},
    {VA_CB_HIER, 0x004CF4C4u, 45, 0},
    {VA_CB_LAND, 0x00B4B140u, 45, 0xBEEC52CC9036EFE5ull},
    {VA_CB_AURA, 0x00A9C434u, 40, 0x85DC47D2424A2B34ull},
    {VA_CB_CRIME, 0x00B7E140u, 20, 0x34F8FF0F6E6B22E6ull},
    {VA_CB_POLL, 0x009CB130u, 5, 0xFF5B7CA8CECAA6FEull},
    {VA_CB_VALVE, 0x00B4B140u, 40, 0x3E4339D2D0AF7824ull},
};

static uint32_t g_lm_section;

static void lm_feed(int site, uint32_t callback, uint32_t vtable) {
    memset(&g_lm.calls, 0, sizeof g_lm.calls);
    g_lm.bad = 0, g_lm.digest = 0xCBF29CE484222325ull;
    g_lm.ctx = 0x00B58720u + (uint32_t)site, g_lm.vtable = k_lm_site[site].vtable;
    MEM32(g_lm_section) = vtable;
    mach_enter();
    const uint32_t sp = g_esp, ecx = g_ecx, ebx = g_ebx;
    sc3k_landmarks_feed(site, g_lm_section, callback, g_lm.ctx);
    CHECK(g_esp == sp && g_ecx == ecx && g_ebx == ebx, "site %d leaves the guest registers alone", site);
    mach_leave();
}

static void lm_feed_all(void) {
    for (int i = 0; i < SC3K_LM_SITES; i++)
        lm_feed(i, k_lm_site[i].callback, k_lm_site[i].vtable);
}

static void lm_retype(void) {
    mach_enter();
    sc3k_landmarks_retype();
    mach_leave();
}

static uint32_t lm_attrib(uint32_t vt, uint32_t type, uint32_t group, uint32_t instance) {
    const uint32_t a = galloc(0x40), key = galloc(12);
    MEM32(a) = vt, MEM32(a + 8u) = type, MEM32(a + 0x20u) = key, MEM32(a + 0x30u) = lm_agent(type);
    MEM32(key) = 0x207EDC0Eu, MEM32(key + 4u) = group, MEM32(key + 8u) = instance;
    g_lm.attribs[g_lm.nattribs++] = a;
    return a;
}

static int lm_is(uint32_t a, uint32_t type) {
    return MEM32(a + 8u) == type && MEM32(a + 0x30u) == lm_agent(type);
}

static void test_landmarks(void) {
    section("landmark effects: off by default, nothing fed, nothing replayed");
    g_lm_section = galloc(0x14);
    g_lm.app = galloc(0xB0);
    const uint32_t app_vt = galloc(0x80), holder = galloc(4), cache = galloc(0x40);
    const uint32_t ids = galloc(4), ids_vt = galloc(0x20), it = galloc(4), it_vt = galloc(0x20);
    const uint32_t plain = galloc(0x60), thunked = galloc(0x60), odd = galloc(0x60), code = galloc(0x20);
    g_lm.ids = ids, g_lm.it = it;
    MEM32(g_lm.app) = app_vt, MEM32(app_vt + 0x44u) = VA_APP_CACHE;
    MEM32(g_lm.app + 0xACu) = holder, MEM32(holder) = cache;
    MEM32(VA_APP_GETTER) = 0xC3u, MEM32(VA_IDS_GETTER) = 0xC3u;
    MEM32(VA_CACHE_VT + 0x2Cu) = VA_CACHE_OPEN, MEM32(cache) = VA_CACHE_VT;
    MEM32(ids) = ids_vt, MEM32(ids_vt + 0x1Cu) = VA_IDS_FIND;
    MEM32(it) = it_vt, MEM32(it_vt + 0x8u) = VA_IT_RELEASE, MEM32(it_vt + 0x10u) = VA_IT_NEXT;
    MEM32(code) = 0xC308418Bu; /* mov eax, [ecx+8]; ret */
    MEM8(code + 8u) = 0xE9u, MEM32(code + 9u) = code - (code + 13u);
    MEM32(code + 16u) = 0xC30C418Bu; /* a getter of some other field */
    const uint32_t vts[3] = {plain, thunked, odd}, getters[3] = {code, code + 8u, code + 16u};
    for (int i = 0; i < 3; i++)
        MEM32(vts[i] + 0x14u) = VA_ATTRIB_KEY, MEM32(vts[i] + 0x50u) = getters[i];

    /* 0x57E/9580 is the table's venue of size 3 (18193), 0x57E/9500 government size 4 (18124) */
    const uint32_t venue = lm_attrib(plain, 18002u, 0x57Eu, 9580u);
    const uint32_t hall = lm_attrib(thunked, 18044u, 0x57Eu, 9500u);
    const uint32_t imported = lm_attrib(plain, 18000u, 0x12345678u, 9580u);
    const uint32_t house = lm_attrib(plain, 4100u, 0x57Eu, 9501u);
    const uint32_t strange = lm_attrib(odd, 18000u, 0x57Eu, 9502u);
    const uint32_t unbound = lm_attrib(plain, 18000u, 0x57Eu, 9507u);
    MEM32(unbound + 0x30u) = 0x1234u;
    g_lm.attribs[g_lm.nattribs++] = 0x10u; /* not an object */
    const uint32_t vec = galloc(4 * 0x1C);
    const struct {
        uint32_t group, instance, type;
    } ents[4] = {
        {0x57Eu, 9580u, 18002u}, {0x12345678u, 9580u, 18000u}, {0x57Eu, 9507u, 18000u}, {0x57Eu, 9500u, 18044u}};
    for (uint32_t i = 0; i < 4u; i++) {
        const uint32_t p = vec + i * 0x1Cu;
        MEM32(p) = 0x207EDC0Eu, MEM32(p + 4u) = ents[i].group, MEM32(p + 8u) = ents[i].instance;
        MEM32(p + 0xCu) = ents[i].type;
    }
    MEM32(cache + 0x28u) = vec, MEM32(cache + 0x2Cu) = vec + 4u * 0x1Cu;

    sc3k_landmarks_reset();
    for (int i = 0; i < SC3K_LM_SITES; i++) {
        lm_feed(i, k_lm_site[i].callback, k_lm_site[i].vtable);
        CHECK(!g_lm.calls && !sc3k_landmarks_restamp(i), "off: site %d feeds %d rows", i, g_lm.calls);
    }
    lm_retype();
    CHECK(!g_lm.opened && lm_is(venue, 18002u) && MEM32(vec + 0xCu) == 18002u, "off: exemplars untouched");
    sc3k_landmarks_set(1);
    lm_feed(SC3K_LM_TYPES, VA_CB_TYPES, 0x004CF4C4u);
    lm_retype();
    CHECK(!g_lm.calls && !g_lm.opened, "switching on mid-run waits for the next start");

    section("landmark effects: 45 types, upstream's 150 rows");
    sc3k_landmarks_reset();
    for (int i = 0; i < SC3K_LM_SITES; i++) {
        lm_feed(i, k_lm_site[i].callback, k_lm_site[i].vtable);
        CHECK(g_lm.calls == k_lm_site[i].rows && !g_lm.bad, "site %d: %d rows, %d bad", i, g_lm.calls, g_lm.bad);
        CHECK(!k_lm_site[i].digest || g_lm.digest == k_lm_site[i].digest, "site %d rows %s=%s .. %s", i, g_lm.first_key,
              g_lm.first_value, g_lm.last_value);
        if (i == SC3K_LM_TYPES)
            CHECK(!strcmp(g_lm.first_key, "18111") &&
                      !strcmp(g_lm.first_value, "lmbuff18111:0x2026960B,0x41F56C4C,0x41F8379B"),
                  "declared %s=%s", g_lm.first_key, g_lm.first_value);
        if (i == SC3K_LM_HIERARCHY) CHECK(!strcmp(g_lm.last_value, "18000"), "parent %s", g_lm.last_value);
    }
    for (int i = 0; i < SC3K_LM_SITES; i++)
        CHECK(sc3k_landmarks_restamp(i) == (i == SC3K_LM_CRIME || i == SC3K_LM_POLLUTION), "restamp %d", i);
    CHECK(!sc3k_landmarks_restamp(-1) && !sc3k_landmarks_restamp(SC3K_LM_SITES), "restamp out of range");
    sc3k_landmarks_set(0);
    CHECK(sc3k_landmarks_restamp(SC3K_LM_CRIME), "switching off mid-run waits for the next start");

    section("landmark effects: retype table landmarks only, type and agent type together");
    lm_retype();
    CHECK(g_lm.walked == 7 && g_lm.opened == 1 && g_lm.released == 1, "walk %d open %d release %d", g_lm.walked,
          g_lm.opened, g_lm.released);
    CHECK(lm_is(venue, 18193u) && lm_is(hall, 18124u), "types %u %u", MEM32(venue + 8u), MEM32(hall + 8u));
    CHECK(lm_is(imported, 18000u) && lm_is(house, 4100u) && lm_is(strange, 18000u), "stock exemplars kept");
    CHECK(MEM32(unbound + 8u) == 18000u && MEM32(unbound + 0x30u) == 0x1234u, "unexpected agent pointer: kept");
    CHECK(MEM32(vec + 0xCu) == 18193u && MEM32(vec + 0x28u) == 18000u && MEM32(vec + 0x44u) == 18000u &&
              MEM32(vec + 0x60u) == 18124u,
          "cache entries follow the retyped exemplars only");
    MEM32(vec + 0xCu) = 18002u;
    lm_retype();
    CHECK(lm_is(venue, 18193u) && MEM32(vec + 0xCu) == 18193u, "a second city load changes nothing but stale entries");

    section("landmark effects: unexpected guest data stays stock");
    MEM32(venue + 8u) = 18002u, MEM32(venue + 0x30u) = lm_agent(18002u), MEM32(vec + 0xCu) = 18002u;
    MEM32(cache + 0x2Cu) = vec - 0x1Cu;
    lm_retype();
    CHECK(lm_is(venue, 18193u) && MEM32(vec + 0xCu) == 18002u, "reversed entry list skipped");
    MEM32(cache + 0x2Cu) = vec + 0x1Du;
    lm_retype();
    CHECK(MEM32(vec + 0xCu) == 18002u, "ragged entry list skipped");
    MEM32(cache + 0x2Cu) = 0xFFFFFFFCu;
    lm_retype();
    CHECK(MEM32(vec + 0xCu) == 18002u, "runaway entry list skipped");
    MEM32(venue + 8u) = 18002u, MEM32(venue + 0x30u) = lm_agent(18002u);
    g_lm.deny_type = 18193u;
    lm_retype();
    CHECK(lm_is(venue, 18002u), "no agent type object for the new type: kept");
    g_lm.deny_type = 0;
    const int opened = g_lm.opened;
    MEM32(cache) = VA_CACHE_VT + 4u;
    lm_retype();
    MEM32(cache) = VA_CACHE_VT, MEM32(g_lm.app + 0xACu) = 0;
    lm_retype();
    MEM32(g_lm.app + 0xACu) = holder, MEM32(app_vt + 0x44u) = VA_APP_CACHE + 1u;
    lm_retype();
    MEM32(app_vt + 0x44u) = VA_APP_CACHE;
    CHECK(g_lm.opened == opened && lm_is(venue, 18002u), "wrong cache, no game data, wrong app: no walk");

    for (int bad = 0; bad < 3; bad++) {
        sc3k_landmarks_reset();
        sc3k_landmarks_set(1);
        if (bad == 0)
            lm_feed(SC3K_LM_TYPES, VA_CB_HIER, 0x004CF4C4u);
        else
            lm_feed(SC3K_LM_TYPES, VA_CB_TYPES, bad == 1 ? 0x004CF4C8u : 0x004CF4C4u);
        CHECK(g_lm.calls == (bad == 2 ? 45 : 0), "bad call %d: %d rows", bad, g_lm.calls);
        if (bad == 2) {
            mach_enter();
            sc3k_landmarks_feed(SC3K_LM_HIERARCHY, 0x10u, VA_CB_HIER, 0);
            mach_leave();
        }
        lm_feed_all();
        lm_retype();
        CHECK(!sc3k_landmarks_restamp(SC3K_LM_CRIME) && g_lm.opened == opened && lm_is(venue, 18002u),
              "declaration failed (%d): no rows, no retype, no replay", bad);
    }
    sc3k_landmarks_reset();
    sc3k_landmarks_set(1);
    lm_retype();
    CHECK(g_lm.opened == opened, "nothing declared yet: no retype");
    sc3k_landmarks_set(0);
}

int main(void) {
    sc3k_config_t *cfg = sc3k_config_global();
    cfg->gpu_glyphs = 1, cfg->modern_camera = 1, cfg->big_city_enabled = 1;
    hle_mem_init();
    if (!hle_vm_reserve(0x00620000u, 0x00790000u)) hle_fatal("selftest_mods: dense module span not reservable");
    win32hle_register(win32hle_kernel32);
    win32hle_register(win32hle_kernel32_ext);
    win32hle_register(win32hle_module);
    win32hle_register(win32hle_user32);
    win32hle_register(win32hle_gdi32);
    win32hle_register(win32hle_ddraw);
    if (!SDL_Init(SDL_INIT_VIDEO)) fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    section("seed_host_env: widescreen -r<W>x<H> from the config");
    cfg->start_w = 1600, cfg->start_h = 900;
    sc3k_win32_ext_register();
    const uint32_t cmd = api("kernel32.dll", "GetCommandLineA", 0);
    CHECK(cmd && strstr((const char *)hle_ptr(cmd), " -r1600x900") != NULL, "command line %s",
          cmd ? (const char *)hle_ptr(cmd) : "(none)");
    CHECK(api("user32.dll", "GetSystemMetrics", 1, 0u) == 1600u && api("user32.dll", "GetSystemMetrics", 1, 1u) == 900u,
          "screen 1600x900");
    test_qfs24(cfg);
    test_qfs24_bounds();
    test_traverse();
    test_ecocursor();
    test_gridcap();
    test_reglist();
    test_sprjournal(cfg);
    test_camera(cfg);
    test_sim(cfg);
    test_trains();
    test_focus();
    test_glyphs();
    test_input(cfg);
    test_focus_loss();
    test_landmarks();
    SDL_Quit();
    printf("selftest_mods: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
