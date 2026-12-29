#ifndef SC3K_CONFIG_H
#define SC3K_CONFIG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SC3K_CONFIG_FILE "sc3k_native_settings.ini"

enum { SC3K_FPS_AUTO = -1, SC3K_FPS_DISPLAY = -2 };

/* SC3U only switches to a -r<W>x<H> size its DirectDraw mode list offers; win32hle lists the requested size
 * when it lies inside these bounds (hle_dd_modes). start_w/start_h <= 0 means match the display. */
enum { SC3K_RES_MIN_W = 640, SC3K_RES_MIN_H = 480, SC3K_RES_MAX_W = 3840, SC3K_RES_MAX_H = 2160 };

typedef enum {
    SC3K_PRESET_CUSTOM = 0,
    SC3K_PRESET_POTATO,
    SC3K_PRESET_BALANCED,
    SC3K_PRESET_QUALITY,
} sc3k_preset_t;

typedef enum {
    SC3K_SCALE_NEAREST = 0,
    SC3K_SCALE_LINEAR,
    SC3K_SCALE_METALFX,
    SC3K_SCALE_SHARP,
    SC3K_SCALE_INTEGER,
} sc3k_scale_mode_t;

typedef enum {
    SC3K_RETINA_AUTO = 0,
    SC3K_RETINA_1X = 1,
    SC3K_RETINA_2X = 2,
} sc3k_retina_scale_t;

typedef enum {
    SC3K_WATER_ORIGINAL = 0,
    SC3K_WATER_DEEP_OCEAN = 1,
    SC3K_WATER_CLEAR_BLUE = 2,
    SC3K_WATER_RIVER_TEAL = 3,
} sc3k_water_colour_t;

typedef enum {
    SC3K_LANGUAGE_AUTO = 0,
    SC3K_LANGUAGE_ENGLISH = 1,
    SC3K_LANGUAGE_ENGLISH_UK = 2,
    SC3K_LANGUAGE_FRENCH = 3,
    SC3K_LANGUAGE_GERMAN = 4,
    SC3K_LANGUAGE_ITALIAN = 5,
    SC3K_LANGUAGE_DUTCH = 6,
    SC3K_LANGUAGE_SWEDISH = 7,
} sc3k_language_t;

typedef struct {
    sc3k_scale_mode_t scale_mode;
    sc3k_retina_scale_t retina_scale;
    int fps_cap;
    float hud_scale;
    int potato;
    int skip_intro;
    int headless;
    int audio_enabled;
    float audio_volume;
    int perf_hud;
    int permissive;
    int start_w;
    int start_h;
    int fullscreen;
    float sharpness;
    int gpu_glyphs;
    int vector_glyphs; /* glyph_mode = vector (1) | bitmap (0) */
    int gpu_thread;
    int ticker_smooth;
    int modern_camera;
    float camera_scroll_speed;
    int camera_drag_divisor;
    float camera_drag_deadzone;
    int camera_overscroll;
    int camera_edge_slide;
    int camera_arrows_keep;
    int big_city_enabled;
    int big_city_size;
    int sim_run_while_scrolling;
    int sim_clock_ms;
    int sim_siren_fix;
    int sim_lv_wrap_fix;
    int sim_no_churn;
    float spr_budget;
    int spr_sleep_us;
    float hwy_speed;
    int sim_nopause;
    int sim_sandbox;
    int sim_gentle;
    int sim_gentle_share;
    int speed_keys;
    int autosave_minutes; /* 0 = off */
    int autosave_slots;
    int modern_trains;
    int modern_train_year;
    int rewards_show_locked;
    int rewards_show_secret;
    int landmark_effects;
    sc3k_water_colour_t water_colour;
    sc3k_language_t language; /* takes effect at the next game start */
    int cloud_sync;           /* mirror cities with a cloud folder; opt-in */
    char cloud_dir[512];      /* "" = the iCloud Drive default */
    int first_run_hint_shown; /* one-time quick-keys sheet in the native UI */
    /* Opt-in daily check of the GitHub releases feed: when it last ran (Unix seconds) and the release skipped. */
    int update_check;
    int update_asked; /* the one-time "check automatically?" question was shown, or the player chose in Settings */
    int64_t update_last_check;
    char update_skipped[24];
    /* Photo mode: Cmd+T saves the game's picture as a PNG; an empty dir means the Pictures folder. */
    int photo_enabled;
    char photo_dir[256];
    char dump_frames[128];
    char dump_dir[256];
} sc3k_config_t;

/* Precedence: environment variables > ini file > defaults/preset. */
void sc3k_config_defaults(sc3k_config_t *cfg);
void sc3k_config_apply_preset(sc3k_config_t *cfg, sc3k_preset_t preset);
sc3k_preset_t sc3k_config_detect_preset(const sc3k_config_t *cfg);
int sc3k_config_load(sc3k_config_t *cfg, const char *user_dir);
int sc3k_config_save(const sc3k_config_t *cfg, const char *user_dir);
void sc3k_config_apply_env(sc3k_config_t *cfg);
sc3k_config_t *sc3k_config_global(void);
int sc3k_config_snap_map_size(int size);
int sc3k_config_parse_fps_cap(const char *s, int *out);
const char *sc3k_config_fps_cap_name(int fps_cap);
int sc3k_config_resolve_fps_cap(int fps_cap, int display_refresh);
void sc3k_config_snap_resolution(int req_w, int req_h, int disp_w, int disp_h, int *out_w, int *out_h);
void sc3k_config_fullscreen_area(int screen_w, int screen_h, int notch_h, int *out_w, int *out_h);
void sc3k_config_set_display_size(int w, int h);
void sc3k_config_start_size(const sc3k_config_t *cfg, int *out_w, int *out_h);

const char *sc3k_config_preset_name(sc3k_preset_t p);
int sc3k_config_parse_preset(const char *s);
const char *sc3k_config_scale_mode_name(sc3k_scale_mode_t m);
int sc3k_config_parse_scale_mode(const char *s);
const char *sc3k_config_water_colour_name(sc3k_water_colour_t w);
int sc3k_config_parse_water_colour(const char *s);
const char *sc3k_config_language_name(sc3k_language_t lang);
const char *sc3k_config_language_label(sc3k_language_t lang);
const char *sc3k_config_language_folder(sc3k_language_t lang);
int sc3k_config_language_number(sc3k_language_t lang);
int sc3k_config_parse_language(const char *s);
int sc3k_config_language_available(sc3k_language_t lang, const char *game_dir);
sc3k_language_t sc3k_config_effective_language(sc3k_language_t lang, const char *game_dir);
int sc3k_config_should_dump_frame(const sc3k_config_t *cfg, uint64_t frame_idx);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_CONFIG_H */
