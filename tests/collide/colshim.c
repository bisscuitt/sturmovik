/* ctypes shim around src/collide.c for the emulator tests (tests/collide/coltest.py).
 * Built with -DCOLLIDE_TEST as libcolshim.so by tests/collide/run.sh. */
#include <string.h>

#include "collide.h"
#include "ealib.h"
#include "exe.h"
#include "fixmath.h"
#include "mission.h"
#include "rng.h"

int shim_init(const char *gamedir)
{
    if (exe_load(gamedir) != 0) return -1;
    if (fx_init() != 0) return -2;
    if (ea_open(gamedir) != 0) return -3;
    return 0;
}

/* load a world (+ mission) the way the 3D viewer does and build the collision world */
int shim_mission(const char *file, int year, int tier, int seed)
{
    mission_free();
    rng_seed((uint16_t)seed);
    if (!mission_load(file && *file ? file : NULL, year, tier)) return -1;
    return collide_init() ? 0 : -2;
}

int shim_count(void) { return collide_test_count(); }
int shim_nobj(void) { return g_mis.nobj; }
/* desc flags next child cls x y z yaw group */
void shim_obj(int h, int32_t *v)
{
    const collide_obj *o = collide_test_obj(h);
    v[0] = o->desc, v[1] = o->flags, v[2] = o->next, v[3] = o->child, v[4] = o->cls;
    v[5] = o->x, v[6] = o->y, v[7] = o->z, v[8] = o->yaw, v[9] = o->group;
}
const uint8_t *shim_gdesc(int i) { return collide_test_gdesc(i); }
int shim_cell(int i) { return collide_test_cell(i); }
int shim_global(void) { return collide_test_global(); }
const uint8_t *shim_grid(int which, int *len) { return collide_test_grid(which, len); }
void shim_set_pos(int h, int32_t x, int32_t y, int32_t z, int yaw) { collide_set_pos((uint16_t)h, x, y, z, yaw); }
void shim_set_flags(int h, int f) { collide_set_flags((uint16_t)h, (uint16_t)f); }

int shim_query(const int32_t *p0, const int32_t *p1, int32_t r, int32_t *out, int mask, int all, int terrain,
               int global, int friends, int exclude)
{
    collide_opts o = {(uint16_t)exclude, (uint16_t)mask, all != 0, terrain != 0, global != 0, friends != 0};
    return collide_segment(p0, p1, r, out, &o);
}

/* mission tables for the runway helpers */
int shim_nairbase(void) { return g_mis.nairbase; }
void shim_airbase(int i, int32_t *v) { v[0] = g_mis.airbase[i][0], v[1] = g_mis.airbase[i][1]; }
int shim_nairfield(void) { return g_mis.nairfields; }
void shim_airfield(int i, int32_t *v) { memcpy(v, g_mis.airfield[i].pos, 12); }
void shim_landing(int32_t *v) { memcpy(v, g_mis.landing, 12); }
void shim_start(int32_t *v) { memcpy(v, g_mis.start, 12); }
int shim_nfriends(void) { return g_mis.nfriends; }
int shim_friend(int i) { return g_mis.friends[i]; }
int32_t shim_airbase_dist(int32_t x, int32_t z) { return collide_airbase_dist(x, z); }
int32_t shim_airfield_dist(int32_t x, int32_t z) { return collide_airfield_dist(x, z); }
int shim_near_landing(int32_t x, int32_t z) { return collide_near_landing(x, z); }
