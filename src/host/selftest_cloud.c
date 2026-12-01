/* selftest_cloud: the real sc3k_cloud service (worker thread, FSEvents, core) over two temp directories reached
 * through SC3K_CLOUD_DIR. No window, no game; every wait is bounded. */
#include "sc3k_cloud.h"
#include "sc3k_cloud_sync.h"
#include "sc3k_config.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static int g_pass, g_fail;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        if (cond) {                                                                                                    \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                                       \
            fprintf(stderr, __VA_ARGS__);                                                                              \
            fputc('\n', stderr);                                                                                       \
        }                                                                                                              \
    } while (0)

static char g_busy[256];
void sc3k_autosave_open_city(char *out, size_t n) {
    snprintf(out, n, "%s", g_busy);
}

static char g_root[256], g_user[300], g_local[400], g_cloud[300];

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void path_in(char *out, size_t n, const char *dir, const char *leaf) {
    snprintf(out, n, "%s/%s", dir, leaf);
}

/* `age_s` seconds old, so the service's min-age rule does not hold it back. */
static void put(const char *dir, const char *leaf, const char *text, int age_s) {
    char p[800];
    path_in(p, sizeof p, dir, leaf);
    FILE *f = fopen(p, "wb");
    if (!f) {
        fprintf(stderr, "cannot write %s\n", p);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
    const time_t t = time(NULL) - age_s;
    struct timeval tv[2] = {{t, 0}, {t, 0}};
    utimes(p, tv);
}

static int has(const char *dir, const char *leaf, const char *want) {
    char p[800], buf[256] = {0};
    path_in(p, sizeof p, dir, leaf);
    FILE *f = fopen(p, "rb");
    if (!f) return want == NULL;
    const size_t r = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[r] = 0;
    return want && !strcmp(buf, want);
}

/* Polls until the file holds `want` (NULL = absent) or `bound_ms` passes; returns the elapsed ms or -1. */
static long wait_for(const char *dir, const char *leaf, const char *want, unsigned bound_ms) {
    const uint64_t t0 = now_ms();
    while (now_ms() - t0 < bound_ms) {
        if (has(dir, leaf, want)) return (long)(now_ms() - t0);
        usleep(50000);
    }
    return has(dir, leaf, want) ? (long)(now_ms() - t0) : -1;
}

static void sleep_ms(unsigned ms) {
    usleep(ms * 1000u);
}

static void test_mirroring(void) {
    puts("-- mirroring, both ways, event-driven");
    struct stat st;
    for (int i = 0; i < 100 && stat(g_cloud, &st) != 0; i++)
        sleep_ms(50);
    CHECK(stat(g_cloud, &st) == 0 && S_ISDIR(st.st_mode), "the first pass creates the cloud folder");
    long ms;

    put(g_local, "Alpha.sc3", "alpha-1", 60);
    ms = wait_for(g_cloud, "Alpha.sc3", "alpha-1", 10000);
    CHECK(ms >= 0 && ms < 8000, "a city saved locally appears in the cloud folder (%ld ms)", ms);
    put(g_cloud, "Beta.sc3", "beta-1", 60);
    ms = wait_for(g_local, "Beta.sc3", "beta-1", 10000);
    CHECK(ms >= 0 && ms < 8000, "a city from another Mac appears locally (%ld ms)", ms);

    put(g_local, "Fresh.sc3", "fresh-1", 0);
    sleep_ms(1500);
    CHECK(has(g_cloud, "Fresh.sc3", NULL), "a city written moments ago is left alone");
    ms = wait_for(g_cloud, "Fresh.sc3", "fresh-1", 15000);
    CHECK(ms >= 0, "and copied once it has settled, without another file event (%ld ms)", ms);

    put(g_local, "Gamma (auto 1).sc3", "auto", 60);
    sleep_ms(3000);
    CHECK(has(g_cloud, "Gamma (auto 1).sc3", NULL), "autosave slots stay on this Mac");
}

static void test_busy(void) {
    puts("-- the open city is never replaced");
    put(g_local, "Open.sc3", "open-1", 60);
    CHECK(wait_for(g_cloud, "Open.sc3", "open-1", 10000) >= 0, "Open.sc3 reaches the cloud");
    snprintf(g_busy, sizeof g_busy, "Open.sc3");
    sleep_ms(2500);
    put(g_cloud, "Open.sc3", "open-2-from-other-mac", 30);
    sleep_ms(6000);
    CHECK(has(g_local, "Open.sc3", "open-1"), "the city the game has open keeps its bytes");
    g_busy[0] = 0;
    sc3k_cloud_kick();
    long ms = wait_for(g_local, "Open.sc3", "open-2-from-other-mac", 10000);
    CHECK(ms >= 0, "and is updated once the game closes it (%ld ms)", ms);
}

static void test_quiet(void) {
    puts("-- core temp files and autosave slots trigger nothing");
    sleep_ms(3000);
    const unsigned p0 = sc3k_cloud_passes();
    char tmp[64], p[800];
    sc3k_sync_temp_name(tmp, sizeof tmp);
    put(g_local, tmp, "partial", 0);
    put(g_cloud, tmp, "partial", 0);
    path_in(p, sizeof p, g_local, tmp);
    unlink(p);
    put(g_local, "Quiet (auto 2).sc3", "auto", 60);
    sleep_ms(4000);
    CHECK(sc3k_cloud_passes() == p0, "no pass for temp files or autosave slots (%u -> %u)", p0, sc3k_cloud_passes());
    put(g_local, "Loud.sc3", "loud", 60);
    CHECK(wait_for(g_cloud, "Loud.sc3", "loud", 10000) >= 0 && sc3k_cloud_passes() > p0, "a real city does (control)");
    path_in(p, sizeof p, g_cloud, tmp);
    unlink(p);
}

static void test_toggle(void) {
    puts("-- disabling stops mirroring");
    char status[128];
    sc3k_cloud_set_enabled(0);
    sleep_ms(1500);
    sc3k_cloud_status(status, sizeof status);
    CHECK(!strcmp(status, "Sync is off."), "status says so ('%s')", status);
    const unsigned p0 = sc3k_cloud_passes();
    put(g_local, "Delta.sc3", "delta", 60);
    put(g_cloud, "Epsilon.sc3", "eps", 60);
    sc3k_cloud_kick();
    sleep_ms(5000);
    CHECK(has(g_cloud, "Delta.sc3", NULL) && has(g_local, "Epsilon.sc3", NULL) && sc3k_cloud_passes() == p0,
          "nothing is copied while off, not even on a kick");
    sc3k_cloud_set_enabled(1);
    CHECK(wait_for(g_cloud, "Delta.sc3", "delta", 10000) >= 0 && wait_for(g_local, "Epsilon.sc3", "eps", 10000) >= 0,
          "turning it back on catches up both ways");
    sc3k_cloud_status(status, sizeof status);
    CHECK(strstr(status, "Synced") != NULL, "status reports the result ('%s')", status);
}

static void test_stop(void) {
    puts("-- stop is prompt, and the service restarts");
    uint64_t t0 = now_ms();
    sc3k_cloud_stop();
    const uint64_t ms = now_ms() - t0;
    CHECK(ms < 1500, "stop returned in %llu ms", (unsigned long long)ms);
    sc3k_cloud_stop();
    put(g_local, "AfterStop.sc3", "after", 60);
    sleep_ms(3000);
    CHECK(has(g_cloud, "AfterStop.sc3", NULL), "a stopped service mirrors nothing");
    CHECK(sc3k_cloud_start(g_user) == 0, "restart");
    CHECK(wait_for(g_cloud, "AfterStop.sc3", "after", 10000) >= 0, "and catches up");
    t0 = now_ms();
    sc3k_cloud_stop();
    CHECK(now_ms() - t0 < 1500, "second stop is prompt as well");
}

static void test_no_icloud(void) {
    puts("-- no iCloud Drive: nothing is created under Mobile Documents");
    char home[400], lib[500], docs[600], leaf[700], status[128];
    snprintf(home, sizeof home, "%s/home", g_root);
    snprintf(lib, sizeof lib, "%s/Library", home);
    snprintf(docs, sizeof docs, "%s/Mobile Documents/com~apple~CloudDocs", lib);
    mkdir(home, 0755);
    setenv("HOME", home, 1);
    sc3k_config_t *c = sc3k_config_global();
    c->cloud_dir[0] = 0;
    CHECK(sc3k_cloud_start(g_user) == 0, "start without an override");
    sleep_ms(1500);
    sc3k_cloud_status(status, sizeof status);
    CHECK(!strcmp(status, "iCloud Drive is not available on this Mac"), "status: '%s'", status);
    CHECK(access(lib, F_OK) != 0, "~/Library was not created");
    char cmd[900];
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", docs);
    CHECK(system(cmd) == 0, "fake iCloud root");
    sleep_ms(2200);
    sc3k_cloud_kick();
    snprintf(leaf, sizeof leaf, "%s/Te Taone 3000/Cities", docs);
    struct stat st;
    for (int i = 0; i < 100 && stat(leaf, &st) != 0; i++)
        sleep_ms(100);
    CHECK(stat(leaf, &st) == 0, "once the root exists only our two leaf folders are created");
    sc3k_cloud_stop();
}

int main(void) {
    snprintf(g_root, sizeof g_root, "%s/sc3k-cloud.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) return 2;
    snprintf(g_user, sizeof g_user, "%s/user", g_root);
    snprintf(g_local, sizeof g_local, "%s/overlay/SC3K/Cities", g_user);
    snprintf(g_cloud, sizeof g_cloud, "%s/cloud/Te Taone 3000/Cities", g_root);
    char cmd[900];
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", g_local);
    if (system(cmd) != 0) return 2;
    sc3k_config_t *c = sc3k_config_global();
    c->cloud_sync = 1;
    snprintf(c->cloud_dir, sizeof c->cloud_dir, "%s", g_cloud);
    CHECK(sc3k_cloud_start(g_user) == 0, "start");
    test_mirroring();
    test_busy();
    test_quiet();
    test_toggle();
    test_stop();
    test_no_icloud();
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", g_root);
    printf("selftest_cloud: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
