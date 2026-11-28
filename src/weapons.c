/* Weapons, projectiles, targeting, countermeasures, explosions, smoke, craters and kill scoring
 * (weapons.h). Each function names the original routine it ports; the arithmetic keeps the
 * original's 16/32-bit widths. Weapon definitions are read in place from the EXE's DGROUP (DS
 * offsets, fields below).
 *
 * Weapon definition (DS offset, e.g. 0x1462 30MM GUN, 0x14ba UV-8, 0x12aa AA2, 0x1386 AT6,
 * 0x153e BETAB 250, 0x1176 camera):
 *   +6 seeker (0 radar, 2 IR, 3 none)  +7 seeker strength  +8 decoy resistance  +9 range (raw>>8)
 *   +b aspect shift (0xff = all aspect)  +c loft altitude, +e loft distance (<<8)
 *   +16 projectile model  +18 turn rate  +1a launch speed, +1c max speed, +1e acceleration (<<8)
 *   +20 lifetime (s)  +21 guided  +24 hit radius (<<8; >= 0x32 arms after 2 s)
 *   +26[4] damage by armour class (class +0xa)  +2a flags: 1 explosive, 2 on the RWR, 4 the
 *   projectile carries the seeker, 0x10 no hit roll, 0x80 falls (gravity)
 * Class record: +4 name, +6[4] signature per seeker, +a armour, +b hit points, +12 kind
 *   (0 aircraft, 1 helicopter, 2.. ground), +15 score, +16 flags (2 enemy, 4 AI brain,
 *   0x10 projectiles pass, 0x20 rotated box).
 * Projectile record (DS:b2c4, 0x1b bytes): +0 def +2 object +4 seeker carrier +6 launcher
 *   +8 target +a first target +c speed (s32) +10 vertical speed (s32) +14 arm time +16 expiry
 *   +18 next seeker check (s) +1a flags (1 hit rolled, 2 hit). */
#include "weapons.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "cockpit.h"
#include "collide.h"
#include "damage.h"
#include "exe.h"
#include "fixmath.h"
#include "geom.h"
#include "hud.h"
#include "mission.h"
#include "model.h"
#include "render_int.h"
#include "rng.h"
#include "sound.h"

weapons_ai_hooks g_weapons_ai;

typedef int16_t s16;
typedef uint16_t u16;
typedef int32_t s32;
typedef uint32_t u32;

static u16 ds16(u16 a) { return exe_u16(exe_dsa(a)); }
static s16 dss16(u16 a) { return exe_s16(exe_dsa(a)); }
static uint8_t ds8(u16 a) { return exe_u8(exe_dsa(a)); }
static s32 shl8(s16 v) { return (s32)((u32)(s32)v << 8); }

/* ------------------------------------------------------------------ objects
 * A handle is a renderer pool index + 1 (0 = none), so it survives world_rebuild. */

#define NPROJ 10
#define NEXPL 9
#define NSMOKE 14
#define NEMIT 2
#define NDECOY 2
#define NCRATER 5

static struct {
    game_t *g;
    int npool;
    u16 *id;          /* handle -> mission id */
    uint8_t *hp;      /* mission id -> hit points (brain +4) */
    int nid;
    int proj_h[NPROJ], expl_h[NEXPL], smoke_h[NSMOKE], decoy_h[NDECOY], crater_h[NCRATER];
} W;

static robj *O(int h) { return h > 0 && h <= W.g->world.npool ? &W.g->world.pool[h - 1] : NULL; }
static int H_of(const robj *o) { return o ? (int)(o - W.g->world.pool) + 1 : 0; }
static int H_id(u16 id) { return id > 0 && id < W.g->nobjmap ? H_of(W.g->objmap[id]) : 0; }
static u16 ID(int h) { return h > 0 && h <= W.npool ? W.id[h - 1] : 0; }
static int H_player(void) { return H_of(W.g->player); }

/* object +2: mission objects keep their runtime flags in collide.c; the active bit is the
 * renderer's */
static u16 F(int h)
{
    robj *o = O(h);
    if (!o) return 0;
    u16 id = ID(h);
    if (!id) return o->flags;
    u16 f = (u16)((collide_flags(id) & ~1u) | (o->flags & OBJ_ACTIVE));
    if (id == 1) f |= 0x800; /* the player is a class object */
    return f;
}
static void F_set(int h, u16 f)
{
    robj *o = O(h);
    if (!o) return;
    u16 id = ID(h);
    o->flags = (u16)((o->flags & ~1u) | (f & 1));
    if (id) collide_set_flags(id, f);
    else o->flags = f;
}
static u16 CLS(int h)
{
    const mis_obj *m = mission_obj(ID(h));
    return m ? m->cls : 0;
}
static void pos_of(int h, s32 p[3])
{
    robj *o = O(h);
    p[0] = o ? o->x : 0, p[1] = o ? o->y : 0, p[2] = o ? o->z : 0;
}

uint8_t weapons_object_hp(uint16_t id) { return id < W.nid && W.hp ? W.hp[id] : 0; }

/* ------------------------------------------------------------------ records */

typedef struct {
    u16 def;
    int obj, src, launcher, target, target0;
    s32 speed, vy;
    u16 arm, expire, next_chk;
    uint8_t fl;
} proj;
static proj P[NPROJ];        /* DS:b2c4, searched from the top like the original */
static u16 s_last_sec;       /* DS:0d8a */
static int s_live;           /* DS:e1e7 */
static int s_player_proj;    /* DS:0124 */

typedef struct {
    int obj;
    s32 t0, t1;
    u16 seq;
    uint8_t big, smoke;
} expl;
static expl E[NEXPL];        /* DS:b3d1 */
static u16 s_expl_seq;       /* DS:0d74 */

typedef struct {
    int obj;
    s16 drift, unused;
    u16 t0, t1;
    uint8_t type;
} puff;
static puff S[NSMOKE];       /* DS:b5e8 */
static int s_npuffs;         /* DS:b5e8 counter */

typedef struct {
    uint8_t on;
    s32 pos[3];
    u16 t0, t1, next;
} emitter;
static emitter M[NEMIT];     /* DS:b5c0 */

typedef struct {
    uint8_t type;
    int obj;
    s32 v[3];
    s32 t0, t1, tdrag;
} decoy;
static decoy D[NDECOY];      /* DS:b532.. */

static s32 C_t0[NCRATER];    /* DS:ba50 (+2 time) */

/* threat counters */
static int16_t s_illum_until[4]; /* DS:b6b6 */
static int16_t s_hit_prob = -1;  /* DS:e6df */
static u16 s_flare_time, s_chaff_time; /* DS:e623 / e629 (+10 s after a release) */

/* seeker effectiveness DS:e650[4] (player) / e655[4] (enemy), maybe_init_mission_stats ad42 */
static uint8_t s_eff_player[4], s_eff_enemy[4];

/* ------------------------------------------------------------------ pool creation */

static int pool_add(game_t *g, u16 desc)
{
    robj *o = rworld_add(&g->world, desc, 0, 0, 0, 0, true);
    if (!o) return 0;
    o->flags = 0x8000; /* descriptor_add_instance 4c3c from a zeroed template: inactive, global */
    return H_of(o);
}

void weapons_world_add(game_t *g)
{
    W.g = g;
    /* projectile_pool_init 22c6, explosion_pool_init 3840, decoy_pool_init 91f2,
     * smoke_pool_init 9968, craters 38bf:031c (template DS:34b6) */
    for (int i = NPROJ - 1; i >= 0; i--) W.proj_h[i] = pool_add(g, 0xa9e4);
    for (int i = NEXPL - 1; i >= 0; i--) W.expl_h[i] = pool_add(g, 0x547a);
    for (int i = NDECOY - 1; i >= 0; i--) W.decoy_h[i] = pool_add(g, 0x5112);
    for (int i = NSMOKE - 1; i >= 0; i--) W.smoke_h[i] = pool_add(g, 0x99fe);
    for (int i = NCRATER - 1; i >= 0; i--) W.crater_h[i] = pool_add(g, ds16(0x34b6));
}

void weapons_world_built(game_t *g)
{
    W.g = g;
    free(W.id);
    W.npool = g->world.npool;
    W.id = calloc((size_t)(W.npool ? W.npool : 1), sizeof *W.id);
    for (int i = 1; i < g->nobjmap; i++) {
        int h = H_of(g->objmap[i]);
        if (g->objmap[i] && h > 0 && h <= W.npool) W.id[h - 1] = (u16)i;
    }
    for (int i = 0; i < NPROJ; i++) P[i].obj = W.proj_h[i];
    for (int i = 0; i < NEXPL; i++) E[i].obj = W.expl_h[i];
    for (int i = 0; i < NSMOKE; i++) S[i].obj = W.smoke_h[i];
    for (int i = 0; i < NDECOY; i++) D[i].obj = W.decoy_h[i];
}

/* maybe_init_mission_stats 1068:ad42: seeker effectiveness DS:e650[4] (player) / e655[4] (enemy)
 * from the far table 3bb2 by year and time of day: ((s8 << 7) + 0x3200) / 100 */
void wpn_seeker_eff(int year, int tod, uint8_t eff_p[4], uint8_t eff_e[4])
{
    uint32_t t = exe_lin(0x3bb2, (u16)(year * 15 + tod * 3));
    for (int k = 0; k < 2; k++) {
        uint32_t a = t + (k ? 0 : 0x2d);
        uint8_t v[3];
        for (int j = 0; j < 3; j++) v[j] = (uint8_t)(s16)((s16)((u16)((s16)(int8_t)exe_u8(a + (u32)j) << 7) + 0x3200) / 100);
        uint8_t *e = k ? eff_e : eff_p;
        e[0] = v[1], e[1] = v[0], e[2] = v[2], e[3] = v[0];
    }
}

void weapons_mission_start(game_t *g)
{
    W.g = g;
    memset(P, 0, sizeof P);
    memset(E, 0, sizeof E);
    memset(S, 0, sizeof S);
    memset(M, 0, sizeof M);
    memset(D, 0, sizeof D);
    memset(C_t0, 0, sizeof C_t0);
    weapons_world_built(g);
    s_npuffs = 0;
    s_live = 0;
    s_player_proj = 0;
    s_hit_prob = -1;
    s_last_sec = 0;
    s_flare_time = s_chaff_time = 0;
    /* hit points: maybe_ai_init_brain 4336 copies class +0xb into brain +4 */
    free(W.hp);
    W.nid = g_mis.nobj + 1;
    W.hp = calloc((size_t)W.nid, 1);
    for (int i = 1; i < W.nid; i++) {
        const mis_obj *m = mission_obj((u16)i);
        if (m && m->cls) W.hp[i] = ds8((u16)(m->cls + 0xb));
    }
    /* threat_counters_clear aff6 */
    memset(g_threat_illum, 0, sizeof g_threat_illum);
    memset(s_illum_until, 0, sizeof s_illum_until);
    memset(g_threat_lock, 0, sizeof g_threat_lock);
    memset(g_threat_missile, 0, sizeof g_threat_missile);
    g_live_projectiles = 0;
    g->target = g->target_prev = 0;
    g->jammer_a = g->jammer_b = 0;
    wpn_seeker_eff(g->year, g->tod, s_eff_player, s_eff_enemy);
    damage_reset(g);
    if (getenv("SU_WPN_LIST")) { /* debug: class objects near the player */
        for (int k = 0; k < MIS_SLOTS; k++) {
            u16 id = g_mis.slot_obj[k];
            const mis_obj *m = mission_obj(id);
            robj *o = id && id < g->nobjmap ? g->objmap[id] : NULL;
            fprintf(stderr, "slot %d id %u cls %04x desc %04x robj %p at %d,%d,%d flags %04x/%04x\n", k, id, m ? m->cls : 0,
                    m ? m->desc : 0, (void *)o, o ? o->x >> 8 : 0, o ? o->y >> 8 : 0, o ? o->z >> 8 : 0, o ? o->flags : 0,
                    collide_flags(id));
        }
        for (int i = 0; i < g_stores.count; i++)
            fprintf(stderr, "station %d def %04x rounds %d kind %d\n", i, g_stores.def[i], g_stores.rounds[i], g_stores.kind[i]);
        for (int i = 2; i < W.nid; i++) {
            const mis_obj *m = mission_obj((u16)i);
            robj *o = g->objmap[i];
            if (!m || !m->cls || !o) continue;
            s32 dx = (o->x - g->player->x) >> 8, dz = (o->z - g->player->z) >> 8;
            if (abs(dx) + abs(dz) > atoi(getenv("SU_WPN_LIST"))) continue;
            fprintf(stderr, "obj %d cls %04x '%s' hp %d flags %04x rel %d,%d,%d\n", i, m->cls,
                    (const char *)&g_exe.img[exe_dsa(ds16((u16)(m->cls + 4)))], W.hp[i], collide_flags((u16)i), dx,
                    (o->y - g->player->y) >> 8, dz);
        }
    }
}

void weapons_mission_end(game_t *g)
{
    (void)g;
    damage_results();
}

/* ------------------------------------------------------------------ threat counters */

static void threat_check_rwr(void) /* FUN_1068_afea: RWR damaged (e7f8) -> all counters off */
{
    if (g_damage[0x18]) {
        memset(g_threat_illum, 0, sizeof g_threat_illum);
        memset(s_illum_until, 0, sizeof s_illum_until);
        memset(g_threat_lock, 0, sizeof g_threat_lock);
        memset(g_threat_missile, 0, sizeof g_threat_missile);
    }
}

static void threat_missile_add(const proj *p) /* FUN_1068_aedc */
{
    if (p->target == H_player()) {
        g_threat_missile[ds8((u16)(p->def + 6)) & 3]++;
        threat_check_rwr();
    }
}

static void threat_missile_gone(const proj *p) /* 1068:aefe */
{
    if (p->target == H_player()) {
        int k = ds8((u16)(p->def + 6)) & 3;
        if (--g_threat_missile[k] < 0) g_threat_missile[k] = 0;
        threat_check_rwr();
    }
}

void weapons_threat_lock(uint16_t def, int delta) /* af2c / af62 */
{
    int k = ds8((u16)(def + 6)) & 3;
    g_threat_lock[k] = (int16_t)(g_threat_lock[k] + delta);
    if (g_threat_lock[k] < 0) g_threat_lock[k] = 0;
    threat_check_rwr();
}

void weapons_threat_illuminate(uint16_t def) /* afad: e64c[def byte 0] = 1 for 3 s */
{
    int k = ds8(def) & 3;
    g_threat_illum[k] = 1;
    s_illum_until[k] = (int16_t)(W.g->clock_sec + 3);
    threat_check_rwr();
}

/* ------------------------------------------------------------------ seeker math */

static int player_is(int h) { return h && h == H_player(); }


/* maybe_weapon_hit_probability 1068:28f2 (pure part; positions raw, cls = the target's class) */
int wpn_hit_prob_core(const s32 lp[3], const s32 tp[3], u16 cls, u16 def, bool launcher_player, int tier, bool jam_a,
                      bool jam_b, const uint8_t eff_p[4], const uint8_t eff_e[4])
{
    s32 dz = (s32)((u32)lp[2] - (u32)tp[2]), dx = (s32)((u32)lp[0] - (u32)tp[0]);
    if (dz < 0) dz = (s32)(0u - (u32)dz);
    if (dx < 0) dx = (s32)(0u - (u32)dx);
    s32 d = (s32)((u32)dz + (u32)dx) >> 8;
    u16 range = ds16((u16)(def + 9));
    if (!((u32)d < range)) return 0;
    int sk = ds8((u16)(def + 6));
    uint8_t sig = ds8((u16)(cls + 6 + sk));
    s16 a = (s16)(((s32)(s16)ds8((u16)(def + 7)) * sig) >> 6);
    u16 rem = (u16)(range - (u16)d);
    u32 l32 = ((u32)(u16)a * rem) << 2;
    s16 p = (s16)(u16)(l32 / range);
    if (launcher_player) p = (s16)(p + 100);
    else p = (s16)(p + ds8((u16)(0xd8c + tier)));
    uint8_t m = launcher_player ? eff_p[sk & 3] : eff_e[sk & 3];
    p = (s16)(((s32)(s16)(m * 2) * p) >> 8);
    if (!launcher_player && ((sk == 0 && jam_a) || (sk == 2 && jam_b))) {
        s16 v = (s16)(p * 3);
        s16 sgn = v < 0 ? -1 : 0;
        p = (s16)((((v ^ sgn) - sgn) >> 2 ^ sgn) - sgn);
        if (p > 0xc0) p = 0xc0;
    }
    return p;
}

static int hit_prob(int tgt, int launcher, u16 def)
{
    if (!O(tgt) || !O(launcher)) return 0;
    s32 lp[3], tp[3];
    pos_of(launcher, lp);
    pos_of(tgt, tp);
    return wpn_hit_prob_core(lp, tp, CLS(tgt), def, player_is(launcher), g_career.difficulty, W.g->jammer_a,
                             W.g->jammer_b, s_eff_player, s_eff_enemy);
}

/* weapon_can_lock 1068:6ab6 (pure part, after the target-active test) */
bool wpn_can_lock_core(bool aspect, const s32 lp[3], const s32 tp[3], u16 cls, u16 def, bool launcher_player,
                       bool target_player, int tier, bool jam_a, bool jam_b, const uint8_t eff_p[4], const uint8_t eff_e[4])
{
    int sk = ds8((u16)(def + 6));
    uint8_t sig = ds8((u16)(cls + 6 + sk));
    s32 dx = (s32)((u32)lp[0] - (u32)tp[0]), dy = (s32)((u32)lp[1] - (u32)tp[1]), dz = (s32)((u32)lp[2] - (u32)tp[2]);
    if (dx < 0) dx = (s32)(0u - (u32)dx);
    if (dy < 0) dy = (s32)(0u - (u32)dy);
    if (dz < 0) dz = (s32)(0u - (u32)dz);
    s32 d = (s32)((u32)dx + (u32)dz) >> 8;
    if (target_player) {
        if (tier >= 3) d = (s32)((u32)(d >> 2) + (u32)(d >> 1));
        if ((sk == 0 && jam_a) || (sk == 2 && jam_b)) d = (s32)((u32)d << 3) / 4;
    }
    u16 range = ds16((u16)(def + 9));
    if (!((u32)d < range)) return false;
    s16 a = (s16)(((s32)(s16)ds8((u16)(def + 7)) * sig) >> 6);
    u32 l32 = ((u32)(u16)a * (u16)(range - (u16)d)) << 2;
    s16 q = (s16)(u16)(l32 / range);
    uint8_t m = launcher_player ? eff_p[sk & 3] : eff_e[sk & 3];
    s16 p = (s16)(((s32)(s16)(m * 2) * q) >> 8);
    if (p < 0x40) return false;
    if (!aspect) return true;
    int s = ds8((u16)(def + 0xb));
    if (s == 0xff) return true;
    return (dx >> s) < dy && (dz >> s) < dy;
}

static bool can_lock(bool aspect, int tgt, int launcher, u16 def)
{
    if (!O(tgt) || !O(launcher) || !(F(tgt) & 1)) return false;
    s32 lp[3], tp[3];
    pos_of(launcher, lp);
    pos_of(tgt, tp);
    return wpn_can_lock_core(aspect, lp, tp, CLS(tgt), def, player_is(launcher), player_is(tgt), g_career.difficulty,
                             W.g->jammer_a, W.g->jammer_b, s_eff_player, s_eff_enemy);
}

bool weapons_can_lock(bool aspect, uint16_t target, uint16_t launcher, uint16_t def)
{
    return can_lock(aspect, H_id(target), H_id(launcher), def);
}

int weapons_hit_probability(uint16_t target, uint16_t launcher, uint16_t def)
{
    return hit_prob(H_id(target), H_id(launcher), def);
}

int weapons_hit_prob(void) { return s_hit_prob; }
uint16_t weapons_flare_until(void) { return s_flare_time; }
uint16_t weapons_chaff_until(void) { return s_chaff_time; }

/* ------------------------------------------------------------------ projectiles */

static void proj_free(proj *p) /* projectile_free 1068:2463 */
{
    if (!p->def) return;
    threat_missile_gone(p);
    p->def = 0;
    robj *o = O(p->obj);
    if (o) o->flags &= ~1u;
    if (s_player_proj == (int)(p - P) + 1) s_player_proj = 0;
}

static bool launch(u16 def, int launcher, s32 speed, const s32 pos[3], int heading, int pitch, int target)
{
    proj *p = NULL;
    for (int i = NPROJ - 1; i >= 0; i--)
        if (!P[i].def) { p = &P[i]; break; }
    if (!p) return false;
    game_t *g = W.g;
    uint8_t fl = ds8((u16)(def + 0x2a));
    p->def = def;
    p->src = (fl & 4) ? p->obj : launcher;
    p->launcher = launcher;
    s32 v0 = shl8(dss16((u16)(def + 0x1a)));
    p->speed = v0 < speed ? speed : v0;
    p->vy = 0;
    p->arm = dss16((u16)(def + 0x24)) >= 0x32 ? (u16)(g->clock_sec + 2) : 0;
    p->expire = (u16)(ds8((u16)(def + 0x20)) + g->clock_sec);
    if (!ds8((u16)(def + 0x21))) target = 0;
    p->target = p->target0 = target;
    p->next_chk = (u16)(g->clock_sec + 1);
    p->fl &= 0xfe;
    threat_missile_add(p);
    if (launcher == H_player()) s_player_proj = (int)(p - P) + 1;
    robj *o = O(p->obj);
    o->desc = ds16((u16)(def + 0x16));
    o->x = pos[0], o->y = pos[1], o->z = pos[2];
    o->yaw = (s16)heading;
    o->pitch = (s16)pitch;
    o->roll = 0;
    o->flags = 1;
    if (fl & 2) { /* missiles (def +0x2a & 2) show on the RWR (1068:2435) */
        o->flags |= 0x2000;
        render_track(&g->world, o); /* tracked_object_add 1ec0:3c1e */
        cockpit_rwr_add(o);         /* rwr_contact_add 1068:bdb1 */
    }
    if (getenv("SU_WPN_TRACE"))
        fprintf(stderr, "wpn: t %u launch def %04x from %u at %d,%d,%d hdg %d pitch %d speed %d target %u\n", g->clock_sec, def,
                ID(launcher), pos[0] >> 8, pos[1] >> 8, pos[2] >> 8, heading, pitch, p->speed, ID(target));
    return true;
}

bool weapons_launch(uint16_t def, uint16_t launcher, int32_t speed, const int32_t pos[3], int heading, int pitch,
                    uint16_t target)
{
    return launch(def, H_id(launcher), speed, pos, heading, pitch, H_id(target));
}

/* FUN_1068_27f4: is the target still ahead (by quadrant)? returns the original's odd value */
static int target_ahead(int tgt, const proj *p)
{
    robj *t = O(tgt), *o = O(p->obj);
    uint8_t e = 0;
    if (t->x >= o->x) e = 0x10;
    if (t->z >= o->z) e |= 1;
    s16 y = o->yaw;
    uint8_t q = y >= 0x870 ? 0x10 : y >= 0x5a0 ? 0 : y >= 0x2d0 ? 1 : 0x11;
    return (q != 0x11 ? 1 : 0) ^ e;
}

static void roll_hit(int tgt, proj *p) /* FUN_1068_28a8 */
{
    p->fl |= 1;
    if ((F(tgt) & 0x800) && !(ds8((u16)(p->def + 0x2a)) & 0x10)) {
        int pr = hit_prob(tgt, p->launcher, p->def);
        int r = (int)rng_bits(8);
        if (r > pr) {
            p->fl &= 0xfd;
            return;
        }
    }
    p->fl |= 2;
}

static void lock_check(proj *p) /* FUN_1068_2a90, once a second */
{
    robj *c = O(p->src), *t = O(p->target);
    if (ds8((u16)(p->def + 0x21)) && c && t && (c->flags & 1) && (F(p->target) & 1)) {
        if (p->obj != p->src) return;
        s32 to[3] = {t->x, t->y, t->z}, from[3] = {c->x, c->y, c->z};
        s16 h, pi;
        geom_heading_pitch(to, from, &h, &pi);
        s16 d = (s16)(c->yaw - h);
        if (d < 0) d = (s16)-d;
        if (d > 0x5a0) d = (s16)(0xb40 - d);
        if (d < 0x1e1) {
            d = (s16)(c->pitch - pi);
            if (d < 0) d = (s16)-d;
            if (d > 0x5a0) d = (s16)(0xb40 - d);
            if (d < 0x1e1) return;
        }
    }
    threat_missile_gone(p);
    p->target = 0;
}

/* FUN_1068_2b61 (pure part): steer heading/pitch of a projectile at pos toward the target */
void wpn_guide_core(int dt, u16 def, const s32 pos[3], s16 *yaw, s16 *pitch, const s32 target[3])
{
    s16 rate = (s16)(((s32)(s16)dt * dss16((u16)(def + 0x18))) >> 8);
    if (!rate) rate = 1;
    s32 to[3] = {target[0], target[1], target[2]};
    s32 lead = shl8(dss16((u16)(def + 0xc)));
    if (lead > 0 && to[1] < lead) {
        s32 d = geom_dist_xz(to, pos);
        if (shl8(dss16((u16)(def + 0xe))) < d) to[1] = lead;
    }
    s16 h, pi;
    geom_heading_pitch(to, pos, &h, &pi);
    *yaw = geom_angle_approach(rate, h, *yaw);
    *pitch = geom_angle_approach(rate, pi, *pitch);
}

static void guide(proj *p)
{
    robj *o = O(p->obj);
    s32 to[3] = {0, 0, 0}, pos[3] = {o->x, o->y, o->z};
    if (p->target) pos_of(p->target, to);
    wpn_guide_core(W.g->frame_dt, p->def, pos, &o->yaw, &o->pitch, to);
}

static void detonate(bool direct, const s32 hit[3], int obj, proj *p);

static void proj_update(proj *p) /* 1068:24d7 */
{
    game_t *g = W.g;
    robj *o = O(p->obj);
    u16 def = p->def;
    uint8_t fl = ds8((u16)(def + 0x2a));
    if (p->expire <= g->clock_sec) {
        if (ds8((u16)(def + 0x21))) {
            s32 pos[3] = {o->x, o->y, o->z};
            weapons_explosion(pos, false, true);
        }
        proj_free(p);
        return;
    }
    if (p->next_chk <= g->clock_sec) {
        if (p->target) lock_check(p);
        p->next_chk = (u16)(g->clock_sec + 1);
    }
    uint8_t f10 = fl & 0x10;
    if (p->target || f10) {
        bool lose = false;
        if (!f10 && s_last_sec != g->clock_sec && p->target && !target_ahead(p->target, p)) lose = true;
        else {
            guide(p);
            if (!(p->fl & 1) && p->target) {
                s32 a[3], b[3];
                pos_of(p->target, a);
                pos_of(p->obj, b);
                s32 d = geom_dist_xz(a, b);
                if ((s16)((u32)d >> 16) <= 8) {
                    roll_hit(p->target, p);
                    if (!(p->fl & 2)) lose = true;
                }
            }
        }
        if (lose) {
            threat_missile_gone(p);
            p->target = 0;
        }
    }
    /* speed */
    s32 vmax = shl8(dss16((u16)(def + 0x1c)));
    s16 acc = dss16((u16)(def + 0x1e));
    if (p->speed < vmax && acc) {
        p->speed = (s32)((u32)p->speed + (u32)((int64_t)shl8(acc) * g->frame_dt >> 8));
        if (p->speed > vmax) p->speed = vmax;
        if (p->speed < 0) p->speed = 0;
    }
    s32 old[3] = {o->x, o->y, o->z};
    s32 np[3] = {o->x, o->y, o->z};
    geom_add_heading(np, (s32)((int64_t)p->speed * g->frame_dt >> 8), o->pitch, o->yaw);
    o->x = np[0], o->y = np[1], o->z = np[2];
    if (fl & 0x80) {
        p->vy = (s32)((u32)p->vy - (u32)(((s32)g->frame_dt << 13) >> 8));
        o->y = (s32)((u32)o->y + (u32)((int64_t)p->vy * g->frame_dt >> 8));
    }
    /* the launcher is not collidable while its own shot leaves */
    u16 lid = ID(p->launcher), lflags = lid ? collide_flags(lid) : 0;
    if (lid && (!f10 || g->clock_sec < (u16)(p->arm + 5))) collide_set_flags(lid, (u16)(lflags & ~0x100u));
    bool by_player = p->launcher == H_player();
    s32 radius = g->clock_sec < p->arm ? 0 : shl8(dss16((u16)(def + 0x24)));
    collide_opts co = {.exclude = 0, .mask = 0x100, .all = by_player, .terrain = true, .global = by_player,
                       .friends = !by_player};
    s32 hp[3] = {0, 0, 0}, cur[3] = {o->x, o->y, o->z};
    int r = collide_segment(old, cur, radius, hp, &co);
    if (lid) collide_set_flags(lid, lflags);
    if (!r) return;
    int hit = r > 0 ? H_id((u16)r) : -1; /* a populated-group box (no mission object): 0, no damage */
    if (hit > 0 && (F(hit) & 0x800)) {
        if (!(p->fl & 1)) roll_hit(hit, p);
        if (p->fl & 2) {
            detonate(true, hp, hit, p);
            return;
        }
        if (hit == p->target) {
            threat_missile_gone(p);
            p->target = 0;
        }
        if (ds8((u16)(CLS(hit) + 0x16)) & 0x10) return;
    }
    detonate(false, hp, hit, p);
}

/* player_detected_test 1068:a0f8: inside the mission's 0x88 rectangle */
static bool in_zone(int h)
{
    robj *o = O(h);
    s16 x = (s16)((u32)o->x >> 16), z = (s16)((u32)o->z >> 16);
    return !(x < (s16)((u32)g_mis.bounds[0] >> 16) || x > (s16)((u32)g_mis.bounds[1] >> 16) ||
             z < (s16)((u32)g_mis.bounds[2] >> 16) || z > (s16)((u32)g_mis.bounds[3] >> 16));
}

static void wreck(int h);
static bool trace_on(void) { static int t = -1; if (t < 0) t = getenv("SU_WPN_TRACE") != NULL; return t; }

/* projectile_detonate 1068:a759 (direct = the hit roll succeeded; obj -1 = the ground) */
static void detonate(bool direct, const s32 hit[3], int obj, proj *p)
{
    game_t *g = W.g;
    uint8_t kind = p ? (ds8((u16)(p->def + 0x2a)) & 1) : 1;
    bool loud = false;
    if (trace_on())
        fprintf(stderr, "wpn: t %u detonate def %04x direct %d obj %d (id %u cls %04x hp %u) at %d,%d,%d\n", g->clock_sec,
                p ? p->def : 0, direct, obj, obj > 0 ? ID(obj) : 0, obj > 0 ? CLS(obj) : 0,
                obj > 0 && ID(obj) < W.nid ? W.hp[ID(obj)] : 0, hit[0] >> 8, hit[1] >> 8, hit[2] >> 8);
    uint8_t smoke = 0;
    if (obj == -1 && kind && g_career.detail) weapons_crater(hit[0], hit[2]);
    if (obj > 0 && (F(obj) & 0x800)) {
        u16 cls = CLS(obj), id = ID(obj);
        uint8_t cf = ds8((u16)(cls + 0x16));
        u16 base = p ? ds8((u16)(p->def + 0x26 + ds8((u16)(cls + 0xa)))) : 5000;
        s16 r6 = (s16)(rng_bits(6) + 0xe0);
        s16 dmg = (s16)(((s32)r6 * (s16)base) >> 8);
        if (!dmg) dmg = 1;
        if (obj == H_player()) {
            if (direct && !g_mis.no_score) {
                if (trace_on()) fprintf(stderr, "wpn: player hit %d\n", dmg);
                damage_player_hit(g, dmg);
                if (dmg >= 0x32) {
                    sfx_play(SFX_EXPLOSION);
                    loud = true;
                    game_shake_start(g, 0, 0x80); /* shake_x_start 382d:01e3 */
                } else if (dmg >= 5) {
                    sfx_play(kind ? SFX_HIT : SFX_HIT_NEAR);
                    loud = true;
                    game_shake_start(g, 1, 0x80); /* shake_y_start 382d:020f */
                }
            }
        } else {
            if ((cf & 4) && g_weapons_ai.ai_kill) g_weapons_ai.ai_kill(id, 4);
            if (p && p->launcher != H_player() && !(cf & 4)) direct = false;
            if (cls == 0x1ce2) dmg = 1;
            if (direct && W.hp[id]) {
                int left = (int)W.hp[id] - dmg;
                if (left < 1) {
                    sfx_play(SFX_EXPLOSION);
                    loud = true;
                    kind = 1;
                    left = 0;
                    if (!p || p->launcher == H_player()) {
                        s32 sc = ds8((u16)(cls + 0x15));
                        if (!(cf & 2) || (!(cf & 4) && !in_zone(obj))) g_career.mission_score -= sc * 4;
                        else g_career.mission_score += sc;
                    }
                    mission_notify_kill(id);
                    if ((cf & 2) && g_weapons_ai.enemy_killed) g_weapons_ai.enemy_killed(hit);
                    robj *o = O(obj);
                    u16 gnd = exe_u16(exe_dsa((u16)(o->desc + 0x28)));
                    bool on_ground = (s16)((u32)o->y >> 16) == 0 && (u16)o->y <= gnd;
                    if (!(cf & 4) || ds8((u16)(cls + 0x12)) > 1 || on_ground) {
                        wreck(obj);
                        smoke = 1;
                    } else {
                        /* an aircraft/helicopter shot down in the air: the AI makes it fall
                         * (ai_kill_object 5, wreck when it lands); without the AI: wreck now */
                        if (g_weapons_ai.ai_kill) g_weapons_ai.ai_kill(id, 5);
                        else wreck(obj);
                        smoke = 0;
                        if (ds8((u16)(cls + 0x12)) == 0) g_career.kills[0]++;
                        else g_career.kills[1]++;
                    }
                } else if (p && ds16((u16)(p->def + 0x16)) == 0x6052) {
                    sfx_play(SFX_HIT);
                    loud = true;
                }
                if (cls != 0x1ce2) W.hp[id] = (uint8_t)left;
            }
        }
    }
    if (p) proj_free(p);
    weapons_explosion(hit, smoke, kind);
    if (!loud) { /* maybe_sfx_nearby 3402:04f9 */
        s16 dx = (s16)(((u32)hit[0] >> 16) - ((u32)g->cam.x >> 16));
        s16 dy = (s16)(((u32)hit[1] >> 16) - ((u32)g->cam.y >> 16));
        s16 dz = (s16)(((u32)hit[2] >> 16) - ((u32)g->cam.z >> 16));
        int m = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) + (dz < 0 ? -dz : dz);
        sound_impact_near(m, g->cockpit_hud, kind != 0);
    }
}

/* maybe_score_ground_kill 1068:b02b */
static void wreck(int h)
{
    robj *o = O(h);
    u16 id = ID(h);
    mis_obj *m = mission_obj(id);
    if (!o || !m) return;
    /* the lock counters of the brain (af62): its weapon stops tracking the player (AI state) */
    o->y = (s32)((u32)o->y - exe_u16(exe_dsa((u16)(o->desc + 0x28))));
    u16 nd = 0x52c6;
    for (u16 a = 0x1e32; ds16(a); a = (u16)(a + 4))
        if (ds16(a) == o->desc) { nd = ds16((u16)(a + 2)); break; }
    if (nd == 0x52c6 && !(o->flags & OBJ_STATIC)) o->pitch = o->roll = 0;
    o->desc = nd;
    o->y = (s32)((u32)o->y + exe_u16(exe_dsa((u16)(nd + 0x28))));
    collide_set_desc(id, nd);
    collide_set_pos(id, o->x, o->y, o->z, o->yaw);
    F_set(h, (u16)(F(h) & 0x4aff));
    m->cls = 0x1d74;
    collide_set_class(id, 0x1d74);
}

void weapons_object_wrecked(uint16_t id) { wreck(H_id(id)); }

static void projectiles_update(void) /* projectiles_update_all 1068:24a4 */
{
    s_live = 0;
    for (int i = NPROJ - 1; i >= 0; i--)
        if (P[i].def) {
            proj_update(&P[i]);
            s_live++;
        }
    g_live_projectiles = (int16_t)s_live;
    s_last_sec = W.g->clock_sec;
}

/* ------------------------------------------------------------------ explosions */

static void explosion_end(bool smoke_ok, expl *e) /* 1068:39a5 */
{
    robj *o = O(e->obj);
    o->flags &= ~1u;
    if (e->smoke && smoke_ok) { /* start_smoke_emitter 9d23 */
        emitter *m = NULL;
        for (int i = NEMIT - 1; i >= 0; i--)
            if (!M[i].on) { m = &M[i]; break; }
        if (!m) {
            m = &M[0];
            for (int i = NEMIT - 1; i > 0; i--)
                if (M[i].t0 < m->t0) m = &M[i];
            m->on = 0;
        }
        m->on = 1;
        m->pos[0] = o->x, m->pos[1] = 0xa00, m->pos[2] = o->z;
        m->t0 = W.g->clock_sec;
        m->t1 = (u16)(W.g->clock_sec + 0x2d);
        m->next = W.g->clock_sec;
        extern void weapons_puff(const s32 pos[3], int type);
        weapons_puff(m->pos, 0);
    }
}

void weapons_explosion(const int32_t pos[3], bool smoke, bool big) /* spawn_explosion 1068:389f */
{
    game_t *g = W.g;
    expl *e = NULL;
    for (int i = NEXPL - 1; i >= 0; i--)
        if (!(O(E[i].obj)->flags & 1)) { e = &E[i]; break; }
    if (!e) {
        e = &E[0];
        for (int i = NEXPL - 1; i > 0; i--)
            if (E[i].t0 < e->t0) e = &E[i];
        explosion_end(true, e);
    }
    robj *o = O(e->obj);
    o->x = pos[0], o->y = pos[1], o->z = pos[2];
    o->flags |= 1;
    e->t0 = (s32)g->clock;
    e->t1 = (s32)g->clock + 0x100;
    e->seq = ++s_expl_seq;
    e->big = big;
    e->smoke = smoke;
    render_track(&g->world, o); /* tracked_object_add */
}

void weapons_player_explode(game_t *g) /* player_explode 1068:3816 */
{
    s32 p[3] = {g->player->x, g->player->y, g->player->z};
    weapons_explosion(p, false, true);
}

static void explosions_update(void) /* 1068:39fd */
{
    for (int i = NEXPL - 1; i >= 0; i--)
        if ((O(E[i].obj)->flags & 1) && E[i].t1 <= (s32)W.g->clock) explosion_end(true, &E[i]);
}

/* the EXPLOSIO face callback 1068:3c27 (small flash 3a43) at screen x, y */
static void tri(int shape, int px, int py, int si, uint16_t cw)
{
    int pts[6] = {px, py, 0, 0, 0, 0};
    switch (shape) {
    case 0: pts[2] = px + si, pts[3] = py, pts[4] = px, pts[5] = py + si; break;
    case 1: pts[2] = px, pts[3] = py - si, pts[4] = px + si, pts[5] = py; break;
    case 2: pts[2] = px + si, pts[3] = py, pts[4] = px + si, pts[5] = py + si; break;
    default: pts[2] = px + si, pts[3] = py - si, pts[4] = px + si, pts[5] = py; break;
    }
    rs_fill_polygon(&g_r.rs, pts, 3, cw);
}

static int proj_dx(s32 x, s32 y, s32 z, int *dy)
{
    int sx, sy;
    render_project(x, y, z, &sx, &sy);
    if (dy) *dy = sy - g_r.cy;
    return sx - g_r.cx;
}

/* The debris triangles take random shapes from the game's RNG. The modern display draws the
 * explosion a second time (render_hd.c, g_render_hd): it replays the shapes the original pass
 * drew for that explosion instead of drawing new numbers, so the game's RNG is unaffected. */
static uint8_t s_xbits[NEXPL][16], s_xn[NEXPL];
static int s_xk, s_xi;
static unsigned debris_shape(void)
{
    if (g_render_hd) {
        if (s_xk < s_xn[s_xi]) return s_xbits[s_xi][s_xk++];
        return (unsigned)(s_xi * 5 + s_xk++ * 3) & 3; /* not drawn by the original pass */
    }
    unsigned b = rng_bits(2);
    if (s_xk < 16) s_xbits[s_xi][s_xk++] = (uint8_t)b, s_xn[s_xi] = (uint8_t)s_xk;
    return b;
}

static void explosion_draw(const robj *o, uint16_t fn, int x, int y)
{
    if (fn != 0x3c27) return;
    expl *e = NULL;
    for (int i = NEXPL - 1; i >= 0; i--)
        if (O(E[i].obj) == o) { e = &E[i]; break; }
    if (!e) return;
    s_xi = (int)(e - E);
    s_xk = 0;
    if (!g_render_hd) s_xn[s_xi] = 0;
    const drec *r = render_cur_rec();
    s16 el = (s16)((u16)W.g->clock - (u16)e->t0);
    if (!e->big) { /* 3a43 */
        s32 z = (s32)((u32)(s32)(s16)(r->vz >> r->n) << 16);
        int R = proj_dx((s32)((u32)(s32)(s16)(geom_muldiv(0x14, el, 0x100) + 8) << 16), 0, z, NULL);
        uint8_t pat = ds8((u16)(0xdce + 2 * geom_muldiv(4, el, 0x100)));
        rs_fill_circle(&g_r.rs, x, y, R, (uint16_t)(pat << 8 | 7));
        if (g_career.detail < 1) return;
        int si = (s16)R >> 3;
        for (int i = 0, k = 0; i < 8; i++, k += 12) {
            int16_t px = (int16_t)proj_dx((s32)((u32)(s32)geom_muldiv((s16)k, el, 0x100) << 16), 0, z, NULL), py = 0;
            geom_rotate2d(dss16((u16)(0xdd8 + 2 * ((e->seq + i) & 7))), &px, &py);
            tri((int)debris_shape(), px + x, py + y, si, 0xff0f);
        }
        return;
    }
    s32 z = (s32)((u32)(s32)(s16)r->vz << 16) >> r->n;
    int R = proj_dx((s32)((u32)(s32)(s16)(geom_muldiv(0x3c, el, 0x100) + 0x20) << 16), 0, z, NULL);
    uint16_t base = (uint16_t)(ds8((u16)(0xe00 + 2 * geom_muldiv(4, el, 0x100))) << 8);
    for (int i = 0; i < 6; i++) {
        s16 ox = geom_muldiv(dss16((u16)(0xde8 + 2 * i)), el, 0x100), oy = geom_muldiv(dss16((u16)(0xdf4 + 2 * i)), el, 0x100);
        int dy, dx = proj_dx((s32)((u32)(s32)ox << 16), (s32)((u32)(s32)oy << 16), z, &dy);
        rs_fill_circle(&g_r.rs, x + dx, y + dy, R, (uint16_t)(base | ((i & 1) ? 7 : 8)));
    }
    int si = (s16)R >> 3;
    for (int i = 0, k = 0; i < 16; i++, k += 16) {
        int16_t px = (int16_t)proj_dx((s32)((u32)(s32)geom_muldiv((s16)k, el, 0x100) << 16), 0, z, NULL), py = 0;
        geom_rotate2d(dss16((u16)(0xe0a + 2 * ((e->seq + i) & 0xf))), &px, &py);
        tri((int)debris_shape(), px + x, py + y, si, 0xff0c);
    }
}

/* ------------------------------------------------------------------ smoke */

void weapons_puff(const s32 pos[3], int type) /* spawn_smoke_puff 1068:99ce */
{
    game_t *g = W.g;
    puff *s = NULL;
    for (int i = NSMOKE - 1; i >= 0; i--)
        if (!(O(S[i].obj)->flags & 1)) { s = &S[i]; break; }
    if (!s) {
        s = &S[0];
        for (int i = NSMOKE - 1; i > 0; i--)
            if (S[i].t0 < s->t0) s = &S[i];
        O(s->obj)->flags &= ~1u; /* smoke_puff_free 9ace */
        s_npuffs--;
    }
    robj *o = O(s->obj);
    o->x = pos[0], o->y = pos[1], o->z = pos[2];
    o->flags |= 1;
    s->drift = s->unused = 0;
    s->t0 = g->clock_sec;
    s->t1 = type == 0 ? (u16)(g->clock_sec + 0x2d) : type == 1 ? (u16)(g->clock_sec + 0x19) : 0xffff;
    s->type = (uint8_t)type;
    s_npuffs++;
    render_track(&g->world, o); /* tracked_object_add */
}

static void smoke_update(void) /* 1068:9aeb */
{
    game_t *g = W.g;
    if (!s_npuffs) return;
    for (int i = NSMOKE - 1; i >= 0; i--) {
        puff *s = &S[i];
        robj *o = O(s->obj);
        if (!(o->flags & 1)) continue;
        if (g->clock_sec < s->t1 && (s->type != 2 || o->y > 0)) {
            if (s->type) {
                o->x = (s32)((u32)o->x + (u32)(((s32)g->frame_dt * s->drift) >> 8));
                s32 dy = ((s32)g->frame_dt * 0xe00) >> 8;
                o->y = s->type == 1 ? (s32)((u32)o->y + (u32)(s32)(s16)dy) : (s32)((u32)o->y - (u32)(s32)(s16)dy);
                s->drift = (s16)(s->drift + (s16)(((s32)g->frame_dt * 0x100) >> 8));
                if (s->drift > 0xa00) s->drift = 0xa00;
            }
            o->yaw = geom_angle_norm(o->yaw + 0x50);
            o->pitch = geom_angle_norm(o->pitch + 0x50);
            o->roll = geom_angle_norm(o->roll + 0x50);
        } else {
            o->flags &= ~1u;
            s_npuffs--;
        }
    }
}

static void emitters_update(void) /* smoke_emitters_update 1068:9dc4 */
{
    game_t *g = W.g;
    for (int i = NEMIT - 1; i >= 0; i--) {
        emitter *m = &M[i];
        if (!m->on) continue;
        if (g->clock_sec < m->t1) {
            if (m->next <= g->clock_sec) {
                weapons_puff(m->pos, 1);
                m->next = (u16)(g->clock_sec + 3);
            }
        } else {
            m->on = 0;
        }
    }
}

/* pre-draw hooks: smoke 1068:9c17 (sphere colour/size by age DS:9a59..9a6b), flare 95de
 * (colour DS:516d from DS:113e, size DS:516f) */
static void poke_face(u16 ds, uint16_t cw)
{
    /* the face record whose colour word sits at DS:ds (face +3); its colour is cached by model.c */
    uint32_t a = exe_dsa(ds);
    if (a + 1 >= g_exe.len) return;
    g_exe.img[a] = (uint8_t)cw;
    g_exe.img[a + 1] = (uint8_t)(cw >> 8);
    static const u16 descs[] = {0x99fe, 0x5112};
    for (unsigned d = 0; d < sizeof descs / sizeof descs[0]; d++) {
        model *m = model_get(descs[d]);
        if (!m) continue;
        for (int k = 0; k < 2; k++)
            for (int i = 0; i < m->sub[k].nf; i++)
                if (m->sub[k].face_at[i] + 3 == a) m->sub[k].color[i] = (uint8_t)cw;
    }
}
static void poke16(u16 ds, u16 v)
{
    uint32_t a = exe_dsa(ds);
    if (a + 1 < g_exe.len) g_exe.img[a] = (uint8_t)v, g_exe.img[a + 1] = (uint8_t)(v >> 8);
}

static void predraw(const robj *o)
{
    game_t *g = W.g;
    for (int i = NSMOKE - 1; i >= 0; i--)
        if (O(S[i].obj) == o) {
            const puff *s = &S[i];
            static const u16 cw[3][3] = {{0x280c, 0x1404, 0x4108}, {0x2807, 0x1408, 0x4107}, {0x280e, 0x140a, 0x4102}};
            int t = s->type > 2 ? 2 : s->type;
            poke_face(0x9a59, cw[t][0]);
            poke_face(0x9a61, cw[t][1]);
            poke_face(0x9a69, cw[t][2]);
            s16 age = s->type == 0 ? 0 : s->type == 1 ? (s16)(g->clock_sec - s->t0) : (s16)((g->clock_sec - s->t0) << 2);
            poke16(0x9a5b, (u16)(geom_muldiv(0x24, age, 0x19) + 0x12));
            poke16(0x9a63, (u16)(geom_muldiv(0x28, age, 0x19) + 0x14));
            poke16(0x9a6b, (u16)(geom_muldiv(0x20, age, 0x19) + 0x10));
            return;
        }
    for (int i = NDECOY - 1; i >= 0; i--)
        if (O(D[i].obj) == o) {
            poke_face(0x516d, ds16((u16)(0x113e + 2 * rng_bits(2))));
            s16 el = (s16)((u16)g->clock - (u16)D[i].t0 - 0x100);
            if (el > 0) {
                s16 r = (s16)rng_random(5);
                poke16(0x516f, (u16)(geom_muldiv(el, 0x78, 0x400) + r));
            } else {
                poke16(0x516f, 10);
            }
            return;
        }
}

/* ------------------------------------------------------------------ craters */

void weapons_crater(int32_t x, int32_t z) /* maybe_effect_spawn 38bf:036d */
{
    game_t *g = W.g;
    int k = -1;
    for (int i = NCRATER - 1; i >= 0; i--)
        if (!(O(W.crater_h[i])->flags & 1)) { k = i; break; }
    if (k < 0) {
        k = 0;
        for (int i = NCRATER - 1; i > 0; i--)
            if (C_t0[i] < C_t0[k]) k = i;
        O(W.crater_h[k])->flags &= ~1u;
    }
    robj *o = O(W.crater_h[k]);
    o->yaw = g_career.detail < 2 ? 0 : (s16)rng_random(0xb40);
    o->x = x, o->y = 0, o->z = z;
    o->flags |= 1;
    C_t0[k] = (s32)g->clock;
    render_track(&g->world, o); /* tracked_object_add */
}

void weapons_player_crater(game_t *g) { weapons_crater(g->player->x, g->player->z); }

/* ------------------------------------------------------------------ decoys */

static void decoy_missiles(int dec, int seeker) /* 1068:36a2 */
{
    game_t *g = W.g;
    int pl = H_player();
    for (int i = NPROJ - 1; i >= 0; i--) {
        proj *p = &P[i];
        if (!p->def || p->target0 != pl || ds8((u16)(p->def + 6)) != seeker) continue;
        int chance = ds8((u16)(p->def + 8)) * 4;
        s32 a[3], b[3];
        pos_of(p->src, a);
        pos_of(pl, b);
        u16 d = (u16)((u32)geom_dist_xz(a, b) >> 16);
        u16 rg = ds16((u16)(p->def + 9));
        if ((u16)((rg >> 8) * 3 >> 2) < d) chance += 0x80;
        else if ((u16)(rg >> 9) < d) chance += 100;
        else if ((u16)(rg >> 10) < d) chance += 0x40;
        else if ((u16)(rg >> 11) < d) chance += 0x19;
        if ((int)rng_bits(8) <= chance) {
            threat_missile_gone(p);
            p->target = dec;
            p->fl |= 1;
            p->fl &= 0xfd;
            if ((u16)(g->clock_sec + 3) < p->expire) p->expire = (u16)(g->clock_sec + 3);
        }
    }
}

static int spawn_decoy(int side, int type) /* 1068:925b */
{
    game_t *g = W.g;
    decoy *d = NULL;
    for (int i = NDECOY - 1; i >= 0; i--)
        if (!(O(D[i].obj)->flags & 1)) { d = &D[i]; break; }
    if (!d) return 0;
    robj *o = O(d->obj), *pl = g->player;
    o->x = pl->x, o->y = pl->y, o->z = pl->z;
    o->flags |= 1;
    d->type = (uint8_t)type;
    o->desc = type == 2 ? 0x5cb6 : 0x5112;
    d->t0 = (s32)g->clock;
    d->t1 = (s32)g->clock + 0x500;
    d->tdrag = (s32)g->clock + 0x100;
    int16_t x = 0, z = 0x4b00;
    geom_rotate2d(geom_angle_norm(pl->yaw + side), &x, &z);
    d->v[0] = (s32)((u32)(s32)x << 2);
    d->v[2] = (s32)((u32)(s32)z << 2);
    d->v[1] = 0;
    render_track(&g->world, o); /* tracked_object_add */
    return d->obj;
}

void weapons_flare(game_t *g) /* drop_flare 1068:9651 */
{
    if (!g_stores.flares) return;
    int h = spawn_decoy(0x2d0, 1);
    if (!h) return;
    g_stores.flares--;
    decoy_missiles(h, 2);
    s_flare_time = (u16)(g->clock_sec + 10);
    sfx_play(SFX_DROP);
}

void weapons_chaff(game_t *g) /* drop_chaff 1068:9695 */
{
    if (!g_stores.chaff) return;
    int h = spawn_decoy(0xfd30, 2);
    if (!h) return;
    g_stores.chaff--;
    decoy_missiles(h, 0);
    s_chaff_time = (u16)(g->clock_sec + 10);
    sfx_play(SFX_DROP);
}

static void decoys_update(void) /* 1068:93da */
{
    game_t *g = W.g;
    s32 now = (s32)g->clock;
    for (int i = NDECOY - 1; i >= 0; i--) {
        decoy *d = &D[i];
        robj *o = O(d->obj);
        if (!(o->flags & 1)) continue;
        if (d->t1 < now || o->y <= 0) o->flags &= ~1u;
        if (g_career.detail < 2) o->yaw = o->pitch = o->roll = 0;
        else {
            o->yaw = (s16)rng_random(0xb40);
            o->pitch = (s16)rng_random(0xb40);
            o->roll = (s16)rng_random(0xb40);
        }
        int dt = g->frame_dt;
        o->x = (s32)((u32)o->x + (u32)((int64_t)d->v[0] * dt >> 8));
        o->y = (s32)((u32)o->y + (u32)((int64_t)d->v[1] * dt >> 8));
        o->z = (s32)((u32)o->z + (u32)((int64_t)d->v[2] * dt >> 8));
        if (d->tdrag <= now) {
            s32 f;
            if (d->type == 2) f = 0x100 - (((s32)dt * 0xc4) >> 8);
            else {
                s32 k = (((s32)dt * 0x140) >> 8) - 0x100;
                f = k > 0 ? 0 : -k;
            }
            d->v[0] = (s32)((int64_t)f * d->v[0] / 0x100);
            d->v[2] = (s32)((int64_t)f * d->v[2] / 0x100);
        }
        d->v[1] = (s32)((u32)d->v[1] - (u32)(((s32)dt * 0x1400) >> 8));
        if (d->v[1] < -0x1400) d->v[1] = -0x1400;
    }
}

/* ------------------------------------------------------------------ jammers */

static void jammer_break_locks(void) /* 1068:3652 */
{
    int pl = H_player();
    for (int i = NPROJ - 1; i >= 0; i--) {
        proj *p = &P[i];
        if (p->def && p->target == pl && !can_lock(false, pl, p->src, p->def)) {
            threat_missile_gone(p);
            p->target = 0;
        }
    }
}

void weapons_jammer(game_t *g, int which) /* toggle_jammer_a 96fc (R) / toggle_jammer_b 96d8 (E) */
{
    uint8_t *j = which ? &g->jammer_b : &g->jammer_a;
    if (*j) {
        *j = 0;
    } else if (!g_damage[0x19]) {
        *j = 1;
        weapons_update_signature(g); /* maybe_update_player_signature 9720 */
        jammer_break_locks();
    }
}

void weapons_update_signature(game_t *g) { (void)g; }

/* ------------------------------------------------------------------ stores */

void weapons_select(int dir) /* weapon_select_prev/next 1068:3358/339a */
{
    mission_stores *st = &g_stores;
    if (st->count <= 0) return;
    int i = st->station;
    do {
        i += dir;
        if (i < 0) i = st->count - 1;
        if (i >= st->count) i = 0;
    } while ((!st->def[i] || !st->rounds[i]) && i != st->station);
    st->station = i;
    st->cur_def = st->def[i]; /* weapon_select_update 1068:334a */
}

void weapons_fire(game_t *g) /* fire_weapon 1068:33dd */
{
    mission_stores *st = &g_stores;
    u16 def = st->cur_def;
    int sn = st->station;
    if (!def || sn < 0 || sn >= MIS_STATIONS || !st->rounds[sn]) return;
    if (!g->cockpit_hud && g_career.difficulty > 1) g->target = 0;
    int tgt = H_id(g->target);
    if (def == 0x1176) { /* reconnaissance camera */
        sound_camera();
        if (st->rounds[sn]) {
            if (tgt && (F(tgt) & 0x400)) mission_notify_event(0x45);
            st->rounds[sn]--;
        }
        return;
    }
    robj *pl = g->player;
    s16 yaw = pl->yaw, pitch = geom_angle_norm(pl->pitch - 0x28);
    u16 hp = (u16)(0xd92 + 3 * sn);
    s32 v[3] = {(s32)((u32)(s32)(int8_t)ds8(hp) << 16), (s32)((u32)(s32)(int8_t)ds8((u16)(hp + 2)) << 16),
                (s32)((u32)(s32)(int8_t)ds8((u16)(hp + 1)) << 16)};
    int16_t m[9];
    rmat_from_angles(m, pl->yaw, pl->pitch, pl->roll);
    geom_mat_mul_long(m, v);
    s32 pos[3] = {pl->x + (v[0] >> 8), pl->y + (v[1] >> 8), pl->z + (v[2] >> 8)};
    if (!ds8((u16)(def + 0x21))) {
        s32 a[3] = {0, (s32)0xfffd0000, 0x220000};
        geom_mat_mul_long(m, a);
        s32 aim[3] = {pos[0] + (a[0] >> 8), pos[1] + (a[1] >> 8), pos[2] + (a[2] >> 8)};
        geom_heading_pitch(aim, pos, &yaw, &pitch);
    } else if (!can_lock(false, tgt, H_player(), def)) {
        tgt = 0;
    }
    if (launch(def, H_player(), fm_speed(&g->fm), pos, yaw, pitch, tgt)) {
        int r = (int16_t)st->rounds[sn] - (int16_t)st->kind[sn];
        st->rounds[sn] = (uint16_t)(r < 0 ? 0 : r);
        sound_weapon_fired(ds16((u16)(def + 0x16))); /* maybe_sfx_hit_by_type 3402:03d5 */
    }
}

/* ------------------------------------------------------------------ targeting (render callback) */

static bool on_screen(const drec *r) /* maybe_target_on_screen 1068:2ebb */
{
    int h = H_of(r->obj);
    if ((F(h) & 0x901) != 0x901 || r->vz <= 0) return false;
    int sx, sy;
    render_project((s32)((u32)(s32)r->vx << 16), (s32)((u32)(s32)r->vy << 16), (s32)((u32)(s32)r->vz << 16), &sx, &sy);
    const raster *rs = &g_r.rs;
    if (sx < rs->clip_x0 || sx > rs->clip_x1 || sy < rs->clip_y0 || sy > rs->clip_y1) return false;
    s32 p0[3] = {W.g->cam.x, W.g->cam.y, W.g->cam.z}, p1[3] = {r->obj->x, r->obj->y, r->obj->z};
    collide_opts co = {.exclude = ID(h), .mask = 0x1000};
    return collide_segment(p0, p1, 0, NULL, &co) == 0;
}

static void scr(const drec *r, int *sx, int *sy) /* maybe_project_to_screen 1068:37b5 */
{
    render_project((s32)((u32)(s32)r->vx << 16), (s32)((u32)(s32)r->vy << 16), (s32)((u32)(s32)r->vz << 16), sx, sy);
}

static u16 pick_first(const drec **c, int n) /* 1068:3190: leftmost, then topmost */
{
    u16 best = 0;
    int bx = 0, by = 0;
    for (int i = 0; i < n; i++) {
        int x, y;
        scr(c[i], &x, &y);
        if (!best || x < bx || (x == bx && y < by)) best = ID(H_of(c[i]->obj)), bx = x, by = y;
    }
    return best;
}

static u16 pick_alt(const drec **c, int n) /* 1068:3215: nearest to the look marker */
{
    u16 best = 0;
    int bd = 0, lx, ly;
    hud_look_pos(&lx, &ly);
    for (int i = 0; i < n; i++) {
        int x, y;
        scr(c[i], &x, &y);
        int d = (int16_t)abs((int16_t)(x - lx)) + (int16_t)abs((int16_t)(y - ly));
        if (d < bd || !best) best = ID(H_of(c[i]->obj)), bd = d;
    }
    return best;
}

static u16 pick_next(const drec *cur, const drec **c, int n) /* 1068:32a3 */
{
    game_t *g = W.g;
    if (g->target) {
        u16 best = 0;
        int cx, cy, bx = 0, by = 0;
        scr(cur, &cx, &cy);
        for (int i = n - 1; i >= 0; i--) {
            u16 id = ID(H_of(c[i]->obj));
            if (id == g->target) continue;
            int x, y;
            scr(c[i], &x, &y);
            if ((cx < x || (x == cx && cy <= y)) && (!best || x < bx || (x == bx && y < by))) best = id, bx = x, by = y;
        }
        if (best) return best;
    }
    return pick_first(c, n);
}

static void designate(const drec *r) /* draw_target_designator 1068:30a7 */
{
    game_t *g = W.g;
    if (g->ejected) return;
    int x, y;
    scr(r, &x, &y);
    u16 def = g_stores.cur_def;
    int tgt = H_id(g->target);
    int hit = def ? hit_prob(tgt, H_player(), def) : 0;
    s16 p = (s16)((s16)(hit * 0x19) >> 6);
    s_hit_prob = p > 100 ? 100 : p;
    int sn = g_stores.station;
    bool rounds = sn >= 0 && sn < MIS_STATIONS && g_stores.rounds[sn];
    bool lock = rounds && def && ds8((u16)(def + 0x21)) && can_lock(false, H_id(g->target_prev), H_player(), def);
    if (!rounds) s_hit_prob = -1;
    hud_target_designator(x, y, hit, lock);
}

static void designate_cb(const drec *list) /* target_designate_cb 1068:2d2f */
{
    game_t *g = W.g;
    const drec *c[30];
    int n = 0;
    s_hit_prob = -1;
    bool collected = false;
#define COLLECT() do { if (!collected) { for (const drec *r = list; r && n < 30; r = r->next) if (on_screen(r)) c[n++] = r; collected = true; } } while (0)
    int tgt = H_id(g->target);
    bool keep = false; /* LAB_2df9: keep the target if it is still on the screen */
    if (!g->target) {
        if (!g->target_cycle_req) {
            int pv = H_id(g->target_prev);
            if (g->target_prev && pv && (O(pv)->flags & OBJ_QUEUED)) {
                g->target = g->target_prev;
                keep = true;
            } else {
                return;
            }
        } else {
            COLLECT();
            g->target = g->target_cycle_alt ? pick_alt(c, n) : pick_first(c, n);
        }
    } else if (F(tgt) & 1) {
        if (!g->target_cycle_req) keep = true;
        else {
            COLLECT();
            if (!n) {
                g->target = 0;
                return;
            }
            if (g->target_cycle_alt) g->target = pick_alt(c, n);
            else {
                int i = 0;
                while (i < n && ID(H_of(c[i]->obj)) != g->target) i++;
                g->target = i >= n ? pick_first(c, n) : pick_next(c[i], c, n);
            }
        }
    } else {
        g->target = 0;
        return;
    }
    if (keep) {
        bool ok = false;
        for (const drec *r = list; r; r = r->next)
            if (ID(H_of(r->obj)) == g->target) {
                ok = on_screen(r);
                break;
            }
        if (!ok) {
            g->target = 0;
            return;
        }
    }
    if (g->target) {
        g->target_prev = g->target;
        for (const drec *r = list; r; r = r->next)
            if (ID(H_of(r->obj)) == g->target) {
                designate(r);
                return;
            }
    }
#undef COLLECT
}

void weapons_render_begin(game_t *g, bool designate_on)
{
    W.g = g;
    g_render_hooks.predraw = predraw;
    g_render_hooks.face_cb = explosion_draw;
    g_render_hooks.post = designate_on ? designate_cb : NULL;
}

void weapons_render_end(void) { g_render_hooks.post = NULL; }

/* ------------------------------------------------------------------ views 6/7/8 */

bool weapons_camera(game_t *g, rcamera *c, int *yaw, int *pitch, int *roll, int *zoom_bias)
{
    robj *t = g->objmap && g->target_prev < g->nobjmap ? g->objmap[g->target_prev] : NULL, *S0 = g->subject;
    if (!t) return false;
    s16 h, p;
    s32 base[3];
    switch (g->view_mode) {
    case VIEW_TO_TARGET: case VIEW_FROM_TARGET: {
        /* 1068:0fd6 / 109b: look from (a point 20 units above) one at the other, from 200 units
         * behind and 25 above the first */
        robj *from = g->view_mode == VIEW_TO_TARGET ? S0 : t, *to = g->view_mode == VIEW_TO_TARGET ? t : S0;
        s32 a[3] = {to->x, to->y, to->z}, b[3] = {from->x, (s32)((u32)from->y + 0x1400), from->z};
        geom_heading_pitch(a, b, &h, &p);
        base[0] = from->x, base[1] = (s32)((u32)from->y + 0x1900), base[2] = from->z;
        geom_add_heading(base, 0xc800, geom_angle_norm(p + 0x5a0), h);
        c->x = base[0];
        c->y = base[1] < 0x500 ? 0x500 : base[1];
        c->z = base[2];
        *yaw = h, *pitch = p, *roll = 0;
        *zoom_bias = 1;
        return true;
    }
    case VIEW_TARGET: { /* 1068:10dc: the target's cockpit, 5 units up */
        s32 v[3] = {0, 0x50000, 0};
        int16_t m[9];
        rmat_from_angles(m, t->yaw, t->pitch, t->roll);
        geom_mat_mul_long(m, v);
        c->x = t->x + (v[0] >> 8);
        c->y = t->y + (v[1] >> 8);
        if (c->y < 0x100) c->y = 0x100;
        c->z = t->z + (v[2] >> 8);
        *yaw = *pitch = *roll = 0;
        if (!(t->flags & OBJ_STATIC)) *yaw = t->yaw, *pitch = t->pitch, *roll = t->roll;
        *zoom_bias = 0;
        return true;
    }
    default: return false;
    }
}

robj *weapons_view_hidden(game_t *g)
{
    if (g->view_mode != VIEW_TARGET || !g->objmap || g->target_prev >= g->nobjmap) return NULL;
    return g->objmap[g->target_prev];
}

/* ------------------------------------------------------------------ per frame */

void weapons_frame_projectiles(game_t *g)
{
    W.g = g;
    /* keep the player's collision copy current for AI shots (friends list) */
    collide_set_pos(1, g->player->x, g->player->y, g->player->z, g->player->yaw);
    for (int k = 0; k < 4; k++)
        if (g_threat_illum[k] && s_illum_until[k] <= (int16_t)g->clock_sec) g_threat_illum[k] = 0;
    projectiles_update();
    explosions_update();
    smoke_update();
}

void weapons_frame_late(game_t *g)
{
    W.g = g;
    emitters_update();
    decoys_update();
}

/* the RWR's contact record of a projectile (37f0): 1 if its target is set and unchanged (+8 ==
 * +0xa), 0 if not, -1 if o is not a live projectile */
int weapons_proj_locked(const robj *o)
{
    for (int i = NPROJ - 1; i >= 0; i--)
        if (O(P[i].obj) == o) return P[i].target && P[i].target == P[i].target0;
    return -1;
}
