#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "sc3k_config.h"
#include "sc3k_metal.h"
#include "sc3k_runtime.h"
#include "win32hle.h"

/* The guest thread snapshots the primary under the machine lock (in hle_dd_primary_hook); the
 * main thread only ever reads the snapshot, never live guest surfaces. */
static struct {
    pthread_mutex_t mx;
    sc3k_metal_presenter_t *pres;
    uint8_t *staging;
    size_t cap;
    int w, h, pitch, bpp;
    sc3k_pixel_fmt_t fmt;
    uint32_t pal[256];
    int pal_dirty;
    uint32_t seq, shown_seq;
    int dirty_y0, dirty_y1, full;
    uint64_t next_ns, last_shown_ns, frames;
    double snap_ms;
} g_br = {.mx = PTHREAD_MUTEX_INITIALIZER, .dirty_y0 = -1};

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
    int cap = sc3k_config_global()->fps_cap;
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

void sc3k_ddraw_bridge_set_presenter(sc3k_metal_presenter_t *p) {
    pthread_mutex_lock(&g_br.mx);
    g_br.pres = p;
    g_br.full = 1;
    g_br.shown_seq = g_br.seq - 1;
    pthread_mutex_unlock(&g_br.mx);
}

static void dump_frame(sc3k_metal_presenter_t *p, uint64_t idx) {
    const sc3k_config_t *cfg = sc3k_config_global();
    if (!cfg->dump_frames[0] || !sc3k_config_should_dump_frame(cfg, idx)) return;
    const char *dir = cfg->dump_dir[0] ? cfg->dump_dir : ".";
    char path[512];
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/frame_%05llu.ppm", dir, (unsigned long long)idx);
    if (sc3k_metal_dump_ppm(p, path) != 0) fprintf(stderr, "[ddraw] dump %s failed\n", path);
}

int sc3k_ddraw_bridge_tick(void) {
    pthread_mutex_lock(&g_br.mx);
    sc3k_metal_presenter_t *p = g_br.pres;
    if (!p || !g_br.staging || (g_br.seq == g_br.shown_seq && !g_br.pal_dirty)) {
        pthread_mutex_unlock(&g_br.mx);
        return p ? 0 : -1;
    }
    if (g_br.pal_dirty) sc3k_metal_set_palette(p, g_br.pal);
    int partial = !g_br.full && g_br.dirty_y0 >= 0 && (g_br.dirty_y0 > 0 || g_br.dirty_y1 < g_br.h);
    int dy = partial ? g_br.dirty_y0 : 0, dh = partial ? g_br.dirty_y1 - g_br.dirty_y0 : 0;
    int dirty = g_br.seq == g_br.shown_seq ? -1 : partial;
    uint64_t t0 = now_ns();
    int rc = sc3k_metal_upload_and_present(p, g_br.staging, g_br.w, g_br.h, g_br.pitch, g_br.fmt, g_br.seq, 0, dy,
                                           partial ? g_br.w : 0, dh);
    uint64_t t1 = now_ns();
    int w = g_br.w, h = g_br.h, bpp = g_br.bpp;
    double upload_ms = g_br.snap_ms, frame_ms = g_br.last_shown_ns ? (double)(t1 - g_br.last_shown_ns) / 1e6 : 0.0;
    g_br.shown_seq = g_br.seq;
    g_br.pal_dirty = 0, g_br.full = 0, g_br.dirty_y0 = -1, g_br.dirty_y1 = -1, g_br.snap_ms = 0.0;
    g_br.last_shown_ns = t1;
    uint64_t idx = g_br.frames++;
    pthread_mutex_unlock(&g_br.mx);
    if (rc < 0) return -1;
    sc3k_perf_record_frame(frame_ms, upload_ms, (double)(t1 - t0) / 1e6, w, h, bpp, dirty);
    dump_frame(p, idx);
    return 1;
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
