/* Remappable controls (port addition): the [keyboard], [gamepad] and [joystick] sections of the
 * settings file. A translation layer from physical input to the key codes the original's in-flight
 * key switch (1068:046a, game.c handle_key) understands, so the sim code is unchanged. The front
 * end, the in-flight menu bar, pause and prompts keep their fixed keys.
 *
 * Key ids (what platform_sdl.c reports for a physical key): 0x100 | PC set-1 scancode for the
 * cursor/keypad block and F1..F12 (0x3b..0x53, F11 0x85, F12 0x86; arrow and keypad keys share
 * scancodes as on the PC), 0x0d Enter, 0x1b Esc, 0x08 Backspace, 0x09 Tab, else the key's
 * unshifted character (letters lowercase). Modifiers: CK_SHIFT, CK_CTRL. */
#ifndef SU_CONTROLS_H
#define SU_CONTROLS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

enum { CK_SHIFT = 1, CK_CTRL = 2 };

/* pad "buttons" beyond SDL's: the triggers pressed past half travel */
enum { PADB_LT = 100, PADB_RT = 101 };

/* stick / throttle axis sources for the gamepad (SDL_GamepadAxis values 0..5 = leftx lefty
 * rightx righty lt rt) */
enum { PAD_AXIS_TRIGGERS = 100 }; /* RT - LT */

enum { THR_OFF, THR_STEP, THR_ABSOLUTE };

typedef struct {
    int axis_x, axis_y;      /* stick axes */
    bool invert_x, invert_y;
    int deadzone;            /* radial, raw units of 32767 */
    double curve;            /* response exponent, 1 = linear */
    double sensitivity;      /* output scale, 1 = full deflection at full travel */
    int look_x, look_y;      /* gamepad only: view panning (-1 = off) */
    bool invert_look_x, invert_look_y;
    int look_deadzone;
    int throttle;            /* THR_*: step = the 6 / ` keys while held (gamepad triggers) or
                                towards the lever (joystick), absolute = the axis sets it */
    int throttle_axis;       /* gamepad: axis or PAD_AXIS_TRIGGERS; joystick: index, -1 = auto */
    bool throttle_invert;
    int step_ms;             /* step mode: one 5 % step per this many ms */
    int trigger_threshold;   /* step mode, gamepad: trigger travel that counts as held */
} controls_axes;

/* (re)read the bindings and axes from the settings (settings_init first) */
void controls_init(void);
/* in-flight key: the code for physical key `id` with `mods`; fallback = the code the plain
 * keyboard mapping gives (used for keys no binding mentions); 0 = drop the key */
int controls_key(int id, int mods, int fallback);
int controls_pad_button(int button);  /* SDL_GamepadButton or PADB_*; 0 = unbound */
int controls_joy_button(int button);  /* joystick button index; 0 = unbound */
const controls_axes *controls_pad_axes(void);
const controls_axes *controls_joy_axes(void);

/* help overlay: display text of the bindings of the named action (first binding only if
 * !all), e.g. "G" / "sh-F4" / "^P"; device 0 keyboard, 1 gamepad, 2 joystick. Returns buf. */
const char *controls_describe(const char *action, int device, bool all, char *buf, size_t n);
bool controls_is_default(const char *action, int device);
int controls_count(void);                /* actions, for listing them */
const char *controls_name(int i);        /* "fire" */
const char *controls_what(int i);        /* "fire the selected weapon" */
const char *controls_axis_name(int axis); /* gamepad axis name ("leftx", "triggers", ...) */

/* the commented [keyboard]/[gamepad]/[joystick] default sections */
void controls_write_defaults(FILE *f);

#endif
