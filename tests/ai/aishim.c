/* ctypes shim around src/ai.c / src/aimath.c for the emulator tests (tests/ai/aitest.py).
 * Built with -DAI_TEST as libaishim.so by tests/ai/run.sh. The ai_ext services are recorded in a
 * call log (the emulator side stubs the same original routines and logs their arguments). */
#include <stdio.h>
#include <string.h>

#include "ai.h"
#include "ai_ext.h"
#include "aimath.h"
#include "ealib.h"
#include "exe.h"
#include "fixmath.h"
#include "mission.h"
#include "rng.h"

#define MAXOBJ 32
static robj s_robj[MAXOBJ + 1];
static robj *s_map[MAXOBJ + 1];
static int s_n;

/* call log: kind, then up to 9 ints */
#define LOGMAX 64
static int32_t s_log[LOGMAX][10];
static int s_nlog;
static void logc(int kind, int n, const int32_t *v)
{
    if (s_nlog >= LOGMAX) return;
    memset(s_log[s_nlog], 0, sizeof s_log[0]);
    s_log[s_nlog][0] = kind;
    for (int i = 0; i < n && i < 9; i++) s_log[s_nlog][1 + i] = v[i];
    s_nlog++;
}
static int16_t s_lock[4];
static uint8_t s_illum[4];

bool ai_ext_launch(uint16_t def, uint16_t launcher, uint16_t target, const int32_t pos[3], int32_t speed,
                   int16_t heading, int16_t pitch)
{
    int32_t v[9] = {def, launcher, target, pos[0], pos[1], pos[2], speed, heading, pitch};
    logc(1, 9, v);
    return true;
}
void ai_ext_threat_lock(uint16_t def, int delta)
{
    unsigned i = exe_u8(exe_dsa((uint16_t)(def + 6)));
    if (i < 4) {
        s_lock[i] = (int16_t)(s_lock[i] + delta);
        if (s_lock[i] < 0) s_lock[i] = 0;
    }
}
void ai_ext_threat_illuminate(uint16_t def)
{
    unsigned i = exe_u8(exe_dsa(def));
    if (i < 4) s_illum[i] = 1;
}
void ai_ext_clock_tick(uint16_t s) { (void)s; }
int ai_ext_threat_locks(int k) { return s_lock[k & 3]; }
bool ai_ext_threat_illuminated(int k) { return s_illum[k & 3]; }
void ai_ext_explosion(const int32_t pos[3], int kind, int flag, uint16_t obj)
{
    int32_t v[6] = {pos[0], pos[1], pos[2], kind, flag, obj};
    logc(2, 6, v);
}
void ai_ext_smoke(const int32_t pos[3], int kind)
{
    int32_t v[4] = {pos[0], pos[1], pos[2], kind};
    logc(3, 4, v);
}
void ai_ext_crater(int32_t x, int32_t z)
{
    int32_t v[2] = {x, z};
    logc(4, 2, v);
}
void ai_ext_ground_kill(uint16_t obj)
{
    int32_t v[1] = {obj};
    logc(5, 1, v);
}
void ai_ext_message(const char *text)
{
    int32_t v[1] = {(int32_t)strlen(text)};
    logc(6, 1, v);
}
void ai_ext_launch_sound(uint16_t def)
{
    int32_t v[1] = {def};
    logc(7, 1, v);
}
void ai_ext_sfx(int id)
{
    int32_t v[1] = {id};
    logc(8, 1, v);
}

int shim_init(const char *gamedir)
{
    if (exe_load(gamedir) != 0) return -1;
    if (fx_init() != 0) return -2;
    return 0;
}

static uint16_t test_off(uint16_t id) { return (uint16_t)(0x100 + (id - 1) * 0x50); }
void shim_setup(int n)
{
    g_ai_obj_off = test_off;
    s_n = n;
    memset(s_robj, 0, sizeof s_robj);
    for (int i = 0; i <= MAXOBJ; i++) s_map[i] = i && i <= n ? &s_robj[i] : NULL;
    ai_test_setup(s_map, n);
    s_nlog = 0;
    memset(s_lock, 0, sizeof s_lock);
    memset(s_illum, 0, sizeof s_illum);
}
/* desc flags x y z yaw pitch roll */
void shim_obj(int id, const int32_t *v)
{
    robj *o = &s_robj[id];
    o->desc = (uint16_t)v[0], o->flags = (uint16_t)v[1];
    o->x = v[2], o->y = v[3], o->z = v[4];
    o->yaw = (int16_t)v[5], o->pitch = (int16_t)v[6], o->roll = (int16_t)v[7];
}
void shim_get_obj(int id, int32_t *v)
{
    robj *o = &s_robj[id];
    v[0] = o->desc, v[1] = o->flags, v[2] = o->x, v[3] = o->y, v[4] = o->z, v[5] = o->yaw, v[6] = o->pitch,
    v[7] = o->roll;
}
void shim_brain(int id, const uint8_t *b) { ai_test_set_brain((uint16_t)id, b); }
const uint8_t *shim_get_brain(int id) { return ai_brain((uint16_t)id); }
int shim_script(const uint8_t *b, int len) { return ai_test_add_script(b, len); }

/* env: clock sec dt view target target_prev camx camz jam_a jam_b flare chaff pspeed detail weather */
void shim_env(const int32_t *v)
{
    ai_env *e = &g_ai_env;
    e->clock = (uint32_t)v[0], e->clock_sec = (uint16_t)v[1], e->frame_dt = (int16_t)v[2];
    e->view_mode = v[3], e->target = (uint16_t)v[4], e->target_prev = (uint16_t)v[5];
    e->cam_x = v[6], e->cam_z = v[7], e->jammer_a = v[8], e->jammer_b = v[9];
    e->flare_until = (uint16_t)v[10], e->chaff_until = (uint16_t)v[11];
    e->player_speed = v[12], e->detail = v[13], e->weather = v[14];
}
/* mission: tier year bounds[4] nfriends friends[5] slots[5] */
void shim_mission(const int32_t *v)
{
    g_mis.tier = v[0], g_mis.year = v[1];
    for (int i = 0; i < 4; i++) g_mis.bounds[i] = v[2 + i];
    g_mis.nfriends = v[6];
    for (int i = 0; i < 5; i++) g_mis.friends[i] = (uint16_t)v[7 + i];
    for (int i = 0; i < 5; i++) g_mis.slot_obj[i] = (uint16_t)v[12 + i];
    g_mis.nairfields = 0;
}
void shim_globals(int alertness, const uint8_t *dp, const uint8_t *dother, int e35f)
{
    ai_test_set_globals(alertness, dp, dother, e35f != 0);
}
void shim_detection(int alert, int tracked, const int32_t *last, int nd, int ni)
{
    ai_test_set_detection(alert, tracked, last, (uint16_t)nd, (uint16_t)ni);
}
void shim_seed(int s) { rng_seed((uint16_t)s); }
int shim_get_seed(void) { return rng_get_seed(); }
void shim_threats(const int32_t *lock, const int32_t *illum)
{
    for (int i = 0; i < 4; i++) s_lock[i] = (int16_t)lock[i], s_illum[i] = (uint8_t)illum[i];
}
void shim_get_threats(int32_t *v)
{
    for (int i = 0; i < 4; i++) v[i] = s_lock[i], v[4 + i] = s_illum[i];
}

void shim_load(int id) { ai_test_load((uint16_t)id); }
void shim_store(int id) { ai_test_store((uint16_t)id); }
void shim_think(void) { ai_test_think(); }
void shim_behaviour(int ev) { ai_test_behaviour(ev); }
const uint8_t *shim_ds(void) { return ai_test_ds(); }
int shim_dt(void) { return ai_test_dt(); }
int shim_delay(void) { return ai_test_delay(); }
int shim_alertness(void) { return ai_test_alertness(); }
int shim_nlog(void) { return s_nlog; }
void shim_log(int i, int32_t *v) { memcpy(v, s_log[i], sizeof s_log[0]); }
void shim_clear_log(void) { s_nlog = 0; }
void shim_tick(void) { ai_scheduler_tick(); }
void shim_detect(void) { ai_detection_update(); }
void shim_intercept(void)
{
    ai_intercept_dispatch();
    /* the game clears DS:0118 / 011a (g_game.target / target_prev) */
    if (g_ai_target_cleared) g_ai_env.target = 0, g_ai_target_cleared = false;
    if (g_ai_target_prev_cleared) g_ai_env.target_prev = 0, g_ai_target_prev_cleared = false;
}
int shim_wake_list(void) { return ai_wake_list(); }
void shim_set_wake_list(int h) { ai_test_set_wake_list((uint16_t)h); }
int shim_player_detected(void) { return g_ai_player_detected; }
void shim_set_player_detected(int v) { g_ai_player_detected = v != 0; }

/* aimath */
int shim_bearing(int32_t fx, int32_t fz, int32_t tx, int32_t tz) { return am_bearing(fx, fz, tx, tz); }
int shim_pitch(const int32_t *f, const int32_t *t) { return am_pitch(f, t); }
int shim_approach(int c, int t, int s) { return am_approach((int16_t)c, (int16_t)t, (int16_t)s); }
void shim_move(int32_t *p, int32_t d, int pitch, int yaw) { am_move(p, d, (int16_t)pitch, (int16_t)yaw); }
int shim_isqrt(uint32_t v) { return am_isqrt(v); }
int shim_norm(int a) { return am_norm((int16_t)a); }

/* airfields: n records of {obj, x, y, z}; builds the landing scripts, returns the first index */
int shim_airfields(int n, const int32_t *v)
{
    g_mis.nairfields = n;
    for (int i = 0; i < n && i < MIS_AIRFIELDS; i++) {
        g_mis.airfield[i].obj = (uint16_t)v[4 * i];
        for (int k = 0; k < 3; k++) g_mis.airfield[i].pos[k] = v[4 * i + 1 + k];
    }
    return ai_test_airfield_scripts();
}
void shim_env_clock(int32_t clk, int sec, int dt)
{
    g_ai_env.clock = (uint32_t)clk, g_ai_env.clock_sec = (uint16_t)sec, g_ai_env.frame_dt = (int16_t)dt;
}
void shim_obj_pos(int id, int32_t x, int32_t y, int32_t z) { s_robj[id].x = x, s_robj[id].y = y, s_robj[id].z = z; }
int shim_script_len(int idx) { return ai_test_script_len(idx); }
const uint8_t *shim_script_bytes(int idx) { return ai_test_script(idx); }

extern void (*g_ai_trace)(int obj, int state);
static char s_trace[4096];
static void trace_cb(int obj, int state)
{
    size_t n = strlen(s_trace);
    if (n < sizeof s_trace - 16) snprintf(s_trace + n, sizeof s_trace - n, "%d:%x ", obj, state);
}
const char *shim_trace(int on)
{
    g_ai_trace = on ? trace_cb : NULL;
    static char out[4096];
    strcpy(out, s_trace);
    s_trace[0] = 0;
    return out;
}
