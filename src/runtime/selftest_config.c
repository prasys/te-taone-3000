#define _DARWIN_C_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sc3k_config.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (cond) {                                                                                                    \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, (msg));                                          \
        }                                                                                                              \
    } while (0)

static int nearf(float a, float b) {
    return fabsf(a - b) < 0.005f;
}

static void clear_env(void) {
    static const char *const vars[] = {
        "SC3K_PRESET",
        "SC3K_POTATO",
        "SC3K_SCALE_MODE",
        "SC3K_RETINA_SCALE",
        "SC3K_FPS_CAP",
        "SC3K_HUD_SCALE",
        "SC3K_SKIP_INTRO",
        "SC3K_HEADLESS",
        "SC3K_AUDIO",
        "SC3K_AUDIO_VOLUME",
        "SC3K_PERF",
        "SC3K_PERMISSIVE",
        "SC3K_START_W",
        "SC3K_START_H",
        "SC3K_DUMP_FRAMES",
        "SC3K_DUMP_DIR",
        "SC3K_FULLSCREEN",
        "SC3K_SHARPNESS",
        "SC3K_GPU_GLYPHS",
        "SC3K_GLYPH_MODE",
        "SC3K_GPU_THREAD",
        "SC3K_TICKER_SMOOTH",
        "SC3K_MODERN_CAMERA",
        "SC3K_CAMERA_SPEED",
        "SC3K_CAMERA_DRAG_DIV",
        "SC3K_CAMERA_DEADZONE",
        "SC3K_OVERSCROLL",
        "SC3K_EDGE_SLIDE",
        "SC3K_ARROWS_KEEP",
        "SC3K_BIG_CITY",
        "SC3K_MAP_SIZE",
        "SC3K_SIM_SCROLL",
        "SC3K_SIM_CLOCK_MS",
        "SC3K_SIREN_FIX",
        "SC3K_LV_FIX",
        "SC3K_NO_CHURN",
        "SC3K_SPR_BUDGET",
        "SC3K_SPR_SLEEP_US",
        "SC3K_HWY_SPEED",
        "SC3K_NOPAUSE",
        "SC3K_SIM_SANDBOX",
        "SC3K_SIM_GENTLE",
        "SC3K_SIM_GENTLE_SHARE",
        "SC3K_MODERN_TRAINS",
        "SC3K_MODERN_TRAIN_YEAR",
        "SC3K_REWARDS_LOCKED",
        "SC3K_REWARDS_SECRET",
        "SC3K_LANDMARK_EFFECTS",
        "SC3K_WATER_COLOUR",
        "SC3K_ZOOM_KEEP_TOOL",
        "SC3K_LANGUAGE",
    };
    for (size_t i = 0; i < sizeof vars / sizeof *vars; i++)
        unsetenv(vars[i]);
}

static void check_defaults(void) {
    sc3k_config_t c;
    sc3k_config_defaults(&c);
    CHECK(c.scale_mode == SC3K_SCALE_SHARP, "default scale_mode sharp");
    CHECK(c.retina_scale == SC3K_RETINA_AUTO, "default retina_scale auto");
    CHECK(c.fps_cap == SC3K_FPS_AUTO, "default fps_cap auto");
    CHECK(nearf(c.hud_scale, 0.0f), "default hud_scale 0 (auto)");
    CHECK(c.potato == 0, "default potato 0");
    CHECK(c.skip_intro == 1, "default skip_intro 1");
    CHECK(c.headless == 0, "default headless 0");
    CHECK(c.audio_enabled == 1, "default audio_enabled 1");
    CHECK(nearf(c.audio_volume, 0.85f), "default audio_volume 0.85");
    CHECK(c.perf_hud == 0, "default perf_hud 0");
    CHECK(c.permissive == 0, "default permissive 0");
    CHECK(c.start_w == 0 && c.start_h == 0, "default resolution matches the display");
    CHECK(c.dump_frames[0] == 0 && c.dump_dir[0] == 0, "default dump strings empty");

    CHECK(c.fullscreen == 0, "default fullscreen 0");
    CHECK(nearf(c.sharpness, 0.55f), "default sharpness 0.55");
    CHECK(c.gpu_glyphs == 1 && c.gpu_thread == 1, "default gpu glyph/thread on");
    CHECK(c.vector_glyphs == 1, "default glyph_mode vector");
    CHECK(c.ticker_smooth == 0, "default ticker_smooth off (stock 2 px / 50 ms)");
    CHECK(c.modern_camera == 1, "default modern_camera 1");
    CHECK(nearf(c.camera_scroll_speed, 24.0f), "default scroll speed 24");
    CHECK(c.camera_drag_divisor == 3, "default drag divisor 3");
    CHECK(nearf(c.camera_drag_deadzone, 4.0f), "default drag deadzone 4");
    CHECK(c.camera_overscroll == 75, "default overscroll 75");
    CHECK(c.camera_edge_slide == 1 && c.camera_arrows_keep == 1, "default camera slide/arrows on");
    CHECK(c.big_city_enabled == 1 && c.big_city_size == 512, "default big city 512");
    CHECK(c.sim_run_while_scrolling == 1, "default sim runs while scrolling");
    CHECK(c.sim_clock_ms == 50, "default sim clock 50ms");
    CHECK(nearf(c.spr_budget, 40.0f) && c.spr_sleep_us == 1000, "default sprite loader tuning");
    CHECK(nearf(c.hwy_speed, 1.5f) && c.sim_nopause == 0, "default highway speed and nopause");
    CHECK(c.sim_siren_fix == 0 && c.sim_lv_wrap_fix == 1, "default siren fix off pending live verification; LV fix on");
    CHECK(c.sim_no_churn == 0, "default sim_no_churn 0");
    CHECK(c.sim_sandbox == 0 && c.sim_gentle == 0 && c.sim_gentle_share == 25, "default abandonment options");
    CHECK(c.water_colour == SC3K_WATER_ORIGINAL, "default water colour original");
    CHECK(c.zoom_keep_tool == 1, "default zoom_keep_tool on");
    CHECK(c.language == SC3K_LANGUAGE_AUTO, "default language auto");
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_BALANCED, "defaults are the balanced preset");
}

static void check_presets(void) {
    sc3k_config_t c;
    sc3k_config_defaults(&c);

    sc3k_config_apply_preset(&c, SC3K_PRESET_POTATO);
    CHECK(c.scale_mode == SC3K_SCALE_NEAREST, "potato scale nearest");
    CHECK(c.retina_scale == SC3K_RETINA_1X, "potato retina 1x");
    CHECK(c.fps_cap == 45, "potato fps 45");
    CHECK(c.potato == 1, "potato flag set");
    CHECK(c.start_w == 800 && c.start_h == 600, "potato window 800x600");
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_POTATO, "detect POTATO");

    sc3k_config_apply_preset(&c, SC3K_PRESET_BALANCED);
    CHECK(c.scale_mode == SC3K_SCALE_SHARP && c.retina_scale == SC3K_RETINA_AUTO, "balanced mode/retina");
    CHECK(c.fps_cap == SC3K_FPS_AUTO && c.potato == 0, "balanced fps auto/flag");
    CHECK(c.start_w == 0 && c.start_h == 0, "balanced matches the display");
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_BALANCED, "detect BALANCED");

    sc3k_config_apply_preset(&c, SC3K_PRESET_QUALITY);
    CHECK(c.scale_mode == SC3K_SCALE_METALFX, "quality scale metalfx");
    CHECK(c.retina_scale == SC3K_RETINA_2X, "quality retina 2x");
    CHECK(c.fps_cap == SC3K_FPS_AUTO && c.potato == 0, "quality fps auto/flag");
    CHECK(c.start_w == 0 && c.start_h == 0, "quality matches the display");
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_QUALITY, "detect QUALITY");

    sc3k_config_apply_preset(&c, SC3K_PRESET_POTATO);
    c.skip_intro = 0;
    c.audio_volume = 0.2f;
    c.sharpness = 0.9f;
    c.big_city_size = 1024;
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_POTATO, "non-preset fields do not change detection");

    c.fps_cap = 50;
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_CUSTOM, "mutated fps detects CUSTOM");
    CHECK(sc3k_config_detect_preset(NULL) == SC3K_PRESET_CUSTOM, "NULL detects CUSTOM");
}

static void check_names(void) {
    CHECK(!strcmp(sc3k_config_preset_name(SC3K_PRESET_POTATO), "potato"), "preset name potato");
    CHECK(!strcmp(sc3k_config_preset_name(SC3K_PRESET_BALANCED), "balanced"), "preset name balanced");
    CHECK(!strcmp(sc3k_config_preset_name(SC3K_PRESET_QUALITY), "quality"), "preset name quality");
    CHECK(!strcmp(sc3k_config_preset_name(SC3K_PRESET_CUSTOM), "custom"), "preset name custom");
    CHECK(sc3k_config_preset_name((sc3k_preset_t)99) == NULL, "out-of-range preset name NULL");

    CHECK(sc3k_config_parse_preset("low") == SC3K_PRESET_POTATO, "alias low -> potato");
    CHECK(sc3k_config_parse_preset("fast") == SC3K_PRESET_POTATO, "alias fast -> potato");
    CHECK(sc3k_config_parse_preset("default") == SC3K_PRESET_BALANCED, "alias default -> balanced");
    CHECK(sc3k_config_parse_preset("ultra") == SC3K_PRESET_QUALITY, "alias ultra -> quality");
    CHECK(sc3k_config_parse_preset("Potato") == SC3K_PRESET_POTATO, "preset parse is case-insensitive");
    CHECK(sc3k_config_parse_preset("bogus") == -1, "invalid preset returns -1");
    CHECK(sc3k_config_parse_preset(NULL) == -1, "NULL preset returns -1");
}

static void check_scale_modes(void) {
    CHECK(!strcmp(sc3k_config_scale_mode_name(SC3K_SCALE_NEAREST), "nearest"), "scale name nearest");
    CHECK(!strcmp(sc3k_config_scale_mode_name(SC3K_SCALE_LINEAR), "linear"), "scale name linear");
    CHECK(!strcmp(sc3k_config_scale_mode_name(SC3K_SCALE_METALFX), "metalfx"), "scale name metalfx");
    CHECK(!strcmp(sc3k_config_scale_mode_name(SC3K_SCALE_SHARP), "sharp"), "scale name sharp");
    CHECK(!strcmp(sc3k_config_scale_mode_name(SC3K_SCALE_INTEGER), "integer"), "scale name integer");
    CHECK(sc3k_config_scale_mode_name((sc3k_scale_mode_t)-1) == NULL, "out-of-range scale name NULL");
    CHECK(sc3k_config_scale_mode_name((sc3k_scale_mode_t)5) == NULL, "past-end scale name NULL");

    CHECK(sc3k_config_parse_scale_mode("LINEAR") == SC3K_SCALE_LINEAR, "scale parse linear");
    CHECK(sc3k_config_parse_scale_mode("sharp") == SC3K_SCALE_SHARP, "scale parse sharp");
    CHECK(sc3k_config_parse_scale_mode("integer") == SC3K_SCALE_INTEGER, "scale parse integer");
    CHECK(sc3k_config_parse_scale_mode("fx") == SC3K_SCALE_METALFX, "alias fx -> metalfx");
    CHECK(sc3k_config_parse_scale_mode("spatial") == SC3K_SCALE_METALFX, "alias spatial -> metalfx");
    CHECK(sc3k_config_parse_scale_mode("smooth") == SC3K_SCALE_LINEAR, "alias smooth -> linear");
    CHECK(sc3k_config_parse_scale_mode("sharp-bilinear") == SC3K_SCALE_SHARP, "alias sharp-bilinear -> sharp");
    CHECK(sc3k_config_parse_scale_mode("cas") == SC3K_SCALE_SHARP, "alias cas -> sharp");
    CHECK(sc3k_config_parse_scale_mode("int") == SC3K_SCALE_INTEGER, "alias int -> integer");
    CHECK(sc3k_config_parse_scale_mode("pixel") == SC3K_SCALE_INTEGER, "alias pixel -> integer");
    CHECK(sc3k_config_parse_scale_mode("bogus") == -1, "invalid scale mode returns -1");
    CHECK(sc3k_config_parse_scale_mode(NULL) == -1, "NULL scale mode returns -1");
}

static void check_snap(void) {
    CHECK(sc3k_config_snap_map_size(0) == 256, "snap 0 -> 256");
    CHECK(sc3k_config_snap_map_size(256) == 256, "snap 256 -> 256");
    CHECK(sc3k_config_snap_map_size(384) == 256, "snap 384 -> 256");
    CHECK(sc3k_config_snap_map_size(385) == 512, "snap 385 -> 512");
    CHECK(sc3k_config_snap_map_size(512) == 512, "snap 512 -> 512");
    CHECK(sc3k_config_snap_map_size(575) == 512, "snap 575 -> 512");
    CHECK(sc3k_config_snap_map_size(600) == 640, "snap 600 -> 640");
    CHECK(sc3k_config_snap_map_size(640) == 640, "snap 640 -> 640");
    CHECK(sc3k_config_snap_map_size(704) == 768, "snap 704 -> 768");
    CHECK(sc3k_config_snap_map_size(768) == 768, "snap 768 -> 768");
    CHECK(sc3k_config_snap_map_size(832) == 896, "snap 832 -> 896");
    CHECK(sc3k_config_snap_map_size(900) == 896, "snap 900 -> 896");
    CHECK(sc3k_config_snap_map_size(960) == 1024, "snap 960 -> 1024");
    CHECK(sc3k_config_snap_map_size(1024) == 1024, "snap 1024 -> 1024");
    CHECK(sc3k_config_snap_map_size(2048) == 1024, "snap 2048 -> 1024");
    CHECK(sc3k_config_snap_map_size(-5) == 256, "snap negative -> 256");
}

static void check_fps_caps(void) {
    int cap = 0;
    CHECK(sc3k_config_parse_fps_cap("auto", &cap) && cap == SC3K_FPS_AUTO, "parse fps auto");
    CHECK(sc3k_config_parse_fps_cap("DISPLAY", &cap) && cap == SC3K_FPS_DISPLAY, "parse fps display");
    CHECK(sc3k_config_parse_fps_cap("50", &cap) && cap == 50, "parse numeric fps cap");
    CHECK(!sc3k_config_parse_fps_cap("fast", &cap), "reject invalid fps mode");
    CHECK(sc3k_config_resolve_fps_cap(SC3K_FPS_AUTO, 100) == 50, "auto 100Hz resolves to 50fps");
    CHECK(sc3k_config_resolve_fps_cap(SC3K_FPS_AUTO, 120) == 60, "auto 120Hz resolves to 60fps");
    CHECK(sc3k_config_resolve_fps_cap(SC3K_FPS_AUTO, 144) == 48, "auto 144Hz resolves to 48fps");
    CHECK(sc3k_config_resolve_fps_cap(SC3K_FPS_AUTO, 60) == 60, "auto 60Hz resolves to 60fps");
    CHECK(sc3k_config_resolve_fps_cap(SC3K_FPS_AUTO, 75) == 25, "auto 75Hz uses largest integer divisor");
    CHECK(sc3k_config_resolve_fps_cap(SC3K_FPS_DISPLAY, 100) == 100, "display mode follows 100Hz");
    CHECK(sc3k_config_resolve_fps_cap(45, 100) == 45, "numeric mode stays unchanged");
}

static void check_env(void) {
    sc3k_config_t c;
    clear_env();

    sc3k_config_defaults(&c);
    setenv("SC3K_POTATO", "1", 1);
    sc3k_config_apply_env(&c);
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_POTATO, "SC3K_POTATO=1 applies POTATO");

    setenv("SC3K_RETINA_SCALE", "2x", 1);
    setenv("SC3K_SCALE_MODE", "linear", 1);
    setenv("SC3K_FPS_CAP", "30", 1);
    setenv("SC3K_HUD_SCALE", "1.5", 1);
    setenv("SC3K_START_W", "640", 1);
    setenv("SC3K_START_H", "480", 1);
    setenv("SC3K_AUDIO", "0", 1);
    setenv("SC3K_AUDIO_VOLUME", "0.5", 1);
    setenv("SC3K_SKIP_INTRO", "0", 1);
    setenv("SC3K_HEADLESS", "1", 1);
    setenv("SC3K_PERF", "1", 1);
    setenv("SC3K_PERMISSIVE", "1", 1);
    setenv("SC3K_DUMP_FRAMES", "1-3", 1);
    setenv("SC3K_DUMP_DIR", "/tmp/sc3k-frames", 1);
    sc3k_config_defaults(&c);
    sc3k_config_apply_env(&c);
    CHECK(c.scale_mode == SC3K_SCALE_LINEAR, "SC3K_SCALE_MODE overrides potato");
    CHECK(c.retina_scale == SC3K_RETINA_2X, "SC3K_RETINA_SCALE overrides potato");
    CHECK(c.fps_cap == 30, "SC3K_FPS_CAP overrides potato");
    CHECK(nearf(c.hud_scale, 1.5f), "SC3K_HUD_SCALE applied");
    CHECK(c.start_w == 640 && c.start_h == 480, "SC3K_START_W/H applied");
    CHECK(c.audio_enabled == 0, "SC3K_AUDIO=0 applied");
    CHECK(nearf(c.audio_volume, 0.5f), "SC3K_AUDIO_VOLUME applied");
    CHECK(c.skip_intro == 0, "SC3K_SKIP_INTRO applied");
    CHECK(c.headless == 1, "SC3K_HEADLESS applied");
    CHECK(c.perf_hud == 1, "SC3K_PERF applied");
    CHECK(c.permissive == 1, "SC3K_PERMISSIVE applied");
    CHECK(!strcmp(c.dump_frames, "1-3"), "SC3K_DUMP_FRAMES applied");
    CHECK(!strcmp(c.dump_dir, "/tmp/sc3k-frames"), "SC3K_DUMP_DIR applied");
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_CUSTOM, "overridden potato detects CUSTOM");

    setenv("SC3K_FPS_CAP", "auto", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.fps_cap == SC3K_FPS_AUTO, "SC3K_FPS_CAP=auto applied");
    setenv("SC3K_FPS_CAP", "display", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.fps_cap == SC3K_FPS_DISPLAY, "SC3K_FPS_CAP=display applied");

    clear_env();
    sc3k_config_defaults(&c);
    setenv("SC3K_HUD_SCALE", "auto", 1);
    sc3k_config_apply_env(&c);
    CHECK(nearf(c.hud_scale, 0.0f), "SC3K_HUD_SCALE=auto");
    c.hud_scale = 1.25f;
    setenv("SC3K_HUD_SCALE", "0", 1);
    sc3k_config_apply_env(&c);
    CHECK(nearf(c.hud_scale, 0.0f), "SC3K_HUD_SCALE=0 resets to auto");
    clear_env();
    setenv("SC3K_PRESET", "quality", 1);
    sc3k_config_apply_env(&c);
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_QUALITY, "SC3K_PRESET=quality applies QUALITY");

    clear_env();
    sc3k_config_apply_preset(&c, SC3K_PRESET_POTATO);
    setenv("SC3K_FPS_CAP", "9999", 1);
    setenv("SC3K_POTATO", "0", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.fps_cap == 45, "out-of-range SC3K_FPS_CAP ignored");
    CHECK(c.potato == 0, "SC3K_POTATO=0 clears flag only");
    clear_env();
}

static void check_water_and_language(void) {
    CHECK(!strcmp(sc3k_config_water_colour_name(SC3K_WATER_ORIGINAL), "original"), "water name original");
    CHECK(!strcmp(sc3k_config_water_colour_name(SC3K_WATER_DEEP_OCEAN), "deep_ocean"), "water name deep_ocean");
    CHECK(!strcmp(sc3k_config_water_colour_name(SC3K_WATER_CLEAR_BLUE), "clear_blue"), "water name clear_blue");
    CHECK(!strcmp(sc3k_config_water_colour_name(SC3K_WATER_RIVER_TEAL), "river_teal"), "water name river_teal");
    CHECK(sc3k_config_water_colour_name((sc3k_water_colour_t)4) == NULL, "out-of-range water name NULL");
    CHECK(sc3k_config_water_colour_name((sc3k_water_colour_t)-1) == NULL, "negative water name NULL");
    CHECK(sc3k_config_parse_water_colour("original") == SC3K_WATER_ORIGINAL, "parse water original");
    CHECK(sc3k_config_parse_water_colour("DEEP_OCEAN") == SC3K_WATER_DEEP_OCEAN, "parse water case-insensitive");
    CHECK(sc3k_config_parse_water_colour("clear_blue") == SC3K_WATER_CLEAR_BLUE, "parse water clear_blue");
    CHECK(sc3k_config_parse_water_colour("River_Teal") == SC3K_WATER_RIVER_TEAL, "parse water river_teal");
    CHECK(sc3k_config_parse_water_colour("deep blue") == -1, "parse water rejects unknown");
    CHECK(sc3k_config_parse_water_colour("") == -1, "parse water rejects empty");
    CHECK(sc3k_config_parse_water_colour(NULL) == -1, "parse water rejects NULL");

    static const struct {
        sc3k_language_t lang;
        const char *name, *label, *folder;
        int number;
    } langs[] = {
        {SC3K_LANGUAGE_AUTO, "auto", "Automatic", NULL, 0},
        {SC3K_LANGUAGE_ENGLISH, "english", "English", "ENGLISH", 1},
        {SC3K_LANGUAGE_ENGLISH_UK, "english_uk", "English (UK)", "English-UK", 2},
        {SC3K_LANGUAGE_FRENCH, "french", "Français", "FRENCH", 3},
        {SC3K_LANGUAGE_GERMAN, "german", "Deutsch", "GERMAN", 4},
        {SC3K_LANGUAGE_ITALIAN, "italian", "Italiano", "ITALIAN", 5},
        {SC3K_LANGUAGE_DUTCH, "dutch", "Nederlands", "DUTCH", 7},
        {SC3K_LANGUAGE_SWEDISH, "swedish", "Svenska", "SWEDISH", 9},
    };
    for (size_t i = 0; i < sizeof langs / sizeof *langs; i++) {
        char msg[128];
        const char *name = sc3k_config_language_name(langs[i].lang);
        snprintf(msg, sizeof msg, "language name %s", langs[i].name);
        CHECK(name && !strcmp(name, langs[i].name), msg);
        snprintf(msg, sizeof msg, "language label %s", langs[i].name);
        const char *label = sc3k_config_language_label(langs[i].lang);
        CHECK(label && !strcmp(label, langs[i].label), msg);
        snprintf(msg, sizeof msg, "language folder %s", langs[i].name);
        const char *folder = sc3k_config_language_folder(langs[i].lang);
        CHECK(langs[i].folder ? (folder && !strcmp(folder, langs[i].folder)) : folder == NULL, msg);
        snprintf(msg, sizeof msg, "language number %s", langs[i].name);
        CHECK(sc3k_config_language_number(langs[i].lang) == langs[i].number, msg);
        snprintf(msg, sizeof msg, "language parse %s", langs[i].name);
        CHECK(sc3k_config_parse_language(langs[i].name) == (int)langs[i].lang, msg);
    }
    CHECK(sc3k_config_language_name(SC3K_LANGUAGE_DUTCH) &&
              !strcmp(sc3k_config_language_name(SC3K_LANGUAGE_DUTCH), "dutch"),
          "language name dutch");
    CHECK(sc3k_config_parse_language("GERMAN") == SC3K_LANGUAGE_GERMAN, "language parse case-insensitive");
    CHECK(sc3k_config_parse_language("english-uk") == -1, "language parse expects english_uk");
    CHECK(sc3k_config_parse_language("klingon") == -1, "language parse rejects unknown");
    CHECK(sc3k_config_parse_language(NULL) == -1, "language parse rejects NULL");
    CHECK(sc3k_config_language_name((sc3k_language_t)8) == NULL, "out-of-range language name NULL");
    CHECK(sc3k_config_language_label((sc3k_language_t)8) == NULL, "out-of-range language label NULL");
    CHECK(sc3k_config_language_folder((sc3k_language_t)8) == NULL, "out-of-range language folder NULL");
    CHECK(sc3k_config_language_number((sc3k_language_t)8) == -1, "out-of-range language number -1");
    CHECK(sc3k_config_language_number((sc3k_language_t)-1) == -1, "negative language number -1");

    CHECK(sc3k_config_language_available(SC3K_LANGUAGE_AUTO, NULL), "automatic language is always available");
    CHECK(!sc3k_config_language_available(SC3K_LANGUAGE_ENGLISH, NULL), "no game dir: no explicit language");
    CHECK(!sc3k_config_language_available(SC3K_LANGUAGE_ENGLISH, ""), "empty game dir: no explicit language");

    char root[] = "/tmp/sc3k_lang_XXXXXX";
    char *dir = mkdtemp(root);
    CHECK(dir != NULL, "mkdtemp language tree");
    if (dir) {
        char p[512];
        snprintf(p, sizeof p, "%s/Apps", dir);
        CHECK(mkdir(p, 0755) == 0, "mkdir Apps");
        snprintf(p, sizeof p, "%s/Apps/Res", dir);
        CHECK(mkdir(p, 0755) == 0, "mkdir Res");
        snprintf(p, sizeof p, "%s/Apps/Res/Text", dir);
        CHECK(mkdir(p, 0755) == 0, "mkdir Text");
        snprintf(p, sizeof p, "%s/Apps/Res/Text/english", dir);
        CHECK(mkdir(p, 0755) == 0, "mkdir lowercase english folder");
        snprintf(p, sizeof p, "%s/Apps/Res/Text/english/SC3StringsApp.ixf", dir);
        FILE *f = fopen(p, "w");
        CHECK(f != NULL, "write lowercase english string file");
        if (f) fclose(f);
        snprintf(p, sizeof p, "%s/Apps/Res/Text/English-UK", dir);
        CHECK(mkdir(p, 0755) == 0, "mkdir English-UK folder");
        snprintf(p, sizeof p, "%s/Apps/Res/Text/English-UK/SC3StringsApp.IXF", dir);
        f = fopen(p, "w");
        CHECK(f != NULL, "write English-UK string file");
        if (f) fclose(f);
        snprintf(p, sizeof p, "%s/Apps/Res/Text/GERMAN", dir);
        CHECK(mkdir(p, 0755) == 0, "mkdir German folder without strings");
        snprintf(p, sizeof p, "%s/Apps/Res/Text/DUTCH", dir);
        f = fopen(p, "w");
        CHECK(f != NULL, "write Dutch as a file, not a folder");
        if (f) fclose(f);

        CHECK(sc3k_config_language_available(SC3K_LANGUAGE_ENGLISH, dir), "english found case-insensitively");
        CHECK(sc3k_config_language_available(SC3K_LANGUAGE_ENGLISH_UK, dir), "english_uk found");
        CHECK(!sc3k_config_language_available(SC3K_LANGUAGE_GERMAN, dir), "german without strings unavailable");
        CHECK(!sc3k_config_language_available(SC3K_LANGUAGE_DUTCH, dir), "dutch file is not a folder");
        CHECK(!sc3k_config_language_available(SC3K_LANGUAGE_FRENCH, dir), "missing french folder unavailable");
        CHECK(!sc3k_config_language_available(SC3K_LANGUAGE_SWEDISH, dir), "missing swedish folder unavailable");
        CHECK(sc3k_config_effective_language(SC3K_LANGUAGE_ENGLISH, dir) == SC3K_LANGUAGE_ENGLISH,
              "effective keeps installed english");
        CHECK(sc3k_config_effective_language(SC3K_LANGUAGE_ENGLISH_UK, dir) == SC3K_LANGUAGE_ENGLISH_UK,
              "effective keeps installed english_uk");
        CHECK(sc3k_config_effective_language(SC3K_LANGUAGE_FRENCH, dir) == SC3K_LANGUAGE_AUTO,
              "missing french falls back to automatic");
        CHECK(sc3k_config_effective_language(SC3K_LANGUAGE_AUTO, dir) == SC3K_LANGUAGE_AUTO,
              "automatic stays automatic");
        CHECK(sc3k_config_effective_language((sc3k_language_t)99, dir) == SC3K_LANGUAGE_AUTO,
              "invalid language falls back to automatic");

        unlink(p);
        snprintf(p, sizeof p, "%s/Apps/Res/Text/English-UK/SC3StringsApp.IXF", dir);
        unlink(p);
        snprintf(p, sizeof p, "%s/Apps/Res/Text/english/SC3StringsApp.ixf", dir);
        unlink(p);
        snprintf(p, sizeof p, "%s/Apps/Res/Text/english", dir);
        rmdir(p);
        snprintf(p, sizeof p, "%s/Apps/Res/Text/English-UK", dir);
        rmdir(p);
        snprintf(p, sizeof p, "%s/Apps/Res/Text/GERMAN", dir);
        rmdir(p);
        snprintf(p, sizeof p, "%s/Apps/Res/Text", dir);
        rmdir(p);
        snprintf(p, sizeof p, "%s/Apps/Res", dir);
        rmdir(p);
        snprintf(p, sizeof p, "%s/Apps", dir);
        rmdir(p);
        rmdir(dir);
    }
}

/* [game]: water colour, zoom keep tool and game language through env, ini round-trip and invalid values. */
static void check_game_new_options(void) {
    clear_env();
    sc3k_config_t c;
    sc3k_config_defaults(&c);
    setenv("SC3K_WATER_COLOUR", "river_teal", 1);
    setenv("SC3K_ZOOM_KEEP_TOOL", "0", 1);
    setenv("SC3K_LANGUAGE", "swedish", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.water_colour == SC3K_WATER_RIVER_TEAL, "SC3K_WATER_COLOUR applied");
    CHECK(c.zoom_keep_tool == 0, "SC3K_ZOOM_KEEP_TOOL applied");
    CHECK(c.language == SC3K_LANGUAGE_SWEDISH, "SC3K_LANGUAGE applied");

    clear_env();
    sc3k_config_defaults(&c);
    setenv("SC3K_WATER_COLOUR", "muddy", 1);
    setenv("SC3K_ZOOM_KEEP_TOOL", "sometimes", 1);
    setenv("SC3K_LANGUAGE", "klingon", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.water_colour == SC3K_WATER_ORIGINAL && c.zoom_keep_tool == 1 && c.language == SC3K_LANGUAGE_AUTO,
          "invalid new [game] environment values keep defaults");
    clear_env();

    char dir[] = "/tmp/sc3k_gameopts_XXXXXX";
    CHECK(mkdtemp(dir) != NULL, "mkdtemp game options");
    c.water_colour = SC3K_WATER_CLEAR_BLUE;
    c.zoom_keep_tool = 0;
    c.language = SC3K_LANGUAGE_FRENCH;
    CHECK(sc3k_config_save(&c, dir) == 0, "save new game options");
    sc3k_config_t loaded;
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load new game options");
    CHECK(loaded.water_colour == SC3K_WATER_CLEAR_BLUE && loaded.zoom_keep_tool == 0 &&
              loaded.language == SC3K_LANGUAGE_FRENCH,
          "round-trip water colour, zoom keep tool and language");

    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, SC3K_CONFIG_FILE);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL, "write new game options ini");
    if (f) {
        fprintf(f, "[game]\nwater_colour = neon\nzoom_keep_tool = maybe\nlanguage = klingon\n");
        fclose(f);
    }
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load invalid new game options");
    CHECK(loaded.water_colour == SC3K_WATER_ORIGINAL && loaded.zoom_keep_tool == 1 &&
              loaded.language == SC3K_LANGUAGE_AUTO,
          "invalid new game options ini values ignored");

    f = fopen(path, "w");
    CHECK(f != NULL, "write scripted new game options ini");
    if (f) {
        fprintf(f, "[game]\nwater_colour = deep_ocean\nzoom_keep_tool = false\nlanguage = english_uk\n");
        fclose(f);
    }
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load scripted new game options");
    CHECK(loaded.water_colour == SC3K_WATER_DEEP_OCEAN && loaded.zoom_keep_tool == 0 &&
              loaded.language == SC3K_LANGUAGE_ENGLISH_UK,
          "scripted new game options applied");
    unlink(path);
    rmdir(dir);
    clear_env();
}

static void check_env_camera_mods(void) {
    sc3k_config_t c;
    clear_env();

    sc3k_config_defaults(&c);
    setenv("SC3K_FULLSCREEN", "1", 1);
    setenv("SC3K_SHARPNESS", "0.9", 1);
    setenv("SC3K_GPU_GLYPHS", "0", 1);
    setenv("SC3K_GLYPH_MODE", "bitmap", 1);
    setenv("SC3K_GPU_THREAD", "0", 1);
    setenv("SC3K_TICKER_SMOOTH", "1", 1);
    setenv("SC3K_MODERN_CAMERA", "0", 1);
    setenv("SC3K_CAMERA_SPEED", "41.5", 1);
    setenv("SC3K_CAMERA_DRAG_DIV", "7", 1);
    setenv("SC3K_CAMERA_DEADZONE", "9.5", 1);
    setenv("SC3K_OVERSCROLL", "88", 1);
    setenv("SC3K_EDGE_SLIDE", "0", 1);
    setenv("SC3K_ARROWS_KEEP", "0", 1);
    setenv("SC3K_BIG_CITY", "0", 1);
    setenv("SC3K_MAP_SIZE", "600", 1);
    setenv("SC3K_SIM_SCROLL", "0", 1);
    setenv("SC3K_SIM_CLOCK_MS", "33", 1);
    setenv("SC3K_SIREN_FIX", "0", 1);
    setenv("SC3K_LV_FIX", "0", 1);
    setenv("SC3K_NO_CHURN", "1", 1);
    setenv("SC3K_SPR_BUDGET", "75", 1);
    setenv("SC3K_SPR_SLEEP_US", "750", 1);
    setenv("SC3K_HWY_SPEED", "2.25", 1);
    setenv("SC3K_NOPAUSE", "1", 1);
    setenv("SC3K_SIM_SANDBOX", "1", 1);
    setenv("SC3K_SIM_GENTLE", "1", 1);
    setenv("SC3K_SIM_GENTLE_SHARE", "40", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.fullscreen == 1, "SC3K_FULLSCREEN applied");
    CHECK(nearf(c.sharpness, 0.9f), "SC3K_SHARPNESS applied");
    CHECK(c.gpu_glyphs == 0 && c.gpu_thread == 0, "SC3K_GPU_GLYPHS/THREAD applied");
    CHECK(c.vector_glyphs == 0, "SC3K_GLYPH_MODE=bitmap applied");
    CHECK(c.ticker_smooth == 1, "SC3K_TICKER_SMOOTH applied");
    CHECK(c.modern_camera == 0, "SC3K_MODERN_CAMERA applied");
    CHECK(nearf(c.camera_scroll_speed, 41.5f), "SC3K_CAMERA_SPEED applied");
    CHECK(c.camera_drag_divisor == 7, "SC3K_CAMERA_DRAG_DIV applied");
    CHECK(nearf(c.camera_drag_deadzone, 9.5f), "SC3K_CAMERA_DEADZONE applied");
    CHECK(c.camera_overscroll == 88, "SC3K_OVERSCROLL applied");
    CHECK(c.camera_edge_slide == 0 && c.camera_arrows_keep == 0, "SC3K_EDGE_SLIDE/ARROWS_KEEP applied");
    CHECK(c.big_city_enabled == 0, "SC3K_BIG_CITY applied");
    CHECK(c.big_city_size == 640, "SC3K_MAP_SIZE snapped to 640");
    CHECK(c.sim_run_while_scrolling == 0, "SC3K_SIM_SCROLL applied");
    CHECK(c.sim_clock_ms == 33, "SC3K_SIM_CLOCK_MS applied");
    CHECK(c.sim_siren_fix == 0 && c.sim_lv_wrap_fix == 0 && c.sim_no_churn == 1, "sim fixes applied");
    CHECK(nearf(c.spr_budget, 75.0f) && c.spr_sleep_us == 750, "sprite loader environment tuning");
    CHECK(nearf(c.hwy_speed, 2.25f) && c.sim_nopause == 1, "highway/nopause environment settings");
    CHECK(c.sim_sandbox == 1 && c.sim_gentle == 1 && c.sim_gentle_share == 40, "abandonment environment settings");

    clear_env();
    sc3k_config_defaults(&c);
    setenv("SC3K_SHARPNESS", "2.0", 1);
    setenv("SC3K_CAMERA_SPEED", "200", 1);
    setenv("SC3K_CAMERA_DRAG_DIV", "0", 1);
    setenv("SC3K_CAMERA_DEADZONE", "-1", 1);
    setenv("SC3K_OVERSCROLL", "99", 1);
    setenv("SC3K_SIM_CLOCK_MS", "2000", 1);
    setenv("SC3K_MAP_SIZE", "junk", 1);
    sc3k_config_apply_env(&c);
    CHECK(nearf(c.sharpness, 0.55f), "out-of-range sharpness keeps default");
    CHECK(nearf(c.camera_scroll_speed, 24.0f), "out-of-range camera speed keeps default");
    CHECK(c.camera_drag_divisor == 3, "out-of-range drag divisor keeps default");
    CHECK(nearf(c.camera_drag_deadzone, 4.0f), "out-of-range deadzone keeps default");
    CHECK(c.camera_overscroll == 75, "out-of-range overscroll keeps default");
    CHECK(c.sim_clock_ms == 50, "out-of-range sim clock keeps default");
    CHECK(c.big_city_size == 512, "invalid map size keeps default");

    clear_env();
    sc3k_config_defaults(&c);
    setenv("SC3K_SHARPNESS", "1.0", 1);
    setenv("SC3K_CAMERA_SPEED", "128", 1);
    setenv("SC3K_CAMERA_DRAG_DIV", "16", 1);
    setenv("SC3K_CAMERA_DEADZONE", "40", 1);
    setenv("SC3K_OVERSCROLL", "50", 1);
    setenv("SC3K_SIM_CLOCK_MS", "1000", 1);
    sc3k_config_apply_env(&c);
    CHECK(nearf(c.sharpness, 1.0f), "sharpness upper bound accepted");
    CHECK(nearf(c.camera_scroll_speed, 128.0f), "camera speed upper bound accepted");
    CHECK(c.camera_drag_divisor == 16, "drag divisor upper bound accepted");
    CHECK(nearf(c.camera_drag_deadzone, 40.0f), "deadzone upper bound accepted");
    CHECK(c.camera_overscroll == 50, "overscroll lower bound accepted");
    CHECK(c.sim_clock_ms == 1000, "sim clock upper bound accepted");

    clear_env();
    sc3k_config_defaults(&c);
    setenv("SC3K_SHARPNESS", "0.1", 1);
    setenv("SC3K_PRESET", "quality", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.scale_mode == SC3K_SCALE_METALFX, "preset applies before knob overrides");
    CHECK(nearf(c.sharpness, 0.1f), "knob override wins over preset defaults");
    clear_env();
}

static void check_dump_frames(void) {
    sc3k_config_t c;
    sc3k_config_defaults(&c);
    CHECK(!sc3k_config_should_dump_frame(&c, 0), "empty dump_frames never dumps");
    CHECK(!sc3k_config_should_dump_frame(&c, 42), "empty dump_frames never dumps (42)");
    CHECK(!sc3k_config_should_dump_frame(NULL, 1), "NULL config never dumps");

    snprintf(c.dump_frames, sizeof c.dump_frames, "all");
    CHECK(sc3k_config_should_dump_frame(&c, 0), "all dumps frame 0");
    CHECK(sc3k_config_should_dump_frame(&c, 999999), "all dumps any frame");
    snprintf(c.dump_frames, sizeof c.dump_frames, "*");
    CHECK(sc3k_config_should_dump_frame(&c, 7), "* dumps any frame");
    snprintf(c.dump_frames, sizeof c.dump_frames, " all ");
    CHECK(sc3k_config_should_dump_frame(&c, 3), "padded all dumps any frame");
    snprintf(c.dump_frames, sizeof c.dump_frames, "ALL,5");
    CHECK(sc3k_config_should_dump_frame(&c, 3), "ALL prefix dumps any frame");

    snprintf(c.dump_frames, sizeof c.dump_frames, "1,2,5-10,20");
    CHECK(sc3k_config_should_dump_frame(&c, 1), "list frame 1");
    CHECK(sc3k_config_should_dump_frame(&c, 2), "list frame 2");
    CHECK(!sc3k_config_should_dump_frame(&c, 3), "list frame 3 excluded");
    CHECK(sc3k_config_should_dump_frame(&c, 5), "range start 5");
    CHECK(sc3k_config_should_dump_frame(&c, 7), "range middle 7");
    CHECK(sc3k_config_should_dump_frame(&c, 10), "range end 10");
    CHECK(!sc3k_config_should_dump_frame(&c, 11), "range end 11 excluded");
    CHECK(sc3k_config_should_dump_frame(&c, 20), "list trailing 20");
    CHECK(!sc3k_config_should_dump_frame(&c, 21), "list trailing 21 excluded");
    CHECK(!sc3k_config_should_dump_frame(&c, 0), "list excludes 0");

    snprintf(c.dump_frames, sizeof c.dump_frames, " 3 , 7 - 9 ");
    CHECK(sc3k_config_should_dump_frame(&c, 3), "whitespace list frame 3");
    CHECK(sc3k_config_should_dump_frame(&c, 7), "whitespace range 7");
    CHECK(sc3k_config_should_dump_frame(&c, 8), "whitespace range 8");
    CHECK(sc3k_config_should_dump_frame(&c, 9), "whitespace range 9");
    CHECK(!sc3k_config_should_dump_frame(&c, 10), "whitespace range 10 excluded");

    snprintf(c.dump_frames, sizeof c.dump_frames, "junk,4,10-5,0");
    CHECK(!sc3k_config_should_dump_frame(&c, 1), "junk tokens skipped");
    CHECK(sc3k_config_should_dump_frame(&c, 4), "valid token survives junk");
    CHECK(!sc3k_config_should_dump_frame(&c, 6), "reversed range never matches");
    CHECK(sc3k_config_should_dump_frame(&c, 0), "explicit frame 0 matches");
}

static void check_ini_roundtrip(void) {
    char dir_tmpl[] = "/tmp/sc3k-cfg-test.XXXXXX";
    char *dir = mkdtemp(dir_tmpl);
    CHECK(dir != NULL, "mkdtemp succeeds");
    if (!dir) return;

    sc3k_config_t c;
    sc3k_config_defaults(&c);
    CHECK(sc3k_config_load(&c, dir) == 1, "missing ini returns 1");

    sc3k_config_apply_preset(&c, SC3K_PRESET_QUALITY);
    c.fps_cap = SC3K_FPS_DISPLAY;
    c.hud_scale = 1.25f;
    c.skip_intro = 0;
    c.headless = 1;
    c.audio_enabled = 0;
    c.audio_volume = 0.25f;
    c.perf_hud = 1;
    c.permissive = 1;
    c.start_w = 1280;
    c.start_h = 720;
    c.fullscreen = 1;
    c.sharpness = 0.35f;
    c.gpu_glyphs = 0;
    c.vector_glyphs = 0;
    c.gpu_thread = 0;
    c.ticker_smooth = 1;
    c.modern_camera = 0;
    c.camera_scroll_speed = 41.5f;
    c.camera_drag_divisor = 7;
    c.camera_drag_deadzone = 9.5f;
    c.camera_overscroll = 88;
    c.camera_edge_slide = 0;
    c.camera_arrows_keep = 0;
    c.big_city_enabled = 0;
    c.big_city_size = 768;
    c.sim_run_while_scrolling = 0;
    c.sim_clock_ms = 33;
    c.sim_siren_fix = 0;
    c.sim_lv_wrap_fix = 0;
    c.sim_no_churn = 1;
    c.spr_budget = 55.0f;
    c.spr_sleep_us = 600;
    c.hwy_speed = 2.0f;
    c.sim_nopause = 1;
    c.sim_sandbox = 1;
    c.sim_gentle = 1;
    c.sim_gentle_share = 40;
    snprintf(c.dump_frames, sizeof c.dump_frames, "1,4-6");
    snprintf(c.dump_dir, sizeof c.dump_dir, "/tmp/sc3k-dump");
    CHECK(sc3k_config_save(&c, dir) == 0, "save ini succeeds");

    sc3k_config_t loaded;
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load ini succeeds");
    CHECK(loaded.scale_mode == SC3K_SCALE_METALFX, "round-trip scale_mode");
    CHECK(loaded.retina_scale == SC3K_RETINA_2X, "round-trip retina_scale");
    CHECK(loaded.fps_cap == SC3K_FPS_DISPLAY, "round-trip display fps mode");
    CHECK(nearf(loaded.hud_scale, 1.25f), "round-trip hud_scale");
    CHECK(loaded.start_w == 1280 && loaded.start_h == 720, "round-trip window size");
    CHECK(loaded.skip_intro == 0 && loaded.headless == 1, "round-trip runtime toggles");
    CHECK(loaded.audio_enabled == 0 && nearf(loaded.audio_volume, 0.25f), "round-trip audio");
    CHECK(loaded.perf_hud == 1 && loaded.permissive == 1, "round-trip diagnostics toggles");
    CHECK(!strcmp(loaded.dump_frames, "1,4-6"), "round-trip dump_frames");
    CHECK(!strcmp(loaded.dump_dir, "/tmp/sc3k-dump"), "round-trip dump_dir");
    CHECK(loaded.fullscreen == 1, "round-trip fullscreen");
    CHECK(nearf(loaded.sharpness, 0.35f), "round-trip sharpness");
    CHECK(loaded.gpu_glyphs == 0 && loaded.gpu_thread == 0, "round-trip gpu toggles");
    CHECK(loaded.vector_glyphs == 0, "round-trip glyph_mode bitmap");
    CHECK(loaded.ticker_smooth == 1, "round-trip ticker_smooth");
    CHECK(loaded.modern_camera == 0, "round-trip modern_camera");
    CHECK(nearf(loaded.camera_scroll_speed, 41.5f), "round-trip scroll speed");
    CHECK(loaded.camera_drag_divisor == 7, "round-trip drag divisor");
    CHECK(nearf(loaded.camera_drag_deadzone, 9.5f), "round-trip deadzone");
    CHECK(loaded.camera_overscroll == 88, "round-trip overscroll");
    CHECK(loaded.camera_edge_slide == 0 && loaded.camera_arrows_keep == 0, "round-trip camera toggles");
    CHECK(loaded.big_city_enabled == 0 && loaded.big_city_size == 768, "round-trip big city");
    CHECK(loaded.sim_run_while_scrolling == 0, "round-trip sim scroll");
    CHECK(loaded.sim_clock_ms == 33, "round-trip sim clock");
    CHECK(loaded.sim_siren_fix == 0 && loaded.sim_lv_wrap_fix == 0 && loaded.sim_no_churn == 1, "round-trip sim fixes");
    CHECK(nearf(loaded.spr_budget, 55.0f) && loaded.spr_sleep_us == 600, "round-trip sprite loader tuning");
    CHECK(nearf(loaded.hwy_speed, 2.0f) && loaded.sim_nopause == 1, "round-trip highway/nopause");
    CHECK(loaded.sim_sandbox == 1 && loaded.sim_gentle == 1 && loaded.sim_gentle_share == 40,
          "round-trip abandonment settings");
    CHECK(sc3k_config_detect_preset(&loaded) == SC3K_PRESET_CUSTOM, "saved custom window detects CUSTOM");

    sc3k_config_t stale;
    sc3k_config_defaults(&stale);
    stale.hud_scale = 2.5f;
    stale.sharpness = 0.95f;
    CHECK(sc3k_config_load(&stale, dir) == 0, "reload overwrites stale fields");
    CHECK(nearf(stale.hud_scale, 1.25f), "ini overwrites pre-existing hud_scale");
    CHECK(nearf(stale.sharpness, 0.35f), "ini overwrites pre-existing sharpness");

    char ini_path[512];
    snprintf(ini_path, sizeof ini_path, "%s/%s", dir, SC3K_CONFIG_FILE);
    FILE *f = fopen(ini_path, "w");
    CHECK(f != NULL, "write scripted ini");
    if (f) {
        fprintf(f, "[graphics]\npreset = potato\nfps_cap = 50\nsharpness = 1.5\nglyph_mode = outline\n"
                   "[camera]\noverscroll = 150\ndrag_divisor = 99\nscroll_speed = 1\n"
                   "[mods]\nbig_city_size = 600\nsim_clock_ms = 5000\n"
                   "[audio]\nvolume = 2.0\n"
                   "[runtime]\nheadless = maybe\n"
                   "[diagnostics]\ndump_frames = 2\n");
        fclose(f);
    }
    sc3k_config_t scripted;
    sc3k_config_defaults(&scripted);
    CHECK(sc3k_config_load(&scripted, dir) == 0, "load scripted ini");
    CHECK(sc3k_config_detect_preset(&scripted) == SC3K_PRESET_CUSTOM, "preset then fps override is CUSTOM");
    CHECK(scripted.fps_cap == 50, "ini preset line followed by field override");
    CHECK(scripted.start_w == 800 && scripted.retina_scale == SC3K_RETINA_1X, "ini preset fields applied");
    CHECK(nearf(scripted.audio_volume, 0.85f), "out-of-range ini volume ignored");
    CHECK(scripted.headless == 0, "invalid ini bool ignored");
    CHECK(!strcmp(scripted.dump_frames, "2"), "ini dump_frames parsed");
    CHECK(nearf(scripted.sharpness, 0.55f), "out-of-range ini sharpness ignored");
    CHECK(scripted.vector_glyphs == 1, "unknown ini glyph_mode ignored");
    CHECK(scripted.camera_overscroll == 75, "out-of-range ini overscroll ignored");
    CHECK(scripted.camera_drag_divisor == 3, "out-of-range ini drag divisor ignored");
    CHECK(nearf(scripted.camera_scroll_speed, 24.0f), "out-of-range ini scroll speed ignored");
    CHECK(scripted.big_city_size == 640, "ini big_city_size snapped to 640");
    CHECK(scripted.sim_clock_ms == 50, "out-of-range ini sim clock ignored");

    setenv("SC3K_PRESET", "balanced", 1);
    setenv("SC3K_FPS_CAP", "30", 1);
    sc3k_config_apply_env(&scripted);
    CHECK(scripted.fps_cap == 30, "env fps overrides ini");
    CHECK(scripted.start_w == 0 && scripted.retina_scale == SC3K_RETINA_AUTO, "env preset overrides ini");
    clear_env();

    unlink(ini_path);
    rmdir(dir);
    CHECK(access(dir, F_OK) != 0, "temporary config dir removed");
}

/* [game]: P / 1-4 keys and the rolling autosave, through defaults, env, ini round-trip and range checks. */
static void check_game_settings(void) {
    static const char *const vars[] = {"SC3K_SPEED_KEYS", "SC3K_AUTOSAVE_MINUTES", "SC3K_AUTOSAVE_SLOTS"};
    sc3k_config_t c;
    sc3k_config_defaults(&c);
    CHECK(c.speed_keys == 1 && c.autosave_minutes == 10 && c.autosave_slots == 3, "default speed keys, 10 min x 3");
    setenv("SC3K_SPEED_KEYS", "0", 1);
    setenv("SC3K_AUTOSAVE_MINUTES", "1", 1);
    setenv("SC3K_AUTOSAVE_SLOTS", "5", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.speed_keys == 0 && c.autosave_minutes == 1 && c.autosave_slots == 5, "game environment settings");
    setenv("SC3K_AUTOSAVE_MINUTES", "1441", 1);
    setenv("SC3K_AUTOSAVE_SLOTS", "0", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.autosave_minutes == 1 && c.autosave_slots == 5, "out-of-range autosave environment ignored");
    setenv("SC3K_AUTOSAVE_MINUTES", "0", 1);
    setenv("SC3K_AUTOSAVE_SLOTS", "10", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.autosave_minutes == 0 && c.autosave_slots == 5, "autosave 0 = off accepted, 10 slots rejected");
    for (size_t i = 0; i < sizeof vars / sizeof *vars; i++)
        unsetenv(vars[i]);

    sc3k_config_defaults(&c);
    CHECK(c.cloud_sync == 0 && c.cloud_dir[0] == 0, "cloud sync is off by default with no directory override");
    setenv("SC3K_CLOUD_SYNC", "1", 1);
    setenv("SC3K_CLOUD_DIR", "/tmp/sc3k cloud", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.cloud_sync == 1 && !strcmp(c.cloud_dir, "/tmp/sc3k cloud"), "cloud environment settings");
    setenv("SC3K_CLOUD_SYNC", "sometimes", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.cloud_sync == 1, "invalid SC3K_CLOUD_SYNC ignored");
    unsetenv("SC3K_CLOUD_SYNC");
    unsetenv("SC3K_CLOUD_DIR");

    char dir_tmpl[] = "/tmp/sc3k-cfg-game.XXXXXX";
    char *dir = mkdtemp(dir_tmpl);
    CHECK(dir != NULL, "game mkdtemp succeeds");
    if (!dir) return;
    c.speed_keys = 0, c.autosave_minutes = 30, c.autosave_slots = 9;
    CHECK(sc3k_config_save(&c, dir) == 0, "save game settings");
    sc3k_config_t loaded;
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load game settings");
    CHECK(loaded.speed_keys == 0 && loaded.autosave_minutes == 30 && loaded.autosave_slots == 9,
          "round-trip game settings");
    CHECK(loaded.cloud_sync == 1 && !strcmp(loaded.cloud_dir, "/tmp/sc3k cloud"), "round-trip cloud settings");
    char ini_path[512];
    snprintf(ini_path, sizeof ini_path, "%s/%s", dir, SC3K_CONFIG_FILE);
    FILE *f = fopen(ini_path, "w");
    if (f) {
        fprintf(f, "[game]\nspeed_keys = maybe\nautosave_minutes = -5\nautosave_slots = 12\ncloud_sync = perhaps\n"
                   "[mods]\nautosave_minutes = 15\n");
        fclose(f);
    }
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load bad game ini");
    CHECK(loaded.speed_keys == 1 && loaded.autosave_minutes == 10 && loaded.autosave_slots == 3 &&
              loaded.cloud_sync == 0,
          "invalid game ini values and wrong-section keys ignored");
    unlink(ini_path);
    rmdir(dir);
}

/* [game]: modern trains, reward visibility and landmark effects, through defaults, env, ini and range checks. */
static void check_game_content(void) {
    sc3k_config_t c;
    clear_env();
    sc3k_config_defaults(&c);
    CHECK(c.modern_trains == 1 && c.modern_train_year == 1960, "default modern trains from 1960");
    CHECK(c.rewards_show_locked == 1 && c.rewards_show_secret == 0,
          "default locked rewards shown, secret rewards hidden");
    CHECK(c.landmark_effects == 0, "default landmark effects off");

    setenv("SC3K_MODERN_TRAINS", "0", 1);
    setenv("SC3K_MODERN_TRAIN_YEAR", "1980", 1);
    setenv("SC3K_REWARDS_LOCKED", "0", 1);
    setenv("SC3K_REWARDS_SECRET", "1", 1);
    setenv("SC3K_LANDMARK_EFFECTS", "1", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.modern_trains == 0 && c.modern_train_year == 1980, "modern trains environment settings");
    CHECK(c.rewards_show_locked == 0 && c.rewards_show_secret == 1, "reward environment settings");
    CHECK(c.landmark_effects == 1, "SC3K_LANDMARK_EFFECTS applied");

    clear_env();
    sc3k_config_defaults(&c);
    setenv("SC3K_MODERN_TRAINS", "sometimes", 1);
    setenv("SC3K_MODERN_TRAIN_YEAR", "1899", 1);
    setenv("SC3K_REWARDS_LOCKED", "perhaps", 1);
    setenv("SC3K_REWARDS_SECRET", "maybe", 1);
    setenv("SC3K_LANDMARK_EFFECTS", "nope", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.modern_trains == 1 && c.modern_train_year == 1960, "invalid modern train environment keeps defaults");
    CHECK(c.rewards_show_locked == 1 && c.rewards_show_secret == 0 && c.landmark_effects == 0,
          "invalid reward and landmark environment keeps defaults");

    clear_env();
    sc3k_config_defaults(&c);
    setenv("SC3K_MODERN_TRAIN_YEAR", "1900", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.modern_train_year == 1900, "modern train year lower bound accepted");
    setenv("SC3K_MODERN_TRAIN_YEAR", "2200", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.modern_train_year == 2200, "modern train year upper bound accepted");
    setenv("SC3K_MODERN_TRAIN_YEAR", "2201", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.modern_train_year == 2200, "out-of-range modern train year ignored");
    clear_env();

    char dir[] = "/tmp/sc3k_gamecontent_XXXXXX";
    CHECK(mkdtemp(dir) != NULL, "mkdtemp game content");
    c.modern_trains = 0;
    c.modern_train_year = 2005;
    c.rewards_show_locked = 0;
    c.rewards_show_secret = 1;
    c.landmark_effects = 1;
    CHECK(sc3k_config_save(&c, dir) == 0, "save game content settings");
    sc3k_config_t loaded;
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load game content settings");
    CHECK(loaded.modern_trains == 0 && loaded.modern_train_year == 2005, "round-trip modern trains");
    CHECK(loaded.rewards_show_locked == 0 && loaded.rewards_show_secret == 1, "round-trip reward visibility");
    CHECK(loaded.landmark_effects == 1, "round-trip landmark effects");

    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, SC3K_CONFIG_FILE);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL, "write invalid game content ini");
    if (f) {
        fprintf(f, "[game]\nmodern_trains = maybe\nmodern_train_year = 2500\nrewards_show_locked = maybe\n"
                   "rewards_show_secret = maybe\nlandmark_effects = maybe\n");
        fclose(f);
    }
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load invalid game content ini");
    CHECK(loaded.modern_trains == 1 && loaded.modern_train_year == 1960 && loaded.rewards_show_locked == 1 &&
              loaded.rewards_show_secret == 0 && loaded.landmark_effects == 0,
          "invalid game content ini values ignored");
    unlink(path);
    rmdir(dir);
    clear_env();
}

static void check_photo(void) {
    clear_env();
    sc3k_config_t c;
    sc3k_config_defaults(&c);
    CHECK(c.photo_enabled == 1 && c.photo_dir[0] == 0, "photo mode is on by default, in the Pictures folder");
    setenv("SC3K_PHOTO", "0", 1);
    setenv("SC3K_PHOTO_DIR", "/tmp/My Photos", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.photo_enabled == 0 && !strcmp(c.photo_dir, "/tmp/My Photos"), "SC3K_PHOTO and SC3K_PHOTO_DIR applied");
    setenv("SC3K_PHOTO", "sometimes", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.photo_enabled == 0, "invalid SC3K_PHOTO ignored");
    unsetenv("SC3K_PHOTO");
    unsetenv("SC3K_PHOTO_DIR");

    char dir[] = "/tmp/sc3k_photo_XXXXXX";
    CHECK(mkdtemp(dir) != NULL, "mkdtemp photo");
    CHECK(sc3k_config_save(&c, dir) == 0, "save photo settings");
    sc3k_config_t loaded;
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0 && loaded.photo_enabled == 0 &&
              !strcmp(loaded.photo_dir, "/tmp/My Photos"),
          "round-trip photo mode off and a folder with a space");
    c.photo_enabled = 1, c.photo_dir[0] = 0;
    CHECK(sc3k_config_save(&c, dir) == 0 && sc3k_config_load(&loaded, dir) == 0 && loaded.photo_enabled == 1 &&
              loaded.photo_dir[0] == 0,
          "an empty folder goes back to Pictures");

    char path[512], longdir[400];
    snprintf(path, sizeof path, "%s/%s", dir, SC3K_CONFIG_FILE);
    memset(longdir, 'x', sizeof longdir - 1);
    longdir[sizeof longdir - 1] = 0;
    FILE *f = fopen(path, "w");
    CHECK(f != NULL, "write invalid photo settings");
    if (f) {
        fprintf(f, "[photo]\nenabled = maybe\ndir = %s\n", longdir);
        fclose(f);
    }
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0 && loaded.photo_enabled == 1 && loaded.photo_dir[0] == 0,
          "an invalid switch and an over-long folder keep the defaults, never a cut-off path");
    unlink(path);
    rmdir(dir);
}

static void check_updates(void) {
    clear_env();
    sc3k_config_t c;
    sc3k_config_defaults(&c);
    CHECK(c.update_check == 0 && c.update_last_check == 0 && c.update_skipped[0] == 0,
          "update check is opt-in: off, never run, nothing skipped");
    setenv("SC3K_UPDATE_CHECK", "1", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.update_check == 1, "SC3K_UPDATE_CHECK=1 turns the check on");
    setenv("SC3K_UPDATE_CHECK", "sometimes", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.update_check == 1, "invalid SC3K_UPDATE_CHECK ignored");
    setenv("SC3K_UPDATE_CHECK", "0", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.update_check == 0, "SC3K_UPDATE_CHECK=0 turns the check off");
    unsetenv("SC3K_UPDATE_CHECK");

    char dir[] = "/tmp/sc3k_updates_XXXXXX";
    CHECK(mkdtemp(dir) != NULL, "mkdtemp updates");
    c.update_check = 1;
    c.update_last_check = 1796115860123LL;
    snprintf(c.update_skipped, sizeof c.update_skipped, "0.4.1");
    CHECK(sc3k_config_save(&c, dir) == 0, "save update settings");
    sc3k_config_t loaded;
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load update settings");
    CHECK(loaded.update_check == 1 && loaded.update_last_check == 1796115860123LL &&
              !strcmp(loaded.update_skipped, "0.4.1"),
          "round-trip update check, 64-bit last check time and skipped version");

    c.update_check = 0;
    c.update_skipped[0] = 0;
    CHECK(sc3k_config_save(&c, dir) == 0, "save cleared update settings");
    CHECK(sc3k_config_load(&loaded, dir) == 0 && loaded.update_check == 0 && loaded.update_skipped[0] == 0,
          "an empty skipped version clears the old one");

    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, SC3K_CONFIG_FILE);
    static const char *const bad_skips[] = {"v0.4", "0.4-rc1", "0..4", ".4", "4.", "../x", "1.1.1.1.1.1.1.1.1.1.1.1.1"};
    for (size_t i = 0; i < sizeof bad_skips / sizeof *bad_skips; i++) {
        FILE *f = fopen(path, "w");
        CHECK(f != NULL, "write invalid update settings");
        if (!f) continue;
        fprintf(f, "[updates]\ncheck = perhaps\nlast_check = -5\nskipped_version = %s\n", bad_skips[i]);
        fclose(f);
        sc3k_config_defaults(&loaded);
        loaded.update_last_check = 42;
        CHECK(sc3k_config_load(&loaded, dir) == 0 && loaded.update_check == 0 && loaded.update_last_check == 42 &&
                  loaded.update_skipped[0] == 0,
              bad_skips[i]);
    }
    FILE *f = fopen(path, "w");
    CHECK(f != NULL, "write junk last_check");
    if (f) {
        fprintf(f, "[updates]\nlast_check = 12abc\n");
        fclose(f);
    }
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0 && loaded.update_last_check == 0, "junk last_check ignored");
    unlink(path);
    rmdir(dir);
}

static void check_first_run_hint(void) {
    sc3k_config_t c;
    sc3k_config_defaults(&c);
    CHECK(c.first_run_hint_shown == 0, "first-run hint starts unseen");

    char dir_tmpl[] = "/tmp/sc3k-cfg-ui.XXXXXX";
    char *dir = mkdtemp(dir_tmpl);
    CHECK(dir != NULL, "ui mkdtemp succeeds");
    if (!dir) return;
    c.first_run_hint_shown = 1;
    CHECK(sc3k_config_save(&c, dir) == 0, "save first-run hint");
    sc3k_config_t loaded;
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load first-run hint");
    CHECK(loaded.first_run_hint_shown == 1, "round-trip first-run hint");

    char ini_path[512];
    snprintf(ini_path, sizeof ini_path, "%s/%s", dir, SC3K_CONFIG_FILE);
    FILE *f = fopen(ini_path, "w");
    if (f) {
        fprintf(f, "[ui]\nfirst_run_hint_shown = sometimes\n");
        fclose(f);
    }
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load bad first-run hint");
    CHECK(loaded.first_run_hint_shown == 0, "invalid first-run hint ignored");
    unlink(ini_path);
    rmdir(dir);
}

static void expect_res(int rw, int rh, int dw, int dh, int ew, int eh, const char *what) {
    int w = -1, h = -1;
    sc3k_config_snap_resolution(rw, rh, dw, dh, &w, &h);
    char msg[160];
    snprintf(msg, sizeof msg, "%s: %dx%d (display %dx%d) -> %dx%d, want %dx%d", what, rw, rh, dw, dh, w, h, ew, eh);
    CHECK(w == ew && h == eh, msg);
}

static void check_resolution(void) {
    expect_res(1024, 768, 1728, 1080, 1024, 768, "in-range request kept");
    expect_res(1728, 1117, 0, 0, 1728, 1117, "odd display size kept (win32hle enumerates it)");
    expect_res(0, 0, 1728, 1080, 1728, 1080, "match display");
    expect_res(0, 768, 1920, 1080, 1920, 1080, "half-set request matches the display");
    expect_res(0, 0, 0, 0, 1024, 768, "no display falls back to 1024x768");
    expect_res(3456, 2234, 0, 0, 3341, 2160, "pixel-sized Retina request scaled to the 2160 cap, aspect kept");
    expect_res(5120, 2880, 0, 0, 3840, 2160, "5K scaled to 4K");
    expect_res(7680, 2160, 0, 0, 3840, 1080, "ultrawide scaled to the width cap");
    expect_res(320, 240, 0, 0, 640, 480, "small 4:3 scaled up to 640x480");
    expect_res(800, 450, 0, 0, 854, 480, "small 16:9 scaled up keeping aspect");
    expect_res(320, 8000, 0, 0, 640, 2160, "too extreme for both bounds clamps");
    int w = 0, h = 0;
    sc3k_config_fullscreen_area(1728, 1117, 32, &w, &h);
    CHECK(w == 1728 && h == 1080, "16-inch notched fullscreen area 1728x1080");
    sc3k_config_fullscreen_area(1512, 982, 32, &w, &h);
    CHECK(w == 1512 && h == 945, "14-inch notched fullscreen area 1512x945");
    sc3k_config_fullscreen_area(1920, 1080, 0, &w, &h);
    CHECK(w == 1920 && h == 1080, "unnotched display keeps its frame");

    sc3k_config_t c;
    sc3k_config_defaults(&c);
    sc3k_config_set_display_size(1728, 1080);
    sc3k_config_start_size(&c, &w, &h);
    CHECK(w == 1728 && h == 1080, "default start size follows the display");
    sc3k_config_set_display_size(1920, 1080);
    sc3k_config_start_size(&c, &w, &h);
    CHECK(w == 1920 && h == 1080, "default re-evaluates on another display");
    c.start_w = 1280, c.start_h = 720;
    sc3k_config_start_size(&c, &w, &h);
    CHECK(w == 1280 && h == 720, "explicit size kept over the display");
    sc3k_config_set_display_size(0, 0);

    setenv("SC3K_START_W", "auto", 1);
    setenv("SC3K_START_H", "0", 1);
    c.start_w = 1280, c.start_h = 720;
    sc3k_config_apply_env(&c);
    CHECK(c.start_w == 0 && c.start_h == 0, "SC3K_START_W=auto / SC3K_START_H=0 select match display");
    c.start_w = 1280;
    setenv("SC3K_START_W", "100", 1);
    sc3k_config_apply_env(&c);
    CHECK(c.start_w == 1280, "SC3K_START_W below 320 ignored");
    clear_env();
}

int main(void) {
    clear_env();
    check_game_settings();
    check_game_content();
    check_water_and_language();
    check_game_new_options();
    check_defaults();
    check_presets();
    check_names();
    check_fps_caps();
    check_scale_modes();
    check_snap();
    check_resolution();
    check_env();
    check_env_camera_mods();
    check_dump_frames();
    check_ini_roundtrip();
    check_first_run_hint();
    check_updates();
    check_photo();

    sc3k_config_t *global = sc3k_config_global();
    CHECK(global != NULL, "global config available");
    CHECK(global == sc3k_config_global(), "global config is a singleton");
    CHECK(global->fps_cap == SC3K_FPS_AUTO, "global config starts at auto fps default");

    printf("selftest_config: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
