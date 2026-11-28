/* Title sequence: maybe_title_sequence 2f5e:2c44.
 *
 * Five objects on the stack form the "world" DS:2bfe (ground and sky both colour 4, one empty
 * grid cell, the objects on the global list su25 -> hell -> 0x5430 -> 0x99b4 -> 0x5e28):
 *   A 0x5e28 hammer and B 0x99b4 sickle spin in from the sides, C 0x5430 (cube, ball and
 *   pyramid) rises from below, E the Su-25 flies over the camera, D a Hellfire hits C, an
 *   explosion (2f5e:298e), then the hammer and sickle move left and the credits (DS:2b86)
 *   scroll up. After 84 s it starts again (music included) until a key is pressed.
 * The camera sits at the origin looking down +z (zoom 8, the full 320x200 viewport).
 * Movement is maybe_lerp_keyframe 2f5e:2932: v += (target - v) / ((end - clock) / dt), so every
 * motion ends exactly at its target at its end time, whatever the frame rate. Key times are
 * whole seconds from DS:2bea; the end times DS:e759.. are set by the keyframe cases. */
#include "title.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "exe.h"
#include "fixmath.h"
#include "frontend.h"
#include "geom.h"
#include "gfx.h"
#include "input.h"
#include "raster.h"
#include "render.h"
#include "render_int.h"
#include "rng.h"
#include "sound.h"

title_opts g_title_opts;

typedef int32_t s32;
typedef int16_t s16;
typedef uint16_t u16;

static u16 ds16(u16 a) { return exe_u16(exe_dsa(a)); }
static s16 dss16(u16 a) { return exe_s16(exe_dsa(a)); }
static uint8_t ds8(u16 a) { return exe_u8(exe_dsa(a)); }

/* ---- clock: game_clock_reset 1068:ae00 / game_clock_tick ae28 / game_clock_resync aeae ---- */
static struct {
    bool headless;
    uint32_t fake;     /* headless timer */
    uint64_t ms0;
    uint32_t last;     /* DS:e601 */
    s32 clock;         /* DS:e67f */
    s16 dt;            /* DS:e67b */
} T;

static uint32_t timer_ticks(void)
{
    if (T.headless) return T.fake;
    return (uint32_t)((plat_ticks_ms() - T.ms0) * 256 / 1000);
}
static void clock_reset(void) { T.last = timer_ticks(), T.clock = 0, T.dt = 1; }
static void clock_resync(void) { T.last = timer_ticks(); }
static void clock_tick(void)
{
    uint32_t t = timer_ticks();
    s16 dt = (s16)(u16)(t - T.last);
    if (dt < 1) dt = 1;
    if (dt > 0x80) dt = 0x80;
    T.dt = dt;
    T.clock += dt;
    T.last = t;
}

/* __aFldiv: signed, truncating */
static s32 ldiv32(s32 a, s32 b) { return b ? a / b : 0; }

/* maybe_lerp_keyframe 2f5e:2932(field, target, end) */
static void lerp(s32 *f, s32 target, s32 end)
{
    s32 n = ldiv32(end - T.clock, (s32)T.dt);
    if (!n) n = 1;
    *f += ldiv32(target - *f, n);
}

/* ---- the explosion, maybe_title_draw_object 2f5e:298e(x, y, z, t0) ---- */
static int proj_dx(s32 x, s32 y, s32 z, int *dy)
{
    int sx, sy;
    render_project(x, y, z, &sx, &sy);
    if (dy) *dy = sy - g_r.cy;
    return sx - g_r.cx;
}

static void tri(int shape, int px, int py, int si, uint16_t cw)
{
    int pts[6] = {px, py, 0, 0, 0, 0};
    switch (shape) { /* 2f5e:2bc0/2c03/2c21/2c2e: shape 2 is the same as 0 here */
    case 1: pts[2] = px, pts[3] = py - si, pts[4] = px + si, pts[5] = py; break;
    case 3: pts[2] = px + si, pts[3] = py - si, pts[4] = px + si, pts[5] = py; break;
    default: pts[2] = px + si, pts[3] = py, pts[4] = px, pts[5] = py + si; break;
    }
    rs_fill_polygon(&g_r.rs, pts, 3, cw);
}

static void draw_explosion(s32 x, s32 y, s32 z, u16 t0)
{
    s32 zz = (s32)((uint32_t)z << 8);
    int cx, cy;
    render_project((s32)((uint32_t)x << 8), (s32)((uint32_t)y << 8), zz, &cx, &cy);
    s16 e = (s16)((u16)T.clock - t0);
    int R = proj_dx((s32)((uint32_t)(u16)(geom_muldiv(0x1e, e, 0x300) + 0x10) << 16), 0, zz, NULL);
    uint16_t pat = (uint16_t)(ds8((u16)(0x2c36 + 2 * geom_muldiv(4, e, 0x300))) << 8);
    for (int i = 0; i < 3; i++) {
        s16 ox = geom_muldiv(dss16((u16)(0x2c1e + 2 * i)), e, 0x300);
        s16 oy = geom_muldiv(dss16((u16)(0x2c2a + 2 * i)), e, 0x300);
        int dy, dx = proj_dx((s32)((uint32_t)(u16)ox << 16), (s32)((uint32_t)(u16)oy << 16), zz, &dy);
        rs_fill_circle(&g_r.rs, cx + dx, cy + dy, R, (uint16_t)(pat | ((i & 1) ? 7 : 8)));
    }
    int si = (s16)R >> 3;
    for (int i = 0, k = 0; i < 8; i++, k += 0x20) {
        int16_t px = (int16_t)proj_dx((s32)((uint32_t)(u16)geom_muldiv((s16)k, e, 0x300) << 16), 0, zz, NULL), py = 0;
        geom_rotate2d(dss16((u16)(0x2c0e + 2 * i)), &px, &py);
        tri((int)rng_bits(2), px + cx, py + cy, si, 0xff0c);
    }
}

/* ---- the sequence ---- */

/* the stack objects: robj fields +6 x, +a y, +e z, +12 yaw, +14 pitch, +16 roll */
enum { OA, OB, OC, OD, OE, NOBJ };
static const u16 k_desc[NOBJ] = {0x5e28, 0x99b4, 0x5430, 0x6052, 0x9ea0};

typedef struct {
    rworld w;
    robj *o[NOBJ];
    unsigned state;    /* bp-0x56 */
    unsigned bit;      /* bp-0x38 */
    int index;         /* bp-0x1e */
    s32 next;          /* bp-0x70 */
    s32 spin, tumble;  /* bp-0x3c, bp-0x5a */
    s32 credits;       /* bp-0x4 (y << 8) */
    s32 end[8];        /* DS:e759 e75d e761 e765 e769 e76d e771 */
} tseq;

static s32 key_time(int i) { return (s32)ds8((u16)(0x2bea + 2 * i)) << 8; }

static void seq_init(tseq *s) /* 2f5e:2d70 */
{
    robj **o = s->o;
    for (int i = 0; i < NOBJ; i++) {
        robj *p = o[i];
        p->x = p->y = p->z = 0;
        p->yaw = p->pitch = p->roll = 0;
        p->flags = OBJ_ACTIVE;
    }
    o[OA]->yaw = 0x5a0, o[OA]->x = (s32)0xfff8f800, o[OA]->z = 0xbb800;
    o[OB]->yaw = 0x5a0, o[OB]->x = 0x70800, o[OB]->z = 0xbb800;
    o[OC]->yaw = 0x5a0, o[OC]->x = 0xc00, o[OC]->z = (s32)0xffff3800;
    o[OD]->pitch = 0xaa0, o[OD]->yaw = 0x5a0, o[OD]->x = 0x1400, o[OD]->z = (s32)0xfffe0c00;
    o[OE]->pitch = 0x28, o[OE]->yaw = 0x5a0, o[OE]->z = (s32)0xfffe0c00;
    s->w.ground = s->w.sky = 4;
    s->tumble = s->spin = 0;
    s->next = 0;
    s->index = 0;
    s->bit = 0;
}

static void seq_move(tseq *s)
{
    robj **o = s->o;
    if (s->state & 1) { /* hammer and sickle spin in */
        lerp(&o[OA]->z, 0x19000, s->end[0]);
        lerp(&o[OB]->z, 0x19000, s->end[0]);
        lerp(&o[OA]->x, 0x100, s->end[0]);
        lerp(&o[OB]->x, 0x100, s->end[0]);
        lerp(&s->spin, 0x92400, s->end[0]);
        lerp(&s->tumble, 0x5a000, s->end[0]);
        o[OA]->yaw = o[OB]->yaw = (s16)(((s16)(s->spin >> 8) % 0x168) << 3);
        o[OA]->pitch = o[OB]->pitch = (s16)(((s16)(s->tumble >> 8) % 0x168) << 3);
        if (o[OB]->z <= 0x19000 || o[OA]->z <= 0x19000) {
            o[OA]->z = o[OB]->z = 0x19000;
            o[OA]->yaw = o[OB]->yaw = 0x5a0;
            o[OA]->pitch = o[OB]->pitch = 0;
        }
    }
    if (s->state & 2) { /* the target rises */
        lerp(&o[OC]->z, 0x19000, s->end[1]);
        o[OC]->y = -(ldiv32(o[OC]->z, 7) + 0x3200);
        if (o[OC]->z >= 0x19000) o[OC]->z = 0x19000;
    }
    if (s->state & 4) { /* the Su-25 */
        lerp(&o[OE]->z, (s32)0xffffd800, s->end[2]);
        lerp(&o[OE]->y, 0x1e00, s->end[2]);
        if (o[OE]->z <= (s32)0xffffd800) o[OE]->z = (s32)0xffffd800;
    }
    if (s->state & 8) { /* the Hellfire */
        lerp(&o[OD]->z, 0xfa00, s->end[3]);
        lerp(&o[OD]->x, (s32)0xffffce00, s->end[3]);
        if (o[OD]->z <= o[OC]->z) o[OD]->z = (s32)0xfffe0c00;
    }
    if (s->state & 0x20) { /* hammer and sickle move up and left */
        lerp(&o[OA]->y, 0x6400, s->end[5]);
        lerp(&o[OB]->y, 0x6400, s->end[5]);
        lerp(&o[OA]->x, (s32)0xffff6a00, s->end[5]);
        lerp(&o[OB]->x, (s32)0xffff6a00, s->end[5]);
        if (o[OA]->x <= (s32)0xffff6a00) {
            o[OA]->x = o[OB]->x = (s32)0xffff6a00;
            o[OA]->y = o[OB]->y = 0x6400;
        }
    }
}

static void seq_credits(tseq *s)
{
    lerp(&s->credits, (s32)0xfffe7000, s->end[6]);
    int y = (s16)(u16)(s->credits >> 8);
    for (u16 p = 0x2b86; ds16(p); p += 2, y += 8) {
        if (y < 0 || y >= 0xbe) continue;
        const char *str = (const char *)&g_exe.img[exe_dsa(ds16(p))];
        int x = (200 - 2 * (int)strlen(str)) & 0xfc;
        gfx_text4x6(x, y, str); /* draw_text4x6_aligned 2bc0:0004 */
    }
}

/* the keyframe switch 2f5e:3229..336e; returns false at the end (case 7) */
static bool seq_keyframe(tseq *s)
{
    if (s->next > T.clock) return true;
    s->index++;
    s->bit = s->bit ? (s->bit << 1) & 0xffff : 1;
    s->state |= s->bit;
    s->next = key_time(s->index);
    robj **o = s->o;
    switch (s->index - 1) {
    case 0:
        s->bit <<= 1, s->state |= s->bit;
        s->end[0] = key_time(4), s->end[1] = key_time(3);
        break;
    case 1:
        o[OE]->z = 0x1f4000;
        s->end[2] = key_time(5);
        break;
    case 2:
        o[OD]->z = 0xfa000;
        s->end[3] = key_time(3);
        break;
    case 3:
        s->state &= ~0x0au;
        o[OD]->z = o[OC]->z = (s32)0xfffe0c00;
        s->end[4] = key_time(4);
        break;
    case 6:
        s->state &= ~0x20u;
        /* fall through */
    case 4:
        s->state &= ~0x11u;
        s->state ^= s->bit;
        s->bit = (unsigned)((s16)s->bit >> 1);
        break;
    case 5:
        s->state &= ~0x04u;
        s->bit <<= 1, s->state |= s->bit;
        s->end[5] = key_time(6), s->end[6] = key_time(7);
        s->credits = 0xc000;
        break;
    case 7:
        s->state = 0;
        return false;
    default: break;
    }
    return true;
}

static void music_start(void)
{
    /* music_load 3402:0138 -> sound_init 0002 -> music_play 01ba */
    if (T.headless) return;
    if (sound_init(g_career.sound_device)) {
        sound_audio_open();
        sound_set_flags(g_career.sound_flags);
        sound_song_play(NULL);
    }
}

static void music_end(void)
{
    if (T.headless) return;
    sound_song_stop(); /* music_stop_free 3402:017d */
    sound_shutdown();  /* 3402:00ed */
}

static int poll_key(framebuffer *fb)
{
    if (!T.headless) {
        plat_present(fb);
        int k;
        if (!plat_poll_dos(&k)) return -1;
        return k;
    }
    static const char *dump;
    static int d0, d1;
    static char ddir[256];
    if (!dump && (dump = getenv("SU_TITLE_DUMP")) && sscanf(dump, "%255[^,],%d,%d", ddir, &d0, &d1) != 3) dump = "";
    if (dump && *dump && T.clock >= d0 && T.clock <= d1) { /* test aid: SU_TITLE_DUMP=dir,from,to */
        char fn[300];
        snprintf(fn, sizeof fn, "%s/t%06d.ppm", ddir, (int)T.clock);
        plat_screenshot(fb, fn);
    }
    if (g_title_opts.shot) {
        if (T.clock < g_title_opts.shot_at) return 0;
        plat_screenshot(fb, g_title_opts.shot);
        return ' ';
    }
    return input_poll_key(); /* scripted: the next key skips */
}

bool title_sequence(framebuffer *fb)
{
    memset(&T, 0, sizeof T);
    T.headless = !input_interactive();
    T.ms0 = plat_ticks_ms();
    static bool fx_ok;
    if (!fx_ok) fx_ok = fx_init() == 0;
    tseq s;
    memset(&s, 0, sizeof s);
    rworld_init(&s.w, 0x10000, 0x10000);
    for (int i = 0; i < NOBJ; i++) s.o[i] = rworld_add(&s.w, k_desc[i], 0, 0, 0, 1, true);
    render_detail_startup(g_career.detail);
    rworld_build(&s.w);
    rworld_set_context(&s.w, true, 1, 0, true, 0x19, 0x50); /* title_sequence 2f5e:2d0e */ /* global list E, D, C, B, A like the stack chain */
    rcamera cam = {0};
    cam.vw = SCREEN_W, cam.vh = SCREEN_H, cam.zoom = 8;
    g_text_fg = 0; /* DS:0210 = 0xff00: black, no background box */
    clock_reset(); /* (sound_start 2ea2:009f installs the timer) */
    /* shake_clear 382d:0146; the key buffer is flushed */
    if (!T.headless) input_flush();
    bool go_on = true;
    for (;;) {
        /* maybe_blink_lights_update 38bf:016e (none of these models blinks) */
        clock_tick();
        if (s.state == 0) {
            music_start();
            clock_reset();
            seq_init(&s);
        }
        seq_move(&s);
        rstats st;
        render_view(fb, &s.w, &cam, &st);
        if (s.state & 0x10) draw_explosion(0, (s32)0xffff9c00, 0x19000, (u16)key_time(3));
        if (s.state & 0x40) seq_credits(&s);
        /* gfx_present 1ec0:0466; frame_ticks_reset 382d:02a2 */
        int k = poll_key(fb);
        if (k < 0) { go_on = false; break; }
        if (k) {
            if (k != 0x03 && k != 0x1b) break;
            sound_mute();
            int a = popup_ask_key("PRESS \"Y\" TO EXIT TO DOS, OR ANY OTHER KEY TO CONTINUE.");
            if (a == 'y' || a == 'Y') {
                config_save();
                go_on = false;
                break;
            }
            clock_resync();
            sound_unmute();
        }
        if (!seq_keyframe(&s)) {
            if (!T.headless) sound_mute();
            music_end();
        }
        if (T.headless) T.fake += (uint32_t)(g_title_opts.ticks > 0 ? g_title_opts.ticks : 6);
        else plat_delay(10);
    }
    /* sound_stop 2ea2:00aa, view_free, music_stop_free, sound_shutdown */
    music_end();
    rworld_free(&s.w);
    return go_on;
}
