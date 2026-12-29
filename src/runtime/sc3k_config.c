#define _DARWIN_C_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sc3k_config.h"

static const char *const k_preset[] = {"custom", "potato", "balanced", "quality", NULL};
static const char *const k_scale[] = {"nearest", "linear", "metalfx", "sharp", "integer", NULL};
static const char *const k_retina[] = {"auto", "1x", "2x", NULL};
static const char *const k_water[] = {"original", "deep_ocean", "clear_blue", "river_teal", NULL};
static const char *const k_language[] = {"auto",    "english", "english_uk", "french", "german",
                                         "italian", "dutch",   "swedish",    NULL};
static const char *const k_language_label[] = {"Automatic", "English",    "English (UK)", "Français", "Deutsch",
                                               "Italiano",  "Nederlands", "Svenska",      NULL};
static const char *const k_language_folder[] = {NULL,     "ENGLISH", "English-UK", "FRENCH",
                                                "GERMAN", "ITALIAN", "DUTCH",      "SWEDISH"};
/* 0 = Automatic leaves the seeded value; the rest are GZServiceD+0xB450's own language numbers. */
static const int k_language_number[] = {0, 1, 2, 3, 4, 5, 7, 9};

static int lookup(const char *const *tab, const char *s) {
    if (!s) return -1;
    for (int i = 0; tab[i]; i++) {
        if (!strcasecmp(tab[i], s)) return i;
    }
    return -1;
}

static const char *name_of(const char *const *tab, int v) {
    int n = 0;
    while (tab[n])
        n++;
    return (v >= 0 && v < n) ? tab[v] : NULL;
}

const char *sc3k_config_preset_name(sc3k_preset_t p) {
    return name_of(k_preset, (int)p);
}

int sc3k_config_parse_preset(const char *s) {
    int v = lookup(k_preset, s);
    if (v >= 0 || !s) return v;
    if (!strcasecmp(s, "low") || !strcasecmp(s, "fast")) return SC3K_PRESET_POTATO;
    if (!strcasecmp(s, "default") || !strcasecmp(s, "normal")) return SC3K_PRESET_BALANCED;
    if (!strcasecmp(s, "high") || !strcasecmp(s, "ultra")) return SC3K_PRESET_QUALITY;
    return -1;
}

const char *sc3k_config_scale_mode_name(sc3k_scale_mode_t m) {
    return name_of(k_scale, (int)m);
}

int sc3k_config_parse_scale_mode(const char *s) {
    int v = lookup(k_scale, s);
    if (v >= 0 || !s) return v;
    if (!strcasecmp(s, "fx") || !strcasecmp(s, "spatial")) return SC3K_SCALE_METALFX;
    if (!strcasecmp(s, "smooth")) return SC3K_SCALE_LINEAR;
    if (!strcasecmp(s, "sharp-bilinear") || !strcasecmp(s, "cas")) return SC3K_SCALE_SHARP;
    if (!strcasecmp(s, "int") || !strcasecmp(s, "pixel")) return SC3K_SCALE_INTEGER;
    return -1;
}

const char *sc3k_config_water_colour_name(sc3k_water_colour_t w) {
    return name_of(k_water, (int)w);
}

int sc3k_config_parse_water_colour(const char *s) {
    return lookup(k_water, s);
}

const char *sc3k_config_language_name(sc3k_language_t lang) {
    return name_of(k_language, (int)lang);
}

const char *sc3k_config_language_label(sc3k_language_t lang) {
    return name_of(k_language_label, (int)lang);
}

const char *sc3k_config_language_folder(sc3k_language_t lang) {
    if ((int)lang < 0 || (size_t)lang >= sizeof k_language_folder / sizeof *k_language_folder) return NULL;
    return k_language_folder[(int)lang];
}

int sc3k_config_language_number(sc3k_language_t lang) {
    if ((int)lang < 0 || (size_t)lang >= sizeof k_language_number / sizeof *k_language_number) return -1;
    return k_language_number[(int)lang];
}

int sc3k_config_parse_language(const char *s) {
    return lookup(k_language, s);
}

static int find_entry_ci(const char *dir, const char *want, int want_dir, char *out, size_t n) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int found = 0;
    struct dirent *e;
    while (!found && (e = readdir(d)) != NULL) {
        if (strcasecmp(e->d_name, want)) continue;
        char path[PATH_MAX];
        struct stat st;
        int k = snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (k <= 0 || (size_t)k >= sizeof path || stat(path, &st) != 0) continue;
        if (want_dir ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode)) {
            if (out && n) snprintf(out, n, "%s", e->d_name);
            found = 1;
        }
    }
    closedir(d);
    return found;
}

int sc3k_config_language_available(sc3k_language_t lang, const char *game_dir) {
    if (lang == SC3K_LANGUAGE_AUTO) return 1;
    const char *folder = sc3k_config_language_folder(lang);
    if (!folder || !game_dir || !*game_dir) return 0;
    char text[PATH_MAX], matched[512], path[PATH_MAX];
    int k = snprintf(text, sizeof text, "%s/Apps/Res/Text", game_dir);
    if (k <= 0 || (size_t)k >= sizeof text) return 0;
    if (!find_entry_ci(text, folder, 1, matched, sizeof matched)) return 0;
    k = snprintf(path, sizeof path, "%s/%s", text, matched);
    if (k <= 0 || (size_t)k >= sizeof path) return 0;
    return find_entry_ci(path, "SC3StringsApp.IXF", 0, NULL, 0);
}

sc3k_language_t sc3k_config_effective_language(sc3k_language_t lang, const char *game_dir) {
    return sc3k_config_language_available(lang, game_dir) ? lang : SC3K_LANGUAGE_AUTO;
}

static const char *retina_name(sc3k_retina_scale_t r) {
    return name_of(k_retina, (int)r);
}

static int parse_retina(const char *s, sc3k_retina_scale_t *out) {
    if (!s || !*s) return 0;
    if (!strcasecmp(s, "auto")) {
        *out = SC3K_RETINA_AUTO;
        return 1;
    }
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    while (*end && isspace((unsigned char)*end))
        end++;
    if (*end == 'x' || *end == 'X') {
        end++;
        while (*end && isspace((unsigned char)*end))
            end++;
    }
    if (errno || *end) return 0;
    if (v == 1 || v == 2) {
        *out = (sc3k_retina_scale_t)v;
        return 1;
    }
    return 0;
}

static int parse_bool(const char *s) {
    if (!s) return -1;
    if (!strcasecmp(s, "1") || !strcasecmp(s, "on") || !strcasecmp(s, "true") || !strcasecmp(s, "yes")) return 1;
    if (!strcasecmp(s, "0") || !strcasecmp(s, "off") || !strcasecmp(s, "false") || !strcasecmp(s, "no")) return 0;
    return -1;
}

static int parse_int(const char *s, int lo, int hi, int *out) {
    if (!s || !*s) return 0;
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    while (*end && isspace((unsigned char)*end))
        end++;
    if (errno || *end || v < lo || v > hi) return 0;
    *out = (int)v;
    return 1;
}

/* 0, "auto" or "display" select Match display. */
static int parse_start_dim(const char *s, int lo, int *out) {
    if (s && (!strcasecmp(s, "auto") || !strcasecmp(s, "display"))) {
        *out = 0;
        return 1;
    }
    if (!parse_int(s, 0, 8192, out)) return 0;
    return *out == 0 || *out >= lo;
}

int sc3k_config_parse_fps_cap(const char *s, int *out) {
    if (!s || !out) return 0;
    if (!strcasecmp(s, "auto")) {
        *out = SC3K_FPS_AUTO;
        return 1;
    }
    if (!strcasecmp(s, "display")) {
        *out = SC3K_FPS_DISPLAY;
        return 1;
    }
    return parse_int(s, 0, 1000, out);
}

const char *sc3k_config_fps_cap_name(int fps_cap) {
    if (fps_cap == SC3K_FPS_AUTO) return "auto";
    if (fps_cap == SC3K_FPS_DISPLAY) return "display";
    return NULL;
}

int sc3k_config_resolve_fps_cap(int fps_cap, int display_refresh) {
    if (display_refresh < 1 || display_refresh > 1000) display_refresh = 60;
    if (fps_cap == SC3K_FPS_DISPLAY) return display_refresh;
    if (fps_cap != SC3K_FPS_AUTO) return fps_cap;
    if (display_refresh <= 60) return display_refresh;
    for (int cap = 60; cap >= 1; cap--)
        if (display_refresh % cap == 0) return cap;
    return display_refresh / 2 >= 30 ? display_refresh / 2 : display_refresh;
}

static int clamp_dim(int64_t v, int lo, int hi) {
    return (int)(v < lo ? lo : v > hi ? hi : v);
}

/* Keeps the aspect while fitting the bounds; a size too extreme for both bounds keeps the nearer edge. */
void sc3k_config_snap_resolution(int req_w, int req_h, int disp_w, int disp_h, int *out_w, int *out_h) {
    int64_t w = req_w, h = req_h;
    if (w <= 0 || h <= 0) w = disp_w, h = disp_h;
    if (w <= 0 || h <= 0) w = 1024, h = 768;
    if (w > SC3K_RES_MAX_W || h > SC3K_RES_MAX_H) {
        if (w * SC3K_RES_MAX_H > h * SC3K_RES_MAX_W)
            h = h * SC3K_RES_MAX_W / w, w = SC3K_RES_MAX_W;
        else
            w = w * SC3K_RES_MAX_H / h, h = SC3K_RES_MAX_H;
    }
    if (w < SC3K_RES_MIN_W || h < SC3K_RES_MIN_H) {
        if (w * SC3K_RES_MIN_H < h * SC3K_RES_MIN_W)
            h = (h * SC3K_RES_MIN_W + w - 1) / w, w = SC3K_RES_MIN_W;
        else
            w = (w * SC3K_RES_MIN_H + h - 1) / h, h = SC3K_RES_MIN_H;
    }
    if (out_w) *out_w = clamp_dim(w, SC3K_RES_MIN_W, SC3K_RES_MAX_W);
    if (out_h) *out_h = clamp_dim(h, SC3K_RES_MIN_H, SC3K_RES_MAX_H);
}

/* macOS fullscreen on a notched MacBook keeps the 16:10 area below the notch (1728x1080 of 1728x1117,
 * 1512x945 of 1512x982), slightly less than the safe-area inset alone suggests. */
void sc3k_config_fullscreen_area(int screen_w, int screen_h, int notch_h, int *out_w, int *out_h) {
    int h = screen_h;
    if (notch_h > 0 && screen_w > 0) {
        const int below = screen_h - notch_h, wide = screen_w * 10 / 16;
        h = below < wide ? below : wide;
    }
    if (out_w) *out_w = screen_w;
    if (out_h) *out_h = h;
}

static int g_disp_w, g_disp_h;

void sc3k_config_set_display_size(int w, int h) {
    g_disp_w = w > 0 ? w : 0;
    g_disp_h = h > 0 ? h : 0;
}

void sc3k_config_start_size(const sc3k_config_t *cfg, int *out_w, int *out_h) {
    sc3k_config_snap_resolution(cfg ? cfg->start_w : 0, cfg ? cfg->start_h : 0, g_disp_w, g_disp_h, out_w, out_h);
}

static int parse_float(const char *s, float lo, float hi, float *out) {
    if (!s || !*s) return 0;
    char *end;
    errno = 0;
    float v = strtof(s, &end);
    while (*end && isspace((unsigned char)*end))
        end++;
    if (errno || *end || !(v >= lo && v <= hi)) return 0;
    *out = v;
    return 1;
}

int sc3k_config_snap_map_size(int size) {
    if (size <= 384) return 256;
    if (size <= 575) return 512;
    if (size <= 703) return 640;
    if (size <= 831) return 768;
    if (size <= 959) return 896;
    return 1024;
}

void sc3k_config_defaults(sc3k_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof *cfg);
    cfg->scale_mode = SC3K_SCALE_SHARP;
    cfg->retina_scale = SC3K_RETINA_AUTO;
    cfg->fps_cap = SC3K_FPS_AUTO;
    cfg->hud_scale = 0.0f;
    cfg->potato = 0;
    cfg->skip_intro = 1;
    cfg->headless = 0;
    cfg->audio_enabled = 1;
    cfg->audio_volume = 0.85f;
    cfg->perf_hud = 0;
    cfg->permissive = 0;
    cfg->start_w = 0;
    cfg->start_h = 0;
    cfg->fullscreen = 0;
    cfg->sharpness = 0.55f;
    cfg->gpu_glyphs = 1;
    cfg->vector_glyphs = 1;
    cfg->gpu_thread = 1;
    cfg->ticker_smooth = 0;
    cfg->modern_camera = 1;
    cfg->camera_scroll_speed = 24.0f;
    cfg->camera_drag_divisor = 3;
    cfg->camera_drag_deadzone = 4.0f;
    cfg->camera_overscroll = 75;
    cfg->camera_edge_slide = 1;
    cfg->camera_arrows_keep = 1;
    cfg->big_city_enabled = 1;
    cfg->big_city_size = 512;
    cfg->sim_run_while_scrolling = 1;
    cfg->sim_clock_ms = 50;
    cfg->sim_siren_fix = 0;
    cfg->sim_lv_wrap_fix = 1;
    cfg->sim_no_churn = 0;
    cfg->spr_budget = 40.0f;
    cfg->spr_sleep_us = 1000;
    cfg->hwy_speed = 1.5f;
    cfg->sim_nopause = 0;
    cfg->sim_sandbox = 0;
    cfg->sim_gentle = 0;
    cfg->sim_gentle_share = 25;
    cfg->speed_keys = 1;
    cfg->autosave_minutes = 10;
    cfg->autosave_slots = 3;
    cfg->modern_trains = 1;
    cfg->modern_train_year = 1960;
    cfg->rewards_show_locked = 1;
    cfg->rewards_show_secret = 0;
    cfg->landmark_effects = 0;
    cfg->water_colour = SC3K_WATER_ORIGINAL;
    cfg->zoom_keep_tool = 1;
    cfg->language = SC3K_LANGUAGE_AUTO;
    cfg->cloud_sync = 0;
    cfg->cloud_dir[0] = 0;
    cfg->first_run_hint_shown = 0;
    cfg->photo_enabled = 1;
}

void sc3k_config_apply_preset(sc3k_config_t *cfg, sc3k_preset_t preset) {
    if (!cfg) return;
    switch (preset) {
    case SC3K_PRESET_POTATO:
        cfg->scale_mode = SC3K_SCALE_NEAREST;
        cfg->retina_scale = SC3K_RETINA_1X;
        cfg->fps_cap = 45;
        cfg->potato = 1;
        cfg->start_w = 800;
        cfg->start_h = 600;
        break;
    case SC3K_PRESET_BALANCED:
        cfg->scale_mode = SC3K_SCALE_SHARP;
        cfg->retina_scale = SC3K_RETINA_AUTO;
        cfg->fps_cap = SC3K_FPS_AUTO;
        cfg->potato = 0;
        cfg->start_w = 0;
        cfg->start_h = 0;
        break;
    case SC3K_PRESET_QUALITY:
        cfg->scale_mode = SC3K_SCALE_METALFX;
        cfg->retina_scale = SC3K_RETINA_2X;
        cfg->fps_cap = SC3K_FPS_AUTO;
        cfg->potato = 0;
        cfg->start_w = 0;
        cfg->start_h = 0;
        break;
    case SC3K_PRESET_CUSTOM:
    default:
        break;
    }
}

/* Presets only own these six fields; audio, diagnostics and capture survive detection. */
static int preset_matches(const sc3k_config_t *cfg, sc3k_preset_t preset) {
    sc3k_config_t ref;
    sc3k_config_defaults(&ref);
    sc3k_config_apply_preset(&ref, preset);
    return cfg->scale_mode == ref.scale_mode && cfg->retina_scale == ref.retina_scale && cfg->fps_cap == ref.fps_cap &&
           cfg->potato == ref.potato && cfg->start_w == ref.start_w && cfg->start_h == ref.start_h;
}

sc3k_preset_t sc3k_config_detect_preset(const sc3k_config_t *cfg) {
    if (!cfg) return SC3K_PRESET_CUSTOM;
    static const sc3k_preset_t order[] = {SC3K_PRESET_POTATO, SC3K_PRESET_BALANCED, SC3K_PRESET_QUALITY};
    for (size_t i = 0; i < sizeof order / sizeof *order; i++) {
        if (preset_matches(cfg, order[i])) return order[i];
    }
    return SC3K_PRESET_CUSTOM;
}

static sc3k_config_t g_cfg;
static int g_cfg_init;

sc3k_config_t *sc3k_config_global(void) {
    if (!g_cfg_init) {
        sc3k_config_defaults(&g_cfg);
        g_cfg_init = 1;
    }
    return &g_cfg;
}

enum {
    SEC_NONE,
    SEC_GRAPHICS,
    SEC_CAMERA,
    SEC_MODS,
    SEC_AUDIO,
    SEC_RUNTIME,
    SEC_DIAGNOSTICS,
    SEC_GAME,
    SEC_UI,
    SEC_UPDATES,
    SEC_PHOTO
};

/* The settings file is hand-editable, so a skipped version is held to digits and dots before it is kept. */
static int is_version(const char *s, size_t cap) {
    const size_t n = strlen(s);
    if (n == 0 || n >= cap || s[0] == '.' || s[n - 1] == '.' || strstr(s, "..")) return 0;
    return strspn(s, "0123456789.") == n;
}

static void set_hud_scale(sc3k_config_t *cfg, const char *v) {
    float f;
    if (!strcasecmp(v, "auto")) {
        cfg->hud_scale = 0.0f;
    } else if (parse_float(v, 0.0f, 3.0f, &f) && (f == 0.0f || f >= 1.0f)) {
        cfg->hud_scale = f;
    }
}

static void set_key(sc3k_config_t *cfg, int sec, const char *key, const char *v) {
    int i;
    float f;
    if (sec == SEC_GRAPHICS) {
        if (!strcasecmp(key, "preset")) {
            i = sc3k_config_parse_preset(v);
            if (i > SC3K_PRESET_CUSTOM) sc3k_config_apply_preset(cfg, (sc3k_preset_t)i);
        } else if (!strcasecmp(key, "scale_mode")) {
            i = sc3k_config_parse_scale_mode(v);
            if (i >= 0) cfg->scale_mode = (sc3k_scale_mode_t)i;
        } else if (!strcasecmp(key, "retina_scale") || !strcasecmp(key, "retina")) {
            sc3k_retina_scale_t r;
            if (parse_retina(v, &r)) cfg->retina_scale = r;
        } else if (!strcasecmp(key, "fps_cap") || !strcasecmp(key, "fps")) {
            if (sc3k_config_parse_fps_cap(v, &i) &&
                (i == SC3K_FPS_AUTO || i == SC3K_FPS_DISPLAY || i == 0 || (i >= 10 && i <= 240)))
                cfg->fps_cap = i;
        } else if (!strcasecmp(key, "hud_scale")) {
            set_hud_scale(cfg, v);
        } else if (!strcasecmp(key, "start_w") || !strcasecmp(key, "width")) {
            if (parse_start_dim(v, 320, &i)) cfg->start_w = i;
        } else if (!strcasecmp(key, "start_h") || !strcasecmp(key, "height")) {
            if (parse_start_dim(v, 240, &i)) cfg->start_h = i;
        } else if (!strcasecmp(key, "fullscreen")) {
            i = parse_bool(v);
            if (i >= 0) cfg->fullscreen = i;
        } else if (!strcasecmp(key, "sharpness")) {
            if (parse_float(v, 0.0f, 1.0f, &f)) cfg->sharpness = f;
        } else if (!strcasecmp(key, "gpu_glyphs")) {
            i = parse_bool(v);
            if (i >= 0) cfg->gpu_glyphs = i;
        } else if (!strcasecmp(key, "glyph_mode")) {
            if (!strcasecmp(v, "vector"))
                cfg->vector_glyphs = 1;
            else if (!strcasecmp(v, "bitmap"))
                cfg->vector_glyphs = 0;
        } else if (!strcasecmp(key, "gpu_thread")) {
            i = parse_bool(v);
            if (i >= 0) cfg->gpu_thread = i;
        } else if (!strcasecmp(key, "ticker_smooth")) {
            i = parse_bool(v);
            if (i >= 0) cfg->ticker_smooth = i;
        }
    } else if (sec == SEC_CAMERA) {
        if (!strcasecmp(key, "modern_camera")) {
            i = parse_bool(v);
            if (i >= 0) cfg->modern_camera = i;
        } else if (!strcasecmp(key, "scroll_speed")) {
            if (parse_float(v, 4.0f, 128.0f, &f)) cfg->camera_scroll_speed = f;
        } else if (!strcasecmp(key, "drag_divisor")) {
            if (parse_int(v, 1, 16, &i)) cfg->camera_drag_divisor = i;
        } else if (!strcasecmp(key, "drag_deadzone")) {
            if (parse_float(v, 0.0f, 40.0f, &f)) cfg->camera_drag_deadzone = f;
        } else if (!strcasecmp(key, "overscroll")) {
            if (parse_int(v, 50, 95, &i)) cfg->camera_overscroll = i;
        } else if (!strcasecmp(key, "edge_slide")) {
            i = parse_bool(v);
            if (i >= 0) cfg->camera_edge_slide = i;
        } else if (!strcasecmp(key, "arrows_keep")) {
            i = parse_bool(v);
            if (i >= 0) cfg->camera_arrows_keep = i;
        }
    } else if (sec == SEC_MODS) {
        if (!strcasecmp(key, "big_city_enabled")) {
            i = parse_bool(v);
            if (i >= 0) cfg->big_city_enabled = i;
        } else if (!strcasecmp(key, "big_city_size")) {
            if (parse_int(v, 0, 65536, &i)) cfg->big_city_size = sc3k_config_snap_map_size(i);
        } else if (!strcasecmp(key, "sim_run_while_scrolling")) {
            i = parse_bool(v);
            if (i >= 0) cfg->sim_run_while_scrolling = i;
        } else if (!strcasecmp(key, "sim_clock_ms")) {
            if (parse_int(v, 0, 1000, &i)) cfg->sim_clock_ms = i;
        } else if (!strcasecmp(key, "sim_siren_fix")) {
            i = parse_bool(v);
            if (i >= 0) cfg->sim_siren_fix = i;
        } else if (!strcasecmp(key, "sim_lv_wrap_fix")) {
            i = parse_bool(v);
            if (i >= 0) cfg->sim_lv_wrap_fix = i;
        } else if (!strcasecmp(key, "sim_no_churn")) {
            i = parse_bool(v);
            if (i >= 0) cfg->sim_no_churn = i;
        } else if (!strcasecmp(key, "spr_budget")) {
            if (parse_float(v, 0.0f, 200.0f, &f)) cfg->spr_budget = f;
        } else if (!strcasecmp(key, "spr_sleep_us")) {
            if (parse_int(v, 0, 20000, &i)) cfg->spr_sleep_us = i;
        } else if (!strcasecmp(key, "hwy_speed")) {
            if (parse_float(v, 0.25f, 4.0f, &f)) cfg->hwy_speed = f;
        } else if (!strcasecmp(key, "sim_nopause")) {
            i = parse_bool(v);
            if (i >= 0) cfg->sim_nopause = i;
        } else if (!strcasecmp(key, "sim_sandbox")) {
            i = parse_bool(v);
            if (i >= 0) cfg->sim_sandbox = i;
        } else if (!strcasecmp(key, "sim_gentle")) {
            i = parse_bool(v);
            if (i >= 0) cfg->sim_gentle = i;
        } else if (!strcasecmp(key, "sim_gentle_share")) {
            if (parse_int(v, 0, 100, &i)) cfg->sim_gentle_share = i;
        }
    } else if (sec == SEC_GAME) {
        if (!strcasecmp(key, "speed_keys")) {
            i = parse_bool(v);
            if (i >= 0) cfg->speed_keys = i;
        } else if (!strcasecmp(key, "autosave_minutes")) {
            if (parse_int(v, 0, 1440, &i)) cfg->autosave_minutes = i;
        } else if (!strcasecmp(key, "autosave_slots")) {
            if (parse_int(v, 1, 9, &i)) cfg->autosave_slots = i;
        } else if (!strcasecmp(key, "modern_trains")) {
            i = parse_bool(v);
            if (i >= 0) cfg->modern_trains = i;
        } else if (!strcasecmp(key, "modern_train_year")) {
            if (parse_int(v, 1900, 2200, &i)) cfg->modern_train_year = i;
        } else if (!strcasecmp(key, "rewards_show_locked")) {
            i = parse_bool(v);
            if (i >= 0) cfg->rewards_show_locked = i;
        } else if (!strcasecmp(key, "rewards_show_secret")) {
            i = parse_bool(v);
            if (i >= 0) cfg->rewards_show_secret = i;
        } else if (!strcasecmp(key, "landmark_effects")) {
            i = parse_bool(v);
            if (i >= 0) cfg->landmark_effects = i;
        } else if (!strcasecmp(key, "water_colour")) {
            i = sc3k_config_parse_water_colour(v);
            if (i >= 0) cfg->water_colour = (sc3k_water_colour_t)i;
        } else if (!strcasecmp(key, "zoom_keep_tool")) {
            i = parse_bool(v);
            if (i >= 0) cfg->zoom_keep_tool = i;
        } else if (!strcasecmp(key, "language")) {
            i = sc3k_config_parse_language(v);
            if (i >= 0) cfg->language = (sc3k_language_t)i;
        } else if (!strcasecmp(key, "cloud_sync")) {
            i = parse_bool(v);
            if (i >= 0) cfg->cloud_sync = i;
        } else if (!strcasecmp(key, "cloud_dir")) {
            snprintf(cfg->cloud_dir, sizeof cfg->cloud_dir, "%s", v);
        }
    } else if (sec == SEC_AUDIO) {
        if (!strcasecmp(key, "enabled") || !strcasecmp(key, "audio")) {
            i = parse_bool(v);
            if (i >= 0) cfg->audio_enabled = i;
        } else if (!strcasecmp(key, "volume")) {
            if (parse_float(v, 0.0f, 1.0f, &f)) cfg->audio_volume = f;
        }
    } else if (sec == SEC_RUNTIME) {
        if (!strcasecmp(key, "potato")) {
            i = parse_bool(v);
            if (i >= 0) cfg->potato = i;
        } else if (!strcasecmp(key, "skip_intro")) {
            i = parse_bool(v);
            if (i >= 0) cfg->skip_intro = i;
        } else if (!strcasecmp(key, "headless")) {
            i = parse_bool(v);
            if (i >= 0) cfg->headless = i;
        } else if (!strcasecmp(key, "perf_hud") || !strcasecmp(key, "perf")) {
            i = parse_bool(v);
            if (i >= 0) cfg->perf_hud = i;
        } else if (!strcasecmp(key, "permissive")) {
            i = parse_bool(v);
            if (i >= 0) cfg->permissive = i;
        }
    } else if (sec == SEC_UI) {
        if (!strcasecmp(key, "first_run_hint_shown")) {
            i = parse_bool(v);
            if (i >= 0) cfg->first_run_hint_shown = i;
        }
    } else if (sec == SEC_UPDATES) {
        if (!strcasecmp(key, "check")) {
            i = parse_bool(v);
            if (i >= 0) cfg->update_check = i;
        } else if (!strcasecmp(key, "last_check")) {
            char *end;
            errno = 0;
            long long t = strtoll(v, &end, 10);
            if (!errno && end != v && !*end && t >= 0) cfg->update_last_check = t;
        } else if (!strcasecmp(key, "skipped_version")) {
            if (!*v)
                cfg->update_skipped[0] = 0;
            else if (is_version(v, sizeof cfg->update_skipped))
                snprintf(cfg->update_skipped, sizeof cfg->update_skipped, "%s", v);
        }
    } else if (sec == SEC_PHOTO) {
        if (!strcasecmp(key, "enabled")) {
            i = parse_bool(v);
            if (i >= 0) cfg->photo_enabled = i;
        } else if (!strcasecmp(key, "dir")) {
            if (strlen(v) < sizeof cfg->photo_dir) snprintf(cfg->photo_dir, sizeof cfg->photo_dir, "%s", v);
        }
    } else if (sec == SEC_DIAGNOSTICS) {
        if (!strcasecmp(key, "dump_frames")) {
            snprintf(cfg->dump_frames, sizeof cfg->dump_frames, "%s", v);
        } else if (!strcasecmp(key, "dump_dir")) {
            snprintf(cfg->dump_dir, sizeof cfg->dump_dir, "%s", v);
        }
    }
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s))
        s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1]))
        *--e = 0;
    return s;
}

static int section_of(const char *s) {
    if (!strcasecmp(s, "graphics")) return SEC_GRAPHICS;
    if (!strcasecmp(s, "camera")) return SEC_CAMERA;
    if (!strcasecmp(s, "mods")) return SEC_MODS;
    if (!strcasecmp(s, "audio")) return SEC_AUDIO;
    if (!strcasecmp(s, "game")) return SEC_GAME;
    if (!strcasecmp(s, "runtime")) return SEC_RUNTIME;
    if (!strcasecmp(s, "diagnostics")) return SEC_DIAGNOSTICS;
    if (!strcasecmp(s, "ui")) return SEC_UI;
    if (!strcasecmp(s, "updates")) return SEC_UPDATES;
    if (!strcasecmp(s, "photo")) return SEC_PHOTO;
    return SEC_NONE;
}

static int config_path(char *out, size_t n, const char *user_dir) {
    if (!user_dir || !*user_dir) return 0;
    int k = snprintf(out, n, "%s/%s", user_dir, SC3K_CONFIG_FILE);
    return k > 0 && (size_t)k < n;
}

int sc3k_config_load(sc3k_config_t *cfg, const char *user_dir) {
    char path[PATH_MAX];
    if (!cfg || !config_path(path, sizeof path, user_dir)) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return errno == ENOENT ? 1 : -1;
    char line[512];
    int sec = SEC_NONE;
    while (fgets(line, sizeof line, f)) {
        char *s = trim(line);
        if (!*s || *s == '#' || *s == ';') continue;
        if (*s == '[') {
            char *e = strchr(s, ']');
            if (!e) {
                sec = SEC_NONE;
                continue;
            }
            *e = 0;
            sec = section_of(trim(s + 1));
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char *v = eq + 1;
        char *cm = strpbrk(v, "#;");
        if (cm) *cm = 0;
        set_key(cfg, sec, trim(s), trim(v));
    }
    fclose(f);
    return 0;
}

int sc3k_config_save(const sc3k_config_t *cfg, const char *user_dir) {
    char path[PATH_MAX], tmp[PATH_MAX + 32];
    if (!cfg || !config_path(path, sizeof path, user_dir)) return -1;
    if (mkdir(user_dir, 0755) != 0 && errno != EEXIST) return -1;
    int k = snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, (long)getpid());
    if (k <= 0 || (size_t)k >= sizeof tmp) return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    char fps_number[16];
    const char *fps_cap = sc3k_config_fps_cap_name(cfg->fps_cap);
    if (!fps_cap) {
        snprintf(fps_number, sizeof fps_number, "%d", cfg->fps_cap);
        fps_cap = fps_number;
    }
    int bad =
        fprintf(f,
                "# Te Taone 3000 native settings (regenerated by the runtime).\n"
                "[graphics]\n"
                "scale_mode = %s\n"
                "retina_scale = %s\n"
                "fps_cap = %s\n"
                "hud_scale = %.2f\n"
                "start_w = %d\n"
                "start_h = %d\n"
                "fullscreen = %d\n"
                "sharpness = %.3f\n"
                "gpu_glyphs = %d\n"
                "glyph_mode = %s\n"
                "gpu_thread = %d\n"
                "ticker_smooth = %d\n"
                "\n"
                "[camera]\n"
                "modern_camera = %d\n"
                "scroll_speed = %.2f\n"
                "drag_divisor = %d\n"
                "drag_deadzone = %.2f\n"
                "overscroll = %d\n"
                "edge_slide = %d\n"
                "arrows_keep = %d\n"
                "\n"
                "[mods]\n"
                "big_city_enabled = %d\n"
                "big_city_size = %d\n"
                "sim_run_while_scrolling = %d\n"
                "sim_clock_ms = %d\n"
                "sim_siren_fix = %d\n"
                "sim_lv_wrap_fix = %d\n"
                "sim_no_churn = %d\n"
                "spr_budget = %.1f\n"
                "spr_sleep_us = %d\n"
                "hwy_speed = %.2f\n"
                "sim_nopause = %d\n"
                "sim_sandbox = %d\n"
                "sim_gentle = %d\n"
                "sim_gentle_share = %d\n"
                "\n"
                "[audio]\n"
                "enabled = %d\n"
                "volume = %.2f\n"
                "\n"
                "[runtime]\n"
                "potato = %d\n"
                "skip_intro = %d\n"
                "headless = %d\n"
                "perf_hud = %d\n"
                "permissive = %d\n"
                "\n"
                "[diagnostics]\n"
                "dump_frames = %s\n"
                "dump_dir = %s\n",
                sc3k_config_scale_mode_name(cfg->scale_mode), retina_name(cfg->retina_scale), fps_cap,
                (double)cfg->hud_scale, cfg->start_w, cfg->start_h, cfg->fullscreen ? 1 : 0, (double)cfg->sharpness,
                cfg->gpu_glyphs ? 1 : 0, cfg->vector_glyphs ? "vector" : "bitmap", cfg->gpu_thread ? 1 : 0,
                cfg->ticker_smooth ? 1 : 0, cfg->modern_camera ? 1 : 0, (double)cfg->camera_scroll_speed,
                cfg->camera_drag_divisor, (double)cfg->camera_drag_deadzone, cfg->camera_overscroll,
                cfg->camera_edge_slide ? 1 : 0, cfg->camera_arrows_keep ? 1 : 0, cfg->big_city_enabled ? 1 : 0,
                cfg->big_city_size, cfg->sim_run_while_scrolling ? 1 : 0, cfg->sim_clock_ms, cfg->sim_siren_fix ? 1 : 0,
                cfg->sim_lv_wrap_fix ? 1 : 0, cfg->sim_no_churn ? 1 : 0, (double)cfg->spr_budget, cfg->spr_sleep_us,
                (double)cfg->hwy_speed, cfg->sim_nopause ? 1 : 0, cfg->sim_sandbox ? 1 : 0, cfg->sim_gentle ? 1 : 0,
                cfg->sim_gentle_share, cfg->audio_enabled ? 1 : 0, (double)cfg->audio_volume, cfg->potato ? 1 : 0,
                cfg->skip_intro ? 1 : 0, cfg->headless ? 1 : 0, cfg->perf_hud ? 1 : 0, cfg->permissive ? 1 : 0,
                cfg->dump_frames, cfg->dump_dir) < 0;
    if (fprintf(f,
                "\n[game]\nspeed_keys = %d\nautosave_minutes = %d\nautosave_slots = %d\n"
                "modern_trains = %d\nmodern_train_year = %d\nrewards_show_locked = %d\nrewards_show_secret = %d\n"
                "landmark_effects = %d\ncloud_sync = %d\ncloud_dir = %s\n"
                "water_colour = %s\nzoom_keep_tool = %d\nlanguage = %s\n",
                cfg->speed_keys ? 1 : 0, cfg->autosave_minutes, cfg->autosave_slots, cfg->modern_trains ? 1 : 0,
                cfg->modern_train_year, cfg->rewards_show_locked ? 1 : 0, cfg->rewards_show_secret ? 1 : 0,
                cfg->landmark_effects ? 1 : 0, cfg->cloud_sync ? 1 : 0, cfg->cloud_dir,
                sc3k_config_water_colour_name(cfg->water_colour), cfg->zoom_keep_tool ? 1 : 0,
                sc3k_config_language_name(cfg->language)) < 0)
        bad = 1;
    if (fprintf(f, "\n[ui]\nfirst_run_hint_shown = %d\n", cfg->first_run_hint_shown ? 1 : 0) < 0) bad = 1;
    if (fprintf(f, "\n[updates]\ncheck = %d\nlast_check = %lld\nskipped_version = %s\n", cfg->update_check ? 1 : 0,
                (long long)cfg->update_last_check, cfg->update_skipped) < 0)
        bad = 1;
    if (fprintf(f, "\n[photo]\nenabled = %d\ndir = %s\n", cfg->photo_enabled ? 1 : 0, cfg->photo_dir) < 0) bad = 1;
    if (fflush(f) != 0) bad = 1;
    if (fsync(fileno(f)) != 0) bad = 1;
    if (fclose(f) != 0) bad = 1;
    if (bad || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static const char *env(const char *name) {
    const char *v = getenv(name);
    return (v && *v) ? v : NULL;
}

void sc3k_config_apply_env(sc3k_config_t *cfg) {
    const char *v;
    int b;
    if (!cfg) return;
    /* Presets run first so single-knob vars such as SC3K_FPS_CAP can still refine them. */
    v = env("SC3K_PRESET");
    if (v) set_key(cfg, SEC_GRAPHICS, "preset", v);
    v = env("SC3K_POTATO");
    if (v) {
        b = parse_bool(v);
        if (b == 1)
            sc3k_config_apply_preset(cfg, SC3K_PRESET_POTATO);
        else if (b == 0)
            cfg->potato = 0;
    }
    static const struct {
        const char *var;
        int sec;
        const char *key;
    } knobs[] = {
        {"SC3K_FULLSCREEN", SEC_GRAPHICS, "fullscreen"},
        {"SC3K_SHARPNESS", SEC_GRAPHICS, "sharpness"},
        {"SC3K_GPU_GLYPHS", SEC_GRAPHICS, "gpu_glyphs"},
        {"SC3K_GLYPH_MODE", SEC_GRAPHICS, "glyph_mode"},
        {"SC3K_GPU_THREAD", SEC_GRAPHICS, "gpu_thread"},
        {"SC3K_TICKER_SMOOTH", SEC_GRAPHICS, "ticker_smooth"},
        {"SC3K_MODERN_CAMERA", SEC_CAMERA, "modern_camera"},
        {"SC3K_CAMERA_SPEED", SEC_CAMERA, "scroll_speed"},
        {"SC3K_CAMERA_DRAG_DIV", SEC_CAMERA, "drag_divisor"},
        {"SC3K_CAMERA_DEADZONE", SEC_CAMERA, "drag_deadzone"},
        {"SC3K_OVERSCROLL", SEC_CAMERA, "overscroll"},
        {"SC3K_EDGE_SLIDE", SEC_CAMERA, "edge_slide"},
        {"SC3K_ARROWS_KEEP", SEC_CAMERA, "arrows_keep"},
        {"SC3K_BIG_CITY", SEC_MODS, "big_city_enabled"},
        {"SC3K_MAP_SIZE", SEC_MODS, "big_city_size"},
        {"SC3K_SIM_SCROLL", SEC_MODS, "sim_run_while_scrolling"},
        {"SC3K_SIM_CLOCK_MS", SEC_MODS, "sim_clock_ms"},
        {"SC3K_SIREN_FIX", SEC_MODS, "sim_siren_fix"},
        {"SC3K_LV_FIX", SEC_MODS, "sim_lv_wrap_fix"},
        {"SC3K_NO_CHURN", SEC_MODS, "sim_no_churn"},
        {"SC3K_SPR_BUDGET", SEC_MODS, "spr_budget"},
        {"SC3K_SPR_SLEEP_US", SEC_MODS, "spr_sleep_us"},
        {"SC3K_HWY_SPEED", SEC_MODS, "hwy_speed"},
        {"SC3K_NOPAUSE", SEC_MODS, "sim_nopause"},
        {"SC3K_SIM_SANDBOX", SEC_MODS, "sim_sandbox"},
        {"SC3K_SIM_GENTLE", SEC_MODS, "sim_gentle"},
        {"SC3K_SIM_GENTLE_SHARE", SEC_MODS, "sim_gentle_share"},
        {"SC3K_SPEED_KEYS", SEC_GAME, "speed_keys"},
        {"SC3K_AUTOSAVE_MINUTES", SEC_GAME, "autosave_minutes"},
        {"SC3K_AUTOSAVE_SLOTS", SEC_GAME, "autosave_slots"},
        {"SC3K_MODERN_TRAINS", SEC_GAME, "modern_trains"},
        {"SC3K_MODERN_TRAIN_YEAR", SEC_GAME, "modern_train_year"},
        {"SC3K_REWARDS_LOCKED", SEC_GAME, "rewards_show_locked"},
        {"SC3K_REWARDS_SECRET", SEC_GAME, "rewards_show_secret"},
        {"SC3K_LANDMARK_EFFECTS", SEC_GAME, "landmark_effects"},
        {"SC3K_WATER_COLOUR", SEC_GAME, "water_colour"},
        {"SC3K_ZOOM_KEEP_TOOL", SEC_GAME, "zoom_keep_tool"},
        {"SC3K_LANGUAGE", SEC_GAME, "language"},
        {"SC3K_UPDATE_CHECK", SEC_UPDATES, "check"},
        {"SC3K_CLOUD_SYNC", SEC_GAME, "cloud_sync"},
        {"SC3K_CLOUD_DIR", SEC_GAME, "cloud_dir"},
        {"SC3K_SCALE_MODE", SEC_GRAPHICS, "scale_mode"},
        {"SC3K_RETINA_SCALE", SEC_GRAPHICS, "retina_scale"},
        {"SC3K_FPS_CAP", SEC_GRAPHICS, "fps_cap"},
        {"SC3K_HUD_SCALE", SEC_GRAPHICS, "hud_scale"},
        {"SC3K_START_W", SEC_GRAPHICS, "start_w"},
        {"SC3K_START_H", SEC_GRAPHICS, "start_h"},
        {"SC3K_AUDIO", SEC_AUDIO, "enabled"},
        {"SC3K_AUDIO_VOLUME", SEC_AUDIO, "volume"},
        {"SC3K_SKIP_INTRO", SEC_RUNTIME, "skip_intro"},
        {"SC3K_HEADLESS", SEC_RUNTIME, "headless"},
        {"SC3K_PERF", SEC_RUNTIME, "perf_hud"},
        {"SC3K_PERMISSIVE", SEC_RUNTIME, "permissive"},
        {"SC3K_PHOTO", SEC_PHOTO, "enabled"},
        {"SC3K_PHOTO_DIR", SEC_PHOTO, "dir"},
        {"SC3K_DUMP_FRAMES", SEC_DIAGNOSTICS, "dump_frames"},
        {"SC3K_DUMP_DIR", SEC_DIAGNOSTICS, "dump_dir"},
    };
    for (size_t k = 0; k < sizeof knobs / sizeof knobs[0]; k++) {
        v = env(knobs[k].var);
        if (v) set_key(cfg, knobs[k].sec, knobs[k].key, v);
    }
}

/* Tokens are "N" or "N-M"; malformed tokens are skipped instead of aborting the whole list. */
int sc3k_config_should_dump_frame(const sc3k_config_t *cfg, uint64_t frame_idx) {
    if (!cfg) return 0;
    const char *s = cfg->dump_frames;
    while (*s && isspace((unsigned char)*s))
        s++;
    if (!*s) return 0;
    if (!strncasecmp(s, "all", 3) && (!s[3] || isspace((unsigned char)s[3]) || s[3] == ',')) return 1;
    if (*s == '*') return 1;

    const char *p = s;
    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == ','))
            p++;
        if (!*p) break;
        char *end;
        errno = 0;
        unsigned long long lo = strtoull(p, &end, 10);
        if (end == p) {
            while (*p && *p != ',')
                p++;
            continue;
        }
        unsigned long long hi = lo;
        p = end;
        while (*p && isspace((unsigned char)*p))
            p++;
        if (*p == '-') {
            const char *hs = p + 1;
            while (*hs && isspace((unsigned char)*hs))
                hs++;
            unsigned long long parsed = strtoull(hs, &end, 10);
            if (end != hs) {
                hi = parsed;
                p = end;
            }
        }
        while (*p && isspace((unsigned char)*p))
            p++;
        if (*p && *p != ',') {
            while (*p && *p != ',')
                p++;
            continue;
        }
        if (!errno && frame_idx >= lo && frame_idx <= hi) return 1;
    }
    return 0;
}
