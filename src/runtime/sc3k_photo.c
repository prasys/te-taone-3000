#define _DARWIN_C_SOURCE
#include "sc3k_photo.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CITY_BYTES_MAX 96
#define NAME_TRIES 1000

static int fits(int k, size_t n) {
    return k > 0 && (size_t)k < n;
}

int sc3k_photo_default_dir(const char *home, char *out, size_t n) {
    return home && *home && fits(snprintf(out, n, "%s/Pictures/" SC3K_PHOTO_APP_NAME, home), n);
}

int sc3k_photo_fallback_dir(const char *user_dir, char *out, size_t n) {
    return user_dir && *user_dir && fits(snprintf(out, n, "%s/Photos", user_dir), n);
}

/* Windows-1252 to UTF-8 for the Latin-1 range; path separators, controls and the C1 block become '-'. A
 * leading dot would hide the file in Finder. */
static void city_to_utf8(const char *city, char *out, size_t n) {
    size_t k = 0;
    for (const char *s = city; s && *s && k + 3 < n; s++) {
        const unsigned c = (unsigned char)*s;
        if (c >= 0xA0u) {
            out[k++] = (char)(0xC0u | c >> 6);
            out[k++] = (char)(0x80u | (c & 0x3Fu));
        } else if (c < 0x20u || c >= 0x7Fu || c == '/' || c == ':' || c == '\\') {
            out[k++] = '-';
        } else if (k || (c != ' ' && c != '.')) {
            out[k++] = (char)c;
        }
    }
    while (k && out[k - 1] == ' ')
        k--;
    out[k] = 0;
}

void sc3k_photo_file_stem(const char *city, const struct tm *when, char *out, size_t n) {
    char name[CITY_BYTES_MAX], stamp[32] = "";
    city_to_utf8(city, name, sizeof name);
    if (when) strftime(stamp, sizeof stamp, " %Y-%m-%d at %H.%M.%S", when);
    snprintf(out, n, "%s%s", name[0] ? name : SC3K_PHOTO_APP_NAME, stamp);
}

static void mkdir_p(const char *dir) {
    char p[PATH_MAX];
    if (!fits(snprintf(p, sizeof p, "%s", dir), sizeof p)) return;
    for (char *s = p + 1; *s; s++)
        if (*s == '/') *s = 0, mkdir(p, 0755), *s = '/';
    mkdir(p, 0755);
}

static int write_all(int fd, const void *bytes, size_t len) {
    for (const char *b = bytes; len;) {
        const ssize_t w = write(fd, b, len);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return 0;
        b += w, len -= (size_t)w;
    }
    return 1;
}

/* O_EXCL makes "is the name free" and "take it" one step, so two photos in the same second cannot collide. */
int sc3k_photo_store(const char *dir, const char *stem, const void *bytes, size_t len, char *path, size_t n) {
    if (!dir || !*dir || !stem || !*stem || !bytes || !len || !path) return errno = EINVAL, 0;
    mkdir_p(dir);
    for (int i = 1; i <= NAME_TRIES; i++) {
        const int k =
            i == 1 ? snprintf(path, n, "%s/%s.png", dir, stem) : snprintf(path, n, "%s/%s %d.png", dir, stem, i);
        if (!fits(k, n)) return errno = ENAMETOOLONG, 0;
        const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd < 0 && errno == EEXIST) continue;
        if (fd < 0) return 0;
        const int ok = write_all(fd, bytes, len), err = errno;
        if (close(fd) == 0 && ok) return 1;
        unlink(path);
        return errno = ok ? EIO : err, 0;
    }
    return errno = EEXIST, 0;
}
