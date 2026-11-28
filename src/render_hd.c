/* render_hd.c: the modern renderer pass (Phase 4 "modern extras").
 *
 * The original renderer (render.c / render_obj.c / raster.c) keeps running unchanged at 320x200:
 * its picture is what the 2D layers (HUD, cockpit, menus) are drawn over and what the tests
 * compare, and its side effects (AI wake-up of drawn objects, the view cache, the explosion
 * callback's random numbers, the target designator) drive the game. This pass then draws the
 * same world again into a bigger buffer, side-effect free:
 *
 *  - resolution: an integer multiple `scale` of 320x200, with the projection, clipping and scan
 *    conversion in floating point (sub-pixel vertices, no 16-bit screen or view-space overflow);
 *  - widescreen: the canvas is `vw` original pixels wide (>= 320); a full-width 3D viewport is
 *    widened to the whole canvas with the same focal length, so the vertical field of view is
 *    kept and the horizontal one grows;
 *  - view distance: every descriptor's cull and near-LOD distance (desc +0xe/+0x10 after the
 *    detail scaling of desc_init_lod) is multiplied by `view`; every object of every grid cell is
 *    tested every frame (no stride-8 time slicing, no 50-entry view cache, no 3000-byte record
 *    buffer), so nothing pops in late and the draw list has no size limit; the SPHERES ground
 *    dots are tiled further out;
 *  - interpolation: rhd_capture() records every object's pose at the frame's render time,
 *    rhd_render(alpha < 1) draws the poses between the last two captures.
 *
 * Drawing order is the original's: the same batches (camera cell, other cells, global list),
 * the same comparator, quicksort and merge (render_sort_merge), the same draw trees and
 * reference-face side tests, the same pre-draw hooks. Face colours and fill patterns are the
 * original's; patterns are applied per hi-res pixel. */
#include "render_int.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exe.h"

bool g_render_hd;

#define DESC_STARS 0x9e56
#define DESC_SPHERES 0x9a7c
#define ASPECT_A (28493.0 / 32768.0) /* camera_build_matrix 6e18: row 1 scaled by 20/23 */
#define ANG2RAD (6.283185307179586 / 2880.0)
#define ZNEAR (1.0 / 64.0)           /* near plane, world units */
#define GUARD 2.0                    /* clip planes this many hi-res pixels outside the view */

static inline uint32_t D(uint16_t d) { return exe_dsa(d); }

/* ------------------------------------------------------------------ captured poses */
typedef struct {
    double x, y, z, yaw, pitch, roll;
    uint16_t flags, desc;
} rpose;

typedef struct {
    double x, y, z, yaw, pitch, roll;
} cpose;

static rpose *g_pcur, *g_pprev;
static int g_ncur, g_nprev, g_capcap;
static rcamera g_ccur, g_cprev;
static bool g_have_cur, g_have_prev, g_cut;
static const rworld *g_capw;

void rhd_cut(void) { g_cut = true; }

void rhd_capture(rworld *w, const rcamera *cam)
{
    int need = w->cappool > w->npool ? w->cappool : w->npool;
    if (need > g_capcap) {
        rpose *a = realloc(g_pcur, sizeof *a * (size_t)need), *b;
        if (!a) return;
        g_pcur = a;
        b = realloc(g_pprev, sizeof *b * (size_t)need);
        if (!b) return;
        g_pprev = b;
        g_capcap = need;
    }
    rpose *t = g_pprev;
    g_pprev = g_pcur;
    g_pcur = t;
    g_nprev = g_ncur;
    g_cprev = g_ccur;
    g_have_prev = g_have_cur && !g_cut && g_capw == w;
    g_cut = false;
    g_capw = w;
    for (int i = 0; i < w->npool; i++) {
        const robj *o = &w->pool[i];
        g_pcur[i] = (rpose){o->x, o->y, o->z, o->yaw, o->pitch, o->roll, o->flags, o->desc};
    }
    g_ncur = w->npool;
    g_ccur = *cam;
    g_have_cur = true;
}

static double angle_lerp(double a, double b, double t)
{
    double d = fmod(b - a, 2880.0);
    if (d >= 1440.0) d -= 2880.0;
    if (d < -1440.0) d += 2880.0;
    double r = a + d * t;
    return r < 0 ? r + 2880.0 : r >= 2880.0 ? r - 2880.0 : r;
}

#define JUMP (2000.0 * 256.0) /* raw Manhattan distance treated as a teleport (no interpolation) */

static void cam_pose(double a, cpose *c)
{
    const rcamera *k = &g_ccur, *p = &g_cprev;
    *c = (cpose){k->x, k->y, k->z, k->yaw, k->pitch, k->roll};
    if (a >= 1.0 || !g_have_prev || p->zoom != k->zoom || p->vh != k->vh || p->vw != k->vw) return;
    if (fabs((double)k->x - p->x) + fabs((double)k->y - p->y) + fabs((double)k->z - p->z) > JUMP) return;
    if (a < 0) a = 0;
    c->x = p->x + ((double)k->x - p->x) * a;
    c->y = p->y + ((double)k->y - p->y) * a;
    c->z = p->z + ((double)k->z - p->z) * a;
    c->yaw = angle_lerp(p->yaw, k->yaw, a);
    c->pitch = angle_lerp(p->pitch, k->pitch, a);
    c->roll = angle_lerp(p->roll, k->roll, a);
}

static void obj_pose(int i, double a, const cpose *cam, rpose *p)
{
    *p = g_pcur[i];
    if (p->desc == DESC_STARS) { /* 38bf:049d: STARS sits on the camera */
        p->x = cam->x, p->y = cam->y, p->z = cam->z;
        return;
    }
    if (p->desc == DESC_SPHERES) { /* 38bf:0516: SPHERES snaps to the camera on its grid */
        int sh = (int8_t)exe_u8(D(DESC_SPHERES) + 0xc);
        double half = 1 - sh >= 0 ? (double)(0x40000 >> (1 - sh)) : (double)0x40000 * (1 << (sh - 1));
        p->x = floor((cam->x + half) / 0x40000) * 0x40000;
        p->y = 0;
        p->z = floor((cam->z + half) / 0x40000) * 0x40000;
        return;
    }
    if (a >= 1.0 || !g_have_prev || i >= g_nprev) return;
    const rpose *q = &g_pprev[i];
    if (q->desc != p->desc || !(q->flags & OBJ_ACTIVE)) return;
    if (fabs(p->x - q->x) + fabs(p->y - q->y) + fabs(p->z - q->z) > JUMP) return;
    if (a < 0) a = 0;
    p->x = q->x + (p->x - q->x) * a;
    p->y = q->y + (p->y - q->y) * a;
    p->z = q->z + (p->z - q->z) * a;
    p->yaw = angle_lerp(q->yaw, p->yaw, a);
    p->pitch = angle_lerp(q->pitch, p->pitch, a);
    p->roll = angle_lerp(q->roll, p->roll, a);
}

/* ------------------------------------------------------------------ matrices (double) */
/* camera_matrices aff7: world->camera F and its pitch/roll-only part N (unscaled) */
static void cam_mats(double yaw, double pitch, double roll, double F[9], double N[9])
{
    double ny = -yaw * ANG2RAD, np = -pitch * ANG2RAD, nr = -roll * ANG2RAD;
    double cy = cos(ny), sy = sin(ny), cp = cos(np), sp = sin(np), cr = cos(nr), sr = sin(nr);
    double t1 = sp * cr, t2 = sp * sr;
    F[0] = t2 * sy + cy * cr, F[1] = cp * sr, F[2] = t2 * cy - sy * cr;
    F[3] = t1 * sy - cy * sr, F[4] = cp * cr, F[5] = t1 * cy + sy * sr;
    F[6] = sy * cp, F[7] = -sp, F[8] = cy * cp;
    N[0] = cr, N[1] = cp * sr, N[2] = t2;
    N[3] = -sr, N[4] = cp * cr, N[5] = t1;
    N[6] = 0, N[7] = -sp, N[8] = cp;
}

static void mul3(const double a[9], const double b[9], double r[9])
{
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
}

/* matrix_from_angles 453a = Ry * Rx * Rz (rmat_from_angles) */
static void obj_mat(double yaw, double pitch, double roll, double m[9])
{
    double c = cos(roll * ANG2RAD), s = sin(roll * ANG2RAD);
    double rz[9] = {c, s, 0, -s, c, 0, 0, 0, 1};
    c = cos(pitch * ANG2RAD), s = sin(pitch * ANG2RAD);
    double rx[9] = {1, 0, 0, 0, c, s, 0, -s, c};
    c = cos(yaw * ANG2RAD), s = sin(yaw * ANG2RAD);
    double ry[9] = {c, 0, -s, 0, 1, 0, s, 0, c};
    double t[9];
    mul3(rx, rz, t);
    mul3(ry, t, m);
}

/* ------------------------------------------------------------------ state */
typedef struct {
    drec d;                   /* model, next (sort/merge), dist, obj; vz/n for the callbacks */
    rpose p;
    double c[3];              /* view-space centre, world units (y aspect-scaled) */
    bool clip;
} hrec;

static struct {
    uint8_t *px;
    int stride, bw, bh, scale;
    int x0, y0, x1, y1;       /* viewport, inclusive */
    double cx, cy, fs;        /* projection centre and focal length (hi-res pixels) */
    double xl, xr, yt, yb;    /* guard-band clip planes */
    double F[9];              /* world -> camera, row 1 aspect-scaled */
    double Ft[9];             /* the same, unscaled */
    double cam[3];
    double view;
    bool sky_only;
    double pl[4][3], pn[4];   /* side planes (normal, length) for the sphere test */
    /* the object being drawn */
    const msub *m;
    hrec *rec;
    double V[MODEL_MAX_VERTS][3];
    uint8_t side[MODEL_MAX_FACES];
    int faces;
} X;

static hrec *g_recs;
static drec **g_bat;
static int g_nrecs, g_caprecs;

const drec *rhd_cur_rec(void) { return X.rec ? &X.rec->d : NULL; }

/* ------------------------------------------------------------------ scan conversion */
static void span_i(int a, int b, int y, uint16_t cw)
{
    if (y < X.y0 || y > X.y1) return;
    if (a < X.x0) a = X.x0;
    if (b > X.x1) b = X.x1;
    if (b < a) return;
    uint8_t col = (uint8_t)cw, pat = (uint8_t)(cw >> 8);
    uint8_t *row = X.px + (size_t)y * (size_t)X.stride;
    if (pat == 0xff) {
        memset(row + a, col, (size_t)(b - a + 1));
        return;
    }
    unsigned nib = (y & 1) ? pat >> 4 : pat & 0xf; /* MCGA pattern: even rows low nibble */
    for (int x = a; x <= b; x++)
        if (nib >> (x & 3) & 1) row[x] = col;
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

/* span between two real x positions: pixels whose centres lie inside, at least one */
static void span_f(double xl, double xr, int y, uint16_t cw)
{
    xl = clampd(xl, X.x0 - 4.0, X.x1 + 4.0);
    xr = clampd(xr, X.x0 - 4.0, X.x1 + 4.0);
    int a = (int)ceil(xl - 0.5), b = (int)ceil(xr - 0.5) - 1;
    if (b < a) a = b = (int)floor((xl + xr) * 0.5);
    span_i(a, b, y, cw);
}

/* convex polygon, vertices in hi-res pixel coordinates (pixel centres at +0.5). Features thinner
 * than a pixel keep at least one pixel per row and one row, as the original's spans do. */
static void hd_fill(const double *p, int n, uint16_t cw)
{
    if (n <= 0) return;
    double ymin = p[1], ymax = p[1], xmin = p[0], xmax = p[0];
    for (int i = 1; i < n; i++) {
        if (p[2 * i + 1] < ymin) ymin = p[2 * i + 1];
        if (p[2 * i + 1] > ymax) ymax = p[2 * i + 1];
        if (p[2 * i] < xmin) xmin = p[2 * i];
        if (p[2 * i] > xmax) xmax = p[2 * i];
    }
    if (ymax < X.y0 - 1 || ymin > X.y1 + 1 || xmax < X.x0 - 1 || xmin > X.x1 + 1) return;
    int r0 = (int)ceil(clampd(ymin, X.y0 - 4.0, X.y1 + 4.0) - 0.5);
    int r1 = (int)ceil(clampd(ymax, X.y0 - 4.0, X.y1 + 4.0) - 0.5) - 1;
    if (r1 < r0) {
        span_f(xmin, xmax, (int)floor((ymin + ymax) * 0.5), cw);
        return;
    }
    if (r0 < X.y0) r0 = X.y0;
    if (r1 > X.y1) r1 = X.y1;
    for (int y = r0; y <= r1; y++) {
        double yc = y + 0.5, xl = 1e30, xr = -1e30;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            double ya = p[2 * j + 1], yb = p[2 * i + 1], xa = p[2 * j], xb = p[2 * i];
            if ((yc < ya && yc < yb) || (yc > ya && yc > yb)) continue;
            double x0 = xa, x1 = xb;
            if (ya != yb) x0 = x1 = xa + (yc - ya) * (xb - xa) / (yb - ya);
            if (x0 < xl) xl = x0;
            if (x1 < xl) xl = x1;
            if (x0 > xr) xr = x0;
            if (x1 > xr) xr = x1;
        }
        if (xl <= xr) span_f(xl, xr, y, cw);
    }
}

static void hd_disc(double cx, double cy, double R, uint16_t cw)
{
    int r0 = (int)ceil(cy - R - 0.5), r1 = (int)ceil(cy + R - 0.5) - 1;
    if (r1 < r0) r0 = r1 = (int)floor(cy);
    for (int y = r0 < X.y0 ? X.y0 : r0; y <= r1 && y <= X.y1; y++) {
        double dy = y + 0.5 - cy, h = R * R - dy * dy;
        h = h > 0 ? sqrt(h) : 0;
        span_f(cx - h, cx + h, y, cw);
    }
}

/* ------------------------------------------------------------------ clipping and projection */
static double plane(int k, const double *v)
{
    switch (k) {
    case 0: return v[2] - ZNEAR;
    case 1: return X.fs * v[0] - (X.xl - X.cx) * v[2];
    case 2: return -X.fs * v[0] + (X.xr - X.cx) * v[2];
    case 3: return -X.fs * v[1] + (X.cy - X.yt) * v[2];
    default: return X.fs * v[1] - (X.cy - X.yb) * v[2];
    }
}

#define CMAX 48
static int clip_poly(double (*in)[3], int n, double (*tmp)[3])
{
    double (*a)[3] = in, (*b)[3] = tmp;
    for (int k = 0; k < 5 && n > 0; k++) {
        int m = 0;
        bool any = false;
        for (int i = 0; i < n; i++)
            if (plane(k, a[i]) < 0) { any = true; break; }
        if (!any) continue;
        for (int i = 0; i < n && m < CMAX - 1; i++) {
            const double *p = a[(i + n - 1) % n], *c = a[i];
            double dp = plane(k, p), dc = plane(k, c);
            if ((dp >= 0) != (dc >= 0)) {
                double t = dp / (dp - dc);
                for (int q = 0; q < 3; q++) b[m][q] = p[q] + (c[q] - p[q]) * t;
                m++;
            }
            if (dc >= 0 && m < CMAX) memcpy(b[m++], c, sizeof b[0]);
        }
        double (*s)[3] = a;
        a = b;
        b = s;
        n = m;
    }
    if (a != in) memcpy(in, a, sizeof in[0] * (size_t)n);
    return n;
}

static bool clip_seg(double *p, double *q)
{
    double t0 = 0, t1 = 1, P[3], Q[3];
    memcpy(P, p, sizeof P);
    memcpy(Q, q, sizeof Q);
    for (int k = 0; k < 5; k++) {
        double dp = plane(k, P), dq = plane(k, Q);
        if (dp < 0 && dq < 0) return false;
        if (dp >= 0 && dq >= 0) continue;
        double t = dp / (dp - dq);
        if (dp < 0) { if (t > t0) t0 = t; }
        else if (t < t1) t1 = t;
    }
    if (t0 > t1) return false;
    for (int i = 0; i < 3; i++) {
        p[i] = P[i] + (Q[i] - P[i]) * t0;
        q[i] = P[i] + (Q[i] - P[i]) * t1;
    }
    return true;
}

static void proj(const double *v, double *sx, double *sy)
{
    *sx = X.cx + X.fs * v[0] / v[2];
    *sy = X.cy - X.fs * v[1] / v[2];
}

void rhd_project(int32_t x, int32_t y, int32_t z, int *sx, int *sy)
{
    if (z <= 0) {
        *sx = *sy = 10000;
        return;
    }
    double u = X.fs * (double)x / (double)z, v = X.fs * (double)y / (double)z;
    *sx = g_r.cx + (int)lround(clampd(u, -30000, 30000));
    *sy = g_r.cy - (int)lround(clampd(v, -30000, 30000));
}

/* ------------------------------------------------------------------ models */
/* model-space vertices as the transform builds them: the compiled (PNT) path adds the CSD digits
 * of each vertex to its link vertex (digits above e069 folded as model_compile does), the
 * interpretive path takes the vertex (s8 with header flag 4) */
static float (*hverts(const msub *cm))[3]
{
    msub *m = (msub *)cm;
    if (m->hv) return m->hv;
    m->hv = calloc((size_t)(m->nv ? m->nv : 1), sizeof *m->hv);
    if (!m->hv) return NULL;
    for (int i = 0; i < m->nv; i++)
        for (int a = 0; a < 3; a++) {
            if (m->flags & 2) {
                int l = m->link[i];
                double v = (l == 0xff || l >= i) ? 0.0 : m->hv[l][a];
                for (int k = 0; k < 16; k++) v += m->dig[i][a][k] * (double)(1 << k);
                m->hv[i][a] = (float)v;
            } else {
                int16_t v = m->v[i][a];
                if (m->flags & 4) v = (int8_t)v;
                m->hv[i][a] = v;
            }
        }
    return m->hv;
}

static uint16_t cw_of(int fi)
{
    return (uint16_t)(X.m->color[fi] | exe_u8(X.m->face_at[fi] + 4) << 8);
}

/* poly_facing ac54, in floating point */
static uint8_t facing(int fi)
{
    uint32_t f = X.m->face_at[fi];
    if ((exe_u8(f) & 7) != 0 || exe_u8(f + 6) < 3) return 0x10;
    int ia = exe_u8(f + 7), ib = exe_u8(f + 8), ic = exe_u8(f + 9);
    if (ia >= X.m->nv || ib >= X.m->nv || ic >= X.m->nv) return 0x10;
    const double *A = X.V[ia], *B = X.V[ib], *C = X.V[ic];
    double u[3] = {A[0] - B[0], A[1] - B[1], A[2] - B[2]}, w[3] = {C[0] - B[0], C[1] - B[1], C[2] - B[2]};
    double n[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
    return n[0] * B[0] + n[1] * B[1] + n[2] * B[2] >= 0 ? 0x10 : 0x18;
}

static bool side_test(uint32_t a) /* bsp_side_test 8f94 */
{
    uint8_t f = exe_u8(a) & 0x18;
    if (!f) return true;
    if (f == 8) return false;
    int ri = msub_face_index(X.m, exe_u16(a + 1));
    if (ri < 0) return true;
    if (!X.side[ri]) X.side[ri] = facing(ri);
    return X.side[ri] == f;
}

static void draw_polygon(int fi)
{
    uint32_t f = X.m->face_at[fi];
    int n = exe_u8(f + 6);
    if (n > 30 || n <= 0) return;
    double v[CMAX][3], tmp[CMAX][3], pts[2 * CMAX];
    for (int i = 0; i < n; i++) {
        int k = exe_u8(f + 7 + i);
        if (k >= X.m->nv) return;
        memcpy(v[i], X.V[k], sizeof v[0]);
    }
    if (X.rec->clip) n = clip_poly(v, n, tmp);
    else
        for (int i = 0; i < n; i++)
            if (v[i][2] < ZNEAR) { n = clip_poly(v, n, tmp); break; }
    if (n <= 0) return;
    for (int i = 0; i < n; i++) proj(v[i], &pts[2 * i], &pts[2 * i + 1]);
    hd_fill(pts, n, cw_of(fi));
    X.faces++;
}

/* a line one original pixel wide (a quad of width `scale`, with square caps) */
static void thick(double x0, double y0, double x1, double y1, uint16_t cw)
{
    double w = X.scale * 0.5, dx = x1 - x0, dy = y1 - y0, l = sqrt(dx * dx + dy * dy);
    if (l < 1e-9) {
        double q[8] = {x0 - w, y0 - w, x0 + w, y0 - w, x0 + w, y0 + w, x0 - w, y0 + w};
        hd_fill(q, 4, cw);
        return;
    }
    double ux = dx / l * w, uy = dy / l * w;
    double q[8] = {x0 - ux - uy, y0 - uy + ux, x1 + ux - uy, y1 + uy + ux, x1 + ux + uy, y1 + uy - ux, x0 - ux + uy, y0 - uy - ux};
    hd_fill(q, 4, cw);
}

static void draw_line(int fi)
{
    uint32_t f = X.m->face_at[fi];
    int i0 = exe_u8(f + 5), i1 = exe_u8(f + 6);
    if (i0 >= X.m->nv || i1 >= X.m->nv) return;
    double p[3], q[3], a, b, c, d;
    memcpy(p, X.V[i0], sizeof p);
    memcpy(q, X.V[i1], sizeof q);
    if (!clip_seg(p, q)) return;
    proj(p, &a, &b);
    proj(q, &c, &d);
    thick(a, b, c, d, cw_of(fi));
    X.faces++;
}

static void draw_point(int fi)
{
    int i = exe_u8(X.m->face_at[fi] + 5);
    if (i >= X.m->nv || X.V[i][2] < ZNEAR) return;
    double sx, sy;
    proj(X.V[i], &sx, &sy);
    thick(sx, sy, sx, sy, cw_of(fi));
    X.faces++;
}

static void draw_sphere(int fi)
{
    uint32_t f = X.m->face_at[fi];
    int i = exe_u8(f + 7);
    if (i >= X.m->nv || X.V[i][2] < ZNEAR) return;
    int sh = (int8_t)exe_u8(D(X.rec->d.obj->desc) + 0xc);
    double sx, sy, R = X.fs * exe_u16(f + 5) * ldexp(1.0, sh) / X.V[i][2];
    if (R > 1000.0 * X.scale) return; /* a513: skipped above 1000 pixels */
    if (R < X.scale * 0.5) R = X.scale * 0.5;
    proj(X.V[i], &sx, &sy);
    hd_disc(sx, sy, R, cw_of(fi));
    X.faces++;
}

static void draw_callback(int fi)
{
    uint32_t f = X.m->face_at[fi];
    int i = exe_u8(f + 7);
    if (!g_render_hooks.face_cb || i >= X.m->nv || X.V[i][2] <= ZNEAR) return;
    double sx, sy;
    proj(X.V[i], &sx, &sy);
    g_render_hooks.face_cb(X.rec->d.obj, exe_u16(f + 3), (int)lround(clampd(sx, -30000, 30000)),
                           (int)lround(clampd(sy, -30000, 30000)));
    X.faces++;
}

static void dispatch(int fi)
{
    switch (exe_u8(X.m->face_at[fi]) & 7) {
    case 0: draw_polygon(fi); break;
    case 1: draw_line(fi); break;
    case 2: draw_point(fi); break;
    case 3: draw_sphere(fi); break;
    case 4: draw_callback(fi); break;
    default: break;
    }
}

static void draw_bsp(uint16_t node, int depth) /* draw_bsp 98f7 */
{
    if (depth > 64) return;
    uint32_t a = X.m->base + node;
    uint8_t t = exe_u8(a);
    if (!(t & 1)) {
        if (side_test(a)) {
            draw_bsp(exe_u16(a + 5), depth + 1);
            draw_bsp(exe_u16(a + 3), depth + 1);
        } else {
            draw_bsp(exe_u16(a + 3), depth + 1);
            draw_bsp(exe_u16(a + 5), depth + 1);
        }
    } else if (t & 2) {
        int n = exe_u8(a + 1);
        for (int i = 0; i < n; i++) {
            int fi = msub_face_index(X.m, exe_u16(a + 2 + 2 * i));
            if (fi >= 0 && side_test(X.m->face_at[fi])) dispatch(fi);
        }
    }
}

static void draw_object(hrec *h)
{
    const msub *m = h->d.model;
    float (*mv)[3] = hverts(m);
    if (!mv) return;
    X.m = m;
    X.rec = h;
    const rpose *p = &h->p;
    int sh = (int8_t)exe_u8(D(p->desc) + 0xc);
    double R[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, M[9];
    if (!(p->flags & OBJ_STATIC) && (p->yaw || p->pitch || p->roll)) obj_mat(p->yaw, p->pitch, p->roll, R);
    mul3(X.F, R, M);
    double sc = ldexp(1.0, sh);
    for (int i = 0; i < m->nv; i++)
        for (int c = 0; c < 3; c++)
            X.V[i][c] = h->c[c] + (M[c * 3] * mv[i][0] + M[c * 3 + 1] * mv[i][1] + M[c * 3 + 2] * mv[i][2]) * sc;
    memset(X.side, 0, sizeof X.side);
    if (m->flags & 1) { /* SPHERES' custom draw c9fc: every sphere, no tests */
        for (int i = 0; i < m->nf; i++)
            if ((exe_u8(m->face_at[i]) & 7) == 3) dispatch(i);
    } else {
        draw_bsp(m->root, 0);
    }
}

/* ------------------------------------------------------------------ horizon */
/* draw_horizon 7cf6: the original's horizon is the projection of the yaw-free world direction
 * (0, 2^-zoom, 1) (view+0x50 = 30000 >> zoom over 30000) turned by the camera's roll; here the
 * plane through the camera holding that direction and the world x axis splits every pixel row */
static void horizon(uint8_t sky, uint8_t ground, const double N[9], int zoom)
{
    if (sky == ground) {
        for (int y = X.y0; y <= X.y1; y++) span_i(X.x0, X.x1, y, RS_CW(ground, 0xff));
        return;
    }
    double nw[3] = {0, 1, -ldexp(1.0, -zoom)}, nc[3];
    for (int i = 0; i < 3; i++) nc[i] = N[i * 3] * nw[0] + N[i * 3 + 1] * nw[1] + N[i * 3 + 2] * nw[2];
    double A = nc[0] / X.fs;
    for (int y = X.y0; y <= X.y1; y++) {
        double B = -nc[1] * (y + 0.5 - X.cy) / (ASPECT_A * X.fs) + nc[2];
        if (fabs(A) < 1e-12) {
            span_i(X.x0, X.x1, y, RS_CW(B > 0 ? sky : ground, 0xff));
            continue;
        }
        /* sky where A * (x + 0.5 - cx) + B > 0 */
        double xb = clampd(X.cx - B / A - 0.5, X.x0 - 2.0, X.x1 + 2.0);
        int k = (int)floor(xb);
        uint8_t lo = A > 0 ? ground : sky, hi = A > 0 ? sky : ground;
        span_i(X.x0, k, y, RS_CW(lo, 0xff));
        span_i(k + 1, X.x1, y, RS_CW(hi, 0xff));
    }
}

/* ------------------------------------------------------------------ culling */
static void push(rworld *w, robj *o, const rpose *p, int lod, int *nb)
{
    (void)w;
    if (g_nrecs >= g_caprecs) return;
    model *md = model_get(p->desc);
    if (!md) return;
    const msub *s = &md->sub[lod];
    if (!s->present) return;
    double d[3] = {(p->x - X.cam[0]) / 256.0, (p->y - X.cam[1]) / 256.0, (p->z - X.cam[2]) / 256.0}, c[3];
    for (int i = 0; i < 3; i++) c[i] = X.F[i * 3] * d[0] + X.F[i * 3 + 1] * d[1] + X.F[i * 3 + 2] * d[2];
    int sh = (int8_t)exe_u8(D(p->desc) + 0xc);
    double r = exe_s16(D(p->desc) + 2) * ldexp(1.0, sh);
    if (r < 0) r = -r;
    if (c[2] + r <= 0) return;
    bool clip = c[2] - r < ZNEAR;
    for (int k = 0; k < 4; k++) {
        double e = (X.pl[k][0] * c[0] + X.pl[k][1] * c[1] + X.pl[k][2] * c[2]) / X.pn[k];
        if (e < -r) return;
        if (e < r) clip = true;
    }
    hrec *h = &g_recs[g_nrecs++];
    memset(h, 0, sizeof *h);
    h->d.model = s;
    h->d.mdl = md;
    h->d.obj = o;
    double dist = fabs(p->x - X.cam[0]) + fabs(p->y - X.cam[1]) + fabs(p->z - X.cam[2]);
    h->d.dist = dist > 2147483647.0 ? 2147483647 : (int32_t)dist;
    h->d.n = 0; /* the callbacks' view depth (explosions): model units */
    double zm = c[2] / ldexp(1.0, sh);
    h->d.vz = (int16_t)clampd(zm, 1, 32767);
    h->d.vx = (int16_t)clampd(c[0] / ldexp(1.0, sh), -32767, 32767);
    h->d.vy = (int16_t)clampd(c[1] / ldexp(1.0, sh), -32767, 32767);
    h->d.clip = clip ? 0xf : 0;
    h->p = *p;
    memcpy(h->c, c, sizeof c);
    h->clip = clip;
    g_bat[(*nb)++] = &h->d;
}

static int lod_of(const rpose *p)
{
    double dist = fabs(p->x - X.cam[0]) + fabs(p->y - X.cam[1]) + fabs(p->z - X.cam[2]);
    double Dh = floor(dist / 65536.0) + 1;
    double e = (int16_t)render_cull_dist(p->desc) * X.view, f = (int16_t)render_lod_dist(p->desc) * X.view;
    return (Dh <= e) - (f < Dh);
}

static double g_alpha;
static cpose g_cp;

/* SPHERES (ground dots, 9x9 on a 1024-unit grid around the camera): more tiles of them for a
 * longer view distance */
static void spheres_tiles(rworld *w, robj *o, const rpose *p, int lod, int *nb)
{
    int k = (int)ceil(X.view) - 1;
    if (k <= 0) return;
    if (k > 1) k = 1; /* one more ring: farther out the dots only make a moire */
    model *md = model_get(p->desc);
    if (!md || !md->sub[lod].present) return;
    float (*mv)[3] = hverts(&md->sub[lod]);
    if (!mv || md->sub[lod].nv < 2) return;
    double lo = mv[0][0], hi = mv[0][0];
    for (int i = 1; i < md->sub[lod].nv; i++) {
        if (mv[i][0] < lo) lo = mv[i][0];
        if (mv[i][0] > hi) hi = mv[i][0];
    }
    int sh = (int8_t)exe_u8(D(p->desc) + 0xc);
    double tile = (hi - lo) * 9.0 / 8.0 * ldexp(1.0, sh) * 256.0; /* 9 dots per row */
    for (int j = -k; j <= k; j++)
        for (int i = -k; i <= k; i++) {
            if (!i && !j) continue;
            rpose q = *p;
            q.x += i * tile;
            q.z += j * tile;
            push(w, o, &q, lod, nb);
        }
}

static void cull(rworld *w, robj *o, int *nb)
{
    int i = (int)(o - w->pool);
    if (i < 0 || i >= g_ncur) return;
    rpose p;
    obj_pose(i, g_alpha, &g_cp, &p);
    if (!(p.flags & OBJ_ACTIVE)) return;
    if (p.flags & OBJ_GROUP) { /* its members are tested one by one */
        for (robj *c = o->child; c; c = c->next) cull(w, c, nb);
        return;
    }
    if (X.sky_only && (p.flags & OBJ_SKYHIDE)) return;
    int lod = lod_of(&p);
    if (lod < 0) return;
    push(w, o, &p, lod, nb);
    if (p.desc == DESC_SPHERES) spheres_tiles(w, o, &p, lod, nb);
}

/* ------------------------------------------------------------------ frame */
static uint8_t g_dsave[0x10000];

int rhd_render(const rhd_target *t, rworld *w, double alpha)
{
    if (!g_have_cur || !t->px || t->scale < 1 || t->vw < 320) return 0;
    const rcamera *c = &g_ccur;
    int s = t->scale, ox = (t->vw - 320) / 2;
    X.px = t->px;
    X.scale = s;
    X.bw = t->vw * s;
    X.bh = 200 * s;
    X.stride = X.bw;
    X.view = t->view > 0 ? t->view : 1.0;
    bool full = c->vx == 0 && c->vw == 320;
    X.x0 = full ? 0 : (c->vx + ox) * s;
    X.x1 = full ? X.bw - 1 : (c->vx + c->vw + ox) * s - 1;
    X.y0 = c->vy * s;
    X.y1 = (c->vy + c->vh) * s - 1;
    if (X.x0 < 0) X.x0 = 0;
    if (X.x1 >= X.bw) X.x1 = X.bw - 1;
    if (X.y0 < 0) X.y0 = 0;
    if (X.y1 >= X.bh) X.y1 = X.bh - 1;
    if (X.x1 < X.x0 || X.y1 < X.y0) return 0;
    /* gfx_set_clip: centre ((x + x+w-1) >> 1, ...) of the original viewport, at its pixel centre */
    int cx1 = (uint16_t)(c->vx + c->vx + c->vw - 1) >> 1, cy1 = (uint16_t)(c->vy + c->vy + c->vh - 1) >> 1;
    X.cx = (ox + cx1 + 0.5) * s;
    X.cy = (cy1 + 0.5) * s;
    X.fs = ldexp(1.0, c->zoom) * s;
    X.xl = X.x0 - GUARD, X.xr = X.x1 + 1 + GUARD, X.yt = X.y0 - GUARD, X.yb = X.y1 + 1 + GUARD;
    g_alpha = alpha;
    cam_pose(alpha, &g_cp);
    X.cam[0] = g_cp.x, X.cam[1] = g_cp.y, X.cam[2] = g_cp.z;
    double N[9];
    cam_mats(g_cp.yaw, g_cp.pitch, g_cp.roll, X.Ft, N);
    memcpy(X.F, X.Ft, sizeof X.F);
    for (int j = 3; j < 6; j++) X.F[j] *= ASPECT_A;
    /* side planes of the view (scaled camera space) for the sphere test */
    double vx0 = X.x0, vx1 = X.x1 + 1.0, vy0 = X.y0, vy1 = X.y1 + 1.0;
    double pl[4][3] = {{X.fs, 0, -(vx0 - X.cx)}, {-X.fs, 0, vx1 - X.cx}, {0, -X.fs, X.cy - vy0}, {0, X.fs, -(X.cy - vy1)}};
    for (int k = 0; k < 4; k++) {
        memcpy(X.pl[k], pl[k], sizeof pl[k]);
        X.pn[k] = sqrt(pl[k][0] * pl[k][0] + pl[k][1] * pl[k][1] + pl[k][2] * pl[k][2]);
    }
    /* view_setup 6f8c: all four corner rays pointing up -> objects with flag 4 are skipped */
    X.sky_only = true;
    for (int k = 0; k < 4; k++) {
        double u = ((k & 1) ? vx1 : vx0) - X.cx, v = ((k & 2) ? vy1 : vy0) - X.cy;
        double dc[3] = {u / X.fs, -v / (ASPECT_A * X.fs), 1.0};
        double wy = X.Ft[1] * dc[0] + X.Ft[4] * dc[1] + X.Ft[7] * dc[2]; /* transpose: camera -> world */
        if (wy * 1024.0 <= 10.0) X.sky_only = false;
    }
    horizon(w->sky, w->ground, N, c->zoom);

    /* cull: the camera's cell, the other cells, the global list; one sorted batch each */
    int need = w->npool + 128;
    if (need > g_caprecs) {
        hrec *r = realloc(g_recs, sizeof *r * (size_t)need);
        drec **b = realloc(g_bat, sizeof *b * (size_t)need);
        if (r) g_recs = r;
        if (b) g_bat = b;
        if (!r || !b) return 0;
        g_caprecs = need;
    }
    g_nrecs = 0;
    drec *head = NULL;
    int col = (int)clampd(floor(X.cam[0] / 16777216.0), 0, w->gw - 1), row = (int)clampd(floor(X.cam[2] / 16777216.0), 0, w->gh - 1);
    int camcell = row * w->gw + col;
    for (int pass = -1; pass <= w->gw * w->gh; pass++) {
        int nb = 0;
        if (pass == -1) {
            for (robj *o = w->cell[camcell]; o; o = o->next) cull(w, o, &nb);
        } else if (pass < w->gw * w->gh) {
            if (pass == camcell) continue;
            for (robj *o = w->cell[pass]; o; o = o->next) cull(w, o, &nb);
        } else {
            for (robj *o = w->global; o; o = o->next) cull(w, o, &nb);
        }
        render_sort_merge(g_bat, nb, &head, true);
    }

    /* draw: the gameplay hooks run as for the original pass, but everything they could change
     * (model bytes poked by the pre-draw hooks, g_r) is put back afterwards */
    bool dsave = g_exe.len >= EXE_DS + sizeof g_dsave;
    if (dsave) memcpy(g_dsave, g_exe.img + EXE_DS, sizeof g_dsave);
    static const uint16_t poked[2] = {0x99fe, 0x5112}; /* smoke and flare: colours cached by model.c */
    uint8_t colsave[2][2][MODEL_MAX_FACES];
    model *pm[2];
    for (int i = 0; i < 2; i++) {
        pm[i] = model_get(poked[i]);
        if (pm[i])
            for (int k = 0; k < 2; k++) memcpy(colsave[i][k], pm[i]->sub[k].color, MODEL_MAX_FACES);
    }
    rstate saved_r = g_r;
    rs_init(&g_r.rs, X.px, X.stride, X.bw, X.bh);
    rs_set_clip(&g_r.rs, X.x0, X.y0, X.x1 - X.x0 + 1, X.y1 - X.y0 + 1);
    g_r.cx = (int16_t)lround(X.cx);
    g_r.cy = (int16_t)lround(X.cy);
    g_r.zoom = c->zoom;
    g_render_hd = true;
    X.faces = 0;
    int n = 0;
    for (drec *r = head; r; r = r->next, n++) {
        render_predraw(r);
        if (g_render_hooks.predraw) g_render_hooks.predraw(r->obj);
        draw_object((hrec *)r);
    }
    g_render_hd = false;
    X.rec = NULL;
    g_r = saved_r;
    for (int i = 0; i < 2; i++)
        if (pm[i])
            for (int k = 0; k < 2; k++) memcpy(pm[i]->sub[k].color, colsave[i][k], MODEL_MAX_FACES);
    if (dsave) memcpy(g_exe.img + EXE_DS, g_dsave, sizeof g_dsave);
    if (getenv("RHD_DEBUG"))
        fprintf(stderr, "rhd: %dx%d view %.2f alpha %.2f: %d objects, %d faces\n", X.bw, X.bh, X.view, alpha, n, X.faces);
    return n;
}
