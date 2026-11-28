/* --view: load a campaign world (+ optional mission), place the player like mission_load_world
 * 1068:7e8e and render it through the original camera modes (game_main 1068:0c63..11d4).
 *
 *   sturmovik --view [--data DIR] [--year 1991] [--mission recon.s] [--variant N] [--seed N]
 *                    [--tod 0..4] [--detail 0..2] [--alt 1000] [--cam cockpit|panel|chase|side|front|reverse|over|free]
 *                    [--pos X,Y,Z] [--hpr YAW,PITCH,ROLL] [--zoom N] [--start X,Z,HEADING]
 *                    [--shot OUT.ppm] [--headless]
 *
 * Interactive: arrows turn, PgUp/PgDn pitch, A/Z altitude, W/S move, F1/F2/F4/F5/F9 views,
 * +/- zoom, Backspace panel, P print camera, Esc quit. */
#include "view.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_keycode.h>

#include "ealib.h"
#include "exe.h"
#include "fixmath.h"
#include "model.h"
#include "pic.h"
#include "platform.h"
#include "render.h"
#include "world.h"

static framebuffer g_fb;

/* apply_time_of_day 1068:ac81, MCGA columns of DS:1e18 (sky) / DS:1e22 (ground) */
static const uint8_t k_sky[5] = {0x73, 0xe1, 0x00, 0x6a, 0x07};
static const uint8_t k_ground[5] = {0x5a, 0x54, 0x08, 0x52, 0x07};

enum { CAM_COCKPIT, CAM_CHASE, CAM_SIDE, CAM_SIDE2, CAM_FRONT, CAM_REVERSE, CAM_OVER, CAM_FREE };

typedef struct {
    robj *player, *shadow, *stars;
    int mode;
    bool panel;
    int zoom;              /* DS:cd9c */
    int32_t over_alt;      /* DS:b268, F9 camera altitude (units) */
    rcamera free;
} viewer;

/* rotate2d 1ec0:79f5 about the origin */
static void rot2d(int a, int32_t *x, int32_t *z)
{
    int32_t c = fx_cos(a), s = fx_sin(a);
    int32_t nx = (*x * c - *z * s) >> 14, nz = (*x * s + *z * c) >> 14;
    *x = nx;
    *z = nz;
}

static int norm(int a) { return fx_angle_norm(a); }

/* camera for the current view mode (game_main 1068:0c63..11d4) */
static void make_camera(viewer *v, rcamera *c)
{
    robj *S = v->player;
    int zbias = 0;
    *c = (rcamera){0};
    switch (v->mode) {
    case CAM_FREE: *c = v->free; break;
    case CAM_COCKPIT:
        c->x = S->x; c->y = S->y; c->z = S->z;
        c->yaw = S->yaw; c->pitch = S->pitch; c->roll = S->roll;
        break;
    case CAM_CHASE: {
        int32_t x = 0, z = -150;
        rot2d(S->yaw, &x, &z);
        c->x = S->x + (x << 8); c->y = S->y; c->z = S->z + (z << 8);
        c->yaw = S->yaw;
        zbias = 1;
        break;
    }
    case CAM_SIDE: case CAM_SIDE2: case CAM_FRONT: {
        int a = norm(S->yaw + (v->mode == CAM_SIDE2 ? 1440 : v->mode == CAM_FRONT ? 720 : 0));
        int32_t x = 150, z = 0;
        rot2d(a, &x, &z);
        c->x = S->x + (x << 8); c->y = S->y - 0x500; c->z = S->z + (z << 8);
        c->yaw = norm(a + 720);
        zbias = 1;
        break;
    }
    case CAM_REVERSE: {
        /* cam = S + (M * (0, 10, -3)) */
        c->x = S->x; c->y = S->y + (10 << 8); c->z = S->z - (3 << 8);
        c->yaw = norm(S->yaw + 1440); c->pitch = norm(-S->pitch); c->roll = norm(-S->roll);
        break;
    }
    case CAM_OVER: {
        c->x = S->x; c->z = S->z;
        c->y = S->y + 0x6400 > (v->over_alt << 8) ? S->y + 0x6400 : (v->over_alt << 8);
        c->yaw = S->yaw; c->pitch = 0x870;
        break;
    }
    }
    if (v->mode != CAM_FREE) c->zoom = v->zoom + zbias;
    c->vx = 0; c->vy = 0; c->vw = 320;
    c->vh = (v->mode == CAM_COCKPIT && v->panel) ? 131 : 199;
}

static bool parse3(const char *s, int32_t *a, int32_t *b, int32_t *c)
{
    long x, y, z;
    if (sscanf(s, "%ld,%ld,%ld", &x, &y, &z) != 3) return false;
    *a = (int32_t)x; *b = (int32_t)y; *c = (int32_t)z;
    return true;
}

int view_main(int argc, char **argv)
{
    const char *data = "su25", *mission = NULL, *shot = NULL, *cam = "cockpit";
    int over_alt = 1000, year = 1991, variant = 0, tod = 0, zoom = 7, detail = 2;
    unsigned seed = 2; /* mission_init order: lands RECON/TANKS/FUEL 1991 at Brody like the DOSBox captures */
    bool headless = false, overlay = false, noplayer = false, have_pos = false, have_hpr = false, have_start = false;
    int32_t pos[3] = {0}, hpr[3] = {0}, start[3] = {0};
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *n = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--view")) continue;
        else if (!strcmp(a, "--data") && n) data = argv[++i];
        else if (!strcmp(a, "--year") && n) year = atoi(argv[++i]);
        else if (!strcmp(a, "--mission") && n) mission = argv[++i];
        else if (!strcmp(a, "--variant") && n) variant = atoi(argv[++i]);
        else if (!strcmp(a, "--seed") && n) seed = (unsigned)atoi(argv[++i]);
        else if (!strcmp(a, "--tod") && n) tod = atoi(argv[++i]) % 5;
        else if (!strcmp(a, "--alt") && n) over_alt = atoi(argv[++i]);
        else if (!strcmp(a, "--detail") && n) detail = atoi(argv[++i]);
        else if (!strcmp(a, "--cam") && n) cam = argv[++i];
        else if (!strcmp(a, "--zoom") && n) zoom = atoi(argv[++i]);
        else if (!strcmp(a, "--pos") && n) have_pos = parse3(argv[++i], &pos[0], &pos[1], &pos[2]);
        else if (!strcmp(a, "--hpr") && n) have_hpr = parse3(argv[++i], &hpr[0], &hpr[1], &hpr[2]);
        else if (!strcmp(a, "--start") && n) have_start = parse3(argv[++i], &start[0], &start[1], &start[2]);
        else if (!strcmp(a, "--shot") && n) shot = argv[++i];
        else if (!strcmp(a, "--headless")) headless = true;
        else if (!strcmp(a, "--cockpit")) overlay = true;
        else if (!strcmp(a, "--noplayer")) noplayer = true;
        else {
            fprintf(stderr, "usage: sturmovik --view [--data DIR] [--year 1991] [--mission recon.s] [--variant N] [--seed N]\n"
                            "        [--tod 0..4] [--detail 0..2] [--alt 1000] [--cam cockpit|panel|chase|side|side2|front|reverse|over|free] [--zoom 7]\n"
                            "        [--start X,Z,HEADING] [--pos X,Y,Z] [--hpr YAW,PITCH,ROLL] [--shot OUT.ppm] [--headless] [--cockpit] [--noplayer]\n");
            return 2;
        }
    }
    if (ea_open(data) != 0 || exe_load(data) != 0 || fx_init() != 0) {
        fprintf(stderr, "cannot open game data in '%s' (need SU25.EXE and SU25.0-6)\n", data);
        return 1;
    }
    size_t n;
    uint8_t *pal = ea_load("palette.2", &n);
    if (!pal || n < 768) return 1;
    memcpy(g_fb.palette, pal, 768);
    free(pal);

    char wname[16];
    snprintf(wname, sizeof wname, "%d.w", year);
    wfile wf, mf;
    if (wfile_load(wname, &wf) != 0) return 1;
    bool have_m = mission && wfile_load(mission, &mf) == 0;
    wscene sc;
    wscene_build(&sc, &wf, have_m ? &mf : NULL, variant, 0, year - 1991, seed);

    render_set_detail(detail);
    rworld w;
    rworld_init(&w, 0x43080, 0x43080);
    w.sky = k_sky[tod];
    w.ground = k_ground[tod];
    viewer v = {0};
    v.zoom = zoom;
    v.over_alt = over_alt;
    v.panel = true;
    /* player start: mission start position, z -= 1500 units (1068:8a23) */
    int32_t px = sc.start[0] << 8, pz = (sc.start[2] << 8) - 0x5dc00;
    int heading = sc.start_heading;
    if (have_start) { px = start[0] << 8; pz = start[1] << 8; heading = start[2]; }
    /* mission_load_world: the player (global list) and its shadow, created before the files */
    uint16_t su25 = model_desc_by_name("su25"), su25sh = model_desc_by_name("su25sh");
    v.player = rworld_add(&w, su25, px, exe_u16(exe_dsa(su25) + 0x28), pz, heading, true);
    v.shadow = rworld_add(&w, su25sh, px, 0, pz, heading, true);
    /* parked attitude: the flight model holds the Su-25 1 degree nose-up on its gear (pitch 8,
     * fitted against DOSBox captures; the FM code that sets it is not traced yet) */
    v.player->pitch = 8;
    v.player->flags &= ~OBJ_STATIC;
    v.player->flags |= OBJ_GEAR;
    for (int i = 0; i < sc.n; i++) {
        wobj *o = &sc.o[i];
        int32_t y = (o->y << 8) + exe_u16(exe_dsa(o->desc) + 0x28);
        rworld_add(&w, o->desc, o->x << 8, y, o->z << 8, o->heading, o->global);
    }
    if (tod == 1 || tod == 2) v.stars = rworld_add(&w, model_desc_by_name("stars"), 0, 0, 0, 0, true);
    rworld_build(&w);

    if (!strcmp(cam, "cockpit")) v.mode = CAM_COCKPIT, v.panel = false;
    else if (!strcmp(cam, "panel")) v.mode = CAM_COCKPIT;
    else if (!strcmp(cam, "chase")) v.mode = CAM_CHASE;
    else if (!strcmp(cam, "side")) v.mode = CAM_SIDE;
    else if (!strcmp(cam, "side2")) v.mode = CAM_SIDE2;
    else if (!strcmp(cam, "front")) v.mode = CAM_FRONT;
    else if (!strcmp(cam, "reverse")) v.mode = CAM_REVERSE;
    else if (!strcmp(cam, "over")) v.mode = CAM_OVER;
    else v.mode = CAM_FREE;
    if (have_pos || have_hpr || v.mode == CAM_FREE) {
        rcamera c;
        make_camera(&v, &c);
        v.free = c;
        if (have_pos) { v.free.x = pos[0] << 8; v.free.y = pos[1] << 8; v.free.z = pos[2] << 8; }
        if (have_hpr) { v.free.yaw = norm(hpr[0]); v.free.pitch = norm(hpr[1]); v.free.roll = norm(hpr[2]); }
        v.free.zoom = zoom;
        v.free.vh = 199;
        v.mode = CAM_FREE;
    }
    fprintf(stderr, "world %s%s%s: %d objects, player at %d,%d heading %d\n", wname, have_m ? " + " : "",
            have_m ? mission : "", w.npool, px >> 8, pz >> 8, heading);

    /* --cockpit: composite CP_FRG2.PIC over the 3D view (its window colour is transparent);
     * an approximation of the *.msk cockpit blit, for comparisons with the original */
    picture cp = {0};
    int cp_key = -1;
    if (overlay && pic_load("CP_FRG2.PIC", &cp) == 0) cp_key = cp.px[40 * cp.w + 160];

    if (plat_init("Sturmovik view", 3, headless || shot) != 0) return 1;
    bool quit = false;
    while (!quit) {
        rcamera c;
        make_camera(&v, &c);
        bool hide = v.mode == CAM_COCKPIT || noplayer;
        if (hide) v.player->flags &= ~OBJ_ACTIVE;
        if (v.stars) { v.stars->x = c.x; v.stars->y = c.y; v.stars->z = c.z; }
        memset(g_fb.pixels, 0, sizeof g_fb.pixels);
        rstats st;
        render_view(&g_fb, &w, &c, &st);
        v.player->flags |= OBJ_ACTIVE;
        if (cp_key >= 0 && v.mode == CAM_COCKPIT && v.panel) pic_blit(&cp, g_fb.pixels, SCREEN_W, SCREEN_H, 0, 0, cp_key);
        if (shot) {
            plat_screenshot(&g_fb, shot);
            fprintf(stderr, "cam %d,%d,%d hpr %d,%d,%d zoom %d: %d objects, %d faces\n", c.x >> 8, c.y >> 8, c.z >> 8,
                    c.yaw, c.pitch, c.roll, c.zoom, st.objects_drawn, st.faces_drawn);
            break;
        }
        plat_present(&g_fb);
        int key;
        if (!plat_poll(&key)) break;
        if (key && v.mode != CAM_FREE && key != SDLK_F1 && key != SDLK_F2 && key != SDLK_F4 && key != SDLK_F5 &&
            key != SDLK_F9 && key != SDLK_BACKSPACE && key != SDLK_ESCAPE && key != '+' && key != '-' && key != '=') {
            v.free = c;
            v.mode = CAM_FREE;
        }
        rcamera *f = &v.free;
        int32_t step = 40 << 8;
        switch (key) {
        case SDLK_ESCAPE: quit = true; break;
        case SDLK_F1: v.mode = CAM_COCKPIT; break;
        case SDLK_F2: v.mode = CAM_REVERSE; break;
        case SDLK_F4: v.mode = v.mode == CAM_SIDE ? CAM_SIDE2 : CAM_SIDE; break;
        case SDLK_F5: v.mode = v.mode == CAM_CHASE ? CAM_FRONT : CAM_CHASE; break;
        case SDLK_F9: /* 1068:0812 */
            if (v.mode == CAM_OVER) v.over_alt += v.over_alt < 1000 ? 250 : v.over_alt < 10000 ? 1000 : v.over_alt < 50000 ? 2500 : 5000;
            v.mode = CAM_OVER;
            break;
        case SDLK_BACKSPACE: v.panel = !v.panel; break;
        case '+': case '=': if (v.zoom < 12) v.zoom++; f->zoom = v.zoom; break;
        case '-': if (v.zoom > 6) v.zoom--; f->zoom = v.zoom; break;
        case SDLK_LEFT: f->yaw = norm(f->yaw + 40); break;
        case SDLK_RIGHT: f->yaw = norm(f->yaw - 40); break;
        case SDLK_PAGEUP: f->pitch = norm(f->pitch + 40); break;
        case SDLK_PAGEDOWN: f->pitch = norm(f->pitch - 40); break;
        case SDLK_UP: case 'w': f->x -= (int32_t)((int64_t)step * fx_sin(f->yaw) >> 14); f->z += (int32_t)((int64_t)step * fx_cos(f->yaw) >> 14); break;
        case SDLK_DOWN: case 's': f->x += (int32_t)((int64_t)step * fx_sin(f->yaw) >> 14); f->z -= (int32_t)((int64_t)step * fx_cos(f->yaw) >> 14); break;
        case 'a': f->y += step / 2; break;
        case 'z': f->y -= step / 2; break;
        case 'p': printf("--pos %d,%d,%d --hpr %d,%d,%d --zoom %d\n", f->x >> 8, f->y >> 8, f->z >> 8, f->yaw, f->pitch, f->roll, f->zoom); fflush(stdout); break;
        default: break;
        }
        plat_delay(16);
    }
    plat_shutdown();
    if (cp.px) pic_free(&cp);
    rworld_free(&w);
    wscene_free(&sc);
    if (have_m) wfile_free(&mf);
    wfile_free(&wf);
    model_free_all();
    exe_free();
    ea_close();
    return 0;
}
