/* Adapted from nanofives/sc3kre re/harness/src/sc3resize_rewlock.c and sc3resize_lmlock.c (MIT). */
/* Locked rewards in the Rewards and Opportunities window: rows the player cannot have yet follow the open ones,
 * greyed, and show what is still missing. Nothing here writes reward or city state. The hooks run on the guest
 * thread inside lifted code; guest data is treated as untrusted, and anything unexpected leaves stock behaviour.
 * Addresses are dense-rebased VAs (SIMADV 0x00820000, SIMUI 0x00C10000). */
#include "sc3k_mods.h"

#include "sc3k_guest_call.h"
#include "win32hle.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* SIMUI: GZ string ctor/dtor, resource key ctor/load/dtor, attribute cache, default colour scheme */
#define VA_STR_CTOR 0x00C15EB6u
#define VA_STR_DTOR 0x00C16057u
#define VA_RES_CTOR 0x00C9EBBDu
#define VA_RES_LOAD 0x00C9EBF9u
#define VA_RES_DTOR 0x00C9EBEAu
#define VA_ATTRIBS 0x00C9E985u
#define VA_COLOURS 0x00C95065u
/* SIMADV: the date class and the city/preferences accessors its own unlock test (0x0082A324) uses */
#define VA_DATE_CTOR 0x00847D49u
#define VA_DATE_MONTH 0x00847F32u
#define VA_CITY 0x00849ECDu
#define VA_PREFS 0x00849F6Eu

#define MODE_REWARDS 0x62E92553u
#define PROP_STATE 0xC2EBE7D0u /* item uint; the row builder greys a row whose value is not 0 */
#define PROP_KEY0 0xBA64F91Eu
#define PROP_KEY1 0xFA64F93Au
#define PROP_KEY2 0xFA64F957u
#define PROP_TEXT 0x02EBE76Bu
#define PROP_NAME 0x02EBE7CBu
#define STATE_LOCKED 2u

/* reward item getters: each returns the address of one field */
enum {
    IT_NAME = 0x10,
    IT_TEXT = 0x20,
    IT_KEY = 0x28,
    IT_POP = 0x34,
    IT_YEAR = 0x38,
    IT_PETITION = 0x3C,
    IT_UNLOCKED = 0x40,
    IT_PLACED = 0x44,
    IT_OWN_RULE = 0x48,
    IT_DEAL = 0x4C,
};

#define ADV_BYTES 0x314u
#define MAX_REWARDS 512u
#define TREE_DEPTH 64
#define TYPE_CASTLE 19999u

enum {
    T_POP,
    T_YEAR,
    T_FUNDS,
    T_EDUCATION,
    T_LIFE,
    T_AIRPORTS,
    T_PARKS,
    T_AMOUNT,
    T_ORDINANCE,
    T_IN_CITY,
    T_HOLIDAYS,
    T_MONTHS,
    T_NOW,
    T_NEEDS,
    T_NEEDS_END,
    T_THEN_PETITION,
    T_PETITION_DUE,
    T_REVIEW,
    T_NEVER,
    T_COUNTRY,
    T_SECRET,
    T_DEAL,
    T_DEAL_NOW,
    T_DEAL_YEAR,
    T_DEAL_ORDINANCE,
    T_DEAL_END,
    T_DEAL_ANY,
    T_LOCKED,
    T_INDUSTRY,
    T_PRO_READING,
    T_TOURISM,
    T_GAMBLING,
    T_HEADING,
    T_MONTH1, /* ... December */
    T_COUNT = T_MONTH1 + 12,
};

/* Every string the player reads from us, in one table so it can be translated. */
static const char *const k_text[T_COUNT] = {
    [T_POP] = "population %s",
    [T_YEAR] = "year %s",
    [T_FUNDS] = "more than $%s in the treasury",
    [T_EDUCATION] = "education above %s",
    [T_LIFE] = "life expectancy above %s",
    [T_AIRPORTS] = "more than %s airport buildings",
    [T_PARKS] = "more than %s parks",
    [T_AMOUNT] = "%s %s",
    [T_ORDINANCE] = "the %s ordinance",
    [T_IN_CITY] = "%s built in the city",
    [T_HOLIDAYS] = "holiday features turned on",
    [T_MONTHS] = "a date from %s to %s",
    [T_NOW] = " (now %s)",
    [T_NEEDS] = "Still needed:",
    [T_NEEDS_END] = ".",
    [T_THEN_PETITION] = " Then accept the petition that arrives.",
    [T_PETITION_DUE] = "A petition brings this reward. Accept it to unlock it.",
    [T_REVIEW] = "The City Planner unlocks this at the next review.",
    [T_NEVER] = "This reward has no unlock rule in this game.",
    [T_COUNTRY] = "This reward is not offered in this edition of the game.",
    [T_SECRET] = "Secret reward: turn down the deal in the \"%s\" petition, then type the codeword you are given.",
    [T_DEAL] = "Business deal: offered after the treasury stays under $%s for 3 months",
    [T_DEAL_NOW] = " (now $%s)",
    [T_DEAL_YEAR] = ", from the year %s",
    [T_DEAL_ORDINANCE] = ", while the %s ordinance is on",
    [T_DEAL_END] = ". Accepting it unlocks the reward.",
    [T_DEAL_ANY] = "Business deal: it arrives as a petition, and accepting it unlocks the reward.",
    [T_LOCKED] = "Not available yet.",
    [T_INDUSTRY] = "Industry",
    [T_PRO_READING] = "Pro-Reading",
    [T_TOURISM] = "Tourist Promotion",
    [T_GAMBLING] = "Legalized Gambling",
    [T_HEADING] = "Local Fundraising",
    [T_MONTH1] = "January",
    "February",
    "March",
    "April",
    "May",
    "June",
    "July",
    "August",
    "September",
    "October",
    "November",
    "December",
};

#define OPT_LOCKED 1u
#define OPT_SECRET 2u
static atomic_uint g_options;
static uint32_t g_adv, g_adv_vt, g_rows; /* guest thread only: the advisor and row count of the last fill */

void sc3k_rewards_set(int show_locked, int show_secret) {
    atomic_store_explicit(&g_options, (show_locked ? OPT_LOCKED : 0u) | (show_secret ? OPT_SECRET : 0u),
                          memory_order_relaxed);
}

/* ---- guarded guest access ---- */

static int readable(uint32_t va, uint32_t bytes) {
    return va && hle_vm_readable_bytes(va) >= bytes;
}

static uint32_t peek32(uint32_t va) {
    return readable(va, 4u) ? MEM32(va) : 0u;
}

static uint32_t vcall(uint32_t obj, uint32_t slot, int nargs, const uint32_t *args) {
    const uint32_t vt = peek32(obj);
    const uint32_t fn = vt ? peek32(vt + slot) : 0u;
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

/* Scratch objects live on the guest stack, above anything a nested guest call pushes. */
static uint32_t frame_push(uint32_t bytes) {
    g_esp -= (bytes + 15u) & ~15u;
    for (uint32_t i = 0; i < bytes; i++)
        MEM8(g_esp + i) = 0;
    return g_esp;
}

static void copy_guest_text(uint32_t begin, uint32_t end, char *out, size_t cap) {
    size_t n = 0;
    if (end > begin && readable(begin, end - begin))
        for (; n + 1 < cap && begin + n < end && MEM8(begin + (uint32_t)n); n++)
            out[n] = (char)MEM8(begin + (uint32_t)n);
    out[n] = 0;
}

/* A record of the game's loaded language, so names match what the rest of the game calls them. */
static void game_string(uint32_t id, uint32_t group, int fallback, char *out, size_t cap) {
    const uint32_t sp = g_esp;
    const uint32_t key = frame_push(0x20), str = frame_push(0x20), args[2] = {id, group};
    out[0] = 0;
    if (sc3k_guest_call(VA_RES_CTOR, key, 2, args)) {
        sc3k_guest_call(VA_RES_LOAD, key, 1, &str);
        copy_guest_text(MEM32(str + 4u), MEM32(str + 8u), out, cap);
        if (MEM32(str)) sc3k_guest_call(VA_STR_DTOR, str, 0, NULL);
        sc3k_guest_call(VA_RES_DTOR, key, 0, NULL);
    }
    g_esp = sp;
    if (!out[0]) snprintf(out, cap, "%s", k_text[fallback]);
}

/* The building name the game shows for a reward's (type, group, instance) key. */
static int building_name(uint32_t key_va, char *out, size_t cap) {
    out[0] = 0;
    const uint32_t cache = sc3k_guest_call(VA_ATTRIBS, 0, 0, NULL);
    if (!cache || !readable(key_va, 12u)) return 0;
    const uint32_t sp = g_esp;
    const uint32_t slot = frame_push(4), str = frame_push(0x20);
    if ((vcall2(cache, 0x18, key_va, slot) & 0xFFu) && MEM32(slot)) {
        sc3k_guest_call(VA_STR_CTOR, str, 0, NULL);
        vcall1(MEM32(slot), 0x3C, str);
        copy_guest_text(MEM32(str + 4u), MEM32(str + 8u), out, cap);
        sc3k_guest_call(VA_STR_DTOR, str, 0, NULL);
        vcall0(MEM32(slot), 0x08);
    }
    g_esp = sp;
    return out[0] != 0;
}

static void set_label(uint32_t label, const char *text) {
    const uint32_t len = (uint32_t)strlen(text) + 1u, sp = g_esp;
    const uint32_t str = frame_push(0x20), chars = frame_push(len);
    for (uint32_t i = 0; i < len; i++)
        MEM8(chars + i) = (uint8_t)text[i];
    sc3k_guest_call(VA_STR_CTOR, str, 0, NULL);
    vcall1(str, 0x10, chars);
    vcall1(label, 0x10, str);
    sc3k_guest_call(VA_STR_DTOR, str, 0, NULL);
    g_esp = sp;
}

/* ---- the reward map (SGI red-black tree: +4 parent, +8 left, +0xc right, +0x10 type, +0x14 item) ---- */

static uint32_t tree_next(uint32_t n) {
    uint32_t next = peek32(n + 0xCu);
    if (next) {
        for (int i = 0; i < TREE_DEPTH && peek32(next + 8u); i++)
            next = peek32(next + 8u);
        return next;
    }
    uint32_t p = peek32(n + 4u);
    for (int i = 0; i < TREE_DEPTH && p && n == peek32(p + 0xCu); i++)
        n = p, p = peek32(p + 4u);
    return peek32(n + 0xCu) != p ? p : n;
}

/* Visits at most MAX_REWARDS nodes; returns the next one, or 0 at the end or on a damaged tree. */
static uint32_t reward_after(uint32_t head, uint32_t node, uint32_t *budget) {
    const uint32_t n = node ? tree_next(node) : peek32(head + 8u);
    if (!n || n == head || !*budget || !readable(n, 0x18u)) return 0;
    --*budget;
    return n;
}

typedef struct {
    uint32_t type, key, text, name, pop, year, petition;
    uint8_t unlocked, placed, own_rule, deal;
} reward_t;

static uint32_t item_field(uint32_t item, uint32_t slot, uint32_t bytes, int *ok) {
    const uint32_t p = vcall0(item, slot);
    if (!readable(p, bytes)) *ok = 0;
    return *ok ? p : 0u;
}

static int read_reward(uint32_t node, reward_t *r) {
    const uint32_t item = MEM32(node + 0x14u);
    int ok = readable(item, 4u);
    memset(r, 0, sizeof *r);
    r->type = MEM32(node + 0x10u);
    const uint32_t placed = item_field(item, IT_PLACED, 1, &ok), unlocked = item_field(item, IT_UNLOCKED, 1, &ok);
    const uint32_t own = item_field(item, IT_OWN_RULE, 1, &ok), deal = item_field(item, IT_DEAL, 1, &ok);
    const uint32_t pop = item_field(item, IT_POP, 4, &ok), year = item_field(item, IT_YEAR, 4, &ok);
    const uint32_t petition = item_field(item, IT_PETITION, 4, &ok);
    r->key = item_field(item, IT_KEY, 12, &ok);
    r->text = item_field(item, IT_TEXT, 4, &ok);
    r->name = item_field(item, IT_NAME, 4, &ok);
    if (!ok) return 0;
    r->placed = MEM8(placed), r->unlocked = MEM8(unlocked), r->own_rule = MEM8(own), r->deal = MEM8(deal);
    r->pop = MEM32(pop), r->year = MEM32(year), r->petition = MEM32(petition);
    return 1;
}

static int find_reward(uint32_t adv, const uint32_t key[3], uint32_t type, reward_t *r) {
    const uint32_t head = peek32(adv + 0xB0u);
    uint32_t budget = MAX_REWARDS;
    for (uint32_t n = reward_after(head, 0, &budget); n; n = reward_after(head, n, &budget)) {
        if ((type && MEM32(n + 0x10u) != type) || !read_reward(n, r)) continue;
        if (!key || (MEM32(r->key) == key[0] && MEM32(r->key + 4u) == key[1] && MEM32(r->key + 8u) == key[2])) return 1;
    }
    return 0;
}

/* ---- what is still missing ---- */

typedef struct {
    char s[512];
    size_t len;
    int unmet;
} text_t;

__attribute__((format(printf, 2, 3))) static void put(text_t *t, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(t->s + t->len, sizeof t->s - t->len, fmt, ap);
    va_end(ap);
    if (n > 0) t->len = (size_t)n < sizeof t->s - t->len ? t->len + (size_t)n : sizeof t->s - 1;
}

/* 12345 -> "12,345"; years and ratings are printed plain */
static void group_digits(char out[32], int64_t v) {
    char raw[24];
    const int n = snprintf(raw, sizeof raw, "%llu", (unsigned long long)(v < 0 ? 0u - (uint64_t)v : (uint64_t)v));
    int j = 0;
    if (v < 0) out[j++] = '-';
    for (int i = 0; i < n; i++) {
        out[j++] = raw[i];
        if (i < n - 1 && (n - i - 1) % 3 == 0) out[j++] = ',';
    }
    out[j] = 0;
}

static void unmet(text_t *t, const char *what, const char *now) {
    put(t, "%s%s", t->unmet++ ? ", " : " ", what);
    if (now) put(t, k_text[T_NOW], now);
}

static void unmet_number(text_t *t, int id, int64_t need, int64_t have, int grouped) {
    char a[32], h[32], what[96];
    if (grouped)
        group_digits(a, need), group_digits(h, have);
    else
        snprintf(a, sizeof a, "%lld", (long long)need), snprintf(h, sizeof h, "%lld", (long long)have);
    snprintf(what, sizeof what, k_text[id], a);
    unmet(t, what, h);
}

static void unmet_named(text_t *t, int id, const char *name) {
    char what[160];
    snprintf(what, sizeof what, k_text[id], name);
    unmet(t, what, NULL);
}

static void unmet_ordinance(text_t *t, uint32_t string_id, int fallback) {
    char name[96];
    game_string(string_id, 0xC29A6083u, fallback, name, sizeof name);
    unmet_named(t, T_ORDINANCE, name);
}

static void unmet_pop_year(text_t *t, uint32_t adv, const reward_t *r) {
    const uint32_t pop = MEM32(adv + 0x1F8u), year = MEM32(adv + 0x204u);
    if (r->pop > pop) unmet_number(t, T_POP, r->pop, pop, 1);
    if (r->year > year) unmet_number(t, T_YEAR, r->year, year, 0);
}

/* the National Park and Lighthouse rows test last month's industrial supply where others test population */
static void unmet_industry(text_t *t, uint32_t adv, const reward_t *r) {
    const uint32_t have = MEM32(adv + 0x1BCu), year = MEM32(adv + 0x204u);
    if (r->pop > have) {
        char name[64], need[32], now[32], what[128];
        game_string(356u, 0x029541F4u, T_INDUSTRY, name, sizeof name);
        group_digits(need, r->pop), group_digits(now, have);
        snprintf(what, sizeof what, k_text[T_AMOUNT], name, need);
        unmet(t, what, now);
    }
    if (r->year > year) unmet_number(t, T_YEAR, r->year, year, 0);
}

static void unmet_above(text_t *t, int id, int32_t have, int32_t threshold) {
    if (have <= threshold) unmet_number(t, id, threshold, have, id == T_PARKS || id == T_AIRPORTS);
}

static uint32_t game_month(uint32_t adv) {
    const uint32_t sp = g_esp;
    const uint32_t date = frame_push(0x10), args[2] = {MEM32(adv + 0x200u), MEM32(adv + 0x204u)};
    sc3k_guest_call(VA_DATE_CTOR, date, 2, args);
    const uint32_t month = sc3k_guest_call(VA_DATE_MONTH, date, 0, NULL);
    g_esp = sp;
    return month;
}

static const char *month_name(uint32_t month) {
    return month >= 1u && month <= 12u ? k_text[T_MONTH1 + month - 1u] : "?";
}

/* Haunted House and Skating Rink: holiday features, population and a season */
static void unmet_holiday(text_t *t, uint32_t adv, const reward_t *r, uint32_t first, uint32_t last) {
    const uint32_t city = sc3k_guest_call(VA_CITY, 0, 0, NULL), pop = MEM32(adv + 0x1F8u), month = game_month(adv);
    if ((vcall0(city, 0x40) & 0xFFu) != 1u) unmet(t, k_text[T_HOLIDAYS], NULL);
    if (r->pop > pop) unmet_number(t, T_POP, r->pop, pop, 1);
    if (month < first || month > last) {
        char what[96];
        snprintf(what, sizeof what, k_text[T_MONTHS], month_name(first), month_name(last));
        unmet(t, what, month_name(month));
    }
}

static int country_excluded(void) {
    const uint32_t country = vcall0(sc3k_guest_call(VA_PREFS, 0, 0, NULL), 0x7C);
    return country == 30u || country == 31u || country == 32u || country == 34u || country == 49u;
}

/* The rows with a rule of their own (0x0082A3D8); 0 when the game has none for this type. */
static int unmet_own_rule(text_t *t, uint32_t adv, const reward_t *r) {
    switch (r->type) {
    case 1002: { /* Stock Exchange */
        unmet_pop_year(t, adv, r);
        const int64_t funds = (int64_t)((uint64_t)MEM32(adv + 0x1F4u) << 32 | MEM32(adv + 0x1F0u));
        const int64_t need = (int64_t)((uint64_t)MEM32(adv + 0xE4u) << 32 | MEM32(adv + 0xE0u));
        if (funds <= need) unmet_number(t, T_FUNDS, need, funds, 1);
        return 1;
    }
    case 11001: { /* Defense Contractor: the Military Base stands */
        reward_t base;
        unmet_pop_year(t, adv, r);
        const int found = find_reward(adv, NULL, 11002u, &base);
        if (!found || base.placed != 1u) {
            char name[96];
            if (!found || !building_name(base.key, name, sizeof name)) snprintf(name, sizeof name, "11002");
            unmet_named(t, T_IN_CITY, name);
        }
        return 1;
    }
    case 12350: /* Spaceport */
        unmet_pop_year(t, adv, r);
        unmet_above(t, T_AIRPORTS, (int32_t)MEM32(adv + 0x21Cu), (int32_t)MEM32(adv + 0xD0u));
        return 1;
    case 13871: /* University */
        unmet_pop_year(t, adv, r);
        unmet_above(t, T_EDUCATION, MEM8(adv + 0x1FCu), MEM8(adv + 0xD6u));
        if (!MEM8(adv + 0x1ACu)) unmet_ordinance(t, 122u, T_PRO_READING);
        return 1;
    case 13872: /* Medical Research */
        unmet_pop_year(t, adv, r);
        unmet_above(t, T_LIFE, MEM8(adv + 0x1FDu), MEM8(adv + 0xD4u));
        return 1;
    case 13874: /* Research and Development */
        unmet_pop_year(t, adv, r);
        unmet_above(t, T_EDUCATION, MEM8(adv + 0x1FCu), MEM8(adv + 0xD5u));
        return 1;
    case 14003: /* National Park */
        unmet_industry(t, adv, r);
        unmet_above(t, T_PARKS, (int32_t)MEM32(adv + 0x230u), (int32_t)MEM32(adv + 0xCCu));
        return 1;
    case 14325: /* Theme Park */
        unmet_pop_year(t, adv, r);
        unmet_above(t, T_AIRPORTS, (int32_t)MEM32(adv + 0x21Cu), 5);
        if (!MEM8(adv + 0x1AAu)) unmet_ordinance(t, 148u, T_TOURISM);
        return 1;
    case 14550: /* Lighthouse */
        unmet_industry(t, adv, r);
        return 1;
    case 20001: /* Haunted House */
        unmet_holiday(t, adv, r, 7u, 9u);
        return 1;
    case 20002: /* Skating Rink */
        unmet_holiday(t, adv, r, 9u, 11u);
        unmet_above(t, T_PARKS, (int32_t)MEM32(adv + 0x230u), 29);
        return 1;
    default:
        return 0;
    }
}

/* Business deals are offered by the Budget advisor; the years and treasury floor are the shipped tuning. */
static void deal_text(text_t *t, uint32_t adv, uint32_t type) {
    const uint32_t from = type == 19001u   ? 1950u
                          : type == 19002u ? 1970u
                          : type == 19003u ? 1915u
                          : type == 19004u ? 1900u
                                           : 0u;
    if (type == TYPE_CASTLE) {
        char heading[120];
        game_string(215u, 0xC26DD29Bu, T_HEADING, heading, sizeof heading);
        put(t, k_text[T_SECRET], heading);
        return;
    }
    if (!from) {
        put(t, "%s", k_text[T_DEAL_ANY]);
        return;
    }
    const int64_t funds = (int64_t)((uint64_t)MEM32(adv + 0x1F4u) << 32 | MEM32(adv + 0x1F0u));
    const uint32_t year = MEM32(adv + 0x204u);
    char number[32], now[16];
    group_digits(number, 1500);
    put(t, k_text[T_DEAL], number);
    if (funds >= 1500) {
        group_digits(number, funds);
        put(t, k_text[T_DEAL_NOW], number);
    }
    snprintf(number, sizeof number, "%u", from);
    put(t, k_text[T_DEAL_YEAR], number);
    if (from > year) {
        snprintf(now, sizeof now, "%u", year);
        put(t, k_text[T_NOW], now);
    }
    /* the Casino also needs Legalized Gambling */
    if (type == 19003u && (vcall1(peek32(adv + 0x2DCu), 0x0C, 0xA0D07129u) & 0xFFu) != 1u) {
        char name[96];
        game_string(121u, 0xC29A6083u, T_GAMBLING, name, sizeof name);
        put(t, k_text[T_DEAL_ORDINANCE], name);
    }
    put(t, "%s", k_text[T_DEAL_END]);
}

/* rewards the City Planner unlocks outright (0x0082A7FA); the others raise their petition */
static int unlocks_directly(uint32_t type) {
    return type == 1002u || type == 10110u || type == 10120u || type == 13005u || type == 13871u || type == 14150u ||
           type == 14170u;
}

static void locked_text(text_t *t, uint32_t adv, const reward_t *r) {
    memset(t, 0, sizeof *t);
    if (r->deal || r->type == TYPE_CASTLE) {
        deal_text(t, adv, r->type);
        return;
    }
    if (r->own_rule == 1u && r->type == 20001u && country_excluded()) {
        put(t, "%s", k_text[T_COUNTRY]);
        return;
    }
    const int petition = !unlocks_directly(r->type);
    put(t, "%s", k_text[T_NEEDS]);
    int known = 1;
    if (r->own_rule == 1u)
        known = unmet_own_rule(t, adv, r);
    else {
        known = !petition || r->petition;
        unmet_pop_year(t, adv, r);
    }
    if (known && t->unmet) {
        put(t, "%s%s", k_text[T_NEEDS_END], petition ? k_text[T_THEN_PETITION] : "");
        return;
    }
    t->len = 0;
    put(t, "%s", k_text[!known ? T_NEVER : petition ? T_PETITION_DUE : T_REVIEW]);
}

/* ---- the list ---- */

/* SetUint inserts and keeps an existing key, so an existing value is written through its variant. */
static void set_item_uint(uint32_t item, uint32_t prop, uint32_t value) {
    const uint32_t sp = g_esp;
    const uint32_t holder = frame_push(4), variant = frame_push(4);
    if (vcall2(item, 0x0C, prop, holder) & 0xFFu) {
        vcall1(MEM32(holder), 0x10, variant);
        const uint32_t p = vcall0(MEM32(variant), 0xAC);
        if (readable(p, 4u)) MEM32(p) = value;
    } else {
        vcall2(item, 0x24, prop, value);
    }
    g_esp = sp;
}

static uint32_t item_uint(uint32_t item, uint32_t prop) {
    return vcall1(item, 0x30, prop);
}

/* one row, built the way the stock fill 0x0082B1DD builds its rows */
static int add_row(uint32_t catalog, const reward_t *r) {
    const uint32_t row = vcall0(catalog, 0x1C);
    if (!readable(row, 4u)) return 0;
    vcall2(row, 0x18, PROP_TEXT, r->text);
    vcall2(row, 0x24, PROP_KEY0, MEM32(r->key));
    vcall2(row, 0x24, PROP_KEY1, MEM32(r->key + 4u));
    vcall2(row, 0x24, PROP_KEY2, MEM32(r->key + 8u));
    vcall2(row, 0x18, PROP_NAME, r->name);
    set_item_uint(row, PROP_STATE, STATE_LOCKED);
    vcall1(catalog, 0x18, row);
    return 1;
}

void sc3k_rewards_fill(uint32_t adv, uint32_t catalog) {
    const unsigned options = atomic_load_explicit(&g_options, memory_order_relaxed);
    g_rows = 0;
    if (!(options & OPT_LOCKED) || !readable(adv, ADV_BYTES) || !readable(catalog, 4u)) return;
    const uint32_t head = MEM32(adv + 0xB0u), lock = MEM32(adv + 0x310u);
    if (!readable(head, 0x10u)) return;
    g_adv = adv, g_adv_vt = MEM32(adv);
    vcall0(lock, 0x04);
    uint32_t budget = MAX_REWARDS;
    for (uint32_t n = reward_after(head, 0, &budget); n; n = reward_after(head, n, &budget)) {
        reward_t r;
        if (!read_reward(n, &r) || r.placed || r.unlocked == 1u || (MEM8(adv + 0x30Du) && !r.deal)) continue;
        if (r.type == TYPE_CASTLE && !(options & OPT_SECRET)) continue;
        g_rows += (uint32_t)add_row(catalog, &r);
    }
    vcall0(lock, 0x08);
}

int sc3k_rewards_grey_rows(uint32_t mode) {
    return mode == MODE_REWARDS && g_rows;
}

static void enable_ok(uint32_t obj, uint32_t on) {
    vcall2(vcall0(MEM32(obj + 0x64u), 0x1C), 0xF4, 2u, on);
    MEM8(obj + 0x29u) = (uint8_t)on; /* double click and Enter place the selection only while this is set */
}

static void colour_labels(uint32_t obj, uint32_t colour) {
    static const uint8_t label_at[3] = {0x44, 0x4C, 0x50};
    for (int i = 0; i < 3; i++)
        vcall1(MEM32(obj + label_at[i]), 0x24, colour);
}

static uint32_t default_colour(void) {
    const uint32_t scheme = sc3k_guest_call(VA_COLOURS, 0, 0, NULL);
    const uint32_t entry = vcall1(scheme, 0x14, 0);
    return entry ? vcall0(entry, 0x2C) : 0u;
}

static void describe_row(uint32_t obj, uint32_t row) {
    const uint32_t key[3] = {item_uint(row, PROP_KEY0), item_uint(row, PROP_KEY1), item_uint(row, PROP_KEY2)};
    reward_t r;
    text_t t;
    if (readable(g_adv, ADV_BYTES) && MEM32(g_adv) == g_adv_vt && find_reward(g_adv, key, 0, &r))
        locked_text(&t, g_adv, &r);
    else
        snprintf(t.s, sizeof t.s, "%s", k_text[T_LOCKED]);
    set_label(MEM32(obj + 0x54u), t.s);
}

/* Replaces the stock "a row can be placed" step of the Rewards list. 0 leaves the stock instructions to run. */
int sc3k_rewards_select(uint32_t obj, uint32_t list) {
    if (!g_rows || !readable(obj, 0x68u) || MEM32(obj + 0x24u) != MODE_REWARDS || !readable(list, 4u)) return 0;
    const uint32_t count = vcall0(obj, 0x10), index = MEM32(obj + 0x2Cu);
    if (index >= count || count > 2u * MAX_REWARDS) return 0;
    const uint32_t row = vcall1(list, 0x18, index);
    if (!readable(row, 4u)) return 0;
    const int locked = item_uint(row, PROP_STATE) == STATE_LOCKED;
    int ours = locked;
    for (uint32_t i = 0; i < count && !ours; i++)
        ours = item_uint(vcall1(list, 0x18, i), PROP_STATE) == STATE_LOCKED;
    if (!ours) return 0;
    if (!locked) {
        enable_ok(obj, 1u);
        colour_labels(obj, default_colour());
        return 1;
    }
    enable_ok(obj, 0u);
    const uint32_t window = vcall0(MEM32(obj + 0x34u), 0x0C), rgb[3] = {0x60u, 0x60u, 0x9Fu};
    colour_labels(obj, vcall(window, 0x184, 3, rgb)); /* the grey of a placed landmark's row */
    describe_row(obj, row);
    return 1;
}
