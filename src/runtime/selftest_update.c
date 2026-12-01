#define _DARWIN_C_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc3k_update.h"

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

static int parse(const char *json, sc3k_update_release_t *out) {
    return sc3k_update_parse_feed(json, strlen(json), out);
}

static void check_versions(void) {
    static const char *const good[] = {"0", "0.2", "v0.2", "V1.0", "0.3.0", "1.2.3.4", "10.20.30", "999999.0", "0.02"};
    static const char *const bad[] = {"",        "v",       ".",     "1.",     ".1",    "1..2",     "1.2.3.4.5",
                                      "0.3-rc1", "0.3b",    "v0.3 ", " 0.3",   "vv0.3", "1234567",  "0x10",
                                      "0.3+1",   "0.3.0\n", "-1.0",  "latest", "1,2",   "0.3/../x", "٠.٣"};
    for (size_t i = 0; i < sizeof good / sizeof *good; i++)
        CHECK(sc3k_update_version_valid(good[i]), good[i]);
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        CHECK(!sc3k_update_version_valid(bad[i]), bad[i]);
    CHECK(!sc3k_update_version_valid(NULL), "NULL version");

    CHECK(sc3k_update_compare("0.3", "0.2") == 1, "newer");
    CHECK(sc3k_update_compare("0.2", "0.3") == -1, "older");
    CHECK(sc3k_update_compare("0.3", "0.3") == 0, "equal");
    CHECK(sc3k_update_compare("v0.3", "0.3.0") == 0, "v prefix and trailing zero component are equal");
    CHECK(sc3k_update_compare("0.3.0.0", "0.3") == 0, "four components against two");
    CHECK(sc3k_update_compare("0.3.1", "0.3") == 1, "extra non-zero component is newer");
    CHECK(sc3k_update_compare("0.10", "0.9") == 1, "components compare as numbers, not text");
    CHECK(sc3k_update_compare("1.0", "0.99.99") == 1, "major outranks minor");
    CHECK(sc3k_update_compare("0.2", "v0.2.0.1") == -1, "fourth component counts");
    CHECK(sc3k_update_compare("bogus", "0.0") == 0, "invalid compares as zero");
}

static void check_decide_and_due(void) {
    CHECK(sc3k_update_decide("0.3.0", "0.4", "") == SC3K_UPDATE_AVAILABLE, "newer release prompts");
    CHECK(sc3k_update_decide("0.3.0", "0.3", "") == SC3K_UPDATE_NONE, "same release is up to date");
    CHECK(sc3k_update_decide("0.3.0", "0.2", "") == SC3K_UPDATE_NONE, "older release is up to date");
    CHECK(sc3k_update_decide("0.3.0", "0.4", "0.4") == SC3K_UPDATE_SKIPPED, "skipped version stays quiet");
    CHECK(sc3k_update_decide("0.3.0", "0.4", "0.4.0") == SC3K_UPDATE_SKIPPED, "skip matches across component counts");
    CHECK(sc3k_update_decide("0.3.0", "0.5", "0.4") == SC3K_UPDATE_AVAILABLE,
          "a release after the skipped one prompts");
    CHECK(sc3k_update_decide("0.3.0", "0.4", "0.9") == SC3K_UPDATE_SKIPPED, "skip covers everything up to it");
    CHECK(sc3k_update_decide("0.3.0", "0.4", "junk") == SC3K_UPDATE_AVAILABLE, "invalid skip is ignored");
    CHECK(sc3k_update_decide("0.3.0", "0.4", NULL) == SC3K_UPDATE_AVAILABLE, "NULL skip is ignored");
    CHECK(sc3k_update_decide("dev", "0.4", "") == SC3K_UPDATE_NONE, "unversioned build never prompts");
    CHECK(sc3k_update_decide(NULL, "0.4", "") == SC3K_UPDATE_NONE, "NULL current never prompts");
    CHECK(sc3k_update_decide("0.3.0", "0.4-rc1", "") == SC3K_UPDATE_NONE, "invalid latest never prompts");

    const int64_t now = 1800000000, day = SC3K_UPDATE_INTERVAL_S;
    CHECK(day == 86400, "interval is one day");
    CHECK(sc3k_update_due(1, 0, now), "never checked is due");
    CHECK(!sc3k_update_due(1, now, now), "just checked is not due");
    CHECK(!sc3k_update_due(1, now - day + 1, now), "one second short of a day is not due");
    CHECK(sc3k_update_due(1, now - day, now), "exactly a day is due");
    CHECK(sc3k_update_due(1, now - 30 * day, now), "a month is due");
    CHECK(sc3k_update_due(1, now + 5, now), "a stamp in the future is due");
    CHECK(sc3k_update_due(1, -7, now), "a negative stamp is due");
    CHECK(!sc3k_update_due(0, 0, now) && !sc3k_update_due(0, now - 30 * day, now), "disabled is never due");

    CHECK(!strcmp(sc3k_update_effective_version("0.3.0", NULL), "0.3.0"), "bundle version by default");
    CHECK(!strcmp(sc3k_update_effective_version("0.3.0", "0.1"), "0.1"), "override may lower");
    CHECK(!strcmp(sc3k_update_effective_version("0.3.0", "9.0"), "0.3.0"), "override may not raise");
    CHECK(!strcmp(sc3k_update_effective_version("0.3.0", "0.3"), "0.3.0"), "equal override keeps the bundle's");
    CHECK(!strcmp(sc3k_update_effective_version("0.3.0", "x"), "0.3.0"), "invalid override ignored");
    CHECK(!strcmp(sc3k_update_effective_version(NULL, "0.1"), "0.1"), "override stands in for a missing version");
    CHECK(!strcmp(sc3k_update_effective_version("dev", "0.1"), "0.1"), "override stands in for an invalid version");
    CHECK(sc3k_update_effective_version(NULL, NULL) == NULL, "no version at all");
    CHECK(sc3k_update_effective_version("dev", "nope") == NULL, "nothing valid at all");
}

static void check_urls(void) {
    sc3k_update_release_t r;
    memset(&r, 0, sizeof r);
    snprintf(r.tag, sizeof r.tag, "v0.4");
    char url[256];
    CHECK(sc3k_update_url(&r, SC3K_UPDATE_URL_PAGE, url, sizeof url) &&
              !strcmp(url, "https://github.com/prasys/te-taone-3000/releases/tag/v0.4"),
          "release page url");
    CHECK(sc3k_update_url(&r, SC3K_UPDATE_URL_DMG, url, sizeof url) &&
              !strcmp(url, "https://github.com/prasys/te-taone-3000/releases/download/v0.4/TeTaone3000-Installer.dmg"),
          "dmg url");
    CHECK(sc3k_update_url(&r, SC3K_UPDATE_URL_SHA256, url, sizeof url) &&
              !strcmp(url, "https://github.com/prasys/te-taone-3000/releases/download/v0.4/"
                           "TeTaone3000-Installer.dmg.sha256"),
          "checksum url");
    CHECK(!sc3k_update_url(&r, SC3K_UPDATE_URL_PAGE, url, 20), "url that does not fit is refused");
    CHECK(!sc3k_update_url(&r, (sc3k_update_url_t)7, url, sizeof url), "unknown url kind");
    CHECK(!sc3k_update_url(NULL, SC3K_UPDATE_URL_PAGE, url, sizeof url), "NULL release");
    snprintf(r.tag, sizeof r.tag, "v0.4/../../x");
    CHECK(!sc3k_update_url(&r, SC3K_UPDATE_URL_PAGE, url, sizeof url), "a tag that is not a version builds no url");

    static const char *const bad[] = {
        "http://github.com/prasys/te-taone-3000/releases",
        "https://github.com/prasys/te-taone-3000",
        "https://github.com/prasys/te-taone-3000/../../evil/repo",
        "https://github.com/prasys/te-taone-3000/releases?x=1",
        "https://github.com/prasys/te-taone-3000/releases#frag",
        "https://github.com/prasys/te-taone-3000/a%2e%2e/b",
        "https://github.com/prasys/te-taone-3000/a b",
        "https://github.com/prasys/te-taone-3000@evil.example/",
        "https://github.com/prasys/te-taone-3000.evil.example/",
        "https://github.com.evil.example/prasys/te-taone-3000/",
        "https://github.com/someone/te-taone-3000/releases",
        "https://evil.example/https://github.com/prasys/te-taone-3000/",
        "file:///etc/passwd",
        "",
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        CHECK(!sc3k_update_url_allowed(bad[i]), bad[i]);
    CHECK(!sc3k_update_url_allowed(NULL), "NULL url");
    CHECK(sc3k_update_url_allowed("https://github.com/prasys/te-taone-3000/releases"), "releases page allowed");

    CHECK(sc3k_update_download_host_allowed("github.com"), "github.com");
    CHECK(sc3k_update_download_host_allowed("release-assets.githubusercontent.com"), "asset host");
    CHECK(sc3k_update_download_host_allowed("objects.GitHubUserContent.com"), "asset host, any case");
    CHECK(!sc3k_update_download_host_allowed("githubusercontent.com.evil.example"), "suffix must end the host");
    CHECK(!sc3k_update_download_host_allowed("evilgithubusercontent.com"), "suffix must follow a dot");
    CHECK(!sc3k_update_download_host_allowed(".githubusercontent.com"), "bare suffix");
    CHECK(!sc3k_update_download_host_allowed("api.github.com.evil.example"), "lookalike host");
    CHECK(!sc3k_update_download_host_allowed("") && !sc3k_update_download_host_allowed(NULL), "empty host");
}

static void check_sha256(void) {
    static const char hex[] = "2EB98D1242C18B065C7D4A4660B18B2C3B5ABEDF8005AFA5FCE01DFCA8FF701E";
    static const char low[] = "2eb98d1242c18b065c7d4a4660b18b2c3b5abedf8005afa5fce01dfca8ff701e";
    char line[SC3K_UPDATE_MAX_SHA_FILE + 64], out[65];
    snprintf(line, sizeof line, "%s  TeTaone3000-Installer.dmg\n", hex);
    CHECK(sc3k_update_parse_sha256(line, strlen(line), out) && !strcmp(out, low), "shasum line, lowercased");
    CHECK(sc3k_update_parse_sha256(hex, 64, out) && !strcmp(out, low), "bare digest");
    CHECK(!sc3k_update_parse_sha256(hex, 63, out), "short digest");
    snprintf(line, sizeof line, "%sAB  file\n", hex);
    CHECK(!sc3k_update_parse_sha256(line, strlen(line), out), "digest longer than 64 digits");
    snprintf(line, sizeof line, "g%s", hex + 1);
    CHECK(!sc3k_update_parse_sha256(line, strlen(line), out), "non-hex digit");
    CHECK(!sc3k_update_parse_sha256("<html>Not Found</html>", 22, out), "an error page is not a digest");
    memset(line, 'a', sizeof line);
    CHECK(!sc3k_update_parse_sha256(line, SC3K_UPDATE_MAX_SHA_FILE + 1, out), "oversized checksum file");
    CHECK(!sc3k_update_parse_sha256(NULL, 64, out), "NULL text");
}

static void check_summary(void) {
    char out[640];
    sc3k_update_summarize("# Title\n\nIntro paragraph.\n\n## What's new in 0.4\n\n"
                          "- **Bold thing.** With a [link](https://example.com/x) and `code`.\n* Second\n\n"
                          "## What you need\n\n- A Mac\n",
                          out, sizeof out);
    CHECK(!strcmp(out, "\xE2\x80\xA2 Bold thing. With a link and code.\n\xE2\x80\xA2 Second"), "what's new section");
    sc3k_update_summarize("# Title\r\n\r\nFirst line\r\nsecond line.\r\n\r\nSecond paragraph.\r\n", out, sizeof out);
    CHECK(!strcmp(out, "First line\nsecond line."), "first paragraph when there is no what's new section");
    sc3k_update_summarize("## What you need\n\n- A Mac\n", out, sizeof out);
    CHECK(!strcmp(out, "\xE2\x80\xA2 A Mac"), "another 'What' heading is not the what's new section");
    sc3k_update_summarize("## What\xE2\x80\x99s new\n1\n2\n3\n4\n5\n6\n7\n8\n", out, sizeof out);
    CHECK(!strcmp(out, "1\n2\n3\n4\n5\n6"), "typographic apostrophe; capped at six lines");
    sc3k_update_summarize("", out, sizeof out);
    CHECK(out[0] == 0, "empty notes");
    sc3k_update_summarize(NULL, out, sizeof out);
    CHECK(out[0] == 0, "NULL notes");
    sc3k_update_summarize("tab\there \x01 bell\x7F.", out, sizeof out);
    CHECK(!strcmp(out, "tab here   bell."), "control characters never reach the dialog");
    sc3k_update_summarize("bad \xFF\xFE bytes", out, sizeof out);
    CHECK(out[0] == 0, "invalid UTF-8 yields no notes");
    sc3k_update_summarize("[unclosed link and ](half", out, sizeof out);
    CHECK(!strcmp(out, "[unclosed link and ](half"), "broken link syntax is kept as text");

    char small[12];
    sc3k_update_summarize("T\xC4\x81one T\xC4\x81one T\xC4\x81one", small, sizeof small);
    CHECK(strlen(small) < sizeof small, "summary fits a small buffer");
    char tiny[1] = {'x'};
    sc3k_update_summarize("abc", tiny, sizeof tiny);
    CHECK(tiny[0] == 0, "one-byte buffer is terminated");

    char big[4096];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = 0;
    sc3k_update_summarize(big, out, sizeof out);
    CHECK(strlen(out) < sizeof out, "an overlong line cannot overflow");
}

#define ASSETS                                                                                                         \
    "\"assets\":[{\"name\":\"TeTaone3000-Installer.dmg\",\"size\":1},"                                                 \
    "{\"name\":\"TeTaone3000-Installer.dmg.sha256\",\"browser_download_url\":\"https://evil.example/x\"}]"

static void check_feed(void) {
    sc3k_update_release_t r;

    CHECK(parse("[{\"tag_name\":\"v0.2\",\"draft\":false,\"prerelease\":true,"
                "\"html_url\":\"https://evil.example/\",\"body\":\"## What's new in 0.2\\n\\n- One \\u00e9\\n\"," ASSETS
                "},{\"tag_name\":\"v0.1\",\"draft\":false,\"prerelease\":true,\"body\":null,\"assets\":[]}]",
                &r) == 1,
          "two releases parse");
    CHECK(!strcmp(r.version, "0.2") && !strcmp(r.tag, "v0.2"), "newest release, v prefix stripped");
    CHECK(r.has_installer == 1, "installer and checksum attached");
    CHECK(!strcmp(r.notes, "\xE2\x80\xA2 One \xC3\xA9"), "notes summary decodes escapes");

    CHECK(parse("[{\"tag_name\":\"v0.1\"},{\"tag_name\":\"v0.10\"},{\"tag_name\":\"v0.9.5\"}]", &r) == 1 &&
              !strcmp(r.version, "0.10"),
          "highest version wins whatever the order");
    CHECK(r.has_installer == 0 && r.notes[0] == 0, "no assets and no notes");
    CHECK(parse("[{\"tag_name\":\"v0.3\",\"assets\":[{\"name\":\"TeTaone3000-Installer.dmg\"}]}]", &r) == 1 &&
              r.has_installer == 0,
          "an installer without its checksum is not offered for download");

    CHECK(parse("[{\"tag_name\":\"v0.9\",\"draft\":true},{\"tag_name\":\"v0.2\",\"draft\":false}]", &r) == 1 &&
              !strcmp(r.version, "0.2"),
          "draft ignored");
    CHECK(parse("[{\"tag_name\":\"v0.9-rc1\"},{\"tag_name\":\"v0.9-beta\"},{\"tag_name\":\"v0.9.0+1\"},"
                "{\"tag_name\":\"0.9\"},{\"tag_name\":\"nightly\"},{\"tag_name\":\"v0.2\"}]",
                &r) == 1 &&
              !strcmp(r.version, "0.2"),
          "pre-release, build-suffixed, unprefixed and named tags ignored");
    CHECK(parse("[{\"tag_name\":\"v0.9\",\"prerelease\":true}]", &r) == 1 && !strcmp(r.version, "0.9"),
          "GitHub's prerelease flag alone does not hide a release");
    CHECK(parse("[{\"tag_name\":\"v0.9-rc1\",\"prerelease\":true},{\"tag_name\":\"v1.0\",\"draft\":true}]", &r) == 0,
          "only pre-release tags and drafts: nothing eligible");
    CHECK(parse("[]", &r) == 0 && parse(" [ ] \n", &r) == 0, "empty feed");
    CHECK(parse("[{}]", &r) == 0, "release without a tag");
    CHECK(parse("[{\"tag_name\":\"v1.2.3.4.5.6.7.8.9.10.11.12.13.14.15.16.17.18.19\"}]", &r) == 0,
          "overlong tag is not truncated into a valid one");
    CHECK(parse("[{\"tag_name\":\"v0.\\u0033\"}]", &r) == 1 && !strcmp(r.version, "0.3"), "escaped tag decodes");
    CHECK(parse("[{\"tag_name\":\"v0.3\\u0000.9\"}]", &r) == 0, "escaped NUL cannot hide a suffix");
    CHECK(parse("[{\"tag_name\":\"v0.3\",\"tag_name\":\"v0.3-rc1\"}]", &r) == 0, "last duplicate key wins");
    CHECK(parse("[{\"tag_name\":\"v0.3\",\"body\":\"\\ud83c\\udf89 party\",\"x\":[1,-2.5e3,{\"y\":[]},null,true]}]",
                &r) == 1 &&
              !strcmp(r.notes, "\xF0\x9F\x8E\x89 party"),
          "surrogate pair and nested unknown values");

    static const char *const malformed[] = {
        "",
        "   ",
        "null",
        "{\"message\":\"Not Found\",\"status\":\"404\"}",
        "{\"tag_name\":\"v9.9\"}",
        "[",
        "[{\"tag_name\":\"v9.9\"}",
        "[{\"tag_name\":\"v9.9\"}]]",
        "[{\"tag_name\":\"v9.9\"}] trailing",
        "[{\"tag_name\":\"v9.9\"},]",
        "[{\"tag_name\":\"v9.9\",}]",
        "[{\"tag_name\":v9.9}]",
        "[{\"tag_name\":9.9}]",
        "[{\"tag_name\":null}]",
        "[{\"tag_name\":[\"v9.9\"]}]",
        "[{\"tag_name\":\"v9.9}]",
        "[{tag_name:\"v9.9\"}]",
        "[{\"tag_name\" \"v9.9\"}]",
        "[\"v9.9\"]",
        "[[{\"tag_name\":\"v9.9\"}]]",
        "[{\"tag_name\":\"v9.9\",\"draft\":\"false\"}]",
        "[{\"tag_name\":\"v9.9\",\"draft\":0}]",
        "[{\"tag_name\":\"v9.9\",\"body\":7}]",
        "[{\"tag_name\":\"v9.9\",\"assets\":{}}]",
        "[{\"tag_name\":\"v9.9\",\"assets\":[\"x\"]}]",
        "[{\"tag_name\":\"v9.9\",\"assets\":[{\"name\":1}]}]",
        "[{\"tag_name\":\"v9.9\",\"body\":\"bad \\q escape\"}]",
        "[{\"tag_name\":\"v9.9\",\"body\":\"bad \\u12G4\"}]",
        "[{\"tag_name\":\"v9.9\",\"body\":\"lone \\ud83c high\"}]",
        "[{\"tag_name\":\"v9.9\",\"body\":\"lone \\udf89 low\"}]",
        "[{\"tag_name\":\"v9.9\",\"body\":\"raw\nnewline\"}]",
        "[{\"tag_name\":\"v9.9\",\"x\":tru}]",
        "[{\"tag_name\":\"v9.9\",\"x\":}]",
        "<!DOCTYPE html><html>captive portal</html>",
    };
    for (size_t i = 0; i < sizeof malformed / sizeof *malformed; i++)
        CHECK(parse(malformed[i], &r) == -1, malformed[i]);
    CHECK(sc3k_update_parse_feed(NULL, 4, &r) == -1, "NULL feed");
    CHECK(sc3k_update_parse_feed("[]", 2, NULL) == -1, "NULL out");
    CHECK(sc3k_update_parse_feed("[{\"tag_name\":\"v9.9\"}]GARBAGE", 21, &r) == 1, "length bounds the parse");
    CHECK(sc3k_update_parse_feed("[{\"tag_name\":\"v9.9\"}]", 20, &r) == -1, "truncated feed");

    char deep[200];
    size_t n = 0;
    n += (size_t)snprintf(deep + n, sizeof deep - n, "[{\"x\":");
    for (int i = 0; i < 40; i++)
        deep[n++] = '[';
    for (int i = 0; i < 40; i++)
        deep[n++] = ']';
    snprintf(deep + n, sizeof deep - n, "}]");
    CHECK(parse(deep, &r) == -1, "nesting deeper than the limit is refused");
}

static void check_big_feed(void) {
    sc3k_update_release_t r;
    const size_t cap = (size_t)SC3K_UPDATE_MAX_FEED + 64;
    char *big = malloc(cap);
    if (!big) {
        CHECK(0, "malloc");
        return;
    }
    static const char head[] = "[{\"tag_name\":\"v9.9\",\"body\":\"", tail[] = "\"}]";
    const size_t fill = (size_t)SC3K_UPDATE_MAX_FEED - (sizeof head - 1) - (sizeof tail - 1);
    memcpy(big, head, sizeof head - 1);
    memset(big + sizeof head - 1, 'a', fill + 1);
    memcpy(big + sizeof head - 1 + fill, tail, sizeof tail - 1);
    CHECK(sc3k_update_parse_feed(big, SC3K_UPDATE_MAX_FEED, &r) == 1 && !strcmp(r.version, "9.9"),
          "a feed exactly at the cap parses, its long body truncated");
    CHECK(strlen(r.notes) < sizeof r.notes, "long body stays inside the notes buffer");
    memcpy(big + sizeof head + fill, tail, sizeof tail - 1);
    CHECK(sc3k_update_parse_feed(big, (size_t)SC3K_UPDATE_MAX_FEED + 1, &r) == -1, "one byte over the cap is refused");
    CHECK(sc3k_update_parse_feed(big, (size_t)1 << 40, &r) == -1, "absurd length is refused");
    free(big);
}

int main(void) {
    check_versions();
    check_decide_and_due();
    check_urls();
    check_sha256();
    check_summary();
    check_feed();
    check_big_feed();
    printf("selftest_update: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
