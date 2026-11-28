/* Gamepad input test: attaches an SDL virtual gamepad (no hardware needed) and checks what the
 * platform layer reports for menu and flight button layouts, sticks, triggers and hot-plug.
 * Build/run: tests/pad/run.sh */
#include <SDL3/SDL.h>
#include <stdio.h>

#include "../../src/platform.h"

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

    SDL_CloseJoystick(g_v);
    SDL_DetachVirtualJoystick(id);
    plat_poll_game(&k);
    CHECK(!plat_pad_axes(&x, &y), "pad unplugged: back to keyboard");

    plat_shutdown();
    printf(fails ? "pad test: %d FAILED\n" : "pad test: all passed\n", fails);
    return fails != 0;
}
