#ifndef SC3K_CLOUD_SYNC_H
#define SC3K_CLOUD_SYNC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mirrors *.sc3 city files between a local and a cloud directory. Never deletes, never reads guest memory;
 * safe from any single thread, no global state. */

#define SC3K_SYNC_MAX_CITIES 4096
#define SC3K_SYNC_TEMP_STALE_S 3600

/* Every callback gets `ud`. Paths are host paths. Return 0 on success unless noted. */
typedef struct {
    void *ud;
    int64_t (*now)(void *ud);                                       /* unix seconds */
    int (*is_available)(void *ud, const char *path);                /* 1 = bytes are local, 0 = not downloaded yet */
    void (*request_download)(void *ud, const char *path);           /* ask the cloud to materialise `path` */
    int (*copy_file)(void *ud, const char *src, const char *dst);   /* create `dst` (must not exist) with src's bytes */
    int (*rename_file)(void *ud, const char *from, const char *to); /* atomically replace `to` */
    int (*remove_file)(void *ud, const char *path);
    /* Atomically exchange two existing files; -1 with errno ENOTSUP/ENOSYS/EINVAL if the volume cannot. */
    int (*swap_file)(void *ud, const char *a, const char *b);
    /* Rename that fails with EEXIST instead of replacing `to`. */
    int (*rename_excl)(void *ud, const char *from, const char *to);
    /* 1 if the game has local city `leaf` open right now; asked again just before every local write. NULL = never. */
    int (*is_busy)(void *ud, const char *leaf);
} sc3k_sync_ops;

typedef struct {
    const char *local_dir;
    const char *cloud_dir;
    const char *manifest_path; /* outside both dirs; its directory must exist */
    uint32_t min_age_s;        /* files modified more recently than this are left for a later pass */
    sc3k_sync_ops ops;
} sc3k_sync_cfg;

typedef struct {
    uint32_t synced; /* cities known identical on both sides after this pass */
    uint32_t uploaded, downloaded, conflicts;
    uint32_t deferred_busy;     /* download or conflict held back because the game has the city open */
    uint32_t pending;           /* skipped: still being written, or not downloaded yet */
    uint32_t awaiting_download; /* subset of pending waiting on the cloud */
    uint32_t errors;
    int capped;      /* more than SC3K_SYNC_MAX_CITIES cities; the rest wait for a later pass */
    char status[96]; /* one line for a Settings panel */
} sc3k_sync_result;

/* Fill `ops` with the plain POSIX implementation (everything available, no download requests). */
void sc3k_sync_ops_default(sc3k_sync_ops *ops);

/* One pass. Returns -1 (status set) if arguments are invalid or a directory cannot be read, else 0. */
int sc3k_sync_run(const sc3k_sync_cfg *cfg, sc3k_sync_result *res);

/* 1 if `leaf` is a syncable city: *.sc3, not an autosave slot/temp, not hidden, not our own temp. */
int sc3k_sync_is_city_name(const char *leaf);

/* 1 if `leaf` is one of our in-flight copy temps. */
int sc3k_sync_is_temp_name(const char *leaf);

/* Write a fresh temp leaf name into `out`; the one place the temp naming scheme lives. 0 on success. */
int sc3k_sync_temp_name(char *out, size_t n);

#ifdef __cplusplus
}
#endif

#endif
