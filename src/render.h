/* 3D renderer: port of render_view 1ec0:3e5a and friends (docs/re/subsystems.md §4).
 *
 * Units: object/camera positions are s32 "raw" = world units * 256 (8 fraction bits),
 * y is altitude, +x east, +z north. Angles in 1/8 degree (2880 per turn). */
#ifndef SU_RENDER_H
#define SU_RENDER_H
#include <stdbool.h>
#include <stdint.h>

#include "platform.h"

/* object flags (object +2) */
#define OBJ_ACTIVE 0x0001
#define OBJ_STATIC 0x0002
#define OBJ_SKYHIDE 0x0004
#define OBJ_QUEUED 0x0008
#define OBJ_GEAR 0x4000   /* port-only: player Su-25 with gear down (FM +0x1a6), see su25 hook */

typedef struct robj {
    uint16_t desc;            /* +0 descriptor (DS offset) */
    uint16_t flags;           /* +2 */
    struct robj *next;        /* +4 list link */
    int32_t x, y, z;          /* +6/+a/+e raw */
    int16_t yaw, pitch, roll; /* +12/14/16 */
} robj;

/* World (DS:00e2) with its 5x5 grid of 2^24-raw cells (world_build_grid 1ec0:b80a). */
#define RW_GRID_MAX 8
typedef struct {
    uint8_t ground, sky;      /* world +0 / +1 */
    int gw, gh;
    robj *cell[RW_GRID_MAX * RW_GRID_MAX];       /* cell object lists */
    int16_t *nbr[RW_GRID_MAX * RW_GRID_MAX];     /* neighbour cell index lists, -1 terminated */
    robj *global;             /* world +0xc: dynamic objects */
    robj *pool;               /* storage */
    int npool, cappool;
} rworld;

/* Build from a list of objects (in insertion order). Objects are copied. */
void rworld_init(rworld *w, int32_t size_x, int32_t size_z);
robj *rworld_add(rworld *w, uint16_t desc, int32_t x, int32_t y, int32_t z, int yaw, bool global);
void rworld_build(rworld *w);
void rworld_free(rworld *w);

typedef struct {
    int32_t x, y, z;          /* raw */
    int yaw, pitch, roll;
    int vx, vy, vw, vh;       /* viewport (gfx_set_clip) */
    int zoom;                 /* focal length 2^zoom */
} rcamera;

typedef struct {
    int objects_drawn;
    int faces_drawn;
} rstats;

/* Detail level (menu LOW/MEDIUM/HIGH = 0/1/2, DS:e666): cull distances via desc_init_lod 5aa7
 * with DS:06ef = 0x7f/0xff, and below HIGH the 38 built-in descriptors (3bed:0122) lose their
 * near LOD (38bf:05a0). Call before rworld_build. */
void render_set_detail(int detail);
/* descriptor cull distance (+0xe) and near-LOD distance (+0x10) after detail scaling */
uint16_t render_cull_dist(uint16_t desc);
uint16_t render_lod_dist(uint16_t desc);

/* called for every object queued for drawing (the original wakes its AI brain there:
 * 1ec0:42ff / 6dfc -> ai_wake_object 1068:454a); NULL = none */
extern void (*g_render_drawn)(const robj *o);
/* Gameplay hooks (weapons.c), all optional:
 *   predraw  before an object is drawn (the model pre-draw hooks: flare 1068:95de, smoke 9c17)
 *   face_cb  type-4 faces: far callback offset `fn` at screen x, y (EXPLOSIO 1068:3c27)
 *   post     after all objects, with the draw list (target_designate_cb 1068:2d2f when DS:0114) */
struct drec;
typedef struct {
    void (*predraw)(const robj *o);
    void (*face_cb)(const robj *o, uint16_t fn, int sx, int sy);
    void (*post)(const struct drec *list);
} render_hooks;
extern render_hooks g_render_hooks;

/* render_view: horizon + all visible objects into fb (palette indices). */
void render_view(framebuffer *fb, rworld *w, const rcamera *cam, rstats *st);

#endif
