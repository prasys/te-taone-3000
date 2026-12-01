#ifndef SC3K_CONTENT_H
#define SC3K_CONTENT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Installs player-supplied cities, terrains, scenarios and buildings into the user overlay
 * (<user>/overlay/SC3K/...), which the guest reads ahead of the bundled game folder. Host files only:
 * nothing here touches guest memory, so it is safe on thread 0. */
typedef enum {
    SC3K_CONTENT_NONE = 0,
    SC3K_CONTENT_CITY,
    SC3K_CONTENT_TERRAIN,
    SC3K_CONTENT_STARTER,
    SC3K_CONTENT_SCENARIO,
    SC3K_CONTENT_SCRIPT,
    SC3K_CONTENT_BUILDING,
    SC3K_CONTENT_KINDS
} sc3k_content_kind_t;

typedef struct sc3k_content_result {
    int installed[SC3K_CONTENT_KINDS];
    int already;  /* byte-identical to a file that is already there */
    int rejected; /* unknown type, unreadable, too large, corrupt, or a folder/zip with nothing usable */
    int inputs;   /* paths handed to sc3k_content_install */
    /* File name in Cities when the whole batch is one loose .sc3 that is installed (or was already):
     * the city a double-click in Finder means to play. Empty otherwise. */
    char city[256];
} sc3k_content_result_t;

sc3k_content_kind_t sc3k_content_kind(const char *name);
/* The overlay folder one kind installs into; 0 when it does not fit. */
int sc3k_content_dir(const char *user_dir, sc3k_content_kind_t kind, char *out, size_t n);
/* path is a content file, a .zip of them or a folder of either. Adds to *r; never overwrites a file. */
void sc3k_content_install(const char *path, const char *user_dir, const char *game_dir, sc3k_content_result_t *r);
/* One or two plain sentences for the player; empty when *r records nothing. */
void sc3k_content_summary(const sc3k_content_result_t *r, char *out, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_CONTENT_H */
