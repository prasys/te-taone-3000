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

/* GPU HiDPI .fbf glyph capture (GZServiceD+0x6E54) */
void sc3k_glyphs_record_draw(uint32_t font_va, uint32_t raster_va, int32_t x, int32_t y, uint32_t ch);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_MODS_H */
