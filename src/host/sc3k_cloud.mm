/* iCloud Drive (or any synced folder) mirror of the player's cities. All sync work runs on one worker thread;
 * FSEvents only raises a flag. Plain POSIX writes inside Mobile Documents need no entitlement, and a file that is
 * not downloaded yet is detected with SF_DATALESS rather than read, because a read would block on the download. */
#import <CoreServices/CoreServices.h>
#import <Foundation/Foundation.h>

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "sc3k_autosave.h"
#include "sc3k_cloud.h"
#include "sc3k_cloud_sync.h"
#include "sc3k_config.h"

namespace {

constexpr uint64_t kMinGapMs = 2000;
constexpr uint64_t kRescanMs = 60000;
/* A file still being written (or downloaded) has no event to announce that it is ready. */
constexpr uint64_t kPendingRetryMs = 7000;
constexpr uint32_t kMinAgeS = 5;
constexpr const char *kIcloudRoot = "/Library/Mobile Documents/com~apple~CloudDocs";
constexpr const char *kIcloudLeaf = "/Te Taone 3000/Cities";

struct Service {
    pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
    pthread_t thread;
    bool running = false;
    bool stop = false;
    bool enabled = false;
    bool kick = false;
    bool override_dir = false;
    char local[PATH_MAX] = "";
    char cloud[PATH_MAX] = "";
    char icloud_root[PATH_MAX] = "";
    char manifest[PATH_MAX] = "";
    char status[128] = "Sync is off.";
    unsigned passes = 0;
};
Service g;

uint64_t mono_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

void set_status(const char *s) {
    pthread_mutex_lock(&g.mx);
    snprintf(g.status, sizeof g.status, "%s", s);
    pthread_mutex_unlock(&g.mx);
}

int mkdir_p(const char *path) {
    char buf[PATH_MAX];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(buf, 0755) != 0 && errno != EEXIST) return -1;
        *p = '/';
    }
    return mkdir(buf, 0755) != 0 && errno != EEXIST ? -1 : 0;
}

bool is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* A missing file counts as available so the core's ordinary error path reports it. */
int op_available(void *, const char *path) {
    struct stat st;
    return lstat(path, &st) != 0 || !(st.st_flags & SF_DATALESS);
}

/* Asked again right before each local write: the player may have opened the city since the pass began. */
int op_is_busy(void *, const char *leaf) {
    char open_leaf[256];
    sc3k_autosave_open_city(open_leaf, sizeof open_leaf);
    return open_leaf[0] && !strcasecmp(open_leaf, leaf);
}

void op_request_download(void *, const char *path) {
    @autoreleasepool {
        NSError *err = nil;
        NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
        [[NSFileManager defaultManager] startDownloadingUbiquitousItemAtURL:url error:&err];
    }
}

/* Runs on the FSEvents queue; only the flag and the signal cross over to the worker. */
void on_events(ConstFSEventStreamRef, void *, size_t n, void *paths, const FSEventStreamEventFlags *flags,
               const FSEventStreamEventId *) {
    constexpr FSEventStreamEventFlags kRescan =
        kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagUserDropped |
        kFSEventStreamEventFlagKernelDropped | kFSEventStreamEventFlagRootChanged;
    char **names = (char **)paths;
    bool hit = false;
    for (size_t i = 0; i < n && !hit; i++) {
        const char *slash = strrchr(names[i], '/');
        hit = (flags[i] & kRescan) || sc3k_sync_is_city_name(slash ? slash + 1 : names[i]);
    }
    if (hit) sc3k_cloud_kick();
}

dispatch_queue_t g_events_queue;

FSEventStreamRef open_stream() {
    CFStringRef dirs[2] = {CFStringCreateWithCString(NULL, g.local, kCFStringEncodingUTF8),
                           CFStringCreateWithCString(NULL, g.cloud, kCFStringEncodingUTF8)};
    CFArrayRef list = CFArrayCreate(NULL, (const void **)dirs, 2, &kCFTypeArrayCallBacks);
    FSEventStreamRef s = FSEventStreamCreate(NULL, on_events, NULL, list, kFSEventStreamEventIdSinceNow, 0.2,
                                             kFSEventStreamCreateFlagFileEvents);
    CFRelease(list);
    CFRelease(dirs[0]);
    CFRelease(dirs[1]);
    if (!s) return NULL;
    FSEventStreamSetDispatchQueue(s, g_events_queue);
    if (!FSEventStreamStart(s)) {
        FSEventStreamInvalidate(s);
        FSEventStreamRelease(s);
        return NULL;
    }
    return s;
}

void close_stream(FSEventStreamRef *s) {
    if (!*s) return;
    FSEventStreamStop(*s);
    FSEventStreamInvalidate(*s);
    FSEventStreamRelease(*s);
    *s = NULL;
}

/* Creates only our own leaf folders, and only once the iCloud Drive root itself exists. */
bool prepare_dirs(FSEventStreamRef *stream) {
    if (!g.override_dir && !is_dir(g.icloud_root)) {
        close_stream(stream);
        set_status("iCloud Drive is not available on this Mac");
        return false;
    }
    if (mkdir_p(g.local) != 0 || mkdir_p(g.cloud) != 0) {
        close_stream(stream);
        set_status("Couldn't create the city folders");
        fprintf(stderr, "[cloud] cannot create %s or %s: %s\n", g.local, g.cloud, strerror(errno));
        return false;
    }
    if (!*stream) *stream = open_stream();
    return true;
}

/* Returns whether a sooner retry is worth it. */
bool run_pass(FSEventStreamRef *stream) {
    if (!prepare_dirs(stream)) return false;
    sc3k_sync_cfg cfg = {};
    cfg.local_dir = g.local;
    cfg.cloud_dir = g.cloud;
    cfg.manifest_path = g.manifest;
    cfg.min_age_s = kMinAgeS;
    sc3k_sync_ops_default(&cfg.ops);
    cfg.ops.is_available = op_available;
    cfg.ops.request_download = op_request_download;
    cfg.ops.is_busy = op_is_busy;
    sc3k_sync_result res = {};
    @autoreleasepool {
        sc3k_sync_run(&cfg, &res);
    }
    char prev[sizeof g.status];
    sc3k_cloud_status(prev, sizeof prev);
    if (strcmp(prev, res.status)) fprintf(stderr, "[cloud] %s\n", res.status);
    if (res.errors) fprintf(stderr, "[cloud] %u error(s) in this pass\n", res.errors);
    pthread_mutex_lock(&g.mx);
    snprintf(g.status, sizeof g.status, "%s", res.status);
    g.passes++;
    pthread_mutex_unlock(&g.mx);
    return res.pending != 0;
}

/* A read that races a download fails with EDEADLK instead of stalling the worker. */
void *worker(void *) {
    setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_THREAD, IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
    FSEventStreamRef stream = NULL;
    bool applied = false;
    uint64_t last_pass = 0, next_rescan = 0;
    for (;;) {
        pthread_mutex_lock(&g.mx);
        while (!g.stop && g.enabled == applied) {
            const uint64_t now = mono_ms(), gate = last_pass + kMinGapMs;
            if (g.enabled && (g.kick || now >= next_rescan) && now >= gate) break;
            if (!g.enabled) {
                pthread_cond_wait(&g.cv, &g.mx);
                continue;
            }
            const uint64_t until = g.kick || next_rescan < gate ? gate : next_rescan;
            const uint64_t wait_ms = until > now ? until - now : 1;
            struct timespec ts = {(time_t)(wait_ms / 1000u), (long)(wait_ms % 1000u) * 1000000L};
            pthread_cond_timedwait_relative_np(&g.cv, &g.mx, &ts);
        }
        const bool stop = g.stop, en = g.enabled;
        g.kick = false;
        pthread_mutex_unlock(&g.mx);
        if (stop) break;
        applied = en;
        if (!en) {
            close_stream(&stream);
            set_status("Sync is off.");
            continue;
        }
        const bool retry = run_pass(&stream);
        last_pass = mono_ms();
        next_rescan = last_pass + (retry ? kPendingRetryMs : kRescanMs);
    }
    close_stream(&stream);
    return NULL;
}

} // namespace

int sc3k_cloud_start(const char *user_dir) {
    if (g.running || !user_dir || !user_dir[0]) return -1;
    const sc3k_config_t *c = sc3k_config_global();
    const char *home = getenv("HOME");
    g.override_dir = c->cloud_dir[0] != 0;
    snprintf(g.local, sizeof g.local, "%s/overlay/SC3K/Cities", user_dir);
    snprintf(g.manifest, sizeof g.manifest, "%s/cloud_sync_manifest.txt", user_dir);
    snprintf(g.icloud_root, sizeof g.icloud_root, "%s%s", home ? home : "", kIcloudRoot);
    if (g.override_dir)
        snprintf(g.cloud, sizeof g.cloud, "%s", c->cloud_dir);
    else
        snprintf(g.cloud, sizeof g.cloud, "%s%s", g.icloud_root, kIcloudLeaf);
    g.stop = false, g.kick = false;
    g.enabled = c->cloud_sync != 0;
    snprintf(g.status, sizeof g.status, "%s", g.enabled ? "Starting..." : "Sync is off.");
    g_events_queue = dispatch_queue_create("nz.tetaone.sc3k.cloud-events", DISPATCH_QUEUE_SERIAL);
    if (pthread_create(&g.thread, NULL, worker, NULL) != 0) return -1;
    g.running = true;
    return 0;
}

void sc3k_cloud_stop(void) {
    if (!g.running) return;
    pthread_mutex_lock(&g.mx);
    g.stop = true;
    pthread_cond_broadcast(&g.cv);
    pthread_mutex_unlock(&g.mx);
    pthread_join(g.thread, NULL);
    g.running = false;
}

void sc3k_cloud_set_enabled(int on) {
    pthread_mutex_lock(&g.mx);
    if (g.enabled != (on != 0) && on) snprintf(g.status, sizeof g.status, "Starting...");
    g.enabled = on != 0;
    pthread_cond_broadcast(&g.cv);
    pthread_mutex_unlock(&g.mx);
}

void sc3k_cloud_kick(void) {
    pthread_mutex_lock(&g.mx);
    g.kick = true;
    pthread_cond_broadcast(&g.cv);
    pthread_mutex_unlock(&g.mx);
}

void sc3k_cloud_status(char *out, size_t n) {
    if (!out || !n) return;
    pthread_mutex_lock(&g.mx);
    snprintf(out, n, "%s", g.status);
    pthread_mutex_unlock(&g.mx);
}

unsigned sc3k_cloud_passes(void) {
    pthread_mutex_lock(&g.mx);
    const unsigned n = g.passes;
    pthread_mutex_unlock(&g.mx);
    return n;
}
