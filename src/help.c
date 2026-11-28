#include "help.h"

#include <stdio.h>
#include <string.h>

#include "controls.h"
#include "gfx.h"

/* A line of the key help: the label shown while its actions have their default bindings
 * (NULL = section title, then `what` is the title), else the current bindings (controls.h) of
 * the listed actions, first binding each. */
typedef struct {
    const char *key, *what;
    const char *act[6];
} help_line;

static const help_line k_keys[] = {
    {NULL, "KEYBOARD", {0}},
    {"Arrows", "stick (Down = nose up)", {"stick_forward", "stick_back", "stick_left", "stick_right"}},
    {"Keypad 5", "centre the stick", {"stick_centre"}},
    {"1 - 5", "throttle 0/15/30/45/100%", {"throttle_0", "throttle_15", "throttle_30", "throttle_45", "throttle_100"}},
    {"6  `", "throttle +5% / -5%", {"throttle_up", "throttle_down"}},
    {"G  B  V", "gear, brakes, airbrake", {"gear", "brakes", "airbrake"}},
    {"Space", "fire", {"fire"}},
    {"Q  W", "previous / next weapon", {"weapon_prev", "weapon_next"}},
    {"Enter A  S", "next / previous target", {"target_next", "target_prev"}},
    {"D  F", "flare, chaff", {"flare", "chaff"}},
    {"E  R", "jammers", {"jammer_e", "jammer_r"}},
    {"Z  sh-Z", "next / prev waypoint", {"waypoint_next", "waypoint_prev"}},
    {"T", "time x2", {"time_x2"}},
    {"F1 F2 F3", "cockpit, reverse, map", {"view_cockpit", "view_reverse", "map"}},
    {"F4 F5 F6", "side, chase, track (+shift)", {"view_side", "view_chase", "view_track", "view_side2", "view_front", "view_orbit"}},
    {"F7 F8", "player/target views", {"view_to_target", "view_from_target"}},
    {"F9 F10", "overhead, target cockpit", {"view_overhead", "view_target"}},
    {"+  -", "zoom", {"zoom_in", "zoom_out"}},
    {"^Arrows", "look around", {"look_up", "look_down", "look_left", "look_right"}},
    {"Bksp  H", "panel, HUD colour", {"panel", "hud_colour_next"}},
    {",  .", "RWR scope range", {"rwr_range_up", "rwr_range_down"}},
    {"Esc", "menu bar", {"menu"}},
    {"^P  ^Q", "pause, end mission", {"pause", "end_mission"}},
    {"sh-C  ^C", "eject, quit", {"eject", "quit"}},
};

/* the gamepad column while every pad binding and axis is the default */
static const help_line k_pad[] = {
    {NULL, "GAMEPAD", {0}},
    {"L stick", "stick", {0}},
    {"R stick", "look (click: centre)", {0}},
    {"RT  LT", "throttle up / down", {0}},
    {"A", "fire", {0}},
    {"B", "next target", {0}},
    {"X  Y", "gear, brakes", {0}},
    {"LB  RB", "prev / next weapon", {0}},
    {"Pad up/dn", "cockpit, chase", {0}},
    {"Pad l/r", "airbrake, waypoint", {0}},
    {"Back", "menu bar", {0}},
    {"Start", "pause", {0}},
    {"L click", "flare", {0}},
};

static const help_line k_takeoff[] = {
    {NULL, "", {0}},
    {NULL, "TAKE-OFF", {0}},
    {"5", "full power, wait for speed", {"throttle_100"}},
    {"Down x2", "rotate", {"stick_back"}},
    {"G", "gear up when climbing", {"gear"}},
    {"Keypad 5", "level the stick", {"stick_centre"}},
};

enum { LINE_H = 7, COL_KEY = 0x0e, COL_TEXT = 0x0f, COL_TITLE = 0x0c, COL_BOX = 0x00, ROWS = 25 };

static void text_fit(int x, int y, const char *s, int maxch)
{
    char b[64];
    snprintf(b, sizeof b, "%.*s", maxch, s);
    gfx_text(x, y, b);
}

/* column x: keys from x, descriptions from x + keyw, the column is colw pixels wide */
static void row(int x, int y, int keyw, const char *key, const char *what)
{
    int colw = x < 160 ? 160 : 148;
    if (!key) {
        g_text_fg = COL_TITLE;
        gfx_text(x, y, what);
        return;
    }
    g_text_fg = COL_KEY;
    text_fit(x, y, key, keyw / 4 - 1);
    g_text_fg = COL_TEXT;
    text_fit(x + keyw, y, what, (colw - keyw) / 4);
}

/* the line's label: fixed while its actions are bound as by default, else the bindings */
static const char *label(const help_line *l, int dev, char *buf, size_t n)
{
    bool def = true;
    for (int i = 0; i < 6 && l->act[i]; i++) def &= controls_is_default(l->act[i], dev);
    if (def || !l->act[0]) return l->key;
    size_t len = 0;
    buf[0] = 0;
    for (int i = 0; i < 6 && l->act[i] && len < n; i++) {
        char one[32];
        controls_describe(l->act[i], dev, false, one, sizeof one);
        len += (size_t)snprintf(buf + len, n - len, "%s%s", i ? " " : "", one[0] ? one : "-");
    }
    return buf;
}

static int column_keys(int x, int y)
{
    char buf[64];
    int n = (int)(sizeof k_keys / sizeof k_keys[0]);
    for (int i = 0; i < n; i++, y += LINE_H) row(x, y, 44, k_keys[i].key ? label(&k_keys[i], 0, buf, sizeof buf) : NULL, k_keys[i].what);
    return n;
}

static bool pad_is_default(void)
{
    for (int i = 0; i < controls_count(); i++)
        if (!controls_is_default(controls_name(i), 1)) return false;
    const controls_axes *c = controls_pad_axes();
    return c->axis_x == 0 && c->axis_y == 1 && c->look_x == 2 && c->look_y == 3 && c->throttle == THR_STEP;
}

/* gamepad column: the fixed text for the default layout, else every bound action */
static int column_pad(int x, int y)
{
    int rows = 0;
    if (pad_is_default()) {
        for (size_t i = 0; i < sizeof k_pad / sizeof k_pad[0]; i++, y += LINE_H, rows++) row(x, y, 40, k_pad[i].key, k_pad[i].what);
        return rows;
    }
    const controls_axes *c = controls_pad_axes();
    char a[48], b[48];
    row(x, y, 40, NULL, "GAMEPAD"), y += LINE_H, rows++;
    snprintf(a, sizeof a, "%s/%s", controls_axis_name(c->axis_x), controls_axis_name(c->axis_y));
    row(x, y, 40, a, "stick"), y += LINE_H, rows++;
    if (c->look_x >= 0 || c->look_y >= 0) {
        snprintf(a, sizeof a, "%s/%s", controls_axis_name(c->look_x), controls_axis_name(c->look_y));
        row(x, y, 40, a, "look"), y += LINE_H, rows++;
    }
    if (c->throttle == THR_STEP) row(x, y, 40, "RT  LT", "throttle up / down"), y += LINE_H, rows++;
    else if (c->throttle == THR_ABSOLUTE)
        row(x, y, 40, controls_axis_name(c->throttle_axis), c->throttle_invert ? "throttle (inverted)" : "throttle"), y += LINE_H, rows++;
    for (int i = 0; i < controls_count() && rows < ROWS - 1; i++) {
        controls_describe(controls_name(i), 1, true, b, sizeof b);
        if (!b[0]) continue;
        row(x, y, 40, b, controls_what(i)), y += LINE_H, rows++;
    }
    return rows;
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
    column_keys(8, 6);
    int rows = column_pad(168, 6);
    int n = (int)(sizeof k_takeoff / sizeof k_takeoff[0]);
    if (rows + n < ROWS)
        for (int i = 0; i < n; i++) {
            char buf[32];
            const char *k = k_takeoff[i].key ? label(&k_takeoff[i], 0, buf, sizeof buf) : NULL;
            row(168, 6 + (rows + i) * LINE_H, 40, k, k_takeoff[i].what);
        }
    char close[48], k[24];
    controls_describe("help", 0, false, k, sizeof k);
    snprintf(close, sizeof close, "%s or any key: close", k[0] ? k : "F12");
    g_text_fg = COL_TITLE;
    gfx_text(168, 6 + 25 * LINE_H, close);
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
