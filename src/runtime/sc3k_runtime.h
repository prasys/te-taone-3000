#ifndef SC3K_RUNTIME_H
#define SC3K_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void sc3k_win32_ext_register(void);
void sc3k_gzcom_hle_register(void);
void sc3k_uv_hle_register(void);
void sc3k_audio_register(void);
void sc3k_ddraw_bridge_register(void);

/* Multi-module POSIX SEH/C++ EH registration for dense-rebased DLLs */
void sc3k_eh_init(void);
void sc3k_eh_register_module(uint32_t base, uint32_t size, const char *name);
int sc3k_eh_addr_in_code(uint32_t va, uint32_t size);
void sc3k_eh_raise_exception(uint32_t code, uint32_t flags, uint32_t nargs, uint32_t args_va);
void sc3k_eh_rtl_unwind(uint32_t target_frame, uint32_t target_ip, uint32_t exc_rec, uint32_t ret_val);

/* CMake feeds the one release number from tools/package_app.sh; standalone test builds have none. */
#ifndef SC3K_APP_VERSION
#define SC3K_APP_VERSION "dev"
#endif

/* macOS SDL3 main-thread host services (implemented in src/host/main_macos.c) */
void *sc3k_host_sdl_window(uint32_t guest_hwnd);
uint32_t sc3k_host_guest_hwnd(void *sdl_window);
void sc3k_host_run_on_main(void (*fn)(void *), void *ud);
void sc3k_host_pump_events(void);
int sc3k_host_is_headless(void);
const char *sc3k_game_dir(void);
const char *sc3k_user_dir(void);

void sc3k_input_handle_sdl_event(const void *sdl_event);
void sc3k_host_set_cursor_argb(const uint32_t *argb, int w, int h, int hot_x, int hot_y);
void sc3k_host_set_default_cursor(void);
void sc3k_host_toggle_fullscreen(void);
void sc3k_host_set_fullscreen(int on);
int sc3k_host_is_fullscreen(void);
void sc3k_host_open_settings(void);
int sc3k_host_open_url(const char *url);
int sc3k_shell_url(const char *file, char *out, size_t n);
int sc3k_host_get_viewport(int *vx, int *vy, int *vw, int *vh, int *draw_w, int *draw_h);
void sc3k_host_apply_live_settings(void);

/* Native macOS AppKit Menu Bar + Cmd+, Settings panel (src/host/sc3k_macos_ui.mm) */
void sc3k_macos_ui_install(void);
void sc3k_macos_ui_open_settings(void);
void sc3k_macos_ui_sync(void);
/* AppKit leaves NSApp.applicationIconImage at its 128 px default, so the Dock is generic unless set. */
void sc3k_macos_ui_set_app_icon(void);
/* One-time, dismissible quick-keys sheet after the game window first appears. */
void sc3k_macos_ui_show_first_run_hint(void);
/* Tells the player what a drop or an Add Content… pick installed; silent when nothing was recorded. */
struct sc3k_content_result;
void sc3k_macos_ui_content_report(const struct sc3k_content_result *result);
/* Main thread only: offers to replace the city being played with Cities/<file_name>, already installed. */
void sc3k_macos_ui_ask_open_city(const char *file_name);
/* Opt-in update check (src/host/sc3k_macos_update.mm): the daily automatic one, and the menu's check now. */
void sc3k_macos_update_start(void);
void sc3k_macos_update_check_now(void);
/* What fullscreen gives on the main screen, in points: what Match display resolves to. */
void sc3k_macos_display_area(int *w, int *h);

/* Audio mixer tick (optional lock-free feeder from guest thread) */
void sc3k_audio_shutdown(void);

typedef struct {
    double ema_frame_ms;
    double ema_upload_ms;
    double ema_present_ms;
    double fps;
    uint64_t frames;
    uint64_t dirty_frames;
    uint64_t skipped_frames;
    int width;
    int height;
    int bpp;
} sc3k_perf_stats_t;

void sc3k_perf_record_frame(double frame_ms, double upload_ms, double present_ms, int w, int h, int bpp, int dirty);
void sc3k_perf_get_stats(sc3k_perf_stats_t *out);
void sc3k_perf_format_hud(char *buf, uint32_t cap);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_RUNTIME_H */
