/* arm64 macOS host for SC3U: thread 0 owns Cocoa/SDL3 (window, CAMetalLayer, cursors, events) and the
 * Metal presenter; lifted guest code runs on a 64 MB-stack pthread. Built with -DSC3K_HOST_NO_MAIN this
 * file provides only the host services and manifest parser (selftest_host links it that way). */
#define _DARWIN_C_SOURCE
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <SDL3/SDL.h>
#include <mach-o/dyld.h>

#include "sc3k_autosave.h"
#include "sc3k_cloud.h"
#include "sc3k_config.h"
#include "sc3k_content.h"
#include "sc3k_metal.h"
#include "sc3k_mods.h"
#include "sc3k_photo.h"
#include "sc3k_runtime.h"

/* ------------------------------------------------------------ paths */

static char g_game_dir[PATH_MAX] = "work/game";
static char g_user_dir[PATH_MAX] = "work/user";

const char *sc3k_game_dir(void) {
    return g_game_dir;
}
const char *sc3k_user_dir(void) {
    return g_user_dir;
}

static void mkdir_p(const char *path) {
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') *s = 0, mkdir(p, 0755), *s = '/';
    mkdir(p, 0755);
}

static void set_dir(char *dst, const char *src, int create) {
    char real[PATH_MAX];
    if (create) mkdir_p(src);
    snprintf(dst, PATH_MAX, "%s", realpath(src, real) ? real : src);
    for (size_t n = strlen(dst); n > 1 && dst[n - 1] == '/';)
        dst[--n] = 0;
}

static int exe_dir(char *out, size_t n) {
    char exe[PATH_MAX], real[PATH_MAX];
    uint32_t sz = (uint32_t)sizeof exe;
    if (_NSGetExecutablePath(exe, &sz) != 0) return 0;
    snprintf(out, n, "%s", realpath(exe, real) ? real : exe);
    char *slash = strrchr(out, '/');
    if (slash) *slash = 0;
    return 1;
}

/* tools/package_app.sh puts the game data inside the bundle, so a Finder launch needs no environment. */
static int bundled_game_dir(char *out, size_t n) {
    char dir[PATH_MAX], exe[PATH_MAX];
    if (!exe_dir(dir, sizeof dir)) return 0;
    snprintf(out, n, "%s/../Resources/game", dir);
    snprintf(exe, sizeof exe, "%s/Apps/SC3U.exe", out);
    return access(exe, R_OK) == 0;
}

/* Precedence: defaults < SC3K_GAME_DIR / SC3K_USER_DIR < command line. */
void sc3k_host_set_dirs(const char *game_dir, const char *user_dir) {
    const char *g = game_dir ? game_dir : getenv("SC3K_GAME_DIR");
    const char *u = user_dir ? user_dir : getenv("SC3K_USER_DIR");
    char def_game[PATH_MAX], def_user[PATH_MAX];
    if ((!g || !*g) && bundled_game_dir(def_game, sizeof def_game)) g = def_game;
    if (!u || !*u) {
        const char *home = getenv("HOME");
        struct stat st;
        if (stat("work/user", &st) == 0 && S_ISDIR(st.st_mode))
            snprintf(def_user, sizeof def_user, "work/user");
        else
            snprintf(def_user, sizeof def_user, "%s/Library/Application Support/Te Taone 3000", home ? home : ".");
        u = def_user;
    }
    set_dir(g_game_dir, g && *g ? g : "work/game", 0);
    set_dir(g_user_dir, u, 1);
}

/* A Finder launch hands stderr to /dev/null; keep this run's log and the one before it in dir instead.
 * Terminals, pipes and files the user redirected to keep stderr as it is. */
int sc3k_host_open_log(const char *dir) {
    struct stat st;
    if (!dir || !*dir || isatty(STDERR_FILENO)) return 0;
    if (fstat(STDERR_FILENO, &st) == 0 && !S_ISCHR(st.st_mode)) return 0;
    char cur[PATH_MAX], prev[PATH_MAX];
    mkdir_p(dir);
    snprintf(cur, sizeof cur, "%s/latest.log", dir);
    snprintf(prev, sizeof prev, "%s/previous.log", dir);
    rename(cur, prev);
    const int fd = open(cur, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return 0;
    const int ok = dup2(fd, STDERR_FILENO) >= 0;
    close(fd);
    return ok;
}

/* ------------------------------------------------------------ modules_manifest.tsv */

typedef struct {
    char name[64];
    char guest_path[260];
    char pe_path[PATH_MAX];
    uint32_t base, span, entry, rsrc_rva, rsrc_size;
    int is_main;
} sc3k_manifest_entry_t;

static int parse_hex(const char *s, uint32_t *out) {
    char *end;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 16);
    if (errno || end == s || *end || v > 0xFFFFFFFFull) return 0;
    *out = (uint32_t)v;
    return 1;
}

static int split_tabs(char *line, char **f, int max) {
    int n = 0;
    for (char *s = line; n < max;) {
        f[n++] = s;
        char *t = strchr(s, '\t');
        if (!t) break;
        *t = 0;
        s = t + 1;
    }
    return n;
}

/* Returns the entry count, or -1 (with the reason on stderr) on any malformed, overlapping or ambiguous row. */
int sc3k_host_load_manifest(const char *path, sc3k_manifest_entry_t *out, int max) {
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "[host] manifest %s: %s\n", path, strerror(errno));
        return -1;
    }
    char dir[PATH_MAX], line[2048];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash)
        *slash = 0;
    else
        snprintf(dir, sizeof dir, ".");
    int n = 0, mains = 0, ln = 0, bad = 0;
    while (!bad && fgets(line, sizeof line, f)) {
        ln++;
        size_t cut = strcspn(line, "\r\n");
        if (cut < sizeof line) line[cut] = 0;
        if (!line[0] || line[0] == '#' || !strncmp(line, "name\t", 5)) continue;
        char *fld[10];
        sc3k_manifest_entry_t e;
        memset(&e, 0, sizeof e);
        uint32_t is_main = 0;
        bad = split_tabs(line, fld, 10) != 9 || !parse_hex(fld[3], &e.base) || !parse_hex(fld[4], &e.span) ||
              !parse_hex(fld[5], &e.entry) || !parse_hex(fld[6], &e.rsrc_rva) || !parse_hex(fld[7], &e.rsrc_size) ||
              !parse_hex(fld[8], &is_main) || is_main > 1 || !fld[0][0] || !fld[2][0];
        bad = bad || (e.base & 0xFFFFu) || !e.span || (uint64_t)e.base + e.span > 0x7F000000ull;
        bad = bad || (e.entry && (e.entry < e.base || e.entry - e.base >= e.span));
        for (int i = 0; !bad && i < n; i++)
            bad = e.base < out[i].base + out[i].span && out[i].base < e.base + e.span;
        if (bad || n >= max) {
            fprintf(stderr, "[host] manifest %s:%d: %s\n", path, ln, bad ? "malformed or overlapping" : "too many");
            bad = 1;
            break;
        }
        snprintf(e.name, sizeof e.name, "%s", fld[0]);
        snprintf(e.guest_path, sizeof e.guest_path, "%s", fld[1]);
        if (fld[2][0] == '/')
            snprintf(e.pe_path, sizeof e.pe_path, "%s", fld[2]);
        else
            snprintf(e.pe_path, sizeof e.pe_path, "%s/%s", dir, fld[2]);
        e.is_main = (int)is_main;
        mains += e.is_main;
        out[n++] = e;
    }
    fclose(f);
    if (!bad && mains != 1) fprintf(stderr, "[host] manifest %s: %d main images (want 1)\n", path, mains);
    return bad || mains != 1 ? -1 : n;
}

/* --manifest > SC3K_MANIFEST > <exe_dir>/modules_manifest.tsv > bundle Resources > work/lifted. */
int sc3k_host_find_manifest(const char *cli, char *out, size_t n) {
    const char *env = getenv("SC3K_MANIFEST");
    if (cli && *cli) return snprintf(out, n, "%s", cli), 1;
    if (env && *env) return snprintf(out, n, "%s", env), 1;
    char dir[PATH_MAX];
    if (exe_dir(dir, sizeof dir)) {
        static const char *const rel[] = {"modules_manifest.tsv", "../Resources/modules_manifest.tsv"};
        for (size_t i = 0; i < sizeof rel / sizeof *rel; i++) {
            snprintf(out, n, "%s/%s", dir, rel[i]);
            if (access(out, R_OK) == 0) return 1;
        }
    }
    snprintf(out, n, "work/lifted/modules_manifest.tsv");
    return access(out, R_OK) == 0;
}

/* ------------------------------------------------------------ main thread + windows */

static atomic_int g_headless;

int sc3k_host_is_headless(void) {
    return atomic_load(&g_headless);
}

void sc3k_host_run_on_main(void (*fn)(void *), void *ud) {
    if (!fn) return;
    if (SDL_IsMainThread() || !SDL_WasInit(SDL_INIT_EVENTS)) {
        fn(ud);
        return;
    }
    if (!SDL_RunOnMainThread(fn, ud, true)) fprintf(stderr, "[host] SDL_RunOnMainThread: %s\n", SDL_GetError());
}

#define MAX_WINDOWS 16
static struct {
    uint32_t hwnd;
    SDL_Window *win;
} g_win[MAX_WINDOWS];
static SDL_Window *g_main_win;
static pthread_mutex_t g_win_mx = PTHREAD_MUTEX_INITIALIZER;

int sc3k_host_register_window(uint32_t hwnd, void *win) {
    int rc = -1;
    pthread_mutex_lock(&g_win_mx);
    for (int i = 0; i < MAX_WINDOWS && rc; i++)
        if (g_win[i].hwnd == hwnd || !g_win[i].win) g_win[i].hwnd = hwnd, g_win[i].win = win, rc = 0;
    pthread_mutex_unlock(&g_win_mx);
    return rc;
}

/* SC3U creates one top-level "Gonzo" window (GZGraphicD); the first HWND asked about binds to ours. */
void *sc3k_host_sdl_window(uint32_t guest_hwnd) {
    if (!guest_hwnd) return NULL;
    void *w = NULL;
    pthread_mutex_lock(&g_win_mx);
    for (int i = 0; i < MAX_WINDOWS && !w; i++)
        if (g_win[i].win && g_win[i].hwnd == guest_hwnd) w = g_win[i].win;
    for (int i = 0; i < MAX_WINDOWS && !w && g_main_win; i++)
        if (g_win[i].win == g_main_win && !g_win[i].hwnd) g_win[i].hwnd = guest_hwnd, w = g_main_win;
    pthread_mutex_unlock(&g_win_mx);
    return w;
}

uint32_t sc3k_host_guest_hwnd(void *sdl_window) {
    uint32_t h = 0;
    pthread_mutex_lock(&g_win_mx);
    for (int i = 0; i < MAX_WINDOWS && !h && sdl_window; i++)
        if (g_win[i].win == sdl_window) h = g_win[i].hwnd;
    pthread_mutex_unlock(&g_win_mx);
    return h;
}

/* ------------------------------------------------------------ cursors */

#define CURSOR_CACHE 128
static struct {
    uint64_t key;
    SDL_Cursor *cur;
} g_cursors[CURSOR_CACHE];

typedef struct {
    const uint32_t *argb;
    int w, h, hot_x, hot_y;
} cursor_req_t;

static uint64_t cursor_key(const cursor_req_t *r) {
    if (!r || !r->argb || r->w <= 0 || r->h <= 0) return 1;
    uint64_t k = 1469598103934665603ull;
    const uint32_t dims[4] = {(uint32_t)r->w, (uint32_t)r->h, (uint32_t)r->hot_x, (uint32_t)r->hot_y};
    for (int i = 0; i < 4; i++)
        k = (k ^ dims[i]) * 1099511628211ull;
    const size_t n = (size_t)r->w * (size_t)r->h;
    for (size_t i = 0; i < n; i++)
        k = (k ^ r->argb[i]) * 1099511628211ull;
    return k ? k : 1;
}

/* A 32x32 game cursor must cover 64x64 device px at 2x, so a nearest 2x alternate image keeps it crisp. */
static SDL_Cursor *make_cursor(const cursor_req_t *r) {
    SDL_Surface *s = SDL_CreateSurfaceFrom(r->w, r->h, SDL_PIXELFORMAT_ARGB8888, (void *)r->argb, r->w * 4);
    SDL_Surface *s2 = SDL_CreateSurface(r->w * 2, r->h * 2, SDL_PIXELFORMAT_ARGB8888);
    if (s && s2) {
        for (int y = 0; y < r->h * 2; y++) {
            uint32_t *row = (uint32_t *)((uint8_t *)s2->pixels + (size_t)y * (size_t)s2->pitch);
            for (int x = 0; x < r->w * 2; x++)
                row[x] = r->argb[(size_t)(y / 2) * (size_t)r->w + (size_t)(x / 2)];
        }
        SDL_AddSurfaceAlternateImage(s, s2);
    }
    SDL_Cursor *c = s ? SDL_CreateColorCursor(s, r->hot_x, r->hot_y) : NULL;
    SDL_DestroySurface(s2);
    SDL_DestroySurface(s);
    return c;
}

static void do_set_cursor(void *ud) {
    const cursor_req_t *r = (const cursor_req_t *)ud;
    uint64_t key = cursor_key(r);
    int slot = (int)(key % CURSOR_CACHE);
    if (g_cursors[slot].key != key) {
        SDL_Cursor *c = make_cursor(r);
        if (!c) return;
        if (g_cursors[slot].cur) SDL_DestroyCursor(g_cursors[slot].cur);
        g_cursors[slot].key = key, g_cursors[slot].cur = c;
    }
    SDL_SetCursor(g_cursors[slot].cur);
    SDL_ShowCursor();
}

static void do_default_cursor(void *ud) {
    (void)ud;
    SDL_SetCursor(SDL_GetDefaultCursor());
}

void sc3k_host_set_cursor_argb(const uint32_t *argb, int w, int h, int hot_x, int hot_y) {
    if (!argb || w <= 0 || h <= 0 || w > 256 || h > 256 || !SDL_WasInit(SDL_INIT_VIDEO)) return;
    cursor_req_t r = {argb, w, h,
                      hot_x < 0    ? 0
                      : hot_x >= w ? w - 1
                                   : hot_x,
                      hot_y < 0    ? 0
                      : hot_y >= h ? h - 1
                                   : hot_y};
    sc3k_host_run_on_main(do_set_cursor, &r);
}

void sc3k_host_set_default_cursor(void) {
    if (SDL_WasInit(SDL_INIT_VIDEO)) sc3k_host_run_on_main(do_default_cursor, NULL);
}

/* ------------------------------------------------------------ events */

static sc3k_metal_presenter_t *g_presenter;
static atomic_int g_quit_requests;
static void refresh_fps_cap(void);

static void update_drawable(void) {
    if (!g_main_win || !g_presenter) return;
    int w = 0, h = 0;
    if (sc3k_config_global()->retina_scale == SC3K_RETINA_1X)
        SDL_GetWindowSize(g_main_win, &w, &h);
    else
        SDL_GetWindowSizeInPixels(g_main_win, &w, &h);
    sc3k_metal_set_drawable_size(g_presenter, w, h);
    refresh_fps_cap();
}

/* ------------------------------------------------------------ fullscreen, live settings, hotkeys */

static atomic_int g_fullscreen;
static int g_last_fps_request = INT_MIN, g_last_fps_cap = -1, g_last_refresh = -1;

static void refresh_fps_cap(void) {
    const sc3k_config_t *cfg = sc3k_config_global();
    int refresh = 60;
    if (g_main_win) {
        SDL_DisplayID display = SDL_GetDisplayForWindow(g_main_win);
        const SDL_DisplayMode *mode = display ? SDL_GetCurrentDisplayMode(display) : NULL;
        if (mode && mode->refresh_rate > 0.0f) refresh = (int)(mode->refresh_rate + 0.5f);
    }
    int cap = sc3k_config_resolve_fps_cap(cfg->fps_cap, refresh);
    if (cfg->fps_cap != g_last_fps_request || cap != g_last_fps_cap || refresh != g_last_refresh) {
        char numeric[16];
        const char *mode = sc3k_config_fps_cap_name(cfg->fps_cap);
        if (!mode) {
            snprintf(numeric, sizeof numeric, "%d", cfg->fps_cap);
            mode = numeric;
        }
        fprintf(stderr, "[fps] cap %d (display %d Hz, mode %s)\n", cap, refresh, mode);
        g_last_fps_request = cfg->fps_cap, g_last_fps_cap = cap, g_last_refresh = refresh;
    }
#ifndef SC3K_HOST_NO_MAIN
    sc3k_ddraw_bridge_set_fps_cap(cap);
#endif
}

static void drawable_changed(void) {
    update_drawable();
    sc3k_ddraw_bridge_notify_resize();
}

/* Native Spaces fullscreen (no display mode switch); SDL reports the settled size as PIXEL_SIZE_CHANGED. */
static void do_set_fullscreen(void *ud) {
    int on = *(const int *)ud;
    if (g_main_win && !SDL_SetWindowFullscreen(g_main_win, on != 0)) {
        fprintf(stderr, "[host] SDL_SetWindowFullscreen: %s\n", SDL_GetError());
    } else {
        atomic_store(&g_fullscreen, on);
        sc3k_config_global()->fullscreen = on;
    }
    drawable_changed();
    sc3k_macos_ui_sync();
}

void sc3k_host_set_fullscreen(int on) {
    on = on != 0;
    sc3k_host_run_on_main(do_set_fullscreen, &on);
}

int sc3k_host_is_fullscreen(void) {
    return atomic_load(&g_fullscreen);
}

void sc3k_host_toggle_fullscreen(void) {
    sc3k_host_set_fullscreen(!sc3k_host_is_fullscreen());
}

static void do_open_settings(void *ud) {
    (void)ud;
    sc3k_macos_ui_open_settings();
}

void sc3k_host_open_settings(void) {
    if (!sc3k_host_is_headless()) sc3k_host_run_on_main(do_open_settings, NULL);
}

struct open_url {
    const char *url;
    int ok;
};

static void do_open_url(void *ud) {
    struct open_url *r = ud;
    r->ok = SDL_OpenURL(r->url);
    if (!r->ok) fprintf(stderr, "[host] SDL_OpenURL: %s\n", SDL_GetError());
}

int sc3k_host_open_url(const char *url) {
    struct open_url r = {url, 0};
    if (url && !sc3k_host_is_headless()) sc3k_host_run_on_main(do_open_url, &r);
    return r.ok;
}

int sc3k_host_get_viewport(int *vx, int *vy, int *vw, int *vh, int *draw_w, int *draw_h) {
    int dw = 0, dh = 0;
    if (g_main_win) SDL_GetWindowSizeInPixels(g_main_win, &dw, &dh);
    if (draw_w) *draw_w = dw;
    if (draw_h) *draw_h = dh;
    sc3k_metal_get_viewport(g_presenter, vx, vy, vw, vh);
    return g_presenter != NULL;
}

static void do_apply_live(void *ud) {
    (void)ud;
    const sc3k_config_t *cfg = sc3k_config_global();
    if (g_presenter) {
        sc3k_metal_set_scale_mode(g_presenter, cfg->scale_mode);
        sc3k_metal_set_sharpness(g_presenter, cfg->sharpness);
        sc3k_metal_set_vector_glyphs(g_presenter, cfg->vector_glyphs);
    }
    if ((cfg->fullscreen != 0) != (sc3k_host_is_fullscreen() != 0)) {
        sc3k_host_set_fullscreen(cfg->fullscreen);
    } else {
        drawable_changed();
        sc3k_macos_ui_sync();
    }
    sc3k_mods_apply_config(cfg);
}

void sc3k_host_apply_live_settings(void) {
    sc3k_host_run_on_main(do_apply_live, NULL);
}

/* The frame is read back here, on thread 0, which the presenter serialises against the GPU thread itself;
 * the PNG is encoded and written on sc3k_macos_photo's queue. */
void sc3k_host_take_photo(void) {
    int w = 0, h = 0;
    if (!sc3k_config_global()->photo_enabled || sc3k_host_is_headless()) return;
    sc3k_macos_photo_save(g_presenter ? sc3k_metal_capture_rgba8(g_presenter, &w, &h) : NULL, w, h);
}

/* One Cmd+T can arrive twice: AppKit runs the menu item's key equivalent and SDL reports the key to the game
 * window as well. Whichever comes first takes the photo; the other, moments later, is the same press. */
#define PHOTO_KEY_GAP_MS 300u

void sc3k_host_photo_key(void) {
    static uint64_t next_ms;
    const uint64_t now = SDL_GetTicks();
    if (now < next_ms) return;
    next_ms = now + PHOTO_KEY_GAP_MS;
    sc3k_host_take_photo();
}

enum { HOTKEY_NONE = 0, HOTKEY_FULLSCREEN, HOTKEY_SETTINGS, HOTKEY_PHOTO };

int sc3k_host_hotkey(uint32_t scancode, uint32_t mod) {
    int gui = (mod & SDL_KMOD_GUI) != 0, alt = (mod & SDL_KMOD_ALT) != 0;
    if (scancode == SDL_SCANCODE_F11 || ((gui || alt) && scancode == SDL_SCANCODE_RETURN)) return HOTKEY_FULLSCREEN;
    if (gui && scancode == SDL_SCANCODE_COMMA) return HOTKEY_SETTINGS;
    if (gui && scancode == SDL_SCANCODE_T && sc3k_config_global()->photo_enabled) return HOTKEY_PHOTO;
    return HOTKEY_NONE;
}

/* Host hotkeys never reach the guest, so neither the press nor its release is forwarded. */
static int handle_hotkey(const SDL_Event *ev) {
    if (ev->type != SDL_EVENT_KEY_DOWN && ev->type != SDL_EVENT_KEY_UP) return 0;
    int hk = sc3k_host_hotkey((uint32_t)ev->key.scancode, (uint32_t)ev->key.mod);
    if (hk == HOTKEY_NONE) return 0;
    if (ev->type == SDL_EVENT_KEY_DOWN && !ev->key.repeat) {
        if (hk == HOTKEY_FULLSCREEN)
            sc3k_host_toggle_fullscreen();
        else if (hk == HOTKEY_PHOTO)
            sc3k_host_photo_key();
        else
            sc3k_host_open_settings();
    }
    return 1;
}

/* Files dropped on the game window, and documents Finder opens with the app (SDL reports both as drops),
 * install as content; one report covers the whole batch. A lone city is opened instead: at once from the
 * main menu, and only after the player agrees when it would replace the city being played. */
static sc3k_content_result_t g_dropped;

static void drop_complete(void) {
    const char *city = g_dropped.city;
    if (!city[0])
        sc3k_macos_ui_content_report(&g_dropped);
    else if (sc3k_game_city_open())
        sc3k_macos_ui_ask_open_city(city);
    else if (sc3k_game_open_city(city, 0))
        fprintf(stderr, "[content] opening %s\n", city);
    else
        sc3k_macos_ui_content_report(&g_dropped);
    memset(&g_dropped, 0, sizeof g_dropped);
}

static void handle_event(const SDL_Event *ev) {
    switch (ev->type) {
    case SDL_EVENT_DROP_FILE:
        sc3k_content_install(ev->drop.data, g_user_dir, g_game_dir, &g_dropped);
        break;
    case SDL_EVENT_DROP_COMPLETE:
        drop_complete();
        break;
    case SDL_EVENT_QUIT:
        atomic_fetch_add(&g_quit_requests, 1);
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        drawable_changed();
        break;
    case SDL_EVENT_WINDOW_MOVED:
        refresh_fps_cap();
        break;
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
        atomic_store(&g_fullscreen, ev->type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN);
        sc3k_config_global()->fullscreen = ev->type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN;
        drawable_changed();
        sc3k_macos_ui_sync();
        break;
    default:
        break;
    }
    if (!handle_hotkey(ev)) sc3k_input_handle_sdl_event(ev);
}

void sc3k_host_pump_events(void) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev))
        handle_event(&ev);
}

/* ------------------------------------------------------------ command line */

typedef struct {
    const char *game, *user, *manifest, *fps, *scale, *dump, *dump_dir, *sharpness, *map_size;
    int headless, potato, permissive, fullscreen, modern_camera, no_gpu_glyphs, no_gpu_thread;
} cli_t;

static int parse_cli(int argc, char **argv, cli_t *c) {
    memset(c, 0, sizeof *c);
    c->fullscreen = c->modern_camera = -1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char **slot = !strcmp(a, "--game-dir")      ? &c->game
                            : !strcmp(a, "--user-dir")    ? &c->user
                            : !strcmp(a, "--manifest")    ? &c->manifest
                            : !strcmp(a, "--fps-cap")     ? &c->fps
                            : !strcmp(a, "--scale-mode")  ? &c->scale
                            : !strcmp(a, "--dump-frames") ? &c->dump
                            : !strcmp(a, "--dump-dir")    ? &c->dump_dir
                            : !strcmp(a, "--sharpness")   ? &c->sharpness
                            : !strcmp(a, "--map-size")    ? &c->map_size
                                                          : NULL;
        if (slot && i + 1 < argc)
            *slot = argv[++i];
        else if (!strcmp(a, "--headless"))
            c->headless = 1;
        else if (!strcmp(a, "--potato"))
            c->potato = 1;
        else if (!strcmp(a, "--permissive"))
            c->permissive = 1;
        else if (!strcmp(a, "--fullscreen") || !strcmp(a, "--windowed"))
            c->fullscreen = a[2] == 'f';
        else if (!strcmp(a, "--modern-camera") || !strcmp(a, "--no-modern-camera"))
            c->modern_camera = a[2] == 'm';
        else if (!strcmp(a, "--no-gpu-glyphs"))
            c->no_gpu_glyphs = 1;
        else if (!strcmp(a, "--no-gpu-thread"))
            c->no_gpu_thread = 1;
        else
            return !strcmp(a, "--help") || !strcmp(a, "-h") ? 0 : -1;
    }
    return 1;
}

static int parse_long(const char *s, long lo, long hi, long *out) {
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || end == s || *end || v < lo || v > hi) return 0;
    *out = v;
    return 1;
}

static int apply_cli(sc3k_config_t *cfg, const cli_t *c) {
    long v;
    if (c->potato) sc3k_config_apply_preset(cfg, SC3K_PRESET_POTATO);
    if (c->headless) cfg->headless = 1;
    if (c->permissive) cfg->permissive = 1;
    if (c->fps) {
        if (!sc3k_config_parse_fps_cap(c->fps, &cfg->fps_cap) || cfg->fps_cap > 1000)
            return fprintf(stderr, "[host] bad --fps-cap %s (auto|display|0..1000)\n", c->fps), -1;
    }
    if (c->scale) {
        int m = sc3k_config_parse_scale_mode(c->scale);
        if (m < 0) return fprintf(stderr, "[host] bad --scale-mode %s\n", c->scale), -1;
        cfg->scale_mode = (sc3k_scale_mode_t)m;
    }
    if (c->sharpness) {
        char *end;
        float f = strtof(c->sharpness, &end);
        if (end == c->sharpness || *end || !(f >= 0.0f && f <= 1.0f))
            return fprintf(stderr, "[host] bad --sharpness %s (0..1)\n", c->sharpness), -1;
        cfg->sharpness = f;
    }
    if (c->map_size) {
        if (!parse_long(c->map_size, 64, 1024, &v))
            return fprintf(stderr, "[host] bad --map-size %s (64..1024)\n", c->map_size), -1;
        cfg->big_city_size = sc3k_config_snap_map_size((int)v);
        cfg->big_city_enabled = cfg->big_city_size > 256;
    }
    if (c->fullscreen >= 0) cfg->fullscreen = c->fullscreen;
    if (c->modern_camera >= 0) cfg->modern_camera = c->modern_camera;
    if (c->no_gpu_glyphs) cfg->gpu_glyphs = 0;
    if (c->no_gpu_thread) cfg->gpu_thread = 0;
    if (c->dump) snprintf(cfg->dump_frames, sizeof cfg->dump_frames, "%s", c->dump);
    if (c->dump_dir) snprintf(cfg->dump_dir, sizeof cfg->dump_dir, "%s", c->dump_dir);
    return 0;
}

/* Returns 1 when the arguments applied, 0 for --help, -1 for a bad option or value. */
int sc3k_host_cli_to_config(int argc, char **argv, sc3k_config_t *cfg) {
    cli_t c;
    int rc = parse_cli(argc, argv, &c);
    return rc <= 0 ? rc : apply_cli(cfg, &c) == 0 ? 1 : -1;
}

#ifdef SC3K_HOST_NO_MAIN
/* selftest_host links no AppKit UI and no lifted mods. */
void sc3k_mods_init(void) {}
void sc3k_mods_apply_config(const sc3k_config_t *cfg) {
    (void)cfg;
}
void sc3k_glyphs_init(void) {}
void sc3k_macos_ui_install(void) {}
void sc3k_macos_ui_open_settings(void) {}
void sc3k_macos_ui_sync(void) {}
void sc3k_macos_ui_set_app_icon(void) {}
void sc3k_macos_ui_show_first_run_hint(void) {}
void sc3k_macos_update_start(void) {}
void sc3k_macos_display_area(int *w, int *h) {
    *w = 0, *h = 0;
}
#endif

#ifndef SC3K_HOST_NO_MAIN
#include "pe_loader.h"
#include "win32hle.h"

extern void sc3k_eh_thread_init(void);
extern void sc3k_input_register(void);

static void sc3k_k_RaiseException(void) {
    sc3k_eh_raise_exception(A32(0), A32(1), A32(2), A32(3));
    RETV(4);
}
static void sc3k_k_RtlUnwind(void) {
    uint32_t rv = A32(3);
    sc3k_eh_rtl_unwind(A32(0), A32(1), A32(2), rv);
    RET(rv, 4);
}

#define GAME_STACK (64u * 1024u * 1024u)
#define MAX_MANIFEST 128

static atomic_int g_game_done;
static uint32_t g_entry, g_exit_code;
static Uint32 g_wake_event;

static void usage(const char *argv0) {
    fprintf(
        stderr,
        "usage: %s [--game-dir DIR] [--user-dir DIR] [--manifest TSV] [--headless] [--potato]\n"
        "          [--fps-cap N|auto|display] [--scale-mode sharp|integer|nearest|linear|metalfx] [--sharpness 0..1]\n"
        "          [--fullscreen|--windowed] [--map-size 256..1024] [--modern-camera|--no-modern-camera]\n"
        "          [--no-gpu-glyphs] [--no-gpu-thread] [--dump-frames LIST] [--dump-dir DIR] [--permissive]\n"
        "  Cmd+Return / Alt+Return / F11 toggle fullscreen; Cmd+, opens Settings; Cmd+T saves a photo.\n",
        argv0);
}

static void register_win32hle(void) {
    static const win32hle_shim *const tables[] = {
        win32hle_kernel32, win32hle_kernel32_ext, win32hle_kernel32_crt, win32hle_module,
        win32hle_gdi32,    win32hle_user32,       win32hle_winmm,        win32hle_wsock32,
        win32hle_ole32,    win32hle_advapi32,     win32hle_ddraw,
    };
    for (size_t i = 0; i < sizeof tables / sizeof *tables; i++)
        win32hle_register(tables[i]);
}

/* Every lifted image goes in at its dense base before anything allocates guest memory. */
static int map_modules(const sc3k_manifest_entry_t *m, int n, pe_image *img) {
    for (int i = 0; i < n; i++) {
        if (recomp_pe_map_fixed(m[i].pe_path, m[i].base, &img[i]) != 0 || img[i].base != m[i].base) {
            fprintf(stderr, "[host] cannot map %s at 0x%08X\n", m[i].pe_path, m[i].base);
            return -1;
        }
        if (img[i].span != m[i].span || img[i].entry != m[i].entry)
            fprintf(stderr, "[host] %s: manifest span/entry 0x%X/0x%08X, image 0x%X/0x%08X (using the image)\n",
                    m[i].name, m[i].span, m[i].entry, img[i].span, img[i].entry);
        hle_module_register_lifted(m[i].guest_path, img[i].base, img[i].span, img[i].entry, img[i].resource_rva,
                                   img[i].resource_size, m[i].is_main);
        sc3k_eh_register_module(img[i].base, img[i].span, m[i].name);
        if (m[i].is_main) g_entry = img[i].entry;
    }
    return 0;
}

static int bind_modules(const sc3k_manifest_entry_t *m, int n, const pe_image *img, int permissive) {
    int total = 0;
    for (int i = 0; i < n; i++) {
        int u = recomp_pe_bind2(&img[i], hle_resolve_import2);
        if (u) fprintf(stderr, "[host] %s: %d unresolved imports\n", m[i].name, u);
        total += u;
    }
    if (total && !permissive)
        fprintf(stderr, "[host] %d unresolved imports (SC3K_PERMISSIVE=1 to run anyway)\n", total);
    return total && !permissive ? -1 : 0;
}

static void *game_thread(void *arg) {
    (void)arg;
    sc3k_eh_thread_init();
    hle_mark_main_thread();
    sc3k_autosave_mark_game_thread();
    const hle_module_t *crt = hle_module_by_name("MSVCRT.DLL");
    if (crt && !hle_module_call_dllmain(crt->base)) {
        fprintf(stderr, "[host] MSVCRT.DLL DllMain returned FALSE\n");
        g_exit_code = 3;
    } else {
        g_exit_code = hle_call_guest(g_entry, 0, NULL);
        fprintf(stderr, "[host] guest entry returned %u\n", g_exit_code);
    }
    atomic_store(&g_game_done, 1);
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = g_wake_event;
    SDL_PushEvent(&ev);
    return NULL;
}

static int open_window(const sc3k_config_t *cfg) {
    SDL_WindowFlags fl = SDL_WINDOW_METAL | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE;
    int start_w = 0, start_h = 0;
    sc3k_config_start_size(cfg, &start_w, &start_h);
    g_main_win = SDL_CreateWindow("Te T\xC4\x81one 3000", start_w, start_h, fl);
    SDL_MetalView view = g_main_win ? SDL_Metal_CreateView(g_main_win) : NULL;
    void *layer = view ? SDL_Metal_GetLayer(view) : NULL;
    g_presenter = layer ? sc3k_metal_create(layer, 0, cfg->scale_mode) : NULL;
    if (!g_presenter) return fprintf(stderr, "[host] window/Metal setup failed: %s\n", SDL_GetError()), -1;
    sc3k_metal_set_sharpness(g_presenter, cfg->sharpness);
    sc3k_host_register_window(0, g_main_win);
    update_drawable();
    sc3k_macos_ui_install();
    sc3k_macos_ui_set_app_icon();
    if (cfg->dump_frames[0] == '\0') sc3k_macos_ui_show_first_run_hint();
    sc3k_macos_update_start();
    if (cfg->fullscreen) sc3k_host_set_fullscreen(1);
    return 0;
}

int main(int argc, char **argv) {
    const char *home = getenv("HOME");
    if (home && *home) {
        char logs[PATH_MAX];
        snprintf(logs, sizeof logs, "%s/Library/Logs/Te Taone 3000", home);
        sc3k_host_open_log(logs);
    }
    cli_t cli;
    int pc = parse_cli(argc, argv, &cli);
    if (pc <= 0) {
        usage(argv[0]);
        return pc < 0 ? 64 : 0;
    }
    sc3k_host_set_dirs(cli.game, cli.user);
    sc3k_config_t *cfg = sc3k_config_global();
    sc3k_config_load(cfg, g_user_dir);
    sc3k_config_apply_env(cfg);
    if (apply_cli(cfg, &cli) != 0) return 64;
    if (cfg->permissive) setenv("SC3K_PERMISSIVE", "1", 1);
    atomic_store(&g_headless, cfg->headless);
    fprintf(stderr, "[host] game %s, user %s, %s, fps cap mode %s, %s\n", g_game_dir, g_user_dir,
            cfg->headless     ? "headless"
            : cfg->fullscreen ? "fullscreen"
                              : "windowed",
            sc3k_config_fps_cap_name(cfg->fps_cap) ? sc3k_config_fps_cap_name(cfg->fps_cap) : "numeric",
            sc3k_config_scale_mode_name(cfg->scale_mode));

    char manifest[PATH_MAX];
    if (!sc3k_host_find_manifest(cli.manifest, manifest, sizeof manifest)) {
        fprintf(stderr, "[host] no modules_manifest.tsv (--manifest, SC3K_MANIFEST, or work/lifted)\n");
        return 2;
    }
    static sc3k_manifest_entry_t mods[MAX_MANIFEST];
    static pe_image imgs[MAX_MANIFEST];
    int nmods = sc3k_host_load_manifest(manifest, mods, MAX_MANIFEST);
    if (nmods <= 0) return 2;

    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetAppMetadata("Te Taone 3000", SC3K_APP_VERSION, "nz.tetaone.sc3k");
    SDL_InitFlags init =
        SDL_INIT_EVENTS | (cfg->headless ? 0 : SDL_INIT_VIDEO) | (cfg->audio_enabled ? SDL_INIT_AUDIO : 0);
    if (!SDL_Init(init)) return fprintf(stderr, "[host] SDL_Init: %s\n", SDL_GetError()), 1;
    if (cfg->headless) refresh_fps_cap();
    g_wake_event = SDL_RegisterEvents(1);
    if (!cfg->headless) {
        int disp_w = 0, disp_h = 0;
        sc3k_macos_display_area(&disp_w, &disp_h);
        sc3k_config_set_display_size(disp_w, disp_h);
    }

    hle_mem_init();
    sc3k_eh_init();
    hle_eh_in_code_hook = sc3k_eh_addr_in_code;
    if (map_modules(mods, nmods, imgs) != 0) return SDL_Quit(), 2;

    /* sc3k_win32_ext_register maps C:\SC3K to the game dir (overlay in the user dir) and chdirs to Apps. */
    register_win32hle();
    static const win32hle_shim eh_shims[] = {
        {"RaiseException", sc3k_k_RaiseException},
        {"RtlUnwind", sc3k_k_RtlUnwind},
        {NULL, NULL},
    };
    win32hle_register_override(eh_shims);
    sc3k_win32_ext_register();
    sc3k_gzcom_hle_register();
    sc3k_uv_hle_register();
    sc3k_audio_register();
    sc3k_ddraw_bridge_register();
    sc3k_input_register();
    if (bind_modules(mods, nmods, imgs, cfg->permissive) != 0) return SDL_Quit(), 2;
    sc3k_mods_apply_config(cfg);
    sc3k_mods_init();
    sc3k_glyphs_init();

    if (cfg->headless)
        g_presenter = sc3k_metal_create(NULL, 1, cfg->scale_mode);
    else if (open_window(cfg) != 0)
        return SDL_Quit(), 1;
    if (cfg->headless) sc3k_metal_set_sharpness(g_presenter, cfg->sharpness);
    sc3k_metal_set_vector_glyphs(g_presenter, cfg->vector_glyphs);
    sc3k_ddraw_bridge_set_presenter(g_presenter);
    if (cfg->gpu_thread && !cfg->headless) sc3k_ddraw_bridge_start_gpu_thread();

    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, GAME_STACK);
    pthread_t t;
    int started = pthread_create(&t, &at, game_thread, NULL) == 0;
    pthread_attr_destroy(&at);
    if (!started) {
        sc3k_ddraw_bridge_stop_gpu_thread();
        return fprintf(stderr, "[host] cannot start the game thread\n"), SDL_Quit(), 1;
    }

    sc3k_cloud_start(g_user_dir);
    while (!atomic_load(&g_game_done) && atomic_load(&g_quit_requests) < 2) {
        SDL_Event ev;
        if (SDL_WaitEventTimeout(&ev, 2) && ev.type != g_wake_event) handle_event(&ev);
        sc3k_host_pump_events();
        sc3k_ddraw_bridge_tick();
        sc3k_autosave_host_tick();
    }
    sc3k_audio_shutdown();
    sc3k_macos_photo_flush();
    sc3k_cloud_stop();
    if (!atomic_load(&g_game_done)) {
        fprintf(stderr, "[host] quit requested twice; leaving without the guest\n");
        _exit(0);
    }
    pthread_join(t, NULL);
    sc3k_ddraw_bridge_stop_gpu_thread();
    sc3k_ddraw_bridge_set_presenter(NULL);
    sc3k_metal_destroy(g_presenter);
    SDL_Quit();
    return (int)g_exit_code;
}
#endif
