/* Adapted from nanofives/sc3kre re/harness/src/sc3resize_lmbuff.c, re/harness/src/sc3mods.c,
 * re/tools/lmbuff_pack.py (MIT). */
/* Landmark effects. 45 agent types 18111..18195 (18100 + 10 x category + size) are declared under Landmarks (18000),
 * their effect rows are handed to the game's own ini callbacks, and landmark exemplars get the matching type in memory
 * before a city's occupants exist. Saves keep exemplar keys, so a city reopened without this resolves stock types.
 * Everything here runs on the guest thread, from hooks in lifted code; only the switch is touched from outside.
 * Addresses are dense-rebased VAs (work/lifted/dense_layout.json). */
#include "sc3k_guest_call.h"
#include "sc3k_landmarks_tab.h"
#include "sc3k_mods.h"
#include "win32hle.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define EXE_STRING_VTABLE (0x00400000u + 0xCF4C4u)
#define GEOM_ID_MANAGER (0x009E0000u + 0x1BEADu)
#define ADV_APP_GETTER (0x00820000u + 0x29E7Eu)
#define EXE_APP_ATTRIB_CACHE (0x00400000u + 0x632Eu)
#define INIT_CACHE_VTABLE (0x00A20000u + 0x2FB44u)

#define EXEMPLAR_TYPE 0x207EDC0Eu
#define TYPE_PARENT 18000u
#define TYPE_STOCK_LAST 18045u
#define ATTRIB_TYPE 0x8u
#define ATTRIB_AGENT 0x30u
#define CACHE_ENTRIES 0x28u
#define CACHE_ENTRY_SIZE 0x1Cu
#define CACHE_ENTRY_TYPE 0xCu
#define MAX_ATTRIBS 200000u

#define N_KEYS (sizeof k_lm_keys / sizeof *k_lm_keys)
#define N_CATS 9
#define N_SIZES 5
#define TEXT_CAP 80u
#define STR_SIZE 0x14u

enum { DECL_PENDING, DECL_OK, DECL_FAILED };

static atomic_int g_want;
static int g_latched = -1;
static int g_types, g_parents, g_decl;
static int g_fed[SC3K_LM_SITES];
static uint32_t g_buf; /* two cRZString objects and their characters, in guest memory */

void sc3k_landmarks_set(int enabled) {
    atomic_store(&g_want, enabled != 0);
}

/* The first hook to run fixes the answer for this process: types, rows and exemplars must agree. */
static int enabled(void) {
    if (g_latched < 0) g_latched = atomic_load(&g_want);
    return g_latched;
}

void sc3k_landmarks_reset(void) {
    g_latched = -1;
    g_types = g_parents = 0;
    g_decl = DECL_PENDING;
    memset(g_fed, 0, sizeof g_fed);
    g_buf = 0;
}

static int readable(uint32_t va, uint32_t n) {
    return va && hle_vm_readable_bytes(va) >= n;
}

/* The virtual at byte offset `slot` of obj, or 0 when obj does not look like an object. */
static uint32_t vslot(uint32_t obj, uint32_t slot) {
    if (!readable(obj, 4u)) return 0;
    const uint32_t vt = MEM32(obj);
    return readable(vt, slot + 4u) ? MEM32(vt + slot) : 0;
}

/* ---- declaring the types and feeding the rows ---- */

static void guest_string(uint32_t str, uint32_t chars, uint32_t vtable, const char *text) {
    const uint32_t n = (uint32_t)strlen(text);
    for (uint32_t i = 0; i <= n; i++)
        MEM8(chars + i) = (uint8_t)text[i];
    MEM32(str) = vtable;
    MEM32(str + 4u) = chars;
    MEM32(str + 8u) = chars + n;
    MEM32(str + 12u) = chars + n + 1u;
    MEM32(str + 16u) = 0;
}

/* The five row callbacks and the two registry callbacks are cdecl (key, value, context); all of them copy the
 * strings before keeping anything, so one pair of buffers is reused. */
static void call_row(uint32_t cb, uint32_t vtable, uint32_t ctx, uint32_t type, const char *value) {
    char key[12];
    snprintf(key, sizeof key, "%u", type);
    const uint32_t args[3] = {g_buf, g_buf + STR_SIZE, ctx};
    guest_string(args[0], g_buf + 2u * STR_SIZE, vtable, key);
    guest_string(args[1], g_buf + 2u * STR_SIZE + TEXT_CAP, vtable, value);
    sc3k_guest_call(cb, 0, 3, args);
}

static int scaled(int v, int size) {
    if (!v) return 0;
    int n = ((v < 0 ? -v : v) * (size + 1) + 2) / 4;
    if (n < 1) n = 1;
    return v < 0 ? -n : n;
}

static int row_text(int site, const lm_effect_t *e, int size, char *out, size_t cap) {
    size_t len = 0;
    out[0] = 0;
    switch (site) {
    case SC3K_LM_LANDVALUE: {
        const int amount[3] = {e->land_r, e->land_c, e->land_i};
        for (int i = 0; i < 3; i++)
            if (amount[i])
                len += (size_t)snprintf(out + len, cap - len, "%s%d:%c", len ? "," : "", scaled(amount[i], size),
                                        "RCI"[i]);
        break;
    }
    case SC3K_LM_AURA:
        if (e->aura_amount) snprintf(out, cap, "%d,%d", e->aura_radius, scaled(e->aura_amount, size));
        break;
    case SC3K_LM_CRIME:
        if (e->crime_amount) snprintf(out, cap, "%d,%d", e->crime_radius, scaled(e->crime_amount, size));
        break;
    case SC3K_LM_POLLUTION:
        if (e->air_amount) snprintf(out, cap, "%d:%d,0:0,0", scaled(e->air_amount, size), e->air_radius);
        break;
    case SC3K_LM_VALVE:
        for (int i = 0; i < 2; i++)
            if (e->valves[i].valve)
                len += (size_t)snprintf(out + len, cap - len, "%s%d:%d:%d", len ? "+" : "", e->valves[i].valve,
                                        scaled(e->valves[i].supply, size), scaled(e->valves[i].demand, size));
        break;
    default:
        break;
    }
    return out[0] != 0;
}

typedef struct {
    uint32_t callback, vtable;
} site_t;

static const site_t k_sites[SC3K_LM_SITES] = {
    [SC3K_LM_TYPES] = {0x00400000u + 0xCB70u, EXE_STRING_VTABLE},
    [SC3K_LM_HIERARCHY] = {0x00400000u + 0xCC08u, EXE_STRING_VTABLE},
    [SC3K_LM_LANDVALUE] = {0x00B00000u + 0x1C532u, 0x00B00000u + 0x4B140u},
    [SC3K_LM_AURA] = {0x00A60000u + 0x20A3u, 0x00A60000u + 0x3C434u},
    [SC3K_LM_CRIME] = {0x00B60000u + 0x689Eu, 0x00B60000u + 0x1E140u},
    [SC3K_LM_POLLUTION] = {0x009B0000u + 0x564Au, 0x009B0000u + 0x1B130u},
    [SC3K_LM_VALVE] = {0x00B00000u + 0x2E4ADu, 0x00B00000u + 0x4B140u},
};

/* Runs right after the stock EnumEntries at one of the seven sites, with that call's arguments. */
void sc3k_landmarks_feed(int site, uint32_t section_va, uint32_t callback_va, uint32_t context) {
    if (site < 0 || site >= SC3K_LM_SITES || !enabled()) return;
    const int declaring = site == SC3K_LM_TYPES || site == SC3K_LM_HIERARCHY;
    if (!declaring && g_decl == DECL_FAILED) return;
    const site_t *s = &k_sites[site];
    if (callback_va != s->callback || !readable(section_va, 4u) || MEM32(section_va) != s->vtable ||
        !recomp_lookup(callback_va)) {
        fprintf(stderr, "[landmarks] ini call %d is not the expected one; left stock\n", site);
        if (declaring) g_decl = DECL_FAILED;
        return;
    }
    if (!g_buf) g_buf = hle_va(hle_alloc(2u * STR_SIZE + 2u * TEXT_CAP));
    if (!g_buf) return;
    int n = 0;
    for (int cat = 1; cat <= N_CATS; cat++) {
        for (int size = 1; size <= N_SIZES; size++) {
            const uint32_t type = TYPE_PARENT + 100u + 10u * (uint32_t)cat + (uint32_t)size;
            char value[TEXT_CAP];
            if (site == SC3K_LM_TYPES) /* the text key of 18000 "Landmarks" */
                snprintf(value, sizeof value, "lmbuff%u:0x2026960B,0x41F56C4C,0x41F8379B", type);
            else if (site == SC3K_LM_HIERARCHY)
                snprintf(value, sizeof value, "%u", TYPE_PARENT);
            else if (!row_text(site, &k_lm_effects[cat - 1], size, value, sizeof value))
                continue;
            call_row(callback_va, s->vtable, context, type, value);
            n++;
        }
    }
    g_fed[site] = n;
    if (site == SC3K_LM_TYPES) g_types = n;
    if (site == SC3K_LM_HIERARCHY) g_parents = n;
    if (declaring && g_decl != DECL_FAILED && g_types && g_parents) g_decl = DECL_OK;
}

/* SIMSERV+0x776E / SIMECO+0x77D7: the layer keeps the stamp map saved with the city when the saved rows match the
 * live ones, and a live row the save lacks does not count. Replaying every occupant is the stock mismatch path. */
int sc3k_landmarks_restamp(int site) {
    return (site == SC3K_LM_CRIME || site == SC3K_LM_POLLUTION) && enabled() && g_fed[site] > 0;
}

/* ---- retyping the exemplars ---- */

static int key_index(uint32_t group, uint32_t instance) {
    for (size_t i = 0; i < N_KEYS; i++)
        if (k_lm_keys[i].group == group && k_lm_keys[i].instance == instance) return (int)i;
    return -1;
}

static uint32_t buff_type(int k) {
    return TYPE_PARENT + 100u + 10u * k_lm_keys[k].category + k_lm_keys[k].size;
}

static int stock_type(uint32_t t) {
    return t >= TYPE_PARENT && t <= TYPE_STOCK_LAST;
}

/* vt+0x50 must still be `mov eax, [ecx+8]; ret`, possibly behind jmp thunks, or +8 is not the type. */
static int plain_type_getter(uint32_t f) {
    for (int i = 0; i < 2 && readable(f, 5u) && MEM8(f) == 0xE9u; i++)
        f += 5u + MEM32(f + 1u);
    return readable(f, 4u) && MEM32(f) == 0xC308418Bu;
}

static uint32_t attrib_cache(void) {
    if (!readable(ADV_APP_GETTER, 1u) || !recomp_lookup(ADV_APP_GETTER)) return 0;
    const uint32_t app = sc3k_guest_call(ADV_APP_GETTER, 0, 0, NULL);
    /* The getter dereferences app+0xAC, which is null until the game data is up. */
    if (vslot(app, 0x44u) != EXE_APP_ATTRIB_CACHE || !readable(app + 0xACu, 4u) || !readable(MEM32(app + 0xACu), 4u))
        return 0;
    const uint32_t cache = sc3k_guest_call(EXE_APP_ATTRIB_CACHE, app, 0, NULL);
    return readable(cache, CACHE_ENTRIES + 8u) && MEM32(cache) == INIT_CACHE_VTABLE ? cache : 0;
}

/* The occupant reads the type dword, its simulation runs the cached agent type object: both move or neither. */
static int retype_attrib(uint32_t a, uint32_t ids, unsigned char *done) {
    if (!readable(a, ATTRIB_AGENT + 4u) || !plain_type_getter(vslot(a, 0x50u))) return 0;
    const uint32_t type = MEM32(a + ATTRIB_TYPE);
    if (!stock_type(type) && !(type > TYPE_PARENT + 110u && type <= TYPE_PARENT + 195u)) return 0;
    const uint32_t get_key = vslot(a, 0x14u);
    if (!get_key) return 0;
    const uint32_t key = sc3k_guest_call(get_key, a, 0, NULL);
    if (!readable(key, 12u) || MEM32(key) != EXEMPLAR_TYPE) return 0;
    const int k = key_index(MEM32(key + 4u), MEM32(key + 8u));
    if (k < 0) return 0;
    const uint32_t to = buff_type(k);
    if (type == to) {
        done[k] = 1;
        return 0;
    }
    if (!stock_type(type)) return 0;
    const uint32_t find = vslot(ids, 0x1Cu);
    if (!find) return 0;
    const uint32_t from_args[1] = {type}, to_args[1] = {to};
    const uint32_t old_agent = sc3k_guest_call(find, ids, 1, from_args);
    const uint32_t new_agent = sc3k_guest_call(find, ids, 1, to_args);
    if (!new_agent || !old_agent || MEM32(a + ATTRIB_AGENT) != old_agent) return 0;
    MEM32(a + ATTRIB_AGENT) = new_agent;
    MEM32(a + ATTRIB_TYPE) = to;
    done[k] = 1;
    return 1;
}

/* The cache keeps its own copy of every exemplar's type for its by-type lookup. */
static void retype_cache_entries(uint32_t cache, const unsigned char *done) {
    const uint32_t b = MEM32(cache + CACHE_ENTRIES), e = MEM32(cache + CACHE_ENTRIES + 4u);
    if (e <= b || (e - b) % CACHE_ENTRY_SIZE || (e - b) / CACHE_ENTRY_SIZE > MAX_ATTRIBS || !readable(b, e - b)) return;
    for (uint32_t p = b; p < e; p += CACHE_ENTRY_SIZE) {
        if (MEM32(p) != EXEMPLAR_TYPE || !stock_type(MEM32(p + CACHE_ENTRY_TYPE))) continue;
        const int k = key_index(MEM32(p + 4u), MEM32(p + 8u));
        if (k >= 0 && done[k]) MEM32(p + CACHE_ENTRY_TYPE) = buff_type(k);
    }
}

/* Runs on entry to the building layer's two Init methods, so before the city's occupants are made. A second run
 * finds nothing left to change unless the cache was rebuilt. */
void sc3k_landmarks_retype(void) {
    if (!enabled() || g_decl != DECL_OK) return;
    const uint32_t cache = attrib_cache();
    if (!cache || !readable(GEOM_ID_MANAGER, 1u) || !recomp_lookup(GEOM_ID_MANAGER)) {
        fprintf(stderr, "[landmarks] exemplar cache not available; landmarks keep their stock types\n");
        return;
    }
    const uint32_t ids = sc3k_guest_call(GEOM_ID_MANAGER, 0, 0, NULL);
    const uint32_t open = vslot(cache, 0x2Cu);
    const uint32_t it = open ? sc3k_guest_call(open, cache, 0, NULL) : 0;
    const uint32_t next = vslot(it, 0x10u), release = vslot(it, 0x8u);
    if (!ids || !next || !release) {
        fprintf(stderr, "[landmarks] exemplar walk not available; landmarks keep their stock types\n");
        return;
    }
    unsigned char done[N_KEYS] = {0};
    int n = 0;
    for (uint32_t i = 0; i < MAX_ATTRIBS; i++) {
        const uint32_t a = sc3k_guest_call(next, it, 0, NULL);
        if (!a) break;
        n += retype_attrib(a, ids, done);
    }
    sc3k_guest_call(release, it, 0, NULL);
    retype_cache_entries(cache, done);
    if (n) fprintf(stderr, "[landmarks] %d landmark exemplar(s) given effects\n", n);
}
