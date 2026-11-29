/* In-flight game loop: port of game_main's sim loop 1068:02c1..14a9 (see game.h).
 *
 * Frame order (game_main):
 *   game_clock_tick 1068:ae28 -> end check (clock_sec > DS:cd88) -> keys (autofire, key queue
 *   1068:dca5, kbd_get_key_nowait, the big switch 1068:046a) -> joystick -> player_aircraft_update
 *   2e81:00bc -> shadow sync -> AI/damage/detection/waypoints/lights -> camera by view mode
 *   (table 1068:11b4) -> render_view -> draw_hud -> cockpit -> sound_update_frame -> present ->
 *   projectiles/explosions/smoke/eject/decoys -> loop.
 *
 * Time: game_clock_tick measures dt = timer ticks (256 Hz) since the previous frame, << DS:e665,
 * clamped to 1..128. On MCGA nothing caps the frame rate (frame_wait_min_ticks 382d:028c only
 * runs on page-flip hardware, DS:dcf3 bit 1), so dt is simply the real frame time. The flight
 * model cannot rotate at dt <= 5 (docs/re/subsystems.md sec. 6), so interactive play waits for at
 * least g_game_opts.min_ticks (6, ~43 fps) per frame; headless runs use a fixed dt. */
#include "game.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compat.h"

#include "ai.h"
#include "ai_ext.h"
#include "career.h"
#include "cockpit.h"
#include "collide.h"
#include "ealib.h"
#include "exe.h"
#include "fixmath.h"
#include "frontend.h"
#include "gfx.h"
#include "help.h"
#include "hud.h"
#include "input.h"
#include "menu.h"
#include "mission.h"
#include "model.h"
#include "platform.h"
#include "modern.h"
#include "render_int.h"
#include "sound.h"
#include "damage.h"
#include "weapons.h"
#include "geom.h"

game_t g_game;
game_options g_game_opts = {NULL, 6, 6, 200000, NULL, 0};


void game_message(const char *text, int seconds) { hud_message(text, seconds); }

/* apply_time_of_day 1068:ac81, MCGA columns of DS:1e18 (sky) / DS:1e22 (ground) */
static const uint8_t k_sky[5] = {0x73, 0xe1, 0x00, 0x6a, 0x07};
static const uint8_t k_ground[5] = {0x5a, 0x54, 0x08, 0x52, 0x07};

/* ------------------------------------------------------------------ time */

static uint32_t g_fake_ticks;    /* headless timer */
static uint64_t g_ms0;
static uint32_t g_last_ticks;    /* DS:e601: timer ticks at the last game_clock_tick */

static bool headless(void) { return g_game_opts.script != NULL || !input_interactive(); }

static uint32_t timer_ticks(void) /* DS:e605: the 256 Hz INT 8 counter */
{
    if (headless()) return g_fake_ticks;
    return (uint32_t)((plat_ticks_ms() - g_ms0) * 256 / 1000);
}

static void game_clock_reset(game_t *g) /* 1068:ae00 */
{
    g_last_ticks = timer_ticks();
    g->time_accel = 0;
    g->clock = 0;
    g->clock_sec = 0;
    g->frame_dt = 1;
}

static void game_clock_resync(void) { g_last_ticks = timer_ticks(); } /* 1068:aeae */

static void game_clock_tick(game_t *g) /* 1068:ae28 */
{
    uint32_t t = timer_ticks();
    int16_t dt = (int16_t)((uint16_t)(t - g_last_ticks) << (g->time_accel & 0x1f));
    if (dt < 1) dt = 1;
    if (dt > 0x80) dt = 0x80;
    g->frame_dt = dt;
    g->clock += (uint32_t)dt;
    g->clock_sec = (uint16_t)(g->clock >> 8);
    g_last_ticks = t;
    ai_ext_clock_tick(g->clock_sec); /* expired radar illuminations DS:e64c (b6b6) */
}

/* ------------------------------------------------------------------ aircraft shadows */

static void ac_shadow_release(game_t *g, int i) /* 1068:9e69 */
{
    if (!g->ac_shadow_owner[i]) return;
    uint8_t *b = ai_brain(g->ac_shadow_owner[i]);
    if (b) b[5] &= ~8;
    g->ac_shadow[i]->flags &= ~OBJ_ACTIVE;
    g->ac_shadow_owner[i] = 0;
}

static uint16_t robj_id(game_t *g, const robj *o)
{
    for (int id = 1; id < g->nobjmap; id++)
        if (g->objmap[id] == o) return (uint16_t)id;
    return 0;
}

static int32_t dist_xz(const robj *a, int32_t x, int32_t z) /* dist_xz 1068:97ac */
{
    int32_t dx = a->x - x, dz = a->z - z;
    return (dx < 0 ? -dx : dx) + (dz < 0 ? -dz : dz);
}

/* maybe_activate_near_camera 1068:9e9e(camera x, z): at HIGH detail, once a second, airborne-class
 * objects (aircraft and helicopters with a brain, class +0x12 <= 1) within 0x138800 raw (5000
 * units, XZ Manhattan) of the camera get one of the 5 shadows (DS:1d8e maps the model to its
 * shadow model, default su25sh) and are woken; not under overcast/storm (DS:e669 1, 4). Every
 * frame the shadows follow their owners' x, z and heading (y stays 0). */
static void ac_shadow_update(game_t *g)
{
    int32_t cx = g->cam.x, cz = g->cam.z;
    if (g_career.detail < 2) {
        if (g_career.detail != g->ac_shadow_detail) {
            g->ac_shadow_detail = g_career.detail;
            for (int i = 4; i >= 0; i--) ac_shadow_release(g, i);
        }
        return;
    }
    if (g->clock_sec != g->ac_shadow_sec) {
        g->ac_shadow_sec = g->clock_sec;
        for (int i = 4; i >= 0; i--) {
            uint16_t id = g->ac_shadow_owner[i];
            if (!id) continue;
            const robj *o = g->objmap[id];
            if (!o || !(o->flags & OBJ_ACTIVE) || o->desc == 0x52c6 || dist_xz(o, cx, cz) > 0x138800) ac_shadow_release(g, i);
        }
        if (g_career.weather != 4 && g_career.weather != 1)
            for (robj *o = g->world.global; o; o = o->next) {
                if ((o->flags & 0x801) != 0x801 || o == g->player || o->desc == 0x52c6) continue;
                uint16_t id = robj_id(g, o);
                uint8_t *b = id ? ai_brain(id) : NULL;
                if (!b || id > g_mis.nobj) continue;
                uint16_t cls = g_mis.obj[id - 1].cls;
                if (!cls || !(exe_u8(exe_dsa((uint16_t)(cls + 0x16))) & 4) || exe_u8(exe_dsa((uint16_t)(cls + 0x12))) > 1) continue;
                if (dist_xz(o, cx, cz) > 0x138800 || (b[5] & 8)) continue;
                int i = 4;
                while (i >= 0 && g->ac_shadow_owner[i]) i--;
                if (i < 0) continue;
                g->ac_shadow_owner[i] = id;
                b[5] |= 8;
                ai_wake_object(id);
                robj *sh = g->ac_shadow[i];
                sh->flags |= OBJ_ACTIVE;
                uint16_t a = 0x1d8e;
                while (exe_u16(exe_dsa(a)) && exe_u16(exe_dsa(a)) != o->desc) a += 4;
                sh->desc = exe_u16(exe_dsa((uint16_t)(a + 2)));
            }
    }
    static int trace = -1;
    if (trace < 0) trace = getenv("SU_SHADOW_TRACE") != NULL;
    for (int i = 4; i >= 0; i--) {
        uint16_t id = g->ac_shadow_owner[i];
        if (!id) continue;
        const robj *o = g->objmap[id];
        robj *sh = g->ac_shadow[i];
        if (trace && !(g->frame % 100))
            fprintf(stderr, "shadow: f %u slot %d obj %u desc %x -> %x at %d,%d (y %d)\n", g->frame, i, id, o->desc, sh->desc,
                    o->x >> 8, o->z >> 8, o->y >> 8);
        sh->x = o->x, sh->z = o->z, sh->yaw = o->yaw;
    }
}

/* ------------------------------------------------------------------ screen shake (382d) */

void game_shake_start(game_t *g, int axis, int ticks) /* 382d:01e3 / 020f */
{
    g->shake_ph[axis] = 0;
    uint32_t end = g->clock + (uint16_t)ticks;
    if (end > g->shake_until[axis]) g->shake_until[axis] = end;
}

static void shake_reset(game_t *g) /* shake_shutdown 382d:01dd -> shake_reset 01c3 */
{
    g->shake_until[0] = g->shake_until[1] = 0;
    g->shake_ph[0] = g->shake_ph[1] = 0;
}

/* shake_tick 382d:023b runs from the timer ISR every 8 ticks: in the cockpit view each axis
 * toggles while the clock is before its end, else it is 0. Here the steps since the last frame
 * are applied at once. */
static void shake_update(game_t *g)
{
    uint32_t steps = (g->clock >> 3) - (g->shake_tick >> 3);
    g->shake_tick = g->clock;
    if (!steps) return;
    if (!g->cockpit_hud) {
        g->shake_ph[0] = g->shake_ph[1] = 0;
        return;
    }
    for (int a = 0; a < 2; a++) {
        if (g->clock >= g->shake_until[a]) g->shake_ph[a] = 0;
        else if (steps & 1) g->shake_ph[a] ^= a ? 0xff : 1;
    }
}

/* shake_apply 382d:0158 on VGA (mode 4, DS:de43 set): CRTC start address = DS:30c4 +
 * (DS:30c5 & 0x50): one unit = 4 pixels in mode 13h, 0x50 = one 320-pixel row. The picture
 * moves 4 px left / 1 row up; what scrolls in is video memory past the page (black here). */
static void shake_offset(const game_t *g, int *dx, int *dy) /* the same shift for the modern display */
{
    *dx = (g->shake_ph[0] & 1) * 4;
    *dy = (g->shake_ph[1] & 0x50) ? 1 : 0;
}

static const framebuffer *shake_frame(game_t *g, framebuffer *tmp)
{
    int off = (g->shake_ph[0] & 1) * 4 + (g->shake_ph[1] & 0x50) * 4;
    if (!off) return g->fb;
    memcpy(tmp->palette, g->fb->palette, sizeof tmp->palette);
    memcpy(tmp->pixels, g->fb->pixels + off, sizeof tmp->pixels - (size_t)off);
    memset(tmp->pixels + sizeof tmp->pixels - off, 0, (size_t)off);
    return tmp;
}

/* wait for the next frame: interactive = at least min_ticks since the last clock tick */
static void frame_pace(game_t *g)
{
    if (headless()) {
        g_fake_ticks += (uint32_t)(g_game_opts.ticks > 0 ? g_game_opts.ticks : 6);
        return;
    }
    int min = g_game_opts.min_ticks > 0 ? g_game_opts.min_ticks : 6, dx, dy;
    shake_offset(g, &dx, &dy);
    /* with interpolation (modern display) the wait shows in-between frames */
    while ((int)(timer_ticks() - g_last_ticks) < (min >> g->time_accel ? min >> g->time_accel : 1))
        if (!modern_idle(g->fb, dx, dy)) plat_delay(1);
}

/* ------------------------------------------------------------------ flight script */

typedef struct {
    int frame, key, sx, sy; /* key: >0 DOS code, 0 stick, -1 shot, -2 end */
    char *arg;
} gev;
static gev *g_ev;
static int g_nev, g_evi;

static const struct {
    const char *name;
    int code;
} k_keynames[] = {
    {"Enter", 0x0d}, {"Esc", 0x1b}, {"BS", 0x08}, {"Space", ' '}, {"Tab", 0x09},
    {"Up", 0x4800}, {"Down", 0x5000}, {"Left", 0x4b00}, {"Right", 0x4d00}, {"Home", 0x4700},
    {"End", 0x4f00}, {"PgUp", 0x4900}, {"PgDn", 0x5100}, {"Kp5", 0x4c00}, {"KpMinus", 0x4a00},
    {"KpPlus", 0x4e00}, {"F1", 0x3b00}, {"F2", 0x3c00}, {"F3", 0x3d00}, {"F4", 0x3e00},
    {"F5", 0x3f00}, {"F6", 0x4000}, {"F7", 0x4100}, {"F8", 0x4200}, {"F9", 0x4300},
    {"F10", 0x4400}, {"F12", 0x8600}, {"sF4", 0x3e02}, {"sF5", 0x3f02}, {"sF6", 0x4002}, {"sF9", 0x4302},
    {"CtrlC", 0x03}, {"CtrlP", 0x10}, {"CtrlQ", 0x11}, {"CtrlR", 0x12}, {"Comma", ','},
};

static int parse_key(const char *a)
{
    if (a[0] == '0' && a[1] == 'x') return (int)strtol(a, NULL, 16);
    for (size_t i = 0; i < sizeof k_keynames / sizeof k_keynames[0]; i++)
        if (!strcasecmp(a, k_keynames[i].name)) return k_keynames[i].code;
    if (a[0] && !a[1]) return (unsigned char)a[0];
    fprintf(stderr, "game script: unknown key '%s'\n", a);
    return 0;
}

static bool load_script(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "cannot read %s\n", path);
        return false;
    }
    char line[512];
    int cap = 0;
    while (fgets(line, sizeof line, fp)) {
        char cmd[16], arg[400];
        int fr, x = 0, y = 0;
        if (line[0] == '#' || sscanf(line, "%d %15s", &fr, cmd) != 2) continue;
        gev e = {fr, 0, 0, 0, NULL};
        arg[0] = 0;
        sscanf(line, "%*d %*s %399s", arg);
        if (!strcmp(cmd, "key")) e.key = parse_key(arg);
        else if (!strcmp(cmd, "stick") && sscanf(line, "%*d %*s %d %d", &x, &y) == 2) e.sx = x, e.sy = y;
        else if (!strcmp(cmd, "shot")) e.key = -1, e.arg = strdup(arg);
        else if (!strcmp(cmd, "end")) e.key = -2;
        else if (!strcmp(cmd, "lever")) e.key = -5, e.arg = strdup(arg); /* test aid: absolute throttle axis at PCT */
        else if (!strcmp(cmd, "launch")) { /* test aid: object ID launches weapon DEF (hex) at the player */
            e.key = -4;
            e.arg = strdup(strstr(line, "launch") + 6);
        } else if (!strcmp(cmd, "place")) { /* test aid: park the aircraft at start + (dx, dz) units, heading */
            e.key = -3;
            const char *r = strstr(line, "place") + 5;
            e.arg = strdup(r);
        }
        else continue;
        if (e.key == 0 && strcmp(cmd, "stick")) continue;
        if (g_nev == cap) {
            cap = cap ? cap * 2 : 64;
            g_ev = realloc(g_ev, sizeof *g_ev * (size_t)cap);
        }
        g_ev[g_nev++] = e;
    }
    fclose(fp);
    return true;
}

static void free_script(void)
{
    for (int i = 0; i < g_nev; i++) free(g_ev[i].arg);
    free(g_ev);
    g_ev = NULL;
    g_nev = g_evi = 0;
}

/* ------------------------------------------------------------------ keys */

#define KEYQ 16
static int g_keyq[KEYQ], g_keyq_n; /* key_queue_push 1068:dc88 / key_queue_pop dca5 */
static int g_pending[64], g_npending;
static bool g_quit;                 /* window closed */
static bool g_script_end;
static bool g_trace;                /* SU_GAME_TRACE: per-25-frame flight trace on stderr */

static void key_queue_push(int k)
{
    if (g_keyq_n < KEYQ) g_keyq[g_keyq_n++] = k;
}

static int key_queue_pop(void)
{
    if (!g_keyq_n) return 0;
    int k = g_keyq[0];
    memmove(g_keyq, g_keyq + 1, sizeof g_keyq[0] * (size_t)--g_keyq_n);
    return k;
}

/* collect this frame's input: script events or SDL events */
/* Gamepad extras (not in the original): triggers step the throttle like the '6' / '`' keys,
 * a flight stick's throttle lever steps it towards the lever position, and the right stick
 * pans the view like shift-arrows. Steps are rate-limited so they behave like held keys. */
/* throttle = absolute (settings): when the axis moves to another 5 % mark, send as many '6' /
 * '`' presses as take the throttle there, so fm_key sets it exactly as the keys would (the
 * same clamps and steps; the keys still work while the axis rests) */
static void throttle_absolute(game_t *g, int pct)
{
    static int last = -1;
    static unsigned last_frame;
    if (g->frame < last_frame) last = -1; /* a new mission: apply the axis at once */
    last_frame = g->frame;
    int tgt = (pct * 2 + 5) / 10; /* nearest 5 % mark, 0..20 */
    if (last >= 0 && (tgt == last || abs(pct - last * 5) < 4)) return; /* hysteresis */
    last = tgt;
    int d = tgt * 0x500 - (int)fm_throttle(&g->fm); /* 24.8 percent; one key = 0x500 */
    int n = (abs(d) + 0x280) / 0x500;
    for (int i = 0; i < n && g_npending < 64; i++) g_pending[g_npending++] = d > 0 ? '6' : '`';
}

static void pad_extras(game_t *g)
{
    static uint64_t next_thr, next_look;
    int lx, ly, up, down, abs_pct;
    if (!plat_pad_extra(&lx, &ly, &up, &down, &abs_pct)) return;
    uint64_t now = plat_ticks_ms();
    if (abs_pct >= 0 && plat_pad_throttle_absolute()) {
        throttle_absolute(g, abs_pct);
        abs_pct = -1;
    }
    if (now >= next_thr) {
        int cur = (int)(fm_throttle(&g->fm) >> 8);
        int k = 0;
        if (up > 8000) k = '6';
        else if (down > 8000) k = '`';
        else if (abs_pct >= 0 && abs_pct > cur + 4) k = '6';
        else if (abs_pct >= 0 && abs_pct < cur - 4) k = '`';
        if (k && g_npending < 64) {
            g_pending[g_npending++] = k;
            next_thr = now + (uint64_t)plat_pad_throttle_step_ms();
        }
    }
    if (now >= next_look && (lx || ly)) {
        int k = abs(lx) > abs(ly) ? (lx < 0 ? 0x4b01 : 0x4d01) : (ly < 0 ? 0x4801 : 0x5001);
        if (g_npending < 64) {
            g_pending[g_npending++] = k;
            next_look = now + (abs(lx) > 24000 || abs(ly) > 24000 ? 40 : 90);
        }
    }
}

static void player_sync(game_t *g);

static void poll_input(game_t *g)
{
    if (g_game_opts.script) {
        for (; g_evi < g_nev && g_ev[g_evi].frame <= (int)g->frame; g_evi++) {
            gev *e = &g_ev[g_evi];
            if (e->key > 0) {
                if (g_npending < 64) g_pending[g_npending++] = e->key;
            } else if (e->key == 0) {
                g->stick_x = (int16_t)e->sx;
                g->stick_y = (int16_t)e->sy;
            } else if (e->key == -1) {
                /* shot after this frame is drawn: queue as a pseudo key */
                if (g_npending < 64) g_pending[g_npending++] = -1 - g_evi;
            } else if (e->key == -4) {
                unsigned id = 0, def = 0;
                sscanf(e->arg, "%u %x", &id, &def);
                robj *o = id < (unsigned)g->nobjmap ? g->objmap[id] : NULL;
                if (o) {
                    int32_t pos[3] = {o->x, o->y + 0x800, o->z}, to[3] = {g->player->x, g->player->y, g->player->z};
                    int16_t h, p;
                    geom_heading_pitch(to, pos, &h, &p);
                    weapons_launch((uint16_t)def, (uint16_t)id, 0, pos, h, p, 1);
                }
            } else if (e->key == -5) {
                throttle_absolute(g, atoi(e->arg));
            } else if (e->key == -3) {
                int dx = 0, dz = 0, h = 0;
                sscanf(e->arg, "%d %d %d", &dx, &dz, &h);
                fm_place(&g->fm, g_mis.start[0] + dx * 256, fm_y(&g->fm), g_mis.start[2] + dz * 256, fx_angle_norm(h));
                fm_settle(&g->fm);
                player_sync(g);
            } else {
                g_script_end = true;
            }
        }
        return;
    }
    int k;
    while (g_npending < 64) {
        if (!plat_poll_game(&k)) {
            g_quit = true;
            return;
        }
        if (!k) break;
        g_pending[g_npending++] = k;
    }
    int ax, ay;
    /* a pad plugged in or pulled out mid-mission switches the control mode */
    bool pad = plat_pad_axes(&ax, &ay);
    g->control = pad ? CTRL_JOYSTICK : CTRL_KEYBOARD;
    if (pad) pad_extras(g);
    if (g->control == CTRL_JOYSTICK && pad) {
        /* joy_read_axes 2d3d:007d: (raw - centre) * 128 / centre with a +-5 deadzone, here
         * scaled to the +-110 stick range the FM expects */
        int x = ax * 110 / 32767, y = ay * 110 / 32767;
        if (x > -5 && x < 5) x = 0;
        if (y > -5 && y < 5) y = 0;
        g->stick_x = (int16_t)x;
        g->stick_y = (int16_t)y;
    }
}

static int next_key(void)
{
    if (!g_npending) return 0;
    int k = g_pending[0];
    memmove(g_pending, g_pending + 1, sizeof g_pending[0] * (size_t)--g_npending);
    return k;
}

static void write_shot(game_t *g, const char *path);

/* blocking key for Ctrl-P pause (kbd_get_key 2cc5:007c) */
static int wait_key(game_t *g)
{
    if (g_game_opts.script) {
        /* headless: the pause lasts until the next scripted key (frames keep counting); keys
         * already queued for this frame come first, as they would from the keyboard buffer */
        for (bool first = true;; first = false) {
            if (!first) {
                g->frame++;
                poll_input(g);
            }
            int k = next_key();
            while (k < 0) { /* a shot while waiting (menu, pause): the frame as it is */
                write_shot(g, g_ev[-1 - k].arg);
                k = next_key();
            }
            if (k > 0 || g_script_end || g_evi >= g_nev) return k;
        }
    }
    plat_set_pad_menu(true); /* menu bar, pause and prompts: pad d-pad/A/B act as arrows/Enter/Esc */
    for (;;) {
        if (!modern_present(g->fb, 0, 0)) plat_present(g->fb);
        int k;
        if (!plat_poll_game(&k)) {
            g_quit = true;
            plat_set_pad_menu(false);
            return 0;
        }
        if (k) {
            plat_set_pad_menu(false);
            return k;
        }
        plat_delay(10);
    }
}

/* ------------------------------------------------------------------ world */

static void world_build(game_t *g)
{
    rworld *w = &g->world;
    render_detail_startup(g_career.detail); /* the config / model loading, once */
    rworld_init(w, 0x43080, 0x43080);
    rworld_set_context(w, false, 8, 50, true, 0x19, 0x10); /* alloc_render_context 1068:154e */
    g->tod = g_career.weather % 5;
    w->sky = k_sky[g->tod];
    w->ground = k_ground[g->tod];
    g->nobjmap = g_mis.nobj + 1;
    g->objmap = calloc((size_t)g->nobjmap, sizeof *g->objmap);
    /* creation order = list order (the global list and the grid cells are time-sliced by position):
     * game_main's pools, eject_objects_init 1068:de9a (seat 0xaa2e and canopy 0x527c, hidden),
     * then mission_init's STARS and SPHERES, then mission_load_world's player and shadow and the
     * mission's objects */
    weapons_world_add(g); /* projectile/explosion/decoy/smoke/crater pools (game_main 1068:0006) */
    g->seat = rworld_add(w, 0xaa2e, 0, 0, 0, 0, true);
    g->canopy = rworld_add(w, 0x527c, 0, 0, 0, 0, true);
    g->seat->flags &= ~OBJ_ACTIVE;
    g->canopy->flags &= ~OBJ_ACTIVE;
    /* maybe_shadow_pool_init 1068:9e16 (1068:0206): 5 hidden shadows (su25sh 0xa4a2, flags 4) */
    for (int i = 0; i < 5; i++) {
        g->ac_shadow[i] = rworld_add(w, 0xa4a2, 0, 0, 0, 0, true);
        g->ac_shadow[i]->flags = OBJ_SKYHIDE | 0x8000; /* 0x8000: global list (rworld_add) */
        g->ac_shadow_owner[i] = 0;
    }
    g->ac_shadow_detail = 0xff;
    g->ac_shadow_sec = 0xffff;
    render_add_sky_objects(w, g->tod, g_career.detail, &g->stars, &g->spheres);
    uint16_t su25 = model_desc_by_name("su25"), su25sh = model_desc_by_name("su25sh");
    mis_obj *p = &g_mis.obj[0];
    g->player = rworld_add(w, su25, p->x, exe_u16(exe_dsa(su25) + 0x28), p->z, p->heading, true);
    g->player->flags &= ~OBJ_STATIC;
    g->shadow = rworld_add(w, su25sh, p->x, 0, p->z, p->heading, true);
    g->objmap[1] = g->player;
    g->objmap[2] = g->shadow;
    /* populated groups (populate_group 1068:8fa5): the group object takes its place in the chain
     * when its first member is created (group_begin 1ec0:4e6c), members are its children */
    int ng = g_mis.ngroups;
    robj **grp = calloc((size_t)(ng ? ng : 1), sizeof *grp);
    for (int i = 2; i < g_mis.nobj; i++) {
        const mis_obj *o = &g_mis.obj[i];
        if (!o->desc) continue;
        robj *gp = NULL;
        if (o->group >= 0 && o->group < ng && o->group < RW_MAX_GROUPS) {
            if (!grp[o->group]) grp[o->group] = rworld_group_begin(w);
            gp = grp[o->group];
        }
        if (gp && !o->global) g->objmap[i + 1] = rworld_add_child(w, gp, o->desc, o->x, o->y, o->z, o->heading);
        else g->objmap[i + 1] = rworld_add(w, o->desc, o->x, o->y, o->z, o->heading, o->global);
    }
    for (int k = 0; k < ng; k++)
        if (grp[k]) rworld_group_end(w, grp[k]);
    free(grp);
    rworld_build(w);
    /* game_main 1068:0325/032d: set_detail_level + apply_detail_level after the world is built */
    render_set_detail(w, g_career.detail);
    weapons_world_built(g);
}

static void world_free(game_t *g)
{
    rworld_free(&g->world);
    free(g->objmap);
    g->objmap = NULL;
    g->nobjmap = 0;
}

/* ------------------------------------------------------------------ player */

static const char *fm_string(int off) /* far strings 3bc8:off */
{
    static char buf[64];
    uint32_t a = exe_lin(0x3bc8, (uint16_t)off);
    int i = 0;
    for (; i < 63 && exe_u8(a + (uint32_t)i); i++) buf[i] = (char)exe_u8(a + (uint32_t)i);
    buf[i] = 0;
    return buf;
}

static void fm_msg_hook(void *u, int off, int seconds)
{
    (void)u;
    game_message(fm_string(off), seconds);
}

/* the FM calls the 3402 wrappers by offset: 030a sfx_6_long (gear), 0341 sfx_6_short (airbrake),
 * 03b2 sfx_18 (wheel brakes) */
static void fm_sfx_hook(void *u, int which)
{
    (void)u;
    if (which == 0x30a) sound_gear(true, (int32_t)g_game.clock);
    else if (which == 0x341) sound_gear(false, (int32_t)g_game.clock);
    else if (which == 0x3b2) sound_camera();
    else sfx_play(which);
}

/* player_aircraft_create 2e81:0007 (fm_create 34b6:0042) */
static bool player_create(game_t *g)
{
    fm_t *f = &g->fm;
    size_t nd = 0, ne = 0;
    uint8_t *fmd = ea_load("su25.fmd", &nd), *fme = ea_load("su25.fme", &ne);
    memset(f, 0, sizeof *f);
    uint16_t gear = exe_u16(exe_dsa(g->player->desc) + 0x28);
    fm_place(f, g->player->x, gear, g->player->z, g->player->yaw);
    int r = fmd ? fm_init(f, fmd, (int)nd, fme, (int)ne, gear, (int16_t)g_stores.fuel_bonus) : -1;
    free(fmd);
    free(fme);
    if (r != 0) {
        fprintf(stderr, "game: su25.fmd missing\n");
        return false;
    }
    f->b[0x2b4] |= 4;
    f->b[0x2b4] &= 0xfd;
    int yi = g->year % 3;
    f->world_min_x = f->world_min_z = 0;
    f->world_max_x = (int32_t)exe_u32(exe_dsa((uint16_t)(0x1dfa + 4 * yi)));
    f->world_max_z = (int32_t)exe_u32(exe_dsa((uint16_t)(0x1e06 + 4 * yi)));
    for (int i = 0; i < 4; i++) f->stick_lim[i] = (int16_t)((i & 1) ? 110 : -110); /* 1068:d884 */
    f->easy_landings = g_career.easy_landings;
    f->mission_end = -1;
    f->stack_bp = 0xef30;
    collide_install_fm_hooks(f);
    f->hooks.message = fm_msg_hook;
    f->hooks.sfx = fm_sfx_hook;
    return true;
}

static void player_sync(game_t *g)
{
    const fm_t *f = &g->fm;
    robj *pl = g->player;
    pl->x = fm_x(f);
    pl->y = fm_y(f);
    pl->z = fm_z(f);
    pl->yaw = (int16_t)fm_heading(f);
    pl->pitch = (int16_t)fm_pitch(f);
    pl->roll = (int16_t)fm_roll(f);
    if (fm_gear_down(f)) pl->flags |= OBJ_GEAR;
    else pl->flags &= ~OBJ_GEAR;
}

/* player_death_finalize 1068:97e8 */
static void player_death_finalize(game_t *g)
{
    if (g->player_dead == 2) return;
    robj *pl = g->player;
    uint16_t gear = exe_u16(exe_dsa(pl->desc) + 0x28);
    if ((pl->y >= 0 && (uint32_t)pl->y <= gear) || !(pl->flags & OBJ_ACTIVE)) {
        g->player_dead = 2;
        sfx_play(SFX_EXPLOSION); /* sfx_09 */
        weapons_player_explode(g); /* player_explode 1068:3816 */
        weapons_player_crater(g);  /* maybe_effect_spawn 38bf:036d */
        pl->flags &= ~OBJ_ACTIVE;
        g->shadow->flags &= ~OBJ_ACTIVE;
        if (!g->ejected) g->mission_end = (uint16_t)(g->clock_sec + 4);
    }
}

/* player_crash_begin 1068:9862: the player's brain becomes a falling wreck (AI state 7). After an
 * FM crash the brain speed is 0 (2e81:01ed); smoke puffs every 0.5 s (argument 1). */
static void player_crash_begin(game_t *g, bool smoke, int32_t speed)
{
    if (g->player_dead) return;
    g->player_dead = 1;
    ai_player_crash_begin(smoke, speed);
    player_death_finalize(g);
}

void game_player_crash(game_t *g, bool from_air) /* player_crash_begin 1068:9862 for the damage code */
{
    player_crash_begin(g, from_air, g->fm.brain_speed); /* the damage code: shot down in flight */
}

/* player_wreck_update 1068:98e1: one ai_think of the wreck per frame (src/ai.c), the FM's
 * +0x1a8 winds up to 0x6400, then player_death_finalize checks the ground */
static void player_wreck_update(game_t *g)
{
    if (g->player_dead >= 2) {
        g->player->y = exe_u16(exe_dsa(g->player->desc) + 0x28);
        return;
    }
    ai_player_wreck_update();
    int32_t *r = (int32_t *)&g->fm.b[0x1a8];
    int32_t v;
    memcpy(&v, r, 4);
    v += (int32_t)((int64_t)0x4b00 * g->frame_dt >> 8);
    if (v > 0x6400) v = 0x6400;
    memcpy(r, &v, 4);
    player_death_finalize(g);
}

/* player_aircraft_update 2e81:00bc */
static void player_update(game_t *g)
{
    fm_t *f = &g->fm;
    if (g->player_dead) {
        player_wreck_update(g);
        return;
    }
    f->stick_x = g->stick_x;
    f->stick_y = g->stick_y;
    f->ejected = g->ejected;
    f->clock = (int32_t)g->clock;
    f->clock_sec = (int16_t)g->clock_sec;
    f->mission_end = (int16_t)g->mission_end;
    int before = fm_status(f);
    int hit = fm_update(f);
    g->mission_end = (uint16_t)f->mission_end;
    player_sync(g);
    int st = fm_status(f);
    if (st == FM_GROUND && before != FM_GROUND) {
        sfx_play(SFX_SELECT); /* sfx_0: touchdown */
    } else if ((st == FM_CRASHED && before != FM_CRASHED) || hit) {
        if (hit == -1) {
            if (st == FM_GROUND) return;
        } else if (hit > 0 && (collide_flags((uint16_t)hit) & 0x800)) {
            /* flew into a targetable object: mission_notify_kill + maybe_score_ground_kill 1068:b02b */
            mission_notify_kill((uint16_t)hit);
            weapons_object_wrecked((uint16_t)hit);
        }
        sfx_play(SFX_EXPLOSION); /* sfx_09 */
        weapons_player_explode(g); /* player_explode 1068:3816 */
        if (!g->ejected) g_career.fate = 4;
        player_crash_begin(g, true, 0); /* brain speed 0 (2e81:01ed), player_crash_begin(1) */
    }
}

/* ------------------------------------------------------------------ views */

/* the chase view's roll: the subject's roll 16 samples (8 ticks apart) ago, approached at
 * 240/256 per tick (maybe_reset_rate_history 2ea2:03aa, maybe_update_rate_history 2ea2:03cf) */
static struct {
    int16_t hist[16];  /* DS:b6c0 */
    uint32_t next;     /* DS:b6e2 */
    uint16_t last;     /* DS:b6e0 */
    int16_t roll;      /* DS:d965 */
} g_rate;

static void rate_reset(const game_t *g)
{
    g_rate.roll = 0;
    g_rate.next = g->clock;
    memset(g_rate.hist, 0, sizeof g_rate.hist);
}

static void rate_update(const game_t *g)
{
    while (g_rate.next + 8 <= g->clock) {
        g_rate.next += 8;
        memmove(g_rate.hist, g_rate.hist + 1, sizeof g_rate.hist - sizeof g_rate.hist[0]);
        g_rate.hist[15] = g->subject->roll;
    }
    int16_t dt = (int16_t)((uint16_t)g->clock - g_rate.last);
    if (!dt) dt = 1;
    int16_t v = (int16_t)(dt * 0xf0), sg = v < 0 ? -1 : 0;
    int16_t step = (int16_t)(((int16_t)((v ^ sg) - sg) >> 8 ^ sg) - sg);
    g_rate.roll = geom_angle_approach(step, g_rate.hist[0], g_rate.roll);
    g_rate.last = (uint16_t)g->clock;
}

static void set_view_mode(game_t *g, int mode) /* 1068:1593 */
{
    switch (mode) {
    case VIEW_TRACK: { /* the camera stays at subject + rotate2d(yaw)(100, 2500), y = 15 units */
        g->view_mode = VIEW_TRACK;
        int16_t x = 100, z = 2500;
        geom_rotate2d(g->subject->yaw, &x, &z);
        g->cam.x = g->subject->x + (int32_t)((uint32_t)(int32_t)x << 8);
        g->cam.y = 0xf00;
        g->cam.z = g->subject->z + (int32_t)((uint32_t)(int32_t)z << 8);
        break;
    }
    case VIEW_OVERHEAD:
        if (g->view_mode == VIEW_OVERHEAD) {
            int32_t a = g->overhead_alt; /* overhead_zoom_step 1068:1504 */
            g->overhead_alt += a < 1000 ? 250 : a < 10000 ? 1000 : a < 50000 ? 2500 : 5000;
        } else {
            g->overhead_alt = 1000;
        }
        g->view_mode = VIEW_OVERHEAD;
        render_track(&g->world, g->subject); /* 1068:15f2 */
        break;
    case VIEW_TO_TARGET: case VIEW_FROM_TARGET: case VIEW_TARGET:
        if (g->target_prev) g->view_mode = mode;
        break;
    default: g->view_mode = mode; break;
    }
    g->cockpit_hud = !g->ejected && g->view_mode == VIEW_COCKPIT;
    rate_reset(g);
    g->look_pitch = g->look_yaw = 0;
    hud_look_reset(); /* DS:e6e5 = 1 */
    render_view_switch(&g->world); /* view_flush_cache, one frame at stride 1 */
    modern_cut();                  /* modern display: no interpolation across the switch */
}

/* rotate2d 1ec0:79f5 about DS:0106 = (0,0) on 16-bit units, then << 8 onto the subject */
static void cam_offset(const robj *S, int a, int16_t x, int16_t z, rcamera *c)
{
    geom_rotate2d(a, &x, &z);
    c->x = S->x + (int32_t)((uint32_t)(int32_t)x << 8);
    c->y = S->y;
    c->z = S->z + (int32_t)((uint32_t)(int32_t)z << 8);
}

/* camera by view mode: game_main 1068:0c35..11d4 */
static void make_camera(game_t *g)
{
    rcamera *c = &g->cam;
    robj *S = g->subject;
    g->zoom_bias = 0;
    int yaw = 0, pitch = 0, roll = 0;
    switch (g->view_mode) {
    case VIEW_CHASE: /* 1068:0c98: 150 units behind, roll = the turn rate history DS:d965 */
        g->zoom_bias = 1;
        rate_update(g);
        cam_offset(S, S->yaw, 0, -150, c);
        yaw = S->yaw;
        roll = g_rate.roll;
        break;
    case VIEW_COCKPIT:
        c->x = S->x; c->y = S->y; c->z = S->z;
        yaw = S->yaw; pitch = S->pitch; roll = S->roll;
        break;
    case VIEW_TRACK: { /* 1068:0c63: maybe_bearing_pitch_to_obj 1ec0:5854 -> 7b6b from the fixed camera */
        g->zoom_bias = 2;
        int32_t to[3] = {S->x, S->y, S->z}, from[3] = {c->x, c->y, c->z};
        int16_t h, p;
        geom_heading_pitch(to, from, &h, &p);
        yaw = h, pitch = p;
        break;
    }
    case VIEW_OVERHEAD:
        c->x = S->x; c->z = S->z;
        c->y = S->y + 0x6400 > (g->overhead_alt << 8) ? S->y + 0x6400 : (g->overhead_alt << 8);
        yaw = S->yaw; pitch = 0x870;
        break;
    case VIEW_ORBIT: /* 1068:0f51 */
        g->orbit_yaw += 0x28;
        if (g->orbit_yaw >= 0xb40) g->orbit_yaw = 0;
        g->zoom_bias = 1;
        cam_offset(S, g->orbit_yaw, 0, -150, c);
        yaw = g->orbit_yaw;
        break;
    case VIEW_SIDE: case VIEW_SIDE2: case VIEW_FRONT: { /* 1068:0d1a..0dbe */
        int a = geom_angle_norm(S->yaw + (g->view_mode == VIEW_SIDE2 ? 0x5a0 : g->view_mode == VIEW_FRONT ? 0x2d0 : 0));
        g->zoom_bias = 1;
        cam_offset(S, a, 150, 0, c);
        c->y = S->y - 0x500;
        yaw = geom_angle_norm(a + 0x2d0);
        break;
    }
    case VIEW_REVERSE: { /* 1068:0e07: camera = subject + M(subject) * (0, 10, -3) units */
        int16_t m[9];
        rmat_from_angles(m, S->yaw, S->pitch, S->roll);
        int32_t v[3] = {0, 10 << 16, (int32_t)0xfffd0000};
        geom_mat_mul_long(m, v);
        c->x = S->x + (v[0] >> 8); c->y = S->y + (v[1] >> 8); c->z = S->z + (v[2] >> 8);
        yaw = geom_angle_norm(S->yaw + 0x5a0); pitch = (int16_t)-S->pitch; roll = (int16_t)-S->roll;
        break;
    }
    default: /* 6/7/8: from/to/in the target DS:011a (game_main 1068:0fd6..11b1) */
        if (weapons_camera(g, c, &yaw, &pitch, &roll, &g->zoom_bias)) break;
        c->x = S->x; c->y = S->y; c->z = S->z;
        yaw = S->yaw;
        break;
    }
    /* maybe_rotate_vector_angles 1ec0:b174: look offsets */
    /* maybe_rotate_vector_angles 1ec0:b174 (without a look offset the angles pass unchanged) */
    int oy, op, orl;
    render_look_angles((int16_t)yaw, (int16_t)pitch, (int16_t)roll, g->look_yaw, g->look_pitch, &oy, &op, &orl);
    c->yaw = (int16_t)oy;
    c->pitch = (int16_t)op;
    c->roll = (int16_t)orl;
    c->zoom = g->zoom + g->zoom_bias;
    c->vx = g->viewport[0];
    c->vy = g->viewport[1];
    c->vw = g->viewport[2];
    c->vh = g->viewport[3];
}

/* ------------------------------------------------------------------ the key switch 1068:046a */

static void stick_nudge(game_t *g, int dx, int dy) /* kbd_stick_nudge 1068:16fc */
{
    g->stick_x = (int16_t)(g->stick_x + dx);
    if (g->stick_x < -110 || g->stick_x > 110) g->stick_x = (int16_t)(g->stick_x - dx);
    g->stick_y = (int16_t)(g->stick_y + dy);
    if (g->stick_y < -110 || g->stick_y > 110) g->stick_y = (int16_t)(g->stick_y - dy);
}

static void look(game_t *g, int16_t *v, int d, int lim_lo, int lim_hi, int clamp)
{
    /* angle_add then, in the cockpit, keep the view out of the band lim_lo..lim_hi */
    *v = (int16_t)fx_angle_norm(*v + d);
    if (g->cockpit_hud && *v > lim_lo && *v < lim_hi) *v = (int16_t)clamp;
    hud_look_reset(); /* -> 1068:04e7: DS:e6e5 = 1 */
}

/* ---- ejection: eject 1068:e091 / eject_update 1068:e1b2 ---- */

typedef struct {
    int16_t cur, target, rate; /* velocity (raw/16 per tick), its target, approach rate per 256 ticks */
} erec;
static struct {
    bool active;               /* DS:ba6e */
    uint8_t chute_ok;          /* DS:ba70: the pilot is alive (fate != 5) */
    uint8_t phase;             /* DS:baaf: 0 seat, 1 falling, 2/3 chute opening, 4 chute */
    uint16_t timer;            /* DS:bab0 */
    erec seat[3], canopy[3];   /* DS:ba77 / DS:ba9b (x, y, z) */
} g_ej;

/* FUN_1068_df74: rotate a body vector by the object's attitude (matrix_from_angles 453a,
 * matrix_mul_vec af51) */
static void body_to_world_v(const robj *o, int16_t *x, int16_t *y, int16_t *z)
{
    int16_t m[9];
    rmat_from_angles(m, o->yaw, o->pitch, o->roll);
    int32_t v[3] = {*x, *y, *z}, r[3];
    for (int i = 0; i < 3; i++) r[i] = (int32_t)(((int64_t)m[i * 3] * v[0] + (int64_t)m[i * 3 + 1] * v[1] + (int64_t)m[i * 3 + 2] * v[2]) >> 14);
    *x = (int16_t)r[0];
    *y = (int16_t)r[1];
    *z = (int16_t)r[2];
}

/* FUN_1068_dfed: put o at obj + R*(0, 20, 0) with obj's attitude */
static void eject_place(robj *o, const robj *from)
{
    int16_t x = 0, y = 20, z = 0;
    body_to_world_v(from, &x, &y, &z);
    o->flags |= OBJ_ACTIVE;
    o->x = from->x + ((int32_t)x << 8);
    o->y = from->y + ((int32_t)y << 8);
    o->z = from->z + ((int32_t)z << 8);
    o->yaw = from->yaw;
    o->pitch = from->pitch;
    o->roll = from->roll;
    render_track(&g_game.world, o); /* tracked_object_add */
}

static int16_t muldiv(int16_t a, int16_t b, int16_t c) { return (int16_t)((int32_t)a * b / c); } /* 2cc5:01b6 */

static void erec_approach(erec *r, int dt) /* FUN_1068_e4dd */
{
    int16_t d = (int16_t)(r->target - r->cur);
    int16_t step = muldiv(r->rate, (int16_t)dt, 0x100);
    if (!step) step = 1;
    if ((d < 0 ? -d : d) < step) r->cur = r->target;
    else if (d >= 0) r->cur = (int16_t)(r->cur + step);
    else r->cur = (int16_t)(r->cur - step);
}

static void erec_move(const erec r[3], robj *o, int dt) /* FUN_1068_e534 */
{
    o->x += muldiv(r[0].cur, (int16_t)dt, 0x10);
    o->y += muldiv(r[1].cur, (int16_t)dt, 0x10);
    o->z += muldiv(r[2].cur, (int16_t)dt, 0x10);
}

/* FUN_1068_2cb1: turn angle cur toward target by at most step (shortest way) */
static int16_t angle_approach(int step, int target, int cur)
{
    if (step >= 0xb40) return (int16_t)target;
    int d = target - cur;
    if (d < 0) d += 0xb40;
    if (d <= step || 0xb40 - d <= step) return (int16_t)target;
    return (int16_t)fx_angle_norm(d < 0x5a0 ? cur + step : cur - step);
}

static void eject(game_t *g) /* shift-C: game_main 1068:071d + eject 1068:e091 */
{
    if (g->ejected) return;
    g->ejected = 1;
    const robj *pl = g->player;
    /* eject(player, speed (brain +0x1a, >> 4), 0, fate != 5) */
    int16_t speed = (int16_t)(g->player_dead ? 0 : (fm_speed(&g->fm) >> 4));
    g_ej.active = true;
    g_ej.chute_ok = g_career.fate != 5;
    g->subject = g->seat;
    eject_place(g->seat, pl);
    eject_place(g->canopy, pl);
    memset(g_ej.seat, 0, sizeof g_ej.seat);
    g_ej.seat[1].cur = 0xc80;
    g_ej.seat[2].cur = speed;
    body_to_world_v(pl, &g_ej.seat[0].cur, &g_ej.seat[1].cur, &g_ej.seat[2].cur);
    g_ej.seat[0].rate = (int16_t)(abs(g_ej.seat[0].cur) >> 3);
    g_ej.seat[1].rate = 0x640;
    g_ej.seat[2].rate = (int16_t)(abs(g_ej.seat[2].cur) >> 3);
    g_ej.seat[1].target = (int16_t)0xf060;
    memset(g_ej.canopy, 0, sizeof g_ej.canopy);
    g_ej.canopy[2].cur = (int16_t)(speed - 0xc80);
    g_ej.canopy[1].cur = 0x320;
    body_to_world_v(pl, &g_ej.canopy[0].cur, &g_ej.canopy[1].cur, &g_ej.canopy[2].cur);
    g_ej.canopy[0].rate = (int16_t)(abs(g_ej.canopy[0].cur) >> 4);
    g_ej.canopy[1].rate = 0x7d0;
    g_ej.canopy[2].rate = (int16_t)(abs(g_ej.canopy[2].cur) >> 4);
    g_ej.canopy[1].target = (int16_t)0xc180;
    g_ej.phase = 0;
    g_ej.timer = (uint16_t)(g->clock_sec + 2);
    g->seat->desc = 0xaa2e;
    sfx_play(SFX_EXPLOSION); /* sfx_09 */
    g->panel_on = false;
    g->target = 0;
    g->target_prev = 1; /* DS:011a = the player object */
}

static int32_t desc_s32(uint16_t desc, int off) { return (int32_t)exe_u32(exe_dsa((uint16_t)(desc + off))); }

static void eject_update(game_t *g) /* 1068:e1b2 */
{
    if (!g_ej.active) return;
    int dt = g->frame_dt;
    int rot = (dt * 0x2d0) >> 8;
    robj *s = g->seat, *c = g->canopy;
    int16_t pitch_target = 0;
    bool hide = false;
    if (g_ej.phase == 0) {
        if (g_ej.timer <= g->clock_sec && g_ej.chute_ok) g_ej.phase = 1;
    } else if (g_ej.phase == 1) {
        if ((s->y >> 16) < 0xf) {
            if (g_ej.seat[1].cur < 0) {
                s->pitch = s->roll = 0;
                g_ej.phase = 2;
                g_ej.timer = (uint16_t)(g->clock_sec + 1);
                s->desc = 0xac6c;
            }
        } else {
            pitch_target = 0x780;
        }
    } else if (g_ej.phase == 2) {
        if (g_ej.timer <= g->clock_sec) {
            g_ej.phase = 3;
            g_ej.timer = (uint16_t)(g->clock_sec + 1);
            s->desc = 0xacb6;
        }
    } else if (g_ej.phase == 3 && g_ej.timer <= g->clock_sec) {
        g_ej.phase = 4;
        g_ej.seat[1].target = (int16_t)0xfce0;
        g_ej.seat[1].rate = 800;
        s->desc = 0xad00;
    }
    int32_t floor_s = -desc_s32(s->desc, 0x34);
    if (getenv("SU_EJECT_TRACE")) fprintf(stderr, "eject: t %u ph %d y %d vy %d floor %d\n", g->clock_sec, g_ej.phase, s->y >> 8, g_ej.seat[1].cur, floor_s >> 8);
    if (s->y > floor_s) {
        for (int i = 0; i < 3; i++) erec_approach(&g_ej.seat[i], dt);
        erec_move(g_ej.seat, s, dt);
        if (g_ej.phase) {
            s->yaw = (int16_t)fx_angle_norm(s->yaw + (rot >> (g_ej.phase == 1 ? 1 : 2)));
            s->pitch = angle_approach(rot, pitch_target, s->pitch);
        }
        s->roll = angle_approach(rot, 0, s->roll);
        if (c->flags & OBJ_ACTIVE) {
            for (int i = 0; i < 3; i++) erec_approach(&g_ej.canopy[i], dt);
            erec_move(g_ej.canopy, c, dt);
            c->yaw = (int16_t)fx_angle_norm(c->yaw + 0x28);
            c->pitch = (int16_t)fx_angle_norm(c->pitch + 0x28);
            c->roll = (int16_t)fx_angle_norm(c->roll + 0x28);
            if (c->y < 0) { /* 1068:e416 */
                c->flags &= ~OBJ_ACTIVE;
                int32_t p[3] = {c->x, c->y, c->z};
                weapons_explosion(p, false, false);
            }
        }
    } else {
        s->y = floor_s;
        if (g_ej.phase == 4) {
            if (g->mission_end == 0xffff) g->mission_end = (uint16_t)(g->clock_sec + 4);
        } else {
            /* the seat hit the ground before the chute opened: explosion, killed (1068:e376) */
            int32_t p[3] = {s->x, floor_s, s->z};
            weapons_explosion(p, false, false);
            hide = true;
            g_career.fate = 5;
            g->mission_end = 0;
        }
    }
    if (hide) { /* eject_objects_hide 1068:df16 */
        g_ej.active = false;
        s->flags &= ~OBJ_ACTIVE;
        c->flags &= ~OBJ_ACTIVE;
    }
}

static void zoom_in(game_t *g) { if (g->zoom < 12) g->zoom++; }  /* 1068:c16f */
static void zoom_out(game_t *g) { if (g->zoom > 6) g->zoom--; }  /* 1068:c17b */

int game_wait_key(game_t *g) { return wait_key(g); }
void game_set_view(game_t *g, int mode) { set_view_mode(g, mode); }
void game_key_push(int key) { key_queue_push(key); }
void game_zoom(game_t *g, int dir)
{
    if (dir > 0) zoom_in(g);
    else zoom_out(g);
}

/* waypoint_reached_check 1068:771a: every 3 s, DS:0e86 = player within 0x7d000 raw (XZ
 * Manhattan, 2000 units) of the current waypoint */
static void waypoint_reached_check(game_t *g)
{
    if ((int)(g->waypoint_check + 3) > (int)g->clock_sec) return;
    g->waypoint_check = g->clock_sec;
    int w = g_mis.cur_waypoint;
    if (w < 0 || w >= MIS_WAYPOINTS) return;
    int32_t dx = g->player->x - g_mis.wp[w][0], dz = g->player->z - g_mis.wp[w][2];
    uint32_t d = (uint32_t)(dx < 0 ? -dx : dx) + (uint32_t)(dz < 0 ? -dz : dz);
    g->waypoint_reached = d < 0x7d001;
}

/* returns false to leave the loop now (Ctrl-Q) */
static bool handle_key(game_t *g, int k)
{
    bool kbd = g->control == CTRL_KEYBOARD;
    switch (k) {
    case 0x03: /* Ctrl-C: confirm_exit_to_dos 2ea2:0acf */
        shake_reset(g); /* 1068:05e7 */
        sound_mute();
        bool quit = menu_confirm_exit(g);
        sound_unmute();
        if (quit) {
            g_quit = true;
            return false;
        }
        game_clock_resync();
        return true;
    case 0x08: /* Backspace: panel */
        if (g->ejected) return true;
        g->panel_on = !g->panel_on;
        hud_look_reset(); /* 1068:086e -> 04e7: DS:e6e5 = 1 */
        return true;
    case 0x0d: case 'a': /* next target */
        if (!g->ejected) g->target_cycle_req = true, g->target_cycle_alt = false;
        return true;
    case '\'': case 's':
        if (!g->ejected) g->target_cycle_req = true, g->target_cycle_alt = true;
        return true;
    case 0x10: /* Ctrl-P: pause until a key */
        g->paused = true;
        shake_reset(g); /* 1068:0620 */
        sound_mute();
        wait_key(g);
        sound_unmute();
        g->paused = false;
        game_clock_resync();
        return true;
    case 0x11: return false; /* Ctrl-Q */
    case 0x12: /* Ctrl-R: rearm, no score */
        g_career.score_disabled = 1;
        mission_apply_loadout(g_career.p.hardpoints, false);
        cockpit_reset(g);
        return true;
    case 0x1b: { /* Esc: in-flight menu bar 2d62:068c */
        int detail = g_career.detail;
        shake_reset(g); /* 1068:04c4 */
        sound_mute();
        bool keep = menu_run(g);
        sound_unmute();
        sound_set_flags(g_career.sound_flags); /* the SOUND menu (sound_apply_enable 3402:01e8) */
        if (!keep) {
            g_quit = true;
            return false;
        }
        /* set_detail_level + apply_detail_level: descriptors and object flags, the grid stays */
        if (g_career.detail != detail) render_set_detail(&g->world, g_career.detail);
        /* 2d62:0b02 after any choice: maybe_init_mission_stats, apply_time_of_day */
        render_sky_objects_update(g->stars, g->spheres, g->tod, g_career.detail);
        game_clock_resync();
        cockpit_reset(g);
        hud_look_reset(); /* 1068:04e7 */
        return true;
    }
    case ' ': /* fire_weapon 1068:33dd */
        if (!g->ejected) weapons_fire(g);
        return true;
    case 'D': case 'd': /* drop_flare 1068:9651 */
        if (!g->ejected) weapons_flare(g);
        return true;
    case 'F': case 'f': /* drop_chaff 1068:9695 */
        if (!g->ejected) weapons_chaff(g);
        return true;
    case 'E': case 'e': /* toggle_jammer_b */
        if (g->ejected) return true;
        weapons_jammer(g, 1);
        sound_camera(); /* sfx_18 */
        return true;
    case 'R': case 'r': /* toggle_jammer_a */
        if (g->ejected) return true;
        weapons_jammer(g, 0);
        sound_camera(); /* sfx_18 */
        return true;
    case 'H': hud_color_prev(); return true;
    case 'h': hud_color_next(); return true;
    case 'Q': case 'q': weapons_select(-1); return true; /* weapon_select_prev 1068:3358 */
    case 'W': case 'w': weapons_select(1); return true;  /* weapon_select_next 1068:339a */
    case 'T': case 't': g->time_accel = (uint8_t)(1 - g->time_accel); return true;
    case 'Z': /* waypoint_prev 1068:7707 */
        if (g->ejected) return true;
        if (--g_mis.cur_waypoint < 0) g_mis.cur_waypoint = g_mis.nwaypoints - 1;
        g->waypoint_reached = false;
        sound_camera(); /* sfx_18 */
        return true;
    case 'z': /* waypoint_next 1068:76ee */
        if (g->ejected) return true;
        if (++g_mis.cur_waypoint >= g_mis.nwaypoints) g_mis.cur_waypoint = 0;
        g->waypoint_reached = false;
        sound_camera(); /* sfx_18 */
        return true;
    case 'C': eject(g); return true;
    case ',': if (g->rwr_range < 9) g->rwr_range++; return true;
    case '.': if (g->rwr_range > 0) g->rwr_range--; return true;
    case '+': case '=': case 0x4e00: zoom_in(g); hud_look_reset(); return true;  /* -> 1068:04e7 */
    case '-': case '_': case 0x4a00: zoom_out(g); hud_look_reset(); return true;
    case '/': case 0x4c00: /* recentre the stick (keypad 5) */
        if (g->control == CTRL_JOYSTICK) {
            g->look_pitch = g->look_yaw = 0;
            hud_look_reset(); /* 1068:0a39 */
            return true;
        }
        if (g->stick_x == 0) g->stick_y = 0;
        g->stick_x = 0;
        return true;
    case 0x4c01: g->look_pitch = g->look_yaw = 0; hud_look_reset(); return true; /* 1068:0a39 */
    case KEY_F12: help_show(g); return true; /* key help overlay (port addition) */
    case 0x8500: modern_toggle(); return true; /* F11: modern / original display (port addition) */
    case 0x3b00: set_view_mode(g, VIEW_COCKPIT); return true;
    case 0x3c00: set_view_mode(g, VIEW_REVERSE); return true;
    case 0x3d00: /* F3: the campaign map (in the cockpit: panel off, map, panel on via the queue) */
        if (g->ejected) return true;
        if (g->draw_cockpit) {
            key_queue_push(0x08);
            key_queue_push(0x3d00);
            key_queue_push(0x08);
            return true;
        }
        shake_reset(g); /* 1068:07ba */
        sound_mute();
        map_set_player(g->player->x, g->player->z, g->player->yaw);
        if (!headless() || getenv("SU_MAP_HEADLESS")) show_mission_map(false); /* env: test aid, the map shot ends the run */
        sound_unmute();
        game_clock_resync();
        return true;
    case 0x3e00: set_view_mode(g, VIEW_SIDE); return true;
    case 0x3e02: set_view_mode(g, VIEW_SIDE2); return true;
    case 0x3f00: set_view_mode(g, VIEW_CHASE); return true;
    case 0x3f02: set_view_mode(g, VIEW_FRONT); return true;
    case 0x4000: set_view_mode(g, VIEW_TRACK); return true;
    case 0x4002: set_view_mode(g, VIEW_ORBIT); return true;
    case 0x4100: set_view_mode(g, VIEW_TO_TARGET); return true;
    case 0x4200: set_view_mode(g, VIEW_FROM_TARGET); return true;
    case 0x4300: set_view_mode(g, VIEW_OVERHEAD); return true;
    case 0x4302: /* shift-F9: overhead lower */
        if (g->view_mode != VIEW_OVERHEAD) {
            set_view_mode(g, VIEW_OVERHEAD);
            return true;
        }
        {
            int32_t a = g->overhead_alt;
            g->overhead_alt -= a <= 1000 ? 250 : a <= 10000 ? 1000 : a <= 50000 ? 2500 : 5000;
            if (g->overhead_alt < 0x32) g->overhead_alt = 0x32;
        }
        return true;
    case 0x4400: set_view_mode(g, VIEW_TARGET); return true;
    /* arrows: keyboard control nudges the stick, otherwise (and with ctrl) they pan the view */
    case 0x4800: if (kbd) { stick_nudge(g, 0, -0x24); return true; } /* fall through */
    case 0x4801: if (g->view_mode != VIEW_REVERSE) look(g, &g->look_pitch, 0x50, 0x1e0, 0x5a0, 0x1e0); return true;
    case 0x5000: if (kbd) { stick_nudge(g, 0, 0x24); return true; } /* fall through */
    case 0x5001: if (g->view_mode != VIEW_REVERSE) look(g, &g->look_pitch, -0x50, 0x5a0, 0x960, 0x960); return true;
    case 0x4b00: if (kbd) { stick_nudge(g, -0x24, 0); return true; } /* fall through */
    case 0x4b01: if (g->view_mode != VIEW_REVERSE) look(g, &g->look_yaw, 0x50, 0x3c0, 0x5a0, 0x3c0); return true;
    case 0x4d00: if (kbd) { stick_nudge(g, 0x24, 0); return true; } /* fall through */
    case 0x4d01: if (g->view_mode != VIEW_REVERSE) look(g, &g->look_yaw, -0x50, 0x5a0, 0x780, 0x780); return true;
    case 0x4700: if (kbd) stick_nudge(g, -0x24, -0x24); return true;
    case 0x4900: if (kbd) stick_nudge(g, 0x24, -0x24); return true;
    case 0x4f00: if (kbd) stick_nudge(g, -0x24, 0x24); return true;
    case 0x5100: if (kbd) stick_nudge(g, 0x24, 0x24); return true;
    default: /* maybe_player_aircraft_set 2e81:0095 -> fm_handle_key */
        fm_key(&g->fm, k);
        return true;
    }
}

/* ------------------------------------------------------------------ the loop */

static void sound_frame(game_t *g)
{
    const fm_t *f = &g->fm;
    sound_frame_in in = {0};
    in.view_mode = g->view_mode;
    in.cockpit_hud = g->cockpit_hud;
    in.ejected = g->ejected;
    in.player_active = (g->player->flags & OBJ_ACTIVE) != 0;
    in.player_dead = g->player_dead != 0;
    in.thrust = f->b[0x1a9];              /* FM +0x1a9: thrust percent */
    in.speed = fm_w(f, 0xed);             /* brain +0x1b (word) */
    in.clock = (int32_t)g->clock;
    in.radar_lock = g_threat_lock[0], in.ir_lock = g_threat_lock[2];
    in.radar_msl = g_threat_missile[0], in.ir_msl = g_threat_missile[2];
    /* views 7/8: the viewed object DS:011a */
    if (g->target_prev && g->target_prev < g->nobjmap && g->objmap[g->target_prev]) {
        const robj *o = g->objmap[g->target_prev];
        const uint8_t *b = ai_brain(g->target_prev);
        in.subj_visible = (o->flags & 0x801) == 0x801;
        if (b) {
            uint16_t cls = (uint16_t)(b[0] | b[1] << 8);
            in.subj_has_brain = b[0xc] != 0;
            in.subj_kind = exe_u8(exe_dsa((uint16_t)(cls + 0x12)));
            in.subj_speed = (int16_t)(b[0x1b] | b[0x1c] << 8);
            in.subj_moving = b[0xd] != 0;
        }
        in.subj_excluded = o->desc == 0x7db2 || o->desc == 0x83a4 || o->desc == 0x82b4;
        in.subj_heading = o->yaw;
    }
    sound_update_frame(&in);
}

static void write_shot(game_t *g, const char *path)
{
    static framebuffer tmp;
    int dx, dy;
    shake_offset(g, &dx, &dy);
    if (!modern_screenshot(g->fb, dx, dy, path)) plat_screenshot(shake_frame(g, &tmp), path);
    fprintf(stderr, "game: frame %u clock %u.%02u: %s (status %d, %d kts, alt %d, hdg %d)\n", g->frame,
            g->clock_sec, (unsigned)(g->clock & 0xff) * 100 / 256, path, fm_status(&g->fm), fm_speed_kts(&g->fm),
            (int)(fm_y(&g->fm) >> 8), fm_heading(&g->fm));
}

/* the original object's word at off (>= 0x18: the inline brain) for the renderer's hooks */
static int16_t obj_word(const robj *o, int off)
{
    const game_t *g = &g_game;
    for (int id = 1; id < g->nobjmap; id++)
        if (g->objmap[id] == o) {
            const uint8_t *b = ai_brain((uint16_t)id);
            int k = off - 0x18;
            return b && k >= 0 && k + 1 < AI_BRAIN_SIZE ? (int16_t)(b[k] | b[k + 1] << 8) : 0;
        }
    return 0;
}

static void draw_frame(game_t *g)
{
    /* game_main 1068:05c7: draw the cockpit if the panel is on and we sit in the cockpit view */
    g->draw_cockpit_prev = g->draw_cockpit;
    g->draw_cockpit = g->panel_on && g->cockpit_hud;
    make_camera(g);
    if (g->draw_cockpit) {
        g->viewport[0] = 0, g->viewport[1] = 0, g->viewport[2] = 320, g->viewport[3] = 131; /* DS:2d72 */
        cockpit_frame_begin(g);
        if (!g->draw_cockpit_prev) game_clock_resync(); /* 1068:12c0 */
    } else {
        g->viewport[0] = 0, g->viewport[1] = 0, g->viewport[2] = SCREEN_W, g->viewport[3] = SCREEN_H - 1;
    }
    g->cam.vx = g->viewport[0];
    g->cam.vy = g->viewport[1];
    g->cam.vw = g->viewport[2];
    g->cam.vh = g->viewport[3];
    ac_shadow_update(g); /* maybe_activate_near_camera 1068:9e9e (1068:11e4) */
    /* the subject is hidden in its own cockpit (1068:1214) */
    robj *hidden = g->view_mode == VIEW_COCKPIT ? g->subject : weapons_view_hidden(g);
    uint16_t saved = hidden ? hidden->flags : 0;
    if (hidden) hidden->flags &= ~OBJ_ACTIVE;
    render_follow_camera(g->stars, g->spheres, &g->cam);
    rstats st;
    weapons_render_begin(g, g->view_mode == VIEW_COCKPIT); /* DS:0114 (1068:121b) */
    g_render_drawn = ai_wake_robj; /* the drawn objects' brains think every frame (454a) */
    g_render_hooks.obj_word = obj_word;
    modern_frame_begin(); /* modern display: keep the 3D picture before the 2D layers */
    render_view(g->fb, &g->world, &g->cam, &st);
    g_render_drawn = NULL;
    modern_frame_render(&g->world, &g->cam); /* and draw the world again, hi-res (no side effects) */
    weapons_render_end();
    if (hidden) hidden->flags = saved;
    hud_draw(g);
    if (g->draw_cockpit) cockpit_frame_end(g);
    else if (g->draw_cockpit_prev) { /* 1068:13de: panel just went off, blank the last row */
        gfx_reset_clip();
        gfx_hline(0, SCREEN_W - 1, SCREEN_H - 1, 0);
    }
}

/* the AI moved / changed an object: the collision copy and the mission record follow */
static void ai_object_stored(uint16_t id)
{
    game_t *g = &g_game;
    if (id >= g->nobjmap || !g->objmap[id]) return;
    const robj *o = g->objmap[id];
    collide_set_pos(id, o->x, o->y, o->z, o->yaw);
    collide_set_dead(id, !(o->flags & OBJ_ACTIVE));
    mis_obj *m = mission_obj(id);
    if (m && id > 2) {
        if (m->desc != o->desc) collide_set_desc(id, o->desc);
        m->x = o->x, m->y = o->y, m->z = o->z, m->heading = (uint16_t)o->yaw, m->desc = o->desc;
    }
}

/* 32e6:014e(looker, p0, p1, 0, NULL, 0x1000, 0, 0, 0, 0): buildings between the AI and its target */
static int ai_line_of_sight(const int32_t p0[3], const int32_t p1[3], uint16_t exclude)
{
    collide_opts o = {exclude, 0x1000, false, false, false, false};
    int32_t hit[3];
    return collide_segment(p0, p1, 0, hit, &o);
}

static int g_ai_trace_every; /* SU_AI_TRACE=N: dump the brains every N frames */

static void ai_kill_hook(uint16_t id, int how) { ai_kill_object(id, how, 0); }

/* the DS globals the AI reads, every frame before ai_scheduler_tick */
static void ai_env_update(game_t *g)
{
    ai_env *e = &g_ai_env;
    e->clock = g->clock, e->clock_sec = g->clock_sec, e->frame_dt = g->frame_dt;
    e->view_mode = g->view_mode;
    e->target = g->target, e->target_prev = g->target_prev;
    e->cam_x = g->cam.x, e->cam_z = g->cam.z; /* DS:de46 / de4e: last frame's camera */
    e->jammer_a = g->jammer_a, e->jammer_b = g->jammer_b;
    e->flare_until = weapons_flare_until(), e->chaff_until = weapons_chaff_until();
    e->player_speed = g->fm.brain_speed;
    e->detail = g_career.detail;
    ai_set_player_speed(g->fm.brain_speed);
}

static void game_setup(game_t *g, framebuffer *fb)
{
    static bool fx_ok;
    if (!fx_ok) fx_ok = fx_init() == 0;
    memset(g, 0, sizeof *g);
    g->fb = fb;
    g->year = g_career.p.year % 3;
    g->control = g_career.control == 1 ? CTRL_JOYSTICK : CTRL_KEYBOARD;
    int ax, ay;
    if (!headless() && plat_pad_axes(&ax, &ay)) g->control = CTRL_JOYSTICK;
    /* mission_init 1068:aad5 (per-mission state; the loading part ran in the front end) */
    g_career.mission_score = 0;
    g_career.fate = 0;
    g_career.landing = 0;
    g_career.ditched = 0;
    g_career.damage = 0;
    g_career.kills[0] = g_career.kills[1] = 0;
    g_career.superior = 0;
    g_career.score_disabled = 0;
    g_career.easy_landings_used = g_career.easy_landings;
    world_build(g);
    g->subject = g->player; /* DS:bab5 */
    memset(&g_ej, 0, sizeof g_ej);
    collide_init();
    /* the AI brains (load_scenario_file's first ai_behaviour pass, the wake list) */
    memset(&g_ai_env, 0, sizeof g_ai_env);
    g_ai_env.detail = g_career.detail;
    g_ai_env.weather = g->tod;
    g_ai_on_store = ai_object_stored;
    g_ai_segment = ai_line_of_sight;
    ai_init(g->objmap, g_mis.nobj, &g->world);
    /* hits and kills of brain objects go through ai_kill_object 516c (4 hit, 5 airborne: the
     * falling wreck), destroyed enemies raise the alert (a2fe) */
    g_weapons_ai.ai_kill = ai_kill_hook;
    g_weapons_ai.enemy_killed = ai_enemy_attacked;
}

bool game_run(framebuffer *fb)
{
    g_trace = getenv("SU_GAME_TRACE") != NULL;
    g_ai_trace_every = getenv("SU_AI_TRACE") ? atoi(getenv("SU_AI_TRACE")) : 0;
    if (g_ai_trace_every) fprintf(stderr, "ai: mission %s year %d tier %d\n", g_mis.file, g_mis.year, g_mis.tier);
    game_t *g = &g_game;
    g_ms0 = plat_ticks_ms();
    g_fake_ticks = 0x1000;
    g_quit = g_script_end = false;
    g_keyq_n = g_npending = 0;
    if (g_game_opts.script && !load_script(g_game_opts.script)) return false;
    game_setup(g, fb);
    gfx_bind(fb);
    game_clock_reset(g); /* 1068:01e5 */
    if (!player_create(g)) return false;
    g->fm.clock = 0;
    player_update(g); /* 1068:02c6 */
    g->player_dead = 0;
    set_view_mode(g, VIEW_COCKPIT);
    g->panel_on = true;
    g->zoom = 7;
    g->draw_cockpit = false;
    g->rwr_range = 9;
    g->look_pitch = g->look_yaw = 0;
    mission_apply_loadout(g_career.p.hardpoints, true); /* apply_loadout(1) 1068:0336 */
    weapons_mission_start(g); /* pools, threat counters, d884 damage reset */
    cockpit_load(g);
    hud_init(g);
    menu_init(g);
    /* sound_init 3402:0002 + sound_start 2ea2:009f (1068:0353): headless runs stay silent
     * (no audio device; the driver still runs) */
    if (sound_init(g_career.sound_device)) {
        if (!headless()) sound_audio_open();
        sound_set_flags(g_career.sound_flags);
    }
    g->stick_x = g->stick_y = 0;
    game_clock_reset(g); /* 1068:037e */
    shake_reset(g);      /* shake_clear 382d:0146 (1068:0006) */
    g->shake_tick = 0;
    g->mission_end = 0xffff;
    bool ok = true;
    for (;;) {
        frame_pace(g);
        game_clock_tick(g);
        shake_update(g); /* the timer ISR's shake_tick 382d:023b */
        if (g->clock_sec > g->mission_end || g->clock_sec >= 0x7ff0) break;
        if (g_script_end || (headless() && (int)g->frame >= (g_game_opts.script ? g_game_opts.max_frames : 1))) break;
        poll_input(g);
        if (g_quit) {
            ok = false;
            break;
        }
        /* keys: autofire DS:0104/0105, key queue, keyboard */
        g->target_cycle_req = false;
        bool leave = false;
        for (;;) {
            int k = key_queue_pop();
            bool queued = k > 0;
            if (!k) k = next_key();
            if (!k) break;
            if (k < 0) { /* scripted shot request: after the frame is drawn */
                key_queue_push(k);
                break;
            }
            if (g->player_dead >= 2 && !g->ejected) continue;
            if (!handle_key(g, k)) {
                leave = true;
                break;
            }
            /* one queued key per frame, as game_main takes it: F3 in the cockpit queues
             * Backspace, F3, Backspace and relies on the panel being redrawn (draw_cockpit
             * recomputed) before the queued F3 runs, else it re-queues itself forever */
            if (queued) break;
        }
        if (leave || g_quit) {
            ok = !g_quit;
            break;
        }
        player_update(g);
        if (g_trace && g->frame % 25 == 0)
            fprintf(stderr, "trace: f %u t %u.%02u st %d dead %d y %d kts %d pitch %d roll %d hdg %d thr %d end %d\n", g->frame,
                    g->clock_sec, (unsigned)(g->clock & 0xff) * 100 / 256, fm_status(&g->fm), g->player_dead,
                    (int)(fm_y(&g->fm) >> 8), fm_speed_kts(&g->fm), fm_pitch(&g->fm), fm_roll(&g->fm), fm_heading(&g->fm),
                    (int)(fm_throttle(&g->fm) >> 8), g->mission_end == 0xffff ? -1 : g->mission_end);
        /* player shadow DS:0120 = x, 0, z, heading */
        g->shadow->x = g->player->x;
        g->shadow->y = 0;
        g->shadow->z = g->player->z;
        g->shadow->yaw = g->player->yaw;
        ai_env_update(g);
        ai_scheduler_tick(); /* 1068:4634 */
        damage_tick(g); /* damage_effects_tick 1068:dcbf */
        weapons_update_signature(g); /* maybe_update_player_signature 9720 */
        ai_detection_update(); /* player_detection_update 1068:a13f */
        waypoint_reached_check(g);
        ai_intercept_dispatch(); /* enemy_intercept_dispatch 1068:a360 */
        if (g_ai_trace_every && g->frame % (unsigned)g_ai_trace_every == 0) ai_debug_dump(stderr, g->frame);
        if (g_ai_target_cleared) g->target = 0, g_ai_target_cleared = false;
        if (g_ai_target_prev_cleared) g->target_prev = 0, g_ai_target_prev_cleared = false;
        render_animate(g->clock, g_career.detail); /* maybe_blink_lights_update 38bf:016e */
        if (g->target_prev == 0 && (g->view_mode == VIEW_TO_TARGET || g->view_mode == VIEW_FROM_TARGET || g->view_mode == VIEW_TARGET))
            set_view_mode(g, VIEW_COCKPIT);
        draw_frame(g);
        sound_frame(g); /* sound_update_frame 3402:059d */
        int k;
        while (g_keyq_n && g_keyq[0] < 0) {
            k = key_queue_pop();
            gev *e = &g_ev[-1 - k];
            write_shot(g, e->arg);
        }
        if (g_game_opts.shot_dir && g_game_opts.shot_every > 0 && g->frame % (unsigned)g_game_opts.shot_every == 0) {
            char p[512];
            snprintf(p, sizeof p, "%s/f%05u.ppm", g_game_opts.shot_dir, g->frame);
            write_shot(g, p);
        }
        if (!headless()) {
            static framebuffer tmp;
            int dx, dy;
            shake_offset(g, &dx, &dy);
            if (!modern_present(g->fb, dx, dy)) plat_present(shake_frame(g, &tmp));
        }
        g->input_suppress = 0;
        weapons_frame_projectiles(g); /* projectiles 24a4, explosions 39fd, smoke 9aeb */
        eject_update(g);
        weapons_frame_late(g); /* smoke emitters 9dc4, decoys 93da */
        g->frame++;
    }
    /* end: 1068:03a4.. */
    fprintf(stderr, "game: mission over at frame %u, clock %us: status %d, dead %d, ejected %d, pos %d,%d,%d, score %d, kills %d/%d, fate %d\n",
            g->frame, g->clock_sec, fm_status(&g->fm), g->player_dead, g->ejected, (int)(fm_x(&g->fm) >> 8),
            (int)(fm_y(&g->fm) >> 8), (int)(fm_z(&g->fm) >> 8), (int)g_career.mission_score, g_career.kills[0],
            g_career.kills[1], g_career.fate);
    shake_reset(g);   /* shake_shutdown 382d:01dd (1068:03ad) */
    sound_shutdown(); /* sound_stop 2ea2:00aa, sound_shutdown 3402:00ed (1068:03b2) */
    cockpit_free();
    hud_free();
    g_career.ditched = g->ejected;
    /* DS:e60a: player_detection_update 1068:a13f */
    weapons_mission_end(g);
    mission_end_input in = {fm_x(&g->fm), fm_z(&g->fm), fm_status(&g->fm), g_ai_player_detected, 0x7fff, 0x7fff};
    mission_evaluate_end(&in);
    ai_free();
    collide_free();
    world_free(g);
    free_script();
    return ok;
}
