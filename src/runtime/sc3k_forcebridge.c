/* Adapted from nanofives/sc3kre re/harness/src/sc3netmod_forcebridge.c (MIT). */
/* Forced road and rail bridges over land. The stock builder FUN_1000122a only spans cells that hold water, so while
 * one forced call runs its walk and span-lowering reads answer for the middle of the drag; records, price, question,
 * terraforming and pieces stay stock. Guest thread only; addresses are dense-rebased VAs. */
#include "sc3k_mods.h"

#include "sc3k_guest_call.h"
#include "win32hle.h"

#include <stdio.h>

#define MGR_VTABLE 0x00AEC7BCu
#define MGR_BUILD_SLOT 0x144u
#define BUILDER 0x00AC122Au
#define VERTEX_HEIGHT 0x00ADA5B5u /* (x, z, uint8_t *out), al = on the map */
#define SET_HEIGHT 0x00ADA581u    /* (x, z, h) */
#define VALIDATE 0x00AC986Fu      /* (x, z, h, net), al = the vertex may move */

#define LAYER_SURFACE 0x3Cu
#define LAYER_PIPE 0x40u
#define LAYER_SUBWAY 0x44u
#define SLOT_RELEASE 0x08u
#define SLOT_MAJOR 0x54u
#define SLOT_CELL_OCCUPANT 0x78u
#define MAJOR_TREE 5u

#define APPROACH 4 /* cells the stock builder needs before and after the span */
#define MIN_CELLS (2 * APPROACH + 1)
#define MAX_CELLS 4096
#define RAISE (-2) /* a stock shore stands 2 above its water, and the approach road only grades from that step */

/* guest scratch: cell[3], occupant out, height out */
#define SCR_CELL 0u
#define SCR_OBJ 12u
#define SCR_HEIGHT 16u
#define SCR_SIZE 20u

static struct {
    uint32_t manager, frame;
    int axis, fixed, lo, hi; /* drag cells lo..hi: axis 0 = x varies and z == fixed */
    uint8_t surf;
} g_span;
static int g_pending, g_armed, g_saved;
static int16_t g_heights[(MAX_CELLS + 4) * 4];
static uint32_t g_scratch;

static int readable(uint32_t va, uint32_t n) {
    return va && hle_vm_readable_bytes(va) >= n;
}

static uint32_t vcall(uint32_t obj, uint32_t slot, int nargs, const uint32_t *args) {
    if (!readable(obj, 4u)) return 0;
    const uint32_t vt = MEM32(obj);
    if (!readable(vt, slot + 4u)) return 0;
    return sc3k_guest_call(MEM32(vt + slot), obj, nargs, args);
}

/* Occupant of the manager's layer at a cell: -1 none, else its major type. */
static int occupant_major(uint32_t manager, uint32_t layer_off, int x, int z) {
    const uint32_t cell = g_scratch + SCR_CELL, out = g_scratch + SCR_OBJ;
    MEM32(cell) = (uint32_t)x << 8, MEM32(cell + 4u) = (uint32_t)z << 8, MEM32(cell + 8u) = 0;
    MEM32(out) = 0;
    const uint32_t args[2] = {cell, out};
    if (!(vcall(MEM32(manager + layer_off), SLOT_CELL_OCCUPANT, 2, args) & 0xFFu)) return -1;
    const uint32_t obj = MEM32(out);
    if (!readable(obj, 4u)) return -1;
    const uint32_t major = vcall(obj, SLOT_MAJOR, 0, NULL) & 0xFFu; /* only al is set */
    vcall(obj, SLOT_RELEASE, 0, NULL);
    return (int)major;
}

static int vertex(uint32_t manager, int x, int z) {
    const uint32_t out = g_scratch + SCR_HEIGHT, args[3] = {(uint32_t)x, (uint32_t)z, out};
    if (!(sc3k_guest_call(VERTEX_HEIGHT, manager, 3, args) & 0xFFu)) return -1;
    return MEM8(out);
}

static void span_xz(int along, int across, int *x, int *z) {
    *x = g_span.axis ? g_span.fixed + across : along;
    *z = g_span.axis ? along : g_span.fixed + across;
}

/* Lowest or highest vertex over positions [a, b] of both vertex lines of the drag; -1 = off the map. */
static int vertex_extreme(uint32_t manager, int a, int b, int want_max) {
    int best = want_max ? -1 : 256;
    for (int i = a; i <= b; i++) {
        for (int k = 0; k < 2; k++) {
            int x, z;
            span_xz(i, k, &x, &z);
            const int v = vertex(manager, x, z);
            if (v < 0) return -1;
            if (want_max ? v > best : v < best) best = v;
        }
    }
    return best;
}

/* The stock builder refuses its approach earthworks only after moving some of them. Ask it first about the vertices it
 * will move on both lines: lo+2 / hi-1 graded, lo+3 / hi-2 to deck + 5, lo+4 / hi-3 to deck + 3. */
static const char *approach_refusal(uint32_t manager, uint32_t net, int lo, int hi) {
    const int s5 = g_span.surf + 5 > 255 ? 255 : g_span.surf + 5, s3 = g_span.surf + 3 > 255 ? 255 : g_span.surf + 3;
    for (int side = 0; side < 2; side++) {
        for (int line = 0; line < 2; line++) {
            const int end = side ? hi : lo + 1, dir = side ? -1 : 1;
            int x, z;
            span_xz(end, line, &x, &z);
            const int e = vertex(manager, x, z);
            span_xz(end + dir, line, &x, &z);
            const int v = vertex(manager, x, z);
            if (e < 0 || v < 0) continue;
            int low = (e > s5 ? e : s5) - 2, high = (e < s5 ? e : s5) + 2;
            if (low > high) low = high = (e + s5) / 2;
            const int to[3] = {v >= low && v <= high ? -1 : v < low ? low : high, s5, s3};
            for (int j = 0; j < 3; j++) {
                if (to[j] < 0) continue;
                span_xz(end + (j + 1) * dir, line, &x, &z);
                const uint32_t args[4] = {(uint32_t)x, (uint32_t)z, (uint32_t)(to[j] > 255 ? 255 : to[j]), net};
                if (sc3k_guest_call(VALIDATE, manager, 4, args) & 0xFFu) continue;
                for (int cx = x - 1; cx <= x; cx++) {
                    for (int cz = z - 1; cz <= z; cz++) {
                        if (occupant_major(manager, LAYER_PIPE, cx, cz) >= 0 ||
                            occupant_major(manager, LAYER_SUBWAY, cx, cz) >= 0)
                            return "Cannot force the bridge: water pipes or subway under an approach";
                    }
                }
                return "Cannot force the bridge: something beside an approach blocks the earthworks";
            }
        }
    }
    return NULL;
}

/* The drag's path list must be one straight contiguous row of 9 or more cells. */
static int straight_drag(uint32_t path_va, int *lo, int *hi) {
    if (!readable(path_va, 4u)) return 0;
    const uint32_t head = MEM32(path_va);
    if (!readable(head, 4u)) return 0;
    int n = 0, x0 = 0, z0 = 0, xmin = 0, xmax = 0, zmin = 0, zmax = 0, same_x = 1, same_z = 1;
    for (uint32_t node = MEM32(head); node != head; node = MEM32(node), n++) {
        if (n >= MAX_CELLS || !readable(node, 16u)) return 0;
        const int x = (int32_t)MEM32(node + 8u) / 256, z = (int32_t)MEM32(node + 12u) / 256;
        if (!n) x0 = xmin = xmax = x, z0 = zmin = zmax = z;
        if (x != x0) same_x = 0;
        if (z != z0) same_z = 0;
        xmin = x < xmin ? x : xmin, xmax = x > xmax ? x : xmax;
        zmin = z < zmin ? z : zmin, zmax = z > zmax ? z : zmax;
    }
    if (same_x == same_z || n < MIN_CELLS) return 0;
    *lo = same_z ? xmin : zmin;
    *hi = same_z ? xmax : zmax;
    if (*hi - *lo + 1 != n) return 0;
    g_span.axis = !same_z;
    g_span.fixed = same_z ? z0 : x0;
    return 1;
}

static int refuse(uint32_t manager, const char *reason) {
    fprintf(stderr, "[forcebridge] drag %s %d, cells %d..%d refused: %s\n", g_span.axis ? "x =" : "z =", g_span.fixed,
            g_span.lo - APPROACH, g_span.hi + APPROACH, reason);
    sc3k_forcespan_refuse(manager, reason);
    return SC3K_FB_REFUSED;
}

/* Vertex box of the drag plus one around it: where the builder can terraform. */
static void box(int *x0, int *x1, int *z0, int *z1) {
    span_xz(g_span.lo - APPROACH - 1, -1, x0, z0);
    span_xz(g_span.hi + APPROACH + 2, 2, x1, z1);
}

static void save_heights(uint32_t manager) {
    int x0, x1, z0, z1, i = 0;
    box(&x0, &x1, &z0, &z1);
    for (int z = z0; z <= z1; z++)
        for (int x = x0; x <= x1; x++)
            g_heights[i++] = (int16_t)vertex(manager, x, z);
    g_saved = 1;
}

static void restore_heights(uint32_t manager) {
    int x0, x1, z0, z1, i = 0, changed = 0;
    box(&x0, &x1, &z0, &z1);
    for (int z = z0; z <= z1; z++) {
        for (int x = x0; x <= x1; x++, i++) {
            const int old = g_heights[i];
            if (old < 0) continue;
            const int now = vertex(manager, x, z);
            if (now < 0 || now == old) continue;
            const uint32_t args[3] = {(uint32_t)x, (uint32_t)z, (uint32_t)old};
            sc3k_guest_call(SET_HEIGHT, manager, 3, args);
            changed++;
        }
    }
    if (changed) fprintf(stderr, "[forcebridge] the game refused after terraforming: %d vertices put back\n", changed);
}

int sc3k_forcebridge_begin(void) {
    g_pending = g_armed = g_saved = 0;
    if (sc3k_forcespan_get() != SC3K_SPAN_BRIDGE) return SC3K_FB_STOCK;
    /* the builder's six arguments are on the stack, its return address not yet */
    const uint32_t manager = g_ecx, args = g_esp;
    if (!readable(args, 24u) || !readable(manager, LAYER_SUBWAY + 4u) || MEM32(manager) != MGR_VTABLE ||
        !readable(MGR_VTABLE + MGR_BUILD_SLOT, 4u) || MEM32(MGR_VTABLE + MGR_BUILD_SLOT) != BUILDER)
        return SC3K_FB_STOCK;
    const uint32_t net = MEM32(args + 8u);
    int lo, hi;
    if ((net != 1u && net != 2u) || !straight_drag(MEM32(args + 4u), &lo, &hi)) return SC3K_FB_STOCK;
    if (!g_scratch) {
        void *p = hle_alloc(SCR_SIZE);
        if (!p) return SC3K_FB_STOCK;
        g_scratch = hle_va(p);
    }
    g_span.manager = manager;
    g_span.frame = args - 8u;
    g_span.lo = lo + APPROACH;
    g_span.hi = hi - APPROACH;

    const int ea = vertex_extreme(manager, lo, lo + APPROACH - 1, 0);
    const int eb = vertex_extreme(manager, hi - APPROACH + 1, hi, 0);
    const int top = vertex_extreme(manager, g_span.lo, g_span.hi + 1, 1);
    if (ea < 0 || eb < 0 || top < 0) return refuse(manager, "Cannot force the bridge: the drag leaves the map");
    for (int i = g_span.lo; i <= g_span.hi; i++) {
        int x, z;
        span_xz(i, 0, &x, &z);
        const int major = occupant_major(manager, LAYER_SURFACE, x, z);
        if (major >= 0 && major != (int)MAJOR_TREE)
            return refuse(manager, "Cannot force the bridge: a building or another network is under the span");
    }
    if (top > (ea > eb ? ea : eb))
        return refuse(manager, "Cannot force the bridge: the ground is higher than both ends (use Force tunnel)");
    const int surf = (ea < eb ? ea : eb) + RAISE;
    g_span.surf = (uint8_t)(surf < 0 ? 0 : surf > 250 ? 250 : surf);
    const char *why = approach_refusal(manager, net, lo, hi);
    if (why) return refuse(manager, why);

    save_heights(manager);
    fprintf(stderr, "[forcebridge] net %u drag %s %d, span %d..%d, deck height %u: stock builder runs\n", net,
            g_span.axis ? "x =" : "z =", g_span.fixed, g_span.lo, g_span.hi, g_span.surf);
    g_pending = 1;
    return SC3K_FB_FORCED;
}

/* A guest throw can unwind past sc3k_forcebridge_end, so every entry of the builder decides afresh. */
void sc3k_forcebridge_enter(uint32_t manager_va, uint32_t frame_va) {
    g_armed = g_pending && manager_va == g_span.manager && frame_va == g_span.frame;
    g_pending = 0;
}

void sc3k_forcebridge_end(void) {
    /* al = 1: the drag was handled without a bridge (declined, or refused partway through the earthworks) */
    if (g_saved && (g_eax & 0xFFu)) restore_heights(g_span.manager);
    g_pending = g_armed = g_saved = 0;
}

int sc3k_forcebridge_armed(void) {
    return g_armed;
}

static int in_span(int x, int z) {
    const int along = g_span.axis ? z : x, across = g_span.axis ? x : z;
    return across == g_span.fixed && along >= g_span.lo && along <= g_span.hi;
}

static int cell_in_span(uint32_t cell_va) {
    return in_span((int32_t)MEM32(cell_va) / 256, (int32_t)MEM32(cell_va + 4u) / 256);
}

int sc3k_forcebridge_water(uint32_t cell_va) {
    if (!g_armed || !readable(cell_va, 8u)) return -1;
    return cell_in_span(cell_va);
}

/* The walk's deck height reads: a span cell stands at the forced deck height. */
int sc3k_forcebridge_deck(uint32_t x, uint32_t z, uint32_t out_va) {
    if (!g_armed || !in_span((int32_t)x, (int32_t)z) || !readable(out_va, 1u)) return 0;
    MEM8(out_va) = g_span.surf;
    return 1;
}

/* The lowering loop reads both vertex lines: showing them at deck height leaves the ground under the span alone. */
void sc3k_forcebridge_lowered(uint32_t x, uint32_t z, uint32_t out_va) {
    if (!g_armed || !readable(out_va, 1u)) return;
    const int along = (int32_t)(g_span.axis ? z : x), across = (int32_t)(g_span.axis ? x : z);
    if ((across == g_span.fixed || across == g_span.fixed + 1) && along >= g_span.lo && along <= g_span.hi + 1)
        MEM8(out_va) = g_span.surf;
}

/* After the walk's occupant query: trees under the deck do not stop the bridge. */
void sc3k_forcebridge_occupant(uint32_t cell_va, uint32_t obj_slot_va) {
    if (!g_armed || !(g_eax & 0xFFu) || !readable(cell_va, 8u) || !readable(obj_slot_va, 4u) || !cell_in_span(cell_va))
        return;
    const uint32_t obj = MEM32(obj_slot_va);
    if (!readable(obj, 4u) || (vcall(obj, SLOT_MAJOR, 0, NULL) & 0xFFu) != MAJOR_TREE) return;
    vcall(obj, SLOT_RELEASE, 0, NULL);
    MEM32(obj_slot_va) = 0;
    g_eax &= ~0xFFu;
}
