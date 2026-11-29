/* --view: load a campaign world (+ optional mission), place the player like mission_load_world
 * 1068:7e8e and render it through the original camera modes (game_main 1068:0c63..11d4).
 *
 *   sturmovik --view [--data DIR] [--year 1991] [--mission recon.s] [--variant N] [--seed N]
 *                    [--tod 0..4] [--detail 0..2] [--alt 1000] [--cam cockpit|panel|chase|side|front|reverse|over|free]
 *                    [--pos X,Y,Z] [--hpr YAW,PITCH,ROLL] [--zoom N] [--start X,Z,HEADING]
 *                    [--shot OUT.ppm] [--headless] [modern display options: --res N --aspect A --view-dist M ...]
 *
 * Interactive: arrows turn, PgUp/PgDn pitch, A/Z altitude, W/S move, F1/F2/F4/F5/F9 views,
 * +/- zoom, Backspace panel, P print camera, Esc quit.
 *
 * Flight-model dev mode (src/fm.c; the player starts parked at the mission start):
 *   sturmovik --fly [view options]      arrows nudge the stick by 36 like the original's keyboard
 *       control (Up = push), keypad 5 / Space centres it; 1-5 throttle presets, ] [ throttle +/-,
 *       g gear, b brakes, v airbrake; F1/F2/F4/F5/F9 views, Esc quit
 *   sturmovik --fly-script FILE [--frames N] [--csv OUT.csv] [--shot OUT.ppm] [view options]
 *       headless, --ticks N (default 6) per frame; FILE lines "FRAME key K" / "FRAME stick X Y" (# comments);
 *       writes a CSV trace and the last frame. */
#include "view.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_keycode.h>

#include "ealib.h"
#include "exe.h"
#include "fixmath.h"
#include "fm.h"
#include "model.h"
#include "modern.h"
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

/* ------------------------------------------------------------------ --fly */
typedef struct {
    int frame, key, sx, sy; /* key 0 = stick event */
} fly_ev;

static int fly_load_script(const char *path, fly_ev **out)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    int n = 0, cap = 0;
    fly_ev *ev = NULL;
    char line[256];
    while (fgets(line, sizeof line, fp)) {
        char cmd[16], arg[16];
        int fr, x = 0, y = 0;
        if (line[0] == '#' || sscanf(line, "%d %15s", &fr, cmd) != 2) continue;
        fly_ev e = {fr, 0, 0, 0};
        if (!strcmp(cmd, "key") && sscanf(line, "%*d %*s %15s", arg) == 1)
            e.key = (arg[0] == '0' && arg[1] == 'x') ? (int)strtol(arg, NULL, 16) : (unsigned char)arg[0];
        else if (!strcmp(cmd, "stick") && sscanf(line, "%*d %*s %d %d", &x, &y) == 2)
            e.sx = x, e.sy = y;
        else
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 64;
            fly_ev *g = realloc(ev, sizeof *ev * (size_t)cap);
            if (!g) break;
            ev = g;
        }
        ev[n++] = e;
    }
    fclose(fp);
    *out = ev;
    return n;
}

/* fm_create on the parked player; world bounds DS:e62f..e641 as mission_init 1068:aad5 sets
 * them: 0 .. DS:1dfa/1e06[year] */
static void fly_init(fm_t *f, int year, int32_t x, int32_t y, int32_t z, int heading)
{
    size_t nd = 0, ne = 0;
    uint8_t *fmd = ea_load("su25.fmd", &nd), *fme = ea_load("su25.fme", &ne);
    memset(f, 0, sizeof *f);
    fm_place(f, x, y, z, heading);
    if (!fmd || fm_init(f, fmd, (int)nd, fme, (int)ne, (uint16_t)y, 0) != 0) fprintf(stderr, "su25.fmd missing\n");
    free(fmd);
    free(fme);
    int yi = (year - 1991) & 3;
    f->world_min_x = f->world_min_z = 0;
    f->world_max_x = (int32_t)exe_u32(exe_dsa((uint16_t)(0x1dfa + 4 * yi)));
    f->world_max_z = (int32_t)exe_u32(exe_dsa((uint16_t)(0x1e06 + 4 * yi)));
    f->clock = 0x1000;
    f->clock_sec = 0x10;
    f->b[0x298] = (uint8_t)(f->clock - 5); /* +0x298: clock of the last update */
    f->b[0x299] = (uint8_t)((f->clock - 5) >> 8);
}

static int32_t fly_runway(void *u) { return -1; } /* no runway lists yet: land anywhere */

static void fly_sync(const fm_t *f, robj *pl, robj *sh)
{
    pl->x = fm_x(f);
    pl->y = fm_y(f);
    pl->z = fm_z(f);
    pl->yaw = (int16_t)fm_heading(f);
    pl->pitch = (int16_t)fm_pitch(f);
    pl->roll = (int16_t)fm_roll(f);
    if (fm_gear_down(f)) pl->flags |= OBJ_GEAR;
    else pl->flags &= ~OBJ_GEAR;
    if (sh) {
        sh->x = pl->x;
        sh->z = pl->z;
        sh->yaw = pl->yaw;
    }
}

static void fly_csv_row(FILE *fp, int frame, const fm_t *f)
{
    if (!fp) return;
    fprintf(fp, "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n", frame, (int)f->clock, (int)fm_x(f),
            (int)fm_y(f), (int)fm_z(f), fm_heading(f), fm_pitch(f), fm_roll(f), fm_status(f), (int)fm_speed(f),
            fm_speed_kts(f), (int)fm_climb(f), (int)fm_gload(f), (int)fm_l(f, 0x21e), (int)fm_thrust(f),
            (int)fm_throttle(f), (int)fm_fuel(f), fm_gear_down(f));
}

static int clamp_stick(int v) { return v < -110 ? -110 : v > 110 ? 110 : v; }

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
    const char *fly_script = NULL, *csv = NULL;
    bool fly = false;
    int frames = 0, fly_dt = 6;
    int over_alt = 1000, year = 1991, variant = 0, tod = 0, zoom = 7, detail = 2;
    unsigned seed = 2; /* mission_init order: lands RECON/TANKS/FUEL 1991 at Brody like the DOSBox captures */
    bool headless = false, overlay = false, noplayer = false, have_pos = false, have_hpr = false, have_start = false;
    int32_t pos[3] = {0}, hpr[3] = {0}, start[3] = {0};
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *n = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--view")) continue;
        else if (!strcmp(a, "--fly")) fly = true;
        else if (!strcmp(a, "--fly-script") && n) fly = true, fly_script = argv[++i], headless = true;
        else if (!strcmp(a, "--frames") && n) frames = atoi(argv[++i]);
        else if (!strcmp(a, "--ticks") && n) fly_dt = atoi(argv[++i]);
        else if (!strcmp(a, "--csv") && n) csv = argv[++i];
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
        else if (modern_arg(argc, argv, &i)) continue;
        else {
            fprintf(stderr, "usage: sturmovik --view [--data DIR] [--year 1991] [--mission recon.s] [--variant N] [--seed N]\n"
                            "        [--tod 0..4] [--detail 0..2] [--alt 1000] [--cam cockpit|panel|chase|side|side2|front|reverse|over|free] [--zoom 7]\n"
                            "        [--start X,Z,HEADING] [--pos X,Y,Z] [--hpr YAW,PITCH,ROLL] [--shot OUT.ppm] [--headless] [--cockpit] [--noplayer]\n"
                            "       sturmovik --fly | --fly-script FILE [--frames N] [--csv OUT.csv] [view options]\n");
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

    render_detail_startup(detail);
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
    robj *spheres;
    render_add_sky_objects(&w, tod, detail, &v.stars, &spheres);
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
    rworld_build(&w);
    render_set_detail(&w, detail);

    static fm_t fmst;
    fly_ev *fev = NULL;
    int nfev = 0, fevi = 0, frame = 0;
    FILE *csvf = NULL;
    if (fly) {
        fly_init(&fmst, year, px, exe_u16(exe_dsa(su25) + 0x28), pz, heading);
        fmst.hooks.runway_a = fly_runway;
        fly_sync(&fmst, v.player, v.shadow);
        if (fly_script && (nfev = fly_load_script(fly_script, &fev)) < 0) {
            fprintf(stderr, "cannot read %s\n", fly_script);
            return 1;
        }
        if (fly_script && !frames) frames = nfev ? fev[nfev - 1].frame + 500 : 1000;
        if (csv && (csvf = fopen(csv, "wb")))
            fprintf(csvf, "frame,clock,x,y,z,heading,pitch,roll,status,speed,kts,climb,g,aoa,thrust,throttle,fuel,gear\n");
    }
    uint64_t fly_t0 = 0;
    int32_t fly_ticks = 0;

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

    modern_args_apply();
    {
        int ww, wh;
        modern_window_size(&ww, &wh);
        plat_set_window(ww, wh, g_modern.fullscreen);
    }
    if (plat_init("Sturmovik view", 3, headless || shot) != 0) return 1;
    bool quit = false;
    if (fly && !fly_script) fly_t0 = plat_ticks_ms();
    while (!quit) {
        if (fly && fly_script) {
            for (; frame < frames; frame++) {
                for (; fevi < nfev && fev[fevi].frame <= frame; fevi++) {
                    if (fev[fevi].key) fm_key(&fmst, fev[fevi].key);
                    else fm_set_stick(&fmst, fev[fevi].sx, fev[fevi].sy);
                }
                fm_step(&fmst, fly_dt);
                fly_csv_row(csvf, frame, &fmst);
            }
            fly_sync(&fmst, v.player, v.shadow);
            fprintf(stderr, "fly: %d frames, status %d, pos %d,%d,%d hdg %d pitch %d roll %d, %d kts, fuel %d\n", frame,
                    fm_status(&fmst), (int)(fm_x(&fmst) >> 8), (int)(fm_y(&fmst) >> 8), (int)(fm_z(&fmst) >> 8),
                    fm_heading(&fmst), fm_pitch(&fmst), fm_roll(&fmst), fm_speed_kts(&fmst), (int)(fm_fuel(&fmst) >> 8));
            if (!shot) break;
        } else if (fly) {
            int32_t due = (int32_t)((plat_ticks_ms() - fly_t0) * 256 / 1000);
            int d = (int)(due - fly_ticks);
            if (d >= 5) { /* frame_wait_min_ticks: at most ~51 updates per second */
                if (d > 64) d = 64;
                fly_ticks = due;
                fm_step(&fmst, d);
                fly_csv_row(csvf, frame++, &fmst);
            }
            fly_sync(&fmst, v.player, v.shadow);
        }
        rcamera c;
        make_camera(&v, &c);
        bool hide = v.mode == CAM_COCKPIT || noplayer;
        if (hide) v.player->flags &= ~OBJ_ACTIVE;
        render_follow_camera(v.stars, spheres, &c);
        memset(g_fb.pixels, 0, sizeof g_fb.pixels);
        rstats st;
        modern_frame_begin();
        render_view(&g_fb, &w, &c, &st);
        modern_frame_render(&w, &c);
        v.player->flags |= OBJ_ACTIVE;
        if (cp_key >= 0 && v.mode == CAM_COCKPIT && v.panel) pic_blit(&cp, g_fb.pixels, SCREEN_W, SCREEN_H, 0, 0, cp_key);
        if (shot) {
            if (!modern_screenshot(&g_fb, 0, 0, shot)) plat_screenshot(&g_fb, shot);
            fprintf(stderr, "cam %d,%d,%d hpr %d,%d,%d zoom %d: %d objects, %d faces\n", c.x >> 8, c.y >> 8, c.z >> 8,
                    c.yaw, c.pitch, c.roll, c.zoom, st.objects_drawn, st.faces_drawn);
            break;
        }
        if (!modern_present(&g_fb, 0, 0)) plat_present(&g_fb);
        int key;
        if (!plat_poll(&key)) break;
        if (fly && key) {
            int k = 0, sx = fmst.stick_x, sy = fmst.stick_y;
            bool used = true;
            switch (key) {
            case SDLK_UP: sy = clamp_stick(sy - 36); break;
            case SDLK_DOWN: sy = clamp_stick(sy + 36); break;
            case SDLK_LEFT: sx = clamp_stick(sx - 36); break;
            case SDLK_RIGHT: sx = clamp_stick(sx + 36); break;
            case SDLK_KP_5: case SDLK_SPACE: sx = sy = 0; break;
            case ']': k = 0x36; break;
            case '[': k = 0x60; break;
            default:
                if ((key >= '1' && key <= '5') || key == 'g' || key == 'b' || key == 'v') k = key;
                else used = false;
                break;
            }
            fm_set_stick(&fmst, sx, sy);
            if (k) fm_key(&fmst, k);
            if (used) key = 0;
        }
        if (key && !fly && v.mode != CAM_FREE && key != SDLK_F1 && key != SDLK_F2 && key != SDLK_F4 && key != SDLK_F5 &&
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
    if (csvf) fclose(csvf);
    free(fev);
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
