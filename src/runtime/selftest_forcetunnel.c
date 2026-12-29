/* selftest_forcetunnel: force tunnel and the forced spans' dialog against win32hle guest memory. A fake game (dirt,
 * budget, network layers, path list, report) stands in for SIMNTWRK, and its drag build calls the hooks where the
 * lifted shards do. Prices are the ones the upstream measurements imply: tunnel 1000, raise and lower 25, road 10. */
#include "sc3k_mods.h"
#include "win32hle.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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

/* ---- the world ---- */
#define SIZE 128 /* cells per side */
#define VERTS (SIZE + 1)
#define PIECE_MAX 8
enum { OCC_NONE, OCC_FLORA, OCC_BUILDING, OCC_ROAD, OCC_PROTECTED, OCC_PORTAL, OCC_KINDS };

typedef struct {
    uint8_t alt[VERTS][VERTS], table[VERTS][VERTS], wet[SIZE][SIZE], occ[3][SIZE][SIZE];
    int64_t funds;
} world_t;
static world_t W;

typedef struct {
    int x, z, h, dir, length;
    uint32_t id;
} piece_t;
static piece_t g_piece[PIECE_MAX];
static int g_pieces, g_vertex_writes, g_refs, g_reports, g_stock_tunnels, g_answer = 1, g_stock_rejects;
static int g_road[8][2], g_roads, g_drag_cells;
static uint32_t g_report_msg, g_report_cost, g_drag_cost;
static char g_report_text[600];
static void (*g_during_question)(void);

/* ---- guest objects ---- */
static uint32_t galloc(uint32_t n) {
    void *p = hle_alloc(n);
    if (!p) hle_fatal("selftest_forcetunnel: hle_alloc(%u)", n);
    memset(p, 0, n);
    return hle_va(p);
}

static uint32_t g_mgr, g_dirt, g_budget, g_layer[3], g_occupant[OCC_KINDS], g_hl_root, g_hl, g_grid[SIZE];
static const uint32_t k_occ_id[OCC_KINDS] = {0, 7, 900, 11203, 901, 64};

static int in_cells(int x, int z) {
    return x >= 0 && z >= 0 && x < SIZE && z < SIZE;
}
static int in_verts(int x, int z) {
    return x >= 0 && z >= 0 && x < VERTS && z < VERTS;
}

static void f_alt(void) {
    const int x = (int)A32(0), z = (int)A32(1);
    if (!in_verts(x, z)) hle_fatal("selftest: altitude outside the map %d,%d", x, z);
    MEM8(A32(2)) = W.alt[x][z];
    RET(0, 3);
}
static void f_water_alt(void) {
    const int x = (int)A32(0), z = (int)A32(1);
    if (!in_verts(x, z)) hle_fatal("selftest: water outside the map %d,%d", x, z);
    MEM8(A32(2)) = W.table[x][z];
    RET(0, 3);
}
static void f_is_water(void) {
    RET(in_cells((int)A32(0), (int)A32(1)) && W.wet[A32(0)][A32(1)], 2);
}
static void f_count_x(void) {
    RET(SIZE, 0);
}
static void f_in_cell(void) {
    RET(in_cells((int)A32(0), (int)A32(1)), 2);
}
static void f_in_vertex(void) {
    RET(in_verts((int)A32(0), (int)A32(1)), 2);
}
static void f_delta(void) {
    RET(4, 0);
}
static void f_funds(void) {
    g_edx = (uint32_t)((uint64_t)W.funds >> 32);
    RET((uint32_t)W.funds, 0);
}
static void f_withdraw(void) {
    W.funds -= (int32_t)A32(0);
    RET(1, 1);
}
static void f_price_id(void) {
    RET(A32(0) == 0x3E86u ? 1000u : 0u, 1);
}
static void f_price(void) {
    RET(A32(0) == 9u || A32(0) == 10u ? 25u : 0u, 1);
}
static void f_layer_at(void) {
    int layer = 0;
    while (layer < 2 && g_layer[layer] != g_ecx)
        layer++;
    const int x = (int)MEM32(A32(0)) >> 8, z = (int)MEM32(A32(0) + 4u) >> 8;
    const int kind = in_cells(x, z) ? W.occ[layer][x][z] : OCC_NONE;
    if (kind) {
        MEM32(A32(1)) = g_occupant[kind];
        g_refs++;
    }
    RET(kind != OCC_NONE, 2);
}
static int kind_of(uint32_t va) {
    for (int i = 1; i < OCC_KINDS; i++)
        if (g_occupant[i] == va) return i;
    hle_fatal("selftest: unknown occupant");
    return 0;
}
static void f_occ_type(void) {
    const int k = kind_of(g_ecx);
    RET(k == OCC_FLORA ? 5 : k == OCC_BUILDING ? 1 : 2, 0);
}
static void f_occ_release(void) {
    g_refs--;
    RET(0, 0);
}
static void f_occ_id(void) {
    RET(k_occ_id[kind_of(A32(0))], 1);
}
static void f_may_replace(void) {
    const int k = kind_of(A32(1));
    RET(k == OCC_ROAD || k == OCC_PROTECTED, 2);
}
static void f_protected(void) {
    RET(A32(1) == k_occ_id[OCC_PROTECTED], 2);
}

static void f_set_vertex(void) {
    const int x = (int)A32(0), z = (int)A32(1);
    if (!in_verts(x, z)) hle_fatal("selftest: vertex write outside the map");
    W.alt[x][z] = (uint8_t)A32(2);
    g_vertex_writes++;
    for (int c = 0; c < 4; c++) {
        const int cx = x - 1 + (c & 1), cz = z - 1 + (c >> 1);
        if (in_cells(cx, cz) && W.occ[0][cx][cz] == OCC_FLORA) W.occ[0][cx][cz] = OCC_NONE;
    }
    RET(1, 4);
}
static void f_piece(void) {
    if (g_pieces >= PIECE_MAX) hle_fatal("selftest: too many pieces");
    const uint32_t pt = A32(1);
    g_piece[g_pieces++] = (piece_t){.x = (int)MEM32(pt) >> 8,
                                    .z = (int)MEM32(pt + 4u) >> 8,
                                    .id = A32(2),
                                    .h = (int)A32(3),
                                    .dir = (int)A32(4),
                                    .length = (int)A32(5)};
    RET(0, 6);
}

/* circular doubly linked path list: +0 next, +4 prev, +8 the point; the list object holds the sentinel */
static uint32_t node_new(void) {
    const uint32_t n = galloc(20);
    MEM32(n) = MEM32(n + 4u) = n;
    return n;
}
static void list_append(uint32_t list, uint32_t pt) {
    const uint32_t s = MEM32(list), n = node_new(), last = MEM32(s + 4u);
    for (uint32_t k = 0; k < 12u; k += 4u)
        MEM32(n + 8u + k) = MEM32(pt + k);
    MEM32(n) = s, MEM32(n + 4u) = last, MEM32(last) = n, MEM32(s + 4u) = n;
}
static void list_drop_last(uint32_t list) {
    const uint32_t s = MEM32(list), last = MEM32(s + 4u), prev = MEM32(last + 4u);
    if (last == s) hle_fatal("selftest: pop of an empty path");
    MEM32(prev) = s, MEM32(s + 4u) = prev;
}
static void f_pop(void) {
    list_drop_last(g_ecx);
    RET(0, 0);
}
static void f_push(void) {
    list_append(g_ecx, A32(0));
    RET(0, 1);
}
static void f_hl_root(void) {
    RET(g_hl_root, 0);
}
static void f_hl_get(void) {
    RET(g_hl, 0);
}
static void f_stock_tunnel(void) {
    g_stock_tunnels++;
    RET(0, 15);
}

static uint32_t g_report_vt_string;
static void f_report(void) {
    g_reports++;
    g_report_msg = A32(0), g_report_cost = A32(1);
    const uint32_t s = sc3k_forcespan_body(g_report_vt_string);
    const uint32_t a = MEM32(s), b = MEM32(s + 4u);
    CHECK(b >= a && b - a < sizeof g_report_text && MEM32(s + 8u) == b + 1u && !MEM8(b), "body is an STLport string");
    memcpy(g_report_text, hle_ptr(a), b - a);
    g_report_text[b - a] = 0;
    CHECK(sc3k_forcespan_body(g_report_vt_string) == g_report_vt_string, "one copy per report takes our text");
    CHECK(sc3k_forcespan_poll() == 0, "the report's own message loop shows nothing");
    for (int x = 0; x < SIZE; x++) /* the mouse moving over the dialog redraws the highlighter */
        for (int z = 0; z < SIZE; z++)
            MEM8(g_grid[x] + (uint32_t)z) = 0;
    MEM32(g_hl + 0x2Cu) = 0;
    if (g_during_question) g_during_question();
    RET(A32(1) ? (uint32_t)g_answer : 1u, 2);
}

/* The stock drag build as the lifted code runs it, with the two hooks where the shards have them. */
static int g_marks_at_build;
static void f_drag(void) {
    if (sc3k_forcetunnel_wants()) {
        uint32_t r = 0;
        if (sc3k_forcetunnel_drag(g_ecx, g_esp, &r)) RET(r, 8);
    }
    const uint32_t mgr = g_ecx, net = A32(2), cost = A32(3), pts = A32(5), count = A32(6);
    g_drag_cells = (int)count, g_drag_cost = cost;
    if (g_stock_rejects || (int64_t)cost > W.funds) RET(0, 8);
    g_marks_at_build = 0;
    for (uint32_t i = 0; i < count; i++)
        g_marks_at_build += MEM8(g_grid[MEM32(pts + 12u * i) >> 8] + (MEM32(pts + 12u * i + 4u) >> 8)) == 1;

    const uint32_t frame = galloc(0x200) + 0x100u, list = frame - 0x14u;
    MEM32(list) = node_new();
    for (uint32_t i = 0; i < count; i++)
        list_append(list, pts + 12u * i);
    MEM32(frame - 0x5Cu) = cost;

    const uint32_t out = galloc(12), sp0 = g_esp;
    g_esp -= 0x3Cu;
    for (uint32_t k = 0; k < 0x3Cu; k += 4u)
        MEM32(g_esp + k) = 0;
    MEM32(g_esp) = 0x0CC00000u, MEM32(g_esp + 4u) = count, MEM32(g_esp + 8u) = net, MEM32(g_esp + 0x30u) = out;
    int ft = -1;
    if (sc3k_forcetunnel_armed()) ft = sc3k_forcetunnel_build(mgr, frame, g_esp);
    if (ft < 0) {
        PUSH32(g_esp, RECOMP_RETADDR);
        f_stock_tunnel();
    } else {
        g_esp += 0x3Cu;
    }
    CHECK(g_esp == sp0, "the tunnel call site stays balanced");
    if (ft > 0) {
        list_drop_last(list);
        list_append(list, out);
    }
    g_roads = 0;
    for (uint32_t n = MEM32(MEM32(list)); n != MEM32(list) && g_roads < 8; n = MEM32(n), g_roads++)
        g_road[g_roads][0] = (int)MEM32(n + 8u) >> 8, g_road[g_roads][1] = (int)MEM32(n + 12u) >> 8;
    W.funds -= (int32_t)MEM32(frame - 0x5Cu);
    g_esp = sp0;
    RET(1, 8);
}

enum {
    M_ALT,
    M_WATER_ALT,
    M_IS_WATER,
    M_COUNT_X,
    M_IN_CELL,
    M_IN_VERTEX,
    M_DELTA,
    M_FUNDS,
    M_WITHDRAW,
    M_PRICE_ID,
    M_PRICE,
    M_LAYER_AT,
    M_OCC_TYPE,
    M_OCC_RELEASE,
    M_MAY_REPLACE,
    M_HL_GET,
};
#define MVA(i) (0x00DF0000u + 16u * (uint32_t)(i))
#define M(i, f) {MVA(i), f}
const recomp_dispatch_entry_t recomp_dispatch_table[] = {
    {0x00AC4136u, f_push},           {0x00AC6018u, f_report},   {0x00AC8919u, f_piece},
    {0x00AC9613u, f_set_vertex},     {0x00AD4A23u, f_drag},     {0x00ADA7F7u, f_protected},
    {0x00ADA93Du, f_occ_id},         {0x00ADB47Eu, f_pop},      {0x00ADC102u, f_stock_tunnel},
    {0x00AE1B37u, f_hl_root},        M(M_ALT, f_alt),           M(M_WATER_ALT, f_water_alt),
    M(M_IS_WATER, f_is_water),       M(M_COUNT_X, f_count_x),   M(M_IN_CELL, f_in_cell),
    M(M_IN_VERTEX, f_in_vertex),     M(M_DELTA, f_delta),       M(M_FUNDS, f_funds),
    M(M_WITHDRAW, f_withdraw),       M(M_PRICE_ID, f_price_id), M(M_PRICE, f_price),
    M(M_LAYER_AT, f_layer_at),       M(M_OCC_TYPE, f_occ_type), M(M_OCC_RELEASE, f_occ_release),
    M(M_MAY_REPLACE, f_may_replace), M(M_HL_GET, f_hl_get),
};
const uint32_t recomp_dispatch_count = sizeof recomp_dispatch_table / sizeof *recomp_dispatch_table;

static uint32_t object(uint32_t bytes) {
    const uint32_t obj = galloc(bytes), vt = galloc(0x200);
    MEM32(obj) = vt;
    return obj;
}
static void slot(uint32_t obj, uint32_t at, uint32_t va) {
    MEM32(MEM32(obj) + at) = va;
}

static void build_game(void) {
    g_dirt = object(8);
    static const uint32_t dirt[][2] = {{0x48, M_ALT},     {0x50, M_WATER_ALT}, {0x54, M_IS_WATER},  {0xA8, M_COUNT_X},
                                       {0xAC, M_COUNT_X}, {0xD0, M_IN_CELL},   {0xD8, M_IN_VERTEX}, {0xEC, M_DELTA}};
    for (size_t i = 0; i < sizeof dirt / sizeof *dirt; i++)
        slot(g_dirt, dirt[i][0], MVA(dirt[i][1]));
    g_budget = object(8);
    slot(g_budget, 0x10, MVA(M_FUNDS)), slot(g_budget, 0x14, MVA(M_WITHDRAW));
    slot(g_budget, 0x54, MVA(M_PRICE_ID)), slot(g_budget, 0x58, MVA(M_PRICE));
    for (int i = 0; i < 3; i++) {
        g_layer[i] = object(8);
        slot(g_layer[i], 0x78, MVA(M_LAYER_AT));
    }
    for (int i = 1; i < OCC_KINDS; i++) {
        g_occupant[i] = object(8);
        slot(g_occupant[i], 0x54, MVA(M_OCC_TYPE)), slot(g_occupant[i], 0x08, MVA(M_OCC_RELEASE));
    }
    g_mgr = object(0x48);
    slot(g_mgr, 0xF0, 0x00AD4A23u), slot(g_mgr, 0x13C, 0x00ADC102u), slot(g_mgr, 0x140, 0x00AC6018u);
    slot(g_mgr, 0x14C, MVA(M_MAY_REPLACE));
    MEM32(g_mgr + 0x30u) = g_dirt, MEM32(g_mgr + 0x38u) = g_budget;
    for (uint32_t i = 0; i < 3u; i++)
        MEM32(g_mgr + 0x3Cu + 4u * i) = g_layer[i];

    g_hl_root = object(8);
    slot(g_hl_root, 0x8C, MVA(M_HL_GET));
    g_hl = galloc(0x80);
    const uint32_t a = galloc(0x20), b = galloc(0x20), rows = galloc(4 * SIZE);
    MEM32(g_hl + 0x6Cu) = a, MEM32(a + 0xCu) = b, MEM32(b + 0xCu) = rows;
    for (int x = 0; x < SIZE; x++)
        MEM32(rows + 4u * (uint32_t)x) = g_grid[x] = galloc(SIZE);
    g_report_vt_string = galloc(16);

    CHECK(hle_vm_reserve(0x00AF0000u, 0x10000u) != 0, "portal tables reserved");
    static const uint32_t tables[24] = {64 << 8,    63 << 8,    64 << 8 | 2,    63 << 8 | 2,
                                        18019 << 8, 18020 << 8, 18019 << 8 | 2, 18020 << 8 | 2};
    for (uint32_t i = 0; i < 24u; i++)
        MEM32(0x00AF1FD8u + 4u * i) = tables[i];
}

/* ---- driving a drag ---- */
static void flat(int height, int water) {
    memset(&W, 0, sizeof W);
    memset(W.alt, height, sizeof W.alt);
    memset(W.table, water, sizeof W.table);
    W.funds = 100000;
}

static void reset_log(void) {
    g_pieces = g_vertex_writes = g_reports = g_stock_tunnels = g_roads = g_drag_cells = 0;
    g_report_msg = g_report_cost = g_drag_cost = 0;
    g_report_text[0] = 0;
    g_answer = 1, g_stock_rejects = 0, g_during_question = NULL;
}

/* The tool's Apply: mark the cells in the highlighter and call manager vt+0xf0. */
static int drag_cells(int net, const int (*cell)[2], int n, uint32_t road_cost) {
    const uint32_t pts = galloc(12u * (uint32_t)n + 12u);
    for (int i = 0; i < n; i++) {
        MEM32(pts + 12u * (uint32_t)i) = (uint32_t)cell[i][0] << 8;
        MEM32(pts + 12u * (uint32_t)i + 4u) = (uint32_t)cell[i][1] << 8;
        if (in_cells(cell[i][0], cell[i][1])) MEM8(g_grid[cell[i][0]] + (uint32_t)cell[i][1]) = 1;
    }
    MEM32(g_hl + 0x2Cu) = 0x23u;
    const uint32_t sp = g_esp;
    PUSH32(g_esp, 0x88u);
    PUSH32(g_esp, (uint32_t)n);
    PUSH32(g_esp, pts);
    PUSH32(g_esp, 0x55u);
    PUSH32(g_esp, road_cost);
    PUSH32(g_esp, (uint32_t)net);
    PUSH32(g_esp, 0x22u);
    PUSH32(g_esp, 0x11u);
    PUSH32(g_esp, RECOMP_RETADDR);
    g_ecx = g_mgr;
    f_drag();
    CHECK(g_esp == sp, "drag leaves esp balanced (%u != %u)", g_esp, sp);
    CHECK(!g_refs, "%d occupant references left", g_refs);
    return (int)(g_eax & 0xFFu);
}

static int g_cells[300][2];
static int drag(int net, int x0, int z0, int dx, int dz, int n) {
    for (int i = 0; i < n; i++)
        g_cells[i][0] = x0 + i * dx, g_cells[i][1] = z0 + i * dz;
    return drag_cells(net, (const int (*)[2])g_cells, n, 10u * (uint32_t)n);
}

static int moved_vertices(const world_t *before, int *up, int *down) {
    int n = 0;
    *up = *down = 0;
    for (int x = 0; x < VERTS; x++)
        for (int z = 0; z < VERTS; z++) {
            const int d = W.alt[x][z] - before->alt[x][z];
            if (!d) continue;
            n++;
            if (d > 0)
                *up += d;
            else
                *down -= d;
        }
    return n;
}

static world_t g_before;
static void expect_refusal(const char *name, int result, const char *reason) {
    CHECK(result == 0, "%s: drag result %d", name, result);
    CHECK(!memcmp(&W, &g_before, sizeof W), "%s: the city changed", name);
    CHECK(!g_pieces && !g_vertex_writes && !g_drag_cells && !g_reports, "%s: something ran before the refusal", name);
    CHECK(sc3k_forcespan_poll() == 1, "%s: a refusal is queued", name);
    CHECK(g_reports == 1 && g_report_cost == 0 && g_report_msg == 0x284u, "%s: OK-only report", name);
    CHECK(!strncmp(g_report_text, "Cannot force a tunnel: ", 23) && strstr(g_report_text, reason),
          "%s: wanted \"%s\", got \"%s\"", name, reason, g_report_text);
    CHECK(sc3k_forcespan_poll() == 0, "%s: shown once", name);
}
#define REFUSED(name, call, reason)                                                                                    \
    do {                                                                                                               \
        reset_log();                                                                                                   \
        g_before = W;                                                                                                  \
        const int r_ = (call);                                                                                         \
        expect_refusal(name, r_, reason);                                                                              \
    } while (0)

/* An accepted tunnel: heights, pieces, road ends and money. */
static void expect_built(const char *name, int result, int moved, int up, int down, uint32_t cost) {
    int u, d;
    const int m = moved_vertices(&g_before, &u, &d);
    CHECK(result == 1, "%s: drag result %d (%s)", name, result, g_report_text);
    CHECK(m == moved && u == up && d == down, "%s: moved %d +%d -%d, wanted %d +%d -%d", name, m, u, d, moved, up,
          down);
    CHECK(g_before.funds - W.funds == (int64_t)cost, "%s: charged %lld, wanted %u", name,
          (long long)(g_before.funds - W.funds), cost);
    CHECK(g_reports == 1 && g_report_msg == 0x253u && g_report_cost == cost, "%s: asked %u (msg %x)", name,
          g_report_cost, g_report_msg);
    CHECK(g_pieces == 2 && g_drag_cells == 4 && g_roads == 2 && !g_stock_tunnels, "%s: %d pieces, %d cells, %d roads",
          name, g_pieces, g_drag_cells, g_roads);
    CHECK(g_marks_at_build == 4, "%s: highlighter put back (%d)", name, g_marks_at_build);
}

static void check_portals(const char *name, int x0, int z0, int dx, int dz, int n, int net, int h) {
    const int dir = dx < 0 ? 0 : dz < 0 ? 1 : dx > 0 ? 2 : 3;
    const uint32_t table = net == 1 ? 0x00AF1FD8u : 0x00AF1FE8u;
    for (int i = 0; i < 2; i++) {
        const int at = i ? n - 2 : 1, d = i ? (dir + 2) & 3 : dir;
        CHECK(g_piece[i].x == x0 + at * dx && g_piece[i].z == z0 + at * dz, "%s: portal %d at %d,%d", name, i,
              g_piece[i].x, g_piece[i].z);
        CHECK(g_piece[i].id == MEM32(table + 4u * (uint32_t)d) && g_piece[i].dir == d && g_piece[i].h == h &&
                  g_piece[i].length == n - 2,
              "%s: portal %d id %u dir %d h %d length %d", name, i, g_piece[i].id, g_piece[i].dir, g_piece[i].h,
              g_piece[i].length);
    }
    CHECK(g_road[0][0] == x0 && g_road[0][1] == z0 && g_road[1][0] == x0 + (n - 1) * dx &&
              g_road[1][1] == z0 + (n - 1) * dz,
          "%s: road ends %d,%d and %d,%d", name, g_road[0][0], g_road[0][1], g_road[1][0], g_road[1][1]);
}

/* ---- cases ---- */
static void test_off(void) {
    flat(32, 30);
    for (int mode = 0; mode <= 2; mode += 2) {
        sc3k_forcespan_set(mode);
        reset_log();
        g_before = W;
        CHECK(drag(1, 20, 20, 1, 0, 10) == 1, "mode %d: stock drag", mode);
        CHECK(g_drag_cells == 10 && g_drag_cost == 100 && g_stock_tunnels == 1 && !g_pieces && !g_reports,
              "mode %d: drag untouched", mode);
    }
    sc3k_forcespan_set(SC3K_SPAN_TUNNEL);
    reset_log();
    CHECK(drag(4, 20, 20, 1, 0, 10) == 1 && g_drag_cells == 10 && !g_reports, "highway stays stock");
    reset_log();
    slot(g_mgr, 0x13C, 0x00AC4136u);
    CHECK(drag(1, 20, 20, 1, 0, 10) == 1 && g_drag_cells == 10 && !g_reports, "another manager stays stock");
    slot(g_mgr, 0x13C, 0x00ADC102u);
    reset_log();
    slot(g_dirt, 0x54, 0);
    CHECK(drag(1, 20, 20, 1, 0, 10) == 1 && g_drag_cells == 10 && !g_reports, "a missing method stays stock");
    slot(g_dirt, 0x54, MVA(M_IS_WATER));
    CHECK(sc3k_forcetunnel_build(g_mgr, 0, 0) == -1, "unarmed tunnel call is stock");
}

/* The numbers in upstream verify/ftberlin and verify/forcetunnel RESULTS.md, on the flat ground they ran on. */
static void test_measured(void) {
    static const struct {
        const char *name;
        int net, x0, z0, dx, dz, n, moved;
        uint32_t cost;
    } k[] = {
        {"berlin A road", 1, 52, 35, 0, 1, 10, 14, 7350 + 20},
        {"berlin B road", 1, 28, 59, 1, 0, 10, 14, 7350 + 20},
        {"berlin C rail", 2, 51, 55, 1, 0, 10, 14, 7350 + 20},
        {"berlin long road", 1, 10, 100, 1, 0, 40, 74, 38850 + 20},
        {"berlin 7 cells", 1, 50, 90, 0, 1, 7, 8, 4200 + 20},
        {"westward", 1, 40, 12, -1, 0, 10, 14, 7350 + 20},
        {"northward", 2, 12, 40, 0, -1, 10, 14, 7350 + 20},
    };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        flat(32, 30);
        for (int c = 0; c < k[i].n; c++)
            W.occ[0][k[i].x0 + c * k[i].dx][k[i].z0 + c * k[i].dz] = OCC_FLORA;
        reset_log();
        g_before = W;
        const int r = drag(k[i].net, k[i].x0, k[i].z0, k[i].dx, k[i].dz, k[i].n);
        expect_built(k[i].name, r, k[i].moved, 4 * k[i].moved, 0, k[i].cost);
        check_portals(k[i].name, k[i].x0, k[i].z0, k[i].dx, k[i].dz, k[i].n, k[i].net, 32);
        char want[160];
        snprintf(want, sizeof want, "Build a %d-cell tunnel for %%s? This includes moving the ground at %d points.",
                 k[i].n - 2, k[i].moved);
        CHECK(!strcmp(g_report_text, want), "%s: question \"%s\"", k[i].name, g_report_text);
        CHECK(sc3k_forcespan_poll() == 0, "%s: nothing queued", k[i].name);
    }
    /* case f: flat 84 over water table 82, the cut would flood, so the mound */
    flat(84, 82);
    reset_log();
    g_before = W;
    expect_built("flat mound over water", drag(1, 22, 17, 1, 0, 10), 14, 56, 0, 7350 + 20);
    check_portals("flat mound over water", 22, 17, 1, 0, 10, 1, 84);
    /* case c / plateau S4: with the water low enough the cut moves fewer vertices */
    flat(84, 60);
    reset_log();
    g_before = W;
    expect_built("flat cut", drag(1, 22, 17, 1, 0, 10), 8, 0, 32, 7200 + 20);
    check_portals("flat cut", 22, 17, 1, 0, 10, 1, 80);
    /* a hill that already covers the tunnel moves nothing */
    flat(32, 30);
    for (int x = 22; x <= 30; x++)
        for (int z = 0; z < VERTS; z++)
            W.alt[x][z] = 36;
    reset_log();
    g_before = W;
    expect_built("stock hill", drag(1, 20, 20, 1, 0, 12), 0, 0, 0, 9000 + 20);
    CHECK(!strcmp(g_report_text, "Build a 10-cell tunnel for %s?"), "plain question \"%s\"", g_report_text);
}

static void test_refusals(void) {
    flat(32, 30);
    REFUSED("short", drag(1, 20, 20, 1, 0, 4), "at least 5 cells");
    REFUSED("long", drag(1, 0, 3, 1, 0, 257), "longer than 256 cells");
    REFUSED("off the map", drag(1, 122, 20, 1, 0, 10), "leaves the map");
    for (int i = 0; i < 10; i++)
        g_cells[i][0] = 20 + (i < 5 ? i : 5), g_cells[i][1] = 20 + (i < 5 ? 0 : i - 5);
    REFUSED("bent", drag_cells(1, (const int (*)[2])g_cells, 10, 100), "straight line");
    for (int i = 0; i < 10; i++)
        g_cells[i][0] = 20 + i + (i >= 4), g_cells[i][1] = 20;
    REFUSED("gap", drag_cells(1, (const int (*)[2])g_cells, 10, 100), "straight line");

    flat(32, 30);
    W.wet[24][20] = 1;
    REFUSED("water on the run", drag(1, 20, 20, 1, 0, 10), "water in the way");
    flat(32, 30);
    W.wet[24][21] = 1;
    REFUSED("water beside a moved vertex", drag(1, 20, 20, 1, 0, 10), "water in the way");
    flat(32, 30);
    for (int x = 0; x <= 20; x++) /* a bank behind the near portal, at its water table: every level digs it */
        for (int z = 0; z < VERTS; z++)
            W.alt[x][z] = W.table[x][z] = 36;
    REFUSED("water table", drag(1, 20, 20, 1, 0, 11), "below the water level");

    for (int kind = OCC_BUILDING; kind <= OCC_PORTAL; kind++) {
        if (kind == OCC_PORTAL) continue;
        flat(32, 30);
        W.occ[0][25][21] = (uint8_t)kind; /* beside the run, where the mound must rise */
        REFUSED("occupied beside the run", drag(1, 20, 20, 1, 0, 10), "a building or another network");
    }
    flat(32, 30);
    W.occ[2][25][20] = OCC_ROAD;
    REFUSED("a road above the tunnel, moved ground", drag(1, 20, 20, 1, 0, 10), "a building or another network");
    flat(32, 30);
    W.occ[1][21][20] = OCC_PROTECTED;
    REFUSED("protected piece on a portal cell", drag(1, 20, 20, 1, 0, 10), "a building or another network");
    flat(32, 30);
    W.occ[1][21][20] = OCC_ROAD;
    reset_log();
    g_before = W;
    expect_built("replaceable piece on a portal cell", drag(1, 20, 20, 1, 0, 10), 14, 56, 0, 7370);

    flat(32, 30);
    W.occ[0][25][20] = OCC_PORTAL;
    REFUSED("portal on the run", drag(1, 20, 20, 1, 0, 10), "already a tunnel");
    flat(32, 30);
    W.occ[0][10][20] = W.occ[0][50][20] = OCC_PORTAL;
    REFUSED("inside a tunnel", drag(1, 20, 20, 1, 0, 10), "already a tunnel");
    W.occ[0][14][20] = OCC_PORTAL; /* a whole tunnel before the run: not inside one */
    reset_log();
    g_before = W;
    expect_built("beyond a tunnel", drag(1, 20, 20, 1, 0, 10), 14, 56, 0, 7370);

    flat(32, 30);
    W.funds = 7369;
    REFUSED("funds", drag(1, 20, 20, 1, 0, 10), "not enough money");
    W.funds = 7370;
    reset_log();
    g_before = W;
    expect_built("exact funds", drag(1, 20, 20, 1, 0, 10), 14, 56, 0, 7370);
    CHECK(W.funds == 0, "exact funds spent");
    flat(32, 30);
    W.funds = -5;
    REFUSED("in debt", drag(1, 20, 20, 1, 0, 10), "not enough money");

    flat(32, 30);
    W.funds = 10000000;
    REFUSED("too many points", drag(1, 5, 60, 1, 0, 110), "move at 214 points (the limit is 200)");
    flat(32, 30);
    for (int x = 0; x < VERTS; x++) /* one end on a plateau 120 above the other: the spread runs away */
        for (int z = 0; z < VERTS; z++)
            W.alt[x][z] = x > 63 ? 180 : 60;
    REFUSED("too much spread", drag(1, 60, 64, 1, 0, 8), "more than 24 cells");

    flat(32, 30);
    MEM32(0x00AF1FD8u) = 0;
    REFUSED("no tunnel piece", drag(1, 40, 20, -1, 0, 10), "no tunnel piece");
    MEM32(0x00AF1FD8u) = 64 << 8;
}

static void spend_on_question(void) {
    W.funds = 100;
}
static void dig_on_question(void) {
    W.alt[24][20] = 40;
}
static void wet_on_question(void) {
    W.wet[25][20] = 1;
}

static void test_answers(void) {
    flat(32, 30);
    reset_log();
    g_answer = 0;
    g_before = W;
    CHECK(drag(1, 20, 20, 1, 0, 10) == 0, "No: the drag builds nothing");
    CHECK(!memcmp(&W, &g_before, sizeof W) && !g_pieces && !g_vertex_writes && !g_drag_cells, "No: nothing changed");
    CHECK(g_reports == 1 && sc3k_forcespan_poll() == 0, "No: no second dialog");

    static void (*const change[])(void) = {spend_on_question, dig_on_question, wet_on_question};
    for (int i = 0; i < 3; i++) {
        flat(32, 30);
        reset_log();
        g_during_question = change[i];
        CHECK(drag(1, 20, 20, 1, 0, 10) == 0 && !g_pieces && !g_vertex_writes && !g_drag_cells,
              "change %d during the question: nothing built", i);
        g_during_question = NULL;
        CHECK(sc3k_forcespan_poll() == 1 && strstr(g_report_text, "changed while"), "change %d: says why", i);
    }

    flat(32, 30);
    reset_log();
    g_stock_rejects = 1;
    g_before = W;
    CHECK(drag(1, 20, 20, 1, 0, 10) == 0, "stock refuses the drag");
    CHECK(!memcmp(&W, &g_before, sizeof W) && !g_pieces && !sc3k_forcetunnel_armed(), "and nothing is charged");
    CHECK(sc3k_forcespan_poll() == 1 && strstr(g_report_text, "did not accept"), "a Yes that did not build says why");

    /* over relief the mouse-up adds one cell beside the run's end: dropped */
    flat(32, 30);
    for (int i = 0; i < 10; i++)
        g_cells[i][0] = 20 + i, g_cells[i][1] = 20;
    g_cells[10][0] = 29, g_cells[10][1] = 19;
    reset_log();
    g_before = W;
    expect_built("off-axis last cell", drag_cells(1, (const int (*)[2])g_cells, 11, 110), 14, 56, 0,
                 7350 + 110 * 2 / 11);
    check_portals("off-axis last cell", 20, 20, 1, 0, 10, 1, 32);
}

static void *poll_elsewhere(void *out) {
    *(int *)out = sc3k_forcespan_poll();
    return NULL;
}

static void test_shared(void) {
    CHECK(sc3k_forcespan_get() == SC3K_SPAN_TUNNEL, "mode");
    sc3k_forcespan_set(7);
    CHECK(sc3k_forcespan_get() == SC3K_SPAN_OFF, "out of range is off");
    sc3k_forcespan_set(SC3K_SPAN_BRIDGE);
    CHECK(sc3k_forcespan_get() == SC3K_SPAN_BRIDGE, "bridge");
    reset_log();
    sc3k_forcespan_refuse(g_mgr, "100% water \xC3\xA9 \xE2\x80\x94");
    CHECK(!g_reports, "refusal waits");
    pthread_t th;
    int other = -1;
    pthread_create(&th, NULL, poll_elsewhere, &other);
    pthread_join(th, NULL);
    CHECK(other == 0 && !g_reports, "only the thread that queued shows it");
    CHECK(sc3k_forcespan_poll() == 1 && !strcmp(g_report_text, "100%% water \xE9 ?"), "text \"%s\"", g_report_text);
    sc3k_forcespan_refuse(g_mgr, "stale");
    slot(g_mgr, 0x140, 0);
    CHECK(sc3k_forcespan_poll() == 0 && g_reports == 1, "a manager that went away shows nothing");
    slot(g_mgr, 0x140, 0x00AC6018u);
    CHECK(sc3k_forcespan_ask(g_mgr, "x %s", 0) == 0 && g_reports == 1, "no question without a price");
    CHECK(sc3k_forcespan_body(1234u) == 1234u, "stock reports keep their text");
}

/* ---- random height maps: whatever is built obeys the rules, whatever is not leaves no trace ---- */
static uint32_t g_seed = 12345;
static int rnd(int n) {
    g_seed = g_seed * 1103515245u + 12345u;
    return (int)((g_seed >> 16) % (uint32_t)n);
}

static void random_world(void) {
    flat(0, 0);
    /* bumps on a 4-grid, interpolated: neighbours differ by at most 4 */
    static int coarse[34][34];
    const int base = 40 + rnd(100), amp = 1 + rnd(8);
    for (int i = 0; i < 34; i++)
        for (int j = 0; j < 34; j++)
            coarse[i][j] = rnd(amp + 1);
    for (int x = 0; x < VERTS; x++)
        for (int z = 0; z < VERTS; z++) {
            const int i = x / 4, j = z / 4, a = x % 4, b = z % 4;
            const int v = coarse[i][j] * (4 - a) * (4 - b) + coarse[i + 1][j] * a * (4 - b) +
                          coarse[i][j + 1] * (4 - a) * b + coarse[i + 1][j + 1] * a * b;
            W.alt[x][z] = (uint8_t)(base + v / 8);
        }
    const int water = base - rnd(8);
    memset(W.table, water, sizeof W.table);
    for (int i = rnd(3) ? 0 : 20 + rnd(60); i > 0; i--)
        W.occ[rnd(3)][rnd(SIZE)][rnd(SIZE)] = (uint8_t)(1 + rnd(OCC_PROTECTED));
    for (int i = rnd(4) ? 0 : 10; i > 0; i--)
        W.wet[rnd(SIZE)][rnd(SIZE)] = 1;
    W.funds = rnd(8) ? 200000 : rnd(12000);
}

static void check_random_build(int iter, int x0, int z0, int dx, int dz, int n, int net) {
    int up, down;
    const int moved = moved_vertices(&g_before, &up, &down);
    const int h = g_piece[0].h;
    CHECK(moved <= 200, "%d: %d vertices", iter, moved);
    const uint32_t cost = 1000u * (uint32_t)(n - 3) + (25u * (uint32_t)up + 25u * (uint32_t)down) / 4u + 20u;
    CHECK(g_before.funds - W.funds == (int64_t)cost && g_report_cost == cost && W.funds >= 0, "%d: cost %lld / %u",
          iter, (long long)(g_before.funds - W.funds), cost);
    CHECK(g_vertex_writes == moved, "%d: only planned vertices written (%d / %d)", iter, g_vertex_writes, moved);
    check_portals("random", x0, z0, dx, dz, n, net, h);
    for (int e = 0; e <= n; e++) {
        const int ex = x0 + e * dx + (dx < 0), ez = z0 + e * dz + (dz < 0);
        for (int s = 0; s < 2; s++) {
            const int v = W.alt[dx ? ex : x0 + s][dx ? z0 + s : ez];
            const int cover = e >= 3 && e <= n - 3;
            const int want = e <= 1 || e >= n - 1 ? h : h + 4;
            CHECK(cover ? v >= h + 4 : v == want, "%d: edge %d is %d, h %d", iter, e, v, h);
        }
    }
    for (int x = 0; x < VERTS; x++)
        for (int z = 0; z < VERTS; z++) {
            if (W.alt[x][z] == g_before.alt[x][z]) continue;
            if (W.alt[x][z] < g_before.alt[x][z]) CHECK(W.alt[x][z] > W.table[x][z], "%d: dug into water", iter);
            for (int c = 0; c < 4; c++) {
                const int cx = x - 1 + (c & 1), cz = z - 1 + (c >> 1);
                if (!in_cells(cx, cz)) continue;
                CHECK(!g_before.wet[cx][cz], "%d: moved ground beside water at %d,%d", iter, cx, cz);
                const int along = dx ? (cx - x0) * dx : (cz - z0) * dz;
                const int end =
                    (dx ? cz == z0 : cx == x0) && (along == 0 || along == 1 || along == n - 2 || along == n - 1);
                for (int l = 0; l < 3; l++) {
                    const int k = g_before.occ[l][cx][cz];
                    CHECK(k == OCC_NONE || k == OCC_FLORA || (end && k == OCC_ROAD), "%d: moved ground under %d", iter,
                          k);
                }
            }
        }
}

static void test_random(void) {
    sc3k_forcespan_set(SC3K_SPAN_TUNNEL);
    int built = 0, refused = 0;
    for (int iter = 0; iter < 600; iter++) {
        random_world();
        const int n = 5 + rnd(iter % 10 ? 16 : 60), dir = rnd(4), net = 1 + rnd(2);
        const int dx = dir == 0 ? -1 : dir == 2 ? 1 : 0, dz = dir == 1 ? -1 : dir == 3 ? 1 : 0;
        const int x0 = dx ? (dx > 0 ? rnd(SIZE - n) : n + rnd(SIZE - n)) : rnd(SIZE);
        const int z0 = dz ? (dz > 0 ? rnd(SIZE - n) : n + rnd(SIZE - n)) : rnd(SIZE);
        reset_log();
        g_before = W;
        if (drag(net, x0, z0, dx, dz, n)) {
            built++;
            CHECK(sc3k_forcespan_poll() == 0, "%d: a built tunnel has no refusal", iter);
            check_random_build(iter, x0, z0, dx, dz, n, net);
        } else {
            refused++;
            CHECK(!memcmp(&W, &g_before, sizeof W) && !g_pieces && !g_vertex_writes && !g_drag_cells,
                  "%d: a refusal left a trace", iter);
            CHECK(sc3k_forcespan_poll() == 1, "%d: a refusal says why", iter);
        }
    }
    printf("random maps: %d built, %d refused\n", built, refused);
    CHECK(built > 100 && refused > 50, "both paths exercised");
}

int main(void) {
    hle_mem_init();
    build_game();
    const uint32_t stack = galloc(0x40000);
    g_esp = stack + 0x3FF00u;
    test_off();
    test_measured();
    test_refusals();
    test_answers();
    test_shared();
    test_random();
    printf("selftest_forcetunnel: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
