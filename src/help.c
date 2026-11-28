#include "help.h"

#include <string.h>

#include "gfx.h"

/* key, description; NULL key = section title */
typedef struct {
    const char *key, *what;
} help_line;

static const help_line k_keys[] = {
    {NULL, "KEYBOARD"},
    {"Arrows", "stick (Down = nose up)"},
    {"Keypad 5", "centre the stick"},
    {"1 - 5", "throttle 0/15/30/45/100%"},
    {"6  `", "throttle +5% / -5%"},
    {"G  B  V", "gear, brakes, airbrake"},
    {"Space", "fire"},
    {"Q  W", "previous / next weapon"},
    {"Enter A  S", "next / previous target"},
    {"D  F", "flare, chaff"},
    {"E  R", "jammers"},
    {"Z  sh-Z", "next / prev waypoint"},
    {"T", "time x2"},
    {"F1 F2 F3", "cockpit, reverse, map"},
    {"F4 F5 F6", "side, chase, track (+shift)"},
    {"F7 F8", "player/target views"},
    {"F9 F10", "overhead, target cockpit"},
    {"+  -", "zoom"},
    {"sh-Arrows", "look around"},
    {"Bksp  H", "panel, HUD colour"},
    {",  .", "terrain detail"},
    {"Esc", "menu bar"},
    {"^P  ^Q", "pause, end mission"},
    {"sh-C  ^C", "eject, quit"},
};

static const help_line k_pad[] = {
    {NULL, "GAMEPAD"},
    {"L stick", "stick"},
    {"R stick", "look (click: centre)"},
    {"RT  LT", "throttle up / down"},
    {"A", "fire"},
    {"B", "next target"},
    {"X  Y", "gear, brakes"},
    {"LB  RB", "prev / next weapon"},
    {"Pad up/dn", "cockpit, chase"},
    {"Pad l/r", "airbrake, waypoint"},
    {"Back", "menu bar"},
    {"Start", "pause"},
    {"L click", "flare"},
    {NULL, ""},
    {NULL, "TAKE-OFF"},
    {"5", "full power, wait for speed"},
    {"Down x2", "rotate"},
    {"G", "gear up when climbing"},
    {"Keypad 5", "level the stick"},
};

enum { LINE_H = 7, COL_KEY = 0x0e, COL_TEXT = 0x0f, COL_TITLE = 0x0c, COL_BOX = 0x00 };

static void column(const help_line *l, int n, int x, int y, int keyw)
{
    for (int i = 0; i < n; i++, y += LINE_H) {
        if (!l[i].key) {
            g_text_fg = COL_TITLE;
            gfx_text(x, y, l[i].what);
            continue;
        }
        g_text_fg = COL_KEY;
        gfx_text(x, y, l[i].key);
        g_text_fg = COL_TEXT;
        gfx_text(x + keyw, y, l[i].what);
    }
}

void help_draw(uint8_t *pixels)
{
    (void)pixels; /* gfx draws into the bound framebuffer */
    gfx_reset_clip();
    /* the scene shows through a checkerboard, the text sits on solid black */
    gfx_fill_rect(0, 0, 320, 200, COL_BOX, 0x5a);
    gfx_fill_rect(2, 2, 316, 196, COL_BOX, 0xff);
    gfx_rect_outline(2, 2, 316, 196, COL_TITLE);
    const font *old = gfx_font();
    gfx_set_font(&g_font_4x6);
    column(k_keys, (int)(sizeof k_keys / sizeof k_keys[0]), 8, 6, 44);
    column(k_pad, (int)(sizeof k_pad / sizeof k_pad[0]), 168, 6, 40);
    g_text_fg = COL_TITLE;
    gfx_text(168, 6 + 25 * LINE_H, "F12 or any key: close");
    gfx_set_font(old);
}

void help_show(game_t *g)
{
    static uint8_t saved[SCREEN_W * SCREEN_H];
    memcpy(saved, g->fb->pixels, sizeof saved);
    gfx_bind(g->fb);
    help_draw(g->fb->pixels);
    game_wait_key(g);
    /* the cockpit redraws incrementally, so put back exactly what was on screen */
    memcpy(g->fb->pixels, saved, sizeof saved);
}
