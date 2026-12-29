/* Adapted from nanofives/sc3kre re/harness/src/sc3simrun_modtrain.c (MIT). */
/* Modern trains: from the cut-off year STRTSIM's surface producers build electric units and freight led by
 * vehicle 89 instead of the steam engine. Upstream swaps the producer attrib's type vector around the call;
 * a guest throw longjmps over native frames and would skip that restore, so here CreateATrain's three reads of
 * the vector are redirected instead and the game's data is never written. Everything below the setter runs on
 * the guest thread under the machine lock; addresses are dense-rebased VAs. */
#include "sc3k_mods.h"

#include "sc3k_guest_call.h"
#include "win32hle.h"

#include <stdatomic.h>
#include <string.h>

#define APP_PTR 0x004FA86Cu
#define CITY_VTABLE 0x007E3260u
#define CITY_GET_DATE 0x007D52FDu
#define DEFAULT_YEAR 1960

#define TYPE_SIZE 0x34u
#define MAX_STOCK_TYPES 64u
/* Every stock surface type is led by the steam engine; the subway producer's is led by 89 and stays as it is. */
#define STEAM_LOCO 59u
#define MODERN_LOCO 89u
#define SOUND_SUBWAY 169u
#define SOUND_TRAIN 150u
#define DESC_SOUND 0x30u
#define MAX_LEADS 1024u

enum { MODERN_TYPES = 4, MODERN_IDS = 9 };
#define IDS_OFF (MODERN_TYPES * TYPE_SIZE)
#define DATE_OFF (IDS_OFF + MODERN_IDS * 4u)
#define BLOCK_SIZE (DATE_OFF + 12u)

static atomic_int g_cutoff; /* 0 = off */
static uint32_t g_block;
static int g_modern, g_lead_pending;
static uint32_t g_leads[MAX_LEADS];
static uint32_t g_nleads;

void sc3k_trains_set(int enabled, int year) {
    atomic_store(&g_cutoff, !enabled ? 0 : year > 0 ? year : DEFAULT_YEAR);
}

/* {loco, A: one, B: 1..5, C: 1..4, D: one}, each list a {first, last, end} vector of vehicle ids. */
static uint32_t modern_block(void) {
    static const uint32_t ids[MODERN_IDS] = {92, 68, 91, 58, 63, 64, 68, 58, 91};
    static const struct {
        uint8_t first, n;
    } lists[MODERN_TYPES][4] = {
        {{0, 1}, {0, 1}, {0, 0}, {0, 0}},
        {{0, 1}, {0, 1}, {0, 0}, {0, 0}},
        {{0, 0}, {4, 2}, {1, 3}, {0, 0}},
        {{0, 0}, {0, 0}, {6, 3}, {0, 0}},
    };
    if (g_block) return g_block;
    void *p = hle_alloc(BLOCK_SIZE);
    if (!p) return 0;
    g_block = hle_va(p);
    memset(p, 0, BLOCK_SIZE);
    for (uint32_t i = 0; i < MODERN_IDS; i++)
        MEM32(g_block + IDS_OFF + 4u * i) = ids[i];
    for (uint32_t t = 0; t < MODERN_TYPES; t++) {
        const uint32_t entry = g_block + t * TYPE_SIZE;
        MEM32(entry) = MODERN_LOCO;
        for (uint32_t l = 0; l < 4u; l++) {
            if (!lists[t][l].n) continue;
            const uint32_t first = g_block + IDS_OFF + 4u * lists[t][l].first, last = first + 4u * lists[t][l].n;
            MEM32(entry + 4u + 12u * l) = first;
            MEM32(entry + 8u + 12u * l) = last;
            MEM32(entry + 12u + 12u * l) = last;
        }
    }
    return g_block;
}

static int surface_producer(uint32_t producer) {
    if (!producer || hle_vm_readable_bytes(producer) < 8u) return 0;
    const uint32_t attrib = MEM32(producer + 4u);
    if (!attrib || hle_vm_readable_bytes(attrib) < 0x28u) return 0;
    const uint32_t first = MEM32(attrib + 0x20u), last = MEM32(attrib + 0x24u);
    if (!first || last <= first || (last - first) % TYPE_SIZE) return 0;
    const uint32_t bytes = last - first;
    if (bytes > MAX_STOCK_TYPES * TYPE_SIZE || hle_vm_readable_bytes(first) < bytes) return 0;
    for (uint32_t off = 0; off < bytes; off += TYPE_SIZE)
        if (MEM32(first + off) != STEAM_LOCO) return 0;
    return 1;
}

/* cISC3City::GetDate(&month, &day, &year), thiscall into lifted code; -1 when the city is not as expected. */
static int64_t city_year(uint32_t block) {
    if (hle_vm_readable_bytes(APP_PTR) < 4u) return -1;
    const uint32_t app = MEM32(APP_PTR);
    if (!app || (uint64_t)app + 0x4Cu > UINT32_MAX || hle_vm_readable_bytes(app) < 0x4Cu) return -1;
    const uint32_t city = MEM32(app + 0x48u);
    if (!city || hle_vm_readable_bytes(city) < 4u || MEM32(city) != CITY_VTABLE) return -1;
    if (hle_vm_readable_bytes(CITY_VTABLE + 0x1E4u) < 4u || MEM32(CITY_VTABLE + 0x1E4u) != CITY_GET_DATE) return -1;
    const uint32_t out = block + DATE_OFF, args[3] = {out, out + 4u, out + 8u};
    MEM32(out + 8u) = 0;
    if (!recomp_lookup(CITY_GET_DATE)) return -1;
    sc3k_guest_call(CITY_GET_DATE, city, 3, args);
    return MEM32(out + 8u);
}

void sc3k_trains_begin(uint32_t producer_va) {
    g_modern = g_lead_pending = 0;
    const int cutoff = atomic_load(&g_cutoff);
    if (!cutoff || !surface_producer(producer_va)) return;
    const uint32_t block = modern_block();
    g_modern = block && city_year(block) >= cutoff;
}

void sc3k_trains_end(void) {
    g_modern = g_lead_pending = 0;
}

uint32_t sc3k_trains_types_first(uint32_t orig) {
    return g_modern ? g_block : orig;
}

uint32_t sc3k_trains_types_last(uint32_t orig) {
    return g_modern ? g_block + IDS_OFF : orig;
}

/* The pick's read of the vector: the next vehicle CreateATrain initialises is the lead unit. */
uint32_t sc3k_trains_types_pick(uint32_t orig) {
    g_lead_pending = g_modern;
    return sc3k_trains_types_first(orig);
}

static uint32_t lead_slot(uint32_t vehicle) {
    uint32_t i = 0;
    while (i < g_nleads && g_leads[i] != vehicle)
        i++;
    return i;
}

void sc3k_trains_vehicle_shutdown(uint32_t vehicle_va) {
    const uint32_t i = lead_slot(vehicle_va);
    if (i < g_nleads) g_leads[i] = g_leads[--g_nleads];
}

/* The one place a vehicle gets its descriptor: a heap address reused for another vehicle is retagged here. */
void sc3k_trains_vehicle_init(uint32_t vehicle_va, uint32_t desc_va) {
    sc3k_trains_vehicle_shutdown(vehicle_va);
    const int lead = g_lead_pending;
    g_lead_pending = 0;
    if (!lead || !vehicle_va || !desc_va || hle_vm_readable_bytes(desc_va) < DESC_SOUND + 4u) return;
    if (MEM32(desc_va + DESC_SOUND) == SOUND_SUBWAY && g_nleads < MAX_LEADS) g_leads[g_nleads++] = vehicle_va;
}

/* Ignores the setting on purpose: a sound added as 150 has to be moved and removed as 150 after a live switch-off. */
uint32_t sc3k_trains_sound(uint32_t vehicle_va, uint32_t id) {
    return id == SOUND_SUBWAY && lead_slot(vehicle_va) < g_nleads ? SOUND_TRAIN : id;
}
