#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "sc3k_config.h"
#include "sc3k_metal.h"
#include "sc3k_runtime.h"
#include "win32hle.h"

#define RING 3
#define MAX_FONTS 16

typedef struct {
    uint8_t *px;
    size_t cap;
    int w, h, pitch, bpp;
    sc3k_pixel_fmt_t fmt;
    uint32_t seq;
    uint32_t pal[256];
} frame_t;

typedef struct {
    uint32_t id;
    uint8_t *px;
    int w, h;
    uint8_t key;
    int aa, sent, has_cells;
    sc3k_glyph_cell_t cells[256];
} font_t;

/* Mailbox triple buffer: the guest thread diffs the live primary into `staging` under the machine lock (in
 * hle_dd_primary_hook), copies it to slot[wr] and swaps wr with rd_ready; the presenting thread swaps rd_ready
 * with rd and presents slot[rd] without holding mx, so neither side ever waits on the other's frame. */
static struct {
    pthread_mutex_t mx;
    pthread_cond_t cv, idle_cv;
    sc3k_metal_presenter_t *pres;
    uint8_t *staging;
    size_t cap;
    int w, h, pitch, bpp;
    int world_w, world_h;
    sc3k_pixel_fmt_t fmt;
    uint32_t pal[256];
    frame_t slot[RING];
    int wr, ready, rd, fresh, has_rd;
    int pal_dirty, repaint, busy;
    uint32_t seq, shown_seq;
    int dirty_y0, dirty_y1, full;
    uint64_t next_ns, last_shown_ns, frames;
    double snap_ms;
    sc3k_gpu_glyph_t glyphs[SC3K_MAX_GPU_GLYPHS];
    int nglyphs;
    sc3k_gpu_glyph_t pending_glyphs[SC3K_MAX_GPU_GLYPHS];
    int pending_nglyphs;
    uint32_t glyph_gen, shown_glyph_gen;
    font_t fonts[MAX_FONTS];
    int nfonts, fonts_pending;
    pthread_t gpu;
    int gpu_running, gpu_stop;
} g_br = {.mx = PTHREAD_MUTEX_INITIALIZER,
          .cv = PTHREAD_COND_INITIALIZER,
          .idle_cv = PTHREAD_COND_INITIALIZER,
          .wr = 0,
          .ready = 1,
          .rd = 2,
          .dirty_y0 = -1};

static atomic_int g_fps_cap = 60;

static struct {
    pthread_mutex_t mx;
    sc3k_perf_stats_t s;
} g_perf = {.mx = PTHREAD_MUTEX_INITIALIZER};

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void sleep_until(uint64_t t) {
    for (uint64_t n = now_ns(); n < t; n = now_ns()) {
        struct timespec ts = {(time_t)((t - n) / 1000000000ull), (long)((t - n) % 1000000000ull)};
        if (nanosleep(&ts, NULL) != 0 && errno != EINTR) return;
    }
}

static int fmt_of_bpp(int bpp, sc3k_pixel_fmt_t *out) {
    switch (bpp) {
    case 8:
        *out = SC3K_FMT_INDEX8;
        return 1;
    case 15:
        *out = SC3K_FMT_RGB555;
        return 1;
    case 16:
        *out = SC3K_FMT_RGB565;
        return 1;
    case 32:
        *out = SC3K_FMT_XRGB8888;
        return 1;
    default:
        return 0;
    }
}

/* SC3U has no limiter and scrolls a fixed 32 px per frame, so pacing the primary's updates is
 * what keeps camera speed sane. The machine is released while asleep so cGZThread workers run. */
static void pace(void) {
    int cap = atomic_load(&g_fps_cap);
    if (cap <= 0) return;
    uint64_t interval = 1000000000ull / (uint64_t)cap, now = now_ns();
    if (g_br.next_ns > now) {
        hle_block_begin();
        sleep_until(g_br.next_ns);
        hle_block_end();
        now = g_br.next_ns;
    }
    g_br.next_ns = g_br.next_ns && now - g_br.next_ns < interval ? g_br.next_ns + interval : now + interval;
}

static int pending_work(void) {
    return g_br.fresh || g_br.repaint || g_br.glyph_gen != g_br.shown_glyph_gen || g_br.fonts_pending;
}

/* Called with mx held once staging holds a new frame or palette. */
static void publish(size_t need) {
    frame_t *f = &g_br.slot[g_br.wr];
    if (f->cap < need) {
        uint8_t *n = realloc(f->px, need);
        if (!n) return;
        f->px = n, f->cap = need;
    }
    memcpy(f->px, g_br.staging, need);
    f->w = g_br.w, f->h = g_br.h, f->pitch = g_br.pitch, f->bpp = g_br.bpp, f->fmt = g_br.fmt, f->seq = g_br.seq;
    memcpy(f->pal, g_br.pal, sizeof f->pal);
    int t = g_br.wr;
    g_br.wr = g_br.ready, g_br.ready = t, g_br.fresh = 1;
    pthread_cond_signal(&g_br.cv);
}

static void snapshot(void) {
    const uint8_t *px;
    const uint32_t *pe;
    int w, h, pitch, bpp;
    unsigned seq;
    sc3k_pixel_fmt_t fmt;
    if (!hle_dd_frame(&px, &w, &h, &pitch, &bpp, &pe, &seq) || !px || w <= 0 || h <= 0 || !fmt_of_bpp(bpp, &fmt))
        return;
    uint64_t t0 = now_ns();
    int row = w * (bpp == 15 ? 2 : bpp / 8);
    pthread_mutex_lock(&g_br.mx);
    size_t need = (size_t)row * (size_t)h;
    if (g_br.w != w || g_br.h != h || g_br.fmt != fmt || !g_br.staging) {
        if (!g_br.staging || need > g_br.cap) {
            uint8_t *n = realloc(g_br.staging, need);
            if (!n) goto out;
            g_br.staging = n, g_br.cap = need;
        }
        g_br.w = w, g_br.h = h, g_br.pitch = row, g_br.bpp = bpp, g_br.fmt = fmt, g_br.full = 1;
        memset(g_br.staging, 0, need);
    }
    int y0 = -1, y1 = -1;
    for (int y = 0; y < h; y++) {
        uint8_t *d = g_br.staging + (size_t)y * (size_t)row;
        const uint8_t *s = px + (size_t)y * (size_t)pitch;
        if (!memcmp(d, s, (size_t)row)) continue;
        memcpy(d, s, (size_t)row);
        if (y0 < 0) y0 = y;
        y1 = y + 1;
    }
    if (y0 >= 0 || g_br.full) {
        g_br.dirty_y0 = g_br.dirty_y0 < 0 || (y0 >= 0 && y0 < g_br.dirty_y0) ? y0 : g_br.dirty_y0;
        g_br.dirty_y1 = y1 > g_br.dirty_y1 ? y1 : g_br.dirty_y1;
        g_br.seq++;
    }
    if (fmt == SC3K_FMT_INDEX8 && pe) {
        uint32_t pal[256];
        for (int i = 0; i < 256; i++) {
            uint32_t e = pe[i];
            pal[i] = 0xFF000000u | (e & 0xFFu) << 16 | (e & 0xFF00u) | (e >> 16 & 0xFFu);
        }
        if (memcmp(pal, g_br.pal, sizeof pal) != 0) memcpy(g_br.pal, pal, sizeof pal), g_br.pal_dirty = 1;
    }
    if (g_br.pending_nglyphs != g_br.nglyphs ||
        (g_br.pending_nglyphs &&
         memcmp(g_br.pending_glyphs, g_br.glyphs, (size_t)g_br.pending_nglyphs * sizeof *g_br.glyphs) != 0)) {
        if (g_br.pending_nglyphs)
            memcpy(g_br.glyphs, g_br.pending_glyphs, (size_t)g_br.pending_nglyphs * sizeof *g_br.glyphs);
        g_br.nglyphs = g_br.pending_nglyphs;
        g_br.glyph_gen++;
        g_br.repaint = 1;
    }
    if (y0 >= 0 || g_br.full || g_br.pal_dirty)
        publish(need);
    else if (g_br.repaint)
        pthread_cond_signal(&g_br.cv);
    g_br.snap_ms += (double)(now_ns() - t0) / 1e6;
out:
    pthread_mutex_unlock(&g_br.mx);
}

static void primary_changed(void) {
    pace();
    snapshot();
}

void sc3k_ddraw_bridge_register(void) {
    hle_dd_primary_hook = primary_changed;
}

static void wait_not_busy(void) {
    while (g_br.busy)
        pthread_cond_wait(&g_br.idle_cv, &g_br.mx);
}

void sc3k_ddraw_bridge_set_presenter(sc3k_metal_presenter_t *p) {
    pthread_mutex_lock(&g_br.mx);
    wait_not_busy();
    g_br.pres = p;
    g_br.full = 1;
    g_br.repaint = g_br.has_rd || g_br.fresh;
    g_br.shown_glyph_gen = g_br.glyph_gen - 1;
    for (int i = 0; i < g_br.nfonts; i++)
        g_br.fonts[i].sent = 0;
    g_br.fonts_pending = g_br.nfonts > 0;
    pthread_cond_signal(&g_br.cv);
    pthread_mutex_unlock(&g_br.mx);
}

static void dump_frame(sc3k_metal_presenter_t *p, uint64_t idx) {
    const sc3k_config_t *cfg = sc3k_config_global();
    if (!cfg->dump_frames[0] || !sc3k_config_should_dump_frame(cfg, idx)) return;
    const char *dir = cfg->dump_dir[0] ? cfg->dump_dir : ".";
    const char *presented = getenv("SC3K_DUMP_PRESENTED");
    int dump_presented = presented && strcmp(presented, "1") == 0;
    char path[512];
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/%s%05llu.ppm", dir, dump_presented ? "presented_" : "frame_",
             (unsigned long long)idx);
    if (sc3k_metal_dump_ppm(p, path) != 0) fprintf(stderr, "[ddraw] dump %s failed\n", path);
}

/* Font sheets are few and registered once each, so uploading them under mx costs the guest nothing measurable. */
static void flush_fonts(sc3k_metal_presenter_t *p) {
    for (int i = 0; i < g_br.nfonts; i++) {
        font_t *f = &g_br.fonts[i];
        if (f->sent) continue;
        if (sc3k_metal_register_font_sheet(p, f->id, f->px, f->w, f->h, f->w, f->key, f->aa,
                                           f->has_cells ? f->cells : NULL) != 0)
            fprintf(stderr, "[ddraw] font sheet %u (%dx%d) rejected\n", f->id, f->w, f->h);
        f->sent = 1;
    }
    g_br.fonts_pending = 0;
}

/* One presentation step, shared by the GPU thread and the synchronous tick. Enter and leave with mx held. */
static int present_once(void) {
    sc3k_metal_presenter_t *p = g_br.pres;
    if (!p) return -1;
    if (g_br.world_w > 0 && g_br.world_h > 0) sc3k_metal_set_world_view(p, g_br.world_w, g_br.world_h);
    if (g_br.fonts_pending) flush_fonts(p);
    if (g_br.glyph_gen != g_br.shown_glyph_gen) {
        sc3k_metal_set_glyph_overlay(p, g_br.glyphs, g_br.nglyphs);
        g_br.shown_glyph_gen = g_br.glyph_gen;
        g_br.repaint = 1;
    }
    if (g_br.fresh) {
        int t = g_br.rd;
        g_br.rd = g_br.ready, g_br.ready = t, g_br.fresh = 0, g_br.has_rd = 1;
    } else if (!g_br.repaint || !g_br.has_rd) {
        g_br.repaint = 0;
        return 0;
    }
    const frame_t *f = &g_br.slot[g_br.rd];
    int partial = !g_br.full && g_br.dirty_y0 >= 0 && (g_br.dirty_y0 > 0 || g_br.dirty_y1 < f->h);
    int dy = partial ? g_br.dirty_y0 : 0, dh = partial ? g_br.dirty_y1 - g_br.dirty_y0 : 0;
    int dirty = f->seq == g_br.shown_seq ? -1 : partial;
    double upload_ms = g_br.snap_ms;
    g_br.shown_seq = f->seq;
    g_br.pal_dirty = 0, g_br.full = 0, g_br.dirty_y0 = -1, g_br.dirty_y1 = -1, g_br.snap_ms = 0.0, g_br.repaint = 0;
    g_br.busy = 1;
    pthread_mutex_unlock(&g_br.mx);

    if (f->fmt == SC3K_FMT_INDEX8) sc3k_metal_set_palette(p, f->pal);
    uint64_t t0 = now_ns();
    int rc =
        sc3k_metal_upload_and_present(p, f->px, f->w, f->h, f->pitch, f->fmt, f->seq, 0, dy, partial ? f->w : 0, dh);
    uint64_t t1 = now_ns();

    pthread_mutex_lock(&g_br.mx);
    double frame_ms = g_br.last_shown_ns ? (double)(t1 - g_br.last_shown_ns) / 1e6 : 0.0;
    g_br.last_shown_ns = t1;
    uint64_t idx = g_br.frames++;
    int w = f->w, h = f->h, bpp = f->bpp;
    pthread_mutex_unlock(&g_br.mx);
    if (rc >= 0) {
        if (sc3k_config_global()->perf_hud)
            fprintf(stderr, "[PRESENT] frame=%llu submit_ns=%llu interval_ms=%.3f\n", (unsigned long long)idx,
                    (unsigned long long)t1, frame_ms);
        sc3k_perf_record_frame(frame_ms, upload_ms, (double)(t1 - t0) / 1e6, w, h, bpp, dirty);
        dump_frame(p, idx);
    }
    pthread_mutex_lock(&g_br.mx);
    g_br.busy = 0;
    pthread_cond_broadcast(&g_br.idle_cv);
    return rc < 0 ? -1 : 1;
}

int sc3k_ddraw_bridge_tick(void) {
    pthread_mutex_lock(&g_br.mx);
    int rc = g_br.gpu_running ? 0 : present_once();
    pthread_mutex_unlock(&g_br.mx);
    return rc;
}

static void *gpu_main(void *arg) {
    (void)arg;
    pthread_setname_np("sc3k-gpu");
    pthread_mutex_lock(&g_br.mx);
    while (!g_br.gpu_stop) {
        if (!g_br.pres || !pending_work()) {
            pthread_cond_wait(&g_br.cv, &g_br.mx);
            continue;
        }
        present_once();
    }
    pthread_mutex_unlock(&g_br.mx);
    return NULL;
}

void sc3k_ddraw_bridge_start_gpu_thread(void) {
    pthread_mutex_lock(&g_br.mx);
    if (!g_br.gpu_running) {
        g_br.gpu_stop = 0;
        g_br.gpu_running = pthread_create(&g_br.gpu, NULL, gpu_main, NULL) == 0;
        if (!g_br.gpu_running) fprintf(stderr, "[ddraw] GPU thread failed to start; presenting from the main loop\n");
    }
    pthread_mutex_unlock(&g_br.mx);
}

void sc3k_ddraw_bridge_stop_gpu_thread(void) {
    pthread_mutex_lock(&g_br.mx);
    int running = g_br.gpu_running;
    g_br.gpu_stop = 1;
    pthread_cond_signal(&g_br.cv);
    pthread_mutex_unlock(&g_br.mx);
    if (!running) return;
    pthread_join(g_br.gpu, NULL);
    pthread_mutex_lock(&g_br.mx);
    g_br.gpu_running = 0;
    pthread_mutex_unlock(&g_br.mx);
}

void sc3k_ddraw_bridge_notify_resize(void) {
    pthread_mutex_lock(&g_br.mx);
    g_br.repaint = 1;
    pthread_cond_signal(&g_br.cv);
    pthread_mutex_unlock(&g_br.mx);
}

void sc3k_ddraw_bridge_register_font(uint32_t font_id, const uint8_t *px8, int w, int h, int pitch, uint8_t key_idx,
                                     int is_aa, const sc3k_glyph_cell_t *cells256) {
    if (!px8 || w <= 0 || h <= 0 || w > 4096 || h > 4096 || pitch < w) return;
    uint8_t *copy = malloc((size_t)w * (size_t)h);
    if (!copy) return;
    for (int y = 0; y < h; y++)
        memcpy(copy + (size_t)y * (size_t)w, px8 + (size_t)y * (size_t)pitch, (size_t)w);
    pthread_mutex_lock(&g_br.mx);
    int i = 0;
    while (i < g_br.nfonts && g_br.fonts[i].id != font_id)
        i++;
    if (i == MAX_FONTS) {
        pthread_mutex_unlock(&g_br.mx);
        free(copy);
        fprintf(stderr, "[ddraw] font sheet %u dropped: %d sheets already registered\n", font_id, MAX_FONTS);
        return;
    }
    if (i == g_br.nfonts) g_br.nfonts++;
    free(g_br.fonts[i].px);
    font_t *f = &g_br.fonts[i];
    *f = (font_t){font_id, copy, w, h, key_idx, is_aa != 0, 0, cells256 != NULL, {{0}}};
    if (cells256) memcpy(f->cells, cells256, sizeof f->cells);
    g_br.fonts_pending = 1;
    pthread_cond_signal(&g_br.cv);
    pthread_mutex_unlock(&g_br.mx);
}

void sc3k_ddraw_bridge_set_glyphs(const sc3k_gpu_glyph_t *glyphs, int count) {
    if (!glyphs || count < 0) count = 0;
    if (count > SC3K_MAX_GPU_GLYPHS) count = SC3K_MAX_GPU_GLYPHS;
    pthread_mutex_lock(&g_br.mx);
    if (count != g_br.pending_nglyphs ||
        (count && memcmp(g_br.pending_glyphs, glyphs, (size_t)count * sizeof *glyphs) != 0)) {
        if (count) memcpy(g_br.pending_glyphs, glyphs, (size_t)count * sizeof *glyphs);
        g_br.pending_nglyphs = count;
    }
    pthread_mutex_unlock(&g_br.mx);
}

void sc3k_ddraw_bridge_set_world_view(int width_px, int height_px) {
    if (width_px <= 0 || height_px <= 0 || width_px > 16384 || height_px > 16384) return;
    pthread_mutex_lock(&g_br.mx);
    if (g_br.world_w != width_px || g_br.world_h != height_px) {
        g_br.world_w = width_px, g_br.world_h = height_px;
        g_br.repaint = 1;
        pthread_cond_signal(&g_br.cv);
    }
    pthread_mutex_unlock(&g_br.mx);
}

void sc3k_ddraw_bridge_set_fps_cap(int cap) {
    atomic_store(&g_fps_cap, cap < 0 ? 0 : cap);
}

static double ema(double prev, double v, uint64_t n) {
    return n <= 1 ? v : prev + (v - prev) * 0.1;
}

void sc3k_perf_record_frame(double frame_ms, double upload_ms, double present_ms, int w, int h, int bpp, int dirty) {
    pthread_mutex_lock(&g_perf.mx);
    sc3k_perf_stats_t *s = &g_perf.s;
    uint64_t n = ++s->frames;
    if (frame_ms > 0.0) s->ema_frame_ms = s->ema_frame_ms > 0.0 ? ema(s->ema_frame_ms, frame_ms, n) : frame_ms;
    s->ema_upload_ms = ema(s->ema_upload_ms, upload_ms, n);
    s->ema_present_ms = ema(s->ema_present_ms, present_ms, n);
    s->fps = s->ema_frame_ms > 0.0 ? 1000.0 / s->ema_frame_ms : 0.0;
    s->dirty_frames += dirty > 0;
    s->skipped_frames += dirty < 0;
    s->width = w, s->height = h, s->bpp = bpp;
    pthread_mutex_unlock(&g_perf.mx);
    if (sc3k_config_global()->perf_hud && n % 60 == 0) {
        char line[192];
        sc3k_perf_format_hud(line, sizeof line);
        fprintf(stderr, "[PERF] %s\n", line);
    }
}

void sc3k_perf_get_stats(sc3k_perf_stats_t *out) {
    if (!out) return;
    pthread_mutex_lock(&g_perf.mx);
    *out = g_perf.s;
    pthread_mutex_unlock(&g_perf.mx);
}

void sc3k_perf_format_hud(char *buf, uint32_t cap) {
    if (!buf || !cap) return;
    sc3k_perf_stats_t s;
    sc3k_perf_get_stats(&s);
    snprintf(buf, cap,
             "%.1f fps | frame %.2f ms | upload %.2f ms | present %.2f ms | %dx%d@%d | %llu frames (%llu dirty, %llu "
             "skipped)",
             s.fps, s.ema_frame_ms, s.ema_upload_ms, s.ema_present_ms, s.width, s.height, s.bpp,
             (unsigned long long)s.frames, (unsigned long long)s.dirty_frames, (unsigned long long)s.skipped_frames);
}
