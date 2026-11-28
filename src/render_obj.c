/* draw_object 1ec0:c6fa: vertex transform, draw tree, visibility tests, primitives.
 * The image cache (987c/97f7) is not reproduced: on a still frame it draws the same picture. */
#include "render_int.h"

#include <stdlib.h>
#include <string.h>

#include "exe.h"

/* 16-byte vertex record at [DS:06c0]: s32 16.16 view x/y/z (hi = integer), screen x/y */
typedef struct {
    int32_t x, y, z;
    int16_t sx, sy;
} vrec;

#define NOT_PROJ 0x7ffe
static vrec g_v[MODEL_MAX_VERTS + 4];
static uint8_t g_side[MODEL_MAX_FACES];
static const msub *g_m;
static drec *g_rec;

/* shift tables DS:07e4: T[axis][j][comp], j = 0..15 (flat, so overflowing j reads the next axis
 * like the original's memory layout; beyond the tables reads 0) */
static int32_t g_T[3 * 16 + 32][3];

static inline int16_t hi(int32_t v) { return (int16_t)((uint32_t)v >> 16); }

/* 4874/8b30/8ae2: E14[c][a] = 4 * sum_j Cam[c][j] * Obj[j][a]; T[a][j] = hi(E14) >> (14-j) */
static void build_tables(const robj *o)
{
    int16_t obj[9];
    bool rot = !(o->flags & OBJ_STATIC) && (o->yaw || o->pitch || o->roll);
    if (rot) rmat_from_angles(obj, o->yaw, o->pitch, o->roll);
    memset(g_T, 0, sizeof g_T);
    for (int a = 0; a < 3; a++) {
        int16_t in[3] = {0, 0, 0};
        if (rot)
            for (int j = 0; j < 3; j++) in[j] = obj[j * 3 + a]; /* hi word of (Obj * 0x4000 e_a) << 2 */
        else
            in[a] = 0x4000;
        for (int c = 0; c < 3; c++) {
            int32_t s = 0;
            for (int j = 0; j < 3; j++) s += (int32_t)g_r.full[c * 3 + j] * in[j];
            int32_t e14 = (int32_t)((uint32_t)s << 2);
            g_T[a * 16 + 14][c] = e14;
            for (int j = 0; j < 14; j++) g_T[a * 16 + j][c] = (int32_t)((uint32_t)(int16_t)(hi(e14) >> (14 - j)) << 16);
        }
    }
}

static inline const int32_t *T(int a, int j)
{
    int idx = a * 16 + j;
    if (idx < 0 || idx >= (int)(sizeof g_T / sizeof g_T[0])) idx = (int)(sizeof g_T / sizeof g_T[0]) - 1;
    return g_T[idx];
}

/* compiled transform (model_compile 5c42) for PNT models, 86dc interpretive path otherwise */
static void transform(const msub *m, const drec *r)
{
    int s = r->n;
    int32_t P[3] = {(int32_t)r->vx << 16, (int32_t)r->vy << 16, (int32_t)r->vz << 16};
    if (m->flags & 2) {
        for (int i = 0; i < m->nv; i++) {
            int32_t V[3];
            int l = m->link[i];
            for (int c = 0; c < 3; c++) V[c] = (l == 0xff || l >= i) ? P[c] : (&g_v[l].x)[c];
            for (int a = 0; a < 3; a++)
                for (int k = 0; k < 16; k++) {
                    int d = m->dig[i][a][k];
                    if (!d) continue;
                    const int32_t *t = T(a, k + s);
                    for (int c = 0; c < 3; c++) {
                        if (m->wide) V[c] = (int32_t)((uint32_t)V[c] + (uint32_t)(d * t[c]));
                        else V[c] = (int32_t)((uint32_t)(int16_t)(hi(V[c]) + d * hi(t[c])) << 16);
                    }
                }
            g_v[i].x = V[0];
            g_v[i].y = V[1];
            g_v[i].z = V[2];
            g_v[i].sx = NOT_PROJ;
        }
    } else {
        int bits = (m->flags & 4) ? 7 : 15;
        for (int i = 0; i < m->nv; i++) {
            int16_t V[3] = {hi(P[0]), hi(P[1]), hi(P[2])};
            for (int a = 0; a < 3; a++) {
                int16_t v = m->v[i][a];
                if (m->flags & 4) v = (int8_t)v;
                unsigned u = (uint16_t)(v < 0 ? -v : v);
                int16_t sum[3] = {0, 0, 0};
                for (int k = 0; k < bits; k++)
                    if (u >> k & 1)
                        for (int c = 0; c < 3; c++) sum[c] = (int16_t)(sum[c] + hi(T(a, k + s)[c]));
                for (int c = 0; c < 3; c++) V[c] = (int16_t)(V[c] + (v < 0 ? -sum[c] : sum[c]));
            }
            g_v[i].x = (int32_t)V[0] << 16;
            g_v[i].y = (int32_t)V[1] << 16;
            g_v[i].z = (int32_t)V[2] << 16;
            g_v[i].sx = NOT_PROJ;
        }
    }
}

/* ------------------------------------------------------------------ projection */
static int32_t shz(int16_t v) /* gen_shift_code 84d0 */
{
    int z = g_r.zoom;
    int32_t t = v;
    if (z < 6) return (int32_t)((uint32_t)t << z);
    t = (int32_t)((uint32_t)t << 8) | (uint8_t)v;
    return z < 8 ? t >> (8 - z) : (int32_t)((uint32_t)t << (z - 8));
}

static int16_t addov(int a, int b) /* jno -> 0x7f00 */
{
    int r = a + b;
    return (r > 32767 || r < -32768) ? 0x7f00 : (int16_t)r;
}

static int16_t q16(int16_t v, int16_t z)
{
    int32_t n = shz(v), q = n / z;
    if (q > 32767 || q < -32768) return ((v < 0) != (z < 0)) ? -0x7f00 : 0x7f00;
    return (int16_t)q;
}

/* project_long 857c */
static int16_t qlong(int32_t num, int32_t den)
{
    if (!den) return num > 0 ? 0x7f00 : num == 0 ? 0 : (int16_t)0x8100;
    bool neg = (num < 0) != (den < 0);
    uint64_t A = (uint64_t)(num < 0 ? -(int64_t)num : num) << g_r.zoom;
    uint32_t b = (uint32_t)(den < 0 ? -(int64_t)den : den);
    int cnt = 0;
    while ((int16_t)(A >> 32) >= (int16_t)(b >> 16)) {
        if ((int16_t)(b >> 16) < 0x4000) b <<= 1;
        else A >>= 1;
        cnt++;
        if (cnt > 64) break;
    }
    while ((int16_t)(A >> 32) < 0x4000 && (int16_t)(b >> 16) < 0x4000 && b) { A <<= 1; b <<= 1; }
    int32_t q = (b >> 16) ? (int32_t)((uint32_t)(A >> 16) / (uint16_t)(b >> 16)) : 0x7f00;
    if (q > 32767) q = 0x7f00;
    while (cnt--) {
        if ((int16_t)(q << 1) != q << 1) { q = 0x7f00; break; }
        q <<= 1;
    }
    return (int16_t)(neg ? -q : q);
}

static void project(vrec *v)
{
    if (g_r.long_proj) { /* 869f */
        v->sx = addov(g_r.cx, qlong(v->x, v->z));
        v->sy = addov(g_r.cy, -qlong(v->y, v->z));
        return;
    }
    int16_t X = hi(v->x), Y = hi(v->y), Z = hi(v->z);
    if (!Z) {
        v->sx = X > 0 ? 10000 : X == 0 ? g_r.cx : -10000;
        v->sy = Y > 0 ? 10000 : Y == 0 ? g_r.cy : -10000;
        return;
    }
    v->sy = addov(g_r.cy, -q16(Y, Z));
    v->sx = addov(g_r.cx, q16(X, Z));
}

static vrec *pv(int i)
{
    vrec *v = &g_v[i];
    if (v->sx == NOT_PROJ) project(v);
    return v;
}

/* ------------------------------------------------------------------ visibility */
/* poly_facing ac54 */
static uint8_t poly_facing(int fi)
{
    uint32_t f = g_m->face_at[fi];
    if ((exe_u8(f) & 7) != 0 || exe_u8(f + 6) < 3) return 0x10;
    const vrec *A = &g_v[exe_u8(f + 7)], *B = &g_v[exe_u8(f + 8)], *C = &g_v[exe_u8(f + 9)];
    int32_t a[3] = {hi(A->x), hi(A->y), hi(A->z)}, b[3] = {hi(B->x), hi(B->y), hi(B->z)}, c[3] = {hi(C->x), hi(C->y), hi(C->z)};
    for (int pass = 0; pass < 2; pass++) {
        int32_t u[3], w[3];
        bool ov = false;
        for (int k = 0; k < 3; k++) {
            u[k] = a[k] - b[k];
            w[k] = c[k] - b[k];
            if (u[k] != (int16_t)u[k] || w[k] != (int16_t)w[k]) ov = true;
        }
        if (ov && pass == 0) {
            for (int k = 0; k < 3; k++) { a[k] >>= 1; b[k] >>= 1; c[k] >>= 1; }
            continue;
        }
        int32_t n[3] = {(int32_t)((uint32_t)(u[1] * w[2]) - (uint32_t)(u[2] * w[1])),
                        (int32_t)((uint32_t)(u[2] * w[0]) - (uint32_t)(u[0] * w[2])),
                        (int32_t)((uint32_t)(u[0] * w[1]) - (uint32_t)(u[1] * w[0]))};
        for (;;) {
            bool big = false;
            for (int k = 0; k < 3; k++) {
                int16_t h = hi(n[k]);
                if (h != 0 && h != -1) big = true;
            }
            if (!big) break;
            for (int k = 0; k < 3; k++) n[k] >>= 4;
        }
        for (int k = 0; k < 3; k++) n[k] >>= 2;
        int32_t dot = (int32_t)((uint32_t)(n[0] * b[0]) + (uint32_t)(n[1] * b[1]) + (uint32_t)(n[2] * b[2]));
        return dot >= 0 ? 0x10 : 0x18;
    }
    return 0x10;
}

/* bsp_side_test 8f94 on a record (face or split node) at image offset a */
static bool side_test(uint32_t a)
{
    uint8_t f = exe_u8(a) & 0x18;
    if (!f) return true;
    if (f == 8) return false;
    int ri = msub_face_index(g_m, exe_u16(a + 1));
    if (ri < 0) return true;
    if (!g_side[ri]) g_side[ri] = poly_facing(ri);
    return g_side[ri] == f;
}

/* ------------------------------------------------------------------ primitives */
static uint16_t cw_of(int fi)
{
    return (uint16_t)(g_m->color[fi] | exe_u8(g_m->face_at[fi] + 4) << 8);
}

static bool y_inside(const vrec *v, int shift, int dir)
{
    int64_t y = v->y < 0 ? -(int64_t)v->y : v->y, z = v->z;
    return dir ? y <= (z >> shift) : (y >> shift) <= z;
}

/* clip a 3D polygon against plane  sgn*c <= z  (c = y or x, scaled by the guard-band shift) */
static int clip_plane(vrec *in, int n, vrec *out, int axis, int sgn, int shift, int dir)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        vrec *p = &in[i], *q = &in[(i + 1) % n];
        int64_t pc = sgn * (int64_t)(axis ? p->y : p->x), qc = sgn * (int64_t)(axis ? q->y : q->x);
        int64_t pd = dir ? ((int64_t)p->z >> shift) - pc : (int64_t)p->z - (pc >> shift);
        int64_t qd = dir ? ((int64_t)q->z >> shift) - qc : (int64_t)q->z - (qc >> shift);
        if (pd >= 0) out[m++] = *p;
        if ((pd >= 0) != (qd >= 0)) {
            int64_t t = (pd << 16) / (pd - qd);
            vrec r;
            r.x = (int32_t)(p->x + (((int64_t)q->x - p->x) * t >> 16));
            r.y = (int32_t)(p->y + (((int64_t)q->y - p->y) * t >> 16));
            r.z = (int32_t)(p->z + (((int64_t)q->z - p->z) * t >> 16));
            r.sx = NOT_PROJ;
            out[m++] = r;
        }
    }
    return m;
}

extern int16_t g_clip_shift[2], g_clip_dir[2]; /* e024/e028 (x), e026/e029 (y) */

static void draw_polygon(int fi)
{
    uint32_t f = g_m->face_at[fi];
    int n = exe_u8(f + 6);
    int pts[64];
    if (n > 30) return;
    uint8_t clip = g_rec->clip;
    bool need = false;
    if (clip & 3)
        for (int i = 0; i < n && !need; i++)
            if (!y_inside(&g_v[exe_u8(f + 7 + i)], g_clip_shift[1], g_clip_dir[1])) need = true;
    vrec a[64], b[64], *cur = a;
    int m = n;
    for (int i = 0; i < n; i++) {
        int vi = exe_u8(f + 7 + i);
        if (vi >= g_m->nv) return;
        a[i] = *pv(vi);
    }
    if (need) {
        int sh = g_clip_shift[1], dir = g_clip_dir[1];
        if (clip & 1) { m = clip_plane(cur, m, cur == a ? b : a, 1, 1, sh, dir); cur = cur == a ? b : a; }
        if (m > 0 && (clip & 2)) { m = clip_plane(cur, m, cur == a ? b : a, 1, -1, sh, dir); cur = cur == a ? b : a; }
        if (m <= 0) return;
    }
    bool safe = true;
    for (int i = 0; i < m; i++) {
        vrec *v = &cur[i];
        int16_t zh = hi(v->z);
        if (v->z >= (1 << 24)) continue;
        int16_t xs = (int16_t)(v->x >> 24), ys = (int16_t)(v->y >> 24);
        if (!(v->z > 0 && abs(xs) <= zh && abs(ys) <= zh)) safe = false;
    }
    if (!safe && (clip & 0xc)) {
        /* bit 4 left plane; bit 8 calls the left-plane clipper again (original bug) */
        int sh = g_clip_shift[0], dir = g_clip_dir[0];
        if (clip & 4) { m = clip_plane(cur, m, cur == a ? b : a, 0, -1, sh, dir); cur = cur == a ? b : a; }
        if (m > 0 && (clip & 8)) { m = clip_plane(cur, m, cur == a ? b : a, 0, -1, sh, dir); cur = cur == a ? b : a; }
        if (m <= 0) return;
    }
    for (int i = 0; i < m; i++) {
        if (cur[i].sx == NOT_PROJ) project(&cur[i]);
        pts[2 * i] = cur[i].sx;
        pts[2 * i + 1] = cur[i].sy;
    }
    rs_fill_polygon(&g_r.rs, pts, m, cw_of(fi));
    g_r.faces++;
}

static void draw_line(int fi)
{
    uint32_t f = g_m->face_at[fi];
    int i0 = exe_u8(f + 5), i1 = exe_u8(f + 6);
    if (i0 >= g_m->nv || i1 >= g_m->nv) return;
    vrec p = g_v[i0], q = g_v[i1];
    const int32_t zn = 1 << 16; /* near plane z = 1 */
    if (p.z < zn && q.z < zn) return;
    if (p.z < zn || q.z < zn) {
        vrec *a = p.z < zn ? &p : &q, *b = p.z < zn ? &q : &p;
        int64_t t = ((int64_t)(zn - a->z) << 16) / ((int64_t)b->z - a->z);
        a->x = (int32_t)(a->x + (((int64_t)b->x - a->x) * t >> 16));
        a->y = (int32_t)(a->y + (((int64_t)b->y - a->y) * t >> 16));
        a->z = zn;
    }
    project(&p);
    project(&q);
    rs_line(&g_r.rs, p.sx, p.sy, q.sx, q.sy, cw_of(fi));
    g_r.faces++;
}

static void draw_point(int fi)
{
    int i = exe_u8(g_m->face_at[fi] + 5);
    if (i >= g_m->nv || g_v[i].z < 0 || (hi(g_v[i].z) == 0 && (uint16_t)g_v[i].z >= 0x8000)) return;
    vrec *v = pv(i);
    rs_put_pixel(&g_r.rs, v->sx, v->sy, cw_of(fi));
    g_r.faces++;
}

static void draw_sphere(int fi)
{
    uint32_t f = g_m->face_at[fi];
    int i = exe_u8(f + 7);
    if (i >= g_m->nv || g_v[i].z <= 0) return;
    vrec *v = pv(i);
    int16_t rr = (int16_t)(exe_u16(f + 5) << g_rec->n);
    vrec t = {(int32_t)rr << 16, 0, v->z, NOT_PROJ, 0};
    project(&t);
    int R = t.sx - g_r.cx;
    if (R > 1000) return;
    rs_fill_circle(&g_r.rs, v->sx, v->sy, R, cw_of(fi));
    g_r.faces++;
}

static void dispatch(int fi)
{
    switch (exe_u8(g_m->face_at[fi]) & 7) {
    case 0: draw_polygon(fi); break;
    case 1: draw_line(fi); break;
    case 2: draw_point(fi); break;
    case 3: draw_sphere(fi); break;
    default: break; /* 4: far callback (EXPLOSIO 1068:3c27, RUNWAY 38bf:059d) not ported */
    }
}

/* draw_bsp 98f7 */
static void draw_bsp(uint16_t node, int depth)
{
    if (depth > 64) return;
    uint32_t a = g_m->base + node;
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
            uint16_t p = exe_u16(a + 2 + 2 * i);
            int fi = msub_face_index(g_m, p);
            if (fi < 0) continue;
            if (side_test(g_m->face_at[fi])) dispatch(fi);
        }
    }
}

void rdraw_object(drec *r)
{
    g_rec = r;
    g_m = r->model;
    const robj *o = r->obj;
    uint32_t d = exe_dsa(o->desc);
    int32_t d8 = (int32_t)exe_u32(d + 8);
    g_r.long_proj = (int16_t)(d8 >> 16) >= 8 && (uint32_t)d8 >= (uint32_t)r->dist && !(o->flags & 0x200);
    memset(g_side, 0, sizeof g_side);
    build_tables(o);
    transform(g_m, r);
    if (g_m->flags & 1) { /* custom draw: SPHERES (c9fc) draws every sphere, no tests */
        for (int i = 0; i < g_m->nf; i++)
            if ((exe_u8(g_m->face_at[i]) & 7) == 3) draw_sphere(i);
        return;
    }
    draw_bsp(g_m->root, 0);
}
