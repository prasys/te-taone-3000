#ifndef SC3K_AUTOSAVE_H
#define SC3K_AUTOSAVE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Guest-thread side: the game's own pause, speed and Save commands, run only from the message pump. */
void sc3k_autosave_mark_game_thread(void);
void sc3k_autosave_pump(void);
int sc3k_game_pause_toggle(void);
int sc3k_game_set_speed(int speed);

/* Thread 0: raises the once-a-second check flag; never touches guest memory. */
void sc3k_autosave_host_tick(void);

/* Any thread. Asks the game thread to load Cities\<file_name> with the game's own Load command once the
 * main menu is idle; over an open city only when replace is set, and then only between dialogs. 0 when
 * the name cannot be a guest path. */
int sc3k_game_open_city(const char *file_name, int replace);
/* Whether a city was open at the game thread's last check (at most a second old). */
int sc3k_game_city_open(void);
/* Any thread: that city's name without directory or ".sc3", in Windows-1252; "" when none or never saved. */
void sc3k_game_city_name(char *out, size_t n);

/* Any thread: the last autosave's result line, for the Settings panel. */
void sc3k_autosave_status(char *out, size_t n);

/* Any thread: the open city file's leaf ("Berlin.sc3"), latched on every pump call; "" when none or never saved. */
void sc3k_autosave_open_city(char *out, size_t n);

/* Milliseconds on a monotonic clock; selftests swap it for a scripted one. */
extern uint64_t (*sc3k_autosave_clock_ms)(void);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_AUTOSAVE_H */
