#define _DARWIN_C_SOURCE
#include "sc3k_content.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

/* Dropped files are untrusted downloads: every size is capped and only a bare, whitelisted file name
 * ever reaches the disk, so an archive cannot name a path outside the content folders. */
#define MAX_FILE ((size_t)256 << 20)
#define MAX_ZIP ((size_t)512 << 20)
#define MAX_TOTAL ((uint64_t)2 << 30)
enum { MAX_ENTRIES = 4096, MAX_DEPTH = 4, MAX_NAME = 200, MAX_COPIES = 99 };

static const struct {
    const char *ext, *dir, *one, *many;
} k_kinds[SC3K_CONTENT_KINDS] = {
    [SC3K_CONTENT_CITY] = {".sc3", "Cities", "city", "cities"},
    [SC3K_CONTENT_TERRAIN] = {".sct", "Cities/Terrains", "terrain", "terrains"},
    [SC3K_CONTENT_STARTER] = {".st3", "Cities/StarterTowns", "starter town", "starter towns"},
    [SC3K_CONTENT_SCENARIO] = {".snr", "Cities/Scenarios", "scenario", "scenarios"},
    [SC3K_CONTENT_SCRIPT] = {".ssc", "Scripts/ENGLISH", "scenario script", "scenario scripts"},
    [SC3K_CONTENT_BUILDING] = {".bld", "Buildings", "building", "buildings"},
};

static int has_ext(const char *name, const char *ext) {
    const char *dot = strrchr(name, '.');
    return dot && !strcasecmp(dot, ext);
}

sc3k_content_kind_t sc3k_content_kind(const char *name) {
    if (!name) return SC3K_CONTENT_NONE;
    for (int k = 1; k < SC3K_CONTENT_KINDS; k++)
        if (has_ext(name, k_kinds[k].ext)) return (sc3k_content_kind_t)k;
    return SC3K_CONTENT_NONE;
}

int sc3k_content_dir(const char *user_dir, sc3k_content_kind_t kind, char *out, size_t n) {
    if (!user_dir || !*user_dir || kind <= SC3K_CONTENT_NONE || kind >= SC3K_CONTENT_KINDS) return 0;
    const int k = snprintf(out, n, "%s/overlay/SC3K/%s", user_dir, k_kinds[kind].dir);
    return k > 0 && (size_t)k < n;
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/* Dot files cover AppleDouble "._name" twins in Mac-made zips; ':' and '\\' are separators to the guest. */
static int usable_name(const char *name) {
    const size_t len = strlen(name);
    if (len == 0 || len > MAX_NAME || name[0] == '.') return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        if (*p < 0x20 || *p == '/' || *p == '\\' || *p == ':') return 0;
    return 1;
}

static void mkdir_p(const char *path) {
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') *s = 0, mkdir(p, 0755), *s = '/';
    mkdir(p, 0755);
}

static uint8_t *read_file(const char *path, size_t cap, size_t *len) {
    struct stat st;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    uint8_t *buf = NULL;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 0 && (uint64_t)st.st_size <= cap)
        buf = malloc((size_t)st.st_size + 1);
    size_t got = 0;
    while (buf && got < (size_t)st.st_size) {
        const ssize_t k = read(fd, buf + got, (size_t)st.st_size - got);
        if (k <= 0) break;
        got += (size_t)k;
    }
    close(fd);
    if (buf && got != (size_t)st.st_size) free(buf), buf = NULL;
    if (buf) *len = got;
    return buf;
}

/* 0 absent, 1 present with other bytes, 2 present and identical. */
static int compare_at(const char *path, const uint8_t *data, size_t len) {
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (!S_ISREG(st.st_mode) || (uint64_t)st.st_size != len) return 1;
    size_t have = 0;
    uint8_t *cur = read_file(path, len, &have);
    const int same = cur && have == len && !memcmp(cur, data, len);
    free(cur);
    return same ? 2 : 1;
}

static int write_file(const char *dir, const char *dest, const uint8_t *data, size_t len) {
    char tmp[PATH_MAX];
    if ((size_t)snprintf(tmp, sizeof tmp, "%s/.sc3k-installing.%d", dir, (int)getpid()) >= sizeof tmp) return 0;
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return 0;
    size_t put = 0;
    while (put < len) {
        const ssize_t k = write(fd, data + put, len - put);
        if (k <= 0) break;
        put += (size_t)k;
    }
    const int closed = close(fd) == 0;
    if (closed && put == len && rename(tmp, dest) == 0) return 1;
    unlink(tmp);
    return 0;
}

/* A name taken by different bytes in the overlay or in the bundled game gets " (2)", " (3)", ...:
 * an overlay file shadows the game's, so reusing the name would replace a stock city in the list. */
static void install_bytes(const char *name, const uint8_t *data, size_t len, const char *user_dir, const char *game_dir,
                          sc3k_content_result_t *r) {
    const sc3k_content_kind_t kind = sc3k_content_kind(name);
    char dir[PATH_MAX], cand[MAX_NAME + 16], dest[PATH_MAX], stock[PATH_MAX];
    if (!usable_name(name) || !sc3k_content_dir(user_dir, kind, dir, sizeof dir)) {
        r->rejected++;
        return;
    }
    mkdir_p(dir);
    const int stem = (int)(strrchr(name, '.') - name);
    for (int i = 1; i <= MAX_COPIES; i++) {
        if (i == 1)
            snprintf(cand, sizeof cand, "%s", name);
        else
            snprintf(cand, sizeof cand, "%.*s (%d)%s", stem, name, i, name + stem);
        if ((size_t)snprintf(dest, sizeof dest, "%s/%s", dir, cand) >= sizeof dest) break;
        int at = compare_at(dest, data, len);
        if (at == 0 && game_dir && *game_dir &&
            (size_t)snprintf(stock, sizeof stock, "%s/%s/%s", game_dir, k_kinds[kind].dir, cand) < sizeof stock)
            at = compare_at(stock, data, len);
        if (at == 1) continue;
        const int have = at == 2 || write_file(dir, dest, data, len);
        if (at == 2)
            r->already++;
        else if (have)
            r->installed[kind]++;
        else
            r->rejected++;
        if (have && kind == SC3K_CONTENT_CITY) snprintf(r->city, sizeof r->city, "%s", cand);
        return;
    }
    r->rejected++;
}

static uint32_t le16(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}
static uint32_t le32(const uint8_t *p) {
    return le16(p) | le16(p + 2) << 16;
}

static int unpack(const uint8_t *src, uint32_t csize, uint8_t *dst, uint32_t usize, uint32_t method) {
    if (method == 0) {
        if (csize != usize) return 0;
        memcpy(dst, src, usize);
        return 1;
    }
    if (method != 8) return 0;
    z_stream zs;
    memset(&zs, 0, sizeof zs);
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return 0;
    zs.next_in = (Bytef *)(uintptr_t)src;
    zs.avail_in = csize;
    zs.next_out = dst;
    zs.avail_out = usize;
    const int rc = inflate(&zs, Z_FINISH);
    const int ok = rc == Z_STREAM_END && zs.total_out == usize;
    inflateEnd(&zs);
    return ok;
}

/* Central-directory walk. Zip64 and encrypted entries are refused; entries of other types (readmes,
 * pictures, folders) are skipped silently. Only the entry's base name is used. */
static void install_zip(const uint8_t *z, size_t n, const char *user_dir, const char *game_dir,
                        sc3k_content_result_t *r) {
    if (n < 22) return;
    size_t eocd = n - 22;
    const size_t floor = n > 22 + 65535 ? n - 22 - 65535 : 0;
    while (le32(z + eocd) != 0x06054b50u) {
        if (eocd == floor) return;
        eocd--;
    }
    const uint32_t count = le16(z + eocd + 10);
    uint64_t off = le32(z + eocd + 16), total = 0;
    for (uint32_t i = 0; i < count && i < MAX_ENTRIES; i++) {
        if (off + 46 > n || le32(z + off) != 0x02014b50u) return;
        const uint8_t *e = z + off;
        const uint32_t flags = le16(e + 8), method = le16(e + 10), crc = le32(e + 16), csize = le32(e + 20),
                       usize = le32(e + 24), nlen = le16(e + 28);
        const uint64_t local = le32(e + 42);
        if (off + 46 + nlen > n) return;
        off += 46 + (uint64_t)nlen + le16(e + 30) + le16(e + 32);

        char name[MAX_NAME + 1];
        uint32_t start = 0;
        for (uint32_t k = 0; k < nlen; k++)
            if (e[46 + k] == '/' || e[46 + k] == '\\') start = k + 1;
        if (nlen - start > MAX_NAME) continue;
        memcpy(name, e + 46 + start, nlen - start);
        name[nlen - start] = 0;
        if (strlen(name) != nlen - start || !usable_name(name) || sc3k_content_kind(name) == SC3K_CONTENT_NONE)
            continue;

        total += usize;
        if (total > MAX_TOTAL) return;
        uint64_t data = 0;
        int ok = !(flags & 1) && usize <= MAX_FILE && csize != 0xFFFFFFFFu && usize != 0xFFFFFFFFu && local + 30 <= n &&
                 le32(z + local) == 0x04034b50u;
        if (ok) {
            data = local + 30 + le16(z + local + 26) + le16(z + local + 28);
            ok = data + csize <= n;
        }
        uint8_t *out = ok ? malloc(usize ? usize : 1) : NULL;
        if (out && unpack(z + data, csize, out, usize, method) && (uint32_t)crc32(0, out, usize) == crc)
            install_bytes(name, out, usize, user_dir, game_dir, r);
        else
            r->rejected++;
        free(out);
    }
}

static int handled(const sc3k_content_result_t *r) {
    int n = r->already;
    for (int k = 1; k < SC3K_CONTENT_KINDS; k++)
        n += r->installed[k];
    return n;
}

static void install_path(const char *path, const char *user_dir, const char *game_dir, sc3k_content_result_t *r,
                         int depth);

/* Safari unpacks downloaded zips into folders, so a dropped folder is the common case. Symlinks are
 * not followed and other file types are skipped silently. */
static void install_folder(const char *path, const char *user_dir, const char *game_dir, sc3k_content_result_t *r,
                           int depth) {
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d))) {
        char child[PATH_MAX];
        struct stat st;
        if (de->d_name[0] == '.' || (size_t)snprintf(child, sizeof child, "%s/%s", path, de->d_name) >= sizeof child ||
            lstat(child, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode) && depth < MAX_DEPTH)
            install_folder(child, user_dir, game_dir, r, depth + 1);
        else if (S_ISREG(st.st_mode) && (has_ext(child, ".zip") || sc3k_content_kind(child) != SC3K_CONTENT_NONE))
            install_path(child, user_dir, game_dir, r, depth);
    }
    closedir(d);
}

static void install_path(const char *path, const char *user_dir, const char *game_dir, sc3k_content_result_t *r,
                         int depth) {
    struct stat st;
    size_t len = 0;
    if (stat(path, &st) != 0) {
        r->rejected++;
        return;
    }
    const int before = handled(r) + r->rejected;
    if (S_ISDIR(st.st_mode)) {
        install_folder(path, user_dir, game_dir, r, depth);
    } else if (has_ext(path, ".zip")) {
        uint8_t *z = read_file(path, MAX_ZIP, &len);
        if (z) install_zip(z, len, user_dir, game_dir, r);
        free(z);
    } else if (sc3k_content_kind(path) != SC3K_CONTENT_NONE) {
        uint8_t *data = read_file(path, MAX_FILE, &len);
        if (data) install_bytes(base_name(path), data, len, user_dir, game_dir, r);
        free(data);
    }
    if (handled(r) + r->rejected == before) r->rejected++;
}

void sc3k_content_install(const char *path, const char *user_dir, const char *game_dir, sc3k_content_result_t *r) {
    if (!r) return;
    if (!path || !*path || !user_dir || !*user_dir) {
        r->rejected++;
        return;
    }
    struct stat st;
    const int lone =
        ++r->inputs == 1 && sc3k_content_kind(path) == SC3K_CONTENT_CITY && stat(path, &st) == 0 && S_ISREG(st.st_mode);
    install_path(path, user_dir, game_dir, r, 0);
    if (!lone) r->city[0] = 0;
}

static size_t put(char *out, size_t n, size_t at, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static size_t put(char *out, size_t n, size_t at, const char *fmt, ...) {
    if (at >= n) return at;
    va_list ap;
    va_start(ap, fmt);
    const int k = vsnprintf(out + at, n - at, fmt, ap);
    va_end(ap);
    return k > 0 ? at + (size_t)k : at;
}

void sc3k_content_summary(const sc3k_content_result_t *r, char *out, size_t n) {
    if (!out || n == 0) return;
    out[0] = 0;
    if (!r) return;
    size_t at = 0;
    int kinds = 0;
    for (int k = 1; k < SC3K_CONTENT_KINDS; k++) {
        const int c = r->installed[k];
        if (!c) continue;
        at = put(out, n, at, "%s%d %s", kinds++ ? ", " : "Installed ", c, c == 1 ? k_kinds[k].one : k_kinds[k].many);
    }
    if (kinds) at = put(out, n, at, ".");
    if (r->already) at = put(out, n, at, "%s%d already installed.", at ? " " : "", r->already);
    if (r->rejected)
        at = put(out, n, at, "%s%d could not be used (not SimCity 3000 content, or damaged).", at ? " " : "",
                 r->rejected);
    if (r->installed[SC3K_CONTENT_BUILDING])
        put(out, n, at, " Building files are kept in the Buildings folder; the game cannot place them in cities yet.");
}
