/* Platform layer: 320x200 8-bit indexed framebuffer, palette, input, timing. */
#ifndef SU_PLATFORM_H
#define SU_PLATFORM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SCREEN_W 320
#define SCREEN_H 200

typedef struct {
    uint8_t pixels[SCREEN_W * SCREEN_H]; /* "VGA mode 13h" */
    uint8_t palette[256 * 3];            /* 8-bit RGB */
} framebuffer;

/* headless: no window; frames can be dumped with plat_screenshot(). */
int plat_init(const char *title, int scale, bool headless);
/* the directory holding the program, with a trailing separator (NULL if unknown) */
const char *plat_base_path(void);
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

/* Modern display (modern.c): an indexed canvas of any size w x h, shown like the original screen
 * with pixels 1.2 times as tall as wide, letterboxed into the window */
void plat_present_canvas(const uint8_t *px, int w, int h, const uint8_t *palette);
int plat_screenshot_canvas(const uint8_t *px, int w, int h, const uint8_t *palette, const char *path);
/* window size and mode for the next plat_init (0 = the default 960x720) */
void plat_set_window(int w, int h, bool fullscreen);
/* the window's drawable size in pixels (0 x 0 headless) */
void plat_window_size(int *w, int *h);
bool plat_is_headless(void);
int plat_refresh_hz(void);   /* the display's refresh rate (60 if unknown) */
uint64_t plat_ticks_ns(void);

/* ---- audio device (platform_sdl.c: an SDL3 audio stream) --------------------------------
 * sound.c only produces samples; the device side lives here so that another backend (raw
 * Win32 waveOut / DirectSound) can replace it. fill(user, out, frames) writes exactly `frames`
 * frames of interleaved signed 16-bit samples at `rate`; the backend calls it on its own
 * thread with the audio lock held. plat_audio_lock/unlock exclude it from the game thread
 * (they nest; while no device is open they do nothing). Headless runs never open a device. */
typedef void (*plat_audio_fill)(void *user, int16_t *out, int frames);
bool plat_audio_open(int rate, int channels, plat_audio_fill fill, void *user);
void plat_audio_close(void);
void plat_audio_lock(void);
void plat_audio_unlock(void);

/* ---- OS services (platform_os.c: POSIX / Win32, no SDL) ---------------------------------- */
#ifdef _WIN32
#define PLAT_SEP "\\"
#else
#define PLAT_SEP "/"
#endif
/* first thing in main: Windows attaches the GUI program to the console it was started from */
void plat_os_init(void);
/* the per-user directory for su25.cfg, settings.ini, modern.cfg (no trailing separator):
 * Linux $XDG_CONFIG_HOME/sturmovik or ~/.config/sturmovik, Windows %APPDATA%\sturmovik */
const char *plat_config_dir(void);
void plat_config_path(char *buf, size_t n, const char *name); /* plat_config_dir()/NAME */
bool plat_is_sep(char c);              /* '/' (and '\\' on Windows) */
void plat_mkdirs(const char *path);    /* create the parent directories of path */
/* a second Ctrl-C / SIGINT / SIGTERM ends the process at once (the first one becomes SDL's
 * quit event); call after SDL_Init */
void plat_break_handler_install(void);

#endif
