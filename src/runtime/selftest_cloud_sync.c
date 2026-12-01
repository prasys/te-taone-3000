/* selftest_cloud_sync: every decision branch of the city-sync core on two temp directories and a scripted clock. */
#include "sc3k_cloud_sync.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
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

#define T0 1700000000 /* 2023-11-14 22:13:20 UTC */

typedef struct {
    char l[PATH_MAX], c[PATH_MAX], m[PATH_MAX];
} Dirs;

/* Which operation a scripted mutation rides on; it runs once, on that operation's `nth` next call (1-based). */
typedef enum { MUT_NONE, MUT_COPY, MUT_SWAP, MUT_EXCL, MUT_RENAME } MutOp;

typedef struct {
    sc3k_sync_ops base;
    int fail_mode; /* 1 = partial write then error, 2 = partial write reported as success */
    unsigned copies, requests;
    char unavail[PATH_MAX], last_req[PATH_MAX];
    char busy_leaf[256];
    unsigned busy_calls, busy_from; /* is_busy answers yes from its busy_from-th call (0 = from the first) */
    int swap_errno;                 /* nonzero: swap_file fails with it */
    unsigned swap_fail_from;        /* swap_file fails from its Nth call on (0 = never) */
    int excl_errno;                 /* nonzero: rename_excl fails with it */
    unsigned swaps, excls, renames;
    MutOp mut_op;
    unsigned mut_nth;
    char mut_dir[PATH_MAX], mut_name[256], mut_text[64];
    long mut_mtime;
} Harness;

static void mutate(MutOp op, unsigned calls);

static char g_base[PATH_MAX];
static int64_t g_now = T0 + 100000;
static Harness h;

static int64_t h_now(void *ud) {
    (void)ud;
    return g_now;
}
static int h_avail(void *ud, const char *path) {
    (void)ud;
    return !(h.unavail[0] && !strcmp(path, h.unavail));
}
static void h_request(void *ud, const char *path) {
    (void)ud;
    h.requests++;
    snprintf(h.last_req, sizeof h.last_req, "%s", path);
}
static int h_copy(void *ud, const char *src, const char *dst) {
    h.copies++;
    if (!h.fail_mode) {
        const int rc = h.base.copy_file(ud, src, dst);
        mutate(MUT_COPY, h.copies);
        return rc;
    }
    FILE *in = fopen(src, "rb"), *out = fopen(dst, "wb");
    char buf[4096];
    const size_t n = in ? fread(buf, 1, sizeof buf, in) : 0;
    if (out) fwrite(buf, 1, n / 2, out);
    if (in) fclose(in);
    if (out) fclose(out);
    return h.fail_mode == 1 ? -1 : 0;
}

static void put(const char *dir, const char *name, const char *content, long mtime);

static void mutate(MutOp op, unsigned calls) {
    if (h.mut_op != op || calls != h.mut_nth) return;
    h.mut_op = MUT_NONE;
    put(h.mut_dir, h.mut_name, h.mut_text, h.mut_mtime);
}
static int h_busy(void *ud, const char *leaf) {
    (void)ud;
    return ++h.busy_calls >= h.busy_from && h.busy_leaf[0] && !strcasecmp(leaf, h.busy_leaf);
}
static int h_swap(void *ud, const char *a, const char *b) {
    mutate(MUT_SWAP, ++h.swaps);
    if (h.swap_errno) return errno = h.swap_errno, -1;
    if (h.swap_fail_from && h.swaps >= h.swap_fail_from) return errno = EIO, -1;
    return h.base.swap_file(ud, a, b);
}
static int h_excl(void *ud, const char *from, const char *to) {
    mutate(MUT_EXCL, ++h.excls);
    if (h.excl_errno) return errno = h.excl_errno, -1;
    return h.base.rename_excl(ud, from, to);
}
static int h_rename(void *ud, const char *from, const char *to) {
    mutate(MUT_RENAME, ++h.renames);
    return h.base.rename_file(ud, from, to);
}

static void put(const char *dir, const char *name, const char *content, long mtime) {
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    if (f) {
        fputs(content, f);
        fclose(f);
    }
    const struct timeval tv[2] = {{mtime, 0}, {mtime, 0}};
    utimes(p, tv);
}

static int get(const char *dir, const char *name, char *out, size_t n) {
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    const size_t r = fread(out, 1, n - 1, f);
    out[r] = 0;
    fclose(f);
    return 0;
}

static int has(const char *dir, const char *name, const char *want) {
    char b[256];
    return get(dir, name, b, sizeof b) == 0 && !strcmp(b, want);
}

static long mtime_of(const char *dir, const char *name) {
    char p[PATH_MAX];
    struct stat st;
    snprintf(p, sizeof p, "%s/%s", dir, name);
    return stat(p, &st) ? -1 : (long)st.st_mtime;
}

static int count(const char *dir) {
    DIR *d = opendir(dir);
    int n = 0;
    for (struct dirent *e; d && (e = readdir(d));)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) n++;
    if (d) closedir(d);
    return n;
}

static void fresh(Dirs *d) {
    static int n;
    char t[PATH_MAX];
    snprintf(t, sizeof t, "%s/t%d", g_base, ++n);
    mkdir(t, 0755);
    snprintf(d->l, sizeof d->l, "%s/local", t);
    snprintf(d->c, sizeof d->c, "%s/cloud", t);
    snprintf(d->m, sizeof d->m, "%s/manifest.txt", t);
    mkdir(d->l, 0755);
    mkdir(d->c, 0755);
    g_now = T0 + 100000;
    memset(&h.fail_mode, 0, sizeof h - offsetof(Harness, fail_mode));
}

static sc3k_sync_result run(const Dirs *d, const char *busy, unsigned min_age) {
    sc3k_sync_cfg cfg = {.local_dir = d->l, .cloud_dir = d->c, .manifest_path = d->m, .min_age_s = min_age};
    snprintf(h.busy_leaf, sizeof h.busy_leaf, "%s", busy ? busy : "");
    h.busy_calls = 0;
    sc3k_sync_ops_default(&cfg.ops);
    cfg.ops.is_busy = h_busy;
    cfg.ops.swap_file = h_swap;
    cfg.ops.rename_excl = h_excl;
    cfg.ops.rename_file = h_rename;
    cfg.ops.now = h_now;
    cfg.ops.is_available = h_avail;
    cfg.ops.request_download = h_request;
    cfg.ops.copy_file = h_copy;
    sc3k_sync_result r;
    const int rc = sc3k_sync_run(&cfg, &r);
    CHECK(rc == 0, "run failed: %s", r.status);
    return r;
}

static void names(void) {
    puts("-- names");
    CHECK(sc3k_sync_is_city_name("Berlin.sc3") && sc3k_sync_is_city_name("BERLIN.SC3"), "plain names");
    CHECK(sc3k_sync_is_city_name("A (older copy 20231114-221320).sc3"), "older copy is a city");
    CHECK(!sc3k_sync_is_city_name("A (auto 3).sc3") && !sc3k_sync_is_city_name("A (AUTO 12).SC3"), "autosave slot");
    CHECK(!sc3k_sync_is_city_name("A (auto).tmp.sc3"), "autosave temp");
    CHECK(sc3k_sync_is_city_name("A (auto x).sc3"), "auto edge cases");
    CHECK(!sc3k_sync_is_city_name(".hidden.sc3") && !sc3k_sync_is_city_name(".sc3") && !sc3k_sync_is_city_name("x.txt"),
          "hidden / wrong ext");
    char t[64];
    CHECK(sc3k_sync_temp_name(t, sizeof t) == 0 && sc3k_sync_is_temp_name(t) && !sc3k_sync_is_city_name(t),
          "temp name");
    CHECK(sc3k_sync_temp_name(t, 8) != 0, "temp truncation");
}

static void basics(void) {
    puts("-- basics, idempotence, branches");
    Dirs d;
    fresh(&d);
    put(d.l, "Rome.sc3", "local-v1", T0);
    put(d.c, "Paris.sc3", "cloud-v1", T0);
    sc3k_sync_result r = run(&d, NULL, 10);
    CHECK(r.uploaded == 1 && r.downloaded == 1 && r.synced == 2 && r.errors == 0, "first pass");
    CHECK(has(d.c, "Rome.sc3", "local-v1") && has(d.l, "Paris.sc3", "cloud-v1"), "copied content");
    CHECK(mtime_of(d.c, "Rome.sc3") == T0 && mtime_of(d.l, "Paris.sc3") == T0, "mtime preserved");
    CHECK(!strcmp(r.status, "Synced 2 cities (1 uploaded, 1 downloaded)"), "status: %s", r.status);
    CHECK(count(d.l) == 2 && count(d.c) == 2, "no temps left");
    const unsigned c1 = h.copies;
    r = run(&d, NULL, 10);
    CHECK(h.copies == c1 && r.uploaded == 0 && r.synced == 2 && !strcmp(r.status, "Synced 2 cities"), "idempotent: %s",
          r.status);

    put(d.l, "Rome.sc3", "local-v2", T0 + 100);
    r = run(&d, NULL, 10);
    CHECK(r.uploaded == 1 && has(d.c, "Rome.sc3", "local-v2") && !strcmp(r.status, "Synced 2 cities (1 uploaded)"),
          "upload branch: %s", r.status);
    put(d.c, "Paris.sc3", "cloud-v2", T0 + 100);
    r = run(&d, NULL, 10);
    CHECK(r.downloaded == 1 && has(d.l, "Paris.sc3", "cloud-v2"), "download branch");

    put(d.l, "Rome.sc3", "L-rome", T0 + 500);
    put(d.c, "Rome.sc3", "C-rome", T0 + 300);
    r = run(&d, NULL, 10);
    CHECK(r.conflicts == 1 && r.errors == 0, "conflict local newer");
    CHECK(has(d.l, "Rome.sc3", "L-rome") && has(d.c, "Rome.sc3", "L-rome"), "local winner on both sides");
    CHECK(has(d.l, "Rome (older copy 20231114-221820).sc3", "C-rome") &&
              has(d.c, "Rome (older copy 20231114-221820).sc3", "C-rome"),
          "older copy named from its own mtime on both sides");
    CHECK(mtime_of(d.c, "Rome (older copy 20231114-221820).sc3") == T0 + 300, "older copy keeps mtime");
    CHECK(!strcmp(r.status, "Synced 3 cities (1 conflicts)") || r.synced == 2, "status: %s", r.status);
    r = run(&d, NULL, 10);
    CHECK(r.conflicts == 0 && r.synced == 3 && !strcmp(r.status, "Synced 3 cities"), "settled: %s", r.status);

    put(d.l, "Paris.sc3", "L-paris", T0 + 700);
    put(d.c, "Paris.sc3", "C-paris", T0 + 900);
    r = run(&d, NULL, 10);
    CHECK(r.conflicts == 1 && has(d.l, "Paris.sc3", "C-paris") && has(d.c, "Paris.sc3", "C-paris"), "cloud newer wins");
    CHECK(has(d.l, "Paris (older copy 20231114-222500).sc3", "L-paris") &&
              has(d.c, "Paris (older copy 20231114-222500).sc3", "L-paris"),
          "local copy preserved");

    put(d.l, "Oslo.sc3", "same", T0);
    put(d.c, "Oslo.sc3", "same", T0 + 5);
    r = run(&d, NULL, 10);
    const unsigned c2 = h.copies;
    CHECK(r.conflicts == 0 && r.errors == 0, "same content, different mtime: no conflict");
    put(d.l, "Oslo.sc3", "L-oslo", T0 + 1000);
    put(d.c, "Oslo.sc3", "C-oslo", T0 + 1000);
    r = run(&d, NULL, 10);
    CHECK(h.copies > c2 && r.conflicts == 1 && has(d.c, "Oslo.sc3", "L-oslo"), "equal mtimes: local wins");
    CHECK(has(d.l, "Oslo (older copy 20231114-223000).sc3", "C-oslo"), "equal mtime older copy");

    put(d.l, "Bern.sc3", "b", T0);
    run(&d, NULL, 10);
    put(d.l, "Bern.sc3", "L", T0 + 2000);
    put(d.c, "Bern.sc3", "C", T0 + 1990);
    put(d.l, "Bern (older copy 20231114-224630).sc3", "other", T0);
    r = run(&d, NULL, 10);
    CHECK(has(d.l, "Bern (older copy 20231114-224630).sc3", "other"), "colliding name untouched");
    CHECK(has(d.l, "Bern (older copy 20231114-224630) 2.sc3", "C") &&
              has(d.c, "Bern (older copy 20231114-224630) 2.sc3", "C"),
          "collision suffix on both sides");

    Dirs e;
    fresh(&e);
    put(e.l, "Nice.sc3", "one", T0);
    put(e.c, "Nice.sc3", "two", T0 + 50);
    r = run(&e, NULL, 10);
    CHECK(r.conflicts == 1 && has(e.l, "Nice.sc3", "two") && has(e.l, "Nice (older copy 20231114-221320).sc3", "one"),
          "no manifest entry and differing content is a conflict");
}

static void busy(void) {
    puts("-- busy leaf");
    Dirs d;
    fresh(&d);
    put(d.l, "Rome.sc3", "v1", T0);
    put(d.l, "Oslo.sc3", "v1", T0);
    run(&d, NULL, 10);
    put(d.c, "Rome.sc3", "cloud-v2", T0 + 100);
    sc3k_sync_result r = run(&d, "rome.SC3", 10);
    CHECK(r.deferred_busy == 1 && r.downloaded == 0 && has(d.l, "Rome.sc3", "v1"), "download deferred");
    CHECK(!strcmp(r.status, "Open city will sync when you close it"), "status: %s", r.status);
    put(d.l, "Oslo.sc3", "local-v2", T0 + 100);
    put(d.c, "Oslo.sc3", "cloud-v2", T0 + 200);
    r = run(&d, "OSLO.sc3", 10);
    CHECK(r.deferred_busy == 1 && r.conflicts == 0 && r.downloaded == 1 && has(d.l, "Oslo.sc3", "local-v2") &&
              has(d.c, "Oslo.sc3", "cloud-v2") && count(d.l) == 2 && count(d.c) == 2,
          "conflict deferred, nothing written");
    r = run(&d, NULL, 10);
    CHECK(r.conflicts == 1 && has(d.l, "Rome.sc3", "cloud-v2") && has(d.l, "Oslo.sc3", "cloud-v2"),
          "resolved once closed");

    Dirs e;
    fresh(&e);
    put(e.l, "Bern.sc3", "v1", T0);
    run(&e, NULL, 10);
    put(e.l, "Bern.sc3", "v2", T0 + 100);
    r = run(&e, "Bern.sc3", 10);
    CHECK(r.uploaded == 1 && r.deferred_busy == 0 && has(e.c, "Bern.sc3", "v2"), "busy leaf still uploads");
    put(e.c, "Kiel.sc3", "k", T0);
    r = run(&e, "kiel.sc3", 10);
    CHECK(r.deferred_busy == 1 && count(e.l) == 1, "busy leaf missing locally is not created");
}

static void ignored_and_case(void) {
    puts("-- ignored names, case pairing");
    Dirs d;
    fresh(&d);
    put(d.l, "A (auto 1).sc3", "x", T0);
    put(d.l, "A (auto).tmp.sc3", "x", T0);
    put(d.l, ".hidden.sc3", "x", T0);
    put(d.l, "notes.txt", "x", T0);
    put(d.l, ".sc3k-sync-0123456789abcdef.tmp", "x", g_now);
    put(d.c, ".A.sc3.icloud", "x", T0);
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/dir.sc3", d.l);
    mkdir(p, 0755);
    sc3k_sync_result r = run(&d, NULL, 0);
    CHECK(count(d.c) == 1 && r.synced == 0 && !strcmp(r.status, "No cities to sync"), "nothing copied: %s", r.status);

    Dirs e;
    fresh(&e);
    put(e.l, "Berlin.SC3", "same", T0);
    put(e.c, "berlin.sc3", "same", T0);
    const unsigned c = h.copies;
    r = run(&e, NULL, 10);
    CHECK(h.copies == c && r.synced == 1 && count(e.l) == 1 && count(e.c) == 1, "paired case-insensitively");
    put(e.c, "berlin.sc3", "newer", T0 + 50);
    r = run(&e, NULL, 10);
    CHECK(r.downloaded == 1 && has(e.l, "Berlin.SC3", "newer") && count(e.l) == 1, "download keeps local spelling");
}

static void stability_and_availability(void) {
    puts("-- min age, not downloaded");
    Dirs d;
    fresh(&d);
    put(d.l, "New.sc3", "x", g_now - 5);
    put(d.c, "Fresh.sc3", "y", g_now - 5);
    sc3k_sync_result r = run(&d, NULL, 30);
    CHECK(r.pending == 2 && r.synced == 0 && count(d.c) == 1 && count(d.l) == 1, "young files skipped");
    CHECK(!strcmp(r.status, "Waiting for 2 cities to finish saving"), "status: %s", r.status);
    g_now += 40;
    r = run(&d, NULL, 30);
    CHECK(r.pending == 0 && r.uploaded == 1 && r.downloaded == 1, "copied once old enough");

    Dirs e;
    fresh(&e);
    put(e.l, "Rome.sc3", "local", T0);
    put(e.c, "Rome.sc3", "cloud", T0);
    put(e.c, "Paris.sc3", "p", T0);
    snprintf(h.unavail, sizeof h.unavail, "%s/Paris.sc3", e.c);
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/Paris.sc3", e.c);
    chmod(p, 0);
    r = run(&e, NULL, 10);
    CHECK(h.requests == 1 && !strcmp(h.last_req, p), "download requested");
    CHECK(r.pending == 1 && r.awaiting_download == 1 && r.errors == 0 && !has(e.l, "Paris.sc3", ""),
          "skipped, never opened");
    CHECK(!strcmp(r.status, "Waiting for iCloud to download 1 city"), "status: %s", r.status);
    chmod(p, 0644);
    h.unavail[0] = 0;
    r = run(&e, NULL, 10);
    CHECK(r.downloaded == 1 && has(e.l, "Paris.sc3", "p"), "downloaded once available");
}

static void failures(void) {
    puts("-- failed copies");
    Dirs d;
    fresh(&d);
    put(d.l, "Rome.sc3", "old-content", T0);
    run(&d, NULL, 10);
    put(d.l, "Rome.sc3", "new-content-longer", T0 + 100);
    for (int mode = 1; mode <= 2; mode++) {
        h.fail_mode = mode;
        sc3k_sync_result r = run(&d, NULL, 10);
        CHECK(r.errors == 1 && r.uploaded == 0 && has(d.c, "Rome.sc3", "old-content") && count(d.c) == 1,
              "mode %d leaves destination untouched, no temp", mode);
        CHECK(!strcmp(r.status, "Couldn't sync 1 city"), "status: %s", r.status);
    }
    put(d.l, "New.sc3", "fresh", T0);
    h.fail_mode = 1;
    run(&d, NULL, 10);
    CHECK(count(d.c) == 1, "failed new copy leaves nothing");
    h.fail_mode = 0;
    sc3k_sync_result r = run(&d, NULL, 10);
    CHECK(r.errors == 0 && r.uploaded == 2 && has(d.c, "Rome.sc3", "new-content-longer"), "recovers next pass");
}

static void write_bytes(const char *p, size_t n, int fill) {
    FILE *f = fopen(p, "wb");
    for (size_t i = 0; f && i < n; i++)
        fputc(fill >= 0 ? fill : (int)((i * 2654435761u) >> 13), f);
    if (f) fclose(f);
}

static void manifests(void) {
    puts("-- manifests");
    const char *kinds[] = {"garbage", "truncated", "junk5m", "header-only-longline", "empty", "missing"};
    for (int k = 0; k < 6; k++) {
        Dirs d;
        fresh(&d);
        put(d.l, "Rome.sc3", "v1", T0);
        run(&d, NULL, 10);
        FILE *f;
        switch (k) {
        case 0:
            write_bytes(d.m, 100000, -1);
            break;
        case 1:
            truncate(d.m, 40);
            break;
        case 2:
            write_bytes(d.m, 5u << 20, 'a');
            break;
        case 3:
            f = fopen(d.m, "wb");
            fputs("sc3k-sync-manifest 1\n", f);
            for (int i = 0; i < 200000; i++)
                fputc('9', f);
            fclose(f);
            break;
        case 4:
            write_bytes(d.m, 0, 0);
            break;
        default:
            unlink(d.m);
        }
        put(d.l, "Rome.sc3", "v2-local", T0 + 100);
        put(d.c, "Rome.sc3", "v2-cloud", T0 + 50);
        sc3k_sync_result r = run(&d, NULL, 10);
        CHECK(r.errors == 0 && r.conflicts == 1, "%s: treated as empty, conflict kept (errors=%u)", kinds[k], r.errors);
        CHECK(has(d.c, "Rome.sc3", "v2-local") && has(d.c, "Rome (older copy 20231114-221410).sc3", "v2-cloud") &&
                  has(d.l, "Rome (older copy 20231114-221410).sc3", "v2-cloud"),
              "%s: no data lost", kinds[k]);
        const unsigned c = h.copies;
        r = run(&d, NULL, 10);
        CHECK(h.copies == c && r.errors == 0, "%s: rewritten manifest is valid", kinds[k]);
    }
}

static void stale_temps(void) {
    puts("-- stale temps");
    Dirs d;
    fresh(&d);
    put(d.l, ".sc3k-sync-aaaaaaaaaaaaaaaa.tmp", "x", g_now - 7200);
    put(d.c, ".sc3k-sync-bbbbbbbbbbbbbbbb.tmp", "x", g_now - 7200);
    put(d.c, ".sc3k-sync-cccccccccccccccc.tmp", "x", g_now - 10);
    run(&d, NULL, 10);
    CHECK(count(d.l) == 0 && count(d.c) == 1 && mtime_of(d.c, ".sc3k-sync-cccccccccccccccc.tmp") == g_now - 10,
          "old temps removed, in-flight temp kept");
}

static void limits(void) {
    puts("-- cap, bad config");
    Dirs d;
    fresh(&d);
    char name[64];
    for (int i = 0; i < SC3K_SYNC_MAX_CITIES + 4; i++) {
        snprintf(name, sizeof name, "c%05d.sc3", i);
        put(d.l, name, "x", T0);
    }
    sc3k_sync_result r = run(&d, NULL, 10);
    CHECK(r.capped && r.uploaded == SC3K_SYNC_MAX_CITIES && strstr(r.status, "(first 4096 only)"), "capped: %s",
          r.status);

    sc3k_sync_cfg cfg = {.local_dir = d.l, .cloud_dir = "/nonexistent/sc3k", .manifest_path = d.m};
    sc3k_sync_ops_default(&cfg.ops);
    CHECK(sc3k_sync_run(&cfg, &r) == -1 && !strcmp(r.status, "Sync folder unavailable"), "missing cloud dir");
    cfg.ops.copy_file = NULL;
    CHECK(sc3k_sync_run(&cfg, &r) == -1, "incomplete ops");
}

static void slurp(const char *p, char *out, size_t n) {
    FILE *f = fopen(p, "rb");
    size_t r = f ? fread(out, 1, n - 1, f) : 0;
    out[r] = 0;
    if (f) fclose(f);
}

static void mutation(MutOp op, unsigned nth, const char *dir, const char *name, const char *text, long mtime) {
    const unsigned seen[] = {0, h.copies, h.swaps, h.excls, h.renames};
    h.mut_op = op, h.mut_nth = seen[op] + nth, h.mut_mtime = mtime;
    snprintf(h.mut_dir, sizeof h.mut_dir, "%s", dir);
    snprintf(h.mut_name, sizeof h.mut_name, "%s", name);
    snprintf(h.mut_text, sizeof h.mut_text, "%s", text);
}

/* Rome is synced as "v1" on both sides, then `side` gets a newer "v2" that the next pass wants to copy across. */
static void synced_rome(Dirs *d, int cloud_is_newer) {
    fresh(d);
    put(d->l, "Rome.sc3", "v1", T0);
    run(d, NULL, 10);
    put(cloud_is_newer ? d->c : d->l, "Rome.sc3", "v2-newer-and-longer", T0 + 100);
}

static void races(void) {
    puts("-- files that change between the scan and the replace");
    Dirs d;
    char m0[4096], m1[4096];
    sc3k_sync_result r;

    /* 1. download: the game saves locally after the scan, before the rename */
    for (int when = 0; when < 2; when++) {
        synced_rome(&d, 1);
        slurp(d.m, m0, sizeof m0);
        mutation(when ? MUT_SWAP : MUT_COPY, 1, d.l, "Rome.sc3", "L-fresh-save", T0 + 50);
        r = run(&d, NULL, 10);
        slurp(d.m, m1, sizeof m1);
        if (!when) {
            CHECK(r.pending == 1 && r.downloaded == 0 && r.errors == 0 && has(d.l, "Rome.sc3", "L-fresh-save"),
                  "download: re-verify keeps the fresh local save, leaf pending");
            CHECK(!strcmp(m0, m1) && count(d.l) == 1 && count(d.c) == 1, "manifest untouched, no temps");
            r = run(&d, NULL, 10);
            CHECK(r.conflicts == 1 && has(d.l, "Rome.sc3", "v2-newer-and-longer") &&
                      has(d.l, "Rome (older copy 20231114-221410).sc3", "L-fresh-save") &&
                      has(d.c, "Rome (older copy 20231114-221410).sc3", "L-fresh-save"),
                  "next pass resolves it as a conflict and keeps both");
        } else {
            CHECK(r.downloaded == 1 && r.conflicts == 1 && has(d.l, "Rome.sc3", "v2-newer-and-longer") &&
                      has(d.l, "Rome (older copy 20231114-221410).sc3", "L-fresh-save"),
                  "download: a save landing after the check is swapped out and preserved, not deleted");
            CHECK(count(d.l) == 2, "no temp left behind");
            r = run(&d, NULL, 10);
            CHECK(r.errors == 0 && has(d.c, "Rome (older copy 20231114-221410).sc3", "L-fresh-save"),
                  "and the preserved copy is itself mirrored");
        }
    }

    /* 2. upload: another Mac's version arrives in the cloud folder after the scan */
    for (int when = 0; when < 2; when++) {
        synced_rome(&d, 0);
        slurp(d.m, m0, sizeof m0);
        mutation(when ? MUT_SWAP : MUT_COPY, 1, d.c, "Rome.sc3", "C-arrived", T0 + 50);
        r = run(&d, NULL, 10);
        slurp(d.m, m1, sizeof m1);
        if (!when) {
            CHECK(r.pending == 1 && r.uploaded == 0 && has(d.c, "Rome.sc3", "C-arrived") &&
                      has(d.l, "Rome.sc3", "v2-newer-and-longer") && !strcmp(m0, m1) && count(d.c) == 1,
                  "upload: the other Mac's version is not replaced, manifest untouched");
            r = run(&d, NULL, 10);
            CHECK(r.conflicts == 1 && has(d.c, "Rome.sc3", "v2-newer-and-longer") &&
                      has(d.c, "Rome (older copy 20231114-221410).sc3", "C-arrived"),
                  "next pass keeps both");
        } else {
            CHECK(r.uploaded == 1 && r.conflicts == 1 && has(d.c, "Rome.sc3", "v2-newer-and-longer") &&
                      has(d.c, "Rome (older copy 20231114-221410).sc3", "C-arrived") && count(d.c) == 2,
                  "upload: a version landing after the check is swapped out and preserved");
        }
    }

    /* 3. create-only: the destination appears where none was expected */
    fresh(&d);
    put(d.l, "New.sc3", "mine", T0);
    mutation(MUT_EXCL, 1, d.c, "New.sc3", "theirs", T0);
    r = run(&d, NULL, 10);
    CHECK(r.pending == 1 && r.uploaded == 0 && has(d.c, "New.sc3", "theirs") && count(d.c) == 1,
          "a destination that appears is never overwritten, no temp");
    r = run(&d, NULL, 10);
    CHECK(r.conflicts == 1 && has(d.c, "New.sc3", "mine") && has(d.l, "New (older copy 20231114-221320).sc3", "theirs"),
          "next pass keeps both");
    fresh(&d);
    put(d.c, "Kiel.sc3", "k", T0);
    mutation(MUT_EXCL, 1, d.l, "Kiel.sc3", "saved-meanwhile", T0 + 5);
    r = run(&d, NULL, 10);
    CHECK(r.pending == 1 && has(d.l, "Kiel.sc3", "saved-meanwhile"), "same for a download into a new local name");

    /* 4. the city is opened after planning */
    synced_rome(&d, 1);
    h.busy_from = 2;
    r = run(&d, "Rome.sc3", 10);
    CHECK(r.deferred_busy == 1 && r.downloaded == 0 && has(d.l, "Rome.sc3", "v1") && count(d.l) == 1,
          "opened between plan and write: local file untouched, deferred");
    h.busy_from = 3;
    r = run(&d, "Rome.sc3", 10);
    CHECK(r.deferred_busy == 1 && r.downloaded == 0 && has(d.l, "Rome.sc3", "v1") && count(d.l) == 1 && h.swaps == 2 &&
              r.errors == 0,
          "opened after the swap: swapped straight back");
    h.busy_from = 0;
    r = run(&d, NULL, 10);
    CHECK(r.downloaded == 1 && has(d.l, "Rome.sc3", "v2-newer-and-longer"), "and it syncs once closed");

    /* 5. swap unsupported: the re-verify plus a plain rename */
    synced_rome(&d, 1);
    h.swap_errno = ENOTSUP;
    r = run(&d, NULL, 10);
    CHECK(r.downloaded == 1 && r.errors == 0 && h.renames == 1 && has(d.l, "Rome.sc3", "v2-newer-and-longer") &&
              count(d.l) == 1,
          "ENOTSUP: falls back to rename");
    synced_rome(&d, 1);
    h.renames = 0;
    mutation(MUT_COPY, 1, d.l, "Rome.sc3", "L-fresh-save", T0 + 50);
    r = run(&d, NULL, 10);
    CHECK(r.pending == 1 && h.renames == 0 && has(d.l, "Rome.sc3", "L-fresh-save"),
          "ENOTSUP: a change before the fallback is still caught");
    h.swap_errno = 0;

    /* 6. conflict path, a file changing at each step */
    for (unsigned nth = 1; nth <= 3; nth++) {
        fresh(&d);
        put(d.l, "Rome.sc3", "L-rome", T0 + 500);
        put(d.c, "Rome.sc3", "C-rome", T0 + 300);
        /* copies: 1 older copy local, 2 older copy cloud, 3 the winner onto the loser's side */
        mutation(MUT_COPY, nth, nth == 3 ? d.l : d.c, "Rome.sc3", nth == 3 ? "L-changed" : "C-changed", T0 + 600);
        r = run(&d, NULL, 10);
        char l[64], c[64];
        get(d.l, "Rome.sc3", l, sizeof l), get(d.c, "Rome.sc3", c, sizeof c);
        CHECK(r.conflicts == 0 && r.pending == 1 && r.errors == 0, "conflict, change at copy %u: left pending", nth);
        CHECK(!strcmp(c, nth == 3 ? "C-rome" : "C-changed") && !strcmp(l, nth == 3 ? "L-changed" : "L-rome"),
              "conflict, change at copy %u: neither side replaced (%s / %s)", nth, l, c);
        r = run(&d, NULL, 10);
        CHECK(r.errors == 0 && r.pending == 0, "conflict, change at copy %u: settles next pass", nth);
        char all[4096] = "";
        DIR *dir = opendir(d.l);
        for (struct dirent *e; dir && (e = readdir(dir));) {
            char t[64];
            if (e->d_name[0] != '.' && !get(d.l, e->d_name, t, sizeof t)) strcat(all, t), strcat(all, "|");
        }
        if (dir) closedir(dir);
        CHECK(strstr(all, "L-rome") || strstr(all, "L-changed"), "conflict, change at copy %u: local bytes survive",
              nth);
        CHECK(strstr(all, "C-rome") || strstr(all, "C-changed"), "conflict, change at copy %u: cloud bytes survive",
              nth);
    }
    fresh(&d);
    put(d.l, "Rome.sc3", "L-rome", T0 + 500);
    put(d.c, "Rome.sc3", "C-rome", T0 + 300);
    mutation(MUT_SWAP, 1, d.c, "Rome.sc3", "C-landed-late", T0 + 400);
    r = run(&d, NULL, 10);
    CHECK(r.errors == 0 && has(d.c, "Rome.sc3", "L-rome") &&
              has(d.c, "Rome (older copy 20231114-222000).sc3", "C-landed-late") &&
              has(d.c, "Rome (older copy 20231114-221820).sc3", "C-rome"),
          "conflict, change between verify and swap: both older versions kept");
}

static int exists(const char *dir, const char *name) {
    char p[PATH_MAX];
    struct stat st;
    snprintf(p, sizeof p, "%s/%s", dir, name);
    return lstat(p, &st) == 0;
}

static void kept_file(void) {
    puts("-- a displaced file that cannot be preserved is kept, never swept");
    Dirs d;
    synced_rome(&d, 1);
    mutation(MUT_SWAP, 1, d.l, "Rome.sc3", "L-fresh-save", T0 + 50);
    h.excl_errno = EIO;
    h.swap_fail_from = h.swaps + 2; /* the swap itself works; swapping the displaced file back does not */
    sc3k_sync_result r = run(&d, NULL, 10);
    const char *kept = ".sc3k-kept-01-Rome.sc3";
    CHECK(r.errors >= 1 && has(d.l, "Rome.sc3", "v2-newer-and-longer") && has(d.l, kept, "L-fresh-save"),
          "double failure: the displaced save waits under a kept name (errors %u)", r.errors);
    CHECK(count(d.l) == 2, "and no temp name remains");
    for (int i = 0; i < 3; i++) {
        g_now += 2 * SC3K_SYNC_TEMP_STALE_S;
        r = run(&d, NULL, 10);
        CHECK(has(d.l, kept, "L-fresh-save") && r.errors >= 1,
              "pass %d past the stale limit: still there, still reported", i);
    }
    h.excl_errno = 0;
    h.swap_fail_from = 0;
    r = run(&d, NULL, 10);
    const char *older = "Rome (older copy 20231114-221410).sc3";
    CHECK(!exists(d.l, kept) && has(d.l, older, "L-fresh-save") && r.conflicts >= 1,
          "once the failure clears it becomes an older-copy city");
    r = run(&d, NULL, 10);
    CHECK(r.errors == 0 && has(d.c, older, "L-fresh-save") && has(d.l, "Rome.sc3", "v2-newer-and-longer") &&
              count(d.l) == count(d.c),
          "and is mirrored to the other side");
    put(d.l, ".sc3k-kept-02-X.sc3", "x", T0);
    g_now += 2 * SC3K_SYNC_TEMP_STALE_S;
    run(&d, NULL, 10);
    CHECK(!exists(d.l, ".sc3k-kept-02-X.sc3") && exists(d.l, "X (older copy 20231114-221320).sc3"),
          "a kept file of any age is recovered, not removed");
}

int main(void) {
    const char *tmp = getenv("TMPDIR");
    snprintf(g_base, sizeof g_base, "%s/sc3k-cloud-sync-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(g_base)) return 2;
    h.base = (sc3k_sync_ops){0};
    sc3k_sync_ops_default(&h.base);
    names();
    basics();
    busy();
    races();
    kept_file();
    ignored_and_case();
    stability_and_availability();
    failures();
    manifests();
    stale_temps();
    limits();
    char cmd[PATH_MAX + 16];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_base);
    if (system(cmd)) fprintf(stderr, "cleanup failed: %s\n", g_base);
    printf("selftest_cloud_sync: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
