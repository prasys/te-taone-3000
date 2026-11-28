#ifndef SC3K_CONFIG_H
#define SC3K_CONFIG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SC3K_CONFIG_FILE "sc3k_native_settings.ini"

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
} sc3k_scale_mode_t;

typedef enum {
    SC3K_RETINA_AUTO = 0,
    SC3K_RETINA_1X = 1,
    SC3K_RETINA_2X = 2,
} sc3k_retina_scale_t;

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

const char *sc3k_config_preset_name(sc3k_preset_t p);
int sc3k_config_parse_preset(const char *s);
const char *sc3k_config_scale_mode_name(sc3k_scale_mode_t m);
int sc3k_config_parse_scale_mode(const char *s);
int sc3k_config_should_dump_frame(const sc3k_config_t *cfg, uint64_t frame_idx);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_CONFIG_H */
