#define _DARWIN_C_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
        "SC3K_PRESET",     "SC3K_POTATO",   "SC3K_SCALE_MODE",  "SC3K_RETINA_SCALE", "SC3K_FPS_CAP", "SC3K_HUD_SCALE",
        "SC3K_SKIP_INTRO", "SC3K_HEADLESS", "SC3K_AUDIO",       "SC3K_AUDIO_VOLUME", "SC3K_PERF",    "SC3K_PERMISSIVE",
        "SC3K_START_W",    "SC3K_START_H",  "SC3K_DUMP_FRAMES", "SC3K_DUMP_DIR",
    };
    for (size_t i = 0; i < sizeof vars / sizeof *vars; i++)
        unsetenv(vars[i]);
}

static void check_defaults(void) {
    sc3k_config_t c;
    sc3k_config_defaults(&c);
    CHECK(c.scale_mode == SC3K_SCALE_NEAREST, "default scale_mode nearest");
    CHECK(c.retina_scale == SC3K_RETINA_AUTO, "default retina_scale auto");
    CHECK(c.fps_cap == 60, "default fps_cap 60");
    CHECK(nearf(c.hud_scale, 0.0f), "default hud_scale 0 (auto)");
    CHECK(c.potato == 0, "default potato 0");
    CHECK(c.skip_intro == 1, "default skip_intro 1");
    CHECK(c.headless == 0, "default headless 0");
    CHECK(c.audio_enabled == 1, "default audio_enabled 1");
    CHECK(nearf(c.audio_volume, 0.85f), "default audio_volume 0.85");
    CHECK(c.perf_hud == 0, "default perf_hud 0");
    CHECK(c.permissive == 0, "default permissive 0");
    CHECK(c.start_w == 1024 && c.start_h == 768, "default window 1024x768");
    CHECK(c.dump_frames[0] == 0 && c.dump_dir[0] == 0, "default dump strings empty");
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_BALANCED, "defaults detect BALANCED");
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
    CHECK(c.scale_mode == SC3K_SCALE_NEAREST && c.retina_scale == SC3K_RETINA_AUTO, "balanced mode/retina");
    CHECK(c.fps_cap == 60 && c.potato == 0, "balanced fps/flag");
    CHECK(c.start_w == 1024 && c.start_h == 768, "balanced window");
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_BALANCED, "detect BALANCED");

    sc3k_config_apply_preset(&c, SC3K_PRESET_QUALITY);
    CHECK(c.scale_mode == SC3K_SCALE_METALFX, "quality scale metalfx");
    CHECK(c.retina_scale == SC3K_RETINA_2X, "quality retina 2x");
    CHECK(c.fps_cap == 60 && c.potato == 0, "quality fps/flag");
    CHECK(sc3k_config_detect_preset(&c) == SC3K_PRESET_QUALITY, "detect QUALITY");

    sc3k_config_apply_preset(&c, SC3K_PRESET_POTATO);
    c.skip_intro = 0;
    c.audio_volume = 0.2f;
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

    CHECK(!strcmp(sc3k_config_scale_mode_name(SC3K_SCALE_NEAREST), "nearest"), "scale name nearest");
    CHECK(!strcmp(sc3k_config_scale_mode_name(SC3K_SCALE_METALFX), "metalfx"), "scale name metalfx");
    CHECK(sc3k_config_scale_mode_name((sc3k_scale_mode_t)-1) == NULL, "out-of-range scale name NULL");
    CHECK(sc3k_config_parse_scale_mode("LINEAR") == SC3K_SCALE_LINEAR, "scale parse linear");
    CHECK(sc3k_config_parse_scale_mode("fx") == SC3K_SCALE_METALFX, "alias fx -> metalfx");
    CHECK(sc3k_config_parse_scale_mode("bogus") == -1, "invalid scale mode returns -1");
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
    c.hud_scale = 1.25f;
    c.skip_intro = 0;
    c.headless = 1;
    c.audio_enabled = 0;
    c.audio_volume = 0.25f;
    c.perf_hud = 1;
    c.permissive = 1;
    c.start_w = 1280;
    c.start_h = 720;
    snprintf(c.dump_frames, sizeof c.dump_frames, "1,4-6");
    snprintf(c.dump_dir, sizeof c.dump_dir, "/tmp/sc3k-dump");
    CHECK(sc3k_config_save(&c, dir) == 0, "save ini succeeds");

    sc3k_config_t loaded;
    sc3k_config_defaults(&loaded);
    CHECK(sc3k_config_load(&loaded, dir) == 0, "load ini succeeds");
    CHECK(loaded.scale_mode == SC3K_SCALE_METALFX, "round-trip scale_mode");
    CHECK(loaded.retina_scale == SC3K_RETINA_2X, "round-trip retina_scale");
    CHECK(loaded.fps_cap == 60, "round-trip fps_cap");
    CHECK(nearf(loaded.hud_scale, 1.25f), "round-trip hud_scale");
    CHECK(loaded.start_w == 1280 && loaded.start_h == 720, "round-trip window size");
    CHECK(loaded.skip_intro == 0 && loaded.headless == 1, "round-trip runtime toggles");
    CHECK(loaded.audio_enabled == 0 && nearf(loaded.audio_volume, 0.25f), "round-trip audio");
    CHECK(loaded.perf_hud == 1 && loaded.permissive == 1, "round-trip diagnostics toggles");
    CHECK(!strcmp(loaded.dump_frames, "1,4-6"), "round-trip dump_frames");
    CHECK(!strcmp(loaded.dump_dir, "/tmp/sc3k-dump"), "round-trip dump_dir");
    CHECK(sc3k_config_detect_preset(&loaded) == SC3K_PRESET_CUSTOM, "saved custom window detects CUSTOM");

    sc3k_config_t stale;
    sc3k_config_defaults(&stale);
    stale.hud_scale = 2.5f;
    CHECK(sc3k_config_load(&stale, dir) == 0, "reload overwrites stale fields");
    CHECK(nearf(stale.hud_scale, 1.25f), "ini overwrites pre-existing hud_scale");

    char ini_path[512];
    snprintf(ini_path, sizeof ini_path, "%s/%s", dir, SC3K_CONFIG_FILE);
    FILE *f = fopen(ini_path, "w");
    CHECK(f != NULL, "write scripted ini");
    if (f) {
        fprintf(f, "[graphics]\npreset = potato\nfps_cap = 50\n[audio]\nvolume = 2.0\n"
                   "[runtime]\nheadless = maybe\n[diagnostics]\ndump_frames = 2\n");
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

    setenv("SC3K_PRESET", "balanced", 1);
    setenv("SC3K_FPS_CAP", "30", 1);
    sc3k_config_apply_env(&scripted);
    CHECK(scripted.fps_cap == 30, "env fps overrides ini");
    CHECK(scripted.start_w == 1024 && scripted.retina_scale == SC3K_RETINA_AUTO, "env preset overrides ini");
    clear_env();

    unlink(ini_path);
    rmdir(dir);
    CHECK(access(dir, F_OK) != 0, "temporary config dir removed");
}

int main(void) {
    clear_env();
    check_defaults();
    check_presets();
    check_names();
    check_env();
    check_dump_frames();
    check_ini_roundtrip();

    sc3k_config_t *global = sc3k_config_global();
    CHECK(global != NULL, "global config available");
    CHECK(global == sc3k_config_global(), "global config is a singleton");
    CHECK(global->fps_cap == 60, "global config starts at defaults");

    printf("selftest_config: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
