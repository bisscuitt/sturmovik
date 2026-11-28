/* Gamepad input test: attaches an SDL virtual gamepad (no hardware needed) and checks what the
 * platform layer reports for menu and flight button layouts, sticks, triggers and hot-plug;
 * then the remappable controls (settings.ini [keyboard]/[gamepad]): the defaults against the
 * plain keyboard for every key, rebound keys and buttons, the absolute throttle and the stick
 * response. Build/run: tests/pad/run.sh */
#define _POSIX_C_SOURCE 200809L /* mkstemp, fdopen */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

#include "../../src/controls.h"
#include "../../src/platform.h"
#include "../../src/settings.h"

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } else { printf("ok   "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static SDL_Joystick *g_v;

static int press(SDL_GamepadButton b, bool (*poll)(int *))
{
    int k = 0;
    SDL_SetJoystickVirtualButton(g_v, b, true);
    SDL_UpdateJoysticks();
    for (int i = 0; i < 5 && !k; i++) poll(&k);
    SDL_SetJoystickVirtualButton(g_v, b, false);
    SDL_UpdateJoysticks();
    int dummy;
    poll(&dummy);
    return k;
}

static void axis(SDL_GamepadAxis a, int v)
{
    SDL_SetJoystickVirtualAxis(g_v, a, (Sint16)v);
    SDL_UpdateJoysticks();
}

/* a synthetic key press; returns the code plat_poll_game reports */
static int key(SDL_Keycode kc, SDL_Scancode sc, SDL_Keymod mod)
{
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.key = kc;
    e.key.scancode = sc;
    e.key.mod = mod;
    e.key.down = true;
    SDL_PushEvent(&e);
    /* SDL3's poll sentinel can end a poll before a just-pushed event: poll a few times, then
     * make sure nothing is left for the next press */
    int k = 0;
    for (int i = 0; i < 3 && !k; i++) plat_poll_game(&k);
    SDL_FlushEvent(SDL_EVENT_KEY_DOWN);
    return k;
}

static const SDL_Keymod k_mods[4] = {SDL_KMOD_NONE, SDL_KMOD_LSHIFT, SDL_KMOD_LCTRL, SDL_KMOD_LSHIFT | SDL_KMOD_LCTRL};

/* Default settings: every key, with every shift/ctrl combination, gives in flight exactly the
 * code the fixed keyboard mapping gives (the menu layout still uses that mapping directly). */
static void keyboard_defaults(void)
{
    static const struct {
        SDL_Keycode kc;
        SDL_Scancode sc;
    } special[] = {
        {SDLK_RETURN, SDL_SCANCODE_RETURN}, {SDLK_KP_ENTER, SDL_SCANCODE_KP_ENTER}, {SDLK_ESCAPE, SDL_SCANCODE_ESCAPE},
        {SDLK_BACKSPACE, SDL_SCANCODE_BACKSPACE}, {SDLK_TAB, SDL_SCANCODE_TAB}, {SDLK_UP, SDL_SCANCODE_UP},
        {SDLK_DOWN, SDL_SCANCODE_DOWN}, {SDLK_LEFT, SDL_SCANCODE_LEFT}, {SDLK_RIGHT, SDL_SCANCODE_RIGHT},
        {SDLK_HOME, SDL_SCANCODE_HOME}, {SDLK_END, SDL_SCANCODE_END}, {SDLK_PAGEUP, SDL_SCANCODE_PAGEUP},
        {SDLK_PAGEDOWN, SDL_SCANCODE_PAGEDOWN}, {SDLK_INSERT, SDL_SCANCODE_INSERT}, {SDLK_DELETE, SDL_SCANCODE_DELETE},
        {SDLK_KP_1, SDL_SCANCODE_KP_1}, {SDLK_KP_2, SDL_SCANCODE_KP_2}, {SDLK_KP_3, SDL_SCANCODE_KP_3},
        {SDLK_KP_4, SDL_SCANCODE_KP_4}, {SDLK_KP_5, SDL_SCANCODE_KP_5}, {SDLK_KP_6, SDL_SCANCODE_KP_6},
        {SDLK_KP_7, SDL_SCANCODE_KP_7}, {SDLK_KP_8, SDL_SCANCODE_KP_8}, {SDLK_KP_9, SDL_SCANCODE_KP_9},
        {SDLK_KP_0, SDL_SCANCODE_KP_0}, {SDLK_KP_PERIOD, SDL_SCANCODE_KP_PERIOD}, {SDLK_KP_MINUS, SDL_SCANCODE_KP_MINUS},
        {SDLK_KP_PLUS, SDL_SCANCODE_KP_PLUS}, {SDLK_F1, SDL_SCANCODE_F1}, {SDLK_F2, SDL_SCANCODE_F2},
        {SDLK_F3, SDL_SCANCODE_F3}, {SDLK_F4, SDL_SCANCODE_F4}, {SDLK_F5, SDL_SCANCODE_F5}, {SDLK_F6, SDL_SCANCODE_F6},
        {SDLK_F7, SDL_SCANCODE_F7}, {SDLK_F8, SDL_SCANCODE_F8}, {SDLK_F9, SDL_SCANCODE_F9}, {SDLK_F10, SDL_SCANCODE_F10},
        {SDLK_F11, SDL_SCANCODE_F11}, {SDLK_F12, SDL_SCANCODE_F12},
    };
    int n = 0, bad = 0;
    for (int m = 0; m < 4; m++) {
        for (int c = 0x20; c < 0x7f; c++) {
            if (c >= 'A' && c <= 'Z') continue; /* SDL keycodes are lowercase */
            plat_set_pad_menu(true);
            int want = key((SDL_Keycode)c, SDL_SCANCODE_UNKNOWN, k_mods[m]);
            plat_set_pad_menu(false);
            int got = key((SDL_Keycode)c, SDL_SCANCODE_UNKNOWN, k_mods[m]);
            n++;
            if (got != want && bad++ < 5) printf("  key '%c' mod %d: flight %#x, plain %#x\n", c, m, got, want);
        }
        for (size_t i = 0; i < sizeof special / sizeof special[0]; i++) {
            plat_set_pad_menu(true);
            int want = key(special[i].kc, special[i].sc, k_mods[m]);
            plat_set_pad_menu(false);
            int got = key(special[i].kc, special[i].sc, k_mods[m]);
            n++;
            if (got != want && bad++ < 5) printf("  key %s mod %d: flight %#x, plain %#x\n", SDL_GetKeyName(special[i].kc), m, got, want);
        }
    }
    CHECK(bad == 0, "default bindings: %d key/modifier combinations as the plain keyboard (%d differ)", n, bad);
}

/* a settings file with rebound keys, buttons and an absolute throttle */
static void remapped(void)
{
    char path[] = "/tmp/padtest-XXXXXX";
    int fd = mkstemp(path);
    FILE *f = fdopen(fd, "w");
    fputs("[keyboard]\n"
          "fire = Ctrl+Space, x   ; a comment\n"
          "gear = j\n"
          "throttle_up = Shift+Up\n"
          "view_chase = Ins, F5\n"
          "[gamepad]\n"
          "fire = rt\n"
          "flare = y\n"
          "brakes =\n"
          "throttle = absolute\n"
          "throttle_axis = righty\n"
          "throttle_step_ms = 50\n"
          "invert_y = true\n"
          "curve = 2\n",
          f);
    fclose(f);
    settings_init(path, false);
    remove(path);
    controls_init();
    plat_set_pad_menu(false);
    CHECK(key('x', SDL_SCANCODE_UNKNOWN, 0) == ' ', "remap: x = fire");
    CHECK(key(' ', SDL_SCANCODE_UNKNOWN, 0) == 0, "remap: Space no longer fires");
    CHECK(key(' ', SDL_SCANCODE_UNKNOWN, SDL_KMOD_LSHIFT) == 0, "remap: shift-Space neither");
    CHECK(key(' ', SDL_SCANCODE_UNKNOWN, SDL_KMOD_LCTRL) == ' ', "remap: ctrl-Space fires");
    CHECK(key('j', SDL_SCANCODE_UNKNOWN, 0) == 'g', "remap: j = gear");
    CHECK(key('g', SDL_SCANCODE_UNKNOWN, 0) == 0 && key('g', SDL_SCANCODE_UNKNOWN, SDL_KMOD_LSHIFT) == 0, "remap: g, G do nothing");
    CHECK(key(SDLK_UP, SDL_SCANCODE_UP, SDL_KMOD_LSHIFT) == '6', "remap: shift-Up = throttle +5%%");
    CHECK(key('6', SDL_SCANCODE_UNKNOWN, 0) == 0, "remap: 6 moved away");
    CHECK(key(SDLK_UP, SDL_SCANCODE_UP, 0) == 0x4800, "remap: Up still the stick");
    CHECK(key(SDLK_INSERT, SDL_SCANCODE_INSERT, 0) == 0x3f00 && key(SDLK_KP_0, SDL_SCANCODE_KP_0, 0) == 0x3f00, "remap: Ins (and Kp0, the same PC key) = chase");
    CHECK(key(SDLK_F5, SDL_SCANCODE_F5, 0) == 0x3f00, "remap: F5 still chase");
    CHECK(key('5', SDL_SCANCODE_UNKNOWN, 0) == '5' && key('=', SDL_SCANCODE_UNKNOWN, SDL_KMOD_LSHIFT) == '+', "remap: others unchanged");
    plat_set_pad_menu(true);
    CHECK(key(' ', SDL_SCANCODE_UNKNOWN, 0) == ' ' && key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, 0) == 0x1b, "remap: menus keep the plain keys");
    plat_set_pad_menu(false);

    CHECK(press(SDL_GAMEPAD_BUTTON_SOUTH, plat_poll_game) == 0, "remap: A unbound (fire moved)");
    CHECK(press(SDL_GAMEPAD_BUTTON_NORTH, plat_poll_game) == 'd', "remap: Y = flare");
    CHECK(press(SDL_GAMEPAD_BUTTON_LEFT_STICK, plat_poll_game) == 0, "remap: L click (old flare) unbound");
    CHECK(press(SDL_GAMEPAD_BUTTON_WEST, plat_poll_game) == 'g', "remap: X still gear");
    int k = 0;
    /* (a virtual joystick's raw -32768..32767 is a gamepad trigger's 0..32767) */
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    for (int i = 0; i < 5; i++) plat_poll_game(&k);
    k = 0;
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    for (int i = 0; i < 5 && !k; i++) plat_poll_game(&k);
    CHECK(k == ' ', "remap: RT pressed = fire (%#x)", k);
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 20000);
    int k2 = 0;
    for (int i = 0; i < 5; i++) plat_poll_game(&k), k2 |= k;
    CHECK(k2 == 0, "remap: RT held: one press");
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    plat_poll_game(&k);
    plat_set_pad_menu(true);
    CHECK(press(SDL_GAMEPAD_BUTTON_SOUTH, plat_poll_game) == 0x0d, "remap: menus keep A = Enter");
    plat_set_pad_menu(false);

    int lx, ly, up, dn, pct;
    CHECK(plat_pad_throttle_absolute() && plat_pad_throttle_step_ms() == 50, "absolute throttle mode");
    static const struct { int v, pct; } thr[] = {{-32768, 100}, {-32767, 100}, {0, 50}, {32767, 0}, {-16384, 75}, {16384, 25}};
    for (size_t i = 0; i < sizeof thr / sizeof thr[0]; i++) {
        axis(SDL_GAMEPAD_AXIS_RIGHTY, thr[i].v);
        plat_poll_game(&k);
        plat_pad_extra(&lx, &ly, &up, &dn, &pct);
        CHECK(pct == thr[i].pct && up == 0 && dn == 0, "absolute throttle: right stick y %d = %d %% (%d)", thr[i].v, thr[i].pct, pct);
    }
    axis(SDL_GAMEPAD_AXIS_RIGHTY, 0);
    int x, y;
    axis(SDL_GAMEPAD_AXIS_LEFTY, 32767);
    plat_poll_game(&k);
    plat_pad_axes(&x, &y);
    CHECK(y == -32767, "invert_y: full back reads full forward (%d)", y);
    axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
    axis(SDL_GAMEPAD_AXIS_LEFTX, 19383); /* half way past the dead zone */
    plat_poll_game(&k);
    plat_pad_axes(&x, &y);
    CHECK(x > 8000 && x < 8600, "curve 2: half deflection gives a quarter (%d)", x);
    axis(SDL_GAMEPAD_AXIS_LEFTX, 0);

    settings_init_text("[gamepad]\nthrottle = absolute\nthrottle_axis = triggers\n");
    controls_init();
    /* raw virtual values: -32768 = released, 32767 = pulled, 0 = half way */
    static const struct { int lt, rt, pct; } trg[] = {{-32768, -32768, 50}, {-32768, 32767, 100}, {32767, -32768, 0}, {-32768, 0, 75}};
    for (size_t i = 0; i < sizeof trg / sizeof trg[0]; i++) {
        axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, trg[i].lt);
        axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, trg[i].rt);
        plat_poll_game(&k);
        plat_pad_extra(&lx, &ly, &up, &dn, &pct);
        CHECK(pct == trg[i].pct, "absolute throttle on RT-LT: LT %d RT %d = %d %% (%d)", trg[i].lt, trg[i].rt, trg[i].pct, pct);
    }
    axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0);
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
    plat_poll_game(&k);
    settings_init(NULL, false); /* back to the defaults */
    controls_init();
    CHECK(press(SDL_GAMEPAD_BUTTON_SOUTH, plat_poll_game) == ' ', "defaults again: A = fire");
}

int main(void)
{
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    if (plat_init("padtest", 1, false) != 0) return 1;
    int x, y;
    CHECK(!plat_pad_axes(&x, &y), "no pad before attach");

    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.name = "virtual test pad";
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    g_v = SDL_OpenJoystick(id);
    int k;
    plat_poll_dos(&k); /* hot-plug event delivered while the front end is polling */
    CHECK(plat_pad_axes(&x, &y), "pad opened from a hot-plug event seen by the front end");

    /* front end (menu layout) */
    CHECK(press(SDL_GAMEPAD_BUTTON_SOUTH, plat_poll_dos) == 0x0d, "menu: A = Enter");
    CHECK(press(SDL_GAMEPAD_BUTTON_EAST, plat_poll_dos) == 0x1b, "menu: B = Esc");
    CHECK(press(SDL_GAMEPAD_BUTTON_DPAD_DOWN, plat_poll_dos) == 0x5000, "menu: d-pad down = Down");
    CHECK(press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, plat_poll_dos) == 0x5100, "menu: RB = PgDn");
    axis(SDL_GAMEPAD_AXIS_LEFTY, 30000);
    plat_poll_dos(&k);
    CHECK(k == 0x5000, "menu: left stick down = Down (got %#x)", k);
    plat_poll_dos(&k);
    CHECK(k == 0, "menu: held stick does not repeat");
    axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
    plat_poll_dos(&k);
    axis(SDL_GAMEPAD_AXIS_LEFTY, -30000);
    plat_poll_dos(&k);
    CHECK(k == 0x4800, "menu: stick back to centre then up = Up (got %#x)", k);
    axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
    plat_poll_dos(&k);

    /* flight layout */
    plat_set_pad_menu(false);
    CHECK(press(SDL_GAMEPAD_BUTTON_SOUTH, plat_poll_game) == ' ', "flight: A = fire");
    CHECK(press(SDL_GAMEPAD_BUTTON_WEST, plat_poll_game) == 'g', "flight: X = gear");
    CHECK(press(SDL_GAMEPAD_BUTTON_BACK, plat_poll_game) == 0x1b, "flight: Back = menu");
    plat_set_pad_menu(true);
    CHECK(press(SDL_GAMEPAD_BUTTON_DPAD_DOWN, plat_poll_game) == 0x5000, "in-flight menu: d-pad down = Down");
    CHECK(press(SDL_GAMEPAD_BUTTON_SOUTH, plat_poll_game) == 0x0d, "in-flight menu: A = Enter");
    plat_set_pad_menu(false);

    axis(SDL_GAMEPAD_AXIS_LEFTX, 3000); /* inside the dead zone */
    plat_poll_game(&k);
    plat_pad_axes(&x, &y);
    CHECK(x == 0 && y == 0, "stick: small drift is dead-zoned (%d,%d)", x, y);
    axis(SDL_GAMEPAD_AXIS_LEFTX, 32767);
    plat_poll_game(&k);
    plat_pad_axes(&x, &y);
    CHECK(x > 32000, "stick: full right reaches full range (%d)", x);
    axis(SDL_GAMEPAD_AXIS_LEFTX, 0);

    int lx, ly, up, dn, abs_pct;
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    plat_poll_game(&k);
    plat_pad_extra(&lx, &ly, &up, &dn, &abs_pct);
    CHECK(up > 30000 && dn == 0 && abs_pct == -1, "right trigger = throttle up (%d)", up);
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
    plat_poll_game(&k);
    CHECK(!plat_pad_throttle_absolute() && plat_pad_throttle_step_ms() == 100, "default throttle: stepped, 100 ms");

    keyboard_defaults();
    remapped();

    SDL_CloseJoystick(g_v);
    SDL_DetachVirtualJoystick(id);
    plat_poll_game(&k);
    CHECK(!plat_pad_axes(&x, &y), "pad unplugged: back to keyboard");

    plat_shutdown();
    printf(fails ? "pad test: %d FAILED\n" : "pad test: all passed\n", fails);
    return fails != 0;
}
