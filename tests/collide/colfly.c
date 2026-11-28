/* Closed-loop checks of the collision hooks with the flight model (tests/collide/run.sh fly):
 *   - parked at the mission start the Su-25 sits on a runway (runway hooks <= 0) and stays put;
 *   - a take-off and a short hop that settles back on the runway lands (status 1), the same hop
 *     flown away from every runway crashes (status 2);
 *   - parked on a landable (0x8000) object the FM takes its deck height as the ground;
 *   - flying into a tall non-landable object reports the object id (+0x2a0).
 * usage: colfly DATA_DIR   (COLFLY_TRACE=1 prints the flights, HOP="..." retunes the hop) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "collide.h"
#include "ealib.h"
#include "exe.h"
#include "fixmath.h"
#include "fm.h"
#include "mission.h"
#include "rng.h"

static uint8_t *g_fmd, *g_fme;
static size_t g_nfmd, g_nfme;
static int g_fail;

#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            printf("  FAIL: " __VA_ARGS__);                                                                            \
            printf("\n");                                                                                              \
            g_fail++;                                                                                                  \
        }                                                                                                              \
    } while (0)

static uint16_t su25_gear(void) { return exe_u16(exe_dsa(0x9ea0) + 0x28); }

static void fm_setup(fm_t *f, int32_t x, int32_t y, int32_t z, int heading)
{
    memset(f, 0, sizeof *f);
    fm_place(f, x, y, z, heading);
    if (fm_init(f, g_fmd, (int)g_nfmd, g_fme, (int)g_nfme, su25_gear(), 0) != 0) {
        fprintf(stderr, "fm_init failed\n");
        exit(2);
    }
    f->b[0x2b4] |= 4;
    f->b[0x2b4] &= 0xfd;
    int yi = g_mis.year % 3;
    f->world_max_x = (int32_t)exe_u32(exe_dsa((uint16_t)(0x1dfa + 4 * yi)));
    f->world_max_z = (int32_t)exe_u32(exe_dsa((uint16_t)(0x1e06 + 4 * yi)));
    for (int i = 0; i < 4; i++) f->stick_lim[i] = (int16_t)((i & 1) ? 110 : -110);
    f->mission_end = -1;
    f->stack_bp = 0xef30;
    f->clock = 0x1000;
    f->b[0x298] = 0x00, f->b[0x299] = 0x10; /* +0x298 = clock: first dt = 1 */
    collide_install_fm_hooks(f);
}

/* script: {frame, kind, a, b}: kind 'k' key a, 's' stick a b (6 ticks per frame, as --fly-script) */
typedef struct {
    int t;
    char kind;
    int a, b;
} cmd;

typedef struct {
    int status;    /* final */
    int land_t;    /* tick of the first 6/7 -> 1 transition, -1 */
    int crash_t;   /* tick of the first -> 2 transition */
    int airborne;  /* reached status 6 */
    int32_t maxy;
    int hit;       /* last non-zero, non -1 +0x2a0 */
} result;

static result fly(fm_t *f, const cmd *c, int nc, int ticks)
{
    result r = {fm_status(f), -1, -1, 0, 0, 0};
    int ci = 0, prev = fm_status(f);
    for (int t = 0; t < ticks; t++) {
        while (ci < nc && c[ci].t <= t) {
            if (c[ci].kind == 'k') fm_key(f, c[ci].a);
            else fm_set_stick(f, c[ci].a, c[ci].b);
            ci++;
        }
        int ret = fm_step(f, 6);
        if (ret && ret != -1) r.hit = ret;
        int s = fm_status(f);
        if (s == FM_FLYING) r.airborne = 1;
        if (s == FM_GROUND && (prev == FM_FLYING || prev == FM_STALLED) && r.land_t < 0) r.land_t = t;
        if (s == FM_CRASHED && prev != FM_CRASHED && r.crash_t < 0) r.crash_t = t;
        if (fm_y(f) > r.maxy) r.maxy = fm_y(f);
        prev = s;
        if (getenv("COLFLY_TRACE") && t % 10 == 0)
            printf("    %4d st %d y %5d pitch %4d roll %4d spd %3d climb %d\n", t, s, fm_y(f) >> 8, fm_pitch(f), fm_roll(f),
                   fm_speed_kts(f), fm_climb(f));
        if (s == FM_CRASHED) break;
    }
    r.status = fm_status(f);
    return r;
}

/* full throttle, rotate, a short hop, throttle back and let it settle */
static cmd k_hop[] = {
    {0, 'k', '5', 0}, {430, 's', 0, 40}, {440, 's', 0, 0}, {470, 'k', '1', 0}, {470, 's', 0, -30}, {480, 's', 0, 0},
};

static int32_t runway_min(fm_t *f)
{
    int32_t a = collide_runway_a(f), b = collide_runway_b(f);
    return a < b ? a : b;
}

static void mission_checks(const char *file, int year)
{
    mission_free();
    rng_seed(4321);
    if (!mission_load(file, year, 1) || !collide_init()) {
        printf("%s: load failed\n", file);
        g_fail++;
        return;
    }
    printf("%s year %d: start %d,%d heading %d, %d airbases, %d airfields\n", file, year, g_mis.start[0] >> 8,
           g_mis.start[2] >> 8, g_mis.start_heading, g_mis.nairbase, g_mis.nairfields);
    fm_t f;
    /* 1. parked at the start */
    fm_setup(&f, g_mis.start[0], su25_gear(), g_mis.start[2], g_mis.start_heading);
    int32_t rw = runway_min(&f);
    printf("  parked: runway distance %d (a %d, b %d), near home %d\n", rw, collide_runway_a(&f), collide_runway_b(&f),
           collide_near_home(&f));
    CHECK(rw <= 0, "the start position is not on a runway");
    result r = fly(&f, NULL, 0, 300);
    CHECK(r.status == FM_GROUND && !r.airborne, "parked aircraft: status %d", r.status);
    /* 2. hop on the runway, then the same hop away from every runway */
    fm_setup(&f, g_mis.start[0], su25_gear(), g_mis.start[2], g_mis.start_heading);
    r = fly(&f, k_hop, (int)(sizeof k_hop / sizeof *k_hop), 1500);
    printf("  hop on the runway: airborne %d, max alt %d, landed at %d, crashed at %d, status %d, runway %d\n",
           r.airborne, r.maxy >> 8, r.land_t, r.crash_t, r.status, runway_min(&f));
    CHECK(r.airborne && r.land_t >= 0 && r.status == FM_GROUND, "hop on the runway did not land");
    int32_t off[4][2] = {{0x400000, 0}, {-0x400000, 0}, {0, 0x800000}, {0x800000, 0x800000}};
    int done = 0;
    for (int k = 0; k < 4 && !done; k++) {
        int32_t x = g_mis.start[0] + off[k][0], z = g_mis.start[2] + off[k][1];
        fm_setup(&f, x, su25_gear(), z, g_mis.start_heading);
        if (runway_min(&f) <= 0x10000) continue; /* need open country */
        int32_t pos[3] = {x, su25_gear(), z};
        fm_hit h;
        memset(&h, 0, sizeof h);
        if (collide_fm_point(&f, pos, su25_gear(), &h) > 0) continue; /* need a clear field */
        r = fly(&f, k_hop, (int)(sizeof k_hop / sizeof *k_hop), 1500);
        printf("  hop off-runway at %d,%d: airborne %d, landed at %d, crashed at %d (hit %d), status %d\n", x >> 8, z >> 8,
               r.airborne, r.land_t, r.crash_t, r.hit, r.status);
        CHECK(r.airborne && r.crash_t >= 0 && r.status == FM_CRASHED, "off-runway touchdown did not crash");
        done = 1;
    }
    CHECK(done, "no open field found for the off-runway hop");
    /* 3. landable objects: parked on the deck, the ground height is the deck top */
    int ndeck = 0, nok = 0;
    for (int i = 0; i < g_mis.nobj && ndeck < 6; i++) {
        uint16_t fl = collide_flags((uint16_t)(i + 1));
        if ((fl & 0x8101) != 0x8101 || g_mis.obj[i].global) continue;
        const mis_obj *o = &g_mis.obj[i];
        int32_t top = (int32_t)exe_u32(exe_dsa((uint16_t)(o->desc + 0x38)));
        int32_t y = o->y + top + su25_gear();
        int32_t pos[3] = {o->x, y, o->z};
        fm_setup(&f, o->x, y, o->z, o->heading);
        fm_hit h;
        memset(&h, 0, sizeof h);
        int id = collide_fm_point(&f, pos, su25_gear(), &h);
        if (id != i + 1) continue; /* another object first (e.g. a group neighbour) */
        ndeck++;
        r = fly(&f, NULL, 0, 100);
        int ok = r.status == FM_GROUND && fm_ground_height(&f) == ((o->y + top) >> 8) && fm_y(&f) == y;
        nok += ok;
        if (!ok || ndeck == 1)
            printf("  deck obj %d desc %04x at %d,%d,%d top %d: status %d ground %d y %d\n", i + 1, o->desc, o->x >> 8,
                   o->y >> 8, o->z >> 8, top >> 8, r.status, fm_ground_height(&f), fm_y(&f) >> 8);
    }
    printf("  landable decks: %d/%d hold the aircraft at their top\n", nok, ndeck);
    CHECK(ndeck == 0 || nok == ndeck, "landable deck");
    /* 4. a solid (non-landable) obstacle: flying into it reports the object */
    int nsolid = 0, nhit = 0;
    for (int i = 0; i < g_mis.nobj && nsolid < 6; i++) {
        uint16_t fl = collide_flags((uint16_t)(i + 1));
        const mis_obj *o = &g_mis.obj[i];
        if ((fl & 0x8101) != 0x101 || o->global) continue;
        if ((fl & 0x820) == 0x800 && (exe_u8(exe_dsa((uint16_t)(o->cls + 0x16))) & 4)) continue; /* brain: skipped */
        int32_t top = (int32_t)exe_u32(exe_dsa((uint16_t)(o->desc + 0x38)));
        if (top < 0x1000 || exe_u16(exe_dsa((uint16_t)(o->desc + 0x44)))) continue; /* tall, no height map */
        int32_t pos[3] = {o->x, o->y + top / 2 + 0x100, o->z};
        fm_setup(&f, o->x, su25_gear(), o->z, 0);
        fm_hit h;
        memset(&h, 0, sizeof h);
        int id = collide_fm_point(&f, pos, su25_gear(), &h);
        nsolid++;
        nhit += id == i + 1 && h.id == i + 1 && h.flags == fl;
    }
    printf("  solid obstacles: %d/%d found by the point query\n", nhit, nsolid);
    CHECK(nhit == nsolid, "solid obstacle");
}

int main(int argc, char **argv)
{
    const char *data = argc > 1 ? argv[1] : "su25";
    if (getenv("HOP")) { /* tuning: HOP="t,y t,y ..." overrides the stick moves */
        sscanf(getenv("HOP"), "%d %d %d %d %d %d %d %d", &k_hop[1].t, &k_hop[1].b, &k_hop[2].t, &k_hop[3].t, &k_hop[4].t,
               &k_hop[4].b, &k_hop[5].t, &k_hop[2].b);
        k_hop[3].t = k_hop[4].t;
    }
    if (exe_load(data) != 0 || fx_init() != 0 || ea_open(data) != 0) {
        fprintf(stderr, "colfly: cannot load the game data from %s\n", data);
        return 2;
    }
    g_fmd = ea_load("su25.fmd", &g_nfmd);
    g_fme = ea_load("su25.fme", &g_nfme);
    if (!g_fmd || !g_fme) return 2;
    const char *ms[] = {"recon.s", "ship.s", "bridge.s", "airport.s", "free.s", "tanks.s"};
    for (int i = 0; i < 6; i++) mission_checks(ms[i], i % 3);
    printf(g_fail ? "colfly: %d FAILED\n" : "colfly: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
