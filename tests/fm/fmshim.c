/* ctypes shim around src/fm.c for the emulator trace tests (tests/fm/fmtrace.py).
 * Built with -DFM_TEST as libfmshim.so by tests/fm/run.sh. */
#include <string.h>

#include "exe.h"
#include "fixmath.h"
#include "fm.h"
#include "rng.h"

static fm_t g;
static fm_hit g_hit;
static int g_hit_id;
static int32_t g_rwa = 0x7fffffff, g_rwb = 0x7fffffff;
static int g_home;
static int g_calls[8];

static int hk_collide(void *u, const int32_t pos[3], int32_t gear, fm_hit *h)
{
    g_calls[0]++;
    *h = g_hit;
    return g_hit_id;
}
static int32_t hk_rwa(void *u) { g_calls[1]++; return g_rwa; }
static int32_t hk_rwb(void *u) { g_calls[2]++; return g_rwb; }
static int hk_home(void *u) { g_calls[3]++; return g_home; }
static void hk_msg(void *u, int off, int s) { g_calls[4]++; }
static void hk_sfx(void *u, int w) { g_calls[5]++; }

int shim_init(const char *gamedir)
{
    if (exe_load(gamedir) != 0) return -1;
    if (fx_init() != 0) return -2;
    return 0;
}

fm_t *shim_fm(void)
{
    g.hooks.collide = hk_collide;
    g.hooks.runway_a = hk_rwa;
    g.hooks.runway_b = hk_rwb;
    g.hooks.near_home = hk_home;
    g.hooks.message = hk_msg;
    g.hooks.sfx = hk_sfx;
    return &g;
}
int shim_sizeof(void) { return (int)sizeof(fm_t); }
uint8_t *shim_block(void) { return g.b; }
uint8_t *shim_obj(void) { return g.obj; }
uint8_t *shim_fme(void) { return g.fme; }
int *shim_calls(void) { return g_calls; }

void shim_set_hit(int id, int flags, const int32_t *v /* x y z x0 x1 top z0 z1 hx hy hz */)
{
    g_hit_id = id;
    g_hit.id = (int16_t)id;
    g_hit.flags = (uint16_t)flags;
    g_hit.x = v[0], g_hit.y = v[1], g_hit.z = v[2];
    g_hit.x0 = v[3], g_hit.x1 = v[4], g_hit.top = v[5], g_hit.z0 = v[6], g_hit.z1 = v[7];
    g_hit.hit[0] = v[8], g_hit.hit[1] = v[9], g_hit.hit[2] = v[10];
}
void shim_set_world(int32_t rwa, int32_t rwb, int home)
{
    g_rwa = rwa;
    g_rwb = rwb;
    g_home = home;
}
void shim_seed(int s) { rng_seed((uint16_t)s); }
int shim_get_seed(void) { return rng_get_seed(); }

int shim_init_fm(const uint8_t *fmd, const uint8_t *fme, int gear, int extra)
{
    shim_fm();
    return fm_init(&g, fmd, FM_BLOCK_SIZE, fme, FM_FME_SIZE, (uint16_t)gear, (int16_t)extra);
}
int32_t shim_call(int off, int32_t a0, int32_t a1, int32_t a2, int32_t a3)
{
    int32_t a[4] = {a0, a1, a2, a3};
    shim_fm();
    return fm_test_call(&g, off, a);
}
