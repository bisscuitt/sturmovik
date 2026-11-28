/* HUD alone: renders hud_draw() for a given state onto a black frame (for tests/hud/regress.sh).
 *
 *   hudtest DATADIR OUT.ppm [key=value ...]
 *
 * keys (raw game values): view=cockpit|nopanel|outside  hdg (1/8 deg, object +0x12)  y (object
 * +0xa >> 8, units)  spd (brain +0x1b)  climb (DS:010b)  thrust (FM +0x1a9, %)  g (FM +0x23e,
 * 24.8)  zoom (DS:cd9c)  def (DS:e1e5)  rounds  status (FM +0x2a6)  tacc (DS:e665)  stickx sticky
 * control (1 joystick, 2 keyboard)  msg (text)  wpx wpz (waypoint, units; player at 0,0)  tod  color
 * (HUD colour index after hud_init)  outside_hud (cfg byte 9).
 * Pixels of the HUD colour are written as (255,255,85), everything else black. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "ealib.h"
#include "exe.h"
#include "fixmath.h"
#include "gfx.h"
#include "hud.h"
#include "mission.h"

game_t g_game;
career g_career;
mission_state g_mis;
mission_stores g_stores;
mis_obj *mission_obj(uint16_t id) { return id && id <= (uint16_t)g_mis.nobj ? &g_mis.obj[id - 1] : NULL; }

static void put32(uint8_t *b, int o, int32_t v)
{
    for (int i = 0; i < 4; i++) b[o + i] = (uint8_t)(v >> (8 * i));
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: hudtest DATADIR OUT.ppm [key=value ...]\n");
        return 2;
    }
    if (ea_open(argv[1]) || exe_load(argv[1]) || fx_init() || !gfx_fonts_load()) {
        fprintf(stderr, "hudtest: cannot load game data from %s\n", argv[1]);
        return 1;
    }
    static framebuffer fb;
    game_t *g = &g_game;
    g->fb = &fb;
    g->view_mode = VIEW_COCKPIT;
    g->zoom = 7;
    g->control = CTRL_KEYBOARD;
    g->tod = 2;
    g_career.b9 = 1;
    g_stores.cur_def = 0x1462; /* 30MM GUN */
    g_stores.rounds[0] = 2400;
    g_mis.nwaypoints = 2;
    g_mis.cur_waypoint = 1;
    g_mis.wp[1][2] = 1000 << 8;
    const char *view = "cockpit", *msg = NULL;
    int color = -1;
    for (int i = 3; i < argc; i++) {
        char k[32];
        const char *eq = strchr(argv[i], '=');
        if (!eq || eq - argv[i] >= (int)sizeof k) continue;
        memcpy(k, argv[i], (size_t)(eq - argv[i]));
        k[eq - argv[i]] = 0;
        const char *v = eq + 1;
        long n = strtol(v, NULL, 0);
        if (!strcmp(k, "view")) view = v;
        else if (!strcmp(k, "hdg")) g->fm.obj[0x12] = (uint8_t)n, g->fm.obj[0x13] = (uint8_t)(n >> 8);
        else if (!strcmp(k, "y")) put32(g->fm.obj, 0xa, (int32_t)(n << 8));
        else if (!strcmp(k, "spd")) g->fm.brain_speed = (int32_t)(n << 8);
        else if (!strcmp(k, "climb")) g->fm.climb = (int32_t)(n << 8);
        else if (!strcmp(k, "thrust")) put32(g->fm.b, 0x1a8, (int32_t)(n << 8));
        else if (!strcmp(k, "g")) put32(g->fm.b, 0x23e, (int32_t)n);
        else if (!strcmp(k, "zoom")) g->zoom = (int)n;
        else if (!strcmp(k, "def")) g_stores.cur_def = (uint16_t)n;
        else if (!strcmp(k, "rounds")) g_stores.rounds[0] = (uint16_t)n;
        else if (!strcmp(k, "status")) g->fm.b[0x2a6] = (uint8_t)n;
        else if (!strcmp(k, "tacc")) g->time_accel = (uint8_t)n;
        else if (!strcmp(k, "stickx")) g->stick_x = (int16_t)n;
        else if (!strcmp(k, "sticky")) g->stick_y = (int16_t)n;
        else if (!strcmp(k, "control")) g->control = (int)n;
        else if (!strcmp(k, "msg")) msg = v;
        else if (!strcmp(k, "wpx")) g_mis.wp[1][0] = (int32_t)(n << 8);
        else if (!strcmp(k, "wpz")) g_mis.wp[1][2] = (int32_t)(n << 8);
        else if (!strcmp(k, "tod")) g->tod = (int)n;
        else if (!strcmp(k, "color")) color = (int)n;
        else if (!strcmp(k, "outside_hud")) g_career.b9 = (uint8_t)n;
    }
    bool cockpit = !strcmp(view, "cockpit") || !strcmp(view, "nopanel");
    if (!cockpit) g->view_mode = VIEW_CHASE;
    g->cockpit_hud = cockpit;
    g->draw_cockpit = !strcmp(view, "cockpit");
    g->viewport[0] = 0, g->viewport[1] = 0, g->viewport[2] = 320, g->viewport[3] = g->draw_cockpit ? 131 : 199;
    hud_init(g);
    if (color >= 0)
        while ((hud_color_word() & 0xff) != color) hud_color_next();
    if (msg) hud_message(msg, 4);
    hud_draw(g);
    uint8_t hc = (uint8_t)hud_color_word();
    FILE *f = fopen(argv[2], "wb");
    if (!f) return 1;
    fprintf(f, "P6\n320 200\n255\n");
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint8_t px[3] = {0, 0, 0};
        if (fb.pixels[i] == hc) px[0] = 255, px[1] = 255, px[2] = 85;
        fwrite(px, 1, 3, f);
    }
    fclose(f);
    return 0;
}

/* the HUD's look marker projects through the renderer (src/render.c), which this test does not
 * link; the captures have no look offset, so hud.c never calls it */
void render_look_marker(int yaw, int pitch, int *sx, int *sy)
{
    (void)yaw, (void)pitch;
    *sx = *sy = 10000;
}
