/* Instrument fit test: for a DOSBox capture of the original's cockpit (any flight state), find the
 * instrument inputs for which the port draws each instrument exactly like the capture:
 *   airspeed   brain +0x1b (speed word)        rect 160,154 48x35
 *   altimeter  player y (units)               rect 112,160 48x34 (needle + drum)
 *   VSI        DS:010b (climb >> 8)           rect  48,165 48x35
 *   compass    player heading                 rect 272,175 48x17
 *   attitude   player pitch / roll            rect  64,126 32x26 (visible part)
 * then draws the whole panel with the fitted state plus the given switches and reports the
 * differing pixels of rows 131..199. A gauge that no input reproduces is a port bug.
 *
 *   fit DATA REF.ppm|png-as-ppm [gear=1] [brake=0] [abrake=0] [fuel=750] [jam=a,b] [wp=1] [flares=255]
 *       [chaff=255] [wpr=0] [out=PANEL.ppm]
 * REF must be a binary PPM (convert x.png x.ppm). Exit status 0 = every instrument fitted and
 * the panel rows 131..199 match. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/career.h"
#include "../../src/cockpit.h"
#include "../../src/ealib.h"
#include "../../src/exe.h"
#include "../../src/fixmath.h"
#include "../../src/gfx.h"
#include "../../src/mission.h"
#include "../../src/model.h"

void cockpit_test_display(game_t *g, int which);
const uint8_t *cockpit_test_front(void);

static framebuffer fb;
static uint8_t ref[SCREEN_W * SCREEN_H * 3];
static robj player;
static game_t *G;

static bool load_ppm(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    int w, h, m;
    if (fscanf(f, "P6 %d %d %d", &w, &h, &m) != 3 || w != SCREEN_W || h != SCREEN_H) return false;
    fgetc(f);
    bool ok = fread(ref, 1, sizeof ref, f) == sizeof ref;
    fclose(f);
    return ok;
}

static int px_diff(const uint8_t *page, int x, int y)
{
    const uint8_t *c = &fb.palette[page[y * SCREEN_W + x] * 3], *r = &ref[(y * SCREEN_W + x) * 3];
    for (int k = 0; k < 3; k++)
        if (abs(c[k] - r[k]) > 10) return 1;
    return 0;
}

static int rect_diff(const uint8_t *page, int x0, int y0, int w, int h)
{
    int n = 0;
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++) n += px_diff(page, x, y);
    return n;
}

static void render(void) /* a first cockpit frame: everything drawn */
{
    G->draw_cockpit_prev = false;
    G->draw_cockpit = true;
    cockpit_frame_begin(G);
    cockpit_frame_end(G);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: fit DATA REF.ppm [key=value...]\n");
        return 2;
    }
    if (ea_open(argv[1]) || exe_load(argv[1]) || fx_init()) return 2;
    size_t n;
    uint8_t *pal = ea_load("palette.2", &n);
    memcpy(fb.palette, pal, 768);
    free(pal);
    gfx_bind(&fb);
    gfx_fonts_load();
    if (!load_ppm(argv[2])) {
        fprintf(stderr, "cannot read %s (binary PPM 320x200)\n", argv[2]);
        return 2;
    }
    G = &g_game;
    memset(G, 0, sizeof *G);
    G->fb = &fb;
    G->player = &player;
    player.desc = 0; /* set below: the Su-25 descriptor */
    player.desc = model_desc_by_name("su25");
    player.flags = 1;
    G->terrain_detail = 9;
    G->viewport[2] = 320, G->viewport[3] = 131;
    G->clock = 0x1000;
    g_career.cockpit_speed = 1;
    g_stores.flares = g_stores.chaff = 0xff;
    g_mis.cur_waypoint = 1;
    G->fm.b[0x1a6] = 1;
    G->fm.b[0x1fa + 1] = 750 & 0xff, G->fm.b[0x1fa + 2] = 750 >> 8;
    const char *out = NULL;
    int search_fc = 0, prewp = -1;
    for (int i = 3; i < argc; i++) {
        char k[32];
        int v, v2;
        if (sscanf(argv[i], "jam=%d,%d", &v, &v2) == 2) { G->jammer_a = (uint8_t)v, G->jammer_b = (uint8_t)v2; continue; }
        if (!strncmp(argv[i], "out=", 4)) { out = argv[i] + 4; continue; }
        if (!strncmp(argv[i], "hp=", 3)) { /* hardpoints (weapon ids, as CKDEBUG=1 prints them) */
            uint8_t hp[MIS_STATIONS] = {0};
            const char *q = argv[i] + 3;
            for (int k = 0; k < MIS_STATIONS && *q; k++) {
                hp[k] = (uint8_t)strtol(q, (char **)&q, 10);
                if (*q == ',') q++;
            }
            mission_apply_loadout(hp, true);
            continue;
        }
        if (sscanf(argv[i], "%31[^=]=%d", k, &v) != 2) continue;
        if (!strcmp(k, "gear")) G->fm.b[0x1a6] = (uint8_t)v;
        else if (!strcmp(k, "brake")) G->fm.b[0x2b4] = v ? 0x10 : 0;
        else if (!strcmp(k, "abrake")) G->fm.b[0x1a7] = (uint8_t)v;
        else if (!strcmp(k, "fuel")) G->fm.b[0x1fb] = (uint8_t)v, G->fm.b[0x1fc] = (uint8_t)(v >> 8);
        else if (!strcmp(k, "wp")) g_mis.cur_waypoint = v;
        else if (!strcmp(k, "prewp")) prewp = v; /* waypoint knob drawn before (its colour-0 pixels show through) */
        else if (!strcmp(k, "flares")) search_fc |= v < 0 ? 1 : 0, g_stores.flares = (uint8_t)v;
        else if (!strcmp(k, "chaff")) search_fc |= v < 0 ? 2 : 0, g_stores.chaff = (uint8_t)v;
        else if (!strcmp(k, "wpr")) G->waypoint_reached = v != 0;
        else if (!strcmp(k, "y")) player.y = v << 8;
    }
    if (!cockpit_load(G)) return 2;
    const uint8_t *front = cockpit_test_front();
    int bad = 0;

    /* compass: heading (only >> 3 matters) */
    int best = -1, bestd = 1 << 30;
    for (int h = 0; h < 2880; h += 8) {
        player.yaw = (int16_t)h;
        cockpit_test_display(G, 2);
        int d = rect_diff(front, 272, 175, 48, 17);
        if (d < bestd) bestd = d, best = h;
    }
    player.yaw = (int16_t)best;
    printf("compass   heading %4d (%3d deg): %d px\n", best, best >> 3, bestd);
    bad += bestd != 0;

    /* attitude: pitch/roll (pitch first at roll 0 when the horizon is level, else full search) */
    int bp = 0, br = 0;
    bestd = 1 << 30;
    for (int r = 0; r < 2880 && bestd; r += 1)
        for (int p = -720; p <= 720 && bestd; p += 1) {
            player.roll = (int16_t)r;
            player.pitch = (int16_t)(p < 0 ? p + 2880 : p);
            cockpit_test_display(G, 1);
            int d = rect_diff(front, 64, 126, 32, 5) + rect_diff(front, 64, 131, 32, 21);
            if (d < bestd) bestd = d, bp = player.pitch, br = r;
        }
    player.pitch = (int16_t)bp, player.roll = (int16_t)br;
    printf("attitude  pitch %4d roll %4d: %d px\n", bp, br, bestd);
    bad += bestd != 0;

    /* airspeed */
    bestd = 1 << 30;
    int bs = 0;
    for (int s = 0; s < 1500 && bestd; s++) {
        G->fm.brain_speed = (int32_t)s << 8;
        render();
        int d = rect_diff(front, 160, 154, 48, 35);
        if (d < bestd) bestd = d, bs = s;
    }
    G->fm.brain_speed = (int32_t)bs << 8;
    printf("airspeed  speed word %4d: %d px\n", bs, bestd);
    bad += bestd != 0;

    /* VSI */
    bestd = 1 << 30;
    int bc = 0;
    for (int c = -4000; c <= 4000 && bestd; c++) {
        G->fm.climb = (int32_t)c << 8;
        render();
        int d = rect_diff(front, 48, 165, 48, 35);
        if (d < bestd) bestd = d, bc = c;
    }
    G->fm.climb = (int32_t)bc << 8;
    printf("vsi       climb word %5d: %d px\n", bc, bestd);
    bad += bestd != 0;

    /* altimeter: y in units */
    bestd = 1 << 30;
    int by = 0;
    for (int y = 0; y <= 30000 && bestd; y++) {
        player.y = (int32_t)y << 8;
        render();
        int d = rect_diff(front, 112, 160, 48, 34);
        if (d < bestd) bestd = d, by = y;
    }
    player.y = (int32_t)by << 8;
    printf("altimeter y %5d units: %d px\n", by, bestd);
    bad += bestd != 0;

    for (int w = 0; w < 2; w++) { /* flares / chaff counters (-1: search) */
        if (!(search_fc & (1 << w))) continue;
        int bv = 0;
        bestd = 1 << 30;
        for (int v = 0; v < 256 && bestd; v++) {
            if (w) g_stores.chaff = (uint8_t)v;
            else g_stores.flares = (uint8_t)v;
            render();
            int d = rect_diff(front, w ? 31 : 11, 175, 8, 2);
            if (d < bestd) bestd = d, bv = v;
        }
        if (w) g_stores.chaff = (uint8_t)bv;
        else g_stores.flares = (uint8_t)bv;
        printf("%s %3d: %d px\n", w ? "chaff    " : "flares   ", bv, bestd);
        bad += bestd != 0;
    }
    render();
    if (prewp >= 0) {
        int wp = g_mis.cur_waypoint;
        g_mis.cur_waypoint = prewp;
        render();
        g_mis.cur_waypoint = wp;
        G->draw_cockpit_prev = true;
        cockpit_frame_begin(G);
        cockpit_frame_end(G);
    }
    int panel = rect_diff(front, 0, 131, 320, 69) - rect_diff(front, 209, 159, 62, 36);
    printf("panel rows 131..199 (without the RWR scope): %d px\n", panel);
    if (panel) {
        int x0 = 320, y0 = 200, x1 = -1, y1 = -1;
        for (int y = 131; y < 200; y++)
            for (int x = 0; x < 320; x++)
                if (px_diff(front, x, y) && !(x >= 209 && x < 271 && y >= 159 && y < 195)) {
                    if (x < x0) x0 = x;
                    if (y < y0) y0 = y;
                    if (x > x1) x1 = x;
                    if (y > y1) y1 = y;
                }
        printf("  bbox %d,%d .. %d,%d\n", x0, y0, x1, y1);
    }
    if (out) {
        FILE *f = fopen(out, "wb");
        fprintf(f, "P6 320 200 255\n");
        for (int i = 0; i < SCREEN_W * SCREEN_H; i++) fwrite(&fb.palette[front[i] * 3], 1, 3, f);
        fclose(f);
    }
    return bad || panel ? 1 : 0;
}
