#ifndef SC3K_MODS_H
#define SC3K_MODS_H

#include "sc3k_config.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void sc3k_mods_init(void);
void sc3k_mods_apply_config(const sc3k_config_t *cfg);
int sc3k_mods_text_field_focused(void);
void sc3k_glyphs_init(void);
void sc3k_glyphs_on_primary_present(void);
void sc3k_glyphs_capture_world_view(uint32_t iso_va);

/* Big Cities (512-1024) lifted hooks */
uint32_t sc3k_mod_dirt_depth(uint32_t cur_n);
uint32_t sc3k_mod_river_alloc_bytes(uint32_t cur_n);
uint32_t sc3k_mod_river_samples(uint32_t cur_n);
uint32_t sc3k_mod_river_shift(uint32_t cur_n);
uint32_t sc3k_mod_clamp_z(uint32_t n);
uint32_t sc3k_mod_largest_map_size(void);
uint32_t sc3k_mod_qfs24_decompress(uint32_t src_va, uint32_t dst_va, uint32_t orig_ret);
uint32_t sc3k_mod_qfs24_size(uint32_t src_va, uint32_t orig_ret);
int sc3k_mod_rci_traverse_next(uint32_t trav_va, uint32_t out_x_va, uint32_t out_y_va, uint32_t *ret_val);
void sc3k_mod_eco_cursor_build(uint32_t cur_va);
int sc3k_mod_eco_cursor_next(uint32_t cur_va, uint32_t out_x_va, uint32_t out_y_va, uint32_t *ret_val);
uint32_t sc3k_mod_power_cap(uint32_t layer_va);
uint32_t sc3k_mod_water_cap(uint32_t layer_va);
uint32_t sc3k_mod_reg_list_count(uint32_t list_va);
void sc3k_mod_reg_list_on_add(uint32_t list_va, uint32_t node_va);
uint32_t sc3k_mod_reg_list_find(uint32_t list_va, uint32_t val);
void sc3k_mod_reg_list_clear(uint32_t list_va);
uint32_t sc3k_mod_spr_journal_pack(uint32_t op, uint32_t x, uint32_t y, uint32_t zoom);
int sc3k_mod_spr_journal_apply(uint32_t iso_va);

/* Clean-room Modern Camera + overscroll + simulation QoL hooks */
int32_t sc3k_mod_cam_drag_divisor(void);
void sc3k_mod_cam_drag_keep_arrows(uint32_t view_outer_va);
int sc3k_mod_cam_translate_overscroll(uint32_t iso_va, float *dx, float *dy);
int sc3k_mod_sim_run_while_scrolling(void);
double sc3k_mod_sim_scroll_anim_rate(void);
uint32_t sc3k_mod_sim_clock_ms(void);
uint32_t sc3k_mod_siren_threshold(void);
uint32_t sc3k_mod_dstr256_clamp(uint32_t n);
uint32_t sc3k_mod_churn_value(uint32_t kind, uint32_t orig);
uint32_t sc3k_mod_abandon_roll(uint32_t site, uint32_t orig);
int sc3k_mod_abandon_post(uint32_t site);
int sc3k_mod_abandon_farm(uint32_t site);
int sc3k_mod_abandon_gentle_hold(int32_t raw, int32_t min, int32_t max, int share);
void sc3k_mod_siren_position(uint32_t actor_va, uint32_t vehicle_va);
void sc3k_mod_siren_state(uint32_t actor_va, uint32_t vehicle_va, uint32_t state);
void sc3k_mod_siren_remove(uint32_t actor_va, uint32_t vehicle_va);
void sc3k_mod_siren_started(uint32_t actor_va);
void sc3k_mod_ticker_paint(uint32_t ticker_va);
uint32_t sc3k_mod_lv_avg_clamp(uint32_t sum, uint32_t count);
int sc3k_mod_no_churn_enabled(void);
float sc3k_mod_spr_budget(void);
uint32_t sc3k_mod_spr_sleep_us(void);
float sc3k_mod_hwy_speed(float original);
int sc3k_mod_nopause(void);
int sc3k_mod_nopause_window(int opening);
int sc3k_mod_nopause_city_view(int holding);

/* Disaster layer: the constructor leaves a saved field as heap garbage. */
void sc3k_mod_disaster_layer_init(uint32_t layer_va);

/* Modern trains (sc3k_trains.c). The setter is safe from any thread, before or during a game; off until called.
 * year <= 0 means 1960. Trains already running keep their look and sound. */
void sc3k_trains_set(int enabled, int year);
void sc3k_trains_begin(uint32_t producer_va);
void sc3k_trains_end(void);
uint32_t sc3k_trains_types_first(uint32_t orig);
uint32_t sc3k_trains_types_last(uint32_t orig);
uint32_t sc3k_trains_types_pick(uint32_t orig);
void sc3k_trains_vehicle_init(uint32_t vehicle_va, uint32_t desc_va);
void sc3k_trains_vehicle_shutdown(uint32_t vehicle_va);
uint32_t sc3k_trains_sound(uint32_t vehicle_va, uint32_t id);

/* Locked rewards in the Rewards window (sc3k_rewards.c). Off until set; the setter is safe from any thread. */
void sc3k_rewards_set(int show_locked, int show_secret);
void sc3k_rewards_fill(uint32_t adv_va, uint32_t catalog_va);
int sc3k_rewards_grey_rows(uint32_t mode);
int sc3k_rewards_select(uint32_t catalog_va, uint32_t list_va);

/* Landmark effects (sc3k_landmarks.c). The switch is read once, at the first hook of a run. */
enum {
    SC3K_LM_TYPES,
    SC3K_LM_HIERARCHY,
    SC3K_LM_LANDVALUE,
    SC3K_LM_AURA,
    SC3K_LM_CRIME,
    SC3K_LM_POLLUTION,
    SC3K_LM_VALVE,
    SC3K_LM_SITES
};
void sc3k_landmarks_set(int enabled);
void sc3k_landmarks_feed(int site, uint32_t section_va, uint32_t callback_va, uint32_t context);
void sc3k_landmarks_retype(void);
int sc3k_landmarks_restamp(int site);
void sc3k_landmarks_reset(void); /* selftest: forget the latched switch and everything declared */

/* Water colours (sc3k_water.c): 0 original, 1 deep ocean, 2 clear blue, 3 river teal. Setter safe from any thread. */
void sc3k_water_set(int look);
/* Game thread only. poll applies a changed look to a running game; call it from the message pump. */
void sc3k_water_poll(void);
void sc3k_water_after_load(uint32_t holder_va, uint32_t id);
/* RGB565 rows 0..255 of palette `id` (6..8) for `look` (1..3); 0 when either is out of range. */
int sc3k_water_ramp(int look, unsigned id, uint16_t out[256]);

/* Keep the armed tool's cursor and preview after a zoom (sc3k_zoomkeep.c). Setter safe from any thread. */
void sc3k_zoomkeep_set(int enabled);
void sc3k_zoomkeep_after_zoom(uint32_t view_va);

/* Forced spans (sc3k_forcespan.c): a sticky tool mode, never saved. Safe from any thread. */
enum { SC3K_SPAN_OFF, SC3K_SPAN_TUNNEL, SC3K_SPAN_BRIDGE };
void sc3k_forcespan_set(int mode);
int sc3k_forcespan_get(void);
/* Game thread, from a network-manager hook: queue `reason` (UTF-8, copied) for the player once the drag is over. */
void sc3k_forcespan_refuse(uint32_t manager_va, const char *reason);

/* Forced bridges over land (sc3k_forcebridge.c): lifted-shard hooks, game thread only. begin() runs at the builder's
 * call site with its six arguments at g_esp; its value is used as a literal in the hooked code. */
enum { SC3K_FB_STOCK, SC3K_FB_FORCED, SC3K_FB_REFUSED };
int sc3k_forcebridge_begin(void);
void sc3k_forcebridge_enter(uint32_t manager_va, uint32_t frame_va);
void sc3k_forcebridge_end(void);
int sc3k_forcebridge_armed(void);
int sc3k_forcebridge_water(uint32_t cell_va); /* -1: not forced, ask the terrain */
int sc3k_forcebridge_deck(uint32_t x, uint32_t z, uint32_t out_va);
void sc3k_forcebridge_lowered(uint32_t x, uint32_t z, uint32_t out_va);
void sc3k_forcebridge_occupant(uint32_t cell_va, uint32_t obj_slot_va);
/* Shared forced-span layer and force tunnel: hook and game-thread prototypes. */
/* Call from the game thread's message pump: shows a queued refusal. 1 when it showed one. */
int sc3k_forcespan_poll(void);
/* Yes / No in the Engineer's Report. body_format holds exactly one %s (the money), other % doubled. 1 on Yes. */
int sc3k_forcespan_ask(uint32_t manager_va, const char *body_format, uint32_t cost);
uint32_t sc3k_forcespan_body(uint32_t string_va);
int sc3k_forcetunnel_wants(void);
int sc3k_forcetunnel_armed(void);
int sc3k_forcetunnel_drag(uint32_t manager_va, uint32_t sp, uint32_t *ret);
int sc3k_forcetunnel_build(uint32_t manager_va, uint32_t frame_va, uint32_t sp);

/* GPU HiDPI .fbf glyph capture (GZServiceD+0x6E54) */
void sc3k_glyphs_record_draw(uint32_t font_va, uint32_t raster_va, int32_t x, int32_t y, uint32_t ch);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_MODS_H */
