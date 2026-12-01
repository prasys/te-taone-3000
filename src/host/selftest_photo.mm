/* Photo mode without a window: names, the never-overwrite store, and the real PNG path (encode on the photo
 * queue, write, read back through ImageIO). */
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "sc3k_autosave.h"
#include "sc3k_config.h"
#include "sc3k_photo.h"
#include "sc3k_runtime.h"

static int g_pass, g_fail;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        if (cond) {                                                                                                    \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                                                              \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

/* ---- link stubs: what the full host gets from main_macos.c and sc3k_autosave.c ---- */

static std::string g_user, g_city;
int sc3k_host_is_headless(void) {
    return 1;
}
const char *sc3k_user_dir(void) {
    return g_user.c_str();
}
void sc3k_game_city_name(char *out, size_t n) {
    snprintf(out, n, "%s", g_city.c_str());
}

static std::string read_file(const std::string &path) {
    NSData *d = [NSData dataWithContentsOfFile:@(path.c_str())];
    return d ? std::string((const char *)d.bytes, d.length) : std::string();
}

static std::vector<std::string> pngs_in(const std::string &dir) {
    std::vector<std::string> out;
    NSArray<NSString *> *names = [NSFileManager.defaultManager contentsOfDirectoryAtPath:@(dir.c_str()) error:nil];
    for (NSString *n in [names sortedArrayUsingSelector:@selector(compare:)])
        if ([n.pathExtension isEqualToString:@"png"]) out.push_back(n.UTF8String);
    return out;
}

static void test_dirs(void) {
    char out[128], tiny[16];
    CHECK(sc3k_photo_default_dir("/Users/kiri", out, sizeof out) &&
              !strcmp(out, "/Users/kiri/Pictures/Te T\xC4\x81one 3000"),
          "photos default to Pictures/Te Tāone 3000 (%s)", out);
    CHECK(!sc3k_photo_default_dir(nullptr, out, sizeof out) && !sc3k_photo_default_dir("", out, sizeof out) &&
              !sc3k_photo_default_dir("/Users/kiri", tiny, sizeof tiny),
          "no home, or a path that does not fit, is refused rather than cut short");
    CHECK(sc3k_photo_fallback_dir("/tmp/user", out, sizeof out) && !strcmp(out, "/tmp/user/Photos"),
          "the fallback is Photos in the user dir (%s)", out);
    CHECK(!sc3k_photo_fallback_dir("", out, sizeof out) && !sc3k_photo_fallback_dir("/tmp/user", tiny, 8),
          "the fallback is refused the same way");
}

static void test_names(void) {
    struct tm when = {};
    when.tm_year = 126, when.tm_mon = 11, when.tm_mday = 1, when.tm_hour = 21, when.tm_min = 30, when.tm_sec = 5;
    char out[192];
    sc3k_photo_file_stem(nullptr, &when, out, sizeof out);
    CHECK(!strcmp(out, "Te T\xC4\x81one 3000 2026-12-01 at 21.30.05"), "no city: the app's name and the time (%s)",
          out);
    sc3k_photo_file_stem("", &when, out, sizeof out);
    CHECK(!strcmp(out, "Te T\xC4\x81one 3000 2026-12-01 at 21.30.05"), "a never-saved city is named the same way");
    sc3k_photo_file_stem("Wellington", &when, out, sizeof out);
    CHECK(!strcmp(out, "Wellington 2026-12-01 at 21.30.05"), "the city leads the name (%s)", out);
    char later[192];
    when.tm_sec = 6;
    sc3k_photo_file_stem("Wellington", &when, later, sizeof later);
    when.tm_mday = 2, when.tm_hour = 0;
    char next_day[192];
    sc3k_photo_file_stem("Wellington", &when, next_day, sizeof next_day);
    CHECK(strcmp(out, later) < 0 && strcmp(later, next_day) < 0, "a city's photos sort by time");
    sc3k_photo_file_stem("Z\xFCrich", &when, out, sizeof out);
    CHECK(!strncmp(out, "Z\xC3\xBCrich 2026", 11), "Windows-1252 becomes UTF-8 (%s)", out);
    sc3k_photo_file_stem(" ..a/b:c\\d\x01\x85 ", &when, out, sizeof out);
    CHECK(!strncmp(out, "a-b-c-d-- 2026", 14), "separators, controls and a hiding dot never reach the name (%s)", out);
    sc3k_photo_file_stem(" . ", &when, out, sizeof out);
    CHECK(!strncmp(out, "Te T", 4), "a name with nothing usable falls back to the app's");
    std::string longname(400, '\xE9');
    sc3k_photo_file_stem(longname.c_str(), &when, out, sizeof out);
    CHECK(strlen(out) < 120 && [NSString stringWithUTF8String:out] != nil && strstr(out, " 2026-12-02 at 00.30.06"),
          "a long city is cut on a character boundary and keeps its time (%zu bytes)", strlen(out));
}

static void test_store(const std::string &tmp) {
    const std::string dir = tmp + "/a/b/Te T\xC4\x81one 3000";
    char p1[1024], p2[1024], p3[1024];
    CHECK(sc3k_photo_store(dir.c_str(), "Town at 1", "one", 3, p1, sizeof p1) && p1 == dir + "/Town at 1.png",
          "the folder is created and the photo stored (%s)", p1);
    CHECK(sc3k_photo_store(dir.c_str(), "Town at 1", "two!", 4, p2, sizeof p2) && p2 == dir + "/Town at 1 2.png",
          "a taken name gets a number (%s)", p2);
    CHECK(sc3k_photo_store(dir.c_str(), "Town at 1", "three", 5, p3, sizeof p3) && p3 == dir + "/Town at 1 3.png",
          "and the next one the next number");
    CHECK(read_file(p1) == "one" && read_file(p2) == "two!" && read_file(p3) == "three", "no photo was overwritten");
    char p4[1024] = "";
    const std::string blocked = std::string(p1) + "/sub";
    CHECK(!sc3k_photo_store(blocked.c_str(), "x", "data", 4, p4, sizeof p4) && errno != 0,
          "a folder that cannot exist stores nothing and says why (%s)", strerror(errno));
    CHECK(!sc3k_photo_store(dir.c_str(), "x", "data", 0, p4, sizeof p4) &&
              !sc3k_photo_store(dir.c_str(), "", "data", 4, p4, sizeof p4) &&
              !sc3k_photo_store("", "x", "data", 4, p4, sizeof p4) &&
              !sc3k_photo_store(dir.c_str(), "x", nullptr, 4, p4, sizeof p4),
          "empty arguments store nothing");
    char small[24];
    CHECK(!sc3k_photo_store(dir.c_str(), "y", "data", 4, small, sizeof small) && errno == ENAMETOOLONG &&
              pngs_in(dir).size() == 3,
          "a path that does not fit is refused before anything is created");
}

static uint8_t *known_pixels(int w, int h) {
    auto *px = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    for (int i = 0; i < w * h; i++) {
        px[i * 4 + 0] = (uint8_t)(i * 37 + 5);
        px[i * 4 + 1] = (uint8_t)(255 - i * 11);
        px[i * 4 + 2] = (uint8_t)(i * 91);
        px[i * 4 + 3] = (uint8_t)(i * 50);
    }
    return px;
}

/* Decodes with ImageIO into the same RGBA layout the presenter hands over. */
static bool decode_png(const std::string &path, int *w, int *h, std::vector<uint8_t> *rgba, bool *has_alpha) {
    NSURL *url = [NSURL fileURLWithPath:@(path.c_str())];
    CGImageSourceRef src = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
    CGImageRef img = src ? CGImageSourceCreateImageAtIndex(src, 0, nullptr) : nullptr;
    bool ok = false;
    if (img) {
        *w = (int)CGImageGetWidth(img), *h = (int)CGImageGetHeight(img);
        const CGImageAlphaInfo a = CGImageGetAlphaInfo(img);
        *has_alpha = a != kCGImageAlphaNone && a != kCGImageAlphaNoneSkipLast && a != kCGImageAlphaNoneSkipFirst;
        rgba->assign((size_t)*w * (size_t)*h * 4u, 0);
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(rgba->data(), (size_t)*w, (size_t)*h, 8, (size_t)*w * 4u, cs,
                                                 (CGBitmapInfo)kCGImageAlphaNoneSkipLast);
        if (ctx) {
            CGContextDrawImage(ctx, CGRectMake(0, 0, *w, *h), img);
            CGContextRelease(ctx);
            ok = true;
        }
        CGColorSpaceRelease(cs);
        CGImageRelease(img);
    }
    if (src) CFRelease(src);
    return ok;
}

static void test_png(const std::string &tmp) {
    sc3k_config_t *cfg = sc3k_config_global();
    sc3k_config_defaults(cfg);
    const std::string dir = tmp + "/Photos out";
    snprintf(cfg->photo_dir, sizeof cfg->photo_dir, "%s", dir.c_str());
    char shown[1024];
    sc3k_macos_photo_dir(shown, sizeof shown);
    CHECK(dir == shown, "SC3K_PHOTO_DIR / [photo] dir is the folder used");
    g_city = "Z\xFCrich";
    const int w = 5, h = 3;
    uint8_t *want = known_pixels(w, h);
    sc3k_macos_photo_save(known_pixels(w, h), w, h);
    sc3k_macos_photo_flush();
    std::vector<std::string> files = pngs_in(dir);
    CHECK(files.size() == 1 && files[0].rfind("Z\xC3\xBCrich 20", 0) == 0 && files[0].find(" at ") != std::string::npos,
          "one PNG named after the city and the time (%s)", files.empty() ? "none" : files[0].c_str());
    int gw = 0, gh = 0;
    bool alpha = true;
    std::vector<uint8_t> got;
    bool same = !files.empty() && decode_png(dir + "/" + files[0], &gw, &gh, &got, &alpha) && gw == w && gh == h;
    for (int i = 0; same && i < w * h; i++)
        same = !memcmp(&got[(size_t)i * 4], &want[(size_t)i * 4], 3);
    CHECK(same, "the PNG decodes to the exact pixels, %dx%d", gw, gh);
    CHECK(!alpha, "and carries no alpha channel");
    free(want);

    for (int i = 0; i < 3; i++)
        sc3k_macos_photo_save(known_pixels(w, h), w, h);
    sc3k_macos_photo_flush();
    CHECK(pngs_in(dir).size() == 4, "three more in the same moment are three more files (%zu)", pngs_in(dir).size());

    sc3k_macos_photo_save(nullptr, 0, 0);
    sc3k_macos_photo_save(known_pixels(1, 1), 0, 1);
    sc3k_macos_photo_flush();
    CHECK(pngs_in(dir).size() == 4, "no picture, or a senseless size, saves nothing");

    const std::string blocker = tmp + "/blocker";
    [@"file" writeToFile:@(blocker.c_str()) atomically:YES encoding:NSUTF8StringEncoding error:nil];
    snprintf(cfg->photo_dir, sizeof cfg->photo_dir, "%s/Pictures", blocker.c_str());
    g_city.clear();
    sc3k_macos_photo_save(known_pixels(w, h), w, h);
    sc3k_macos_photo_flush();
    files = pngs_in(g_user + "/Photos");
    CHECK(files.size() == 1 && files[0].rfind("Te T\xC4\x81one 3000 20", 0) == 0,
          "a folder that cannot be written falls back to Photos in the user dir (%s)",
          files.empty() ? "none" : files[0].c_str());

    cfg->photo_dir[0] = 0;
    sc3k_macos_photo_dir(shown, sizeof shown);
    const std::string want_default =
        std::string(NSHomeDirectory().fileSystemRepresentation) + "/Pictures/Te T\xC4\x81one 3000";
    CHECK(want_default == shown, "with no override the folder is in Pictures (%s)", shown);
}

int main(int argc, char **argv) {
    @autoreleasepool {
        const std::string tmp = argc > 1 ? argv[1] : ".";
        g_user = tmp + "/user";
        test_dirs();
        test_names();
        test_store(tmp);
        test_png(tmp);
        printf("selftest_photo: %d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
}
