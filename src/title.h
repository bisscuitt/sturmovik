/* Title sequence: maybe_title_sequence 2f5e:2c44 (the hammer and sickle, the Su-25 strike and
 * the credits, with the title music). */
#ifndef SU_TITLE_H
#define SU_TITLE_H
#include <stdbool.h>
#include <stdint.h>

#include "platform.h"

typedef struct {
    int ticks;          /* headless: 256 Hz ticks per frame (default 6) */
    int32_t shot_at;    /* headless: stop at the first frame whose clock DS:e67f >= shot_at ... */
    const char *shot;   /* ... and write it here (then return as if a key was pressed) */
} title_opts;
extern title_opts g_title_opts;

/* Runs until a key is pressed (any key but Esc/Ctrl-C, which ask "exit to DOS?").
 * Returns false if the player chose to quit. Front-end fonts must be loaded (popup). */
bool title_sequence(framebuffer *fb);

#endif
