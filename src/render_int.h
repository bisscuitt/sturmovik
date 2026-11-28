/* Renderer internals shared between render.c (frame, culling, sort) and render_obj.c
 * (draw_object: vertex transform, draw tree, primitives). */
#ifndef SU_RENDER_INT_H
#define SU_RENDER_INT_H
#include "model.h"
#include "raster.h"
#include "render.h"

/* draw record (0x16 bytes in the original) */
typedef struct drec {
    const msub *model;        /* +0 */
    struct drec *next;        /* +2 */
    uint8_t clip;             /* +4 frustum planes the bounding sphere crosses (0 = inside) */
    uint8_t n;                /* +5 precision shift */
    int16_t vx, vy, vz;       /* +6/+8/+a view position (model units << n) */
    int32_t dist;             /* +c Manhattan distance, raw */
    robj *parent;             /* +12 */
    robj *obj;                /* +14 */
    const model *mdl;
} drec;

/* per-frame renderer state (the DS:de.. globals) */
typedef struct {
    raster rs;
    int16_t full[9];          /* DS:de66 world->camera (aspect-scaled rows) */
    int16_t noyaw[9];         /* DS:de78 pitch/roll only (aspect-scaled) */
    int16_t inv[9];           /* DS:de96 camera->world, unscaled */
    int32_t cam[3];
    int yaw, pitch, roll, zoom;
    int16_t cx, cy;           /* projection centre DS:d979/d97b */
    int16_t vw, vh;
    int16_t slope[4];         /* view+24/+28/+2c/+30 (Q14) */
    int32_t bmin_x[10], bmax_x[10], bmin_z[10], bmax_z[10]; /* 9958 band tables */
    bool sky_only;            /* DS:06a1 */
    bool long_proj;           /* DS:e023 */
    int faces;
} rstate;

extern rstate g_r;

/* during render_hooks callbacks: the record of the object being drawn (DS:e030), and the
 * projection of a 16.16 view-space point with its settings (world_to_screen 1ec0:591f) */
const drec *render_cur_rec(void);
void render_project(int32_t x, int32_t y, int32_t z, int *sx, int *sy);

/* draw_object 1ec0:c6fa */
void rdraw_object(drec *r);

/* matrix helpers (Q14, row-major) */
void rmat_from_angles(int16_t m[9], int yaw, int pitch, int roll); /* 453a */
void rmat_mul3(const int16_t t[9], int16_t m[9]);                  /* adbe: m = t*m */

#endif
