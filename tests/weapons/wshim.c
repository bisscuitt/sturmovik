/* ctypes shim around src/geom.c and the pure parts of src/weapons.c for the emulator tests
 * (tests/weapons/wtest.py). Built as libwshim.so by tests/weapons/run.sh. */
#include <stdint.h>

#include "exe.h"
#include "fixmath.h"
#include "geom.h"
#include "render_int.h"
#include "weapons.h"

int shim_init(const char *gamedir)
{
    if (exe_load(gamedir) != 0) return -1;
    if (fx_init() != 0) return -2;
    return 0;
}

int shim_atan2(int x1, int y1, int x2, int y2) { return geom_atan2((int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2); }
uint32_t shim_isqrt(uint32_t n) { return geom_isqrt(n); }
/* out[0] heading, out[1] pitch */
void shim_heading_pitch(const int32_t *to, const int32_t *from, int16_t *out) { geom_heading_pitch(to, from, &out[0], &out[1]); }
void shim_add_heading(int32_t *pos, int32_t dist, int pitch, int heading) { geom_add_heading(pos, dist, (int16_t)pitch, (int16_t)heading); }
int shim_approach(int step, int target, int cur) { return geom_angle_approach((int16_t)step, (int16_t)target, (int16_t)cur); }
void shim_mat(int yaw, int pitch, int roll, int16_t *m) { rmat_from_angles(m, yaw, pitch, roll); }
void shim_mat_mul(const int16_t *m, int32_t *v) { geom_mat_mul_long(m, v); }

/* flags: 1 launcher is the player, 2 target is the player, 4 jammer a, 8 jammer b, 16 aspect */
int shim_hit_prob(const int32_t *lp, const int32_t *tp, int cls, int def, int flags, int tier, const uint8_t *eff)
{
    return wpn_hit_prob_core(lp, tp, (uint16_t)cls, (uint16_t)def, flags & 1, tier, (flags & 4) != 0, (flags & 8) != 0, eff,
                             eff + 4);
}
int shim_can_lock(const int32_t *lp, const int32_t *tp, int cls, int def, int flags, int tier, const uint8_t *eff)
{
    return wpn_can_lock_core((flags & 16) != 0, lp, tp, (uint16_t)cls, (uint16_t)def, flags & 1, (flags & 2) != 0, tier,
                             (flags & 4) != 0, (flags & 8) != 0, eff, eff + 4);
}
void shim_guide(int dt, int def, const int32_t *pos, int16_t *yp, const int32_t *tgt) { wpn_guide_core(dt, (uint16_t)def, pos, &yp[0], &yp[1], tgt); }
void shim_eff(int year, int tod, uint8_t *eff) { wpn_seeker_eff(year, tod, eff, eff + 4); }

#include <string.h>

#include "career.h"
#include "cockpit.h"
#include "damage.h"
#include "game.h"
#include "mission.h"
#include "rng.h"

/* player_take_hit 1068:d901 on a fresh-ish state. in: tier, dmg, seed, clock, total, flares, chaff,
 * jammer a, jammer b, station, damage[30], def[11], rounds[11]. out: seed, fate, flares, chaff,
 * jam a, jam b, hits, cost, total, jitter, wound, fm pct, damage[30], def[11], rounds[11] */
void shim_take_hit(const int32_t *in, int32_t *out)
{
    static bool once;
    game_t *g = &g_game;
    if (!once) {
        memset(g, 0, sizeof *g);
        once = true;
    }
    g_career.difficulty = (uint8_t)in[0];
    rng_seed((uint16_t)in[2]);
    g->clock_sec = (uint16_t)in[3];
    g_stores.flares = (uint8_t)in[5], g_stores.chaff = (uint8_t)in[6];
    g->jammer_a = (uint8_t)in[7], g->jammer_b = (uint8_t)in[8];
    g_stores.count = 11;
    g_stores.station = in[9];
    for (int i = 0; i < 30; i++) g_damage[i] = (uint8_t)in[10 + i];
    for (int i = 0; i < 11; i++) g_stores.def[i] = (uint16_t)in[40 + i], g_stores.rounds[i] = (uint16_t)in[51 + i];
    g_stores.cur_def = g_stores.def[g_stores.station];
    g_career.fate = 0;
    damage_test_set((int16_t)in[4], 0x1234, 0x7ff0);
    memset(g->fm.b, 0, sizeof g->fm.b);
    g->fm.b[0x1c1] = 100; /* +0x1c0 = 100.0 */
    damage_player_hit(g, in[1]);
    out[0] = rng_get_seed();
    out[1] = g_career.fate, out[2] = g_stores.flares, out[3] = g_stores.chaff, out[4] = g->jammer_a, out[5] = g->jammer_b;
    damage_test_get(out + 6);
    int32_t v = g->fm.b[0x1c0] | g->fm.b[0x1c1] << 8 | g->fm.b[0x1c2] << 16;
    out[11] = (g->fm.b[0x2b2] & 1) ? (0x6400 - v) >> 8 : 0;
    for (int i = 0; i < 30; i++) out[12 + i] = g_damage[i];
    for (int i = 0; i < 11; i++) out[42 + i] = g_stores.def[i], out[53 + i] = g_stores.rounds[i];
}
