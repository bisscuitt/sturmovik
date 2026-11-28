/* Renderer internals shared between render.c (frame, culling, sort) and render_obj.c
 * (draw_object: vertex transform, draw tree, primitives). */
#ifndef SU_RENDER_INT_H
#define SU_RENDER_INT_H
#include "model.h"
#include "raster.h"
#include "render.h"

/* image cache entry (far_alloc'd by draw_object c6fa, 0x1e-byte header): the visible faces and
 * the screen offsets of the vertices from the projected object centre, replayed while the camera
 * angles, zoom and the object stay put (987c), re-recorded otherwise (97f7) */
typedef struct rimage {
    uint32_t frame;           /* +0 render context frame */
    int16_t yaw, pitch, roll; /* +4/+6/+8 camera angles */
    int16_t zoom;             /* +a (+c/+e aspect: constant here) */
    uint16_t desc;            /* +18 */
    const msub *model;        /* +1a */
    int16_t n;                /* +1c precision shift */
    int nv, nf;
    int16_t off[MODEL_MAX_VERTS][2];
    int16_t face[MODEL_MAX_FACES + 1];
} rimage;

/* draw record (0x16 bytes in the original) */
typedef struct drec {
    const msub *model;        /* +0 */
    struct drec *next;        /* +2 */
    uint8_t clip;             /* +4 frustum planes the bounding sphere crosses (0 = inside) */
    uint8_t n;                /* +5 precision shift */
    int16_t vx, vy, vz;       /* +6/+8/+a view position (model units << n) */
    int32_t dist;             /* +c Manhattan distance, raw */
    rimage *img;              /* +10 cached image (from the view cache) */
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
    uint32_t frame;           /* render context +2 */
    const rview *view;
} rstate;

extern rstate g_r;

/* during render_hooks callbacks: the record of the object being drawn (DS:e030), and the
 * projection of a 16.16 view-space point with its settings (world_to_screen 1ec0:591f) */
const drec *render_cur_rec(void);
void render_project(int32_t x, int32_t y, int32_t z, int *sx, int *sy);
/* the plain project_vertex 8362 (never the long path) */
void render_project_plain(int32_t x, int32_t y, int32_t z, int *sx, int *sy);

/* draw_object 1ec0:c6fa (r->img: the record's image, replaced/freed as the original does) */
void rdraw_object(drec *r);

/* render_view's batch sort + merge (drawlist_sort c5f0 / drawlist_merge 3c5e), shared with the
 * modern pass; and the model pre-draw hooks of seg 38bf (render_predraw) */
void render_sort_merge(drec **batch, int n, drec **head, bool sort);
void render_predraw(const drec *r);

/* modern pass (render_hd.c): while g_render_hd is set, render_project / render_cur_rec answer
 * for the hi-res view so the gameplay draw callbacks (explosions) draw into it */
void rhd_project(int32_t x, int32_t y, int32_t z, int *sx, int *sy);
const drec *rhd_cur_rec(void);

/* matrix helpers (Q14, row-major) */
void rmat_from_angles(int16_t m[9], int yaw, int pitch, int roll); /* 453a */
void rmat_mul3(const int16_t t[9], int16_t m[9]);                  /* adbe: m = t*m */

#endif
