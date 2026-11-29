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

/* Any thread: the last autosave's result line, for the Settings panel. */
void sc3k_autosave_status(char *out, size_t n);

/* Milliseconds on a monotonic clock; selftests swap it for a scripted one. */
extern uint64_t (*sc3k_autosave_clock_ms)(void);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_AUTOSAVE_H */
