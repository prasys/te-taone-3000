/* Adapted from nanofives/sc3kre re/harness/src/sc3simrun.c (MIT). */
/* Engine mods called from the lifted shards (tools/sc3k_hooks.py puts the calls in). They run on a guest
 * thread inside lifted code, so the machine lock already serialises them; guest memory is reached only
 * through MEM*, never host pointers. Addresses are dense-rebased VAs (work/lifted/dense_layout.json). */
#include "sc3k_mods.h"

#include "sc3k_config.h"
#include "win32hle.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

#define GZGRAPHIC_BASE 0x00670000u
#define GZWIND_BASE 0x006E0000u
#define SIMINIT_BASE 0x00A20000u
#define SIMSPR_BASE 0x00B90000u
#define SIMUI_BASE 0x00C10000u
#define SPR_ZOOM_MASKS (SIMSPR_BASE + 0x624F0u)
#define SPR_SCROLL_STEPS 0x67690u
#define SPR_DRAG_DEADZONE 0x676A4u
#define SPR_PICK 0x00B9902Fu
/* Guest-supplied extents beyond the largest big map are corrupt; reject them before any arithmetic. */
#define MOD_MAX_GRID_DIM 4096u
#define MOD_MAX_ECO_CELLS (4u * 1024u * 1024u)

static int g_inited;
static int g_spr_wide;
static int g_rdata_synced;

static const sc3k_config_t *cfg(void) {
    return sc3k_config_global();
}

static void lazy_init(void) {
    if (!g_inited) sc3k_mods_init();
}

static int big_on(void) {
    return cfg()->big_city_enabled != 0;
}

/* Thiscall into lifted code from a hook whose caller flushed its registers (RECOMP_REGS_OUT): pushes the
 * stdcall args below the live guest esp and puts every register back afterwards. */
static uint32_t guest_thiscall(uint32_t va, uint32_t self, int nargs, const uint32_t *args) {
    recomp_func_t f = recomp_lookup(va);
    if (!f) return 0;
    const uint32_t sv[8] = {g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi};
    const uint32_t cur = g_cur_func;
    for (int i = nargs - 1; i >= 0; i--)
        PUSH32(g_esp, args[i]);
    PUSH32(g_esp, RECOMP_RETADDR);
    g_ecx = self;
    f();
    const uint32_t ret = g_eax;
    g_eax = sv[0], g_ecx = sv[1], g_edx = sv[2], g_ebx = sv[3], g_esp = sv[4], g_ebp = sv[5], g_esi = sv[6],
    g_edi = sv[7];
    g_cur_func = cur;
    return ret;
}

/* ---- SIMSPR .rdata camera feel (five per-zoom keyboard steps + right-drag dead zone) ---- */

static int sane_float(float v) {
    return isfinite(v) && v >= 0.0f && v <= 1024.0f;
}

static void sync_spr_rdata(const sc3k_config_t *c) {
    const hle_module_t *m = hle_module_by_name("simspr.dll");
    if (!m) return;
    float steps[5], dead;
    memcpy(steps, hle_ptr(m->base + SPR_SCROLL_STEPS), sizeof steps);
    memcpy(&dead, hle_ptr(m->base + SPR_DRAG_DEADZONE), sizeof dead);
    for (int i = 0; i < 5; i++)
        if (!sane_float(steps[i])) return;
    if (!sane_float(dead)) return;
    float step = c->camera_scroll_speed, dz = c->camera_drag_deadzone;
    if (!(step >= 1.0f && step <= 256.0f)) step = 32.0f;
    if (!(dz >= 0.0f && dz <= 79.0f)) dz = 12.0f;
    for (int i = 0; i < 5; i++)
        steps[i] = step;
    memcpy(hle_ptr(m->base + SPR_SCROLL_STEPS), steps, sizeof steps);
    memcpy(hle_ptr(m->base + SPR_DRAG_DEADZONE), &dz, sizeof dz);
    g_rdata_synced = 1;
}

void sc3k_mods_apply_config(const sc3k_config_t *c) {
    if (!c) c = cfg();
    g_spr_wide = c->big_city_enabled != 0;
    sync_spr_rdata(c);
    sc3k_glyphs_on_primary_present();
}

void sc3k_mods_init(void) {
    g_inited = 1;
    sc3k_glyphs_init();
    sc3k_mods_apply_config(cfg());
}

/* ---- edit-box focus (GZGraphicD window -> focus sink -> focused child) ---- */

int sc3k_mods_text_field_focused(void) {
    const uint32_t win = MEM32(GZGRAPHIC_BASE + 0x6CDB8u);
    if (!win || MEM32(win) != GZGRAPHIC_BASE + 0x1F740u) return 0;
    const uint32_t sink = MEM32(win + 0x30u);
    if (!sink || MEM32(sink) != GZWIND_BASE + 0x2DB80u) return 0;
    const uint32_t f = MEM32(sink + 0x2Cu);
    if (!f) return 0;
    const uint32_t vt = MEM32(f);
    if (vt == GZWIND_BASE + 0x2BF10u) return 1;
    if (vt == GZWIND_BASE + 0x2A8CCu || vt == SIMINIT_BASE + 0x30890u || vt == SIMUI_BASE + 0xA5F7Cu ||
        vt == SIMUI_BASE + 0xADCA0u)
        return MEM8(f + 0x111u) != 0;
    return 0;
}

/* ---- Big Cities: SIMDIRT terrain generator ---- */

static uint32_t g_dirt_n;

uint32_t sc3k_mod_dirt_depth(uint32_t cur_n) {
    g_dirt_n = cur_n;
    return big_on() && cur_n > 0x200u ? 9u : 8u;
}

/* The river is carved inside the same generator call, after the subdivision: 0 uses its latched size. */
static int river_big(uint32_t cur_n) {
    return big_on() && (cur_n ? cur_n : g_dirt_n) > 0x200u;
}
uint32_t sc3k_mod_river_alloc_bytes(uint32_t cur_n) {
    return river_big(cur_n) ? 0x8000u : 0x2000u;
}
uint32_t sc3k_mod_river_samples(uint32_t cur_n) {
    return river_big(cur_n) ? 0x1000u : 0x400u;
}
uint32_t sc3k_mod_river_shift(uint32_t cur_n) {
    return river_big(cur_n) ? 12u : 10u;
}

/* Occupant Z is packed into 8 bits, so the vertical extent never exceeds what a stock 256 map has. */
uint32_t sc3k_mod_clamp_z(uint32_t n) {
    return n > 256u ? 256u : n;
}

uint32_t sc3k_mod_largest_map_size(void) {
    if (!big_on()) return 256u;
    return (uint32_t)sc3k_config_snap_map_size(cfg()->big_city_size);
}

/* ---- QFS24: RefPack streams declare their size in 24 bits; walk the control bytes for the true one ---- */

#define QFS_MAX_IN (64u << 20)
#define QFS_MAX_OUT 0x10000000ull

/* Every read stays inside the stream's reserved run: a truncated stream ends the walk, never faults. */
static uint32_t qfs_true_size(uint32_t s, uint32_t declared) {
    const uint32_t avail = hle_vm_readable_bytes(s);
    if (avail < 5u || (MEM8(s) & 0x80u) != 0u || MEM8(s + 1u) != 0xFBu) return declared;
    const uint32_t hdr = (MEM8(s) & 1u) ? 5u : 2u;
    if (avail < hdr + 3u) return declared;
    const uint32_t field = (uint32_t)MEM8(s + hdr) << 16 | (uint32_t)MEM8(s + hdr + 1u) << 8 | MEM8(s + hdr + 2u);
    const uint32_t max_in = avail < QFS_MAX_IN ? avail : QFS_MAX_IN;
    uint32_t off = hdr + 3u;
    uint64_t total = 0;
    int ended = 0;
    while (off < max_in) {
        const uint32_t b0 = MEM8(s + off), left = max_in - off;
        uint32_t lit, cp, need;
        if (!(b0 & 0x80u)) {
            lit = b0 & 3u, cp = ((b0 >> 2) & 7u) + 3u, need = 2u + lit;
            if (left < need) break;
        } else if (!(b0 & 0x40u)) {
            if (left < 2u) break;
            lit = MEM8(s + off + 1u) >> 6, cp = (b0 & 0x3Fu) + 4u, need = 3u + lit;
            if (left < need) break;
        } else if (!(b0 & 0x20u)) {
            if (left < 4u) break;
            lit = b0 & 3u, cp = ((b0 & 0x0Cu) << 6) + MEM8(s + off + 3u) + 5u, need = 4u + lit;
            if (left < need) break;
        } else {
            const uint32_t n = (b0 & 0x1Fu) * 4u + 4u;
            if (n > 0x70u) {
                lit = b0 & 3u;
                if (left < 1u + lit) break;
                total += lit, ended = 1;
                break;
            }
            if (left < 1u + n) break;
            total += n, off += 1u + n;
            if (total > QFS_MAX_OUT) return declared;
            continue;
        }
        total += lit + cp, off += need;
        if (total > QFS_MAX_OUT) return declared;
    }
    if (!ended || total > QFS_MAX_OUT || (total & 0xFFFFFFull) != (uint64_t)(field & 0xFFFFFFu) ||
        (total & 0xFFFFFFull) != (uint64_t)(declared & 0xFFFFFFu))
        return declared;
    return (uint32_t)total;
}

uint32_t sc3k_mod_qfs24_decompress(uint32_t src_va, uint32_t dst_va, uint32_t orig_ret) {
    if (!big_on() || !src_va || !dst_va || !orig_ret) return orig_ret;
    return qfs_true_size(src_va, orig_ret);
}

uint32_t sc3k_mod_qfs24_size(uint32_t src_va, uint32_t orig_ret) {
    if (!big_on() || !src_va || !orig_ret) return orig_ret;
    return qfs_true_size(src_va, orig_ret);
}

/* ---- TRAVERSE: SIMRCI zone developers visit every tile of maps above 65,536 tiles ---- */

static uint32_t gcd_u32(uint32_t a, uint32_t b) {
    while (b) {
        const uint32_t t = a % b;
        a = b, b = t;
    }
    return a;
}

static uint32_t coprime_stride(uint32_t n) {
    uint32_t s = (uint32_t)((double)n * 0.6180339887) | 1u;
    while (gcd_u32(s, n) != 1u)
        s += 2u;
    return s;
}

int sc3k_mod_rci_traverse_next(uint32_t t, uint32_t out_x_va, uint32_t out_y_va, uint32_t *ret_val) {
    static uint32_t offset, stride, stride_n;
    if (!t || !out_x_va || !out_y_va || !ret_val || !big_on() || MEM32(t + 4u)) return 0;
    const int32_t amin = (int32_t)MEM32(t + 0x0Cu), bmin = (int32_t)MEM32(t + 0x10u);
    const int32_t amax = (int32_t)MEM32(t + 0x14u), bmax = (int32_t)MEM32(t + 0x18u);
    if (amax < amin || bmax < bmin) return 0;
    const uint64_t a64 = (uint64_t)((int64_t)amax - (int64_t)amin) + 1ull;
    const uint64_t b64 = (uint64_t)((int64_t)bmax - (int64_t)bmin) + 1ull;
    if (a64 > MOD_MAX_GRID_DIM || b64 > MOD_MAX_GRID_DIM) return 0;
    const uint64_t n64 = a64 * b64;
    if (n64 <= 65536ull) return 0;
    const uint32_t a = (uint32_t)a64, n = (uint32_t)n64;
    *ret_val = 0;
    if (MEM8(t) == 2u) return 1;
    const uint32_t c = MEM32(t + 0x2Cu);
    if (c >= n) {
        MEM8(t) = 2u;
        return 1;
    }
    if (stride_n != n) stride = coprime_stride(n), stride_n = n;
    if (c == 0) offset = (uint32_t)(((uint64_t)hle_ticks_ms() * 2654435761u) % n);
    const uint32_t v = (uint32_t)(((uint64_t)c * stride + offset) % n);
    MEM32(t + 0x2Cu) = c + 1u;
    MEM32(out_x_va) = v % a + (uint32_t)amin;
    MEM32(out_y_va) = v / a + (uint32_t)bmin;
    if (c + 1u == n) MEM8(t) = 2u;
    *ret_val = 1;
    return 1;
}

/* ---- ECOCURSOR: SIMECO list-mode cursors keep full (x, z) beside the game's wrapped u16 list ---- */

#define ECO_CURSORS 4
typedef struct {
    uint32_t cur, n, cap;
    uint32_t *xz;
} eco_list_t;
static eco_list_t g_eco[ECO_CURSORS];
static uint32_t g_eco_rng = 0x9E3779B9u;

static uint32_t eco_rand(void) {
    g_eco_rng ^= g_eco_rng << 13;
    g_eco_rng ^= g_eco_rng >> 17;
    g_eco_rng ^= g_eco_rng << 5;
    return g_eco_rng;
}

static eco_list_t *eco_find(uint32_t cur, int make) {
    for (int i = 0; i < ECO_CURSORS; i++)
        if (g_eco[i].cur == cur) return &g_eco[i];
    if (!make) return NULL;
    for (int i = 0; i < ECO_CURSORS; i++)
        if (!g_eco[i].cur) return g_eco[i].cur = cur, &g_eco[i];
    return NULL;
}

/* The game's own list is (z & 0xff) | (x & 0xff) << 8 in x-major raster order unless it shuffled it. */
static int eco_game_shuffled(uint32_t cur, int32_t x0, int32_t z0, int32_t z1, uint32_t n) {
    const uint32_t vec = MEM32(cur + 0x20u), end = MEM32(cur + 0x24u);
    if (!vec || end < vec) return 0;
    const uint32_t w = (uint32_t)(z1 - z0) + 1u, k = n < 64u ? n : 64u, cnt = (end - vec) >> 1;
    if (cnt < k || hle_vm_readable_bytes(vec) < 2u * k) return 0;
    for (uint32_t i = 0; i < k; i++) {
        const uint32_t x = (uint32_t)x0 + i / w, z = (uint32_t)z0 + i % w;
        if (MEM16(vec + 2u * i) != (uint16_t)((z & 0xFFu) | (x & 0xFFu) << 8)) return 1;
    }
    return 0;
}

void sc3k_mod_eco_cursor_build(uint32_t cur) {
    if (!cur) return;
    const int32_t x0 = (int32_t)MEM32(cur + 0x0Cu), z0 = (int32_t)MEM32(cur + 0x10u);
    const int32_t x1 = (int32_t)MEM32(cur + 0x14u), z1 = (int32_t)MEM32(cur + 0x18u);
    eco_list_t *l = eco_find(cur, 0);
    const int sane =
        x0 >= 0 && z0 >= 0 && x1 >= x0 && z1 >= z0 && x1 < (int32_t)MOD_MAX_GRID_DIM && z1 < (int32_t)MOD_MAX_GRID_DIM;
    const uint64_t n64 = sane ? ((uint64_t)(x1 - x0) + 1ull) * ((uint64_t)(z1 - z0) + 1ull) : 0;
    if (!big_on() || MEM32(cur + 4u) || !sane || (x1 < 256 && z1 < 256) || !n64 || n64 > MOD_MAX_ECO_CELLS) {
        if (l) l->n = 0;
        return;
    }
    if (!l) l = eco_find(cur, 1);
    if (!l) return;
    const uint32_t n = (uint32_t)n64;
    if (n > l->cap) {
        uint32_t *nx = (uint32_t *)realloc(l->xz, (size_t)n * sizeof *nx);
        if (!nx) {
            l->n = 0;
            return;
        }
        l->xz = nx, l->cap = n;
    }
    uint32_t k = 0;
    for (uint32_t x = (uint32_t)x0; x <= (uint32_t)x1; x++)
        for (uint32_t z = (uint32_t)z0; z <= (uint32_t)z1; z++)
            l->xz[k++] = x << 16 | z;
    if (eco_game_shuffled(cur, x0, z0, z1, n)) {
        g_eco_rng ^= hle_ticks_ms();
        for (uint32_t i = n - 1; i > 0; i--) {
            const uint32_t j = eco_rand() % (i + 1u), t = l->xz[i];
            l->xz[i] = l->xz[j], l->xz[j] = t;
        }
    }
    l->n = n;
}

int sc3k_mod_eco_cursor_next(uint32_t cur, uint32_t out_x_va, uint32_t out_y_va, uint32_t *ret_val) {
    const eco_list_t *l = eco_find(cur, 0);
    if (!big_on() || !l || !l->n || MEM32(cur + 4u)) return 0;
    *ret_val = 0;
    if (MEM8(cur) == 2u) return 1;
    const uint32_t idx = MEM32(cur + 0x2Cu);
    if (idx >= l->n) {
        MEM8(cur) = 2u;
        return 1;
    }
    MEM32(cur + 0x2Cu) = idx + 1u;
    MEM32(out_x_va) = l->xz[idx] >> 16;
    MEM32(out_y_va) = l->xz[idx] & 0xFFFFu;
    if (idx + 1u == l->n) MEM8(cur) = 2u;
    *ret_val = 1;
    return 1;
}

/* ---- GRIDCAP: power/water flood iterations reach at most `cap` cells, so scale them with the map ---- */

static uint32_t grid_cap(uint32_t stock, uint32_t width) {
    return big_on() && width > 256u ? stock * width / 128u : stock;
}
uint32_t sc3k_mod_power_cap(uint32_t layer_va) {
    return grid_cap(600u, MEM32(layer_va + 0x28u));
}
/* The water tick hands its grid header, whose width is the u16 at +8. */
uint32_t sc3k_mod_water_cap(uint32_t layer_va) {
    return grid_cap(500u, MEM16(layer_va + 8u));
}

/* ---- LIST_COUNT / LIST_FIND: SIMCITY registry std::lists (node +0 next, +4 prev, +8 value) ---- */

typedef struct {
    uint32_t head, val, node;
} rl_ent_t;
#define RL_TOMB 1u
#define RL_LISTS 64
enum { RL_UNINDEXED = 0, RL_INDEXED, RL_NEVER };
static rl_ent_t *g_rl;
static uint32_t g_rl_cap, g_rl_used;
static struct {
    uint32_t head;
    int state;
} g_rl_list[RL_LISTS];

static uint32_t rl_slot(uint32_t head, uint32_t val) {
    return ((val * 2654435761u) ^ (head * 40503u)) & (g_rl_cap - 1u);
}

static void rl_wipe(void) {
    if (g_rl) memset(g_rl, 0, (size_t)g_rl_cap * sizeof *g_rl);
    g_rl_used = 0;
    memset(g_rl_list, 0, sizeof g_rl_list);
}

static int *rl_state(uint32_t head, int make) {
    for (int i = 0; i < RL_LISTS; i++)
        if (g_rl_list[i].head == head) return &g_rl_list[i].state;
    if (!make) return NULL;
    for (int i = 0; i < RL_LISTS; i++)
        if (!g_rl_list[i].head) return g_rl_list[i].head = head, g_rl_list[i].state = RL_UNINDEXED, &g_rl_list[i].state;
    return NULL;
}

static rl_ent_t *rl_lookup(uint32_t head, uint32_t val) {
    if (!g_rl) return NULL;
    uint32_t i = rl_slot(head, val);
    for (uint32_t n = 0; n < g_rl_cap; n++, i = (i + 1u) & (g_rl_cap - 1u)) {
        if (!g_rl[i].head) return NULL;
        if (g_rl[i].head == head && g_rl[i].val == val) return &g_rl[i];
    }
    return NULL;
}

static int rl_grow(void) {
    rl_ent_t *old = g_rl;
    const uint32_t oc = old ? g_rl_cap : 0, nc = oc ? oc * 2u : 1u << 16;
    rl_ent_t *t = (rl_ent_t *)calloc(nc, sizeof *t);
    if (!t) return 0;
    g_rl = t, g_rl_cap = nc, g_rl_used = 0;
    for (uint32_t i = 0; i < oc; i++) {
        if (old[i].head <= RL_TOMB) continue;
        uint32_t j = rl_slot(old[i].head, old[i].val);
        while (g_rl[j].head)
            j = (j + 1u) & (g_rl_cap - 1u);
        g_rl[j] = old[i], g_rl_used++;
    }
    free(old);
    return 1;
}

static int rl_insert(uint32_t head, uint32_t val, uint32_t node) {
    if ((!g_rl || (g_rl_used + 1u) * 10u >= g_rl_cap * 6u) && !rl_grow()) return 0;
    if (rl_lookup(head, val)) return 0;
    uint32_t i = rl_slot(head, val);
    while (g_rl[i].head > RL_TOMB)
        i = (i + 1u) & (g_rl_cap - 1u);
    if (!g_rl[i].head) g_rl_used++;
    g_rl[i] = (rl_ent_t){head, val, node};
    return 1;
}

static void rl_never(uint32_t head) {
    rl_wipe();
    int *st = rl_state(head, 1);
    if (st) *st = RL_NEVER;
}

static uint32_t rl_walk(uint32_t head, uint32_t val) {
    uint32_t guard = 0;
    for (uint32_t p = MEM32(head); p != head && p && guard++ < 0x4000000u; p = MEM32(p))
        if (MEM32(p + 8u) == val) return p;
    return 0;
}

/* The two callers only test `== 1` (became non-empty) and `== 0`, so min(count, 2) answers both. */
uint32_t sc3k_mod_reg_list_count(uint32_t list_va) {
    const uint32_t head = MEM32(list_va);
    uint32_t n = 0;
    for (uint32_t p = MEM32(head); p != head && n < 2u; p = MEM32(p))
        n++;
    return n;
}

void sc3k_mod_reg_list_on_add(uint32_t list_va, uint32_t node_va) {
    const uint32_t head = MEM32(list_va);
    int *st = rl_state(head, 0);
    if (st && *st == RL_INDEXED && !rl_insert(head, MEM32(node_va + 8u), node_va)) rl_never(head);
}

uint32_t sc3k_mod_reg_list_find(uint32_t list_va, uint32_t val) {
    const uint32_t head = MEM32(list_va);
    int *st = rl_state(head, 1);
    if (st && *st == RL_UNINDEXED) {
        int ok = 1;
        for (uint32_t p = MEM32(head); p != head && ok; p = MEM32(p))
            ok = rl_insert(head, MEM32(p + 8u), p);
        if (ok)
            *st = RL_INDEXED;
        else
            rl_never(head), st = rl_state(head, 0);
    }
    if (st && *st == RL_INDEXED) {
        rl_ent_t *e = rl_lookup(head, val);
        if (!e) return 0;
        const uint32_t n = e->node;
        if (MEM32(n + 8u) == val && MEM32(MEM32(n) + 4u) == n && MEM32(MEM32(n + 4u)) == n) {
            e->head = RL_TOMB;
            return n;
        }
        rl_wipe();
    }
    return rl_walk(head, val);
}

void sc3k_mod_reg_list_clear(uint32_t list_va) {
    (void)list_va;
    rl_wipe();
}

/* ---- SPRJOURNAL: sprite realize/release records with 11-bit x/y ---- */

uint32_t sc3k_mod_spr_journal_pack(uint32_t op, uint32_t x, uint32_t y, uint32_t zoom) {
    lazy_init();
    if (!g_spr_wide) return (op & 0xFFu) | (x & 0xFFu) << 8 | (y & 0xFFu) << 16 | (zoom & 0xFFu) << 24;
    return (op & 3u) | (zoom & 7u) << 2 | (x & 0x7FFu) << 5 | (y & 0x7FFu) << 16;
}

int sc3k_mod_spr_journal_apply(uint32_t iso) {
    lazy_init();
    if (!g_spr_wide) return 0;
    const uint32_t lk = iso + 0x46Cu, lvt = MEM32(lk);
    const uint32_t w = MEM32(iso + 0x14u), h = MEM32(iso + 0x18u), live = MEM32(iso + 0x28u);
    guest_thiscall(MEM32(lvt + 4u), lk, 0, NULL);
    for (uint32_t rp = MEM32(iso + 0x448u); rp && rp < MEM32(iso + 0x44Cu); rp += 4u) {
        const uint32_t r = MEM32(rp), op = r & 3u, z = (r >> 2) & 7u, x = (r >> 5) & 0x7FFu, y = (r >> 16) & 0x7FFu;
        if ((op != 0 && op != 2u) || z > 4u || x >= w || y >= h) continue;
        if (z == live) {
            const uint32_t args[5] = {x, y, 1u, op == 2u ? 8u : 0x10u, 0};
            guest_thiscall(MEM32(MEM32(iso) + 0x78u), iso, 5, args);
            continue;
        }
        const uint32_t fl = MEM32(MEM32(iso + 0x24u) + 4u * x) + y * 0x14u + 0x10u;
        const uint16_t m = (uint16_t)MEM32(SPR_ZOOM_MASKS + 4u * z);
        MEM16(fl) = op == 2u ? (uint16_t)(MEM16(fl) | m) : (uint16_t)(MEM16(fl) & (uint16_t)~m);
    }
    MEM32(iso + 0x44Cu) = MEM32(iso + 0x448u);
    guest_thiscall(MEM32(lvt + 8u), lk, 0, NULL);
    return 1;
}

/* ---- OVERSCROLL + edge sliding: SIMSPR Translate, called with registers flushed (g_ebp = its frame) ---- */

static int pick_tile(uint32_t cm, int32_t sx, int32_t sy) {
    const uint32_t args[7] = {(uint32_t)sx, (uint32_t)sy, g_ebp + 8u, g_ebp + 0xCu, 1u, 0, 0};
    return (guest_thiscall(SPR_PICK, cm, 7, args) & 0xFFu) != 0;
}

static int step_allowed(uint32_t cm, int32_t w, int32_t h, int32_t cx, int32_t cy, int pct) {
    static const int8_t dir[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    if (pick_tile(cm, cx, cy)) return 1;
    const int32_t dx = w * (pct - 50) / 100, dy = h * (pct - 50) / 100;
    for (int i = 0; i < 8; i++)
        if (pick_tile(cm, cx + dir[i][0] * dx, cy + dir[i][1] * dy)) return 1;
    return 0;
}

int sc3k_mod_cam_translate_overscroll(uint32_t iso_va, float *dx, float *dy) {
    static const double cs[5][2] = {
        {0.9659258, 0.2588190}, {0.8660254, 0.5}, {0.7071068, 0.7071068}, {0.5, 0.8660254}, {0.2588190, 0.9659258}};
    static int last_sgn = 1;
    const sc3k_config_t *c = cfg();
    const uint32_t cm = MEM32(iso_va + 0x158u);
    const int pct = c->camera_overscroll > 95 ? 95 : c->camera_overscroll;
    if (!cm || pct <= 50) return 0;
    const int32_t w = (int32_t)MEM32(iso_va + 0x20u), h = (int32_t)MEM32(iso_va + 0x24u);
    const int32_t vx = (int32_t)lrintf(*dx), vy = (int32_t)lrintf(*dy);
    const int32_t x = w / 2 + vx, y = h / 2 + vy;
    if (step_allowed(cm, w, h, x, y, pct)) return 1;
    if (!c->camera_edge_slide || (!vx && !vy)) return 0;
    for (int k = 0; k < 5; k++)
        for (int t = 0; t < 2; t++) {
            const int sgn = t == 0 ? last_sgn : -last_sgn;
            const double co = cs[k][0], si = sgn * cs[k][1];
            const int32_t sdx = (int32_t)lrint((vx * co - vy * si) * co),
                          sdy = (int32_t)lrint((vx * si + vy * co) * co);
            if (!sdx && !sdy) continue;
            if (!step_allowed(cm, w, h, x - vx + sdx, y - vy + sdy, pct)) continue;
            *dx = (float)sdx, *dy = (float)sdy;
            last_sgn = sgn;
            return 1;
        }
    return 0;
}

/* ---- camera feel + simulation QoL ---- */

int32_t sc3k_mod_cam_drag_divisor(void) {
    const int d = cfg()->camera_drag_divisor;
    return -(int32_t)(d >= 1 && d <= 128 ? d : 2);
}

/* The edge handler clears the four scroll latches (+0x1e1 up, +0x1e2 down, +0x1e3 right, +0x1e4 left) on any
 * mouse move inside the view; re-latch the arrows still held so keyboard scrolling survives the mouse. */
void sc3k_mod_cam_drag_keep_arrows(uint32_t view_outer_va) {
    lazy_init();
    if (!g_rdata_synced) sync_spr_rdata(cfg());
    if (!cfg()->camera_arrows_keep || !MEM8(view_outer_va + 0x177u) || MEM8(view_outer_va + 0x1E6u)) return;
    static const uint8_t vk[4] = {0x26, 0x28, 0x27, 0x25};
    for (uint32_t i = 0; i < 4; i++)
        if (hle_input_vk(vk[i]) & 0x80u) MEM8(view_outer_va + 0x1E1u + i) = 1;
}

int sc3k_mod_sim_run_while_scrolling(void) {
    return cfg()->sim_run_while_scrolling != 0;
}

double sc3k_mod_sim_scroll_anim_rate(void) {
    return sc3k_mod_sim_run_while_scrolling() ? 60.0 : 0.0;
}

uint32_t sc3k_mod_sim_clock_ms(void) {
    const int ms = cfg()->sim_clock_ms;
    if (ms <= 0) return 1000u;
    return ms < 50 ? 50u : (uint32_t)ms;
}

float sc3k_mod_spr_budget(void) {
    const float value = cfg()->spr_budget;
    if (value == 0.0f) return 5.0f;
    return value >= 0.0f && value <= 200.0f ? value : 40.0f;
}

uint32_t sc3k_mod_spr_sleep_us(void) {
    const int value = cfg()->spr_sleep_us;
    if (value == 0) return 20000u;
    return value >= 0 && value <= 20000 ? (uint32_t)value : 1000u;
}

float sc3k_mod_hwy_speed(float original) {
    float factor = cfg()->hwy_speed;
    if (factor < 0.25f || factor > 4.0f) factor = 1.5f;
    return original * factor;
}

static atomic_uint g_nopause_windows;
static atomic_uint g_nopause_city_holds;

int sc3k_mod_nopause(void) {
    return cfg()->sim_nopause != 0;
}

int sc3k_mod_nopause_window(int opening) {
    if (opening) {
        if (!sc3k_mod_nopause()) return 0;
        atomic_fetch_add_explicit(&g_nopause_windows, 1u, memory_order_relaxed);
        return 1;
    }
    unsigned count = atomic_load_explicit(&g_nopause_windows, memory_order_relaxed);
    while (count && !atomic_compare_exchange_weak_explicit(&g_nopause_windows, &count, count - 1u, memory_order_relaxed,
                                                           memory_order_relaxed)) {
    }
    return count != 0;
}

int sc3k_mod_nopause_city_view(int holding) {
    if (holding) {
        if (!sc3k_mod_nopause() || !atomic_load_explicit(&g_nopause_windows, memory_order_relaxed)) return 0;
        atomic_fetch_add_explicit(&g_nopause_city_holds, 1u, memory_order_relaxed);
        return 1;
    }
    unsigned count = atomic_load_explicit(&g_nopause_city_holds, memory_order_relaxed);
    while (count && !atomic_compare_exchange_weak_explicit(&g_nopause_city_holds, &count, count - 1u,
                                                           memory_order_relaxed, memory_order_relaxed)) {
    }
    return count != 0;
}

/* Stock rolls rand(100) < 80 -> no siren. The fix rolls here instead and answers 0 (siren) or 100 (none): 20%
 * of the stock chance, and no new siren for 30 s after one was granted. */
#define SIREN_CHANCE_PCT 4u
#define SIREN_COOLDOWN_MS 30000u
static uint32_t g_siren_rng = 0x2545F491u, g_siren_last;
static int g_siren_any;

uint32_t sc3k_mod_siren_threshold(void) {
    if (!cfg()->sim_siren_fix) return 0x50u;
    const uint32_t now = hle_ticks_ms();
    if (g_siren_any && now - g_siren_last < SIREN_COOLDOWN_MS) return 100u;
    g_siren_rng ^= g_siren_rng << 13;
    g_siren_rng ^= g_siren_rng >> 17;
    g_siren_rng ^= g_siren_rng << 5;
    if (g_siren_rng % 100u >= SIREN_CHANCE_PCT) return 100u;
    g_siren_any = 1, g_siren_last = now;
    return 0;
}

/* cGZWinTextTicker::GZPaint (this = ticker + 4) steps +0x110 px once its timer passes +0x114 ms, then restarts the
 * timer and drops the overshoot. Stock 2 px / 50 ms lands on every 3rd or 4th frame at 60 fps, so the ticker
 * judders; smooth mode steps 1 px on every paint. Only the stock pair (or our own) is ever rewritten. */
#define TICKER_STEP 0x110u
#define TICKER_PERIOD 0x114u

void sc3k_mod_ticker_paint(uint32_t ticker_va) {
    if (!ticker_va || hle_vm_readable_bytes(ticker_va + TICKER_STEP) < 8u) return;
    const uint32_t step = MEM32(ticker_va + TICKER_STEP), period = MEM32(ticker_va + TICKER_PERIOD);
    const int smooth = cfg()->ticker_smooth;
    if (smooth && step == 2u && period == 50u)
        MEM32(ticker_va + TICKER_STEP) = 1u, MEM32(ticker_va + TICKER_PERIOD) = 0u;
    else if (!smooth && step == 1u && period == 0u)
        MEM32(ticker_va + TICKER_STEP) = 2u, MEM32(ticker_va + TICKER_PERIOD) = 50u;
}

uint32_t sc3k_mod_lv_avg_clamp(uint32_t sum, uint32_t count) {
    const uint32_t avg = count ? sum / count : 0;
    return cfg()->sim_lv_wrap_fix && avg > 255u ? 255u : avg;
}

uint32_t sc3k_mod_dstr256_clamp(uint32_t n) {
    return n > 256u ? 256u : n;
}

uint32_t sc3k_mod_churn_value(uint32_t kind, uint32_t orig) {
    return kind == 0u && sc3k_mod_no_churn_enabled() ? 0u : orig;
}

typedef struct {
    int8_t net, demand, min, max, x;
    uint32_t no_service;
} abandon_roll_t;

static const abandon_roll_t g_abandon_rolls[6] = {
    {0, 0, 0, 0, 0, 0x00B58014u},       {0, 0, 0, 0, 0, 0x00B5753Cu},       {0, 0, 0, 0, -0x40, 0x00B576CCu},
    {-0x38, -0x18, -0x50, -0x54, 0, 0}, {-0x34, -0x18, -0x50, -0x54, 0, 0}, {-0x38, -0x24, -0x64, -0x68, -0x40, 0},
};
static const int8_t g_abandon_posts[7] = {0, 0x0B, 0, 0x0B, -1, -1, -1};
static uint32_t g_abandon_would_roll, g_abandon_would_post, g_abandon_would_farm;
static uint32_t g_abandon_blocked_roll, g_abandon_blocked_post, g_abandon_blocked_farm, g_abandon_log_tick;
static void abandon_log(void) {
    static int trace = -1;
    if (trace < 0) trace = getenv("SC3K_PERF") != NULL || getenv("SC3K_TRACE_ABANDON") != NULL;
    if (!trace) return;
    const uint32_t now = hle_ticks_ms();
    if (now - g_abandon_log_tick < 60000u) return;
    g_abandon_log_tick = now;
    fprintf(stderr, "[sim] abandonment counters: would roll/post/farm %u/%u/%u; blocked %u/%u/%u\n",
            g_abandon_would_roll, g_abandon_would_post, g_abandon_would_farm, g_abandon_blocked_roll,
            g_abandon_blocked_post, g_abandon_blocked_farm);
}

int sc3k_mod_abandon_gentle_hold(int32_t raw, int32_t min, int32_t max, int share) {
    if (share < 0) share = 0;
    if (share > 100) share = 100;
    if (share == 0 || max < min) return 0;
    const int64_t line = (int64_t)min + ((int64_t)max - min) * share / 100;
    return (int64_t)raw >= line;
}

static int32_t frame_i32(int8_t off) {
    return (int32_t)MEM32((uint32_t)((int64_t)(int32_t)g_ebp + off));
}

uint32_t sc3k_mod_abandon_roll(uint32_t site, uint32_t orig) {
    if (site >= 6u) return orig;
    const sc3k_config_t *c = cfg();
    const int sandbox = c->sim_sandbox != 0;
    const int gentle = site >= 3u && c->sim_gentle;
    abandon_log();
    const abandon_roll_t *r = &g_abandon_rolls[site];
    if (r->x && hle_vm_readable_bytes((uint32_t)((int64_t)(int32_t)g_ebp + r->x)) < 4u) return orig;
    const uint32_t x = r->x ? MEM32((uint32_t)((int64_t)(int32_t)g_ebp + r->x)) : g_ebx;
    if (!x) return orig;
    if (site < 3u) {
        if (hle_vm_readable_bytes(r->no_service) < 4u || orig >= MEM32(r->no_service) / x) return orig;
    } else {
        if (x > INT32_MAX) return orig;
        const uint32_t net_va = (uint32_t)((int64_t)(int32_t)g_ebp + r->net);
        if (hle_vm_readable_bytes(net_va) < 4u) return orig;
        const int32_t net = frame_i32(r->net);
        const int64_t threshold = -((int64_t)net / (int32_t)x);
        if ((int32_t)orig >= threshold) return orig;
    }
    g_abandon_would_roll++;
    if (sandbox) {
        g_abandon_blocked_roll++;
        abandon_log();
        return site < 3u ? UINT32_MAX : INT32_MAX;
    }
    if (!gentle) return orig;
    if (hle_vm_readable_bytes(g_ebp + (uint32_t)(int32_t)r->demand) < 4u ||
        hle_vm_readable_bytes(g_ebp + (uint32_t)(int32_t)r->min) < 4u ||
        hle_vm_readable_bytes(g_ebp + (uint32_t)(int32_t)r->max) < 4u)
        return orig;
    const int32_t raw = frame_i32(r->demand), min = frame_i32(r->min), max = frame_i32(r->max);
    if (!sc3k_mod_abandon_gentle_hold(raw, min, max, c->sim_gentle_share)) return orig;
    g_abandon_blocked_roll++;
    abandon_log();
    return INT32_MAX;
}

int sc3k_mod_abandon_post(uint32_t site) {
    if (site >= 7u || hle_vm_readable_bytes(g_esp + 8u) < 4u) return 0;
    const uint32_t flags = MEM32(g_esp + 8u);
    if (!(flags & 2u)) return 0;
    g_abandon_would_post++;
    abandon_log();
    if (!cfg()->sim_sandbox) return 0;
    g_abandon_blocked_post++;
    const int8_t off = g_abandon_posts[site];
    if (off && hle_vm_readable_bytes((uint32_t)((int64_t)(int32_t)g_ebp + off)) &&
        MEM8((uint32_t)((int64_t)(int32_t)g_ebp + off))) {
        MEM32(g_esp + 8u) = (flags & ~3u) | 1u;
        return 0;
    }
    abandon_log();
    return 1;
}

int sc3k_mod_abandon_farm(uint32_t site) {
    (void)site;
    g_abandon_would_farm++;
    abandon_log();
    if (!cfg()->sim_sandbox) return 0;
    g_abandon_blocked_farm++;
    abandon_log();
    return 1;
}

#define SIREN_VEHICLES 256u
typedef struct {
    uint32_t actor;
    uint32_t vehicle;
    uint32_t state;
} siren_vehicle_t;
static siren_vehicle_t g_siren_vehicles[SIREN_VEHICLES];

static int siren_actor_valid(uint32_t actor) {
    return actor && actor <= UINT32_MAX - 0x94u && hle_vm_readable_bytes(actor + 0x38u) >= 4u &&
           MEM32(actor + 0x38u) == 0u && hle_vm_readable_bytes(actor + 0x90u) >= 4u;
}

static siren_vehicle_t *siren_vehicle(uint32_t actor, uint32_t vehicle, int create) {
    siren_vehicle_t *empty = NULL;
    for (uint32_t i = 0; i < SIREN_VEHICLES; i++) {
        siren_vehicle_t *entry = &g_siren_vehicles[i];
        if (entry->actor == actor && entry->vehicle == vehicle) return entry;
        if (!entry->vehicle && !empty) empty = entry;
    }
    return create ? empty : NULL;
}

void sc3k_mod_siren_position(uint32_t actor, uint32_t vehicle) {
    if (!cfg()->sim_siren_fix || !siren_actor_valid(actor)) return;
    const siren_vehicle_t *entry = siren_vehicle(actor, vehicle, 0);
    MEM32(actor + 0x90u) = entry ? entry->state : 0u;
}

void sc3k_mod_siren_state(uint32_t actor, uint32_t vehicle, uint32_t state) {
    if (!siren_actor_valid(actor) || !vehicle) return;
    siren_vehicle_t *entry = siren_vehicle(actor, vehicle, state != 0u);
    if (!entry) return;
    if (!state) {
        memset(entry, 0, sizeof *entry);
        return;
    }
    entry->actor = actor, entry->vehicle = vehicle, entry->state = state;
}

void sc3k_mod_siren_remove(uint32_t actor, uint32_t vehicle) {
    if (!actor || !vehicle) return;
    for (uint32_t i = 0; i < SIREN_VEHICLES; i++) {
        siren_vehicle_t *entry = &g_siren_vehicles[i];
        if (entry->actor == actor && entry->vehicle == vehicle) memset(entry, 0, sizeof *entry);
    }
}

void sc3k_mod_siren_started(uint32_t actor) {
    static int trace = -1;
    if (trace < 0) trace = getenv("SC3K_PERF") != NULL || getenv("SC3K_TRACE_SIREN") != NULL;
    if (!trace || !siren_actor_valid(actor)) return;
    const uint32_t id = MEM32(actor + 0x18u);
    if (id == 113u || id == 114u || id == 130u) fprintf(stderr, "[siren] started id=%u\n", id);
}

int sc3k_mod_no_churn_enabled(void) {
    return cfg()->sim_no_churn != 0;
}
