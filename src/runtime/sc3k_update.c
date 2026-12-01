#define _DARWIN_C_SOURCE
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "sc3k_update.h"

enum { VERSION_PARTS = 4, PART_DIGITS = 6, JSON_MAX_DEPTH = 32, BODY_MAX = 8192, NOTE_LINES = 6 };

static int parse_version(const char *s, long parts[VERSION_PARTS]) {
    memset(parts, 0, sizeof(long) * VERSION_PARTS);
    if (!s) return 0;
    if (*s == 'v' || *s == 'V') s++;
    for (int i = 0; i < VERSION_PARTS; i++) {
        int digits = 0;
        for (; isdigit((unsigned char)*s); s++, digits++)
            parts[i] = parts[i] * 10 + (*s - '0');
        if (digits < 1 || digits > PART_DIGITS) return 0;
        if (!*s) return 1;
        if (*s++ != '.') return 0;
    }
    return 0;
}

int sc3k_update_version_valid(const char *s) {
    long parts[VERSION_PARTS];
    return parse_version(s, parts);
}

int sc3k_update_compare(const char *a, const char *b) {
    long pa[VERSION_PARTS], pb[VERSION_PARTS];
    if (!parse_version(a, pa)) memset(pa, 0, sizeof pa);
    if (!parse_version(b, pb)) memset(pb, 0, sizeof pb);
    for (int i = 0; i < VERSION_PARTS; i++)
        if (pa[i] != pb[i]) return pa[i] < pb[i] ? -1 : 1;
    return 0;
}

sc3k_update_verdict_t sc3k_update_decide(const char *current, const char *latest, const char *skipped) {
    if (!sc3k_update_version_valid(current) || !sc3k_update_version_valid(latest)) return SC3K_UPDATE_NONE;
    if (sc3k_update_compare(latest, current) <= 0) return SC3K_UPDATE_NONE;
    if (sc3k_update_version_valid(skipped) && sc3k_update_compare(latest, skipped) <= 0) return SC3K_UPDATE_SKIPPED;
    return SC3K_UPDATE_AVAILABLE;
}

/* A clock set backwards must not silence the check for good, so a stamp in the future counts as due. */
int sc3k_update_due(int enabled, int64_t last_check, int64_t now) {
    if (!enabled) return 0;
    return last_check <= 0 || now < last_check || now - last_check >= SC3K_UPDATE_INTERVAL_S;
}

const char *sc3k_update_effective_version(const char *bundle, const char *override_version) {
    const int have = sc3k_update_version_valid(bundle);
    if (!sc3k_update_version_valid(override_version)) return have ? bundle : NULL;
    if (have && sc3k_update_compare(override_version, bundle) >= 0) return bundle;
    return override_version;
}

int sc3k_update_url_allowed(const char *url) {
    const size_t site = strlen(SC3K_UPDATE_SITE);
    if (!url || strncmp(url, SC3K_UPDATE_SITE, site) != 0 || strstr(url, "..")) return 0;
    for (const char *p = url + site; *p; p++)
        if (!isalnum((unsigned char)*p) && !strchr("._/-", *p)) return 0;
    return 1;
}

int sc3k_update_download_host_allowed(const char *host) {
    static const char suffix[] = ".githubusercontent.com";
    if (!host) return 0;
    if (!strcasecmp(host, "github.com")) return 1;
    const size_t n = strlen(host), s = sizeof suffix - 1;
    return n > s && !strcasecmp(host + n - s, suffix);
}

int sc3k_update_url(const sc3k_update_release_t *rel, sc3k_update_url_t kind, char *out, size_t cap) {
    static const char *const fmt[] = {
        SC3K_UPDATE_SITE "releases/tag/%s",
        SC3K_UPDATE_SITE "releases/download/%s/" SC3K_UPDATE_DMG_NAME,
        SC3K_UPDATE_SITE "releases/download/%s/" SC3K_UPDATE_DMG_NAME ".sha256",
    };
    if (!rel || !out || (unsigned)kind >= sizeof fmt / sizeof *fmt || !sc3k_update_version_valid(rel->tag)) return 0;
    const int k = snprintf(out, cap, fmt[kind], rel->tag);
    return k > 0 && (size_t)k < cap && sc3k_update_url_allowed(out);
}

int sc3k_update_parse_sha256(const char *text, size_t len, char *out) {
    if (!text || !out || len < 64 || len > SC3K_UPDATE_MAX_SHA_FILE) return 0;
    for (int i = 0; i < 64; i++) {
        if (!isxdigit((unsigned char)text[i])) return 0;
        out[i] = (char)tolower((unsigned char)text[i]);
    }
    out[64] = 0;
    return len == 64 || isspace((unsigned char)text[64]);
}

static int utf8_valid(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int extra = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : -1;
        if (extra < 0) return 0;
        for (p++; extra > 0; extra--, p++)
            if ((*p & 0xC0) != 0x80) return 0;
    }
    return 1;
}

/* Drops the bytes of a multi-byte character cut in half by a full buffer. */
static void utf8_trim(char *s) {
    size_t n = strlen(s), back = 0;
    while (back < n && back < 3 && ((unsigned char)s[n - 1 - back] & 0xC0) == 0x80)
        back++;
    if (back == n) return;
    const unsigned char lead = (unsigned char)s[n - 1 - back];
    const size_t want = lead < 0x80 ? 0 : (lead & 0xE0) == 0xC0 ? 1 : (lead & 0xF0) == 0xE0 ? 2 : 3;
    if (back < want) s[n - 1 - back] = 0;
}

/* Copies one markdown line as plain text: emphasis and code marks go, [text](url) keeps only its text. */
static size_t plain_line(const char *s, const char *end, char *out, size_t cap) {
    size_t n = 0;
    while (s < end && n + 1 < cap) {
        const char *close = *s == '[' ? memchr(s, ']', (size_t)(end - s)) : NULL;
        if (close && close + 1 < end && close[1] == '(') {
            const char *paren = memchr(close, ')', (size_t)(end - close));
            if (paren) {
                n += plain_line(s + 1, close, out + n, cap - n);
                s = paren + 1;
                continue;
            }
        }
        const unsigned char c = (unsigned char)*s++;
        if (c == '*' || c == '`' || c == 0x7F) continue;
        out[n++] = c < 0x20 ? ' ' : (char)c;
    }
    out[n] = 0;
    return n;
}

static int is_heading(const char *s) {
    return *s == '#';
}

static int is_whats_new(const char *s, const char *end) {
    while (s < end && (*s == '#' || *s == ' '))
        s++;
    static const char *const titles[] = {"what's new", "what\xE2\x80\x99s new", "whats new"};
    for (size_t i = 0; i < sizeof titles / sizeof *titles; i++) {
        const size_t n = strlen(titles[i]);
        if ((size_t)(end - s) >= n && !strncasecmp(s, titles[i], n)) return 1;
    }
    return 0;
}

/* The "What's new" section when the notes have one, else their first paragraph. */
void sc3k_update_summarize(const char *markdown, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!markdown) return;
    const char *start = NULL;
    for (const char *s = markdown; *s;) {
        const char *end = strchr(s, '\n');
        if (!end) end = s + strlen(s);
        const char *next = *end ? end + 1 : end;
        if (is_heading(s) && is_whats_new(s, end)) {
            start = next;
            break;
        }
        s = next;
    }
    const int section = start != NULL;
    size_t n = 0;
    int lines = 0;
    for (const char *s = start ? start : markdown; *s && lines < NOTE_LINES;) {
        const char *end = strchr(s, '\n');
        if (!end) end = s + strlen(s);
        const char *next = *end ? end + 1 : end;
        const char *e = end;
        while (s < e && isspace((unsigned char)*s))
            s++;
        while (e > s && isspace((unsigned char)e[-1]))
            e--;
        if (s == e) {
            if (!section && lines) break;
        } else if (is_heading(s)) {
            if (section) break;
        } else {
            const int bullet = e - s > 2 && (*s == '-' || *s == '*') && s[1] == ' ';
            char line[512];
            plain_line(bullet ? s + 2 : s, e, line, sizeof line);
            const int k = snprintf(out + n, cap - n, "%s%s%s", lines ? "\n" : "", bullet ? "\xE2\x80\xA2 " : "", line);
            if (k < 0 || (size_t)k >= cap - n) {
                utf8_trim(out);
                break;
            }
            n += (size_t)k;
            lines++;
        }
        s = next;
    }
    if (!utf8_valid(out)) out[0] = 0;
}

typedef struct {
    const char *p, *end;
    int depth;
} json_t;

static void skip_ws(json_t *j) {
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r'))
        j->p++;
}

static int take(json_t *j, char c) {
    skip_ws(j);
    if (j->p >= j->end || *j->p != c) return 0;
    j->p++;
    return 1;
}

static int peek(json_t *j) {
    skip_ws(j);
    return j->p < j->end ? (unsigned char)*j->p : -1;
}

static int literal(json_t *j, const char *word) {
    const size_t n = strlen(word);
    skip_ws(j);
    if ((size_t)(j->end - j->p) < n || memcmp(j->p, word, n) != 0) return 0;
    j->p += n;
    return 1;
}

static int hex4(json_t *j, unsigned *out) {
    if (j->end - j->p < 4) return 0;
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        const unsigned char c = (unsigned char)*j->p++;
        if (!isxdigit(c)) return 0;
        v = v * 16 + (unsigned)(isdigit(c) ? c - '0' : tolower(c) - 'a' + 10);
    }
    *out = v;
    return 1;
}

typedef struct {
    char *buf;
    size_t cap, n;
} sink_t;

static void put(sink_t *s, unsigned char c) {
    if (s->buf && s->n + 1 < s->cap) s->buf[s->n++] = (char)c;
}

static void put_utf8(sink_t *s, unsigned cp) {
    if (cp < 0x80) {
        put(s, (unsigned char)cp);
    } else if (cp < 0x800) {
        put(s, (unsigned char)(0xC0 | cp >> 6));
        put(s, (unsigned char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        put(s, (unsigned char)(0xE0 | cp >> 12));
        put(s, (unsigned char)(0x80 | (cp >> 6 & 0x3F)));
        put(s, (unsigned char)(0x80 | (cp & 0x3F)));
    } else {
        put(s, (unsigned char)(0xF0 | cp >> 18));
        put(s, (unsigned char)(0x80 | (cp >> 12 & 0x3F)));
        put(s, (unsigned char)(0x80 | (cp >> 6 & 0x3F)));
        put(s, (unsigned char)(0x80 | (cp & 0x3F)));
    }
}

static int escape(json_t *j, sink_t *s) {
    static const char from[] = "\"\\/bfnrt", to[] = "\"\\/\b\f\n\r\t";
    if (j->p >= j->end) return 0;
    const char c = *j->p++;
    const char *at = c ? strchr(from, c) : NULL;
    if (at) return put(s, (unsigned char)to[at - from]), 1;
    unsigned cp, lo;
    if (c != 'u' || !hex4(j, &cp)) return 0;
    if (cp >= 0xD800 && cp <= 0xDBFF) {
        if (j->end - j->p < 2 || j->p[0] != '\\' || j->p[1] != 'u') return 0;
        j->p += 2;
        if (!hex4(j, &lo) || lo < 0xDC00 || lo > 0xDFFF) return 0;
        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
        return 0;
    }
    /* A decoded NUL would end the C string early and hide whatever follows it. */
    put_utf8(s, cp ? cp : ' ');
    return 1;
}

/* Decodes into buf, truncating to cap while still validating the whole string; buf may be NULL to skip. */
static int string(json_t *j, char *buf, size_t cap) {
    sink_t s = {buf, cap, 0};
    if (!take(j, '"')) return 0;
    for (;;) {
        if (j->p >= j->end) return 0;
        const unsigned char c = (unsigned char)*j->p++;
        if (c == '"') break;
        if (c < 0x20) return 0;
        if (c != '\\') {
            put(&s, c);
        } else if (!escape(j, &s)) {
            return 0;
        }
    }
    if (buf && cap) {
        buf[s.n] = 0;
        utf8_trim(buf);
    }
    return 1;
}

typedef int (*member_fn)(json_t *j, const char *key, void *ud);
typedef int (*element_fn)(json_t *j, void *ud);

static int object(json_t *j, member_fn fn, void *ud) {
    if (!take(j, '{') || ++j->depth > JSON_MAX_DEPTH) return 0;
    if (!take(j, '}')) {
        do {
            char key[64];
            if (!string(j, key, sizeof key) || !take(j, ':') || !fn(j, key, ud)) return 0;
        } while (take(j, ','));
        if (!take(j, '}')) return 0;
    }
    j->depth--;
    return 1;
}

static int array(json_t *j, element_fn fn, void *ud) {
    if (!take(j, '[') || ++j->depth > JSON_MAX_DEPTH) return 0;
    if (!take(j, ']')) {
        do {
            if (!fn(j, ud)) return 0;
        } while (take(j, ','));
        if (!take(j, ']')) return 0;
    }
    j->depth--;
    return 1;
}

static int skip_value(json_t *j, void *ud);

static int skip_member(json_t *j, const char *key, void *ud) {
    (void)key;
    return skip_value(j, ud);
}

static int skip_value(json_t *j, void *ud) {
    (void)ud;
    const int c = peek(j);
    if (c == '{') return object(j, skip_member, NULL);
    if (c == '[') return array(j, skip_value, NULL);
    if (c == '"') return string(j, NULL, 0);
    if (c == 't') return literal(j, "true");
    if (c == 'f') return literal(j, "false");
    if (c == 'n') return literal(j, "null");
    const char *start = j->p;
    while (j->p < j->end && (isdigit((unsigned char)*j->p) || strchr("+-.eE", *j->p)))
        j->p++;
    return j->p > start;
}

static int boolean(json_t *j, int *out) {
    if (literal(j, "true")) return *out = 1, 1;
    if (literal(j, "false")) return *out = 0, 1;
    return 0;
}

typedef struct {
    char tag[SC3K_UPDATE_VERSION_MAX + 8];
    char body[BODY_MAX];
    int draft, dmg, sha;
} raw_release_t;

static int asset_member(json_t *j, const char *key, void *ud) {
    if (strcmp(key, "name") != 0) return skip_value(j, NULL);
    return string(j, ud, 64);
}

static int asset_element(json_t *j, void *ud) {
    raw_release_t *r = ud;
    char name[64] = "";
    if (!object(j, asset_member, name)) return 0;
    if (!strcmp(name, SC3K_UPDATE_DMG_NAME)) r->dmg = 1;
    if (!strcmp(name, SC3K_UPDATE_DMG_NAME ".sha256")) r->sha = 1;
    return 1;
}

static int release_member(json_t *j, const char *key, void *ud) {
    raw_release_t *r = ud;
    if (!strcmp(key, "tag_name")) return string(j, r->tag, sizeof r->tag);
    if (!strcmp(key, "draft")) return boolean(j, &r->draft);
    if (!strcmp(key, "body")) return literal(j, "null") || string(j, r->body, sizeof r->body);
    if (!strcmp(key, "assets")) return array(j, asset_element, r);
    return skip_value(j, NULL);
}

typedef struct {
    sc3k_update_release_t *best;
    int found;
} feed_t;

static int release_element(json_t *j, void *ud) {
    feed_t *feed = ud;
    raw_release_t r;
    r.tag[0] = r.body[0] = 0;
    r.draft = r.dmg = r.sha = 0;
    if (!object(j, release_member, &r)) return 0;
    const int tagged = (r.tag[0] == 'v' || r.tag[0] == 'V') && sc3k_update_version_valid(r.tag);
    if (r.draft || !tagged || strlen(r.tag) > SC3K_UPDATE_VERSION_MAX) return 1;
    if (feed->found && sc3k_update_compare(r.tag, feed->best->version) <= 0) return 1;
    sc3k_update_release_t *b = feed->best;
    snprintf(b->tag, sizeof b->tag, "%s", r.tag);
    snprintf(b->version, sizeof b->version, "%s", r.tag + 1);
    b->has_installer = r.dmg && r.sha;
    sc3k_update_summarize(r.body, b->notes, sizeof b->notes);
    feed->found = 1;
    return 1;
}

int sc3k_update_parse_feed(const char *json, size_t len, sc3k_update_release_t *out) {
    if (!json || !out || len == 0 || len > SC3K_UPDATE_MAX_FEED) return -1;
    memset(out, 0, sizeof *out);
    json_t j = {json, json + len, 0};
    feed_t feed = {out, 0};
    if (!array(&j, release_element, &feed)) return -1;
    skip_ws(&j);
    if (j.p != j.end) return -1;
    return feed.found;
}
