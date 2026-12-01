#define _DARWIN_C_SOURCE
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include "sc3k_content.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (cond) {                                                                                                    \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, (msg));                                          \
        }                                                                                                              \
    } while (0)

static char g_root[PATH_MAX], g_user[PATH_MAX], g_game[PATH_MAX], g_src[PATH_MAX];

static const char *in(const char *dir, const char *rel) {
    static char p[4][PATH_MAX];
    static int at;
    char *out = p[at++ & 3];
    snprintf(out, PATH_MAX, "%s/%s", dir, rel);
    return out;
}

static void write_bytes(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(data, 1, n, f) != n) fprintf(stderr, "cannot write %s\n", path), exit(2);
    fclose(f);
}

static int file_is(const char *path, const char *text) {
    char buf[256] = {0};
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    const size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    return n == strlen(text) && !memcmp(buf, text, n);
}

static int exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

/* ---- a minimal zip writer: stored or deflated entries, optional lies for the hostile cases ---- */
typedef struct {
    uint8_t buf[8192], dir[4096];
    size_t n, dn;
    int count;
} zip_t;

static void w16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8);
}
static void w32(uint8_t *p, uint32_t v) {
    w16(p, v), w16(p + 2, v >> 16);
}

static void zip_add(zip_t *z, const char *name, const char *text, int deflated, uint32_t flags, uint32_t crc_xor) {
    const uint32_t usize = (uint32_t)strlen(text), nlen = (uint32_t)strlen(name);
    uint8_t packed[512];
    uint32_t csize = usize;
    memcpy(packed, text, usize);
    if (deflated) {
        z_stream zs;
        memset(&zs, 0, sizeof zs);
        deflateInit2(&zs, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
        zs.next_in = (Bytef *)(uintptr_t)text, zs.avail_in = usize;
        zs.next_out = packed, zs.avail_out = sizeof packed;
        deflate(&zs, Z_FINISH);
        csize = (uint32_t)zs.total_out;
        deflateEnd(&zs);
    }
    const uint32_t crc = (uint32_t)crc32(0, (const Bytef *)text, usize) ^ crc_xor, local = (uint32_t)z->n;
    uint8_t *h = z->buf + z->n;
    memset(h, 0, 30);
    w32(h, 0x04034b50u), w16(h + 6, flags), w16(h + 8, deflated ? 8 : 0);
    w32(h + 14, crc), w32(h + 18, csize), w32(h + 22, usize), w16(h + 26, nlen);
    memcpy(h + 30, name, nlen);
    memcpy(h + 30 + nlen, packed, csize);
    z->n += 30 + nlen + csize;
    uint8_t *c = z->dir + z->dn;
    memset(c, 0, 46);
    w32(c, 0x02014b50u), w16(c + 8, flags), w16(c + 10, deflated ? 8 : 0);
    w32(c + 16, crc), w32(c + 20, csize), w32(c + 24, usize), w16(c + 28, nlen), w32(c + 42, local);
    memcpy(c + 46, name, nlen);
    z->dn += 46 + nlen;
    z->count++;
}

static void zip_write(zip_t *z, const char *path) {
    const uint32_t dir_at = (uint32_t)z->n;
    memcpy(z->buf + z->n, z->dir, z->dn);
    uint8_t *e = z->buf + z->n + z->dn;
    memset(e, 0, 22);
    w32(e, 0x06054b50u), w16(e + 8, (uint32_t)z->count), w16(e + 10, (uint32_t)z->count);
    w32(e + 12, (uint32_t)z->dn), w32(e + 16, dir_at);
    write_bytes(path, z->buf, z->n + z->dn + 22);
}

static void check_kinds(void) {
    CHECK(sc3k_content_kind("My Town.sc3") == SC3K_CONTENT_CITY, ".sc3 is a city");
    CHECK(sc3k_content_kind("MY TOWN.SC3") == SC3K_CONTENT_CITY, "extensions match without case");
    CHECK(sc3k_content_kind("Alps.sct") == SC3K_CONTENT_TERRAIN, ".sct is a terrain");
    CHECK(sc3k_content_kind("Grid.st3") == SC3K_CONTENT_STARTER, ".st3 is a starter town");
    CHECK(sc3k_content_kind("Fire.SNR") == SC3K_CONTENT_SCENARIO, ".snr is a scenario");
    CHECK(sc3k_content_kind("Fire.ssc") == SC3K_CONTENT_SCRIPT, ".ssc is a scenario script");
    CHECK(sc3k_content_kind("Tower.bld") == SC3K_CONTENT_BUILDING, ".bld is a building");
    CHECK(sc3k_content_kind("readme.txt") == SC3K_CONTENT_NONE, "other types are not content");
    CHECK(sc3k_content_kind("sc3") == SC3K_CONTENT_NONE, "a name with no extension is not content");
    CHECK(sc3k_content_kind(NULL) == SC3K_CONTENT_NONE, "NULL is not content");
    char dir[PATH_MAX], tiny[8];
    CHECK(sc3k_content_dir("/u", SC3K_CONTENT_TERRAIN, dir, sizeof dir) &&
              !strcmp(dir, "/u/overlay/SC3K/Cities/Terrains"),
          "terrains go to the overlay's Cities/Terrains");
    CHECK(!sc3k_content_dir("/u", SC3K_CONTENT_NONE, dir, sizeof dir), "no folder for a non-content kind");
    CHECK(!sc3k_content_dir("/u", SC3K_CONTENT_KINDS, dir, sizeof dir), "no folder for an out-of-range kind");
    CHECK(!sc3k_content_dir("/u", SC3K_CONTENT_CITY, tiny, sizeof tiny), "a folder that does not fit is refused");
    CHECK(!sc3k_content_dir("", SC3K_CONTENT_CITY, dir, sizeof dir), "no folder without a user dir");
}

static void check_files(void) {
    sc3k_content_result_t r = {0};
    write_bytes(in(g_src, "Alpha.sc3"), "alpha", 5);
    sc3k_content_install(in(g_src, "Alpha.sc3"), g_user, g_game, &r);
    CHECK(r.installed[SC3K_CONTENT_CITY] == 1 && !r.already && !r.rejected, "a city installs");
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Alpha.sc3"), "alpha"), "the city lands in the overlay's Cities");
    CHECK(file_is(in(g_src, "Alpha.sc3"), "alpha"), "the source is copied, not moved");

    sc3k_content_install(in(g_src, "Alpha.sc3"), g_user, g_game, &r);
    CHECK(r.installed[SC3K_CONTENT_CITY] == 1 && r.already == 1, "the same bytes again are reported, not duplicated");
    CHECK(!exists(in(g_user, "overlay/SC3K/Cities/Alpha (2).sc3")), "an identical city makes no copy");

    write_bytes(in(g_src, "Alpha.sc3"), "other", 5);
    sc3k_content_install(in(g_src, "Alpha.sc3"), g_user, g_game, &r);
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Alpha.sc3"), "alpha"), "an installed city is never overwritten");
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Alpha (2).sc3"), "other"), "a different city of that name gets (2)");

    write_bytes(in(g_src, "Stock.sc3"), "mine", 4);
    sc3k_content_install(in(g_src, "Stock.sc3"), g_user, g_game, &r);
    CHECK(!exists(in(g_user, "overlay/SC3K/Cities/Stock.sc3")), "a stock city's name is not shadowed");
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Stock (2).sc3"), "mine"), "it installs beside the stock city");
    write_bytes(in(g_src, "Stock.sc3"), "stock", 5);
    const int before = r.already;
    sc3k_content_install(in(g_src, "Stock.sc3"), g_user, g_game, &r);
    CHECK(r.already == before + 1, "a copy of a stock city is already installed");

    memset(&r, 0, sizeof r);
    write_bytes(in(g_src, "notes.txt"), "hi", 2);
    sc3k_content_install(in(g_src, "notes.txt"), g_user, g_game, &r);
    sc3k_content_install(in(g_src, "missing.sc3"), g_user, g_game, &r);
    sc3k_content_install(NULL, g_user, g_game, &r);
    sc3k_content_install(in(g_src, "Alpha.sc3"), "", g_game, &r);
    CHECK(r.rejected == 4, "unknown types, missing files, NULL and no user dir are rejected");
    sc3k_content_install(in(g_src, "Alpha.sc3"), g_user, g_game, NULL);
    CHECK(1, "a NULL result is tolerated");

    memset(&r, 0, sizeof r);
    write_bytes(in(g_src, "T.sct"), "t", 1);
    write_bytes(in(g_src, "S.st3"), "s", 1);
    write_bytes(in(g_src, "N.snr"), "n", 1);
    write_bytes(in(g_src, "N.ssc"), "c", 1);
    write_bytes(in(g_src, "B.bld"), "b", 1);
    static const char *const names[] = {"T.sct", "S.st3", "N.snr", "N.ssc", "B.bld"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        sc3k_content_install(in(g_src, names[i]), g_user, NULL, &r);
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Terrains/T.sct"), "t"), "terrain routed");
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/StarterTowns/S.st3"), "s"), "starter town routed");
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Scenarios/N.snr"), "n"), "scenario routed");
    CHECK(file_is(in(g_user, "overlay/SC3K/Scripts/ENGLISH/N.ssc"), "c"), "scenario script routed");
    CHECK(file_is(in(g_user, "overlay/SC3K/Buildings/B.bld"), "b"), "building routed");
    CHECK(!r.rejected && !r.already, "all five kinds install without a game dir");
}

static void check_zip(void) {
    static zip_t z;
    memset(&z, 0, sizeof z);
    zip_add(&z, "Pack/Stored.sc3", "stored city", 0, 0, 0);
    zip_add(&z, "Pack/Maps/Deflated.sct", "deflated terrain deflated terrain deflated terrain", 1, 0, 0);
    zip_add(&z, "Pack/readme.txt", "ignored", 0, 0, 0);
    zip_add(&z, "__MACOSX/Pack/._Stored.sc3", "resource fork", 0, 0, 0);
    zip_add(&z, "../../../Escape.sc3", "escaped", 0, 0, 0);
    zip_add(&z, "C:\\Windows\\Back.sc3", "backslash", 0, 0, 0);
    zip_add(&z, "Pack/Locked.sc3", "encrypted", 0, 1, 0);
    zip_add(&z, "Pack/Bad.sc3", "bad checksum", 1, 0, 0xFFu);
    zip_write(&z, in(g_src, "pack.zip"));

    sc3k_content_result_t r = {0};
    sc3k_content_install(in(g_src, "pack.zip"), g_user, g_game, &r);
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Stored.sc3"), "stored city"), "a stored zip entry installs");
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Terrains/Deflated.sct"),
                  "deflated terrain deflated terrain deflated terrain"),
          "a deflated zip entry installs");
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Escape.sc3"), "escaped"), "a ../ entry installs by base name only");
    CHECK(!exists(in(g_root, "Escape.sc3")) && !exists(in(g_user, "Escape.sc3")), "nothing escapes the content folder");
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Back.sc3"), "backslash"), "a backslash path keeps its base name");
    CHECK(!exists(in(g_user, "overlay/SC3K/Cities/._Stored.sc3")), "AppleDouble twins are skipped");
    CHECK(!exists(in(g_user, "overlay/SC3K/Cities/Locked.sc3")), "encrypted entries are refused");
    CHECK(!exists(in(g_user, "overlay/SC3K/Cities/Bad.sc3")), "a checksum mismatch is refused");
    CHECK(r.installed[SC3K_CONTENT_CITY] == 3 && r.installed[SC3K_CONTENT_TERRAIN] == 1, "four entries installed");
    CHECK(r.rejected == 2, "the encrypted and the corrupt entry are counted");

    memset(&r, 0, sizeof r);
    memset(&z, 0, sizeof z);
    zip_add(&z, "readme.txt", "nothing useful", 0, 0, 0);
    zip_write(&z, in(g_src, "empty.zip"));
    sc3k_content_install(in(g_src, "empty.zip"), g_user, g_game, &r);
    CHECK(r.rejected == 1, "a zip with no content is rejected once");

    memset(&z, 0, sizeof z);
    zip_add(&z, "Cut.sc3", "truncated archive", 0, 0, 0);
    zip_write(&z, in(g_src, "cut.zip"));
    static uint8_t raw[8192];
    FILE *f = fopen(in(g_src, "cut.zip"), "rb");
    const size_t n = f ? fread(raw, 1, sizeof raw, f) : 0;
    if (f) fclose(f);
    int clean = 1;
    for (size_t cut = 0; cut < n; cut++) {
        write_bytes(in(g_src, "cut.zip"), raw, cut);
        sc3k_content_install(in(g_src, "cut.zip"), g_user, g_game, &r);
        clean &= !exists(in(g_user, "overlay/SC3K/Cities/Cut.sc3"));
    }
    CHECK(clean, "no truncation of a zip installs anything");
    /* The local header offset points past the end: the entry must be refused, not read. */
    memcpy(raw + n - 22 - 46 - 7 + 42, "\xff\xff\xff\x7f", 4);
    write_bytes(in(g_src, "cut.zip"), raw, n);
    sc3k_content_install(in(g_src, "cut.zip"), g_user, g_game, &r);
    CHECK(!exists(in(g_user, "overlay/SC3K/Cities/Cut.sc3")), "an out-of-range local header is refused");
}

static void check_folder(void) {
    mkdir(in(g_src, "Folder"), 0755);
    mkdir(in(g_src, "Folder/Inner"), 0755);
    write_bytes(in(g_src, "Folder/Top.sc3"), "top", 3);
    write_bytes(in(g_src, "Folder/Inner/Deep.bld"), "deep", 4);
    write_bytes(in(g_src, "Folder/.hidden.sc3"), "hidden", 6);
    write_bytes(in(g_src, "Folder/readme.txt"), "x", 1);
    write_bytes(in(g_root, "Outside.sc3"), "outside", 7);
    if (symlink(in(g_root, "Outside.sc3"), in(g_src, "Folder/Link.sc3")) != 0) exit(2);
    static zip_t z;
    memset(&z, 0, sizeof z);
    zip_add(&z, "Zipped.st3", "zipped", 1, 0, 0);
    zip_write(&z, in(g_src, "Folder/Inner/more.zip"));

    sc3k_content_result_t r = {0};
    sc3k_content_install(in(g_src, "Folder"), g_user, g_game, &r);
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/Top.sc3"), "top"), "a folder's city installs");
    CHECK(file_is(in(g_user, "overlay/SC3K/Buildings/Deep.bld"), "deep"), "a nested building installs");
    CHECK(file_is(in(g_user, "overlay/SC3K/Cities/StarterTowns/Zipped.st3"), "zipped"),
          "a zip inside a folder installs");
    CHECK(!exists(in(g_user, "overlay/SC3K/Cities/.hidden.sc3")), "dot files in a folder are skipped");
    CHECK(!exists(in(g_user, "overlay/SC3K/Cities/Link.sc3")), "symlinks in a folder are not followed");
    CHECK(!r.rejected, "a folder's other files are skipped silently");

    memset(&r, 0, sizeof r);
    mkdir(in(g_src, "Nothing"), 0755);
    sc3k_content_install(in(g_src, "Nothing"), g_user, g_game, &r);
    CHECK(r.rejected == 1, "a folder with no content is rejected once");
}

/* result.city names the one city a double-click in Finder means to play. */
static void check_lone_city(void) {
    sc3k_content_result_t r = {0};
    write_bytes(in(g_src, "Lone.sc3"), "lone", 4);
    sc3k_content_install(in(g_src, "Lone.sc3"), g_user, g_game, &r);
    CHECK(r.inputs == 1 && !strcmp(r.city, "Lone.sc3"), "one loose city names itself");
    memset(&r, 0, sizeof r);
    sc3k_content_install(in(g_src, "Lone.sc3"), g_user, g_game, &r);
    CHECK(r.already == 1 && !strcmp(r.city, "Lone.sc3"), "so does one that is already installed");
    memset(&r, 0, sizeof r);
    write_bytes(in(g_src, "Lone.sc3"), "changed", 7);
    sc3k_content_install(in(g_src, "Lone.sc3"), g_user, g_game, &r);
    CHECK(!strcmp(r.city, "Lone (2).sc3"), "a renamed copy names the file it became");
    memset(&r, 0, sizeof r);
    write_bytes(in(g_src, "Stock.sc3"), "stock", 5);
    sc3k_content_install(in(g_src, "Stock.sc3"), g_user, g_game, &r);
    CHECK(r.already == 1 && !strcmp(r.city, "Stock.sc3"), "a copy of a stock city names the stock city");

    sc3k_content_install(in(g_src, "Lone.sc3"), g_user, g_game, &r);
    CHECK(r.inputs == 2 && !r.city[0], "a second input clears it");
    memset(&r, 0, sizeof r);
    write_bytes(in(g_src, "Hill.sct"), "hill", 4);
    sc3k_content_install(in(g_src, "Hill.sct"), g_user, g_game, &r);
    CHECK(!r.city[0], "a terrain is not a city to open");
    memset(&r, 0, sizeof r);
    sc3k_content_install(in(g_src, "Gone.sc3"), g_user, g_game, &r);
    CHECK(r.rejected == 1 && !r.city[0], "a city that could not be read is not named");

    static zip_t z;
    memset(&z, 0, sizeof z);
    zip_add(&z, "Zipped City.sc3", "zipped city", 0, 0, 0);
    zip_write(&z, in(g_src, "one.zip"));
    memset(&r, 0, sizeof r);
    sc3k_content_install(in(g_src, "one.zip"), g_user, g_game, &r);
    CHECK(r.installed[SC3K_CONTENT_CITY] == 1 && !r.city[0], "a zip holding one city is installed, not opened");
    mkdir(in(g_src, "Folder.sc3"), 0755);
    write_bytes(in(g_src, "Folder.sc3/Inner.sc3"), "inner", 5);
    memset(&r, 0, sizeof r);
    sc3k_content_install(in(g_src, "Folder.sc3"), g_user, g_game, &r);
    CHECK(r.installed[SC3K_CONTENT_CITY] == 1 && !r.city[0], "nor is a folder, whatever its name");
}

static void check_summary(void) {
    char s[512];
    sc3k_content_result_t r = {0};
    sc3k_content_summary(&r, s, sizeof s);
    CHECK(s[0] == 0, "nothing to report gives an empty summary");
    r.installed[SC3K_CONTENT_CITY] = 2, r.installed[SC3K_CONTENT_TERRAIN] = 1;
    sc3k_content_summary(&r, s, sizeof s);
    CHECK(!strcmp(s, "Installed 2 cities, 1 terrain."), "counts use singular and plural nouns");
    r.already = 1, r.rejected = 3;
    sc3k_content_summary(&r, s, sizeof s);
    CHECK(strstr(s, "1 already installed.") && strstr(s, "3 could not be used"), "already and rejected are reported");
    memset(&r, 0, sizeof r);
    r.installed[SC3K_CONTENT_BUILDING] = 1;
    sc3k_content_summary(&r, s, sizeof s);
    CHECK(strstr(s, "Installed 1 building.") && strstr(s, "cannot place them"), "buildings carry the honest caveat");
    char tiny[12];
    sc3k_content_summary(&r, tiny, sizeof tiny);
    CHECK(strlen(tiny) == sizeof tiny - 1, "a short buffer is truncated, not overrun");
    sc3k_content_summary(NULL, s, sizeof s);
    CHECK(s[0] == 0, "a NULL result gives an empty summary");
}

int main(int argc, char **argv) {
    if (argc != 2 || !realpath(argv[1], g_root)) return fprintf(stderr, "usage: selftest_content <empty dir>\n"), 2;
    snprintf(g_user, sizeof g_user, "%s/user", g_root);
    snprintf(g_game, sizeof g_game, "%s/game", g_root);
    snprintf(g_src, sizeof g_src, "%s/src", g_root);
    mkdir(g_user, 0755), mkdir(g_game, 0755), mkdir(g_src, 0755);
    mkdir(in(g_game, "Cities"), 0755);
    write_bytes(in(g_game, "Cities/Stock.sc3"), "stock", 5);

    check_kinds();
    check_files();
    check_zip();
    check_folder();
    check_lone_city();
    check_summary();

    printf("selftest_content: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
