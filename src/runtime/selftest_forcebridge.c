/* selftest_forcebridge: sc3k_forcebridge.c against a small fake world in win32hle guest memory. builder() models the
 * reads and writes of the stock bridge builder that the lifted hooks change; call_site() is the hooked call. */
#include "sc3k_mods.h"
#include "win32hle.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

#define N 64
#define MGR_VTABLE 0x00AEC7BCu
#define BUILDER_VA 0x00AC122Au
#define VA(i) (0x00DF0000u + 16u * (uint32_t)(i))
enum { L_SURFACE, L_PIPE, L_SUBWAY, L_COUNT };
enum { TREE = 5, BUILDING = 2 };

static uint8_t g_height[N + 1][N + 1];
static uint8_t g_major[L_COUNT][N][N]; /* 0 = empty */
static uint8_t g_water[N][N];
static uint32_t g_mgr, g_layer[L_COUNT], g_occ[8], g_scratch;
static int g_mode, g_refs, g_guest_calls;
static char g_reason[200];

int sc3k_forcespan_get(void) {
    return g_mode;
}
void sc3k_forcespan_refuse(uint32_t manager_va, const char *reason) {
    CHECK(manager_va == g_mgr, "refusal names the manager");
    snprintf(g_reason, sizeof g_reason, "%s", reason);
}

static uint32_t galloc(uint32_t n) {
    void *p = hle_alloc(n);
    if (!p) hle_fatal("selftest_forcebridge: hle_alloc(%u)", n);
    memset(p, 0, n);
    return hle_va(p);
}

/* ---- fake game functions (thiscall, callee pops) ---- */
static void f_height(void) {
    g_guest_calls++;
    const int x = (int)A32(0), z = (int)A32(1);
    if (x < 0 || z < 0 || x > N || z > N) {
        MEM8(A32(2)) = 0x17;
        RET(0, 3);
    }
    MEM8(A32(2)) = g_height[x][z];
    RET(1, 3);
}
static void f_set_height(void) {
    g_guest_calls++;
    g_height[A32(0)][A32(1)] = (uint8_t)A32(2);
    RET(1, 3);
}
static void f_validate(void) {
    g_guest_calls++;
    const int x = (int)A32(0), z = (int)A32(1);
    for (int cx = x - 1; cx <= x; cx++)
        for (int cz = z - 1; cz <= z; cz++)
            for (int l = 0; l < L_COUNT; l++)
                if (cx >= 0 && cz >= 0 && cx < N && cz < N && g_major[l][cx][cz] && g_major[l][cx][cz] != TREE)
                    RET(0, 4);
    RET(1, 4);
}
static void f_occupant_at(void) {
    g_guest_calls++;
    const int x = (int)MEM32(A32(0)) >> 8, z = (int)MEM32(A32(0) + 4u) >> 8;
    for (int l = 0; l < L_COUNT; l++) {
        if (g_ecx != g_layer[l] || x < 0 || z < 0 || x >= N || z >= N || !g_major[l][x][z]) continue;
        MEM32(A32(1)) = g_occ[g_major[l][x][z]];
        g_refs++;
        RET(1, 2);
    }
    RET(0, 2);
}
static void f_major(void) {
    g_guest_calls++;
    RET(0x5A5A5A00u | (MEM32(g_ecx + 4u)), 0); /* like the game: only al is set */
}
static void f_release(void) {
    g_guest_calls++;
    g_refs--;
    RETV(0);
}

const recomp_dispatch_entry_t recomp_dispatch_table[] = {
    {0x00AC986Fu, f_validate}, {0x00ADA581u, f_set_height}, {0x00ADA5B5u, f_height}, {VA(0), f_occupant_at},
    {VA(1), f_major},          {VA(2), f_release},
};
const uint32_t recomp_dispatch_count = sizeof recomp_dispatch_table / sizeof *recomp_dispatch_table;

static void build_world(void) {
    if (!hle_vm_reserve(0x00AE0000u, 0x10000u)) hle_fatal("selftest_forcebridge: vtable page not reservable");
    MEM32(MGR_VTABLE + 0x144u) = BUILDER_VA;
    g_mgr = galloc(0x80);
    MEM32(g_mgr) = MGR_VTABLE;
    const uint32_t lvt = galloc(0x100);
    MEM32(lvt + 0x78u) = VA(0);
    for (int l = 0; l < L_COUNT; l++) {
        g_layer[l] = galloc(8);
        MEM32(g_layer[l]) = lvt;
        MEM32(g_mgr + 0x3Cu + 4u * (uint32_t)l) = g_layer[l];
    }
    const uint32_t ovt = galloc(0x100);
    MEM32(ovt + 0x54u) = VA(1), MEM32(ovt + 8u) = VA(2);
    for (uint32_t m = 1; m < 8; m++) {
        g_occ[m] = galloc(8);
        MEM32(g_occ[m]) = ovt, MEM32(g_occ[m] + 4u) = m;
    }
    g_scratch = galloc(64);
    g_esp = galloc(0x10000) + 0xF000u;
}

static void reset(uint8_t ground) {
    memset(g_height, ground, sizeof g_height);
    memset(g_major, 0, sizeof g_major);
    memset(g_water, 0, sizeof g_water);
    g_mode = SC3K_SPAN_BRIDGE;
    g_reason[0] = 0;
    g_guest_calls = 0;
}

/* ---- a drag: cells (lo + i, fixed) on axis 0, (fixed, lo + i) on axis 1; bend moves the last cell off the row ---- */
typedef struct {
    int axis, fixed, lo, n, bend;
    uint32_t net;
} drag_t;

static struct {
    int ran, armed, water_cells, span_lo, span_hi, deck, terraform, result_al;
} g_run;
static int g_decline, g_throw;

static void cell_of(const drag_t *d, int i, int *x, int *z) {
    int along = d->lo + i, across = d->fixed + (d->bend && i == d->n - 1);
    *x = d->axis ? across : along;
    *z = d->axis ? along : across;
}

static uint32_t path_of(const drag_t *d) {
    const uint32_t path = galloc(4), head = galloc(16);
    MEM32(path) = head;
    uint32_t prev = head;
    for (int i = 0; i < d->n; i++) {
        int x, z;
        cell_of(d, i, &x, &z);
        const uint32_t node = galloc(20);
        MEM32(node + 8u) = (uint32_t)x << 8, MEM32(node + 12u) = (uint32_t)z << 8;
        MEM32(prev) = node;
        prev = node;
    }
    MEM32(prev) = head;
    return path;
}

static uint32_t height_call(int x, int z, uint32_t out) {
    PUSH32(g_esp, out);
    PUSH32(g_esp, (uint32_t)z);
    PUSH32(g_esp, (uint32_t)x);
    PUSH32(g_esp, RECOMP_RETADDR);
    f_height();
    return g_eax & 0xFFu;
}

/* The bridge builder's walk and span-lowering loop, with the hooks where the lifted shard has them. */
static void builder(const drag_t *d, uint32_t frame) {
    const uint32_t cell = g_scratch, obj = g_scratch + 12u, out = g_scratch + 16u;
    sc3k_forcebridge_enter(g_mgr, frame);
    g_run.ran = 1;
    g_run.armed = sc3k_forcebridge_armed();
    int first = -1, last = -1, occupied = 0, deck = 255;
    for (int i = 0; i < d->n; i++) {
        int x, z;
        cell_of(d, i, &x, &z);
        MEM32(cell) = (uint32_t)x << 8, MEM32(cell + 4u) = (uint32_t)z << 8, MEM32(cell + 8u) = 0;
        const int w = sc3k_forcebridge_water(cell);
        if (!(w >= 0 ? w : g_water[x][z])) {
            if (first >= 0) break;
            continue;
        }
        if (first < 0) first = i;
        last = i;
        g_run.water_cells++;
        MEM32(obj) = 0;
        PUSH32(g_esp, obj);
        PUSH32(g_esp, cell);
        PUSH32(g_esp, RECOMP_RETADDR);
        g_ecx = g_layer[L_SURFACE];
        f_occupant_at();
        if (sc3k_forcebridge_armed()) sc3k_forcebridge_occupant(cell, obj);
        if (g_eax & 0xFFu) {
            occupied = 1;
            g_refs--;
        }
        if (sc3k_forcebridge_deck((uint32_t)x, (uint32_t)z, out) || height_call(x, z, out))
            if (MEM8(out) < deck) deck = MEM8(out);
    }
    g_run.result_al = 0;
    if (first < 0 || occupied) return;
    g_run.span_lo = first, g_run.span_hi = last, g_run.deck = deck;
    if (g_decline) {
        g_run.result_al = 1;
        return;
    }
    for (int i = first; i <= last + 1; i++) {
        for (int k = 0; k < 2; k++) {
            int x, z;
            cell_of(d, i, &x, &z);
            if (d->axis)
                x += k;
            else
                z += k;
            const uint32_t in = height_call(x, z, out);
            sc3k_forcebridge_lowered((uint32_t)x, (uint32_t)z, out);
            if (in && MEM8(out) > deck) g_height[x][z] = (uint8_t)deck;
        }
    }
    if (g_run.terraform) { /* the approaches: move the vertex line at position 1 of the drag */
        int x, z;
        cell_of(d, 1, &x, &z);
        g_height[x][z] = (uint8_t)(deck + 7);
        g_run.result_al = g_run.terraform == 2;
    }
}

/* the hooked `call [edx+0x144]` of FUN_10014a23; returns al */
static int call_site(const drag_t *d) {
    const uint32_t path = path_of(d), esp0 = g_esp;
    for (int i = 5; i >= 0; i--)
        PUSH32(g_esp, i == 1 ? path : i == 2 ? d->net : 0u);
    g_ecx = g_mgr;
    const int terraform = g_run.terraform;
    memset(&g_run, 0, sizeof g_run);
    g_run.terraform = terraform;
    const int fb = sc3k_forcebridge_begin();
    CHECK(g_ecx == g_mgr && g_esp == esp0 - 24u, "begin keeps the registers");
    if (fb == SC3K_FB_REFUSED) {
        g_esp += 24u;
        CHECK(g_esp == esp0, "refusal pops the arguments");
        return 1;
    }
    builder(d, g_esp - 8u);
    g_eax = (uint32_t)g_run.result_al;
    if (g_throw) {
        g_esp = esp0;
        return -1;
    }
    if (fb) sc3k_forcebridge_end();
    g_esp = esp0;
    return g_run.result_al;
}

static int heights_are(uint8_t v) {
    for (int x = 0; x <= N; x++)
        for (int z = 0; z <= N; z++)
            if (g_height[x][z] != v) return 0;
    return 1;
}

static void check_disarmed(const char *what) {
    MEM32(g_scratch) = 20u << 8, MEM32(g_scratch + 4u) = 30u << 8;
    CHECK(!sc3k_forcebridge_armed() && sc3k_forcebridge_water(g_scratch) == -1 &&
              !sc3k_forcebridge_deck(20, 30, g_scratch + 16u),
          "%s: disarmed", what);
}

static const drag_t FLAT = {0, 30, 8, 19, 0, 1};

/* A1: flat road, and the same along z for rail */
static void test_flat(void) {
    reset(82);
    CHECK(call_site(&FLAT) == 0, "A1 builds");
    CHECK(g_run.armed && g_run.span_lo == 4 && g_run.span_hi == 14 && g_run.water_cells == 11, "A1 span %d..%d (%d)",
          g_run.span_lo, g_run.span_hi, g_run.water_cells);
    CHECK(g_run.deck == 80 && heights_are(82), "A1 deck %d, ground unchanged", g_run.deck);
    CHECK(!g_reason[0] && !g_refs, "A1 no refusal, refs %d", g_refs);
    check_disarmed("A1");

    reset(82);
    const drag_t rail = {1, 12, 20, 9, 0, 2};
    CHECK(call_site(&rail) == 0 && g_run.water_cells == 1 && g_run.deck == 80 && heights_are(82),
          "rail along z, 9 cells: %d cells, deck %d", g_run.water_cells, g_run.deck);
}

/* A2: dry valley, plateau 88, floor 82 */
static void test_valley(void) {
    reset(88);
    for (int x = 20; x <= 34; x++)
        g_height[x][40] = g_height[x][41] = 82;
    uint8_t before[N + 1][N + 1];
    memcpy(before, g_height, sizeof before);
    const drag_t d = {0, 40, 12, 31, 0, 1};
    CHECK(call_site(&d) == 0 && g_run.deck == 86, "A2 deck %d", g_run.deck);
    CHECK(g_run.water_cells == 23, "A2 span cells %d", g_run.water_cells);
    CHECK(g_height[27][40] == 82 && g_height[27][41] == 82, "A2 floor unchanged");
    CHECK(!memcmp(before, g_height, sizeof before), "A2 ground unchanged");
}

/* A3: a ridge is refused before the builder */
static void test_ridge(void) {
    reset(82);
    for (int x = 18; x <= 22; x++)
        g_height[x][30] = 88;
    CHECK(call_site(&FLAT) == 1 && !g_run.ran, "A3 refused before the builder");
    CHECK(strstr(g_reason, "higher than both ends") != NULL, "A3 reason: %s", g_reason);
    check_disarmed("A3");
}

/* A6: occupied span cell, but trees pass; off map; pipes and subway under an approach */
static void test_occupied(void) {
    reset(82);
    g_major[L_SURFACE][17][30] = BUILDING;
    CHECK(call_site(&FLAT) == 1 && !g_run.ran && strstr(g_reason, "under the span"), "A6 refused: %s", g_reason);
    CHECK(heights_are(82) && !g_refs, "A6 nothing changed, refs %d", g_refs);
    check_disarmed("A6");

    reset(82);
    g_major[L_SURFACE][17][30] = TREE;
    CHECK(call_site(&FLAT) == 0 && g_run.water_cells == 11 && g_run.deck == 80, "a tree under the deck: %d cells",
          g_run.water_cells);
    CHECK(!g_reason[0] && !g_refs, "tree references released, %d", g_refs);

    reset(82);
    const drag_t off = {0, 30, N - 10, 15, 0, 1};
    CHECK(call_site(&off) == 1 && !g_run.ran && strstr(g_reason, "leaves the map"), "off map: %s", g_reason);

    /* deck 80: lo+3 = x 11 moves to 85 */
    reset(82);
    g_major[L_PIPE][11][30] = BUILDING;
    CHECK(call_site(&FLAT) == 1 && !g_run.ran && strstr(g_reason, "pipes or subway"), "pipes: %s", g_reason);
    CHECK(heights_are(82) && !g_refs, "pipes: nothing changed, refs %d", g_refs);
    reset(82);
    g_major[L_SUBWAY][23][29] = BUILDING;
    CHECK(call_site(&FLAT) == 1 && strstr(g_reason, "pipes or subway"), "subway at the far end: %s", g_reason);
    reset(82);
    g_major[L_SURFACE][11][29] = BUILDING;
    CHECK(call_site(&FLAT) == 1 && strstr(g_reason, "beside an approach"), "neighbour: %s", g_reason);
    reset(82);
    g_major[L_PIPE][8][30] = BUILDING; /* the end vertex does not move */
    CHECK(call_site(&FLAT) == 0 && !g_reason[0], "pipe at the drag's end: %s", g_reason);
}

static void expect_stock(const drag_t *d, int mode, const char *what) {
    reset(82);
    g_mode = mode;
    CHECK(call_site(d) == 0, "%s runs stock", what);
    CHECK(g_run.ran && !g_run.armed && !g_run.water_cells && heights_are(82) && !g_reason[0], "%s untouched", what);
    CHECK(!g_guest_calls, "%s: %d guest calls", what, g_guest_calls);
}

static void test_stock(void) {
    const drag_t shorter = {0, 30, 8, 8, 0, 1}, bent = {0, 30, 8, 19, 1, 1}, wire = {0, 30, 8, 19, 0, 3};
    expect_stock(&shorter, SC3K_SPAN_BRIDGE, "8 cells");
    expect_stock(&bent, SC3K_SPAN_BRIDGE, "bent drag");
    expect_stock(&wire, SC3K_SPAN_BRIDGE, "power line");
    expect_stock(&FLAT, SC3K_SPAN_OFF, "mode off");
    expect_stock(&FLAT, SC3K_SPAN_TUNNEL, "tunnel mode");
    MEM32(g_mgr) = MGR_VTABLE + 4u;
    expect_stock(&FLAT, SC3K_SPAN_BRIDGE, "another manager class");
    MEM32(g_mgr) = MGR_VTABLE;
}

static void test_restore_and_disarm(void) {
    reset(82);
    g_run.terraform = 2;
    CHECK(call_site(&FLAT) == 1 && heights_are(82), "a refusal after terraforming puts the vertices back");
    check_disarmed("stock refusal");
    reset(82);
    g_run.terraform = 1;
    CHECK(call_site(&FLAT) == 0 && g_height[9][30] == 87, "a built bridge keeps its approaches");
    g_run.terraform = 0;

    reset(82);
    g_decline = 1;
    CHECK(call_site(&FLAT) == 1 && heights_are(82), "a declined question changes nothing");
    g_decline = 0;
    check_disarmed("declined");

    reset(82);
    g_throw = 1;
    call_site(&FLAT); /* unwinds: end() never runs */
    g_throw = 0;
    sc3k_forcebridge_enter(g_mgr, g_esp - 32u);
    check_disarmed("next builder entry after an unwind");

    reset(82);
    g_ecx = g_mgr;
    for (int i = 5; i >= 0; i--)
        PUSH32(g_esp, i == 1 ? path_of(&FLAT) : i == 2 ? 1u : 0u);
    CHECK(sc3k_forcebridge_begin() == SC3K_FB_FORCED, "forced");
    sc3k_forcebridge_enter(g_mgr, g_esp - 40u);
    check_disarmed("another frame");
    sc3k_forcebridge_enter(g_mgr, g_esp - 8u);
    check_disarmed("a consumed request");
    g_esp += 24u;
}

int main(void) {
    hle_mem_init();
    build_world();
    test_flat();
    test_valley();
    test_ridge();
    test_occupied();
    test_stock();
    test_restore_and_disarm();
    printf("selftest_forcebridge: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
