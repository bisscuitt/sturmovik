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
#define OBJ_QUEUED 0x0008   /* in this frame's draw list or the view cache */
#define OBJ_SKIPONCE 0x0040 /* failed the distance/band test: skipped at its next test */
#define OBJ_PARTIAL 0x0080  /* crossed a frustum plane: next test skips the frustum, clips all */
#define OBJ_GEAR 0x4000   /* port-only: player Su-25 with gear down (FM +0x1a6), see su25 hook */

#define OBJ_GROUP 0x0020

typedef struct robj {
    uint16_t desc;            /* +0 descriptor (DS offset) */
    uint16_t flags;           /* +2 */
    struct robj *next;        /* +4 list link */
    int32_t x, y, z;          /* +6/+a/+e raw */
    int16_t yaw, pitch, roll; /* +12/14/16 */
    /* group objects (flag 0x20, 0x24 bytes): children +18, parent +22 and the visibility cached
     * per frame by cull_object_list / group_visibility 1ec0:445e (+1a clip or 0xff, +1c frame) */
    struct robj *child, *parent;
    uint8_t gvis;
    uint32_t gframe;          /* frame + 1, 0 = none */
} robj;

/* The render context (DS:cd2e, alloc_render_context 1068:154e): the frame counter, the
 * time-slicing stride (each frame tests every stride-th object of the camera cell and global
 * list and every stride-th neighbour cell) and the cache of last frame's draw list (re-tested
 * every frame without the band test). Tracked objects (DS:b27c) are tested for 8 frames. */
#define RVIEW_CAP 50
typedef struct {
    uint32_t frame;           /* +2 */
    bool cacheflag;           /* +0x10: cached objects are flagged only during the frame, and no
                               * skip-once / partial flags (0 in the game's context) */
    bool img_on;              /* +0x58: image cache */
    int img_age, img_angle;   /* +0x54, +0x56 */
    int stride;               /* +6 */
    int stride_saved;         /* DS:0102 */
    int cap;                  /* +8 */
    int n;                    /* +a */
    struct robj *ent[RVIEW_CAP], *parent[RVIEW_CAP]; /* +c: 6-byte entries {obj, image, parent} */
    struct rimage *img[RVIEW_CAP];
    struct robj *tracked[5];  /* DS:b27c */
    uint8_t ttl[5];           /* DS:b286 */
} rview;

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
    rview view;               /* the game's one render context */
} rworld;

/* Build from a list of objects (in insertion order). Objects are copied. */
void rworld_init(rworld *w, int32_t size_x, int32_t size_z);
robj *rworld_add(rworld *w, uint16_t desc, int32_t x, int32_t y, int32_t z, int yaw, bool global);
void rworld_build(rworld *w);
/* group_begin 1ec0:4e6c / group_end 4efa (populated groups: mission.c group index): the group
 * object joins the grid like any object, its children are tested only when it is visible.
 * Add children with rworld_add_child; rworld_group_end computes the descriptor (DS:ef60..). */
#define RW_MAX_GROUPS 43 /* group_begin fails when the near heap is full: later groups' members
                          * are plain objects */
robj *rworld_group_begin(rworld *w);
robj *rworld_add_child(rworld *w, robj *group, uint16_t desc, int32_t x, int32_t y, int32_t z, int yaw);
void rworld_group_end(rworld *w, robj *group);
void rworld_free(rworld *w);
/* alloc_render_context 1ec0:4142 (cache flag, stride, cache size, images, image age, angle):
 * the game uses (0, 8, 50, 1, 25, 16), the title (1, 1, 0, 1, 25, 80); rworld_init sets
 * (1, 1, 0, 0, 25, 16): every object tested, nothing kept between frames */
void rworld_set_context(rworld *w, bool cacheflag, int stride, int cap, bool img, int age, int angle);
/* set_view_mode 1068:1593: view_flush_cache 1ec0:5675 and one frame at stride 1 */
void render_view_switch(rworld *w);
/* tracked_object_add 1ec0:3c1e: test o every frame for the next 8 frames (new objects) */
void render_track(rworld *w, robj *o);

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

/* Detail level (menu LOW/MEDIUM/HIGH = 0/1/2, DS:e666), see render.c "detail":
 * render_detail_startup once with the configured level (the config's set_detail_level and the
 * models' loading), render_set_detail at mission start (after rworld_build: the grid's neighbour
 * lists use the distances from before) and for an in-flight change (set_detail_level +
 * apply_detail_level on the world's objects; nothing is rebuilt) */
void render_detail_startup(int detail);
void render_set_detail(rworld *w, int detail);
/* descriptor cull distance (+0xe) and near-LOD distance (+0x10) after detail scaling */
uint16_t render_cull_dist(uint16_t desc);
uint16_t render_lod_dist(uint16_t desc);

/* mission_init 1068:aad5 adds STARS (0x9e56, flags 0x201) and SPHERES (0x9a7c) to the global
 * list before the mission's objects; 38bf:04d0 sets the SPHERES cull distance to 9 (2500 units)
 * and its grid to 1024 units. apply_time_of_day 1068:ac81 shows STARS at evening/night with HIGH
 * detail (38bf:047e) and SPHERES from MEDIUM up (1068:ad2a -> 38bf:057e). */
void render_add_sky_objects(rworld *w, int tod, int detail, robj **stars, robj **spheres);
/* game_main 1068:1259..1296 before each render: SPHERES snaps to the camera on its 1024-unit
 * grid (38bf:0516), STARS takes the camera position (38bf:049d) */
void render_follow_camera(robj *stars, robj *spheres, const rcamera *c);
/* maybe_blink_lights_update 38bf:016e, once per frame before the camera (clock = DS:e67f):
 * runway lights, rotors, beacons and the radar dish angle */
void render_animate(uint32_t clock, int detail);
/* apply_time_of_day 1068:ac81 again (after every in-flight menu choice, 2d62:0b02) */
void render_sky_objects_update(robj *stars, robj *spheres, int tod, int detail);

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
    /* the original object's word at off >= 0x18 (the inline AI brain: +0x18 class, +0x24 ...)
     * for the 38bf pre-draw hooks; 0 without a brain */
    int16_t (*obj_word)(const robj *o, int off);
} render_hooks;
extern render_hooks g_render_hooks;

/* update_look_marker 1ec0:b2f0: screen position of the nose with the view turned by the look
 * angles (DS:d967/d96d), using the last render_view's projection; leaves the camera matrix as
 * the original does */
void render_look_marker(int yaw, int pitch, int *sx, int *sy);
/* maybe_rotate_vector_angles 1ec0:b174: camera angles with the look offsets applied */
void render_look_angles(int yaw, int pitch, int roll, int look_yaw, int look_pitch, int *oy, int *op, int *oroll);

/* render_view: horizon + all visible objects into fb (palette indices). */
void render_view(framebuffer *fb, rworld *w, const rcamera *cam, rstats *st);
/* one-shot: when set, the next render_view copies fb->pixels here after the objects are drawn
 * and before the post hook (the 3D-only picture the modern compositor compares against) */
extern uint8_t *g_render_snapshot;

/* ------------------------------------------------------------------ modern pass (render_hd.c)
 * A second, side-effect-free rendering of the same world for the optional modern display
 * (higher resolution, wider aspect, longer view distance, interpolated frames). It never touches
 * the objects' flags, the view cache, the AI wake hook or the game RNG, so the simulation runs
 * exactly as with the original renderer alone. */
typedef struct {
    uint8_t *px;              /* target: (vw * scale) x (200 * scale), palette indices */
    int scale;                /* hi-res pixels per original pixel (1..8) */
    int vw;                   /* canvas width in original pixels (320 = 4:3, wider = widescreen) */
    double view;              /* view distance multiplier (cull and LOD distances) */
} rhd_target;
extern bool g_render_hd;      /* set while the modern pass draws (gameplay callbacks check it) */
/* record the frame's poses (objects of w, their render-time flags, the camera) for rhd_render;
 * call right after the frame's render_view, with the same flags (hidden subject) applied */
void rhd_capture(rworld *w, const rcamera *cam);
/* the next capture starts a new interpolation interval (view switch, teleport) */
void rhd_cut(void);
/* draw the captured frame into t; alpha in [0,1] interpolates from the previous capture (1 =
 * the last capture exactly). Returns the number of objects drawn. */
int rhd_render(const rhd_target *t, rworld *w, double alpha);

#endif
