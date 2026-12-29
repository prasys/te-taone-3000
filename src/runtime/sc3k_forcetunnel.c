/* Adapted from nanofives/sc3kre re/harness/src/sc3netmod_forcetunnel.c (MIT). */
/* Force tunnel: a straight road or rail drag becomes road, portal, tunnel, portal, road, moving the ground where the
 * stock tunnel test needs it. Everything is planned and accepted before anything moves or is charged. Runs on the
 * guest thread inside lifted code; any game object that does not look as expected leaves the stock drag alone.
 * Addresses are dense-rebased VAs (SIMNTWRK 0x00AC0000). */
#include "sc3k_mods.h"

#include "sc3k_guest_call.h"
#include "win32hle.h"

#include <stdio.h>
#include <string.h>

#define VA_DRAG 0x00AD4A23u /* manager vt+0xf0, ret 0x20 */
#define VA_TUNNEL 0x00ADC102u
#define VA_REPORT 0x00AC6018u
#define VA_SET_VERTEX 0x00AC9613u  /* (x, z, height, network): occupancy test, altitude, flora removal */
#define VA_WRITE_PIECE 0x00AC8919u /* (occupant mgr, cell, id, height, direction, length) */
#define VA_OCCUPANT_ID 0x00ADA93Du
#define VA_PROTECTED 0x00ADA7F7u
#define VA_PATH_POP 0x00ADB47Eu
#define VA_PATH_PUSH 0x00AC4136u
#define VA_HIGHLIGHT 0x00AE1B37u
#define VA_PORTALS_ROAD 0x00AF1FD8u /* by direction -x, -z, +x, +z: id << 8 | state */
#define VA_PORTALS_RAIL 0x00AF1FE8u
#define PORTAL_WORDS 24 /* road, rail and the four highway tables */

#define PRICE_TUNNEL 0x3E86u
#define PRICE_RAISE 9u
#define PRICE_LOWER 10u
#define OCCUPANT_FLORA 5u

#define MAX_DRAG 4096
#define MAX_CELLS 256
#define REACH 24 /* cells the earthworks may spread from the run */
#define MAX_MOVED 200
#define GRID_W (MAX_CELLS + 2 * REACH + 2)
#define GRID_CELLS (GRID_W * (2 * REACH + 3))
#define QUEUE_CELLS (GRID_CELLS * 4)

#define FL_VALID 1u
#define FL_PIN 2u   /* exact height, never moved by the spread */
#define FL_COVER 4u /* the run's covered band: at least h + 4, never lowered */
#define FL_QUEUED 8u

typedef struct {
    uint32_t manager;
    int net, x0, z0, dx, dz, cells, length, dir, h, moved;
    uint32_t cost_tunnel, cost_earth, cost_road;
    int16_t vx[MAX_MOVED], vz[MAX_MOVED];
    uint8_t to[MAX_MOVED];
} plan_t;

static _Thread_local int t_inside, t_armed;
static _Thread_local plan_t t_plan;

/* planner window, guest thread only */
static uint8_t g_cur[GRID_CELLS], g_tgt[GRID_CELLS], g_flag[GRID_CELLS], g_water[GRID_CELLS];
static int g_queue[QUEUE_CELLS];

static struct {
    uint32_t manager, dirt, scratch;
    int net, x0, z0, dx, dz, n, gx0, gz0, gw, gh, delta;
} g_w;

/* ---- guarded guest access ---- */

static int readable(uint32_t va, uint32_t bytes) {
    return va && hle_vm_readable_bytes(va) >= bytes;
}

static uint32_t peek32(uint32_t va) {
    return readable(va, 4u) ? MEM32(va) : 0u;
}

static uint32_t method(uint32_t obj, uint32_t slot) {
    const uint32_t vt = peek32(obj);
    return vt ? peek32(vt + slot) : 0u;
}

static uint32_t vcall(uint32_t obj, uint32_t slot, int nargs, const uint32_t *args) {
    const uint32_t fn = method(obj, slot);
    return fn ? sc3k_guest_call(fn, obj, nargs, args) : 0u;
}

static uint32_t vcall0(uint32_t obj, uint32_t slot) {
    return vcall(obj, slot, 0, NULL);
}

static uint32_t vcall1(uint32_t obj, uint32_t slot, uint32_t a) {
    return vcall(obj, slot, 1, &a);
}

static uint32_t vcall2(uint32_t obj, uint32_t slot, uint32_t a, uint32_t b) {
    const uint32_t args[2] = {a, b};
    return vcall(obj, slot, 2, args);
}

/* The treasury is 64-bit, returned in edx:eax. */
static int64_t funds(uint32_t budget) {
    const uint32_t edx = g_edx;
    g_edx = 0;
    const uint32_t fn = method(budget, 0x10);
    recomp_func_t f = fn ? recomp_lookup(fn) : NULL;
    if (!f) {
        g_edx = edx;
        return 0;
    }
    const uint32_t sv[8] = {g_eax, g_ecx, edx, g_ebx, g_esp, g_ebp, g_esi, g_edi};
    const uint32_t cur = g_cur_func;
    PUSH32(g_esp, RECOMP_RETADDR);
    g_ecx = budget;
    f();
    const int64_t r = (int64_t)((uint64_t)g_edx << 32 | g_eax);
    g_eax = sv[0], g_ecx = sv[1], g_edx = sv[2], g_ebx = sv[3], g_esp = sv[4], g_ebp = sv[5], g_esi = sv[6],
    g_edi = sv[7];
    g_cur_func = cur;
    return r;
}

/* Scratch lives on the guest stack, above anything a nested guest call pushes. */
static uint32_t frame_push(uint32_t bytes) {
    g_esp -= (bytes + 15u) & ~15u;
    for (uint32_t i = 0; i < bytes; i++)
        MEM8(g_esp + i) = 0;
    return g_esp;
}

static int has_method(uint32_t obj, uint32_t slot) {
    const uint32_t fn = method(obj, slot);
    return fn && recomp_lookup(fn);
}

/* Every method and helper the plan and the build will use must be there, or the drag stays stock. */
static int game_ok(uint32_t manager) {
    if (!readable(manager, 0x48u) || method(manager, 0xF0) != VA_DRAG || method(manager, 0x13C) != VA_TUNNEL ||
        method(manager, 0x140) != VA_REPORT || !has_method(manager, 0x14C))
        return 0;
    static const uint32_t dirt_slots[] = {0x48, 0x50, 0x54, 0xA8, 0xAC, 0xD0, 0xD8, 0xEC};
    static const uint32_t budget_slots[] = {0x10, 0x14, 0x54, 0x58};
    for (size_t i = 0; i < sizeof dirt_slots / sizeof *dirt_slots; i++)
        if (!has_method(MEM32(manager + 0x30u), dirt_slots[i])) return 0;
    for (size_t i = 0; i < sizeof budget_slots / sizeof *budget_slots; i++)
        if (!has_method(MEM32(manager + 0x38u), budget_slots[i])) return 0;
    for (uint32_t i = 0; i < 3u; i++)
        if (!has_method(MEM32(manager + 0x3Cu + 4u * i), 0x78)) return 0;
    static const uint32_t helpers[] = {VA_DRAG,      VA_SET_VERTEX, VA_WRITE_PIECE, VA_OCCUPANT_ID,
                                       VA_PROTECTED, VA_PATH_POP,   VA_PATH_PUSH,   VA_REPORT};
    for (size_t i = 0; i < sizeof helpers / sizeof *helpers; i++)
        if (!recomp_lookup(helpers[i])) return 0;
    return readable(VA_PORTALS_ROAD, PORTAL_WORDS * 4u);
}

/* ---- the game's queries ---- */

static int dirt_bool(uint32_t slot, int x, int z) {
    return (vcall2(g_w.dirt, slot, (uint32_t)x, (uint32_t)z) & 0xFFu) != 0;
}

static uint8_t dirt_altitude(uint32_t slot, int x, int z) {
    const uint32_t args[3] = {(uint32_t)x, (uint32_t)z, g_w.scratch};
    MEM8(g_w.scratch) = 0;
    vcall(g_w.dirt, slot, 3, args);
    return MEM8(g_w.scratch);
}

/* The occupant of one network layer at a cell, with a reference the caller releases. */
static uint32_t occupant_at(uint32_t layer, int x, int z) {
    const uint32_t pt = g_w.scratch + 0x10u, out = g_w.scratch + 0x20u;
    MEM32(pt) = (uint32_t)x << 8, MEM32(pt + 4u) = (uint32_t)z << 8, MEM32(pt + 8u) = 0, MEM32(out) = 0;
    return (vcall2(MEM32(g_w.manager + 0x3Cu + 4u * layer), 0x78, pt, out) & 0xFFu) ? MEM32(out) : 0u;
}

static uint32_t occupant_id(uint32_t occupant) {
    return sc3k_guest_call(VA_OCCUPANT_ID, g_w.manager, 1, &occupant);
}

/* The stock portal rule for one cell whose corners would move. strict (all but the run's road and portal cells, which
 * the drag rebuilds) lets only flora through, so no building or network has the ground changed under it. */
static int cell_free(int x, int z, int strict, const char **why) {
    if (!dirt_bool(0xD0, x, z)) return 1;
    if (dirt_bool(0x54, x, z)) {
        *why = "there is water in the way";
        return 0;
    }
    int ok = 1;
    for (uint32_t layer = 0; layer < 3u && ok; layer++) {
        const uint32_t occ = occupant_at(layer, x, z);
        if (!occ) continue;
        if ((vcall0(occ, 0x54) & 0xFFu) != OCCUPANT_FLORA) {
            const uint32_t id = occupant_id(occ);
            const uint32_t net_id[2] = {(uint32_t)g_w.net, id};
            if (strict || !(vcall2(g_w.manager, 0x14C, (uint32_t)g_w.net, occ) & 0xFFu) ||
                (sc3k_guest_call(VA_PROTECTED, g_w.manager, 2, net_id) & 0xFFu)) {
                *why = "a building or another network is where the ground would have to move";
                ok = 0;
            }
        }
        vcall0(occ, 0x08);
    }
    return ok;
}

/* ---- the planner ---- */

#define TOO_FAR "the ground would have to move more than 24 cells away from the tunnel"

static int at(int vx, int vz) {
    return (vz - g_w.gz0) * g_w.gw + (vx - g_w.gx0);
}

/* Portal level h: pins and cover along the run, spread, occupancy of every moved vertex. Returns the number of moved
 * vertices (units = height steps moved) or -1 with why; fill records them in the plan. */
static int try_level(int h, uint32_t *units, const char **why, int fill) {
    const int n = g_w.n, gw = g_w.gw, gh = g_w.gh, delta = g_w.delta;
    const int cells = gw * gh;
    int head = 0, tail = 0, moved = 0;
    for (int k = 0; k < cells; k++) {
        g_tgt[k] = g_cur[k];
        g_flag[k] &= FL_VALID;
    }
    /* edge e is the near edge of cell e: two vertices each */
    for (int i = 0; i <= n; i++) {
        const int ex = g_w.x0 + i * g_w.dx + (g_w.dx < 0), ez = g_w.z0 + i * g_w.dz + (g_w.dz < 0);
        const int level = i <= 1 || i >= n - 1 ? h : h + 4, cover = i >= 3 && i <= n - 3;
        for (int s = 0; s < 2; s++) {
            const int vx = g_w.dx ? ex : g_w.x0 + s, vz = g_w.dx ? g_w.z0 + s : ez;
            const int t = at(vx, vz);
            if (!(g_flag[t] & FL_VALID)) {
                *why = "the tunnel leaves the map";
                return -1;
            }
            if (cover) {
                g_flag[t] |= FL_COVER;
                if (g_tgt[t] < h + 4) g_tgt[t] = (uint8_t)(h + 4);
            } else {
                g_flag[t] |= FL_PIN;
                g_tgt[t] = (uint8_t)level;
            }
            if (g_tgt[t] != g_cur[t] && !(g_flag[t] & FL_QUEUED)) {
                g_flag[t] |= FL_QUEUED;
                g_queue[tail++] = t;
            }
        }
    }
    /* no two neighbours of a changed vertex may differ by more than delta */
    while (head < tail) {
        const int u = g_queue[head++], ux = u % gw, uz = u / gw;
        g_flag[u] &= (uint8_t)~FL_QUEUED;
        for (int oz = -1; oz <= 1; oz++) {
            for (int ox = -1; ox <= 1; ox++) {
                const int wx = ux + ox, wz = uz + oz;
                if (!ox && !oz) continue;
                if (wx < 0 || wz < 0 || wx >= gw || wz >= gh) {
                    /* past the window: a problem only if that vertex would have to move */
                    const int vx = g_w.gx0 + wx, vz = g_w.gz0 + wz;
                    if (vx < 0 || vz < 0 || !dirt_bool(0xD8, vx, vz)) continue;
                    const int b = dirt_altitude(0x48, vx, vz);
                    if (b < g_tgt[u] - delta || b > g_tgt[u] + delta) {
                        *why = TOO_FAR;
                        return -1;
                    }
                    continue;
                }
                const int w = wz * gw + wx;
                if (!(g_flag[w] & FL_VALID) || (g_flag[w] & FL_PIN)) continue;
                int nt = g_tgt[w];
                if (nt < g_tgt[u] - delta)
                    nt = g_tgt[u] - delta;
                else if (nt > g_tgt[u] + delta && !(g_flag[w] & FL_COVER))
                    nt = g_tgt[u] + delta;
                if (nt == g_tgt[w]) continue;
                g_tgt[w] = (uint8_t)nt;
                if (!(g_flag[w] & FL_QUEUED)) {
                    if (tail >= QUEUE_CELLS) {
                        *why = TOO_FAR;
                        return -1;
                    }
                    g_flag[w] |= FL_QUEUED;
                    g_queue[tail++] = w;
                }
            }
        }
    }
    uint32_t steps = 0;
    for (int k = 0; k < cells; k++) {
        if (!(g_flag[k] & FL_VALID) || g_tgt[k] == g_cur[k]) continue;
        const int vx = g_w.gx0 + k % gw, vz = g_w.gz0 + k / gw;
        if (moved > MAX_MOVED * 4) {
            *why = TOO_FAR;
            return -1;
        }
        /* dug to the water table, the pit floods */
        if (g_tgt[k] < g_cur[k] && g_tgt[k] <= g_water[k]) {
            *why = "it would have to dig below the water level";
            return -1;
        }
        for (int c = 0; c < 4; c++) {
            const int cx = vx - 1 + c % 2, cz = vz - 1 + c / 2;
            const int along = g_w.dx ? (cx - g_w.x0) * g_w.dx : (cz - g_w.z0) * g_w.dz;
            const int on_line = g_w.dx ? cz == g_w.z0 : cx == g_w.x0;
            const int end_cell = on_line && (along == 0 || along == 1 || along == n - 2 || along == n - 1);
            if (!cell_free(cx, cz, !end_cell, why)) return -1;
        }
        steps += g_tgt[k] > g_cur[k] ? (uint32_t)(g_tgt[k] - g_cur[k]) : (uint32_t)(g_cur[k] - g_tgt[k]);
        if (fill && moved < MAX_MOVED) {
            t_plan.vx[moved] = (int16_t)vx, t_plan.vz[moved] = (int16_t)vz, t_plan.to[moved] = g_tgt[k];
        }
        moved++;
    }
    *units = steps;
    return moved;
}

/* An existing tunnel holds no occupant between its portals, so the line's portals are counted: one on the run, or an
 * odd number before it, means the run is inside one. */
static int tunnel_on_line(void) {
    const int x0 = g_w.x0, z0 = g_w.z0, dx = g_w.dx, dz = g_w.dz, n = g_w.n;
    int len = (int)vcall0(g_w.dirt, dx ? 0xA8 : 0xAC);
    if (len > MAX_DRAG) len = MAX_DRAG;
    const int first = dx ? (dx > 0 ? x0 : x0 - (n - 1)) : (dz > 0 ? z0 : z0 - (n - 1));
    int before = 0;
    for (int t = 0; t < len; t++) {
        int portal = 0;
        for (uint32_t layer = 0; layer < 3u && !portal; layer++) {
            const uint32_t occ = occupant_at(layer, dx ? t : x0, dx ? z0 : t);
            if (!occ) continue;
            const uint32_t id = occupant_id(occ);
            for (uint32_t k = 0; k < PORTAL_WORDS && !portal; k++) {
                const uint32_t e = MEM32(VA_PORTALS_ROAD + 4u * k);
                portal = e && e >> 8 == id;
            }
            vcall0(occ, 0x08);
        }
        if (!portal) continue;
        if (t >= first && t <= first + n - 1) return 1;
        if (t < first) before++;
    }
    return before % 2;
}

static int cell_x(uint32_t pts, int i) {
    return (int32_t)MEM32(pts + 12u * (uint32_t)i) / 256;
}

static int cell_z(uint32_t pts, int i) {
    return (int32_t)MEM32(pts + 12u * (uint32_t)i + 4u) / 256;
}

/* 1 with t_plan filled, or 0 with why. Reads the game only. */
static int plan(uint32_t manager, int net, uint32_t pts, int count, uint32_t road_cost, uint32_t scratch, char *why,
                size_t cap) {
    const char *reason = NULL;
    int n = count;
    if (n < 5) {
        reason = "the drag must be at least 5 cells long (road, portal, tunnel, portal, road)";
        goto refuse;
    }
    if (n > MAX_CELLS) {
        snprintf(why, cap, "the drag is longer than %d cells", MAX_CELLS);
        return 0;
    }
    const int x0 = cell_x(pts, 0), z0 = cell_z(pts, 0);
    if (n >= 6) { /* over relief the mouse-up can add one cell beside the run's end: drop it */
        const int ax = cell_x(pts, n - 2), az = cell_z(pts, n - 2), bx = cell_x(pts, n - 1), bz = cell_z(pts, n - 1);
        const int px = cell_x(pts, n - 3), pz = cell_z(pts, n - 3);
        const int run_x = pz == az && px != ax, run_z = px == ax && pz != az;
        if ((run_x && bx == ax && (bz - az == 1 || az - bz == 1)) ||
            (run_z && bz == az && (bx - ax == 1 || ax - bx == 1)))
            n--;
    }
    int dx = cell_x(pts, n - 1) - x0, dz = cell_z(pts, n - 1) - z0;
    const int span = (dx < 0 ? -dx : dx) + (dz < 0 ? -dz : dz);
    int straight = !(dx && dz) && span == n - 1;
    dx = (dx > 0) - (dx < 0), dz = (dz > 0) - (dz < 0);
    for (int i = 0; straight && i < n; i++)
        straight = cell_x(pts, i) == x0 + i * dx && cell_z(pts, i) == z0 + i * dz;
    if (!straight) {
        reason = "a tunnel must run in a straight line along the grid";
        goto refuse;
    }
    g_w.manager = manager, g_w.dirt = MEM32(manager + 0x30u), g_w.scratch = scratch;
    g_w.net = net, g_w.x0 = x0, g_w.z0 = z0, g_w.dx = dx, g_w.dz = dz, g_w.n = n;

    for (int i = 0; i < n; i++) {
        if (!dirt_bool(0xD0, x0 + i * dx, z0 + i * dz)) {
            reason = "the tunnel leaves the map";
            goto refuse;
        }
        if (dirt_bool(0x54, x0 + i * dx, z0 + i * dz)) {
            reason = "there is water in the way";
            goto refuse;
        }
    }
    if (tunnel_on_line()) {
        reason = "there is already a tunnel on that line";
        goto refuse;
    }
    const uint32_t table = net == 1 ? VA_PORTALS_ROAD : VA_PORTALS_RAIL;
    const int dir = dx < 0 ? 0 : dz < 0 ? 1 : dx > 0 ? 2 : 3;
    if (!MEM32(table + 4u * (uint32_t)dir) || !MEM32(table + 4u * (uint32_t)((dir + 2) % 4))) {
        reason = "this network has no tunnel piece";
        goto refuse;
    }
    g_w.delta = (int)(vcall0(g_w.dirt, 0xEC) & 0xFFu);
    if (g_w.delta < 1 || g_w.delta > 16) g_w.delta = 4;

    /* window: the run's box grown by REACH, in vertices */
    g_w.gx0 = (dx >= 0 ? x0 : x0 - (n - 1)) - REACH, g_w.gz0 = (dz >= 0 ? z0 : z0 - (n - 1)) - REACH;
    g_w.gw = (dx ? n : 1) + 2 * REACH + 1, g_w.gh = (dz ? n : 1) + 2 * REACH + 1;
    for (int k = 0; k < g_w.gw * g_w.gh; k++) {
        const int vx = g_w.gx0 + k % g_w.gw, vz = g_w.gz0 + k / g_w.gw;
        g_flag[k] = 0, g_cur[k] = g_tgt[k] = g_water[k] = 0;
        if (vx < 0 || vz < 0 || !dirt_bool(0xD8, vx, vz)) continue;
        g_cur[k] = g_tgt[k] = dirt_altitude(0x48, vx, vz);
        g_water[k] = dirt_altitude(0x50, vx, vz);
        g_flag[k] = FL_VALID;
    }
    /* every level from 4 below the lower portal cell's lowest corner to the higher one's: the fewest moved vertices
     * wins, then the fewest height steps, then the higher level */
    int lo1 = 255, lo2 = 255;
    for (int k = 0; k < 4; k++) {
        const int a = g_cur[at(x0 + dx + k % 2, z0 + dz + k / 2)];
        const int b = g_cur[at(x0 + (n - 2) * dx + k % 2, z0 + (n - 2) * dz + k / 2)];
        if (a < lo1) lo1 = a;
        if (b < lo2) lo2 = b;
    }
    int low = (lo1 < lo2 ? lo1 : lo2) - 4, high = lo1 > lo2 ? lo1 : lo2;
    if (low < 0) low = 0;
    if (high > 255 - 4) high = 255 - 4;
    if (high - low > 24) high = low + 24;
    int best = -1, best_moved = 0;
    uint32_t best_units = 0;
    for (int h = high; h >= low; h--) {
        const char *w = NULL;
        uint32_t units = 0;
        const int moved = try_level(h, &units, &w, 0);
        if (moved < 0) {
            if (!reason) reason = w;
            continue;
        }
        if (best < 0 || moved < best_moved || (moved == best_moved && units < best_units))
            best = h, best_moved = moved, best_units = units;
    }
    if (best < 0) {
        if (!reason) reason = "the ground is too high";
        goto refuse;
    }
    if (best_moved > MAX_MOVED) {
        snprintf(why, cap, "the ground would have to move at %d points (the limit is %d)", best_moved, MAX_MOVED);
        return 0;
    }
    uint32_t units = 0, up = 0, down = 0;
    t_plan.moved = try_level(best, &units, &reason, 1);
    if (t_plan.moved != best_moved) {
        reason = "the ground would not hold still";
        goto refuse;
    }
    for (int i = 0; i < t_plan.moved; i++) {
        const int cur = g_cur[at(t_plan.vx[i], t_plan.vz[i])];
        if (t_plan.to[i] > cur)
            up += (uint32_t)(t_plan.to[i] - cur);
        else
            down += (uint32_t)(cur - t_plan.to[i]);
    }
    t_plan.manager = manager, t_plan.net = net;
    t_plan.x0 = x0, t_plan.z0 = z0, t_plan.dx = dx, t_plan.dz = dz, t_plan.cells = n;
    t_plan.length = n - 2, t_plan.dir = dir, t_plan.h = best;

    const uint32_t budget = MEM32(manager + 0x38u);
    const uint64_t tunnel = (uint64_t)vcall1(budget, 0x54, PRICE_TUNNEL) * (uint32_t)(t_plan.length - 1);
    const uint64_t earth =
        ((uint64_t)up * vcall1(budget, 0x58, PRICE_RAISE) + (uint64_t)down * vcall1(budget, 0x58, PRICE_LOWER)) / 4u;
    const uint64_t road = (uint64_t)road_cost * 2u / (uint32_t)count; /* the two road cells */
    const uint64_t total = tunnel + earth + road;
    if (total > INT32_MAX || funds(budget) < (int64_t)total) {
        reason = "there is not enough money";
        goto refuse;
    }
    t_plan.cost_tunnel = (uint32_t)tunnel, t_plan.cost_earth = (uint32_t)earth, t_plan.cost_road = (uint32_t)road;
    return 1;
refuse:
    snprintf(why, cap, "%s", reason);
    return 0;
}

/* ---- the drag highlighter ----
 * The stock drag keeps only cells the highlighter still marks, and it runs after our modal question, which the mouse
 * redraws. So the cells passed on are saved before the question and put back after it. */
typedef struct {
    uint32_t object, code, at[4];
    uint8_t value[4];
    int n;
} marks_t;

static uint32_t mark_address(uint32_t object, int x, int z) {
    if (x < 0 || z < 0 || x >= MAX_DRAG || z >= MAX_DRAG) return 0;
    const uint32_t rows = peek32(peek32(peek32(object + 0x6Cu) + 0xCu) + 0xCu);
    const uint32_t row = rows ? peek32(rows + 4u * (uint32_t)x) : 0u;
    return row && readable(row + (uint32_t)z, 1u) ? row + (uint32_t)z : 0u;
}

static void save_marks(marks_t *m, uint32_t cells) {
    memset(m, 0, sizeof *m);
    const uint32_t root = recomp_lookup(VA_HIGHLIGHT) ? sc3k_guest_call(VA_HIGHLIGHT, 0, 0, NULL) : 0u;
    m->object = root ? vcall0(root, 0x8C) : 0u;
    if (!m->object || !readable(m->object, 0x70u)) return;
    m->code = MEM32(m->object + 0x2Cu);
    for (int i = 0; i < 4; i++) {
        const uint32_t va = mark_address(m->object, cell_x(cells, i), cell_z(cells, i));
        if (!va) continue;
        m->at[m->n] = va, m->value[m->n] = MEM8(va);
        m->n++;
    }
}

static void restore_marks(const marks_t *m) {
    if (!m->n) return;
    MEM32(m->object + 0x2Cu) = m->code;
    for (int i = 0; i < m->n; i++)
        MEM8(m->at[i]) = m->value[i];
}

/* ---- the hooks ---- */

int sc3k_forcetunnel_wants(void) {
    return !t_inside && sc3k_forcespan_get() == SC3K_SPAN_TUNNEL;
}

int sc3k_forcetunnel_armed(void) {
    return t_armed;
}

static void refuse(uint32_t manager, const char *why) {
    char text[256];
    snprintf(text, sizeof text, "Cannot force a tunnel: %s", why);
    sc3k_forcespan_refuse(manager, text);
}

static void ask_text(char *out, size_t cap) {
    if (t_plan.moved)
        snprintf(out, cap, "Build a %d-cell tunnel for %%s? This includes moving the ground at %d points.",
                 t_plan.length, t_plan.moved);
    else
        snprintf(out, cap, "Build a %d-cell tunnel for %%s?", t_plan.length);
}

static uint32_t total_cost(void) {
    return t_plan.cost_tunnel + t_plan.cost_earth + t_plan.cost_road;
}

/* At the drag build's entry, esp = sp. 1: handled, *ret is the drag's result; 0: run the stock drag. */
int sc3k_forcetunnel_drag(uint32_t manager, uint32_t sp, uint32_t *ret) {
    if (!sc3k_forcetunnel_wants() || !readable(sp, 0x24u)) return 0;
    const uint32_t a1 = MEM32(sp + 4u), a2 = MEM32(sp + 8u), net = MEM32(sp + 0xCu), cost = MEM32(sp + 0x10u);
    const uint32_t a5 = MEM32(sp + 0x14u), pts = MEM32(sp + 0x18u), count = MEM32(sp + 0x1Cu), a8 = MEM32(sp + 0x20u);
    if ((net != 1u && net != 2u) || !count || count > MAX_DRAG || !readable(pts, count * 12u)) return 0;
    if (!game_ok(manager)) {
        fprintf(stderr, "[tunnel] unexpected game objects: stock drag\n");
        return 0;
    }

    const uint32_t esp = g_esp;
    const uint32_t scratch = frame_push(0x40);
    char why[160], question[160];
    *ret = 0;
    if (!plan(manager, (int)net, pts, (int)count, cost, scratch, why, sizeof why)) {
        refuse(manager, why);
        goto done;
    }
    /* the stock drag gets the four end cells only: given them all it consumes pieces on the cells above the tunnel */
    const uint32_t cells = frame_push(48);
    const int take[4] = {0, 1, t_plan.cells - 2, t_plan.cells - 1};
    for (int i = 0; i < 4; i++)
        for (uint32_t k = 0; k < 12u; k += 4u)
            MEM32(cells + 12u * (uint32_t)i + k) = MEM32(pts + 12u * (uint32_t)take[i] + k);
    marks_t marks;
    save_marks(&marks, cells);
    ask_text(question, sizeof question);
    const plan_t asked = t_plan;
    if (!sc3k_forcespan_ask(manager, question, total_cost())) goto done;

    /* the game ran while the question was up: the plan must still be the one the player accepted */
    if (!game_ok(manager) || !plan(manager, (int)net, pts, (int)count, cost, scratch, why, sizeof why) ||
        t_plan.h != asked.h || t_plan.moved != asked.moved || t_plan.cost_earth != asked.cost_earth ||
        t_plan.cost_tunnel != asked.cost_tunnel) {
        refuse(manager, "the city changed while you were deciding");
        goto done;
    }
    restore_marks(&marks);
    const uint32_t args[8] = {a1, a2, net, t_plan.cost_road, a5, cells, 4u, a8};
    t_armed = t_inside = 1;
    *ret = sc3k_guest_call(VA_DRAG, manager, 8, args) & 0xFFu;
    t_inside = 0;
    if (t_armed) { /* a Yes must build or say why */
        t_armed = 0;
        refuse(manager, "the game did not accept the drag, nothing was built");
    }
done:
    g_esp = esp;
    return 1;
}

static void path_keep(uint32_t list, const uint32_t *cells, int n, uint32_t scratch) {
    for (int i = 0; i < MAX_DRAG && peek32(peek32(list)) != peek32(list); i++)
        sc3k_guest_call(VA_PATH_POP, list, 0, NULL);
    for (int i = 0; i < n; i++) {
        for (uint32_t k = 0; k < 3u; k++)
            MEM32(scratch + 4u * k) = cells[3 * i + (int)k];
        sc3k_guest_call(VA_PATH_PUSH, list, 1, &scratch);
    }
}

static void write_portal(uint32_t occupants, int x, int z, int dir, uint32_t scratch) {
    const uint32_t table = t_plan.net == 1 ? VA_PORTALS_ROAD : VA_PORTALS_RAIL;
    MEM32(scratch) = (uint32_t)x << 8, MEM32(scratch + 4u) = (uint32_t)z << 8, MEM32(scratch + 8u) = 0x7FFFFFFFu;
    const uint32_t args[6] = {occupants,          scratch,       MEM32(table + 4u * (uint32_t)dir),
                              (uint32_t)t_plan.h, (uint32_t)dir, (uint32_t)t_plan.length};
    sc3k_guest_call(VA_WRITE_PIECE, t_plan.manager, 6, args);
}

/* In place of the drag build's call to the stock tunnel search (frame = its ebp, sp = its esp, 15 argument words).
 * -1: not ours, make the stock call. Otherwise the call's result: the path becomes [first, last] and *out = last, so
 * the caller's pop and push leave the two road cells. */
int sc3k_forcetunnel_build(uint32_t manager, uint32_t frame, uint32_t sp) {
    if (!t_armed || manager != t_plan.manager || !readable(sp, 0x3Cu) || MEM32(sp + 8u) != (uint32_t)t_plan.net)
        return -1;
    const uint32_t occupants = MEM32(sp), out = MEM32(sp + 0x30u), list = frame - 0x14u;
    const uint32_t sentinel = peek32(list);
    if (!sentinel || !readable(out, 12u)) return -1;
    t_armed = 0;

    const uint32_t esp = g_esp;
    const uint32_t scratch = frame_push(0x20);
    const int xl = t_plan.x0 + (t_plan.cells - 1) * t_plan.dx, zl = t_plan.z0 + (t_plan.cells - 1) * t_plan.dz;
    uint32_t ends[6] = {0}, any[3] = {0};
    unsigned found = 0;
    int walked = 0;
    for (uint32_t q = peek32(sentinel); q && q != sentinel && walked < MAX_DRAG; q = peek32(q), walked++) {
        if (!readable(q, 20u)) break;
        const int x = cell_x(q + 8u, 0), z = cell_z(q + 8u, 0);
        for (uint32_t k = 0; k < 3u; k++) {
            if (!walked) any[k] = MEM32(q + 8u + 4u * k);
            if (x == t_plan.x0 && z == t_plan.z0) ends[k] = MEM32(q + 8u + 4u * k), found |= 1u;
            if (x == xl && z == zl) ends[3 + k] = MEM32(q + 8u + 4u * k), found |= 2u;
        }
    }
    if (found != 3u) {
        /* never a surface road in place of the accepted tunnel, and no charge: the path keeps one cell */
        if (walked) {
            path_keep(list, any, 1, scratch);
            for (uint32_t k = 0; k < 3u; k++)
                MEM32(out + 4u * k) = any[k];
        }
        MEM32(frame - 0x5Cu) = 0;
        refuse(manager, "the game did not accept the drag, nothing was built");
        g_esp = esp;
        return walked != 0;
    }

    int failed = 0;
    for (int i = 0; i < t_plan.moved; i++) {
        const uint32_t args[4] = {(uint32_t)t_plan.vx[i], (uint32_t)t_plan.vz[i], t_plan.to[i], (uint32_t)t_plan.net};
        if (!(sc3k_guest_call(VA_SET_VERTEX, manager, 4, args) & 0xFFu)) failed++;
    }
    if (failed) fprintf(stderr, "[tunnel] %d of %d planned vertices refused\n", failed, t_plan.moved);
    write_portal(occupants, t_plan.x0 + t_plan.dx, t_plan.z0 + t_plan.dz, t_plan.dir, scratch);
    write_portal(occupants, t_plan.x0 + (t_plan.cells - 2) * t_plan.dx, t_plan.z0 + (t_plan.cells - 2) * t_plan.dz,
                 (t_plan.dir + 2) % 4, scratch);
    vcall1(MEM32(manager + 0x38u), 0x14, t_plan.cost_tunnel + t_plan.cost_earth);
    path_keep(list, ends, 2, scratch);
    for (uint32_t k = 0; k < 3u; k++)
        MEM32(out + 4u * k) = ends[3 + k];
    g_esp = esp;
    return 1;
}
