#ifndef SC3K_PHOTO_H
#define SC3K_PHOTO_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SC3K_PHOTO_APP_NAME "Te T\xC4\x81one 3000"

/* Photo mode (Cmd+T) saves the game's own frame as a PNG; the screen is never captured.
 * "<home>/Pictures/Te Tāone 3000", and "<user_dir>/Photos" for when that cannot be written; 0 if it does not fit. */
int sc3k_photo_default_dir(const char *home, char *out, size_t n);
int sc3k_photo_fallback_dir(const char *user_dir, char *out, size_t n);

/* "<city> 2026-12-01 at 21.30.05" (the app's name when no city is open), from the guest's Windows-1252 name. */
void sc3k_photo_file_stem(const char *city, const struct tm *when, char *out, size_t n);

/* Writes "<dir>/<stem>.png", creating dir, or "<stem> 2.png" and up: an existing file is never replaced.
 * Returns 1 with the path written, 0 (errno set) when nothing was stored. */
int sc3k_photo_store(const char *dir, const char *stem, const void *bytes, size_t len, char *path, size_t n);

/* Thread 0 (main_macos.c): hands the presenter's frame to the writer below; nothing when photo mode is off. */
void sc3k_host_take_photo(void);
/* The Cmd+T press, from SDL or from the menu's key equivalent: both may report one press, which is one photo. */
void sc3k_host_photo_key(void);

/* sc3k_macos_photo.mm. save owns the malloc'd RGBA8 pixels (NULL reports "no picture yet") and writes them on
 * its own queue; flush waits for writes in flight, so quitting never truncates a photo. */
void sc3k_macos_photo_save(uint8_t *rgba, int w, int h);
void sc3k_macos_photo_flush(void);
void sc3k_macos_photo_show_in_finder(void);
/* The folder photos go to now: SC3K_PHOTO_DIR / [photo] dir, else the Pictures folder. */
void sc3k_macos_photo_dir(char *out, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_PHOTO_H */
