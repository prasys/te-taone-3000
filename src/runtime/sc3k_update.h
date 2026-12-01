#ifndef SC3K_UPDATE_H
#define SC3K_UPDATE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Update-check policy with no AppKit and no networking: the host fetches bytes, this decides what they mean.
 * Everything arriving from the network is untrusted, so only digits-and-dots versions leave this module and
 * every URL is built here from such a version rather than copied out of the response. */

#define SC3K_UPDATE_FEED_URL "https://api.github.com/repos/prasys/te-taone-3000/releases?per_page=10"
#define SC3K_UPDATE_SITE "https://github.com/prasys/te-taone-3000/"
#define SC3K_UPDATE_DMG_NAME "TeTaone3000-Installer.dmg"

enum {
    SC3K_UPDATE_MAX_FEED = 1024 * 1024,
    SC3K_UPDATE_MAX_SHA_FILE = 4096,
    SC3K_UPDATE_VERSION_MAX = 24,
    SC3K_UPDATE_INTERVAL_S = 24 * 60 * 60,
};

typedef enum { SC3K_UPDATE_NONE = 0, SC3K_UPDATE_AVAILABLE, SC3K_UPDATE_SKIPPED } sc3k_update_verdict_t;
typedef enum { SC3K_UPDATE_URL_PAGE = 0, SC3K_UPDATE_URL_DMG, SC3K_UPDATE_URL_SHA256 } sc3k_update_url_t;

typedef struct {
    char version[SC3K_UPDATE_VERSION_MAX]; /* digits and dots, no leading v */
    char tag[SC3K_UPDATE_VERSION_MAX + 1]; /* as published, e.g. v0.2 */
    int has_installer;                     /* the DMG and its .sha256 are both attached */
    char notes[640];                       /* plain-text summary of the release notes, valid UTF-8 */
} sc3k_update_release_t;

/* 1 when s is [v]N(.N){0,3} with at most six digits per component. */
int sc3k_update_version_valid(const char *s);
/* -1, 0 or 1; missing components count as zero, so 0.3 equals 0.3.0. Invalid strings compare as 0.0. */
int sc3k_update_compare(const char *a, const char *b);
/* The newest eligible release in a GitHub releases array: 1 found, 0 none, -1 malformed or oversized.
 * Drafts and tags that are not strictly v<digits.dots> are ignored; GitHub's prerelease flag is not, because
 * the project publishes every release with it set. */
int sc3k_update_parse_feed(const char *json, size_t len, sc3k_update_release_t *out);
void sc3k_update_summarize(const char *markdown, char *out, size_t cap);
sc3k_update_verdict_t sc3k_update_decide(const char *current, const char *latest, const char *skipped);
int sc3k_update_due(int enabled, int64_t last_check, int64_t now);
/* SC3K_UPDATE_VERSION may stand in for a missing bundle version or lower a real one, never raise it. */
const char *sc3k_update_effective_version(const char *bundle, const char *override_version);
int sc3k_update_url(const sc3k_update_release_t *rel, sc3k_update_url_t kind, char *out, size_t cap);
/* Only https URLs under SC3K_UPDATE_SITE made of plain path characters are ever opened or fetched. */
int sc3k_update_url_allowed(const char *url);
/* Release downloads redirect from github.com to GitHub's asset host. */
int sc3k_update_download_host_allowed(const char *host);
/* The first token of a shasum line, lowercased into out[65]. */
int sc3k_update_parse_sha256(const char *text, size_t len, char *out);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_UPDATE_H */
