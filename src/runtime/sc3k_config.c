#define _DARWIN_C_SOURCE
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sc3k_config.h"

static const char *const k_preset[] = {"custom", "potato", "balanced", "quality", NULL};
static const char *const k_scale[] = {"nearest", "linear", "metalfx", NULL};
static const char *const k_retina[] = {"auto", "1x", "2x", NULL};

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
    return -1;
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

void sc3k_config_defaults(sc3k_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof *cfg);
    cfg->scale_mode = SC3K_SCALE_NEAREST;
    cfg->retina_scale = SC3K_RETINA_AUTO;
    cfg->fps_cap = 60;
    cfg->hud_scale = 0.0f;
    cfg->potato = 0;
    cfg->skip_intro = 1;
    cfg->headless = 0;
    cfg->audio_enabled = 1;
    cfg->audio_volume = 0.85f;
    cfg->perf_hud = 0;
    cfg->permissive = 0;
    cfg->start_w = 1024;
    cfg->start_h = 768;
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
        cfg->scale_mode = SC3K_SCALE_NEAREST;
        cfg->retina_scale = SC3K_RETINA_AUTO;
        cfg->fps_cap = 60;
        cfg->potato = 0;
        cfg->start_w = 1024;
        cfg->start_h = 768;
        break;
    case SC3K_PRESET_QUALITY:
        cfg->scale_mode = SC3K_SCALE_METALFX;
        cfg->retina_scale = SC3K_RETINA_2X;
        cfg->fps_cap = 60;
        cfg->potato = 0;
        cfg->start_w = 1024;
        cfg->start_h = 768;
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

enum { SEC_NONE, SEC_GRAPHICS, SEC_AUDIO, SEC_RUNTIME, SEC_DIAGNOSTICS };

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
            if (parse_int(v, 10, 240, &i)) cfg->fps_cap = i;
        } else if (!strcasecmp(key, "hud_scale")) {
            set_hud_scale(cfg, v);
        } else if (!strcasecmp(key, "start_w") || !strcasecmp(key, "width")) {
            if (parse_int(v, 320, 8192, &i)) cfg->start_w = i;
        } else if (!strcasecmp(key, "start_h") || !strcasecmp(key, "height")) {
            if (parse_int(v, 240, 8192, &i)) cfg->start_h = i;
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
    if (!strcasecmp(s, "audio")) return SEC_AUDIO;
    if (!strcasecmp(s, "runtime")) return SEC_RUNTIME;
    if (!strcasecmp(s, "diagnostics")) return SEC_DIAGNOSTICS;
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
    int bad = fprintf(f,
                      "# Te Taone 3000 native settings (regenerated by the runtime).\n"
                      "[graphics]\n"
                      "scale_mode = %s\n"
                      "retina_scale = %s\n"
                      "fps_cap = %d\n"
                      "hud_scale = %.2f\n"
                      "start_w = %d\n"
                      "start_h = %d\n"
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
                      sc3k_config_scale_mode_name(cfg->scale_mode), retina_name(cfg->retina_scale), cfg->fps_cap,
                      (double)cfg->hud_scale, cfg->start_w, cfg->start_h, cfg->audio_enabled ? 1 : 0,
                      (double)cfg->audio_volume, cfg->potato ? 1 : 0, cfg->skip_intro ? 1 : 0, cfg->headless ? 1 : 0,
                      cfg->perf_hud ? 1 : 0, cfg->permissive ? 1 : 0, cfg->dump_frames, cfg->dump_dir) < 0;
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
