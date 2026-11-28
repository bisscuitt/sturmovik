/* Player damage (damage.h): FUN_1068_d884, player_take_hit 1068:d901, damage_effects_tick dcbf. */
#include "damage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "cockpit.h"
#include "exe.h"
#include "fm.h"
#include "geom.h"
#include "hud.h"
#include "mission.h"
#include "rng.h"
#include "weapons.h"

static struct {
    int16_t hits;        /* DS:e7fe */
    uint16_t cost;       /* DS:e800 */
    int16_t total;       /* DS:ba2a */
    uint16_t oil_stop;   /* DS:ba26 */
    uint16_t jitter_next;/* DS:ba32 */
    uint16_t wound_death;/* DS:ba36 */
    uint8_t wound_warned;/* DS:ba34 */
    uint8_t oil_ok;      /* DS:e80c */
    uint8_t authority;   /* DS:e80b */
    uint16_t last_sec;   /* DS:ba38 */
} Dm;

static uint16_t ds16(uint16_t a) { return exe_u16(exe_dsa(a)); }

/* hud_message_4s(off, 0x3bc8) */
static void msg(uint16_t seg, uint16_t off)
{
    char buf[64];
    uint32_t a = exe_lin((uint16_t)(seg + 0x1000), off);
    int i = 0;
    for (; i < 63 && exe_u8(a + (uint32_t)i); i++) buf[i] = (char)exe_u8(a + (uint32_t)i);
    buf[i] = 0;
    hud_message(buf, 4);
}

void damage_reset(game_t *g) /* FUN_1068_d884 */
{
    memset(&Dm, 0, sizeof Dm);
    memset(g_damage, 0, sizeof g_damage);
    Dm.oil_stop = 0x7ff0;
    Dm.wound_death = 0x7ff0;
    Dm.oil_ok = 100;
    Dm.authority = 100;
    g_career.fate = 0;
    fm_t *f = &g->fm;
    f->stick_lim[0] = -110, f->stick_lim[1] = 110, f->stick_lim[2] = -110, f->stick_lim[3] = 110;
    f->trim_x = f->trim_y = 0;
    hud_set_damage(0);
}

/* FUN_1068_dc42: can this system take the hit? */
static bool can_take(int dmg, int idx, uint16_t tab)
{
    uint8_t w = exe_u8(exe_dsa((uint16_t)(tab + 2 * idx))), fl = exe_u8(exe_dsa((uint16_t)(tab + 2 * idx + 1)));
    if (!w || (fl & 3) <= g_damage[idx]) return false;
    if ((fl & 0x80) && dmg < 0x28) return false;
    if ((fl & 0x40) && dmg > 0x32) return false;
    return true;
}

static void station_hit(game_t *g, int idx, int st)
{
    (void)g;
    if (g_damage[idx] > 1) {
        g_stores.def[st] = 0;
        g_stores.rounds[st] = 0;
        g_stores.cur_def = g_stores.def[g_stores.station]; /* weapon_select_update 334a (+ d5e9) */
    }
    msg(ds16((uint16_t)(0x3370 + 4 * st)), ds16((uint16_t)(0x336e + 4 * st)));
}

void damage_player_hit(game_t *g, int dmg) /* player_take_hit 1068:d901 */
{
    int16_t mx = (int16_t)ds16((uint16_t)(0x339a + 2 * g_career.difficulty));
    Dm.total = (int16_t)(Dm.total + dmg);
    if (Dm.total > mx) {
        Dm.total = mx;
        if ((int16_t)(dmg >> 6) > (int16_t)rng_random(100)) {
            if (!g->ejected) g_career.fate = 3;
            game_player_crash(g, true);
        }
    }
    int16_t v = geom_muldiv(Dm.total, 100, mx);
    if (v > 0x19) v = 0x19;
    v = (int16_t)(v + dmg / 5);
    if (v > 0x32) v = 0x32;
    if ((int16_t)rng_random(100) > v) return;
    if (dmg > 0xff) dmg = 0xff;
    uint16_t tab = ds16(0x336c);
    int idx = -1, last = 0;
    for (int tries = 0; tries < 10 && idx < 0; tries++) {
        int r = (int)rng_random(100), cum = 0, i = 0;
        for (;; i++) {
            cum += exe_u8(exe_dsa((uint16_t)(tab + 2 * i)));
            if (r < cum || i >= 0x1d) break;
        }
        last = i;
        if (can_take(dmg, i, tab)) idx = i;
    }
    for (int tries = 0, i = last; idx < 0 && tries < 0x1e; tries++) {
        if (++i >= 0x1e) i = 0;
        if (can_take(0x28, i, tab)) idx = i;
    }
    if (idx < 0) return;
    uint8_t fl = exe_u8(exe_dsa((uint16_t)(tab + 2 * idx + 1)));
    Dm.hits++;
    if (fl & 0x80) Dm.hits++;
    Dm.cost = (uint16_t)(Dm.cost + geom_muldiv(exe_u8(exe_dsa((uint16_t)(0x3310 + idx))), (int16_t)ds16(0x332e), 0x40));
    g_damage[idx]++;
    if (getenv("SU_WPN_TRACE")) fprintf(stderr, "wpn: player damage system %d (now %d), hits %d\n", idx, g_damage[idx], Dm.hits);
    switch (idx) { /* jump table 1068:dc00 */
    case 0: case 1: case 2: case 3: case 4: station_hit(g, idx, idx + 6); break;
    case 12: case 13: case 14: case 15: case 16: case 17: station_hit(g, idx, idx - 12); break;
    case 5: /* HUD (e7e5 > 1 switches it off) */
        if (g_damage[5] == 1) {
            hud_set_color(6);
            msg(0x2bc8, 0x23a);
        }
        break;
    case 6: msg(0x2bc8, 0x221); break; /* instruments (e7e6 > 1) */
    case 18: case 19: { /* engines */
        msg(0x2bc8, idx == 18 ? 0xd8 : 0xec);
        int pct = g_damage[18] + g_damage[19] == 4 ? 100 : (int)rng_random(10) + 10;
        fm_damage(&g->fm, 1, pct);
        break;
    }
    case 20: msg(0x2bc8, 0x101); break; /* oil leak */
    case 21: case 22: msg(0x2bc8, 0x113); break; /* hydraulics */
    case 23: Dm.jitter_next = 0; msg(0x2bc8, 0x16d); break;
    case 25: /* jammers */
        if (g->jammer_a) weapons_jammer(g, 0);
        if (g->jammer_b) weapons_jammer(g, 1);
        msg(0x2bc8, 0x12b);
        break;
    case 27: g_stores.flares = 0; msg(0x2bc8, 0x13b); break;
    case 28: g_stores.chaff = 0; msg(0x2bc8, 0x154); break;
    case 29: /* the pilot: a hole in the windscreen */
        hud_windscreen_hit();
        if (g_damage[29] == 1) {
            msg(0x2bc8, 0x183);
            g_career.fate = 1;
            Dm.wound_death = (uint16_t)((int16_t)rng_random(5) * 60 + g->clock_sec + 600);
        } else {
            msg(0x2bc8, 0x193);
            g_career.fate = 2;
            Dm.wound_death = (uint16_t)(g->clock_sec + 90);
        }
        break;
    default: break;
    }
    hud_set_damage(g_damage[5]);
}

void damage_tick(game_t *g) /* damage_effects_tick 1068:dcbf */
{
    bool tick = Dm.last_sec != g->clock_sec && (g->clock_sec & 1);
    Dm.last_sec = g->clock_sec;
    fm_t *f = &g->fm;
    if (tick) {
        if (Dm.oil_ok && g_damage[0x14] > 1) {
            Dm.oil_ok = 0;
            Dm.oil_stop = (uint16_t)(rng_random(0x3c) + g->clock_sec + 300);
        }
        Dm.authority = 100;
        if (g_damage[0x15] > 1) Dm.authority = 0x32;
        if (g_damage[0x16] > 1) Dm.authority = (uint8_t)(Dm.authority - 0x32);
        if (Dm.authority < 100) {
            f->stick_lim[0] = geom_muldiv((int16_t)Dm.authority, -110, 100);
            f->stick_lim[1] = geom_muldiv((int16_t)Dm.authority, 110, 100);
            f->stick_lim[2] = geom_muldiv((int16_t)Dm.authority, -110, 100);
            f->stick_lim[3] = geom_muldiv((int16_t)Dm.authority, 110, 100);
        }
        if (g->clock_sec < Dm.wound_death || g_career.fate == 5) {
            if (Dm.wound_death <= (uint16_t)(g->clock_sec + 0x3c) && !Dm.wound_warned) {
                msg(0x2bc8, 0x1da);
                Dm.wound_warned = 1;
            }
        } else {
            msg(0x2bc8, 0x201);
            g_career.fate = 5;
            g->mission_end = (uint16_t)(g->clock_sec + 4);
            game_player_crash(g, false);
        }
        if (Dm.oil_stop <= g->clock_sec) {
            Dm.oil_stop = 0x7ff0;
            fm_damage(f, 1, 100);
            msg(0x2bc8, 0x1b2);
        }
    }
    if (g_damage[0x17] && Dm.jitter_next <= g->clock_sec) {
        int n;
        if (g_damage[0x17] == 1) {
            f->trim_x = f->trim_y = 0;
            Dm.jitter_next = (uint16_t)(rng_random(5) + g->clock_sec + 2);
            n = 6;
        } else {
            Dm.jitter_next = (uint16_t)(rng_random(3) + g->clock_sec);
            n = 1;
        }
        if ((int)rng_bits(4) > n) {
            f->trim_x = (int16_t)((int)rng_random(100) - 0x32);
            f->trim_y = (int16_t)((int)rng_random(100) - 0x32);
        }
    }
}

void damage_results(void)
{
    g_career.damage = Dm.hits;      /* DS:e7fe */
    g_career.damage_cost = Dm.cost; /* DS:e800 */
    g_career.superior = g_damage[29]; /* DS:e7fd (the wound medal) */
}

void damage_test_set(int16_t total, uint16_t jitter_next, uint16_t wound_death)
{
    Dm.total = total;
    Dm.hits = 0;
    Dm.cost = 0;
    Dm.jitter_next = jitter_next;
    Dm.wound_death = wound_death;
}

void damage_test_get(int32_t out[5])
{
    out[0] = Dm.hits, out[1] = Dm.cost, out[2] = Dm.total, out[3] = Dm.jitter_next, out[4] = Dm.wound_death;
}
