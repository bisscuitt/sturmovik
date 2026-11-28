/* Keyboard front end for the UI screens (the original's kbd_get_key / wait_key_ctrlc 2f5e:0e10).
 *
 * Keys are DOS/BIOS-style codes (see plat_poll_dos). In interactive mode they come from SDL; in
 * headless mode they come from a script (--keys). When a headless screen asks for a key and the
 * script is exhausted, the current frame is written to the --shot file and the program exits:
 * this captures exactly the frame the original shows while it waits for input. */
#ifndef SU_INPUT_H
#define SU_INPUT_H
#include <stdbool.h>

#include "platform.h"

enum {
    KEY_CTRL_C = 0x03,
    KEY_BS = 0x08,
    KEY_ENTER = 0x0d,
    KEY_ESC = 0x1b,
    KEY_HOME = 0x4700,
    KEY_UP = 0x4800,
    KEY_PGUP = 0x4900,
    KEY_KPMINUS = 0x4a00,
    KEY_LEFT = 0x4b00,
    KEY_RIGHT = 0x4d00,
    KEY_KPPLUS = 0x4e00,
    KEY_END = 0x4f00,
    KEY_DOWN = 0x5000,
    KEY_PGDN = 0x5100,
};

/* script: comma separated tokens: a single character, a quoted "text" (one key per char), or a
 * name: Enter Esc BS Up Down Left Right PgUp PgDn Home End KpMinus KpPlus Comma.
 * A token "*N" repeats the previous key N more times. shot: PPM path written on exhaustion. */
void input_init(framebuffer *fb, bool interactive, const char *script, const char *shot);
bool input_interactive(void);
/* Present the frame and block for a key (Ctrl-C quits, as the original's exit prompt would). */
int input_wait_key(void);
/* Present the frame and return a pending key or 0. In headless mode, returns the next scripted
 * key, or (exhausted) captures and exits like input_wait_key. */
int input_poll_key(void);
void input_flush(void);
void input_present(void);
/* Milliseconds since start; in headless mode a fake clock advanced by input_poll_key. */
unsigned input_ticks_ms(void);
/* Write the frame to the shot file now (if any). */
void input_snapshot(void);

#endif
