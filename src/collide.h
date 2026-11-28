/* Collision and surface queries: exact port of seg 32e6 (maybe_collision_init 0008 .. 0d11) and
 * the runway / home-base distance helpers 1068:78ce, 7c52, 7d7e and 7cdb that the flight model
 * calls (docs/re/subsystems.md sec. 5 "Obstacles" / sec. 6).
 *
 * The collision world mirrors the original object memory: the objects of g_mis (id = index + 1)
 * with their runtime flags (object +2), plus the group objects that populate (1068:8fa5,
 * group_begin 1ec0:4e6c / group_end 4efa) wraps around populated groups. Top-level objects are
 * binned into the world grid like world_build_grid 1ec0:b80a (5x5 cells of 2^24 raw), and two
 * quadtrees are built over it as maybe_collision_alloc_grid 32e6:001d does: objects with flag
 * 0x1000 (grid DS:e696, AI vehicle obstacles) and 0x100 (grid DS:e698, the FM and projectiles).
 *
 * Positions are raw (file units << 8, y = altitude). All arithmetic mirrors the 16/32-bit
 * original, including its quirks (see collide.c). */
#ifndef SU_COLLIDE_H
#define SU_COLLIDE_H
#include <stdbool.h>
#include <stdint.h>

#include "fm.h"

/* Build the collision world from g_mis (call after mission_init / mission_load; again for a new
 * mission). Returns false if the original would have stopped with a fatal error (grid pool
 * overflow); queries then find nothing. */
bool collide_init(void);
void collide_free(void);

/* runtime changes of mission objects (id = g_mis index + 1) */
void collide_set_dead(uint16_t obj_id, bool dead); /* clears / sets the active flag 1 */
void collide_set_flags(uint16_t obj_id, uint16_t flags);
uint16_t collide_flags(uint16_t obj_id);
void collide_set_desc(uint16_t obj_id, uint16_t desc); /* e.g. a wreck model */
void collide_set_class(uint16_t obj_id, uint16_t cls); /* brain word 0 (wreck class 0x1d74) */
void collide_set_pos(uint16_t obj_id, int32_t x, int32_t y, int32_t z, int heading);

/* maybe_collide_segment_world 32e6:014e (Pascal far, 13 words). */
typedef struct {
    uint16_t exclude;  /* [bp+1e] DS:e6a4: object id never returned (0 = none) */
    uint16_t mask;     /* [bp+e]: 0x100 or 0x1000 (selects the grid; |1 = must be active) */
    bool all;          /* [bp+c] DS:e6d8: also targetable brain objects (vehicles, aircraft) */
    bool terrain;      /* [bp+a]: the ground plane y = 0 (returns -1) */
    bool global;       /* [bp+8]: the world's global list (DS:00ee) */
    bool friends;      /* [bp+6]: the friendly brains DS:e353 (no flag / exclude checks) */
} collide_opts;

/* Segment p0 -> p1 with half-size `radius` against the objects and the ground. Returns the
 * object id hit, -1 for the ground, 0 for nothing. hit (may be NULL) receives the entry point
 * whenever the original writes it (also for rejected candidates, so it is only meaningful when
 * the result is != 0). An unknown mask stops the original (fatal 0x31): returns 0 here. */
int collide_segment(const int32_t p0[3], const int32_t p1[3], int32_t radius, int32_t hit[3],
                    const collide_opts *o);

/* fm_hooks (user = the fm_t *): the FM's surface query 34b6:2edf -> 32e6:014e(player, pos, pos,
 * gear, &hit, 0x100, 0, 1, 0, 0), and 1068:7d7e / 7c52 / 7cdb at the player's position. */
int collide_fm_point(void *user, const int32_t pos[3], int32_t gear, fm_hit *h);
int32_t collide_runway_a(void *user); /* 1068:7d7e: nearest airbase (DS:b4d0) runway box */
int32_t collide_runway_b(void *user); /* 1068:7c52: nearest airfield (DS:e468) runway box */
int collide_near_home(void *user);    /* 1068:7cdb: within 2 x RUNWAY radius of the landing point */
/* sets user, collide, runway_a/b, near_home (leaves message/sfx alone) */
void collide_install_fm_hooks(fm_t *f);

/* the distance helpers at an arbitrary position (raw) */
int32_t collide_runway_box_dist(int32_t bx, int32_t bz, int32_t px, int32_t pz); /* 1068:78ce */
int32_t collide_airbase_dist(int32_t px, int32_t pz);                          /* 7d7e */
int32_t collide_airfield_dist(int32_t px, int32_t pz);                         /* 7c52 */
bool collide_near_landing(int32_t px, int32_t pz);                             /* 7cdb */

#ifdef COLLIDE_TEST
/* introspection for tests/collide (the emulator rebuilds the same object memory) */
typedef struct {
    uint16_t desc;      /* DS offset of the model descriptor; groups: 0 (see gdesc) */
    uint16_t flags;     /* object +2 */
    uint16_t next;      /* object +4 (handle, 0 = end) */
    uint16_t child;     /* group +0x18 (handle) */
    uint16_t cls;       /* class record (the brain copy's word 0 at +0x12 / +0x18) */
    int32_t x, y, z;    /* +6/+a/+e */
    int16_t yaw;        /* +0x12 */
    int16_t group;      /* group descriptor index, -1 */
} collide_obj;
int collide_test_count(void);                 /* handles 1..count (mission ids first, then groups) */
const collide_obj *collide_test_obj(int handle);
const uint8_t *collide_test_gdesc(int index); /* 0x4a-byte group descriptor */
uint16_t collide_test_cell(int i);            /* first object of grid cell i (row-major) */
uint16_t collide_test_global(void);           /* head of the global list */
const uint8_t *collide_test_grid(int which, int *len); /* 0: DS:e696 (0x1000), 1: DS:e698 (0x100) */
#endif

#endif
