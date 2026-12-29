/* selftest_rewards: the locked rewards of sc3k_rewards.c against win32hle guest memory. Fake guest classes stand
 * in for the game's reward map, list items, strings, resources and dialog widgets. */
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

static int g_calls; /* every fake guest function counts here */
static int g_strings, g_keys, g_refs, g_locks;
static int g_no_resources, g_month = 5, g_holidays = 1, g_country = 1, g_gambling;

static uint32_t galloc(uint32_t n) {
    void *p = hle_alloc(n);
    if (!p) hle_fatal("selftest_rewards: hle_alloc(%u)", n);
    memset(p, 0, n);
    return hle_va(p);
}
static uint32_t gtext(const char *s) {
    const uint32_t va = galloc((uint32_t)strlen(s) + 1u);
    memcpy(hle_ptr(va), s, strlen(s) + 1u);
    return va;
}

/* ---- fake game classes (thiscall, callee pops) ---- */
#define FN(name)                                                                                                       \
    static void name(void) {                                                                                           \
        g_calls++;
#define END }

static uint32_t g_str_vt;
static void str_set(uint32_t self, const char *s) {
    const uint32_t va = gtext(s);
    MEM32(self) = g_str_vt, MEM32(self + 4u) = va, MEM32(self + 8u) = va + (uint32_t)strlen(s);
}
static const char *str_get(uint32_t self) {
    return MEM32(self + 4u) ? (const char *)hle_ptr(MEM32(self + 4u)) : "";
}
FN(f_str_ctor) g_strings++;
MEM32(g_ecx) = g_str_vt, MEM32(g_ecx + 4u) = 0, MEM32(g_ecx + 8u) = 0;
RETV(0);
END FN(f_str_dtor) g_strings--;
RETV(0);
END FN(f_str_assign) str_set(g_ecx, (const char *)hle_ptr(A32(0)));
RETV(1);
END

    static uint32_t g_key_id;
FN(f_res_ctor) g_keys++;
g_key_id = A32(0);
RET(g_ecx, 2);
END FN(f_res_load)
char name[32] = "";
if (!g_no_resources) snprintf(name, sizeof name, "Game%u", g_key_id);
g_strings++;
str_set(A32(0), name);
RET(A32(0), 1);
END FN(f_res_dtor) g_keys--;
RETV(0);
END

    static uint32_t g_cache,
    g_attrib, g_scheme, g_entry, g_city, g_prefs, g_window, g_button, g_date_a;
FN(f_attribs) RET(g_cache, 0);
END FN(f_cache_get) MEM32(A32(1)) = g_attrib;
g_refs++;
RET(1, 2);
END FN(f_att_name) str_set(A32(0), "Army Base");
RETV(1);
END FN(f_att_release) g_refs--;
RETV(0);
END FN(f_colours) RET(g_scheme, 0);
END FN(f_scheme_get) RET(g_entry, 1);
END FN(f_entry_colour) RET(0x123456u, 0);
END FN(f_date_ctor) g_date_a = A32(0);
RET(g_ecx, 2);
END FN(f_date_month) RET(g_date_a == 7u ? (uint32_t)g_month : 0u, 0);
END FN(f_get_city) RET(g_city, 0);
END FN(f_holidays) RET((uint32_t)g_holidays, 0);
END FN(f_get_prefs) RET(g_prefs, 0);
END FN(f_country) RET((uint32_t)g_country, 0);
END FN(f_ordinance) RET((uint32_t)g_gambling, 1);
END FN(f_lock) g_locks++;
RETV(0);
END FN(f_unlock) g_locks--;
RETV(0);
END

/* reward item: +4 name, +8 text, +0xc key, +0x18 pop, +0x1c year, +0x20 petition, +0x24.. the four flags */
#define FIELD(name, off)                                                                                               \
    FN(name) RET(g_ecx + (off), 0);                                                                                    \
    END
    FIELD(f_it_key, 0x0Cu) FIELD(f_it_pop, 0x18u) FIELD(f_it_year, 0x1Cu) FIELD(f_it_pet, 0x20u)
        FIELD(f_it_unlocked, 0x24u) FIELD(f_it_placed, 0x25u) FIELD(f_it_own, 0x26u) FIELD(f_it_deal, 0x27u)
            FN(f_it_name) RET(MEM32(g_ecx + 4u), 0);
END FN(f_it_text) RET(MEM32(g_ecx + 8u), 0);
END FN(f_it_bad) RET(0xFFFFFFF0u, 0);
END

    /* list row: +4 count, then (property, value) pairs; SetUint keeps an existing key, as the game's does */
    static uint32_t
    row_slot(uint32_t row, uint32_t prop) {
    for (uint32_t i = 0; i < MEM32(row + 4u); i++)
        if (MEM32(row + 8u + 8u * i) == prop) return row + 12u + 8u * i;
    return 0;
}
static void row_add(uint32_t row, uint32_t prop, uint32_t value) {
    if (row_slot(row, prop)) return;
    const uint32_t n = MEM32(row + 4u);
    MEM32(row + 8u + 8u * n) = prop, MEM32(row + 12u + 8u * n) = value, MEM32(row + 4u) = n + 1u;
}
static uint32_t g_holder_vt, g_row_vt;
FN(f_row_find) const uint32_t slot = row_slot(g_ecx, A32(0));
if (slot) {
    const uint32_t h = galloc(8);
    MEM32(h) = g_holder_vt, MEM32(h + 4u) = slot;
    MEM32(A32(1)) = h;
}
RET(slot != 0, 2);
END FN(f_holder_variant) MEM32(A32(0)) = g_ecx;
RETV(1);
END FN(f_variant_int) RET(MEM32(g_ecx + 4u), 0);
END FN(f_row_set) row_add(g_ecx, A32(0), A32(1));
RETV(2);
END FN(f_row_get) const uint32_t slot = row_slot(g_ecx, A32(0));
RET(slot ? MEM32(slot) : 0u, 1);
END

    static uint32_t g_rows[32],
    g_nrows, g_preset_state;
static uint32_t new_row(void) {
    const uint32_t row = galloc(8 + 8 * 8);
    MEM32(row) = g_row_vt;
    if (g_preset_state) row_add(row, 0xC2EBE7D0u, 0);
    return row;
}
FN(f_new_row) RET(new_row(), 0);
END FN(f_add_row) g_rows[g_nrows++] = A32(0);
RETV(1);
END FN(f_count) RET(g_nrows, 0);
END FN(f_item_at) RET(A32(0) < g_nrows ? g_rows[A32(0)] : 0u, 1);
END

    /* dialog widgets */
    typedef struct {
    uint32_t va, colour;
    char text[600];
} label_t;
static label_t g_labels[4]; /* obj +0x44, +0x4c, +0x50, +0x54 */
static uint32_t g_ok_on = 9;
static label_t *label_of(uint32_t va) {
    for (int i = 0; i < 4; i++)
        if (g_labels[i].va == va) return &g_labels[i];
    hle_fatal("selftest_rewards: unknown label");
    return NULL;
}
FN(f_label_text) snprintf(label_of(g_ecx)->text, sizeof g_labels[0].text, "%s", str_get(A32(0)));
RETV(1);
END FN(f_label_colour) label_of(g_ecx)->colour = A32(0);
RETV(1);
END FN(f_get_window) RET(g_window, 0);
END FN(f_grey) RET(A32(0) << 16 | A32(1) << 8 | A32(2), 3);
END FN(f_get_button) RET(g_button, 0);
END FN(f_button_flag) if (A32(0) == 2u) g_ok_on = A32(1);
RETV(2);
END

    /* vtable methods live at 0x00DF0000 + 16 * index; the helpers at the dense VAs sc3k_rewards.c calls */
    enum {
        M_STR_ASSIGN,
        M_CACHE_GET,
        M_ATT_NAME,
        M_ATT_RELEASE,
        M_SCHEME_GET,
        M_ENTRY_COLOUR,
        M_HOLIDAYS,
        M_COUNTRY,
        M_ORDINANCE,
        M_LOCK,
        M_UNLOCK,
        M_IT_KEY,
        M_IT_POP,
        M_IT_YEAR,
        M_IT_PET,
        M_IT_UNLOCKED,
        M_IT_PLACED,
        M_IT_OWN,
        M_IT_DEAL,
        M_IT_NAME,
        M_IT_TEXT,
        M_IT_BAD,
        M_ROW_FIND,
        M_HOLDER_VARIANT,
        M_VARIANT_INT,
        M_ROW_SET,
        M_ROW_GET,
        M_NEW_ROW,
        M_ADD_ROW,
        M_COUNT,
        M_ITEM_AT,
        M_LABEL_TEXT,
        M_LABEL_COLOUR,
        M_GET_WINDOW,
        M_GREY,
        M_GET_BUTTON,
        M_BUTTON_FLAG,
    };
#define MVA(i) (0x00DF0000u + 16u * (uint32_t)(i))
#define M(i, f) {MVA(i), f}

const recomp_dispatch_entry_t recomp_dispatch_table[] = {
    {0x00847D49u, f_date_ctor},
    {0x00847F32u, f_date_month},
    {0x00849ECDu, f_get_city},
    {0x00849F6Eu, f_get_prefs},
    {0x00C15EB6u, f_str_ctor},
    {0x00C16057u, f_str_dtor},
    {0x00C95065u, f_colours},
    {0x00C9E985u, f_attribs},
    {0x00C9EBBDu, f_res_ctor},
    {0x00C9EBEAu, f_res_dtor},
    {0x00C9EBF9u, f_res_load},
    M(M_STR_ASSIGN, f_str_assign),
    M(M_CACHE_GET, f_cache_get),
    M(M_ATT_NAME, f_att_name),
    M(M_ATT_RELEASE, f_att_release),
    M(M_SCHEME_GET, f_scheme_get),
    M(M_ENTRY_COLOUR, f_entry_colour),
    M(M_HOLIDAYS, f_holidays),
    M(M_COUNTRY, f_country),
    M(M_ORDINANCE, f_ordinance),
    M(M_LOCK, f_lock),
    M(M_UNLOCK, f_unlock),
    M(M_IT_KEY, f_it_key),
    M(M_IT_POP, f_it_pop),
    M(M_IT_YEAR, f_it_year),
    M(M_IT_PET, f_it_pet),
    M(M_IT_UNLOCKED, f_it_unlocked),
    M(M_IT_PLACED, f_it_placed),
    M(M_IT_OWN, f_it_own),
    M(M_IT_DEAL, f_it_deal),
    M(M_IT_NAME, f_it_name),
    M(M_IT_TEXT, f_it_text),
    M(M_IT_BAD, f_it_bad),
    M(M_ROW_FIND, f_row_find),
    M(M_HOLDER_VARIANT, f_holder_variant),
    M(M_VARIANT_INT, f_variant_int),
    M(M_ROW_SET, f_row_set),
    M(M_ROW_GET, f_row_get),
    M(M_NEW_ROW, f_new_row),
    M(M_ADD_ROW, f_add_row),
    M(M_COUNT, f_count),
    M(M_ITEM_AT, f_item_at),
    M(M_LABEL_TEXT, f_label_text),
    M(M_LABEL_COLOUR, f_label_colour),
    M(M_GET_WINDOW, f_get_window),
    M(M_GREY, f_grey),
    M(M_GET_BUTTON, f_get_button),
    M(M_BUTTON_FLAG, f_button_flag),
};
const uint32_t recomp_dispatch_count = sizeof recomp_dispatch_table / sizeof *recomp_dispatch_table;

/* an object whose vtable holds (slot byte offset, method) pairs */
static uint32_t object(uint32_t bytes, int n, const uint32_t (*slots)[2]) {
    const uint32_t obj = galloc(bytes < 4 ? 4 : bytes), vt = galloc(0x200);
    for (int i = 0; i < n; i++)
        MEM32(vt + slots[i][0]) = MVA(slots[i][1]);
    MEM32(obj) = vt;
    return obj;
}
#define OBJECT(bytes, ...)                                                                                             \
    object(bytes, (int)(sizeof((uint32_t[][2])__VA_ARGS__) / sizeof(uint32_t[2])), (const uint32_t[][2])__VA_ARGS__)

/* ---- the city ---- */
static uint32_t g_adv, g_head, g_last_node, g_item_vt, g_catalog, g_dialog, g_list;

static uint32_t reward(uint32_t type, uint32_t pop, uint32_t year, uint32_t pet, int own, int deal) {
    const uint32_t it = galloc(0x30), node = galloc(0x18);
    MEM32(it) = g_item_vt, MEM32(it + 4u) = gtext("name"), MEM32(it + 8u) = gtext("text");
    MEM32(it + 0xCu) = 0x11u, MEM32(it + 0x10u) = 0x22u, MEM32(it + 0x14u) = type;
    MEM32(it + 0x18u) = pop, MEM32(it + 0x1Cu) = year, MEM32(it + 0x20u) = pet;
    MEM8(it + 0x26u) = (uint8_t)own, MEM8(it + 0x27u) = (uint8_t)deal;
    MEM32(node + 0x10u) = type, MEM32(node + 0x14u) = it;
    if (g_last_node) {
        MEM32(g_last_node + 0xCu) = node, MEM32(node + 4u) = g_last_node;
    } else {
        MEM32(g_head + 4u) = node, MEM32(g_head + 8u) = node, MEM32(node + 4u) = g_head;
    }
    MEM32(g_head + 0xCu) = g_last_node = node;
    return it;
}

static void new_city(void) {
    g_head = galloc(0x18), g_last_node = 0;
    MEM32(g_head + 8u) = MEM32(g_head + 0xCu) = g_head;
    MEM32(g_adv + 0xB0u) = g_head;
}

static void build_world(void) {
    g_str_vt = MEM32(OBJECT(4, {{0x10, M_STR_ASSIGN}}));
    g_holder_vt = MEM32(OBJECT(4, {{0x10, M_HOLDER_VARIANT}, {0xAC, M_VARIANT_INT}}));
    g_row_vt = MEM32(OBJECT(4, {{0x0C, M_ROW_FIND}, {0x18, M_ROW_SET}, {0x24, M_ROW_SET}, {0x30, M_ROW_GET}}));
    g_item_vt = MEM32(OBJECT(4, {{0x10, M_IT_NAME},
                                 {0x20, M_IT_TEXT},
                                 {0x28, M_IT_KEY},
                                 {0x34, M_IT_POP},
                                 {0x38, M_IT_YEAR},
                                 {0x3C, M_IT_PET},
                                 {0x40, M_IT_UNLOCKED},
                                 {0x44, M_IT_PLACED},
                                 {0x48, M_IT_OWN},
                                 {0x4C, M_IT_DEAL}}));
    g_cache = OBJECT(4, {{0x18, M_CACHE_GET}});
    g_attrib = OBJECT(4, {{0x3C, M_ATT_NAME}, {0x08, M_ATT_RELEASE}});
    g_scheme = OBJECT(4, {{0x14, M_SCHEME_GET}});
    g_entry = OBJECT(4, {{0x2C, M_ENTRY_COLOUR}});
    g_city = OBJECT(4, {{0x40, M_HOLIDAYS}});
    g_prefs = OBJECT(4, {{0x7C, M_COUNTRY}});
    g_window = OBJECT(4, {{0x184, M_GREY}});
    g_button = OBJECT(4, {{0xF4, M_BUTTON_FLAG}});

    g_adv = OBJECT(0x320, {{0, M_LOCK}});
    MEM32(g_adv + 0x310u) = OBJECT(4, {{0x04, M_LOCK}, {0x08, M_UNLOCK}});
    MEM32(g_adv + 0x2DCu) = OBJECT(4, {{0x0C, M_ORDINANCE}});
    MEM32(g_adv + 0x1F8u) = 151294u, MEM32(g_adv + 0x204u) = 2032u, MEM32(g_adv + 0x200u) = 7u;
    MEM32(g_adv + 0x1F0u) = 102174u;
    MEM8(g_adv + 0x1FCu) = 102, MEM8(g_adv + 0x1FDu) = 60;
    MEM32(g_adv + 0x1BCu) = 900u, MEM32(g_adv + 0x21Cu) = 0, MEM32(g_adv + 0x230u) = 12u;
    MEM32(g_adv + 0xCCu) = 35u, MEM32(g_adv + 0xD0u) = 50u, MEM8(g_adv + 0xD4u) = 70, MEM8(g_adv + 0xD5u) = 135;
    MEM8(g_adv + 0xD6u) = 105, MEM32(g_adv + 0xE0u) = 50000u;

    g_catalog = OBJECT(4, {{0x1C, M_NEW_ROW}, {0x18, M_ADD_ROW}});
    g_list = OBJECT(4, {{0x18, M_ITEM_AT}});
    g_dialog = OBJECT(0x68, {{0x10, M_COUNT}});
    MEM32(g_dialog + 0x24u) = 0x62E92553u;
    static const uint32_t at[4] = {0x44, 0x4C, 0x50, 0x54};
    for (int i = 0; i < 4; i++) {
        g_labels[i].va = OBJECT(4, {{0x10, M_LABEL_TEXT}, {0x24, M_LABEL_COLOUR}});
        MEM32(g_dialog + at[i]) = g_labels[i].va;
    }
    MEM32(g_dialog + 0x34u) = OBJECT(4, {{0x0C, M_GET_WINDOW}});
    MEM32(g_dialog + 0x64u) = OBJECT(4, {{0x1C, M_GET_BUTTON}});
}

/* ---- driving the hooks as the lifted code does ---- */
static void fill(void) {
    mach_enter();
    const uint32_t sp = g_esp;
    sc3k_rewards_fill(g_adv, g_catalog);
    CHECK(g_esp == sp && !g_locks, "fill leaves esp and the map lock balanced");
    mach_leave();
}

static int select_row(uint32_t index) {
    MEM32(g_dialog + 0x2Cu) = index;
    mach_enter();
    const uint32_t sp = g_esp;
    const int handled = sc3k_rewards_select(g_dialog, g_list);
    CHECK(g_esp == sp, "select leaves esp balanced");
    mach_leave();
    CHECK(!g_strings && !g_keys && !g_refs, "balance: %d strings, %d keys, %d refs", g_strings, g_keys, g_refs);
    return handled;
}

/* a dialog as the stock code leaves it just before the hook: one open row first, then fill */
static void open_dialog(int with_stock_row) {
    g_nrows = 0;
    if (with_stock_row) g_rows[g_nrows++] = new_row();
    fill();
}

static const char *describe(uint32_t index) {
    g_labels[3].text[0] = 0;
    CHECK(select_row(index) == 1, "row %u handled", index);
    CHECK(MEM8(g_dialog + 0x29u) == 0 && g_ok_on == 0, "row %u cannot be placed", index);
    return g_labels[3].text;
}

/* one locked reward alone in the city, and the text shown for it */
static const char *only(uint32_t type, uint32_t pop, uint32_t year, uint32_t pet, int own, int deal) {
    new_city();
    reward(type, pop, year, pet, own, deal);
    open_dialog(0);
    return describe(0);
}
#define SAYS(text, want) CHECK(strstr(text, want) != NULL, "wanted \"%s\" in \"%s\"", want, text)

static void test_off(void) {
    new_city();
    reward(10110, 500000, 0, 1, 0, 0);
    g_calls = 0;
    open_dialog(1);
    CHECK(g_nrows == 1 && !g_calls, "off by default: nothing added, no guest call");
    CHECK(!sc3k_rewards_grey_rows(0x62E92553u), "off: rows are built by the stock path");
    CHECK(!select_row(0) && !g_calls, "off: selection is stock");
}

static void test_list(void) {
    sc3k_rewards_set(1, 0);
    new_city();
    const uint32_t open = reward(10110, 5000, 0, 1, 0, 0), placed = reward(10120, 20000, 0, 4, 0, 0);
    MEM8(open + 0x24u) = 1, MEM8(placed + 0x25u) = 1;
    const uint32_t big = reward(13005, 500000, 2050, 138, 0, 0);
    reward(19999, 0, 0, 0, 0, 1);
    reward(14370, 125000, 0, 140, 0, 0);
    uint8_t before[0x30];
    memcpy(before, hle_ptr(big), sizeof before);

    open_dialog(1);
    CHECK(g_nrows == 3, "two locked rows after the stock one, got %u rows", g_nrows);
    CHECK(MEM32(row_slot(g_rows[1], 0xC2EBE7D0u)) == 2u && MEM32(row_slot(g_rows[1], 0xFA64F957u)) == 13005u &&
              MEM32(row_slot(g_rows[2], 0xFA64F957u)) == 14370u,
          "locked rows carry the marker and the key, in map order");
    CHECK(!row_slot(g_rows[0], 0xC2EBE7D0u), "stock row untouched");
    CHECK(sc3k_rewards_grey_rows(0x62E92553u) && !sc3k_rewards_grey_rows(0x22E92581u), "grey in rewards mode only");

    const char *t = describe(1);
    CHECK(!strcmp(t, "Still needed: population 500,000 (now 151,294), year 2050 (now 2032)."), "%s", t);
    CHECK(g_labels[0].colour == 0x60609Fu && g_labels[1].colour == 0x60609Fu && g_labels[2].colour == 0x60609Fu,
          "locked row is grey");
    CHECK(select_row(0) == 1 && MEM8(g_dialog + 0x29u) == 1 && g_ok_on == 1 && g_labels[0].colour == 0x123456u,
          "an open row can be placed and gets its colours back");
    t = describe(2);
    CHECK(!strcmp(t, "A petition brings this reward. Accept it to unlock it."), "%s", t);
    CHECK(!select_row(3), "index past the end is stock");
    CHECK(!memcmp(before, hle_ptr(big), sizeof before), "reward state never changes");

    sc3k_rewards_set(0, 0);
    CHECK(select_row(1) == 1 && MEM8(g_dialog + 0x29u) == 0, "switching off keeps an open dialog's rows locked");
    g_calls = 0;
    open_dialog(1);
    CHECK(g_nrows == 1 && !g_calls && !sc3k_rewards_grey_rows(0x62E92553u), "off again: stock list");

    g_preset_state = 1;
    sc3k_rewards_set(1, 1);
    open_dialog(0);
    CHECK(g_nrows == 3 && MEM32(row_slot(g_rows[0], 0xC2EBE7D0u)) == 2u, "an existing uint is overwritten");
    g_preset_state = 0;
    SAYS(describe(1), "Secret reward: turn down the deal in the \"Game215\" petition");
    sc3k_rewards_set(1, 0);

    open_dialog(1);
    CHECK(g_nrows == 3, "secret stays hidden by default");
    g_nrows = 1;
    CHECK(!select_row(0), "a list without locked rows is stock");
    MEM32(g_dialog + 0x24u) = 0x22E92581u;
    CHECK(!select_row(0), "landmark mode is stock");
    MEM32(g_dialog + 0x24u) = 0x62E92553u;
}

static void test_conditions(void) {
    const char *t = only(14370, 200000, 0, 140, 0, 0);
    SAYS(t, "population 200,000 (now 151,294). Then accept the petition that arrives.");
    SAYS(only(5, 1, 0, 0, 0, 0), "no unlock rule");
    SAYS(only(10110, 1, 0, 1, 0, 0), "next review");
    SAYS(only(1002, 200000, 0, 10, 1, 0), "population 200,000 (now 151,294).");
    MEM32(g_adv + 0x1F0u) = 40000u;
    SAYS(only(1002, 1, 0, 10, 1, 0), "more than $50,000 in the treasury (now 40,000).");
    MEM32(g_adv + 0x1F0u) = 102174u;
    SAYS(only(13871, 0, 0, 151, 1, 0), "education above 105 (now 102), the Game122 ordinance.");
    SAYS(only(13872, 80000, 1975, 142, 1, 0), "life expectancy above 70 (now 60). Then");
    SAYS(only(13874, 0, 2050, 132, 1, 0), "year 2050 (now 2032), education above 135 (now 102).");
    SAYS(only(12350, 350000, 0, 150, 1, 0), "more than 50 airport buildings (now 0)");
    SAYS(only(14003, 0, 0, 136, 1, 0), "more than 35 parks (now 12)");
    SAYS(only(14550, 15000, 0, 139, 1, 0), "Game356 15,000 (now 900)");
    SAYS(only(14325, 80000, 0, 141, 1, 0), "more than 5 airport buildings (now 0), the Game148 ordinance.");
    SAYS(only(20001, 5000, 0, 300, 1, 0), "a date from July to September (now May)");
    g_country = 34;
    SAYS(only(20001, 5000, 0, 300, 1, 0), "not offered in this edition");
    g_country = 1, g_holidays = 0;
    SAYS(only(20002, 500000, 0, 303, 1, 0),
         "holiday features turned on, population 500,000 (now 151,294), a date from September to November (now May), "
         "more than 29 parks (now 12).");
    g_holidays = 1;
    SAYS(only(99, 0, 0, 7, 1, 0), "no unlock rule");

    new_city();
    reward(11001, 0, 0, 143, 1, 0);
    const uint32_t base = reward(11002, 75000, 0, 205, 0, 0);
    open_dialog(0);
    SAYS(describe(0), "Army Base built in the city. Then accept");
    MEM8(base + 0x25u) = 1;
    SAYS(describe(0), "A petition brings this reward");

    SAYS(only(19003, 0, 0, 0, 0, 1),
         "under $1,500 for 3 months (now $102,174), from the year 1915, while the Game121 ordinance is on. Accepting");
    g_gambling = 1;
    t = only(19003, 0, 0, 0, 0, 1);
    CHECK(!strstr(t, "ordinance"), "%s", t);
    g_gambling = 0;
    MEM32(g_adv + 0x204u) = 1933u;
    SAYS(only(19002, 0, 0, 0, 0, 1), "from the year 1970 (now 1933). Accepting");
    MEM32(g_adv + 0x204u) = 2032u;
    SAYS(only(19010, 0, 0, 0, 0, 1), "it arrives as a petition");
    g_no_resources = 1;
    SAYS(only(13871, 0, 0, 151, 1, 0), "the Pro-Reading ordinance");
    g_no_resources = 0;
}

static void test_malformed(void) {
    const uint32_t adv = g_adv;
    static const uint32_t junk[3] = {0u, 0x00000010u, 0xFFFFFFF0u};
    for (int i = 0; i < 3; i++) {
        g_nrows = 0, g_adv = junk[i];
        fill();
        CHECK(!g_nrows, "advisor 0x%08X adds nothing", junk[i]);
        g_adv = adv;
        MEM32(adv + 0xB0u) = junk[i];
        fill();
        CHECK(!g_nrows, "map head 0x%08X adds nothing", junk[i]);
    }

    new_city();
    reward(10110, 500000, 0, 1, 0, 0);
    MEM32(g_last_node + 0x14u) = 0xFFFFFFF0u; /* item pointer */
    reward(10120, 500000, 0, 4, 0, 0);
    const uint32_t bad_vt = galloc(0x80);
    memcpy(hle_ptr(bad_vt), hle_ptr(g_item_vt), 0x80);
    MEM32(bad_vt + 0x28u) = MVA(M_IT_BAD); /* a getter returning a bad pointer */
    const uint32_t broken = reward(13005, 500000, 0, 4, 0, 0);
    MEM32(broken) = bad_vt;
    reward(14150, 500000, 0, 7, 0, 0);
    g_nrows = 0;
    fill();
    CHECK(g_nrows == 2, "damaged rewards are skipped, got %u", g_nrows);

    new_city();
    reward(10110, 500000, 0, 1, 0, 0);
    MEM32(g_last_node + 0xCu) = g_last_node; /* a cycle */
    g_nrows = 0;
    MEM32(g_catalog) = 0;
    fill();
    CHECK(!g_nrows, "a catalog without methods adds nothing");

    new_city();
    reward(10110, 500000, 0, 1, 0, 0);
    g_catalog = OBJECT(4, {{0x1C, M_NEW_ROW}, {0x18, M_ADD_ROW}});
    g_nrows = 0;
    fill();
    MEM32(adv + 0xB0u) = 0; /* the map is gone by the time the row is selected */
    SAYS(describe(0), "Not available yet.");
    mach_enter();
    CHECK(!sc3k_rewards_select(0xFFFFFFF0u, g_list) && !sc3k_rewards_select(g_dialog, 0), "bad dialog or list");
    mach_leave();
    MEM32(g_dialog + 0x2Cu) = 0xFFFFFFFFu;
    CHECK(!select_row(0xFFFFFFFFu), "bad index is stock");
}

int main(void) {
    hle_mem_init();
    build_world();
    test_off();
    test_list();
    test_conditions();
    test_malformed();
    printf("selftest_rewards: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
