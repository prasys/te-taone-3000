/* Adapted from nanofives/sc3kre re/harness/src/sc3resize_watersel.c (MIT).
 * Adapted from nanofives/sc3kre re/harness/src/sc3resize_natworld.c (MIT). */
/* Water colours: after SIMDIRT's stock palette load, rows 0..255 of palWater (id 6) and of the two map-edge
 * palettes (ids 7, 8; rows 256..511 are the ground wall) are overwritten. Original writes nothing, so switching
 * back is a plain reload of the player's files. Addresses are dense-rebased VAs. */
#include "sc3k_mods.h"

#include "sc3k_guest_call.h"
#include "win32hle.h"

#include <math.h>
#include <stdatomic.h>

#define HOLDER_PTR 0x00954A28u
#define LOAD_PALETTE 0x00946CCEu
#define GET_CITY 0x0094CB5Eu
#define GET_MESSAGES 0x00949A8Bu
#define CITY_VTABLE 0x007E3260u
#define MSG_LANDSCAPE 0x45462FD2u

#define FIRST_ID 6u
#define LAST_ID 8u
#define STOPS 6

/* {depth, r, g, b}; the values are upstream's own colours, none are taken from the game */
static const uint8_t k_stops[3][STOPS][4] = {
    {{0, 48, 96, 142}, {8, 32, 76, 128}, {25, 20, 54, 104}, {60, 12, 36, 78}, {110, 9, 28, 64}, {255, 7, 22, 52}},
    {{0, 88, 146, 186}, {7, 62, 122, 178}, {22, 42, 94, 156}, {50, 30, 70, 128}, {90, 24, 58, 110}, {255, 18, 46, 92}},
    {{0, 62, 122, 116}, {8, 42, 100, 98}, {25, 26, 76, 80}, {60, 16, 54, 62}, {110, 13, 44, 52}, {255, 10, 34, 42}},
};

static atomic_int g_look;
static int g_shown; /* game thread: the look the loaded tables hold, or were last asked to hold */
static uint32_t g_msg;

void sc3k_water_set(int look) {
    atomic_store(&g_look, look >= 0 && look <= 3 ? look : 0);
}

/* Monotone cubic (Fritsch-Carlson) through one channel's stops, sampled at depths 0..255. */
static void pchip(const uint8_t st[STOPS][4], int ch, uint8_t out[256][3]) {
    double d[STOPS - 1], m[STOPS];
    for (int i = 0; i < STOPS - 1; i++)
        d[i] = (double)(st[i + 1][ch] - st[i][ch]) / (st[i + 1][0] - st[i][0]);
    m[0] = d[0], m[STOPS - 1] = d[STOPS - 2];
    for (int i = 1; i < STOPS - 1; i++)
        m[i] = d[i - 1] * d[i] <= 0 ? 0 : 2 * d[i - 1] * d[i] / (d[i - 1] + d[i]);
    for (int x = 0, k = 0; x < 256; x++) {
        while (k < STOPS - 2 && x > st[k + 1][0])
            k++;
        const double h = st[k + 1][0] - st[k][0], t = (x - st[k][0]) / h;
        const double y = (1 + 2 * t) * (1 - t) * (1 - t) * st[k][ch] + t * (1 - t) * (1 - t) * h * m[k] +
                         t * t * (3 - 2 * t) * st[k + 1][ch] + t * t * (t - 1) * h * m[k + 1];
        const int v = (int)floor(y + 0.5);
        out[x][ch - 1] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
}

static uint16_t pack565(const uint8_t c[3]) {
    return (uint16_t)((c[0] >> 3u) * 0x800u + (c[1] >> 2u) * 0x20u + (c[2] >> 3u));
}

/* The wall ramps are the surface colour, a little greyer: 0.95 as bright on the lit side, 0.60 on the dark one. */
int sc3k_water_ramp(int look, unsigned id, uint16_t out[256]) {
    if (look < 1 || look > 3 || id < FIRST_ID || id > LAST_ID) return 0;
    uint8_t rgb[256][3];
    for (int ch = 1; ch <= 3; ch++)
        pchip(k_stops[look - 1], ch, rgb);
    for (int depth = 0; depth < 256; depth++) {
        if (id != FIRST_ID) {
            const double k = id == 7 ? 0.95 : 0.60, mix = id == 7 ? 0.12 : 0.05;
            const double grey = (rgb[depth][0] + rgb[depth][1] + rgb[depth][2]) / 3.0;
            for (int c = 0; c < 3; c++)
                rgb[depth][c] = (uint8_t)(int)floor(k * (rgb[depth][c] * (1 - mix) + grey * mix) + 0.5);
        }
        out[depth] = pack565(rgb[depth]);
    }
    return 1;
}

static int readable(uint32_t va, uint32_t n) {
    return va && hle_vm_readable_bytes(va) >= n;
}

/* The loaded table of palette `id`: {u8 loaded, u8, u16 rows - 1, u16 **rows}; 0 when it is not there. */
static uint32_t palette_entry(uint32_t holder, unsigned id) {
    if (!readable(holder, 0x2Cu)) return 0;
    const uint32_t table = MEM32(holder + 0xCu);
    if (!readable(table, (LAST_ID + 1u) * 8u)) return 0;
    return MEM8(table + id * 8u) ? table + id * 8u : 0;
}

/* Every row is checked before the first write, so a table is written whole or not at all. */
void sc3k_water_after_load(uint32_t holder, uint32_t id_arg) {
    const unsigned id = id_arg & 0xFFu;
    if (id < FIRST_ID || id > LAST_ID) return;
    const int look = atomic_load(&g_look);
    if (!look) {
        g_shown = 0;
        return;
    }
    const uint32_t entry = palette_entry(holder, id);
    uint16_t ramp[256];
    if (!entry || !sc3k_water_ramp(look, id, ramp)) return;
    const uint32_t height = MEM16(entry + 2u) + 1u, rows = MEM32(entry + 4u);
    if (height != (id == FIRST_ID ? 256u : 512u) || !readable(rows, height * 4u)) return;
    for (uint32_t y = 0; y < 256u; y++)
        if (!readable(MEM32(rows + y * 4u), 2u)) return;
    /* row y of the file, top down, is depth y; the buffer is the display's RGB565 */
    for (uint32_t y = 0; y < 256u; y++)
        MEM16(MEM32(rows + y * 4u)) = ramp[y];
    g_shown = look;
}

static void city_call(uint32_t city, uint32_t slot) {
    const uint32_t vt = MEM32(city);
    if (readable(vt + slot, 4u)) sc3k_guest_call(MEM32(vt + slot), city, 0, NULL);
}

/* What the game does on a landscape change (SIMDIRT FUN_10016c45), for the three water palettes. */
void sc3k_water_poll(void) {
    const int look = atomic_load(&g_look);
    if (look == g_shown || !readable(HOLDER_PTR, 4u) || !recomp_lookup(LOAD_PALETTE)) return;
    const uint32_t holder = MEM32(HOLDER_PTR);
    for (unsigned id = FIRST_ID; id <= LAST_ID; id++)
        if (!palette_entry(holder, id)) return;
    g_shown = look; /* one attempt per change; the calls below may pump messages and come back here */

    uint32_t city = sc3k_guest_call(GET_CITY, 0, 0, NULL);
    if (!readable(city, 4u) || MEM32(city) != CITY_VTABLE) city = 0;
    const uint32_t messages = sc3k_guest_call(GET_MESSAGES, 0, 0, NULL);
    if (city) {
        city_call(city, 0x21Cu);
        city_call(city, 0x234u);
    }
    for (uint32_t id = FIRST_ID; id <= LAST_ID; id++)
        sc3k_guest_call(LOAD_PALETTE, holder, 1, &id);
    if (!g_msg) {
        void *p = hle_alloc(16);
        if (p) g_msg = hle_va(p);
    }
    if (g_msg && readable(messages, 4u) && readable(MEM32(messages) + 0x10u, 4u)) {
        MEM32(g_msg) = MSG_LANDSCAPE;
        MEM32(g_msg + 4u) = 0;
        MEM32(g_msg + 8u) = 0;
        MEM32(g_msg + 12u) = 0;
        const uint32_t args[2] = {g_msg, 0};
        sc3k_guest_call(MEM32(MEM32(messages) + 0x10u), messages, 2, args);
    }
    if (city) {
        city_call(city, 0x220u);
        city_call(city, 0x238u);
    }
}
