/* Keyboard translation shared by the platform backends (platform_sdl.c, platform_win32.c), so
 * that both report exactly the same codes (platform.h):
 *   key    an SDL3 key code (the unshifted character of the key, letters lowercase, or
 *          SDLK_* for the special keys; sdl_keys.h),
 *   scan   the PC set-1 scancode for the keys kbd_get_key_nowait reports as scan<<8 (F1..F10
 *          0x3b..0x44, F11 0x85, F12 0x86, the cursor / keypad block 0x47..0x53 with arrow and
 *          keypad keys sharing codes as on the PC), 0 for every other key. */
#ifndef SU_KEYMAP_H
#define SU_KEYMAP_H
#include <stdbool.h>

#include "controls.h"
#include "sdl_keys.h"

/* DOS/BIOS-style code as kbd_get_key returns it (plat_poll_dos) */
static inline int keymap_dos_code(unsigned key, bool shift, bool ctrl)
{
    switch (key) {
    case SDLK_RETURN: case SDLK_KP_ENTER: return 0x0d;
    case SDLK_ESCAPE: return 0x1b;
    case SDLK_BACKSPACE: return 0x08;
    case SDLK_TAB: return 0x09;
    case SDLK_UP: case SDLK_KP_8: return 0x4800;
    case SDLK_DOWN: case SDLK_KP_2: return 0x5000;
    case SDLK_LEFT: case SDLK_KP_4: return 0x4b00;
    case SDLK_RIGHT: case SDLK_KP_6: return 0x4d00;
    case SDLK_PAGEUP: case SDLK_KP_9: return 0x4900;
    case SDLK_PAGEDOWN: case SDLK_KP_3: return 0x5100;
    case SDLK_HOME: case SDLK_KP_7: return 0x4700;
    case SDLK_END: case SDLK_KP_1: return 0x4f00;
    case SDLK_KP_MINUS: return 0x4a00;
    case SDLK_KP_PLUS: return 0x4e00;
    default: break;
    }
    if (key >= 0x20 && key < 0x7f) {
        int c = (int)key;
        if (ctrl && c >= 'a' && c <= 'z') return c - 'a' + 1;
        if (shift) {
            static const char from[] = "1234567890-=[];'`\\,./", to[] = "!@#$%^&*()_+{}:\"~|<>?";
            if (c >= 'a' && c <= 'z') return c - 32;
            for (int i = 0; from[i]; i++)
                if (from[i] == c) return to[i];
        }
        return c;
    }
    return 0;
}

/* in-flight code without the bindings (kbd_get_key_nowait): scan<<8 | ctrl 1 / shift 2, else
 * the character (0 for codes above 0xff) */
static inline int keymap_game_code(int scan, unsigned key, bool shift, bool ctrl)
{
    if (scan) return scan << 8 | (ctrl ? 1 : shift ? 2 : 0);
    int c = keymap_dos_code(key, shift, ctrl);
    return c > 0xff ? 0 : c;
}

/* in flight the keys go through the bindings (controls.h: key ids, settings [keyboard]) */
static inline int keymap_flight_key(int scan, unsigned key, bool shift, bool ctrl)
{
    int id = scan;
    if (id) id |= 0x100;
    else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) id = 0x0d;
    else if (key == SDLK_ESCAPE) id = 0x1b;
    else if (key == SDLK_BACKSPACE) id = 0x08;
    else if (key == SDLK_TAB) id = 0x09;
    else if (key >= 0x20 && key < 0x7f) id = (int)key;
    int mods = (shift ? CK_SHIFT : 0) | (ctrl ? CK_CTRL : 0);
    int fallback = keymap_game_code(scan, key, shift, ctrl);
    return id ? controls_key(id, mods, fallback) : fallback;
}

#endif
