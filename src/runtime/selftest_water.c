/* selftest_water: the water palettes of sc3k_water.c against win32hle guest memory. Fake guest functions stand
 * in for SIMDIRT's palette loader, the city and the message server. */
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

#define HOLDER_PTR 0x00954A28u
#define CITY_VTABLE 0x007E3260u
#define METHOD(i) (0x00DF0000u + 16u * (uint32_t)(i))

static uint32_t g_holder, g_city, g_messages, g_table;
static char g_trace[128];
static int g_loads, g_reenter;
static uint32_t g_posted, g_post_arg;

static uint32_t galloc(uint32_t n) {
    void *p = hle_alloc(n);
    if (!p) hle_fatal("selftest_water: hle_alloc(%u)", n);
    memset(p, 0, n);
    return hle_va(p);
}

static void trace(char c) {
    const size_t n = strlen(g_trace);
    if (n + 1u < sizeof g_trace) g_trace[n] = c, g_trace[n + 1u] = 0;
}

/* a stock table: every row its own value, so any write shows */
static uint16_t stock(uint32_t id, uint32_t y) {
    return (uint16_t)(0x8000u + (id << 10) + y);
}

static void load(uint32_t id) {
    const uint32_t height = id == 6u ? 256u : 512u, entry = g_table + id * 8u, rows = galloc(height * 4u);
    for (uint32_t y = 0; y < height; y++) {
        const uint32_t row = galloc(2);
        MEM16(row) = stock(id, y);
        MEM32(rows + y * 4u) = row;
    }
    MEM8(entry) = 1;
    MEM16(entry + 2u) = (uint16_t)(height - 1u);
    MEM32(entry + 4u) = rows;
}

static uint16_t pixel(uint32_t id, uint32_t y) {
    return MEM16(MEM32(MEM32(g_table + id * 8u + 4u) + y * 4u));
}

/* thiscall with one argument, as the lifted loader is; the call after the load is what the hook adds */
static void f_load(void) {
    const uint32_t self = g_ecx, id = A32(0);
    g_loads++;
    trace((char)('0' + id));
    if (self == g_holder) {
        load(id);
        sc3k_water_after_load(self, id);
    }
    if (g_reenter) sc3k_water_poll();
    RETV(1);
}
static void f_get_city(void) {
    RET(g_city, 0);
}
static void f_get_messages(void) {
    RET(g_messages, 0);
}
static void f_begin(void) {
    trace('a');
    RETV(0);
}
static void f_lock(void) {
    trace('b');
    RETV(0);
}
static void f_end(void) {
    trace('c');
    RETV(0);
}
static void f_unlock(void) {
    trace('d');
    RETV(0);
}
static void f_post(void) {
    trace('p');
    g_posted = MEM32(A32(0));
    g_post_arg = A32(1);
    RETV(2);
}

const recomp_dispatch_entry_t recomp_dispatch_table[] = {
    {0x00946CCEu, f_load}, {0x00949A8Bu, f_get_messages}, {0x0094CB5Eu, f_get_city},
    {METHOD(0), f_begin},  {METHOD(1), f_lock},           {METHOD(2), f_end},
    {METHOD(3), f_unlock}, {METHOD(4), f_post},
};
const uint32_t recomp_dispatch_count = sizeof recomp_dispatch_table / sizeof *recomp_dispatch_table;

static void build_world(void) {
    if (!hle_vm_reserve(0x007E0000u, 0x10000u) || !hle_vm_reserve(0x00950000u, 0x10000u))
        hle_fatal("selftest_water: fixed pages not reservable");
    g_esp = galloc(0x1000) + 0xF00u;
    g_holder = galloc(0x2C);
    g_table = galloc(9u * 8u);
    MEM32(g_holder + 0xCu) = g_table;
    g_city = galloc(4);
    MEM32(g_city) = CITY_VTABLE;
    MEM32(CITY_VTABLE + 0x21Cu) = METHOD(0);
    MEM32(CITY_VTABLE + 0x234u) = METHOD(1);
    MEM32(CITY_VTABLE + 0x220u) = METHOD(2);
    MEM32(CITY_VTABLE + 0x238u) = METHOD(3);
    g_messages = galloc(4);
    const uint32_t vt = galloc(0x20);
    MEM32(vt + 0x10u) = METHOD(4);
    MEM32(g_messages) = vt;
}

static void load_all(void) {
    for (uint32_t id = 6; id <= 8u; id++)
        load(id);
}

static int is_stock(uint32_t id) {
    const uint32_t height = id == 6u ? 256u : 512u;
    for (uint32_t y = 0; y < height; y++)
        if (pixel(id, y) != stock(id, y)) return 0;
    return 1;
}

static int is_look(uint32_t id, int look) {
    uint16_t ramp[256];
    if (!sc3k_water_ramp(look, id, ramp)) return 0;
    for (uint32_t y = 0; y < 256u; y++)
        if (pixel(id, y) != ramp[y]) return 0;
    for (uint32_t y = 256; id != 6u && y < 512u; y++)
        if (pixel(id, y) != stock(id, y)) return 0;
    return 1;
}

/* FNV-1a of the RGB565 ramps (surface, lit wall, dark wall), from upstream's re/tools/waterpal/waterpal.py */
static void test_ramps(void) {
    static const uint32_t want[3][3] = {{0x3F53F306u, 0x329D0B86u, 0xD14263A4u},
                                        {0xD4B77C90u, 0xBA1FA22Fu, 0x292424C7u},
                                        {0x0D70DB54u, 0x28374996u, 0xC18D9BBCu}};
    uint16_t ramp[256];
    for (int look = 1; look <= 3; look++)
        for (unsigned id = 6; id <= 8u; id++) {
            uint32_t h = 2166136261u;
            const int ok = sc3k_water_ramp(look, id, ramp);
            for (int i = 0; i < 256; i++) {
                h = (h ^ (ramp[i] & 0xFFu)) * 16777619u;
                h = (h ^ (uint32_t)(ramp[i] >> 8)) * 16777619u;
            }
            CHECK(ok && h == want[look - 1][id - 6u], "ramp look %d id %u: %08X", look, id, h);
        }
    CHECK(!sc3k_water_ramp(0, 6, ramp) && !sc3k_water_ramp(4, 6, ramp), "no ramp for look 0 or 4");
    CHECK(!sc3k_water_ramp(1, 5, ramp) && !sc3k_water_ramp(1, 9, ramp), "no ramp outside ids 6..8");
}

static void test_off(void) {
    load_all();
    for (uint32_t id = 6; id <= 8u; id++) {
        sc3k_water_after_load(g_holder, id);
        CHECK(is_stock(id), "look 0 writes nothing (id %u)", id);
    }
    sc3k_water_poll();
    CHECK(!g_loads && !g_trace[0], "look 0 never reloads or refreshes (%s)", g_trace);
}

static void test_load(void) {
    for (int look = 1; look <= 3; look++) {
        load_all();
        sc3k_water_set(look);
        for (uint32_t id = 6; id <= 8u; id++) {
            sc3k_water_after_load(g_holder, 0xABCD00u | id); /* only the low byte is the id */
            CHECK(is_look(id, look), "look %d written to id %u, ground half untouched", look, id);
        }
    }
    sc3k_water_poll();
    CHECK(!g_loads, "a look written at load time needs no reload");
    load_all();
    sc3k_water_after_load(g_holder, 4);
    sc3k_water_after_load(g_holder, 5);
    CHECK(is_stock(6) && is_stock(7) && is_stock(8), "other ids write nothing");
}

static void test_live(void) {
    load_all();
    sc3k_water_set(2);
    g_trace[0] = 0, g_loads = 0, g_posted = 0;
    const uint32_t sp = g_esp;
    g_ecx = 0x1234u, g_reenter = 1;
    sc3k_water_poll();
    g_reenter = 0;
    CHECK(!strcmp(g_trace, "ab678pcd"), "a change reloads 6, 7, 8 inside the game's refresh: %s", g_trace);
    CHECK(g_esp == sp && g_ecx == 0x1234u, "registers restored");
    CHECK(g_posted == 0x45462FD2u && !g_post_arg, "landscape message %08X", g_posted);
    CHECK(is_look(6, 2) && is_look(7, 2) && is_look(8, 2), "clear blue shown");
    sc3k_water_poll();
    CHECK(g_loads == 3, "no reload without a change");

    sc3k_water_set(0);
    g_trace[0] = 0;
    sc3k_water_poll();
    CHECK(!strcmp(g_trace, "ab678pcd") && is_stock(6) && is_stock(7) && is_stock(8),
          "original is the stock load again");
    sc3k_water_set(99);
    g_loads = 0;
    sc3k_water_poll();
    CHECK(!g_loads, "an unknown look is original");

    sc3k_water_set(1);
    MEM32(g_city) = CITY_VTABLE + 4u;
    g_trace[0] = 0;
    sc3k_water_poll();
    CHECK(!strcmp(g_trace, "678p") && is_look(6, 1), "an unknown city object is not called: %s", g_trace);
    MEM32(g_city) = CITY_VTABLE;
    const uint32_t city = g_city, messages = g_messages;
    g_city = 0, g_messages = 0;
    sc3k_water_set(3);
    g_trace[0] = 0;
    sc3k_water_poll();
    CHECK(!strcmp(g_trace, "678") && is_look(8, 3), "no city, no message server: tables only (%s)", g_trace);
    g_city = city, g_messages = messages;
}

static void test_malformed(void) {
    sc3k_water_set(1);
    load_all();
    sc3k_water_after_load(0, 6);
    sc3k_water_after_load(0xF0000000u, 6);
    MEM32(g_holder + 0xCu) = 0xF0000000u;
    sc3k_water_after_load(g_holder, 6);
    MEM32(g_holder + 0xCu) = g_table;
    CHECK(is_stock(6), "bad holder or table");

    MEM16(g_table + 6u * 8u + 2u) = 254;
    sc3k_water_after_load(g_holder, 6);
    MEM16(g_table + 6u * 8u + 2u) = 255;
    CHECK(is_stock(6), "wrong height");
    const uint32_t rows = MEM32(g_table + 7u * 8u + 4u), row = MEM32(rows + 200u * 4u);
    MEM32(rows + 200u * 4u) = 0xF0000000u;
    sc3k_water_after_load(g_holder, 7);
    MEM32(rows + 200u * 4u) = row;
    CHECK(is_stock(7), "one bad row: nothing written");
    MEM8(g_table + 8u * 8u) = 0;
    sc3k_water_after_load(g_holder, 8);
    CHECK(is_stock(8), "unloaded entry");

    sc3k_water_set(2);
    g_loads = 0;
    sc3k_water_poll();
    CHECK(!g_loads, "poll waits while a palette is not loaded");
    MEM32(HOLDER_PTR) = 0;
    sc3k_water_poll();
    MEM32(HOLDER_PTR) = 0xF0000000u;
    sc3k_water_poll();
    CHECK(!g_loads, "poll waits for a holder");
    MEM32(HOLDER_PTR) = g_holder;
    MEM8(g_table + 8u * 8u) = 1;
    sc3k_water_poll();
    CHECK(g_loads == 3 && is_look(8, 2), "and applies the change once it is there");
}

int main(void) {
    hle_mem_init();
    build_world();
    test_ramps();
    test_off(); /* no holder yet */
    MEM32(HOLDER_PTR) = g_holder;
    test_off();
    test_load();
    test_live();
    test_malformed();
    printf("selftest_water: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
