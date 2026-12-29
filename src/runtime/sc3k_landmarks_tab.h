/* Adapted from nanofives/sc3kre re/harness/src/sc3resize_lmbuff_tab.h, re/tools/lmbuff_pack.py (MIT). */
#ifndef SC3K_LANDMARKS_TAB_H
#define SC3K_LANDMARKS_TAB_H

#include <stdint.h>

/* Exemplar {0x207EDC0E, group, instance} of every stock and Maxis-pack landmark. category 1..9 = worship,
 * government, culture, tower, business, palace, monument, square, venue; size 1..5 = visual volume class. */
typedef struct {
    uint32_t group, instance;
    uint8_t category, size;
} lm_key_t;

static const lm_key_t k_lm_keys[] = {
    {0x57Eu, 9500u, 2, 4},      {0x57Eu, 9501u, 6, 3},      {0x57Eu, 9502u, 5, 5},      {0x57Eu, 9507u, 4, 2},
    {0x57Eu, 9508u, 3, 4},      {0x57Eu, 9510u, 3, 2},      {0x57Eu, 9511u, 3, 4},      {0x57Eu, 9514u, 2, 5},
    {0x57Eu, 9516u, 5, 5},      {0x57Eu, 9518u, 5, 5},      {0x57Eu, 9519u, 5, 5},      {0x57Eu, 9521u, 9, 5},
    {0x57Eu, 9522u, 7, 2},      {0x57Eu, 9523u, 3, 3},      {0x57Eu, 9524u, 2, 4},      {0x57Eu, 9526u, 8, 1},
    {0x57Eu, 9528u, 7, 3},      {0x57Eu, 9529u, 4, 5},      {0x57Eu, 9531u, 5, 5},      {0x57Eu, 9533u, 1, 3},
    {0x57Eu, 9537u, 6, 4},      {0x57Eu, 9538u, 8, 2},      {0x57Eu, 9539u, 1, 3},      {0x57Eu, 9543u, 2, 2},
    {0x57Eu, 9546u, 1, 3},      {0x57Eu, 9547u, 4, 4},      {0x57Eu, 9548u, 1, 4},      {0x57Eu, 9552u, 2, 3},
    {0x57Eu, 9555u, 2, 4},      {0x57Eu, 9558u, 7, 2},      {0x57Eu, 9561u, 3, 3},      {0x57Eu, 9563u, 3, 2},
    {0x57Eu, 9564u, 3, 3},      {0x57Eu, 9568u, 3, 4},      {0x57Eu, 9571u, 6, 4},      {0x57Eu, 9577u, 1, 3},
    {0x57Eu, 9578u, 1, 4},      {0x57Eu, 9580u, 9, 3},      {0x57Eu, 9583u, 6, 4},      {0x57Eu, 9584u, 7, 3},
    {0x57Eu, 9586u, 5, 5},      {0x57Eu, 9589u, 8, 3},      {0x57Eu, 9591u, 2, 2},      {0x57Eu, 9592u, 1, 2},
    {0x57Eu, 9594u, 5, 5},      {0x57Eu, 9595u, 5, 5},      {0x57Eu, 9603u, 3, 4},      {0x57Eu, 9606u, 5, 4},
    {0x57Eu, 9609u, 5, 4},      {0x57Eu, 9610u, 5, 5},      {0x57Eu, 9613u, 7, 2},      {0x57Eu, 9616u, 3, 2},
    {0x57Eu, 9617u, 7, 2},      {0x57Eu, 9618u, 7, 3},      {0x57Eu, 9619u, 2, 3},      {0x57Eu, 9620u, 7, 1},
    {0x57Eu, 9621u, 2, 4},      {0x57Eu, 9622u, 6, 2},      {0x57Eu, 9624u, 4, 4},      {0x57Eu, 9625u, 5, 5},
    {0x57Eu, 9626u, 4, 4},      {0x57Eu, 9627u, 7, 3},      {0x57Eu, 9628u, 7, 3},      {0x57Eu, 9629u, 7, 3},
    {0x57Eu, 9632u, 7, 2},      {0x57Eu, 9633u, 1, 3},      {0x57Eu, 9634u, 1, 4},      {0x57Eu, 9643u, 4, 4},
    {0x57Eu, 9644u, 5, 5},      {0x57Eu, 9645u, 1, 4},      {0x57Eu, 9647u, 6, 4},      {0x57Eu, 9654u, 2, 3},
    {0x57Eu, 9655u, 7, 1},      {0x57Eu, 9666u, 5, 3},      {0x57Eu, 9667u, 1, 4},      {0x57Eu, 9671u, 7, 3},
    {0x57Eu, 9672u, 7, 2},      {0x57Eu, 9673u, 9, 4},      {0x57Eu, 9674u, 3, 3},      {0x57Eu, 9676u, 2, 3},
    {0x57Eu, 9677u, 5, 5},      {0x57Eu, 9678u, 5, 5},      {0x57Eu, 16334u, 4, 4},     {0x57Eu, 21080u, 1, 4},
    {0x57Eu, 21081u, 5, 5},     {0x57Eu, 21082u, 6, 3},     {0x57Eu, 21083u, 1, 3},     {0x57Eu, 21084u, 1, 4},
    {0x57Eu, 21085u, 5, 4},     {0x57Eu, 21087u, 7, 3},     {0x57Eu, 21088u, 1, 3},     {0x57Eu, 21089u, 2, 4},
    {0x57Eu, 21090u, 3, 3},     {0x57Eu, 21091u, 1, 4},     {0x57Eu, 21092u, 1, 5},     {0x57Eu, 21094u, 5, 5},
    {0x57Eu, 21095u, 7, 3},     {0x57Eu, 21096u, 6, 2},     {0x57Eu, 21097u, 6, 4},     {0x57Eu, 21099u, 1, 3},
    {0x57Eu, 21103u, 3, 4},     {0x57Eu, 35004u, 1, 1},     {0x57Eu, 35005u, 2, 1},     {0x43B843E4u, 9505u, 3, 3},
    {0x43B843E4u, 9506u, 5, 5}, {0x43B843E4u, 9510u, 3, 2}, {0x53E119D5u, 9517u, 3, 3}, {0x53E119D5u, 9569u, 3, 3},
};

/* Size-3 amounts per category; sizes 1..5 scale them by (size + 1) / 4, radii stay. */
typedef struct {
    int16_t land_r, land_c, land_i; /* % of base value per footprint cell */
    int16_t aura_radius, aura_amount;
    int16_t crime_radius, crime_amount;
    int16_t air_amount, air_radius;
    struct {
        int16_t valve, supply, demand; /* per footprint cell, every month */
    } valves[2];
} lm_effect_t;

static const lm_effect_t k_lm_effects[9] = {
    {20, 5, 0, 15, 3, 10, -10, 0, 0, {{3001, 500, 0}, {0, 0, 0}}},     /* worship */
    {10, 25, 0, 20, 4, 25, -25, 0, 0, {{0, 0, 0}, {0, 0, 0}}},         /* government */
    {15, 15, 0, 20, 2, 0, 0, 0, 0, {{3001, 1500, 0}, {0, 0, 0}}},      /* culture */
    {5, 20, 0, 20, 1, 0, 0, 0, 0, {{5001, 500, 0}, {5000, 0, 8}}},     /* tower */
    {0, 25, 5, 0, 0, 0, 0, 0, 0, {{5001, 1000, 0}, {5000, 0, 4}}},     /* business */
    {30, 10, 0, 25, 4, 20, -15, 0, 0, {{3001, 1000, 0}, {0, 0, 0}}},   /* palace */
    {15, 10, 0, 20, 3, 0, 0, 0, 0, {{3001, 2000, 0}, {0, 0, 0}}},      /* monument */
    {30, 20, 0, 10, 2, 0, 0, -20, 10, {{5000, 0, 4}, {0, 0, 0}}},      /* square */
    {0, 15, 0, 20, 2, 16, 10, 0, 0, {{5000, 0, 12}, {3001, 1000, 0}}}, /* venue */
};

#endif /* SC3K_LANDMARKS_TAB_H */
