/* Platform layer: 320x200 8-bit indexed framebuffer, palette, input, timing. */
#ifndef SU_PLATFORM_H
#define SU_PLATFORM_H
#include <stdbool.h>
#include <stdint.h>

#define SCREEN_W 320
#define SCREEN_H 200

typedef struct {
    uint8_t pixels[SCREEN_W * SCREEN_H]; /* "VGA mode 13h" */
    uint8_t palette[256 * 3];            /* 8-bit RGB */
} framebuffer;

/* headless: no window; frames can be dumped with plat_screenshot(). */
int plat_init(const char *title, int scale, bool headless);
void plat_shutdown(void);
void plat_present(const framebuffer *fb);
bool plat_poll(int *key_out); /* false when quit requested; *key_out = SDL keycode or 0 */
/* Same, but *key_out is a DOS/BIOS-style code as the original's kbd_get_key returns it:
 * ASCII for printable keys (shift applied), 0x0d Enter, 0x1b Esc, 0x08 Backspace, 0x03 Ctrl-C,
 * scancode<<8 for extended keys (0x4800 Up, 0x5000 Down, 0x4b00 Left, 0x4d00 Right, 0x4900 PgUp,
 * 0x5100 PgDn, 0x4700 Home, 0x4f00 End, 0x4a00 keypad -, 0x4e00 keypad +). 0 = none. */
bool plat_poll_dos(int *key_out);
/* In-flight keyboard (kbd_get_key_nowait 2cc5:000b): F1..F10 and the cursor/keypad block
 * (PC scancodes 0x3b..0x53) give scancode<<8 | (ctrl ? 1 : shift ? 2 : 0); other keys their ASCII
 * code (shift applied, ctrl-letter = 1..26). Key repeats are delivered like the typematic
 * repeat the original's INT 9 handler sees. Gamepad buttons arrive as keys too (see
 * platform_sdl.c). 0 = none pending. Returns false when quit was requested. */
bool plat_poll_game(int *key_out);
/* first connected gamepad (or joystick): left stick x/y in -32768..32767 (y positive = down /
 * stick pulled back... SDL convention: positive = down). False if none is connected. */
bool plat_pad_axes(int *x, int *y);
/* Pad extras for flight: right stick (look, dead-zoned), triggers 0..32767 (throttle up/down);
 * for a plain joystick with a throttle lever, *throttle_abs = 0..100 %, else -1.
 * False if no pad/joystick is connected. Axes, inversion, dead zones, curves and the throttle
 * mode come from the settings ([gamepad]/[joystick], controls.h). */
bool plat_pad_extra(int *look_x, int *look_y, int *throttle_up, int *throttle_down, int *throttle_abs);
/* true: *throttle_abs is an absolute throttle setting (throttle = absolute); false: the lever
 * is followed in steps (the default) */
bool plat_pad_throttle_absolute(void);
int plat_pad_throttle_step_ms(void); /* stepped throttle: ms per 5 % step (default 100) */
/* Button layout for plat_poll_game: menu (arrows/Enter/Esc) while a modal menu or pause waits,
 * flight otherwise. The front end's plat_poll_dos always uses the menu layout. */
void plat_set_pad_menu(bool menu);
uint64_t plat_ticks_ms(void);
void plat_delay(uint32_t ms);
int plat_screenshot(const framebuffer *fb, const char *png_or_ppm_path);

#endif
