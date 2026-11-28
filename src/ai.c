/* Enemy/friendly AI: port of seg 1068:4234..7494, a0f8..a759 (docs/re/ai.md).
 *
 * The working copy of the original (DS:e340..e3a3: performance words DS:e347, the object header
 * DS:e360 and the brain DS:e378) is kept as a byte image so the overlapping fields (the goal packs
 * x/y/z into 5 bytes at DS:e398) behave exactly; routines are named by their address. */
#include "ai.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_ext.h"
#include "aimath.h"
#include "collide.h"
#include "exe.h"
#include "mission.h"
#include "rng.h"

ai_env g_ai_env;
bool g_ai_player_detected;
bool g_ai_target_cleared, g_ai_target_prev_cleared;
void (*g_ai_on_store)(uint16_t id);
/* line of sight 32e6:014e (mask 0x1000, grid objects only, exclude = the looker); set by the
 * game to collide_segment; NULL = clear */
int (*g_ai_segment)(const int32_t p0[3], const int32_t p1[3], uint16_t exclude);
/* the object-segment offset the original would hold for an object (only for the out-of-range read
 * of ds8_rt; tests set it to their layout) */
static uint16_t off_default(uint16_t id) { return (uint16_t)(0x10 + 0x43 * id); }
uint16_t (*g_ai_obj_off)(uint16_t id) = off_default;

/* ------------------------------------------------------------------ memory model */

#define WBASE 0xe340
static uint8_t W[0x80];
static inline uint8_t rb(int a) { return W[a - WBASE]; }
static inline uint16_t rw(int a) { return (uint16_t)(W[a - WBASE] | W[a - WBASE + 1] << 8); }
static inline int16_t rs(int a) { return (int16_t)rw(a); }
static inline int32_t rl(int a) { return (int32_t)(rw(a) | (uint32_t)rw(a + 2) << 16); }
static inline void wb(int a, unsigned v) { W[a - WBASE] = (uint8_t)v; }
static inline void ww(int a, unsigned v) { W[a - WBASE] = (uint8_t)v, W[a - WBASE + 1] = (uint8_t)(v >> 8); }
static inline void wl(int a, int32_t v) { ww(a, (uint16_t)(uint32_t)v), ww(a + 2, (uint16_t)((uint32_t)v >> 16)); }
static inline int16_t w16(int32_t v) { return (int16_t)(uint16_t)(uint32_t)v; }
static inline int32_t add32(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
static inline int32_t sub32(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
static inline int32_t abs32(int32_t v) { return v < 0 ? (int32_t)(0u - (uint32_t)v) : v; }
static inline int32_t shl8(int32_t v) { return (int32_t)((uint32_t)v << 8); }

/* working copy fields */
enum {
    P_TURN = 0xe347, P_VMAX = 0xe349, P_VCRUISE = 0xe34b, P_VSLOW = 0xe34d, P_ACCEL = 0xe34f, P_ALT = 0xe351,
    H_DESC = 0xe360, H_FLAGS = 0xe362, H_X = 0xe366, H_Y = 0xe36a, H_Z = 0xe36e,
    H_YAW = 0xe372, H_PITCH = 0xe374, H_ROLL = 0xe376,
    B_CLASS = 0xe378, B_OBJ = 0xe37a, B_KIND = 0xe37c, B_FLAGS = 0xe37d, B_NEXT = 0xe37e, B_LAST = 0xe380,
    B_WAKE = 0xe382, B_STATE = 0xe384, B_ENGAGE = 0xe385, B_TIMEOUT = 0xe386, B_WSEL = 0xe388,
    B_AMMO = 0xe389, B_WTIMER = 0xe38a, B_TARGET = 0xe38c, B_SCRSEG = 0xe38e, B_SCRPC = 0xe390,
    B_SPEED = 0xe392, B_POFF = 0xe396, B_TFALT = 0xe397, B_P = 0xe398, B_OCT = 0xe3a2,
};

/* DS tables of the EXE */
static inline uint8_t ds8(uint16_t a) { return exe_u8(exe_dsa(a)); }
static inline uint16_t ds16(uint16_t a) { return exe_u16(exe_dsa(a)); }
static inline int16_t dss16(uint16_t a) { return exe_s16(exe_dsa(a)); }
/* a DS byte that may be a runtime variable: out-of-ammo brains (e388 = 0xff) index the weapon
 * table past its end and land on DS:0118/011a (the targets) */
static uint8_t ds8_rt(uint16_t a)
{
    if (a >= 0x118 && a < 0x11c) {
        uint16_t v = a < 0x11a ? g_ai_env.target : g_ai_env.target_prev;
        v = v ? g_ai_obj_off(v) : 0;
        return (uint8_t)(a & 1 ? v >> 8 : v);
    }
    return ds8(a);
}
#define CLS() rw(B_CLASS)
static inline uint8_t cls8(int off) { return ds8((uint16_t)(CLS() + off)); }
#define KIND() cls8(0x12)          /* 0 plane, 1 helicopter, 2 vehicle, 4 site, 5 static */
#define STATE_FLAGS(s) ds8((uint16_t)(0x0e38 + (s)))

/* objects and brains */
static robj **s_obj;
static int s_nobj;
static uint8_t (*s_br)[AI_BRAIN_SIZE];
static bool *s_hasbr;
static uint16_t s_list;          /* DS:e345 */
static bool s_sorted = true;     /* DS:0e4f */
static bool s_e35f = true;       /* DS:e35f (stream command 0x89 clears it: enemy brains frozen) */
static uint16_t s_dt;            /* DS:b462 */
static uint16_t s_delay;         /* DS:b464 */
static uint16_t s_next_det;      /* DS:b6be */
static uint16_t s_next_icpt;     /* DS:b6b4 */
static bool s_alert;             /* DS:e64b */
static bool s_tracked;           /* DS:e654 */
static int32_t s_last[3];        /* DS:e659 last known player position */
static uint8_t s_alertness;      /* DS:e66a */
static uint8_t s_det_player[3], s_det_other[3]; /* DS:e650 / e655 (seekers 0..2; e653 = e651) */
static uint16_t *s_glist;        /* global list (DS:00ee) order */
static int s_nglist;
/* scripts: e38e holds an index into this table (1-based), e390 the offset */
static uint8_t **s_script;
static int *s_script_len;
static int s_nscript;
static int s_airfield_script0;   /* first airfield landing script (7a54) */

static robj *OBJ(uint16_t id) { return id && id <= s_nobj ? s_obj[id] : NULL; }
static uint8_t *BR(uint16_t id) { return id && id <= s_nobj && s_hasbr[id] ? s_br[id] : NULL; }
static uint16_t brw(uint16_t id, int off)
{
    uint8_t *b = BR(id);
    return b ? (uint16_t)(b[off] | b[off + 1] << 8) : 0;
}
static uint8_t brb(uint16_t id, int off)
{
    uint8_t *b = BR(id);
    return b ? b[off] : 0;
}
static void brsw(uint16_t id, int off, unsigned v)
{
    uint8_t *b = BR(id);
    if (b) b[off] = (uint8_t)v, b[off + 1] = (uint8_t)(v >> 8);
}
static uint16_t ofl(uint16_t id) { robj *o = OBJ(id); return o ? (uint16_t)(o->flags & ~OBJ_QUEUED) : 0; }
static int32_t ox(uint16_t id) { robj *o = OBJ(id); return o ? o->x : 0; }
static int32_t oy(uint16_t id) { robj *o = OBJ(id); return o ? o->y : 0; }
static int32_t oz(uint16_t id) { robj *o = OBJ(id); return o ? o->z : 0; }
static void opos(uint16_t id, int32_t p[3]) { p[0] = ox(id), p[1] = oy(id), p[2] = oz(id); }
static uint16_t ocls(uint16_t id) { return brw(id, 0); }   /* obj_class_ptr 2180 */
#define PLAYER 1
static void hpos(int32_t p[3]) { p[0] = rl(H_X), p[1] = rl(H_Y), p[2] = rl(H_Z); }
static uint16_t sec(void) { return g_ai_env.clock_sec; }
static uint16_t clk(void) { return (uint16_t)g_ai_env.clock; }
static int diff(void) { return g_mis.tier; }

uint8_t *ai_brain(uint16_t id) { return BR(id); }
uint16_t ai_wake_list(void) { return s_list; }
int ai_state(uint16_t id) { return BR(id) ? brb(id, 0xc) : -1; }

/* ------------------------------------------------------------------ load / store (219e / 2220) */

static void ai_load_state(uint16_t id)
{
    uint8_t *b = BR(id);
    if (b[5] & 0x20) {
        memcpy(&W[B_CLASS - WBASE], b, 0x16);
        ww(B_SCRSEG, 0);
        ww(B_SCRPC, 0xffff);
    } else {
        memcpy(&W[B_CLASS - WBASE], b, AI_BRAIN_SIZE);
    }
    robj *o = OBJ(id);
    ww(H_DESC, o->desc);
    ww(H_FLAGS, o->flags & ~OBJ_QUEUED);
    ww(0xe364, 0);
    wl(H_X, o->x), wl(H_Y, o->y), wl(H_Z, o->z);
    ww(H_YAW, (uint16_t)o->yaw), ww(H_PITCH, (uint16_t)o->pitch), ww(H_ROLL, (uint16_t)o->roll);
    if (rw(H_FLAGS) & 2) ww(H_YAW, 0), ww(H_PITCH, 0), ww(H_ROLL, 0);
    uint16_t p = ds16((uint16_t)(CLS() + 0x13));
    int n = (int8_t)cls8(0x12) <= 2 ? 6 : 1;
    for (int i = 0; i < n; i++) ww(P_TURN + 2 * i, ds16((uint16_t)(p + 2 * i)));
}

static void ai_store_state(uint16_t id)
{
    uint8_t *b = BR(id);
    memcpy(b, &W[B_CLASS - WBASE], (rb(B_FLAGS) & 0x20) ? 0x16 : AI_BRAIN_SIZE);
    robj *o = OBJ(id);
    o->desc = rw(H_DESC);
    o->flags = (uint16_t)((rw(H_FLAGS) & ~OBJ_QUEUED) | (o->flags & OBJ_QUEUED));
    o->x = rl(H_X), o->y = rl(H_Y), o->z = rl(H_Z);
    if (!(rw(H_FLAGS) & 2)) o->yaw = rs(H_YAW), o->pitch = rs(H_PITCH), o->roll = rs(H_ROLL);
    if (g_ai_on_store) g_ai_on_store(id);
}

/* ------------------------------------------------------------------ wake list */

#define NEXT(id) brw(id, 6)
#define WAKE(id) brw(id, 0xa)

/* sched_insert 2261 */
static uint16_t sched_insert(uint16_t list, uint16_t b)
{
    if (!list) {
        brsw(b, 6, 0);
        return b;
    }
    if (!s_sorted) {
        brsw(b, 6, list);
        return b;
    }
    uint16_t p = list, prev = 0, w = WAKE(b);
    do {
        if (w <= WAKE(p)) break;
        prev = p;
        p = NEXT(p);
    } while (p);
    if (prev) brsw(prev, 6, b);
    else list = b;
    brsw(b, 6, p);
    return list;
}

/* ai_sched_commit 4478: merge the pending list */
static void sched_commit(uint16_t si)
{
    if (!si) return;
    if (!s_list) {
        s_list = si;
        return;
    }
    uint16_t di = s_list, cx = 0;
    while (si) {
        if (di && WAKE(si) > WAKE(di)) {
            cx = di;
            di = NEXT(di);
            continue;
        }
        if (cx) brsw(cx, 6, si);
        else s_list = si;
        cx = si;
        uint16_t t = NEXT(si);
        brsw(si, 6, di);
        si = t;
    }
}

/* FUN_1068_43b8: remove from the wake list */
static void sched_remove(uint16_t b)
{
    uint16_t si = s_list, di = 0, cx = si;
    while (si) {
        if (si == b) {
            if (di) brsw(di, 6, NEXT(si));
            else cx = NEXT(si);
            break;
        }
        di = si;
        si = NEXT(si);
    }
    s_list = cx;
}

/* FUN_1068_5150 */
static void sched_requeue(uint16_t b)
{
    sched_remove(b);
    s_list = sched_insert(s_list, b);
}

/* FUN_1068_443e */
static void sched_resort(void)
{
    uint16_t di = 0;
    while (s_list) {
        uint16_t si = s_list;
        s_list = NEXT(si);
        di = sched_insert(di, si);
    }
    s_list = di;
}

/* ------------------------------------------------------------------ threat counters (aebd..afad) */

static uint16_t cur_wdef_of(const uint8_t *b) /* aebd */
{
    uint16_t c = (uint16_t)(b[0] | b[1] << 8);
    return ds16((uint16_t)(c + 0xc + 2 * b[0x10]));
}
static void thr_lost(const uint8_t *b) /* af62 */
{
    if ((uint16_t)(b[0x14] | b[0x15] << 8) == PLAYER && (b[0xd] == 2 || b[0xd] == 3))
        ai_ext_threat_lock(cur_wdef_of(b), -1);
}
static void thr_lock(const uint8_t *b) /* af2c */
{
    if ((uint16_t)(b[0x14] | b[0x15] << 8) == PLAYER && (b[0xd] == 2 || b[0xd] == 3))
        ai_ext_threat_lock(cur_wdef_of(b), 1);
}
static void thr_illum(const uint8_t *b) /* afad */
{
    if ((uint16_t)(b[0x14] | b[0x15] << 8) == PLAYER) ai_ext_threat_illuminate(cur_wdef_of(b));
}
#define WB() (&W[B_CLASS - WBASE])

/* FUN_1068_736e: deactivate an object */
static void obj_deactivate(uint16_t id)
{
    robj *o = OBJ(id);
    if (!o) return;
    if ((o->flags & 0x800) && BR(id)) {
        thr_lost(BR(id));
        brsw(id, 0x14, 0);
    }
    o->flags &= ~OBJ_ACTIVE;
    if (g_ai_on_store) g_ai_on_store(id);
}

/* ------------------------------------------------------------------ small helpers */

static int16_t f733c(void) /* turn step: e347 * dt >> 8 */
{
    return w16(((int32_t)rs(P_TURN) * (int16_t)s_dt) >> 8);
}
static int32_t f7352(void) /* distance this think: dt * speed >> 8 */
{
    return (int32_t)((uint32_t)(int32_t)(int16_t)s_dt * (uint32_t)rl(B_SPEED)) >> 8;
}
static int32_t f7438(int32_t z, int32_t x) /* Manhattan from the object */
{
    return add32(abs32(sub32(rl(H_Z), z)), abs32(sub32(rl(H_X), x)));
}
static void f6588(void) /* helicopter nose angle from speed */
{
    if (KIND() != 1) return;
    int32_t num = -(int32_t)((uint32_t)rl(B_SPEED) * 120u);
    int32_t den = shl8(rs(P_VMAX));
    wb(B_POFF, den ? (uint8_t)(num / den) : 0);
}
static void f65c6(void)
{
    if (KIND() == 1) ww(H_PITCH, (uint16_t)am_norm(w16(rs(H_PITCH) - (int8_t)rb(B_POFF))));
}
static void f65e4(void)
{
    if (KIND() == 1) ww(H_PITCH, (uint16_t)am_norm(w16((int8_t)rb(B_POFF) + rs(H_PITCH))));
}
static void f6192(int16_t v) /* approach speed v (<<8) at e34f */
{
    int32_t t = shl8(v), sp = rl(B_SPEED);
    if (t == sp) return;
    int32_t step = (int32_t)((uint32_t)shl8(rs(P_ACCEL)) * (uint32_t)(int32_t)(int16_t)s_dt) >> 8;
    if (t < sp) {
        sp = sub32(sp, step);
        if (t > sp) sp = t;
    } else {
        sp = add32(sp, step);
        if (t < sp) sp = t;
    }
    wl(B_SPEED, sp);
    f6588();
}
static void f60fa(void) { f6192(rs(P_VMAX)); }
static void f6102(void) { f6192(rs(P_VCRUISE)); }
static void f610a(void) { f6192(rs(P_VSLOW)); }
static void f6112(void) { f6192(0); }
static void f6256(void) /* move along yaw/pitch */
{
    int32_t p[3];
    hpos(p);
    am_move(p, f7352(), rs(H_PITCH), rs(H_YAW));
    wl(H_X, p[0]), wl(H_Y, p[1]), wl(H_Z, p[2]);
}
static void f626e(int16_t rate, int16_t target) /* pitch toward target, clamped to +-30 deg */
{
    int16_t step = w16(((int32_t)rate * (int16_t)s_dt) >> 8);
    int16_t p = am_approach(rs(H_PITCH), target, step);
    if (p > 0xf0 && p <= 0x2d0) p = 0xf0;
    else if (p >= 0x870 && p < 0xa50) p = 0xa50;
    ww(H_PITCH, (uint16_t)p);
}
static void f62c4(int16_t rate, int16_t target) /* roll toward target */
{
    int16_t cur = rs(H_ROLL);
    int16_t step = w16(((int32_t)rate * (int16_t)s_dt) >> 8);
    if (cur < target) {
        if (cur < 0x5a0 && target >= 0x5a0) {
            cur = am_norm(w16(cur - step));
            if (cur < target && cur >= 0x5a0) cur = target;
        } else {
            int16_t d = w16(target - cur);
            if (d < step) cur = target;
            else if (d >= 0x5a0) cur = am_norm(w16(cur - step));
            else cur = am_norm(w16(cur + step));
        }
    } else if (cur > target) {
        if (cur >= 0x5a0 && target < 0x5a0) {
            cur = am_norm(w16(cur + step));
            if (cur > target && cur < 0x5a0) cur = target;
        } else {
            int16_t d = w16(cur - target);
            if (d < step) cur = target;
            else if (d < 0x5a0) cur = am_norm(w16(cur - step));
            else cur = am_norm(w16(cur + step));
        }
    }
    ww(H_ROLL, (uint16_t)cur);
}

/* goal packing: 5ae4 / 5b28 / 5b9e / 5be2 */
static void goal_get(int32_t g[3])
{
    g[0] = (int32_t)((uint32_t)rw(B_P) << 16);
    g[1] = (int32_t)((uint32_t)rb(0xe39a) << 12);
    g[2] = (int32_t)((uint32_t)rw(0xe39b) << 16);
}
static void alt_get(int32_t g[3])
{
    g[0] = (int32_t)((uint32_t)rw(0xe39d) << 16);
    g[1] = (int32_t)((uint32_t)rb(0xe39f) << 12);
    g[2] = (int32_t)((uint32_t)rw(0xe3a0) << 16);
}
static int f5cfa(void);
static void set_goal(const int32_t p[3])
{
    ww(B_P, (uint16_t)((uint32_t)p[0] >> 16));
    wb(0xe39a, (uint8_t)((uint32_t)(p[1] >> 4) >> 8));
    ww(0xe39b, (uint16_t)((uint32_t)p[2] >> 16));
    wb(B_OCT, (uint8_t)((f5cfa() + 3) & 7));
    wb(B_FLAGS, rb(B_FLAGS) & ~4);
}
static void set_alt(const int32_t p[3])
{
    ww(0xe39d, (uint16_t)((uint32_t)p[0] >> 16));
    wb(0xe39f, (uint8_t)((uint32_t)(p[1] >> 4) >> 8));
    ww(0xe3a0, (uint16_t)((uint32_t)p[2] >> 16));
}

/* 5cfa: octant of the goal around the object */
static int f5cfa(void)
{
    int32_t g[3];
    goal_get(g);
    int32_t x = rl(H_X), z = rl(H_Z);
    int32_t dx = sub32(g[0], x), dz = sub32(g[2], z);
    if (g[0] >= x) {
        if (g[2] >= z) return dx >= dz ? 1 : 0;
        return (int32_t)(0u - (uint32_t)dz) > dx ? 3 : 2;
    }
    int32_t ndx = (int32_t)(0u - (uint32_t)dx);
    if (g[2] >= z) return ndx < dz ? 7 : 6;
    return ndx < (int32_t)(0u - (uint32_t)dz) ? 4 : 5;
}
/* 5cbc: the goal is behind (passed) */
static bool f5cbc(void)
{
    int o = f5cfa(), r = rb(B_OCT);
    return o == r || o == ((r + 1) & 7) || o == ((r + 2) & 7);
}

/* ai_set_wake_delay 5104 */
static void set_wake_delay(uint16_t n)
{
    wb(B_FLAGS, rb(B_FLAGS) & ~4);
    if (n == 0xfffe) ww(B_TIMEOUT, 0xfffe);
    else if (n == 0xffff) ww(B_TIMEOUT, 0xffff);
    else {
        uint16_t t = (uint16_t)(n + sec());
        ww(B_TIMEOUT, t > 0x7ff0 ? 0x7ff0 : t);
    }
}

/* maybe_update_threat_counters 73c0: clamp to the mission rectangle (hi words) */
static void clamp_bounds(int32_t p[3])
{
    const int32_t *b = g_mis.bounds;
    if ((int16_t)(p[0] >> 16) < (int16_t)(b[0] >> 16)) p[0] = b[0];
    if ((int16_t)(p[0] >> 16) > (int16_t)(b[1] >> 16)) p[0] = b[1];
    if ((int16_t)(p[2] >> 16) < (int16_t)(b[2] >> 16)) p[2] = b[2];
    if ((int16_t)(p[2] >> 16) > (int16_t)(b[3] >> 16)) p[2] = b[3];
}
/* player_detected_test a0f8 */
static bool in_bounds(uint16_t id)
{
    const int32_t *b = g_mis.bounds;
    int16_t x = (int16_t)(ox(id) >> 16), z = (int16_t)(oz(id) >> 16);
    return x >= (int16_t)(b[0] >> 16) && x <= (int16_t)(b[1] >> 16) && z >= (int16_t)(b[2] >> 16) &&
           z <= (int16_t)(b[3] >> 16);
}

/* 7240: distance to an object (units, >> 8), optionally + the follow offset; 0xffff if far */
static uint16_t f7240(uint16_t t, bool off)
{
    int32_t dx = sub32(ox(t), rl(H_X)) >> 8, dz = sub32(oz(t), rl(H_Z)) >> 8;
    if (off) dx = add32(dx, rs(0xe39a)), dz = add32(dz, rs(0xe39e));
    int32_t d = add32(abs32(dz), abs32(dx));
    return (int16_t)(d >> 16) >= 1 ? 0xffff : (uint16_t)d;
}
/* 72fc: distance to the goal (units) */
static uint16_t f72fc(void)
{
    int32_t g[3];
    goal_get(g);
    int32_t d = f7438(g[2], g[0]) >> 8;
    return (int16_t)(d >> 16) >= 1 ? 0xffff : (uint16_t)d;
}
/* 7474: the object is the subject of views 7/8 */
static bool f7474(void)
{
    return rw(B_OBJ) == g_ai_env.target_prev && (g_ai_env.view_mode == 7 || g_ai_env.view_mode == 8);
}

/* 63b4: ground / obstacle avoidance for unscripted flyers below 0x1000000 raw */
static int16_t f63b4(int16_t p)
{
    if (rw(B_SCRPC) == 0xffff && rs(0xe36c) < 0x100) {
        uint16_t h = rw(0xe36b);
        if (rb(B_TFALT) && (uint16_t)(rb(B_TFALT) << 4) >= h) return 0xf0;
        if (h < 0x500 || h <= (uint16_t)rw(P_ALT)) {
            uint16_t o = am_obstacle_height(rl(H_X), rl(H_Z));
            if (h < o) {
                wb(B_TFALT, (uint8_t)((uint16_t)(o + 0xc8) >> 4));
                return 0xf0;
            }
            if (h < (uint16_t)rw(P_ALT)) {
                wb(B_TFALT, (uint8_t)(rs(P_ALT) >> 4));
                return 0xf0;
            }
        }
    }
    wb(B_TFALT, 0);
    return p;
}

/* 5ee0: steer to a point */
static void f5ee0(const int32_t g[3])
{
    int16_t b = am_bearing(rl(H_X), rl(H_Z), g[0], g[2]);
    int16_t di = w16(b - rs(H_YAW));
    if (di > 0x5a0) di = w16(di - 0xb40);
    else if (di < -0x5a0) di = w16(di + 0xb40);
    int16_t t = f733c();
    int16_t half = (int16_t)(rs(P_TURN) / 2);
    ww(H_YAW, (uint16_t)am_approach(rs(H_YAW), b, half < di ? t : (int16_t)(t / 2)));
    if (KIND() == 2) {
        f6256();
        s_delay = 4;
        return;
    }
    f62c4(0xc8, am_norm((int16_t)(w16(-di) / 2)));
    int32_t d = f7438(g[2], g[0]);
    int16_t pt;
    if ((int16_t)(d >> 16) >= 0x1f) {
        int32_t y = rl(H_Y);
        pt = (y <= 0x50000 || shl8(rs(P_ALT)) >= y) ? 0xf0 : 0;
        s_delay = 4;
    } else {
        int32_t ty = shl8(rs(P_ALT));
        if (ty < g[1]) ty = g[1];
        if (abs32(sub32(rl(H_Y), ty)) < 0xa00) pt = 0;
        else {
            int32_t f[3], t3[3] = {g[0], ty, g[2]};
            hpos(f);
            pt = am_pitch(f, t3);
        }
        s_delay = 2;
    }
    f626e(0x118, f63b4(pt));
    f6256();
}

/* 6078 / 608e: weave */
static void f6078(void)
{
    wb(0xe39a, rb(0xe39a) == 0);
    ww(0xe39b, (uint16_t)(sec() + 3));
}
static void f608e(void)
{
    if (rw(0xe39b) <= sec()) f6078();
    int16_t t = f733c();
    f62c4(0x168, rb(0xe39a) ? 0x168 : 0x9d8);
    int16_t r = rs(H_ROLL);
    ww(H_YAW, (uint16_t)am_norm(w16(r > 0 && r < 0x2d0 ? rs(H_YAW) - t : rs(H_YAW) + t)));
    f626e(0x118, f63b4(rs(B_P)));
    f6256();
}

/* 611a: match the followed aircraft's speed */
static void f611a(void)
{
    uint16_t t = rw(B_P);
    uint16_t c = ocls(t);
    if (ds8((uint16_t)(c + 0x12)) <= 1) {
        int16_t lo = rs(P_VSLOW) < 0x28 ? 0x28 : rs(P_VSLOW);
        int16_t ts = (int16_t)brw(t, 0x1b);
        if (ts >= lo) {
            if (ts < rs(P_VMAX)) f6192(ts);
            else f60fa();
            return;
        }
    }
    f610a();
}

/* 6600: turret turns to its target */
static void f6600(void)
{
    uint16_t t = rw(B_TARGET);
    if (!t || !rb(B_ENGAGE)) return;
    int16_t b = am_bearing(rl(H_X), rl(H_Z), ox(t), oz(t));
    ww(H_YAW, (uint16_t)am_approach(rs(H_YAW), b, w16(((int32_t)rs(P_TURN) * (int16_t)s_dt) >> 8)));
}

/* 6442: altitude choice for the manoeuvres (pitch target in e398) */
static void f6442(void)
{
    int32_t y = rl(H_Y);
    if (y >= 0x7fff00) {
        ww(B_P, 0xa50);
        return;
    }
    int16_t my = w16(y >> 8), ty;
    uint16_t t = rw(B_TARGET);
    if (t) {
        int32_t yy = oy(t);
        if (yy >= 0x7fff00) {
            ww(B_P, 0xf0);
            return;
        }
        ty = w16(yy >> 8);
    } else ty = 0;
    int16_t alt = rs(P_ALT);
    if (ty < alt) ty = alt;
    int16_t v;
    if (w16(ty - 0x1f4) > my) v = 0xf0;
    else if (w16(ty - 0xfa) > my) v = w16(rng_random(0x50) + 0x28);
    else if (w16(ty - 0x32) > my) v = w16(rng_random(0x28) + 0x28);
    else if (w16(ty + 0x32) > my) v = 0;
    else if (w16(ty + 0xfa) > my) v = w16(rng_random(0x50) + 0xac8);
    else v = 0xa50;
    ww(B_P, (uint16_t)v);
    if (v >= 0x5a0 && v <= 0xaf0) {
        if (my < w16(alt - 5)) ww(B_P, 0x28);
        else if (my < alt) ww(B_P, 0);
        else if (my < w16(alt + 0x64)) ww(B_P, 0xaf0);
    }
}

/* 5a3c: patrol legs 10000 units long in a random direction */
static void f5a3c(int32_t a[3], int32_t b[3])
{
    switch (rng_bits(2)) {
    case 0: a[2] = sub32(a[2], 0x271000), b[2] = add32(b[2], 0x271000); break;
    case 1: a[0] = sub32(a[0], 0x271000), b[0] = add32(b[0], 0x271000); break;
    case 2:
        a[0] = sub32(a[0], 0x1b5800), a[2] = add32(a[2], 0x1b5800);
        b[0] = add32(b[0], 0x1b5800), b[2] = sub32(b[2], 0x1b5800);
        break;
    default:
        a[0] = add32(a[0], 0x1b5800), a[2] = add32(a[2], 0x1b5800);
        b[0] = sub32(b[0], 0x1b5800), b[2] = sub32(b[2], 0x1b5800);
        break;
    }
    clamp_bounds(a);
    clamp_bounds(b);
}

/* ------------------------------------------------------------------ weapons (6a80 / 6ab6 / 66b2 / 714c / 6d20) */

static uint16_t cur_wdef(void) { return ds16((uint16_t)(CLS() + 0xc + 2 * rb(B_WSEL))); }

static uint8_t det_factor(bool player, int sk);

/* weapon_can_lock 6ab6 (aspect check, target, launcher, def) */
static bool can_lock(bool aspect, uint16_t tgt, uint16_t shooter, uint16_t def)
{
    if (!(ofl(tgt) & 1)) return false;
    uint8_t sk = ds8((uint16_t)(def + 6));
    uint8_t sig = ds8((uint16_t)(ocls(tgt) + sk + 6));
    int32_t ax = abs32(sub32(ox(tgt), ox(shooter)));
    int32_t ay = abs32(sub32(oy(tgt), oy(shooter)));
    int32_t az = abs32(sub32(oz(tgt), oz(shooter)));
    int32_t m = add32(ax, az) >> 8;
    if (tgt == PLAYER) {
        if (diff() >= 3) m = add32(m >> 2, m >> 1);
        if ((sk == 0 && g_ai_env.jammer_a) || (sk == 2 && g_ai_env.jammer_b))
            m = (int32_t)((uint32_t)m << 3) / 4;
    }
    uint16_t r = ds16((uint16_t)(def + 9));
    if ((uint32_t)m >= r) return false;
    int16_t k = w16(((int32_t)(int16_t)sig * (int16_t)ds8((uint16_t)(def + 7))) >> 6);
    uint32_t p = ((uint32_t)(uint16_t)k * (uint16_t)(r - (uint16_t)m)) << 2;
    uint16_t q = r ? (uint16_t)(p / r) : 0;
    uint8_t f = det_factor(shooter == PLAYER, sk);
    int16_t qq = w16(((int32_t)(int16_t)q * (int16_t)(f * 2)) >> 8);
    if (qq < 0x40) return false;
    if (aspect) {
        uint8_t sh = ds8((uint16_t)(def + 0xb));
        if (sh != 0xff) {
            if (!((ax >> sh) < ay)) return false;
            if (!((az >> sh) < ay)) return false;
        }
    }
    return true;
}
static bool f6a80(void) { return can_lock(true, rw(B_TARGET), rw(B_OBJ), cur_wdef()); }

/* detection factor of a seeker type: DS:e650[] (looker = player) / DS:e655[] */
static uint8_t det_factor(bool player, int sk)
{
    /* e650 = f(b1), e651 = e653 = f(b0), e652 = f(b2); e655 = f(b1'), e656 = e658 = f(b0'), e657 = f(b2') */
    const uint8_t *t = player ? s_det_player : s_det_other;
    switch (sk) {
    case 0: return t[1];
    case 1: return t[0];
    case 2: return t[2];
    case 3: return t[0];
    default: return t[1];
    }
}

/* 66b2: look for a target; *res: 0 no luck, 1 out of range but near, 2 nothing in range */
static uint16_t f66b2(uint8_t *res)
{
    uint16_t t = rw(B_TARGET);
    if (!(t && (ofl(t) & 1))) {
        t = 0;
        if (g_mis.nfriends == 1) {
            uint16_t b = g_mis.friends[0];
            if ((brb(b, 5) & 0x40) || !(ofl(b) & 1)) {
                *res = 2;
                return 0;
            }
            t = b;
        } else {
            uint16_t best = 0, bd = 0;
            int n = g_mis.nfriends < MIS_FRIENDS ? g_mis.nfriends : MIS_FRIENDS;
            for (int i = n - 1; i >= 0; i--) {
                uint16_t b = g_mis.friends[i];
                if (brb(b, 5) & 0x40) continue;
                if (!(ofl(b) & 1)) continue;
                uint16_t di = (uint16_t)(f7438(oz(b), ox(b)) >> 16);
                if (!best || di < bd) best = b, bd = di;
            }
            if (!best) {
                *res = 2;
                return 0;
            }
            t = best;
        }
    }
    int32_t ax = abs32(sub32(rl(H_X), ox(t)));
    int32_t ay = abs32(sub32(rl(H_Y), oy(t)));
    int32_t az = abs32(sub32(rl(H_Z), oz(t)));
    uint16_t manh = (uint16_t)((uint32_t)add32(ax, az) >> 16);
    uint16_t def = (rb(B_FLAGS) & 0x10) ? cur_wdef() : 0x114a;
    uint8_t sk = ds8(def);
    uint16_t sig = cls8(6 + sk);
    uint16_t rng_ = ds16((uint16_t)(def + 2)) >> 8;
    if (t == PLAYER) {
        bool thr = true;
        uint16_t until = g_ai_env.chaff_until;
        if (sk == 0) {
            if (g_ai_env.jammer_a) sig <<= 1, manh >>= 1;
        } else if (sk == 2) {
            if (g_ai_env.jammer_b) sig <<= 1, manh >>= 1;
            until = g_ai_env.flare_until;
        } else if (sk != 3 && sk != 1) thr = false;
        if (thr && sec() < until) manh >>= 1;
        if (diff() >= 3) sig = (uint16_t)(sig + (int16_t)((int16_t)sig >> 1 >> 1));
    }
    if (rng_ <= manh) {
        manh = (uint16_t)(manh - rng_);
        int32_t dp = sub32(am_dist_xz(ox(PLAYER), oz(PLAYER), rl(H_X), rl(H_Z)), ds16((uint16_t)(def + 2)));
        uint16_t dpl = (uint16_t)((uint32_t)dp >> 16);
        if (manh >= 0xea && dpl >= 0xea) {
            *res = 2;
            return 0;
        }
        if (manh < 0x75 || dpl < 0x75) {
            *res = 0;
            return 0;
        }
        *res = 1;
        return 0;
    }
    int16_t k = w16(((int32_t)(int16_t)sig * (int16_t)ds8((uint16_t)(def + 1))) >> 6);
    uint16_t rem = (uint16_t)(rng_ - manh);
    uint32_t p = ((uint32_t)(uint16_t)k * rem) << 2;
    uint16_t q = rng_ ? (uint16_t)(p / rng_) : 0;
    uint8_t m = det_factor(rw(B_OBJ) == PLAYER, sk);
    int16_t qq = w16(((int32_t)(int16_t)q * (int16_t)(m * 2)) >> 8);
    if ((int16_t)rng_bits(8) > qq) {
        *res = 0;
        return 0;
    }
    uint8_t sh = ds8((uint16_t)(def + 4));
    if (sh != 0xff) {
        if ((ax >> sh) >= ay || !((az >> sh) < ay)) {
            *res = 0;
            return 0;
        }
    }
    unsigned v = s_alertness;
    if (rng_bits(8) > v) {
        s_alertness = (uint8_t)(v + 0x14 < 0xff ? v + 0x14 : 0xff);
        *res = 0;
        return 0;
    }
    int32_t p0[3], p1[3];
    hpos(p0);
    opos(t, p1);
    if (g_ai_segment && g_ai_segment(p0, p1, rw(B_OBJ))) {
        *res = 0;
        return 0;
    }
    ww(B_TARGET, t);
    return t;
}

/* 714c: heading with lead on the player */
static int16_t f714c(void)
{
    if (rw(B_TARGET) != PLAYER) return rs(H_YAW);
    uint16_t def = cur_wdef();
    if (!(ds8((uint16_t)(def + 0x2a)) & 8)) return rs(H_YAW);
    uint16_t d = f7240(PLAYER, false);
    uint16_t dv = ds16((uint16_t)(def + 0x1c));
    uint16_t t = dv ? (uint16_t)(d / dv) : 0;
    if (!t) return rs(H_YAW);
    uint16_t ps = (uint16_t)(brw(PLAYER, 0x1b) * t);
    int32_t p[3];
    opos(PLAYER, p);
    am_move(p, (int32_t)((uint32_t)ps << 8), 0, OBJ(PLAYER)->yaw);
    int16_t b = am_bearing(rl(H_X), rl(H_Z), p[0], p[2]);
    return am_approach(rs(H_YAW), b, 0x50);
}

/* ai_vehicle_move 6d20: the weapon engagement cycle (search, track, lock, fire, reload) */
static void ai_engage(void)
{
    if (rw(B_SCRPC) != 0xffff && !(rb(B_FLAGS) & 1)) return;
    if (rb(B_WSEL) == 0xff) return;
    uint16_t def;
    for (;;) {
        if (rb(B_AMMO) && (def = cur_wdef()) != 0) break;
        thr_lost(WB());
        wb(B_ENGAGE, 0);
        ww(B_TARGET, 0);
        wb(B_WSEL, rb(B_WSEL) + 1);
        if (rb(B_WSEL) >= 2) {
            wb(B_WSEL, 0xff);
            return;
        }
        wb(B_AMMO, cls8(0x10 + rb(B_WSEL)));
    }
    switch (rb(B_ENGAGE)) {
    case 0:
        if (rw(B_WTIMER) > sec()) break;
        {
            uint8_t res = 0;
            uint16_t t = f66b2(&res);
            if (t) {
                wb(B_ENGAGE, 1);
                ww(B_WTIMER, (uint16_t)(ds8((uint16_t)(def + 0x11)) + sec()));
                ww(B_TARGET, t);
                thr_illum(WB());
                break;
            }
            unsigned v;
            uint8_t d5 = ds8((uint16_t)(def + 5));
            if (res == 2) {
                unsigned r = rng_bits(5) + 0x64;
                v = d5 >= r ? d5 : rng_bits(5) + 0x64;
            } else if (res == 1) v = d5 >= 0x3c ? d5 : 0x3c;
            else v = d5;
            ww(B_WTIMER, (uint16_t)(v + sec()));
            ww(B_TARGET, 0);
        }
        break;
    case 1:
        if (rw(B_WTIMER) > sec()) break;
        if (f6a80()) {
            wb(B_ENGAGE, 2);
            thr_lock(WB());
            ww(B_WTIMER, (uint16_t)(ds8((uint16_t)(def + 0x10)) + sec()));
            if (diff() <= 2) ww(B_WTIMER, rw(B_WTIMER) + 1);
            if (ds8((uint16_t)(def + 0x2a)) & 0x40) ww(B_WTIMER, rw(B_WTIMER) + 2);
        } else {
            wb(B_ENGAGE, 0);
            ww(B_WTIMER, (uint16_t)(sec() + 1));
            if (diff() <= 1) ww(B_WTIMER, rw(B_WTIMER) + 1);
            ww(B_TARGET, 0);
        }
        break;
    case 2: {
        if (rw(B_WTIMER) > sec()) break;
        uint16_t t = rw(B_TARGET);
        if (!f6a80() || (brb(t, 5) & 0x40)) {
        lost:
            thr_lost(WB());
            wb(B_ENGAGE, 0);
            ww(B_WTIMER, (uint16_t)(sec() + 1));
            if (diff() <= 2) ww(B_WTIMER, rw(B_WTIMER) + 1);
            ww(B_TARGET, 0);
            break;
        }
        ww(B_WTIMER, (uint16_t)(ds8((uint16_t)(def + 0x12)) + sec()));
        if (diff() <= 3) ww(B_WTIMER, rw(B_WTIMER) + 1);
        if (KIND() == 4 && ds8((uint16_t)(0x0e56 + diff())) > rng_bits(8)) break;
        int32_t d = f7438(oz(t), ox(t));
        int32_t range = (int32_t)((uint32_t)ds16((uint16_t)(def + 0x22)) << 8);
        if (range < d) break;
        int16_t b = am_bearing(rl(H_X), rl(H_Z), ox(t), oz(t));
        int16_t a = w16(rs(H_YAW) - b);
        if (a < 0) a = w16(-a);
        if (a > 0x5a0) a = w16(0xb40 - a);
        if (dss16((uint16_t)(def + 0x14)) < a) break;
        f65c6();
        int32_t own[3], tp[3];
        hpos(own);
        opos(t, tp);
        int16_t pt = am_pitch(own, tp);
        if (!(cls8(0x16) & 8)) {
            int16_t pa = w16(rs(H_PITCH) - pt);
            if (pa < 0) pa = w16(-pa);
            if (pa > 0x5a0) pa = w16(0xb40 - pa);
            if (dss16((uint16_t)(def + 0x14)) < pa) {
                f65e4();
                break;
            }
        }
        if (g_ai_segment && g_ai_segment(own, tp, rw(B_OBJ))) goto lost;
        int32_t spd = KIND() <= 1 ? rl(B_SPEED) : 0;
        int16_t hdg = f714c();
        ai_ext_launch(def, rw(B_OBJ), t, own, spd, hdg, (cls8(0x16) & 8) ? pt : rs(H_PITCH));
        if (rw(B_OBJ) == g_ai_env.target_prev && (g_ai_env.view_mode == 7 || g_ai_env.view_mode == 8))
            ai_ext_launch_sound(def);
        wb(B_AMMO, rb(B_AMMO) - 1);
        wb(B_ENGAGE, 3);
        ww(B_WTIMER, (uint16_t)(ds8((uint16_t)(def + 0x13)) + sec()));
        if (diff() <= 2) ww(B_WTIMER, rw(B_WTIMER) + 1);
        if (ds8((uint16_t)(def + 0x2a)) & 0x40) ww(B_WTIMER, rw(B_WTIMER) + 2);
        f65e4();
        break;
    }
    case 3:
        if (rw(B_WTIMER) <= sec()) {
            wb(B_ENGAGE, 2);
            ww(B_WTIMER, sec());
        }
        break;
    }
    uint16_t left = (uint16_t)(rw(B_WTIMER) - sec()); /* 722a */
    if (left < s_delay) s_delay = left;
}

/* ------------------------------------------------------------------ scripts and events (ai_behaviour 51e0) */

static uint8_t scr_byte(void) /* 5c46 */
{
    uint16_t seg = rw(B_SCRSEG), pc = rw(B_SCRPC);
    ww(B_SCRPC, (uint16_t)(pc + 1));
    if (!seg || seg > s_nscript || pc >= s_script_len[seg - 1]) return 0xff;
    return s_script[seg - 1][pc];
}
static uint16_t scr_word(void) /* 5c5e */
{
    uint8_t a = scr_byte();
    return (uint16_t)(a | scr_byte() << 8);
}
static int32_t scr_24(void) /* 5c80 */
{
    uint8_t a = scr_byte(), b = scr_byte(), c = scr_byte();
    return (int32_t)((uint32_t)a << 8 | (uint32_t)b << 16 | (uint32_t)c << 24);
}

/* FUN_1068_7b69: nearest airfield (DS:e468) record; with `spawn`, skip those within 0xfa000 of the
 * player (except the first one looked at) */
static int nearest_airfield(const int32_t pos[3], bool spawn)
{
    int n = g_mis.nairfields < MIS_AIRFIELDS ? g_mis.nairfields : MIS_AIRFIELDS;
    int best = -1;
    int32_t bd = 0x7fffffff;
    for (int i = n - 1; i >= 0; i--) {
        const int32_t *a = g_mis.airfield[i].pos;
        int32_t d = collide_runway_box_dist(a[0], a[2], pos[0], pos[2]);
        if (best >= 0) {
            if (!(d < bd)) continue;
            if (spawn) {
                if (am_dist_xz(ox(PLAYER), oz(PLAYER), a[0], a[2]) < 0xfa000) continue;
                if (ofl(g_mis.airfield[i].obj) & 8) continue;
            }
        }
        best = i, bd = d;
    }
    return best;
}

static void ai_behaviour(int ev);
static void default_behaviour(void);

static void takeoff_init(void) /* L54cf */
{
    ww(B_P, (uint16_t)(sec() + 10));
    wl(0xe39a, rl(H_X));
    wl(0xe39e, add32(rl(H_Z), 0x9600));
}

static void script_run(void)
{
    for (;;) {
        uint16_t delay = scr_word();
        unsigned op = scr_byte();
        int32_t p[3], q[3];
        switch (op) {
        case 0: wb(B_STATE, 0); set_wake_delay(delay); return;
        case 2:
        case 3:
            wb(B_STATE, op);
            set_wake_delay(delay);
            p[0] = scr_24(), p[1] = scr_24(), p[2] = scr_24();
            set_goal(p);
            return;
        case 6:
            wb(B_STATE, 6);
            set_wake_delay(delay);
            p[0] = scr_24(), p[1] = scr_24(), p[2] = scr_24();
            set_goal(p);
            q[0] = scr_24(), q[1] = scr_24(), q[2] = scr_24();
            set_alt(q);
            return;
        case 8: wb(B_STATE, 8); set_wake_delay(delay); return;
        case 9: wb(B_STATE, 9); set_wake_delay(delay); return;
        case 0xa:
            wb(B_STATE, 0xa);
            set_wake_delay(delay);
            takeoff_init();
            return;
        case 0xb:
            wb(B_STATE, 0xb);
            set_wake_delay(delay);
            wl(B_P, scr_24());
            wl(0xe39c, scr_24());
            return;
        case 0x15:
            wb(B_STATE, 0x15);
            set_wake_delay(delay);
            ww(B_P, scr_word());
            ww(0xe39a, scr_word());
            ww(0xe39c, scr_word());
            ww(0xe39e, scr_word());
            return;
        case 0x16:
            wb(B_STATE, 0x16);
            set_wake_delay(delay);
            ww(B_P, 0);
            return;
        case 0xee: {
            uint16_t n = scr_word();
            uint16_t o = n < MIS_SLOTS ? g_mis.slot_obj[n] : 0;
            if (!(ofl(o) & 1)) continue;
            bool air = ds8((uint16_t)(ocls(o) + 0x12)) <= 1;
            if (air) obj_deactivate(o);
            else {
                ai_ext_ground_kill(o);
                ai_ext_crater(ox(o), oz(o));
            }
            opos(o, p);
            ai_ext_explosion(p, !air, 1, o);
            continue;
        }
        case 0xef: {
            char msg[0x60];
            int k = 0;
            uint8_t c;
            while ((c = scr_byte()) != 0)
                if (k + 1 < (int)sizeof msg) msg[k++] = (char)c;
            msg[k] = 0;
            ai_ext_message(msg);
            continue;
        }
        case 0xf0: mission_notify_event(scr_word()); continue;
        case 0xf1: wb(B_FLAGS, rb(B_FLAGS) | 0x40); continue;
        case 0xf2: wb(B_FLAGS, rb(B_FLAGS) & ~0x40); continue;
        case 0xfe: ww(H_FLAGS, rw(H_FLAGS) & ~1); return;
        case 0xff: ww(B_SCRPC, 0xffff); default_behaviour(); return;
        default: continue;
        }
    }
}

/* L5322: the default behaviour of a brain without a script */
static void default_behaviour(void)
{
    if (KIND() == 4) {
        wb(B_STATE, 1);
        set_wake_delay(0xffff);
        return;
    }
    if (KIND() > 1) {
        wb(B_STATE, 0);
        set_wake_delay(0xffff);
        return;
    }
    if (rb(B_STATE) == 0) {
        wb(B_STATE, 0xa);
        ww(B_TIMEOUT, 0xfffe);
        takeoff_init();
        return;
    }
    {
        int dif = ds8((uint16_t)(0x0e50 + diff()));
        uint16_t t = rw(B_TARGET);
        int32_t p[3], q[3];
        if (!t) {
            int32_t y = rl(H_Y);
            if (!((int16_t)(y >> 16) >= 5) && !(shl8(rs(P_ALT)) <= y)) {
                wb(B_STATE, 8);
                ww(B_TIMEOUT, 0xfffe);
                return;
            }
            wb(B_STATE, 6);
            ww(B_TIMEOUT, 0xffff);
            p[0] = q[0] = rl(H_X);
            p[1] = q[1] = 0x56400;
            p[2] = q[2] = rl(H_Z);
            f5a3c(p, q);
            set_goal(p);
            set_alt(q);
            return;
        }
        if ((cls8(0x16) & 2) && !in_bounds(t)) {
            wb(B_STATE, 2);
            set_wake_delay(0xfffe);
            opos(t, p);
            clamp_bounds(p);
            set_goal(p);
            return;
        }
        uint16_t d = f7240(t, false);
        uint16_t dl = 6;
        if (d > 0xbb8) goto follow;
        {
            int16_t b = am_bearing(rl(H_X), rl(H_Z), ox(t), oz(t));
            int16_t a = w16(rs(H_YAW) - b);
            if (a < 0) a = w16(-a);
            if (a > 0x5a0) a = w16(0xb40 - a);
            bool facing = a <= 0x2d0;
            a = w16(OBJ(t)->yaw - b);
            if (a < 0) a = w16(-a);
            if (a > 0x5a0) a = w16(0xb40 - a);
            bool behind = a >= 0x2d0;
            int r = (int)rng_bits(8);
            int st = -1;
            if (dif + 0x32 < r) {
                unsigned k = rng_bits(5);
                static const int8_t tab[9] = {8, 0xc, 0xd, 0xd, 0xe, 0xe, 0x13, 0x14, 0x11};
                if (k <= 8) st = tab[k];
                else if (!facing && !rng_bits(1)) st = 0x11;
                else {
                    wb(B_STATE, 4);
                    ww(B_P, t);
                    set_wake_delay(0xc);
                    ww(0xe39c, (uint16_t)(rng_random(0x19) + 0x19));
                    if ((int)rng_bits(8) < 0x4b) ww(0xe39c, (uint16_t)-rs(0xe39c));
                    int16_t aa = w16(rng_random(0x78) + 0x28);
                    if (rng_bits(1)) aa = w16(-aa);
                    int16_t vx = 0, vy = 0x3e8;
                    am_rotate(am_norm(w16(OBJ(PLAYER)->yaw + aa)), &vx, &vy);
                    ww(0xe39a, (uint16_t)vx);
                    ww(0xe39e, (uint16_t)vy);
                    return;
                }
            } else if (facing) {
                if (!behind || d > 0x7d0) goto follow;
                unsigned k = rng_bits(4);
                if (k == 0) st = 0xe;
                else if (k == 1) st = 0xd;
                else if (k == 2) st = 0x11;
                else goto follow;
            } else {
                if (!behind || d > 0x7d0) goto follow;
                unsigned k = rng_bits(4);
                if (k > 6) goto follow;
                switch (k) {
                case 0: st = d < 0x1f4 ? 0x10 : 0xf; break;
                case 1: {
                    int32_t y = rl(H_Y);
                    st = y >= 0x3e800 ? 0x12 : 0xf;
                    break;
                }
                case 2: st = 0xd; break;
                case 3: st = 0xe; break;
                case 4: st = 0xc; break;
                default: st = 0x11; break;
                }
            }
            wb(B_STATE, (unsigned)st);
            switch (st) {
            case 0xc:
                set_wake_delay(8);
                f6078();
                f6442();
                return;
            case 0xd: case 0xe: case 0x11:
                set_wake_delay(6);
                f6442();
                return;
            default: set_wake_delay(6); return;
            }
        }
    follow:
        wb(B_STATE, 4);
        ww(B_P, t);
        dl = d >= 0x7d0 ? 0xc : 6;
        set_wake_delay(dl);
        if ((0x12c - dif) >> 3 > (int)rng_bits(8)) {
            set_wake_delay(10);
            ww(0xe39a, (uint16_t)(rng_random(0x7d0) + 0x3e8));
            ww(0xe39c, (uint16_t)(rng_random(0x190) + 0x64));
            ww(0xe39e, (uint16_t)(rng_random(0x7d0) + 0x3e8));
        } else {
            uint16_t w = ds16((uint16_t)(CLS() + 0xc + 2 * rb(B_WSEL)));
            uint16_t m = ds8_rt((uint16_t)(w + 0x21)) ? 0x50 : 0x14;
            ww(0xe39a, (uint16_t)(rng_random(m) + 5));
            ww(0xe39c, (uint16_t)(rng_random(m) + 5));
            ww(0xe39e, (uint16_t)(rng_random(m) + 5));
        }
        if (rng_bits(1)) ww(0xe39a, (uint16_t)-rs(0xe39a));
        if ((int)rng_bits(8) < 0x32) ww(0xe39c, (uint16_t)-rs(0xe39c));
        if (rng_bits(1)) ww(0xe39e, (uint16_t)-rs(0xe39e));
    }
}

/* ai_behaviour 51e0: events 0 timeout, 1 arrived, 2 engagement began, 3 ended, 4 hit,
 * 5 destroyed, 6 out of ammunition */
static void ai_behaviour(int ev)
{
    ww(B_WAKE, 0);
    s_delay = 0;
    if (rb(B_STATE) == 7 || rb(B_STATE) == 1) return;
    switch (ev) {
    case 2:
        if (rb(B_FLAGS) & 1) ww(B_SCRPC, 0xffff);
        if (rw(B_SCRPC) != 0xffff) return;
        break;
    case 3:
        if (rw(B_SCRPC) != 0xffff) return;
        break;
    case 4:
        if (rb(B_FLAGS) & 2) ww(B_SCRPC, 0xffff);
        break;
    case 6: {
        if (rw(B_SCRPC) != 0xffff) return;
        if (KIND() > 1) return;
        int32_t p[3];
        hpos(p);
        int a = nearest_airfield(p, false);
        if (a >= 0) {
            ww(B_SCRSEG, (uint16_t)(s_airfield_script0 + a));
            ww(B_SCRPC, 0);
            ww(B_TIMEOUT, 0);
            wb(B_FLAGS, rb(B_FLAGS) & ~3);
            return;
        }
        break;
    }
    case 5:
        ww(B_SCRPC, 0xffff);
        wb(B_STATE, 7);
        ww(B_TIMEOUT, 0xfffe);
        if (KIND() == 1) {
            ww(0xe39c, rw(H_YAW));
            ww(0xe39e, rw(H_PITCH));
        }
        wl(B_P, (int32_t)g_ai_env.clock);
        return;
    default: break;
    }
    /* L523b */
    if (rw(B_SCRPC) == 0xffff) {
        default_behaviour();
        return;
    }
    if (rw(B_TIMEOUT) > sec() && ev != 6) {
        if (ev != 1) return;
        if (rw(B_TIMEOUT) != 0xfffe) return;
    }
    script_run();
}

/* ------------------------------------------------------------------ ai_think 472a */

/* 5e0a: falling wreck */
static void wreck_fall(void)
{
    int32_t p[3];
    if (KIND() == 0) {
        ww(H_PITCH, (uint16_t)am_approach(rs(H_PITCH), 0x8c0, w16((0x50 * (int32_t)(int16_t)s_dt) >> 8)));
        ww(H_ROLL, (uint16_t)am_norm(w16(((0x3c0 * (int32_t)(int16_t)s_dt) >> 8) + rs(H_ROLL))));
        f60fa();
        hpos(p);
        am_move(p, f7352(), rs(H_PITCH), rs(H_YAW));
    } else if (KIND() == 1) {
        ww(H_YAW, (uint16_t)am_norm(w16(((-0x3c0 * (int32_t)(int16_t)s_dt) >> 8) + rs(H_YAW))));
        ww(0xe39e, (uint16_t)am_approach(rs(0xe39e), 0x870, w16((0x1e0 * (int32_t)(int16_t)s_dt) >> 8)));
        f60fa();
        hpos(p);
        am_move(p, f7352(), rs(0xe39e), rs(0xe39c));
    } else return;
    wl(H_X, p[0]), wl(H_Y, p[1]), wl(H_Z, p[2]);
}

static void arrived(void) { wb(B_FLAGS, rb(B_FLAGS) | 4); }
static int32_t brl(uint16_t id, int off) { return (int32_t)((uint32_t)brw(id, off) | (uint32_t)brw(id, off + 2) << 16); }

#ifdef AI_TEST
void (*g_ai_trace)(int obj, int state);
#endif
static void ai_think(void)
{
    int32_t g[3], g2[3];
#ifdef AI_TEST
    if (g_ai_trace) g_ai_trace(rw(B_OBJ), rb(B_STATE));
#endif
    s_dt = (uint16_t)(clk() - rw(B_LAST));
again:
    switch (rb(B_STATE)) {
    case 0: /* idle until the timeout */
        s_delay = rw(B_TIMEOUT) > sec() ? (uint16_t)(rw(B_TIMEOUT) - sec()) : 0;
        break;
    case 1: /* site: turn to the target */
        f6600();
        s_delay = 0xffff;
        break;
    case 2: /* go to the goal */
    case 3: /* the same, slowly */
        f65c6();
        if (rb(B_STATE) == 3) f610a();
        else if (f72fc() > 0xfa0) f60fa();
        else f6102();
        goal_get(g);
        f5ee0(g);
        f65e4();
        if (!(rb(B_FLAGS) & 4) && f5cbc()) arrived();
        break;
    case 4: /* attack / follow an object at an offset (e39a/c/e) */
    case 5: {
        f65c6();
        if (rb(B_STATE) == 4) {
            uint16_t d = f7240(rw(B_P), true);
            if (d >= 0x5dc) f60fa();
            else if (d < 0x1f4) f610a();
            else f611a();
        } else f610a();
        uint16_t t = rw(B_P);
        g[0] = add32(ox(t), shl8(rs(0xe39a)));
        g[1] = add32(oy(t), shl8(rs(0xe39c)));
        g[2] = add32(oz(t), shl8(rs(0xe39e)));
        f5ee0(g);
        f65e4();
        if (!(rb(B_FLAGS) & 4) && f7240(t, false) < 0x7d0) arrived();
        break;
    }
    case 6: /* patrol between two points */
        f65c6();
        f6102();
        goal_get(g);
        f5ee0(g);
        if (f5cbc()) {
            goal_get(g);
            alt_get(g2);
            set_goal(g2);
            set_alt(g);
        }
        f65e4();
        break;
    case 7: { /* falling wreck */
        f65c6();
        wreck_fall();
        f65e4();
        int32_t c = (int32_t)g_ai_env.clock;
        if (!(rl(B_P) > c)) {
            int32_t p[3];
            hpos(p);
            ai_ext_smoke(p, 1);
            wl(B_P, add32(c, 0x80));
        }
        int32_t gr = (int32_t)ds16((uint16_t)(rw(H_DESC) + 0x28));
        if (rl(H_Y) <= gr) {
            ww(H_FLAGS, rw(H_FLAGS) & ~1);
            if (g_ai_env.detail >= 1) ai_ext_crater(rl(H_X), rl(H_Z));
            int32_t p[3] = {rl(H_X), 0, rl(H_Z)};
            ai_ext_explosion(p, 1, 1, rw(B_OBJ));
            if (f7474()) ai_ext_sfx(9);
        }
        s_delay = 2;
        break;
    }
    case 8: /* climb to the cruise altitude */
        f65c6();
        f626e(0x118, 0xf0);
        f62c4(0xc8, 0);
        f6102();
        f6256();
        f65e4();
        if (rs(0xe36c) >= 5 && shl8(rs(P_ALT)) <= rl(H_Y)) arrived();
        s_delay = 2;
        break;
    case 9: { /* face the camera; wait for the player to land and stop nearby */
        int32_t d = f7438(g_ai_env.cam_z, g_ai_env.cam_x);
        if (d < 0x3e800) ww(H_YAW, (uint16_t)am_bearing(rl(H_X), rl(H_Z), g_ai_env.cam_x, g_ai_env.cam_z));
        robj *pl = OBJ(PLAYER);
        s_delay = 2;
        if (!pl) break;
        int32_t v = sub32(pl->y, ds16((uint16_t)(pl->desc + 0x28)));
        if ((v >> 16) != 0 || (uint16_t)v > 0x1900) break;
        d = f7438(pl->z, pl->x);
        if (!(d < 0x3c00)) break;
        if (brl(PLAYER, 0x1a) < 0x1400) arrived();
        break;
    }
    case 0xa: /* take off */
        if (KIND() == 1) {
            wl(B_SPEED, 0x500);
            f6588();
            wl(H_Y, add32(rl(H_Y), ((int32_t)0x1400 * (int16_t)s_dt) >> 8));
        } else if (rw(B_P) == 0xffff) {
            f65c6();
            f6102();
            if (shl8(rs(P_VSLOW)) <= rl(B_SPEED) && rl(0xe39e) <= rl(H_Z)) f626e(0x78, 0xf0);
            f6256();
            f65e4();
        } else if (rw(B_P) > sec()) { /* taxi: a quarter circle onto the runway */
            int16_t t = w16(clk() - (uint16_t)((uint16_t)(rw(B_P) - 10) << 8));
            int16_t a = w16((int32_t)t * 0x2d0 / 0xa00);
            wl(B_SPEED, 0x500);
            f6588();
            int16_t vx = 0, vy = (int16_t)0xf6a0;
            am_rotate(am_norm(w16(-a)), &vx, &vy);
            wl(H_X, add32((int32_t)((uint32_t)(int32_t)vx << 4), rl(0xe39a)));
            wl(H_Z, add32((int32_t)((uint32_t)(int32_t)vy << 4), rl(0xe39e)));
            ww(H_YAW, (uint16_t)w16(0x2d0 - a));
            s_delay = 2;
            break;
        } else { /* line up: the take-off run starts 150 units west, 1000 units long */
            ww(B_P, 0xffff);
            wl(H_X, sub32(rl(0xe39a), 0x9600));
            wl(H_Z, rl(0xe39e));
            ww(H_YAW, 0);
            wl(0xe39e, add32(rl(0xe39e), 0x3e800));
            s_delay = 2;
            break;
        }
        if (rl(H_Y) >= 0xfa00) arrived();
        s_delay = 2;
        break;
    case 0xb: { /* land at x = e398, touchdown z = e39c */
        int32_t gr = (int32_t)ds16((uint16_t)(rw(H_DESC) + 0x28));
        int16_t pt;
        bool air;
        f65c6();
        if (rl(0xe39c) > rl(H_Z)) {
            if (rs(P_VCRUISE) > 0x96) f6192(0x96);
            else f6102();
            pt = rl(H_Y) > 0xc800 ? 0xaf0 : 0;
            air = true;
        } else if (gr < rl(H_Y)) {
            pt = 0xaf0;
            f610a();
            air = true;
        } else {
            pt = 0;
            f6112();
            air = false;
        }
        f626e(0x118, pt);
        ww(H_YAW, (uint16_t)am_approach(rs(H_YAW), 0, f733c()));
        f62c4(0xc8, 0);
        f6256();
        if (gr > rl(H_Y)) {
            wl(H_Y, gr);
            if (air && f7474()) ai_ext_sfx(KIND() == 0 ? 1 : 0);
        }
        int32_t gx = rl(B_P), x = rl(H_X);
        int32_t step = shl8(((int32_t)0x32 * (int16_t)s_dt) >> 8);
        if (gx > x) {
            x = add32(x, step);
            if (!(gx >= x)) x = gx;
        } else if (!(gx >= x)) {
            x = sub32(x, step);
            if (!(gx <= x)) x = gx;
        }
        wl(H_X, x);
        f65e4();
        if (rl(B_SPEED) == 0) arrived();
        s_delay = 2;
        break;
    }
    case 0xc: /* weave */
        f65c6();
        f6102();
        f608e();
        f65e4();
        s_delay = 2;
        break;
    case 0xd: /* break right / left, pitch to the 6442 choice */
    case 0xe: {
        f65c6();
        f6102();
        int16_t t = (int16_t)(f733c() / 2);
        ww(H_YAW, (uint16_t)am_norm(w16(rb(B_STATE) == 0xd ? rs(H_YAW) + t : rs(H_YAW) - t)));
        f626e(0x118, f63b4(rs(B_P)));
        f62c4(0xc8, rb(B_STATE) == 0xd ? 0x960 : 0x1e0);
        f6256();
        f65e4();
        s_delay = 2;
        break;
    }
    case 0xf: /* climb (0x10 slowly) */
    case 0x10:
        if (rb(B_STATE) == 0xf) f6102();
        else f610a();
        f65c6();
        f626e(0x118, 0xf0);
        f62c4(0xc8, 0);
        f6256();
        f65e4();
        s_delay = 2;
        break;
    case 0x11: /* pitch to the 6442 choice */
    case 0x12: /* dive */
        f6102();
        f65c6();
        f626e(0x118, f63b4(rb(B_STATE) == 0x11 ? rs(B_P) : 0xa50));
        f62c4(0xc8, 0);
        f6256();
        f65e4();
        s_delay = 2;
        break;
    case 0x13: /* hard turn right / left */
    case 0x14:
        f65c6();
        f6102();
        ww(H_YAW, (uint16_t)am_norm(w16(rb(B_STATE) == 0x13 ? rs(H_YAW) + f733c() : rs(H_YAW) - f733c())));
        f626e(0x118, 0xf0);
        f62c4(0x168, rb(B_STATE) == 0x13 ? 0x960 : 0x1e0);
        f6256();
        f65e4();
        s_delay = 2;
        break;
    case 0x15: { /* ride with a leader brain at an offset */
        uint16_t l = rw(B_P);
        robj *lo = OBJ(l);
        if (!lo || !BR(l) || !(ofl(l) & 1) || !(STATE_FLAGS(brb(l, 0xc)) & 4)) {
            ww(B_SCRPC, 0xffff);
            ai_behaviour(0);
            goto again;
        }
        wl(H_X, add32(lo->x, shl8(rs(0xe39a))));
        wl(H_Y, add32(lo->y, shl8(rs(0xe39c))));
        wl(H_Z, add32(lo->z, shl8(rs(0xe39e))));
        ww(H_YAW, (uint16_t)lo->yaw), ww(H_PITCH, (uint16_t)lo->pitch), ww(H_ROLL, (uint16_t)lo->roll);
        wl(B_SPEED, brl(l, 0x1a));
        f6588();
        s_delay = 2;
        uint16_t d = (uint16_t)(brw(l, 0xa) - sec());
        if (d < 2) s_delay = d;
        break;
    }
    case 0x16: /* burning: smoke every 2 s, turn to the east */
        if (!(rw(B_P) > sec())) {
            int32_t p[3];
            hpos(p);
            ai_ext_smoke(p, 2);
            ww(B_P, (uint16_t)(sec() + 2));
        }
        f6102();
        f65c6();
        ww(H_YAW, (uint16_t)am_approach(rs(H_YAW), 0x2d0, f733c()));
        f626e(0x118, f63b4(0));
        f62c4(0xc8, 0);
        f6256();
        f65e4();
        s_delay = 2;
        break;
    default: break;
    }
    /* epilogue 5020 */
    if (rs(0xe36c) < 0) ww(0xe36c, 0), ww(H_Y, 0);
    uint8_t e0 = rb(B_ENGAGE), w0 = rb(B_WSEL);
    if (STATE_FLAGS(rb(B_STATE)) & 1) ai_engage();
    int ev = -1;
    if (rb(B_WSEL) == 0xff && w0 != 0xff) ev = 6;
    else if (!e0 && rb(B_ENGAGE)) ev = 2;
    else if (e0 && !rb(B_ENGAGE)) ev = 3;
    else if (!(rw(B_TIMEOUT) > sec())) ev = 0;
    else if ((rb(B_FLAGS) & 4) && rw(B_TIMEOUT) == 0xfffe) ev = 1;
#ifdef AI_TEST
    if (g_ai_trace && ev >= 0) g_ai_trace(rw(B_OBJ), 0x100 | ev);
#endif
    if (ev >= 0) ai_behaviour(ev);
    ww(B_LAST, clk());
    uint16_t f = rw(H_FLAGS);
    if ((f & 8) || (rb(B_FLAGS) & 8) || (KIND() <= 1 && (f & 0x4000)) || rw(B_OBJ) == g_ai_env.target_prev)
        ww(B_WAKE, sec());
    else {
        uint16_t w = (uint16_t)(sec() + s_delay); /* the carry is lost: 0xffff wakes a second early */
        ww(B_WAKE, w > 0x7ff0 ? 0x7ff0 : w);
    }
#ifdef AI_TEST
    if (g_ai_trace) g_ai_trace(rw(B_OBJ), 0x10000 | rw(B_WAKE));
    if (g_ai_trace) g_ai_trace(rw(B_OBJ), 0x20000 | rw(H_YAW));
    if (g_ai_trace) g_ai_trace(rw(B_OBJ), 0x30000 | rw(P_TURN));
    if (g_ai_trace) g_ai_trace(rw(B_OBJ), 0x40000 | s_dt);
#endif
}

/* ------------------------------------------------------------------ scheduler 4634 */

void ai_scheduler_tick(void)
{
    if (!s_br) return;
    uint16_t pending = 0;
    while (s_list && WAKE(s_list) <= sec()) {
        uint16_t head = s_list;
        if (brb(head, 0xc) == 0x15) { /* a rider: its leader thinks first */
            uint16_t prev = head, si = NEXT(head), lead = brw(head, 0x20);
            bool moved = false;
            while (si) {
                if (lead == si) {
                    brsw(prev, 6, NEXT(si));
                    brsw(si, 6, s_list);
                    s_list = si;
                    brsw(si, 0xa, 0);
                    moved = true;
                    break;
                }
                prev = si;
                si = NEXT(si);
            }
            if (moved) continue;
        }
        uint16_t si = s_list;
        s_list = NEXT(si);
        ai_load_state(si);
        if ((rw(H_FLAGS) & 0x801) != 0x801) {
            obj_deactivate(si);
            continue;
        }
        if (cls8(0x16) & 4) {
            if (s_e35f || !(cls8(0x16) & 2)) ai_think();
            ai_store_state(si);
            pending = sched_insert(pending, si);
        }
    }
    sched_commit(pending);
}

/* ai_kill_object 516c */
void ai_kill_object(uint16_t id, int event, int delay)
{
    if (!BR(id)) return;
    ai_load_state(id);
    ai_behaviour(event);
    ai_store_state(id);
    if (ofl(id) & 1) {
        brsw(id, 0xa, (uint16_t)(delay + sec()));
        if (s_sorted) sched_requeue(id);
    } else obj_deactivate(id);
}

/* ai_wake_object 454a */
void ai_wake_object(uint16_t id)
{
    if (!BR(id) || !(OBJ(id)->flags & 0x800)) return;
    if (!(ds8((uint16_t)(brw(id, 0) + 0x16)) & 4)) return;
    brsw(id, 0xa, 0);
    brsw(id, 8, clk());
    uint16_t si = s_list, cx = 0;
    while (si) {
        if (si == id) {
            if (cx) {
                brsw(cx, 6, NEXT(si));
                brsw(si, 6, s_list);
                s_list = si;
            }
            return;
        }
        cx = si;
        si = NEXT(si);
    }
}

/* ------------------------------------------------------------------ detection a13f / a2fe, intercept a360 */

static void recall_to_last(bool enemy_only, bool clamp)
{
    for (int k = 0; k < s_nglist; k++) {
        uint16_t id = s_glist[k];
        if ((ofl(id) & 0x801) != 0x801 || !BR(id)) continue;
        if (brb(id, 0xc) != 4) continue;
        if (enemy_only && !(ds8((uint16_t)(brw(id, 0) + 0x16)) & 2)) continue;
        if (brw(id, 0x20) != PLAYER) continue;
        ai_load_state(id);
        wb(B_STATE, 2);
        set_wake_delay(0xfffe);
        int32_t p[3] = {s_last[0], s_last[1], s_last[2]};
        if (clamp) clamp_bounds(p);
        set_goal(p);
        ai_store_state(id);
    }
}

void ai_detection_update(void)
{
    if (!s_br || sec() < s_next_det) return;
    s_next_det = (uint16_t)(sec() + 2);
    if (in_bounds(PLAYER)) g_ai_player_detected = true;
    else if (g_ai_player_detected) {
        g_ai_player_detected = false;
        recall_to_last(true, true);
    }
    for (int i = 0; i < 4; i++) {
        if (ai_ext_threat_illuminated(i) || ai_ext_threat_locks(i) > 0) {
            s_alert = s_tracked = true;
            opos(PLAYER, s_last);
            clamp_bounds(s_last);
            if (s_alertness < 0xff) s_alertness++;
            return;
        }
    }
    if (s_tracked) {
        s_tracked = false;
        recall_to_last(false, false);
    }
}

void ai_enemy_attacked(const int32_t pos[3]) /* FUN_1068_a2fe */
{
    s_alertness = (uint8_t)(s_alertness + 0x14 > 0xff ? 0xff : s_alertness + 0x14);
    if (s_tracked) return;
    if (ds8((uint16_t)(0x1dd8 + diff())) > rng_bits(8)) {
        s_alert = s_tracked = true;
        memcpy(s_last, pos, sizeof s_last);
        clamp_bounds(s_last);
    }
}

/* random_object_class 917b: the class of an intercept spawn (far table 2b78:0133) */
static uint16_t random_class(void)
{
    int r = (int)rng_random(100);
    int acc = 0;
    uint32_t e = exe_lin(0x3b78, 0x133);
    for (int guard = 0; guard < 64; guard++, e += 4) {
        acc += exe_u8(e + (unsigned)(diff() >> 1));
        if (acc > r) break;
    }
    unsigned t = exe_u8(e + 3);
    uint32_t a = exe_lin(0x3b78, 2) + 3u * t;
    return exe_u8(a) == 0 ? exe_u16(a + 1) : 0;
}

static void brain_init(uint16_t id, uint16_t cls, unsigned r12);

void ai_intercept_dispatch(void)
{
    if (!s_br || sec() < s_next_icpt) return;
    s_next_icpt = (uint16_t)(ds8((uint16_t)(0x1dde + diff())) + sec());
    if (!s_alert) return;
    unsigned n = 0;
    for (int k = 0; k < s_nglist; k++) {
        uint16_t id = s_glist[k];
        if ((ofl(id) & 0x801) != 0x801 || !BR(id)) continue;
        if (brw(id, 0x14) == PLAYER || (brb(id, 0xc) == 4 && brw(id, 0x20) == PLAYER)) n++;
    }
    if (ds8((uint16_t)(0x1de4 + 5 * g_mis.year + diff())) <= n) return;
    int32_t ref[3];
    if (s_tracked) opos(PLAYER, ref);
    else memcpy(ref, s_last, sizeof ref);
    uint16_t cap = 0;
    int32_t capd = 0;
    for (int k = 0; k < s_nglist; k++) {
        uint16_t id = s_glist[k];
        if ((ofl(id) & 0x803) != 0x801 || !BR(id)) continue;
        uint16_t c = brw(id, 0);
        uint8_t f = ds8((uint16_t)(c + 0x16));
        if (!(f & 4) || !(f & 2) || ds8((uint16_t)(c + 0x12)) > 1) continue;
        if (!(brb(id, 5) & 0x20) && brw(id, 0x18) != 0xffff) continue;
        if (brb(id, 0xc) != 6) continue;
        int32_t d = am_dist_xz(ref[0], ref[2], ox(id), oz(id));
        if (!cap || d < capd) cap = id, capd = d;
    }
    int ab = nearest_airfield(ref, true);
    if (!cap && ab < 0) return;
    bool spawn = false;
    if (ab >= 0) {
        if (cap) {
            const int32_t *a = g_mis.airfield[ab].pos;
            spawn = add32(am_dist_xz(ref[0], ref[2], a[0], a[2]), 0x271000) < capd;
        } else spawn = true;
    }
    if (spawn) {
        uint16_t fr = 0;
        for (int k = 0; k < s_nglist && !fr; k++) {
            uint16_t id = s_glist[k];
            uint16_t f = ofl(id);
            if ((f & 3) || !(f & 0x800) || !BR(id)) continue;
            if (!(ds8((uint16_t)(brw(id, 0) + 0x16)) & 4) || id == PLAYER) continue;
            fr = id;
        }
        if (fr) {
            uint16_t c = random_class();
            sched_remove(fr);
            robj *o = OBJ(fr);
            uint16_t desc = ds16(c);
            const int32_t *a = g_mis.airfield[ab].pos;
            o->desc = desc;
            o->flags = (uint16_t)(ds16((uint16_t)(c + 2)) | 0x801 | (o->flags & OBJ_QUEUED));
            o->x = add32(a[0], 0x9600);
            o->y = add32(a[1], ds16((uint16_t)(desc + 0x28)));
            o->z = a[2];
            o->yaw = 0x2d0, o->pitch = o->roll = 0;
            mis_obj *mo = mission_obj(fr);
            if (mo) mo->cls = c, mo->desc = desc;
            brain_init(fr, c, rng_bits(4));
            if (g_ai_on_store) g_ai_on_store(fr);
            ai_kill_object(fr, 0, 0);
            if (g_ai_env.target == fr) g_ai_target_cleared = true;
            if (g_ai_env.target_prev == fr) g_ai_target_prev_cleared = true;
            return;
        }
        if (!cap) return;
    }
    ai_load_state(cap);
    if (s_tracked && g_ai_player_detected) {
        wb(B_STATE, 4);
        set_wake_delay(0xfffe);
        ww(B_P, PLAYER);
        ww(0xe39a, 0), ww(0xe39c, 0), ww(0xe39e, 0);
    } else {
        wb(B_STATE, 2);
        set_wake_delay(0xfffe);
        set_goal(s_last);
        int32_t p[3] = {s_last[0], 0x56400, s_last[2]};
        set_goal(p);
    }
    ai_store_state(cap);
    brsw(cap, 0xa, 0);
    sched_requeue(cap);
}

/* ------------------------------------------------------------------ the player's wreck 9862 / 98e1 */

void ai_set_player_speed(int32_t speed)
{
    if (!BR(PLAYER) || brb(PLAYER, 0xc) == 7) return;
    brsw(PLAYER, 0x1a, (uint16_t)(uint32_t)speed);
    brsw(PLAYER, 0x1c, (uint16_t)((uint32_t)speed >> 16));
}

void ai_player_crash_begin(bool smoke, int32_t speed)
{
    if (!BR(PLAYER)) return;
    brsw(PLAYER, 0x1a, (uint16_t)(uint32_t)speed);
    brsw(PLAYER, 0x1c, (uint16_t)((uint32_t)speed >> 16));
    ai_load_state(PLAYER);
    wb(B_STATE, 7);
    ww(0xe39c, rw(H_YAW));
    ww(0xe39e, rw(H_PITCH));
    wl(B_P, smoke ? (int32_t)g_ai_env.clock : 0x7ff000);
    if (rl(B_SPEED) < 0) {
        wl(B_SPEED, (int32_t)(0u - (uint32_t)rl(B_SPEED)));
        ww(0xe39c, (uint16_t)am_norm(w16(rs(0xe39c) + 0x5a0)));
    }
    ai_store_state(PLAYER);
}

void ai_player_wreck_update(void)
{
    if (!BR(PLAYER)) return;
    ai_load_state(PLAYER);
    ww(B_LAST, (uint16_t)(clk() - (uint16_t)g_ai_env.frame_dt));
    ai_think();
    ai_store_state(PLAYER);
}

/* ------------------------------------------------------------------ setup */

/* maybe_ai_init_brain 4336 (plus the template's class word); r12: its rand_bits(4) */
static void brain_init(uint16_t id, uint16_t cls, unsigned r12)
{
    uint8_t *b = s_br[id];
    memset(b, 0, AI_BRAIN_SIZE);
    s_hasbr[id] = true;
    b[0] = (uint8_t)cls, b[1] = (uint8_t)(cls >> 8);
    b[2] = (uint8_t)id, b[3] = (uint8_t)(id >> 8);
    b[4] = ds8((uint16_t)(cls + 0xb));
    if (!(ds8((uint16_t)(cls + 0x16)) & 4)) return;
    brsw(id, 0x12, r12);
    b[5] = 0x10;
    b[0x11] = ds8((uint16_t)(cls + 0x10));
    brsw(id, 0x16, 0);
    brsw(id, 0x18, 0xffff);
    brsw(id, 0xe, 0xffff);
}

static uint8_t det_f(int8_t v) { return (uint8_t)(((int32_t)v * 128 + 0x3200) / 100); }

static robj *s_pool;
static int s_npool;
static uint16_t *s_pool_id;

static void bind_world(robj **objects, const rworld *w)
{
    s_obj = objects;
    free(s_pool_id);
    s_pool_id = NULL;
    s_pool = w ? w->pool : NULL;
    s_npool = w ? w->npool : 0;
    if (s_npool) {
        s_pool_id = calloc((size_t)s_npool, sizeof *s_pool_id);
        for (int id = 1; id <= s_nobj; id++)
            if (s_obj[id] && s_obj[id] >= s_pool && s_obj[id] < s_pool + s_npool)
                s_pool_id[s_obj[id] - s_pool] = (uint16_t)id;
    }
    /* obstacle lists from the world's grid cells (2e1c) */
    if (w && w->gw > 0) {
        int nc = w->gw * w->gh;
        am_obstacle **cells = calloc((size_t)nc, sizeof *cells);
        int *ncell = calloc((size_t)nc, sizeof *ncell);
        for (int c = 0; c < nc; c++) {
            for (robj *o = w->cell[c]; o; o = o->next) ncell[c]++;
            cells[c] = calloc((size_t)(ncell[c] ? ncell[c] : 1), sizeof **cells);
            int k = 0;
            for (robj *o = w->cell[c]; o; o = o->next)
                cells[c][k++] = (am_obstacle){o->desc, o->x, o->y, o->z};
        }
        am_obstacles_build(w->gw, w->gh, (const am_obstacle *const *)cells, ncell);
        for (int c = 0; c < nc; c++) free(cells[c]);
        free(cells);
        free(ncell);
    }
}

void ai_rebind(robj **objects, const rworld *w) { bind_world(objects, w); }

void ai_wake_robj(const robj *o)
{
    if (!s_pool_id || o < s_pool || o >= s_pool + s_npool) return;
    uint16_t id = s_pool_id[o - s_pool];
    if (id) ai_wake_object(id);
}

void ai_free(void)
{
    for (int i = 0; i < s_nscript; i++) free(s_script[i]);
    free(s_script);
    free(s_script_len);
    free(s_br);
    free(s_hasbr);
    free(s_glist);
    free(s_pool_id);
    s_script = NULL, s_script_len = NULL, s_nscript = 0;
    s_br = NULL, s_hasbr = NULL, s_glist = NULL, s_pool_id = NULL;
    s_nglist = 0, s_nobj = 0, s_list = 0;
    am_obstacles_free();
}

static int add_script(const uint8_t *src, int len)
{
    s_script = realloc(s_script, sizeof *s_script * (size_t)(s_nscript + 1));
    s_script_len = realloc(s_script_len, sizeof *s_script_len * (size_t)(s_nscript + 1));
    s_script[s_nscript] = malloc((size_t)(len ? len : 1));
    memcpy(s_script[s_nscript], src, (size_t)len);
    s_script_len[s_nscript] = len;
    return ++s_nscript;
}

static void put24le(uint8_t *p, int32_t v) /* FUN_1068_79ff: bits 8..31 */
{
    p[0] = (uint8_t)((uint32_t)v >> 8), p[1] = (uint8_t)((uint32_t)v >> 16), p[2] = (uint8_t)((uint32_t)v >> 24);
}

/* the airfield landing scripts (airfield_add 7a54: a far block of 0x23 bytes per airfield) */
static void build_airfield_scripts(void)
{
    s_airfield_script0 = s_nscript + 1;
    for (int i = 0; i < MIS_AIRFIELDS; i++) {
        uint8_t sc[0x23];
        const int32_t *p = i < g_mis.nairfields ? g_mis.airfield[i].pos : (const int32_t[3]){0, 0, 0};
        int n = 0;
        sc[n++] = 0xfe, sc[n++] = 0xff, sc[n++] = 2;
        put24le(sc + n, p[0]), n += 3;
        put24le(sc + n, 0x3e800), n += 3;
        put24le(sc + n, sub32(p[2], 0x271000)), n += 3;
        sc[n++] = 0xfe, sc[n++] = 0xff, sc[n++] = 0xb;
        put24le(sc + n, p[0]), n += 3;
        put24le(sc + n, sub32(p[2], 0x3e800)), n += 3;
        sc[n++] = 0x1e, sc[n++] = 0, sc[n++] = 0;
        sc[n++] = 0xfe, sc[n++] = 0xff, sc[n++] = 0xfe;
        sc[n++] = 0xfe, sc[n++] = 0xff, sc[n++] = 0xff;
        add_script(sc, n);
    }
}

bool ai_init(robj **objects, int nobj, const rworld *w)
{
    ai_free();
    s_nobj = nobj;
    s_br = calloc((size_t)nobj + 1, sizeof *s_br);
    s_hasbr = calloc((size_t)nobj + 1, sizeof *s_hasbr);
    bind_world(objects, w);
    memset(W, 0, sizeof W);
    g_ai_player_detected = false;
    g_ai_target_cleared = g_ai_target_prev_cleared = false;
    s_alert = s_tracked = false;
    s_next_det = s_next_icpt = 0;
    memset(s_last, 0, sizeof s_last);
    s_alertness = ds8((uint16_t)(0x1e12 + diff()));
    s_e35f = g_mis.flag_e35f;
    /* maybe_init_mission_stats ad42: seeker factors from 2bb2:002d / :0000 by year and weather */
    {
        unsigned k = 15u * (unsigned)g_mis.year + 3u * (unsigned)g_ai_env.weather;
        uint32_t a = exe_lin(0x3bb2, (uint16_t)(k + 0x2d)), b = exe_lin(0x3bb2, (uint16_t)k);
        for (int i = 0; i < 3; i++) s_det_player[i] = det_f((int8_t)exe_u8(a + (unsigned)i));
        for (int i = 0; i < 3; i++) s_det_other[i] = det_f((int8_t)exe_u8(b + (unsigned)i));
    }
    /* the global list (DS:00ee): descriptor_add_instance pushes to the front */
    s_glist = calloc((size_t)nobj + 1, sizeof *s_glist);
    s_nglist = 0;
    for (int id = nobj; id >= 3; id--) {
        mis_obj *mo = mission_obj((uint16_t)id);
        if (mo && mo->global && objects[id]) s_glist[s_nglist++] = (uint16_t)id;
    }
    if (nobj >= 2 && objects[2]) s_glist[s_nglist++] = 2;
    if (nobj >= 1 && objects[1]) s_glist[s_nglist++] = 1;
    build_airfield_scripts();
    /* object flags as world_create_object leaves them: class +2 | 0x801, 0x10 only for kind 5,
     * descriptor +0x2a; non-brain objects placed with no angles get 2 (world_add_object_auto) */
    for (int id = 3; id <= nobj; id++) {
        mis_obj *mo = mission_obj((uint16_t)id);
        robj *o = objects[id];
        if (!mo || !o || !mo->cls) continue;
        uint16_t f = (uint16_t)(ds16((uint16_t)(mo->cls + 2)) | 0x801);
        if (ds8((uint16_t)(mo->cls + 0x12)) != 5) f &= ~0x10;
        f |= ds16((uint16_t)(o->desc + 0x2a));
        if (!mo->brain && !o->yaw && !o->pitch && !o->roll) f |= 2;
        o->flags = (uint16_t)(f | (o->flags & OBJ_QUEUED));
    }
    /* the player's brain (mission_load_world: class DS:1d06 copied to DS:e44b) */
    uint16_t saved_clock_sec = g_ai_env.clock_sec;
    uint32_t saved_clock = g_ai_env.clock;
    g_ai_env.clock = 0, g_ai_env.clock_sec = 0;
    if (nobj >= 1 && objects[1]) {
        brain_init(PLAYER, 0x1d06, 0);
        objects[1]->flags |= 0x800;
    }
    /* load_scenario_file / populate_object: create, schedule (unsorted), first ai_behaviour */
    s_sorted = false;
    s_list = 0;
    for (int id = 3; id <= nobj; id++) {
        mis_obj *mo = mission_obj((uint16_t)id);
        if (!mo || !mo->brain || !objects[id]) continue;
        brain_init((uint16_t)id, mo->cls, mo->brain_r12);
        bool small = mo->type == 0xff && ds8((uint16_t)(mo->cls + 0x12)) >= 4;
        if (small) s_br[id][5] |= 0x20;
        brsw((uint16_t)id, 0xa, mo->wake);
        s_list = sched_insert(s_list, (uint16_t)id);
        if (mo->script && mo->script_len) {
            brsw((uint16_t)id, 0x16, (uint16_t)add_script(mo->script, mo->script_len));
            brsw((uint16_t)id, 0x18, 0);
            brsw((uint16_t)id, 0xe, 0);
        }
        ai_kill_object((uint16_t)id, 0, 0);
        if (mo->brain_flags & 1) s_br[id][5] |= 1;
        if (mo->brain_flags & 2) s_br[id][5] |= 2;
    }
    s_sorted = true;
    sched_resort();
    g_ai_env.clock = saved_clock, g_ai_env.clock_sec = saved_clock_sec;
    return true;
}

void ai_debug_dump(FILE *f, uint32_t frame)
{
    for (int id = 1; id <= s_nobj; id++) {
        if (!BR(id) || !s_obj[id]) continue;
        const uint8_t *b = BR(id);
        const robj *o = s_obj[id];
        uint16_t c = brw((uint16_t)id, 0);
        fprintf(f, "ai: f %u obj %d cls %04x kind %d st %02x eng %d flags %04x pos %d,%d,%d yaw %d spd %d tgt %d wake %d\n",
                frame, id, c, ds8((uint16_t)(c + 0x12)), b[0xc], b[0xd], o->flags, o->x >> 8, o->y >> 8, o->z >> 8,
                o->yaw, (int)brl((uint16_t)id, 0x1a) >> 8, brw((uint16_t)id, 0x14), brw((uint16_t)id, 0xa));
    }
}

#ifdef AI_TEST
uint8_t *ai_test_ds(void) { return W; }
void ai_test_load(uint16_t id) { ai_load_state(id); }
void ai_test_store(uint16_t id) { ai_store_state(id); }
void ai_test_think(void) { ai_think(); }
void ai_test_behaviour(int ev) { ai_behaviour(ev); }
uint16_t ai_test_dt(void) { return s_dt; }
uint16_t ai_test_delay(void) { return s_delay; }
void ai_test_set_wake_list(uint16_t head) { s_list = head; }
void ai_test_setup(robj **objects, int nobj)
{
    ai_free();
    s_nobj = nobj;
    s_br = calloc((size_t)nobj + 1, sizeof *s_br);
    s_hasbr = calloc((size_t)nobj + 1, sizeof *s_hasbr);
    s_glist = calloc((size_t)nobj + 1, sizeof *s_glist);
    s_nglist = 0;
    for (int id = nobj; id >= 1; id--) s_glist[s_nglist++] = (uint16_t)id;
    s_obj = objects;
    s_sorted = true;
    s_list = 0;
    memset(W, 0, sizeof W);
}
void ai_test_set_brain(uint16_t id, const uint8_t *b)
{
    memcpy(s_br[id], b, AI_BRAIN_SIZE);
    s_hasbr[id] = true;
}
int ai_test_add_script(const uint8_t *b, int len) { return add_script(b, len); }
void ai_test_set_globals(int alertness, const uint8_t det_player[3], const uint8_t det_other[3], bool e35f)
{
    s_alertness = (uint8_t)alertness;
    memcpy(s_det_player, det_player, 3);
    memcpy(s_det_other, det_other, 3);
    s_e35f = e35f;
}
void ai_test_set_detection(bool alert, bool tracked, const int32_t last[3], uint16_t next_det, uint16_t next_icpt)
{
    s_alert = alert, s_tracked = tracked;
    memcpy(s_last, last, sizeof s_last);
    s_next_det = next_det, s_next_icpt = next_icpt;
}
int ai_test_alertness(void) { return s_alertness; }
int ai_test_script_len(int idx) { return idx >= 1 && idx <= s_nscript ? s_script_len[idx - 1] : 0; }
const uint8_t *ai_test_script(int idx) { return idx >= 1 && idx <= s_nscript ? s_script[idx - 1] : NULL; }
int ai_test_airfield_scripts(void)
{
    build_airfield_scripts();
    return s_airfield_script0;
}
#endif
