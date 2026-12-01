#ifndef SC3K_CLOUD_H
#define SC3K_CLOUD_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mirrors <user>/overlay/SC3K/Cities with the cloud folder on one worker thread that never touches guest
 * memory or the guest and bridge locks. Only start and stop belong to main(); the rest is safe from any thread. */

/* Reads sc3k_config_global() (cloud_sync, cloud_dir) once, then idles or syncs. 0 on success. */
int sc3k_cloud_start(const char *user_dir);

/* Waits for a running pass, tears down the file-event stream and joins the worker. */
void sc3k_cloud_stop(void);

/* Live toggle. Disabling stops all mirroring and the file-event stream; nothing is deleted anywhere. */
void sc3k_cloud_set_enabled(int on);

/* Ask for a pass soon (passes are at least ~2 s apart). */
void sc3k_cloud_kick(void);

/* The last result line for the Settings panel. */
void sc3k_cloud_status(char *out, size_t n);

/* Completed passes, so a test can tell "nothing triggered" from "nothing changed". */
unsigned sc3k_cloud_passes(void);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_CLOUD_H */
