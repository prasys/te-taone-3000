#include "sc3k_cloud_sync.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define TEMP_PREFIX ".sc3k-sync-"
#define TEMP_SUFFIX ".tmp"
/* Where a displaced file waits when it could not be given an older-copy name: ".sc3k-kept-NN-<city>.sc3". The stale
 * sweep and the city scan ignore it; only recover_kept() ever removes one, after its bytes are safe elsewhere. */
#define KEPT_PREFIX ".sc3k-kept-"
#define KEPT_SKIP 14 /* prefix + "NN-" */
#define KEPT_MAX 16
#define MANIFEST_HEADER "sc3k-sync-manifest 1"
#define MANIFEST_MAX 8192
#define MANIFEST_BYTES (4u << 20)
#define LEAF_MAX (NAME_MAX + 1)

typedef struct {
    char name[LEAF_MAX];
    uint64_t size, hash;
    int64_t mtime;
    long nsec; /* with mtime: the stamp a later lstat must still show before we replace the file */
    int hashed;
} Ent;

/* lm/cm are the local/cloud mtimes at last sync: after a same-content pass they may differ, and each side may
 * skip re-hashing only while its own size+mtime still match. */
typedef struct {
    char key[LEAF_MAX];
    uint64_t size, hash;
    int64_t lm, cm;
    int keep;
} Man;

typedef struct {
    const sc3k_sync_cfg *cfg;
    sc3k_sync_result *res;
    int64_t now;
    int capped, dirty;
    Man *man;
    size_t n_old, n_all;
    struct {
        const char *dir;
        char leaf[LEAF_MAX];
    } kept[KEPT_MAX];
    size_t n_kept;
} Ctx;

static int join(char *out, const char *dir, const char *leaf) {
    const int w = snprintf(out, PATH_MAX, "%s/%s", dir, leaf);
    return w > 0 && w < PATH_MAX ? 0 : -1;
}

static void lower_key(char *out, const char *name) {
    size_t i = 0;
    for (; name[i] && i + 1 < LEAF_MAX; i++)
        out[i] = (char)tolower((unsigned char)name[i]);
    out[i] = 0;
}

int sc3k_sync_is_temp_name(const char *leaf) {
    const size_t n = strlen(leaf), p = strlen(TEMP_PREFIX), s = strlen(TEMP_SUFFIX);
    return n > p + s && !strncmp(leaf, TEMP_PREFIX, p) && !strcmp(leaf + n - s, TEMP_SUFFIX);
}

static int is_kept_name(const char *leaf) {
    const size_t n = strlen(leaf);
    return n > KEPT_SKIP + 4 && !strncmp(leaf, KEPT_PREFIX, strlen(KEPT_PREFIX)) && !strcasecmp(leaf + n - 4, ".sc3");
}

int sc3k_sync_temp_name(char *out, size_t n) {
    uint32_t r[2];
    arc4random_buf(r, sizeof r);
    const int w = snprintf(out, n, TEMP_PREFIX "%08x%08x" TEMP_SUFFIX, r[0], r[1]);
    return w > 0 && (size_t)w < n ? 0 : -1;
}

/* Forms written by sc3k_autosave.c: "<stem> (auto N).sc3" and "<stem> (auto).tmp.sc3". */
static int is_autosave(const char *n) {
    static const char tmp[] = " (auto).tmp.sc3";
    const size_t len = strlen(n), tl = sizeof tmp - 1;
    if (len >= tl && !strcasecmp(n + len - tl, tmp)) return 1;
    if (len < 5) return 0;
    const char *e = n + len - 5;
    const char *q = e;
    if (*e != ')') return 0;
    while (q > n && isdigit((unsigned char)q[-1]))
        q--;
    return q != e && q - n >= 7 && !strncasecmp(q - 7, " (auto ", 7);
}

int sc3k_sync_is_city_name(const char *leaf) {
    const size_t len = strlen(leaf);
    if (len <= 4 || len >= LEAF_MAX || leaf[0] == '.' || strchr(leaf, '/')) return 0;
    return !strcasecmp(leaf + len - 4, ".sc3") && !is_autosave(leaf);
}

/* ---- default ops ---- */

static int64_t def_now(void *ud) {
    (void)ud;
    return (int64_t)time(NULL);
}
static int def_available(void *ud, const char *path) {
    (void)ud, (void)path;
    return 1;
}
static void def_request(void *ud, const char *path) {
    (void)ud, (void)path;
}
static int def_rename(void *ud, const char *from, const char *to) {
    (void)ud;
    return rename(from, to);
}
static int def_remove(void *ud, const char *path) {
    (void)ud;
    return unlink(path);
}

static int def_copy(void *ud, const char *src, const char *dst) {
    (void)ud;
    const int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    const int out = open(dst, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) {
        close(in);
        return -1;
    }
    char buf[65536];
    int rc = 0;
    for (;;) {
        const ssize_t r = read(in, buf, sizeof buf);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) {
            rc = r < 0 ? -1 : 0;
            break;
        }
        for (ssize_t off = 0; off < r;) {
            const ssize_t w = write(out, buf + off, (size_t)(r - off));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) {
                rc = -1;
                break;
            }
            off += w;
        }
        if (rc) break;
    }
    close(in);
    if (close(out)) rc = -1;
    return rc;
}

static int def_swap(void *ud, const char *a, const char *b) {
    (void)ud;
    return renamex_np(a, b, RENAME_SWAP);
}
/* link+unlink where the volume has no RENAME_EXCL; link fails with EEXIST like it. */
static int def_excl(void *ud, const char *from, const char *to) {
    (void)ud;
    if (renamex_np(from, to, RENAME_EXCL) == 0) return 0;
    if (errno != ENOTSUP && errno != ENOSYS && errno != EINVAL) return -1;
    if (link(from, to)) return -1;
    return unlink(from);
}

void sc3k_sync_ops_default(sc3k_sync_ops *ops) {
    ops->ud = NULL;
    ops->now = def_now;
    ops->is_available = def_available;
    ops->request_download = def_request;
    ops->copy_file = def_copy;
    ops->rename_file = def_rename;
    ops->remove_file = def_remove;
    ops->swap_file = def_swap;
    ops->rename_excl = def_excl;
    ops->is_busy = NULL;
}

/* ---- files ---- */

/* FNV-1a: detects accidental divergence and torn copies, not tampering. */
static int hash_file(const char *path, uint64_t *size, uint64_t *hash) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    uint8_t buf[65536];
    uint64_t h = 0xcbf29ce484222325ull, total = 0;
    for (;;) {
        const ssize_t r = read(fd, buf, sizeof buf);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {
            close(fd);
            return -1;
        }
        if (r == 0) break;
        for (ssize_t i = 0; i < r; i++)
            h = (h ^ buf[i]) * 0x100000001b3ull;
        total += (uint64_t)r;
    }
    close(fd);
    *size = total;
    *hash = h;
    return 0;
}

static int fsync_path(const char *path) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    const int rc = fsync(fd);
    close(fd);
    return rc;
}

static long mtime_nsec(const struct stat *st) {
#ifdef __APPLE__
    return st->st_mtimespec.tv_nsec;
#else
    return st->st_mtim.tv_nsec;
#endif
}

/* The file still looks exactly as it did when the pass listed it. */
static int unchanged(const char *path, const Ent *e) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size == e->size &&
           (int64_t)st.st_mtime == e->mtime && mtime_nsec(&st) == e->nsec;
}

static int busy_now(const Ctx *x, const char *leaf) {
    const sc3k_sync_ops *o = &x->cfg->ops;
    return o->is_busy && o->is_busy(o->ud, leaf);
}

static int unsupported(int e) {
    return e == ENOTSUP || e == ENOSYS || e == EINVAL;
}

static int slot_state(const char *dir, const char *leaf, const Ent *e);

/* A name no Mac will mistake for another city's: <stem> (older copy <UTC mtime>)[ n].sc3, free or already ours. */
static int older_name(const Ctx *x, const char *city, int64_t mtime, const Ent *content, char *out) {
    char stamp[32];
    const time_t t = (time_t)mtime;
    struct tm tm;
    if (!gmtime_r(&t, &tm) || !strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm)) return -1;
    const int stem = (int)strlen(city) - 4;
    for (int k = 1; k <= 99; k++) {
        char sfx[8] = "";
        if (k > 1) snprintf(sfx, sizeof sfx, " %d", k);
        const int w = snprintf(out, LEAF_MAX + 32, "%.*s (older copy %s)%s.sc3", stem, city, stamp, sfx);
        if (w <= 0 || w >= LEAF_MAX) return -1;
        if (slot_state(x->cfg->local_dir, out, content) >= 0 && slot_state(x->cfg->cloud_dir, out, content) >= 0)
            return 0;
    }
    return -1;
}

typedef enum { PL_OK, PL_CHANGED, PL_BUSY, PL_FAIL } Place;

/* Plain rename (it must work even when the exclusive kind does not) to a name nothing else sweeps. 0 on success. */
static int keep_displaced(const Ctx *x, const char *tmp, const char *dir, const char *leaf) {
    const sc3k_sync_ops *o = &x->cfg->ops;
    const int stem = (int)strlen(leaf) - 4, room = LEAF_MAX - 1 - KEPT_SKIP - 4;
    for (int n = 1; n <= 99; n++) {
        char name[LEAF_MAX + 8], path[PATH_MAX];
        struct stat st;
        snprintf(name, sizeof name, KEPT_PREFIX "%02d-%.*s.sc3", n, stem < room ? stem : room, leaf);
        if (join(path, dir, name)) return -1;
        if (lstat(path, &st) == 0) continue;
        return o->rename_file(o->ud, tmp, path);
    }
    return -1;
}

/* Later passes turn each kept file into an ordinary older-copy city, the only way one is ever removed. */
static void recover_kept(Ctx *x) {
    const sc3k_sync_ops *o = &x->cfg->ops;
    for (size_t k = 0; k < x->n_kept; k++) {
        char path[PATH_MAX], dst[PATH_MAX], name[LEAF_MAX + 32];
        struct stat st;
        Ent e = {.hashed = 1};
        const char *dir = x->kept[k].dir;
        if (join(path, dir, x->kept[k].leaf) || lstat(path, &st) || hash_file(path, &e.size, &e.hash)) {
            x->res->errors++;
            continue;
        }
        e.mtime = (int64_t)st.st_mtime;
        if (older_name(x, x->kept[k].leaf + KEPT_SKIP, e.mtime, &e, name) || join(dst, dir, name)) {
            x->res->errors++;
        } else if (slot_state(dir, name, &e) == 1) {
            o->remove_file(o->ud, path);
        } else if (o->rename_excl(o->ud, path, dst) == 0) {
            x->res->conflicts++;
        } else {
            x->res->errors++;
        }
    }
}

/* The swap put whatever sat at `dst` into `tmp`. If that is not the file we planned around, it is somebody's newer
 * work: keep it under an older-copy name rather than delete it. */
static Place after_swap(Ctx *x, const char *tmp, const char *dst, const char *dir, const char *leaf, const Ent *old,
                        int local_dst) {
    const sc3k_sync_ops *o = &x->cfg->ops;
    if (local_dst && busy_now(x, leaf) && o->swap_file(o->ud, tmp, dst) == 0) {
        o->remove_file(o->ud, tmp);
        return PL_BUSY;
    }
    Ent kept = {.hashed = 1};
    struct stat st;
    if (unchanged(tmp, old)) {
        o->remove_file(o->ud, tmp);
        return PL_OK;
    }
    if (lstat(tmp, &st) == 0) kept.size = (uint64_t)st.st_size, kept.mtime = (int64_t)st.st_mtime;
    uint64_t sz, h;
    if (hash_file(tmp, &sz, &h) == 0) {
        kept.size = sz, kept.hash = h;
        if (sz == old->size && h == old->hash) {
            o->remove_file(o->ud, tmp);
            return PL_OK;
        }
    }
    char name[LEAF_MAX + 32], path[PATH_MAX];
    const int named = older_name(x, leaf, kept.mtime, &kept, name) == 0 && !join(path, dir, name);
    if (named && slot_state(dir, name, &kept) == 1) {
        o->remove_file(o->ud, tmp);
        x->res->conflicts++;
        return PL_OK;
    }
    if (named && o->rename_excl(o->ud, tmp, path) == 0) {
        x->res->conflicts++;
        return PL_OK;
    }
    if (o->swap_file(o->ud, tmp, dst) == 0) {
        o->remove_file(o->ud, tmp);
        return PL_CHANGED;
    }
    x->res->errors++;
    if (keep_displaced(x, tmp, dir, leaf)) x->res->errors++; /* still at its temp name, which the sweep may remove */
    return PL_FAIL;
}

/* Replace (or create, when `old` is NULL) `dst`, never losing what is there. Consumes or removes `tmp`. */
static Place commit(Ctx *x, const char *tmp, const char *dst, const char *dir, const char *leaf, const Ent *old,
                    int local_dst) {
    const sc3k_sync_ops *o = &x->cfg->ops;
    Place rc = PL_FAIL;
    if (local_dst && busy_now(x, leaf)) {
        rc = PL_BUSY;
    } else if (!old) {
        if (o->rename_excl(o->ud, tmp, dst) == 0) return PL_OK;
        rc = errno == EEXIST ? PL_CHANGED : PL_FAIL;
    } else if (!unchanged(dst, old)) {
        rc = PL_CHANGED;
    } else if (o->swap_file(o->ud, tmp, dst) == 0) {
        return after_swap(x, tmp, dst, dir, leaf, old, local_dst);
    } else if (errno == ENOENT) {
        rc = PL_CHANGED;
    } else if (unsupported(errno)) {
        rc = !unchanged(dst, old) ? PL_CHANGED : o->rename_file(o->ud, tmp, dst) == 0 ? PL_OK : PL_FAIL;
        if (rc == PL_OK) return rc;
    }
    o->remove_file(o->ud, tmp);
    return rc;
}

/* Copy src to a temp in the destination dir (so the final rename never crosses a filesystem), then commit. */
static Place place(Ctx *x, const char *src, const Ent *e, const char *dir, const char *leaf, const Ent *old,
                   int local_dst) {
    const sc3k_sync_ops *o = &x->cfg->ops;
    char tname[64], tmp[PATH_MAX], dst[PATH_MAX];
    uint64_t sz = 0, h = 0;
    if (sc3k_sync_temp_name(tname, sizeof tname) || join(tmp, dir, tname) || join(dst, dir, leaf)) return PL_FAIL;
    const int copied = o->copy_file(o->ud, src, tmp) == 0 && fsync_path(tmp) == 0 && hash_file(tmp, &sz, &h) == 0;
    if (copied && sz == e->size && h == e->hash && unchanged(src, e)) {
        const struct timeval tv[2] = {{(time_t)e->mtime, 0}, {(time_t)e->mtime, 0}};
        if (utimes(tmp, tv) == 0) return commit(x, tmp, dst, dir, leaf, old, local_dst);
        o->remove_file(o->ud, tmp);
        return PL_FAIL;
    }
    o->remove_file(o->ud, tmp);
    return copied && !unchanged(src, e) ? PL_CHANGED : PL_FAIL;
}

/* 1 if the copy landed; otherwise counts why not (a changed or busy file is retried, not an error). */
static int settled(const Ctx *x, Place p) {
    sc3k_sync_result *r = x->res;
    if (p == PL_OK) return 1;
    p == PL_CHANGED ? r->pending++ : p == PL_BUSY ? r->deferred_busy++ : r->errors++;
    return 0;
}

static int list_dir(Ctx *x, const char *dir, Ent **out, size_t *n) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    Ent *a = malloc(SC3K_SYNC_MAX_CITIES * sizeof *a);
    if (!a) {
        closedir(d);
        return -1;
    }
    struct dirent *de;
    while ((de = readdir(d))) {
        char p[PATH_MAX];
        struct stat st;
        const int temp = sc3k_sync_is_temp_name(de->d_name);
        if (is_kept_name(de->d_name) && x->n_kept < KEPT_MAX) {
            x->kept[x->n_kept].dir = dir;
            snprintf(x->kept[x->n_kept++].leaf, LEAF_MAX, "%s", de->d_name);
            continue;
        }
        if (!temp && !sc3k_sync_is_city_name(de->d_name)) continue;
        if (join(p, dir, de->d_name)) {
            x->res->errors++;
            continue;
        }
        if (lstat(p, &st) || !S_ISREG(st.st_mode)) continue;
        if (temp) {
            if (x->now - (int64_t)st.st_mtime >= SC3K_SYNC_TEMP_STALE_S) x->cfg->ops.remove_file(x->cfg->ops.ud, p);
            continue;
        }
        if (*n >= SC3K_SYNC_MAX_CITIES) {
            x->capped = 1;
            continue;
        }
        Ent *e = &a[(*n)++];
        snprintf(e->name, sizeof e->name, "%s", de->d_name);
        e->size = (uint64_t)st.st_size;
        e->mtime = (int64_t)st.st_mtime;
        e->nsec = mtime_nsec(&st);
        e->hash = 0;
        e->hashed = 0;
    }
    closedir(d);
    *out = a;
    return 0;
}

static int ent_cmp(const void *a, const void *b) {
    return strcasecmp(((const Ent *)a)->name, ((const Ent *)b)->name);
}

/* ---- manifest ---- */

static int man_cmp(const void *a, const void *b) {
    return strcmp(((const Man *)a)->key, ((const Man *)b)->key);
}

static int parse_line(char *line, Man *m) {
    char *e;
    errno = 0;
    m->size = strtoull(line, &e, 10);
    if (errno || *e != ' ') return -1;
    m->lm = strtoll(e + 1, &e, 10);
    if (errno || *e != ' ') return -1;
    m->cm = strtoll(e + 1, &e, 10);
    if (errno || *e != ' ') return -1;
    char *hex = e + 1;
    m->hash = strtoull(hex, &e, 16);
    if (errno || e - hex != 16 || *e != ' ') return -1;
    const size_t n = strlen(e + 1);
    if (n == 0 || n >= LEAF_MAX) return -1;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)e[1 + i] < 0x20 || e[1 + i] == '/') return -1;
    lower_key(m->key, e + 1);
    m->keep = 0;
    return 0;
}

/* Anything unreadable, oversized or malformed yields fewer entries, which only costs extra conflict copies. */
static size_t manifest_load(const char *path, Man *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char *buf = malloc(MANIFEST_BYTES + 1);
    const size_t got = buf ? fread(buf, 1, MANIFEST_BYTES + 1, f) : 0;
    fclose(f);
    size_t n = 0;
    const size_t hl = strlen(MANIFEST_HEADER);
    if (got > hl && got <= MANIFEST_BYTES && !memcmp(buf, MANIFEST_HEADER "\n", hl + 1)) {
        buf[got] = 0;
        char *p = buf + hl + 1;
        while (n < MANIFEST_MAX) {
            char *nl = memchr(p, '\n', (size_t)(buf + got - p));
            if (!nl) break;
            *nl = 0;
            if (!parse_line(p, &out[n])) n++;
            p = nl + 1;
        }
    }
    free(buf);
    qsort(out, n, sizeof *out, man_cmp);
    return n;
}

static int manifest_write(const Ctx *x, const char *path) {
    char tmp[PATH_MAX];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return -1;
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    int ok = fprintf(f, "%s\n", MANIFEST_HEADER) > 0;
    for (size_t i = 0; ok && i < x->n_all; i++) {
        const Man *m = &x->man[i];
        if (!m->keep && !x->capped) continue;
        ok = fprintf(f, "%llu %lld %lld %016llx %s\n", (unsigned long long)m->size, (long long)m->lm, (long long)m->cm,
                     (unsigned long long)m->hash, m->key) > 0;
    }
    ok = ok && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = (fclose(f) == 0) && ok && rename(tmp, path) == 0;
    if (!ok) unlink(tmp);
    return ok ? 0 : -1;
}

static Man *man_find(Ctx *x, const char *key) {
    Man k;
    snprintf(k.key, sizeof k.key, "%s", key);
    return bsearch(&k, x->man, x->n_old, sizeof k, man_cmp);
}

static void record(Ctx *x, const char *key, uint64_t size, uint64_t hash, int64_t lm, int64_t cm) {
    Man *m = man_find(x, key);
    if (!m) {
        m = &x->man[x->n_all++];
        snprintf(m->key, sizeof m->key, "%s", key);
        x->dirty = 1;
    } else if (m->size != size || m->hash != hash || m->lm != lm || m->cm != cm) {
        x->dirty = 1;
    }
    m->size = size, m->hash = hash, m->lm = lm, m->cm = cm, m->keep = 1;
}

/* ---- one city ---- */

static int ensure_hash(Ent *e, const char *path, const Man *m, int cloud) {
    if (e->hashed) return 0;
    if (m && m->size == e->size && (cloud ? m->cm : m->lm) == e->mtime) {
        e->hash = m->hash;
    } else if (hash_file(path, &e->size, &e->hash)) {
        return -1;
    }
    e->hashed = 1;
    return 0;
}

static int young(const Ctx *x, const Ent *e) {
    return x->cfg->min_age_s && x->now - e->mtime < (int64_t)x->cfg->min_age_s;
}

/* 0 absent, 1 present with the same bytes as `e`, -1 present and different (or unreadable). */
static int slot_state(const char *dir, const char *leaf, const Ent *e) {
    char p[PATH_MAX];
    struct stat st;
    uint64_t sz, h;
    if (join(p, dir, leaf)) return -1;
    if (lstat(p, &st)) return errno == ENOENT ? 0 : -1;
    return hash_file(p, &sz, &h) == 0 && sz == e->size && h == e->hash ? 1 : -1;
}

/* The winner keeps the leaf on both sides; the loser's bytes survive under a name every Mac derives alike. Any
 * step that finds a file changed or busy stops the whole resolution: what was already copied is only a spare. */
static void resolve_conflict(Ctx *x, Ent *l, Ent *c, const char *lp, const char *cp, const char *key) {
    const sc3k_sync_cfg *cfg = x->cfg;
    const int local_wins = l->mtime >= c->mtime;
    Ent *win = local_wins ? l : c, *lose = local_wins ? c : l;
    const char *wp = local_wins ? lp : cp, *lose_path = local_wins ? cp : lp;
    const char *lose_dir = local_wins ? cfg->cloud_dir : cfg->local_dir;
    char name[LEAF_MAX + 32];
    if (older_name(x, c->name, lose->mtime, lose, name)) {
        x->res->errors++;
        return;
    }
    if (slot_state(cfg->local_dir, name, lose) == 0 &&
        !settled(x, place(x, lose_path, lose, cfg->local_dir, name, NULL, 1)))
        return;
    if (slot_state(cfg->cloud_dir, name, lose) == 0 &&
        !settled(x, place(x, lose_path, lose, cfg->cloud_dir, name, NULL, 0)))
        return;
    if (!settled(x, place(x, wp, win, lose_dir, lose->name, lose, !local_wins))) return;
    record(x, key, win->size, win->hash, win->mtime, win->mtime);
    x->res->conflicts++;
    x->res->synced++;
}

static void sync_leaf(Ctx *x, Ent *l, Ent *c) {
    const sc3k_sync_cfg *cfg = x->cfg;
    sc3k_sync_result *res = x->res;
    if (!l && !c) return;
    const char *name = l ? l->name : c->name;
    char key[LEAF_MAX], lp[PATH_MAX] = "", cp[PATH_MAX] = "";
    lower_key(key, name);
    Man *mp = man_find(x, key), mv;
    if (mp) mp->keep = 1, mv = *mp;
    const Man *m = mp ? &mv : NULL;
    if ((l && join(lp, cfg->local_dir, l->name)) || (c && join(cp, cfg->cloud_dir, c->name))) {
        res->errors++;
        return;
    }
    if (c && !cfg->ops.is_available(cfg->ops.ud, cp)) {
        cfg->ops.request_download(cfg->ops.ud, cp);
        res->pending++, res->awaiting_download++;
        return;
    }
    if ((l && young(x, l)) || (c && young(x, c))) {
        res->pending++;
        return;
    }
    if ((l && ensure_hash(l, lp, m, 0)) || (c && ensure_hash(c, cp, m, 1))) {
        res->errors++;
        return;
    }
    const int busy = busy_now(x, name);
    enum { SAME, UP, DOWN, CONFLICT } act = SAME;
    if (!c) {
        act = UP;
    } else if (!l) {
        act = DOWN;
    } else if (l->hash != c->hash || l->size != c->size) {
        const int lm = m && l->hash == m->hash, cm = m && c->hash == m->hash;
        act = lm && !cm ? DOWN : cm && !lm ? UP : CONFLICT;
    }
    if (busy && (act == DOWN || act == CONFLICT)) {
        res->deferred_busy++;
        return;
    }
    if (act == CONFLICT) {
        resolve_conflict(x, l, c, lp, cp, key);
        return;
    }
    if (act == UP || act == DOWN) {
        const int up = act == UP;
        const Ent *src = up ? l : c, *dst = up ? c : l;
        if (!settled(x, place(x, up ? lp : cp, src, up ? cfg->cloud_dir : cfg->local_dir, dst ? dst->name : src->name,
                              dst, !up)))
            return;
        up ? res->uploaded++ : res->downloaded++;
        record(x, key, src->size, src->hash, src->mtime, src->mtime);
    } else {
        record(x, key, l->size, l->hash, l->mtime, c->mtime);
    }
    res->synced++;
}

static void plural(char *out, size_t n, uint32_t v, const char *one, const char *many) {
    snprintf(out, n, "%u %s", v, v == 1 ? one : many);
}

static void make_status(sc3k_sync_result *r) {
    char a[32], extra[48] = "";
    if (r->errors) {
        plural(a, sizeof a, r->errors, "city", "cities");
        snprintf(r->status, sizeof r->status, "Couldn't sync %s", a);
    } else if (r->awaiting_download) {
        plural(a, sizeof a, r->awaiting_download, "city", "cities");
        snprintf(r->status, sizeof r->status, "Waiting for iCloud to download %s", a);
    } else if (r->pending) {
        plural(a, sizeof a, r->pending, "city", "cities");
        snprintf(r->status, sizeof r->status, "Waiting for %s to finish saving", a);
    } else if (r->deferred_busy) {
        snprintf(r->status, sizeof r->status, "Open city will sync when you close it");
    } else if (!r->synced) {
        snprintf(r->status, sizeof r->status, "No cities to sync");
    } else {
        plural(a, sizeof a, r->synced, "city", "cities");
        const uint32_t v[3] = {r->uploaded, r->downloaded, r->conflicts};
        const char *w[3] = {"uploaded", "downloaded", "conflicts"};
        size_t off = 0;
        for (int i = 0; i < 3; i++)
            if (v[i])
                off += (size_t)snprintf(extra + off, sizeof extra - off, "%s%u %s", off ? ", " : " (", v[i], w[i]);
        snprintf(r->status, sizeof r->status, "Synced %s%s%s", a, extra, off ? ")" : "");
    }
    if (r->capped) {
        const size_t n = strlen(r->status);
        snprintf(r->status + n, sizeof r->status - n, " (first %d only)", SC3K_SYNC_MAX_CITIES);
    }
}

int sc3k_sync_run(const sc3k_sync_cfg *cfg, sc3k_sync_result *res) {
    memset(res, 0, sizeof *res);
    const sc3k_sync_ops *o = &cfg->ops;
    if (!cfg->local_dir || !cfg->cloud_dir || !cfg->manifest_path || !o->now || !o->is_available ||
        !o->request_download || !o->copy_file || !o->rename_file || !o->remove_file || !o->swap_file ||
        !o->rename_excl) {
        snprintf(res->status, sizeof res->status, "Sync is not configured");
        return -1;
    }
    Ctx x = {.cfg = cfg, .res = res, .now = o->now(o->ud)};
    Ent *loc = NULL, *clo = NULL;
    size_t nl = 0, nc = 0;
    x.man = malloc((MANIFEST_MAX + SC3K_SYNC_MAX_CITIES) * sizeof *x.man);
    if (!x.man || list_dir(&x, cfg->local_dir, &loc, &nl) || list_dir(&x, cfg->cloud_dir, &clo, &nc)) {
        snprintf(res->status, sizeof res->status, "Sync folder unavailable");
        free(x.man), free(loc), free(clo);
        return -1;
    }
    x.n_old = x.n_all = manifest_load(cfg->manifest_path, x.man);
    recover_kept(&x);
    qsort(loc, nl, sizeof *loc, ent_cmp);
    qsort(clo, nc, sizeof *clo, ent_cmp);

    size_t i = 0, j = 0, handled = 0;
    while (i < nl || j < nc) {
        Ent *l = i < nl ? &loc[i] : NULL, *c = j < nc ? &clo[j] : NULL;
        const int cmp = l && c ? strcasecmp(l->name, c->name) : l ? -1 : 1;
        if (handled >= SC3K_SYNC_MAX_CITIES) {
            x.capped = 1;
            break;
        }
        if (cmp > 0) l = NULL;
        if (cmp < 0) c = NULL;
        i += l != NULL, j += c != NULL;
        /* A second spelling of the same name on a case-sensitive volume cannot be paired safely. */
        if ((l && i < nl && !strcasecmp(l->name, loc[i].name)) || (c && j < nc && !strcasecmp(c->name, clo[j].name))) {
            res->errors++;
            continue;
        }
        sync_leaf(&x, l, c);
        handled++;
    }
    for (size_t k = 0; k < x.n_old; k++)
        if (!x.man[k].keep && !x.capped) x.dirty = 1;
    if (x.dirty && manifest_write(&x, cfg->manifest_path)) res->errors++;
    res->capped = x.capped;
    make_status(res);
    free(x.man), free(loc), free(clo);
    return 0;
}
