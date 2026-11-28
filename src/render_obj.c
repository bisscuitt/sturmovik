/* draw_object 1ec0:c6fa: vertex transform, draw tree, visibility tests, primitives, and the
 * image cache of far objects (987c replay / 97f7 record). */
#include "render_int.h"

#include <stdio.h>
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
static rimage *g_rec_img; /* DS:e053/e054: recording the dispatched faces */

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

/* ------------------------------------------------------------------ 3D clipping
 * Frustum planes are  y <= z (top, clip bit 1), -y <= z (bottom, 2), -x <= z (left, 4),
 * x <= z (right, 8), in 16.16 view space scaled by the guard-band shifts (e024/e026, with
 * e028/e029 = shift z right instead of x/y).  Everything below follows the original's integer
 * arithmetic, including its truncations and the divide-overflow retry of the INT 0 handler. */
extern int16_t g_clip_shift[2], g_clip_dir[2]; /* e024/e028 (x), e026/e029 (y) */

/* temp vertex list record at DS:0aa2 (16 bytes): +c source vertex, +e new-vertex flag */
typedef struct {
    int32_t x, y, z;
    int16_t src;
    uint8_t isnew, pad;
} trec;

#define TMAX 128
static trec g_t[TMAX + 8];

static inline int32_t neg32(int32_t v) { return (int32_t)(0u - (uint32_t)v); }
static inline int32_t shl32(int32_t v, int n) { return (int32_t)((uint32_t)v << n); }
static inline int16_t sar16(int16_t v, int n) { n &= 31; return (int16_t)(v >> (n > 15 ? 15 : n)); }
static inline int16_t shl16(int16_t v, int n) { n &= 31; return n > 15 ? 0 : (int16_t)((uint16_t)v << n); }
/* hi word rounded by bit 15 of the fraction (cmp byte [+1],0; inc  /  shl lo; adc hi,0) */
static inline int16_t rnd(int32_t v) { return (int16_t)(hi(v) + (((uint32_t)v >> 15) & 1)); }
static inline int32_t *tc(trec *r, int axis) { return axis ? &r->y : &r->x; }

/* idiv dx:ax / bx; the div-0 handler 81c8 flags an overflow, the caller halves the numerator */
static int16_t idiv_retry(int32_t num, int16_t d)
{
    if (!d) return 0; /* unreachable for crossing edges (the original would hang) */
    for (;;) {
        int32_t q = num / d;
        if (q >= -32768 && q <= 32767) return (int16_t)q;
        num >>= 1;
    }
}

/* 16-bit edge intersections 9000 (y<=z), 9205 (-y<=z), 940c (-x<=z), 95c4 (x<=z):
 * plane s*c = z, c = x (axis 0) or y (axis 1); p = previous, c = current, o = output slot. */
static void edge16(int p, int c, int o, int axis, int s)
{
    trec P = g_t[p], C = g_t[c];
    bool flag = false; /* 7ac (y planes only): both ends on the opposite plane -> y = z = 0 */
    if (axis) {
        int32_t py = s > 0 ? neg32(P.y) : P.y, cy = s > 0 ? neg32(C.y) : C.y;
        flag = py == P.z && cy == C.z;
    }
    int16_t Pc[3] = {rnd(P.x), rnd(P.y), rnd(P.z)}, Cc[3] = {rnd(C.x), rnd(C.y), rnd(C.z)};
    int32_t pd = (int32_t)Pc[2] - s * (int32_t)Pc[axis], cd = (int32_t)Cc[2] - s * (int32_t)Cc[axis];
    int32_t num = shl32(pd, 12), den = pd - cd;
    trec *O = &g_t[o];
    if (!den) {
        int32_t q = s > 0 ? *tc(&P, axis) : neg32(*tc(&P, axis));
        bool useC;
        if (hi(q) != hi(P.z)) useC = hi(q) < hi(P.z);
        else if ((int16_t)q <= (int16_t)P.z) useC = true; /* signed compare of the low words */
        else useC = (int16_t)(s > 0 ? Pc[axis] : -Pc[axis]) > Pc[2];
        *O = useC ? C : P;
    } else {
        bool neg = den < 0;
        uint32_t m = neg ? (uint32_t)-den : (uint32_t)den;
        while (m >= 0x8000) { num >>= 1; m >>= 1; }
        int16_t t = idiv_retry(num, (int16_t)(neg ? -(int32_t)m : (int32_t)m));
#define LERP(k) ((int32_t)(((uint32_t)((int32_t)(int16_t)(Cc[k] - Pc[k]) * t) << 4) + ((uint32_t)(uint16_t)Pc[k] << 16)))
        if (axis) {
            O->x = LERP(0);
            O->y = LERP(1);
            O->z = s > 0 ? O->y : neg32(O->y);
        } else {
            O->z = LERP(2);
            O->x = s > 0 ? O->z : neg32(O->z);
            O->y = LERP(1);
        }
#undef LERP
    }
    O->isnew = 1;
    if (flag) O->y = O->z = 0;
}

/* 32-bit bisection a5f5 (y<=z), a748 (-y<=z), a8b0 (-x<=z), aa17 (x<=z); out may alias p/c */
static void bisect(const int32_t *p, const int32_t *c, int32_t *out, int axis, int s)
{
    int32_t in[3], ot[3], M[3] = {0, 0, 0};
    int32_t pc = s > 0 ? p[axis] : neg32(p[axis]);
    const int32_t *a = p, *b = c;
    if (pc > p[2]) { a = c; b = p; }
    memcpy(in, a, sizeof in);
    memcpy(ot, b, sizeof ot);
    for (int it = 0; it < 32; it++) {
        for (int k = 0; k < 3; k++) {
            int64_t sum = (int64_t)in[k] + ot[k];
            M[k] = (sum > INT32_MAX || sum < INT32_MIN) ? (int32_t)((uint32_t)(in[k] >> 1) + (uint32_t)(ot[k] >> 1))
                                                        : (int32_t)(sum >> 1);
        }
        int32_t mc = s > 0 ? M[axis] : neg32(M[axis]);
        if (mc == M[2]) break;
        memcpy(mc > M[2] ? ot : in, M, sizeof M);
    }
    if (s > 0) {
        if (M[2] < M[axis]) M[axis] = M[2];
    } else if (neg32(M[2]) > M[axis]) M[axis] = neg32(M[2]);
    memcpy(out, M, sizeof M);
}

/* long-projection wrappers 463e/4718 (y: 16-bit routine unless the ends straddle z = 0),
 * 47e8/482e (x: always bisection) */
static void edge(int p, int c, int o, int axis, int s)
{
    if (!g_r.long_proj) { edge16(p, c, o, axis, s); return; }
    trec *P = &g_t[p], *C = &g_t[c], *O = &g_t[o];
    bool flag = false;
    if (axis) {
        if ((P->z < 0) == (C->z < 0)) { edge16(p, c, o, axis, s); return; }
        int32_t py = s > 0 ? neg32(P->y) : P->y, cy = s > 0 ? neg32(C->y) : C->y;
        flag = py == P->z && cy == C->z;
    }
    int32_t pp[3] = {P->x, P->y, P->z}, cc[3] = {C->x, C->y, C->z}, oo[3];
    bisect(pp, cc, oo, axis, s);
    O->x = oo[0];
    O->y = oo[1];
    O->z = oo[2];
    O->isnew = 1;
    if (flag) O->y = O->z = 0;
}

/* in-place Sutherland-Hodgman b37e (y<=z) / b498 (-y<=z) / b5c7 (-x<=z) / b6f3 (x<=z) on
 * g_t[0..n): bx = write slot, di = current, si = previous; an entering edge with no free slot
 * shifts the rest of the list up one record.  Returns the new count. */
static int clip_list(int n, int axis, int s)
{
    int bx = 0, di = 0, si = n - 1, dx = n;
#define INSIDE(i) ((s > 0 ? *tc(&g_t[i], axis) : neg32(*tc(&g_t[i], axis))) <= g_t[i].z)
#define MAKEROOM()                                                                  \
    do {                                                                            \
        if (bx == di) {                                                             \
            if (bx + dx + 1 > TMAX) return 0;                                       \
            memmove(&g_t[bx + 1], &g_t[bx], (size_t)dx * sizeof(trec));             \
            if (si > di) si++;                                                      \
            di++;                                                                   \
        }                                                                           \
    } while (0)
    while (dx) {
        if (INSIDE(di)) {
            if (INSIDE(si)) {
                if (bx < di) g_t[bx] = g_t[di];
                bx++;
            } else {
                MAKEROOM();
                edge(si, di, bx, axis, s);
                bx++;
                if (bx < di) g_t[bx] = g_t[di];
                bx++;
            }
        } else if (INSIDE(si)) {
            MAKEROOM();
            edge(si, di, bx, axis, s);
            bx++;
        }
        si = di;
        di++;
        dx--;
    }
#undef INSIDE
#undef MAKEROOM
    return bx;
}

static void tshift(int n, int sh, int dir, bool left)
{
    for (int i = 0; i < n; i++) {
        trec *t = &g_t[i];
        if (dir) t->z = left ? shl32(t->z, sh) : t->z >> sh;
        else {
            t->x = left ? shl32(t->x, sh) : t->x >> sh;
            t->y = left ? shl32(t->y, sh) : t->y >> sh;
        }
    }
}

static void fill(int fi, const int *pts, int n)
{
    if (getenv("RDEBUG")) {
        static const drec *vd;
        if (getenv("VDUMP") && vd != g_rec) {
            vd = g_rec;
            fprintf(stderr, "  verts");
            for (int k = 0; k < g_m->nv; k++) fprintf(stderr, " %d,%d,%d", g_v[k].x, g_v[k].y, g_v[k].z);
            fprintf(stderr, "\n");
        }
        fprintf(stderr, "  poly %04x", cw_of(fi));
        for (int k = 0; k < n; k++) fprintf(stderr, " %d,%d", pts[2 * k], pts[2 * k + 1]);
        fprintf(stderr, "\n");
    }
    rs_fill_polygon(&g_r.rs, pts, n, cw_of(fi));
    g_r.faces++;
}

/* draw_polygon: 9e14 unclipped, 9e55..a356 clipped (drec.clip != 0) */
static void draw_polygon(int fi)
{
    uint32_t f = g_m->face_at[fi];
    int n = exe_u8(f + 6);
    int pts[2 * TMAX];
    if (n > 30) return;
    int idx[32];
    for (int i = 0; i < n; i++) {
        idx[i] = exe_u8(f + 7 + i);
        if (idx[i] >= g_m->nv) return;
    }
    uint8_t clip = g_rec->clip;
    int ysh = g_clip_shift[1], ydir = g_clip_dir[1], xsh = g_clip_shift[0], xdir = g_clip_dir[0];
    bool need = false;
    if (clip)
        for (int i = 0; i < n && !need; i++) { /* 9e55: any vertex outside |y| <= z ? */
            const vrec *v = &g_v[idx[i]];
            int32_t ay = v->y < 0 ? neg32(v->y) : v->y, z = v->z;
            if (ysh && ydir) z >>= ysh;
            else if (ysh) ay >>= ysh;
            need = ay > z;
        }
    if (!need) { /* 9e14: project and draw; a polygon inside the y planes is never x-clipped */
        for (int i = 0; i < n; i++) {
            vrec *v = pv(idx[i]);
            pts[2 * i] = v->sx;
            pts[2 * i + 1] = v->sy;
        }
        fill(fi, pts, n);
        return;
    }
    for (int i = 0; i < n; i++) { /* 9f00: temp list, scaled by the y guard-band shift */
        const vrec *v = &g_v[idx[i]];
        trec *t = &g_t[i];
        t->x = v->x;
        t->y = v->y;
        t->z = v->z;
        t->src = (int16_t)idx[i];
        t->isnew = 0;
    }
    if (ysh) tshift(n, ysh, ydir, false);
    switch (clip & 3) { /* 9feb */
    case 1: n = clip_list(n, 1, 1); break;
    case 2: n = clip_list(n, 1, -1); break;
    case 3: /* order picked by hi(y) of vertex 0 and hi(x) (sic) of vertex 1: [aa8], [ab4] */
        if (hi(g_t[0].y) >= 0 && hi(g_t[1].x) >= 0) {
            n = clip_list(n, 1, 1);
            if (n > 0) n = clip_list(n, 1, -1);
        } else {
            n = clip_list(n, 1, -1);
            if (n > 0) n = clip_list(n, 1, 1);
        }
        break;
    }
    if (n <= 0) return;
    if (ysh) /* a106: new vertices are scaled back, originals restored from their source */
        for (int i = 0; i < n; i++) {
            trec *t = &g_t[i];
            if (t->isnew) {
                if (ydir) t->z = shl32(t->z, ysh);
                else {
                    t->x = shl32(t->x, ysh);
                    t->y = shl32(t->y, ysh);
                }
            } else {
                const vrec *v = &g_v[t->src];
                t->x = v->x;
                t->y = v->y;
                t->z = v->z;
            }
        }
    bool safe = true; /* a193: |x>>24|, |y>>24| <= z>>16 for every vertex */
    for (int i = 0; i < n && safe; i++) {
        const trec *t = &g_t[i];
        int8_t zt = (int8_t)(t->z >> 24);
        if (zt > 0) continue;
        if (zt < 0 || t->z == 0) { safe = false; break; }
        int16_t zh = hi(t->z);
        int8_t xb = (int8_t)(t->x >> 24), yb = (int8_t)(t->y >> 24);
        int ax = (uint8_t)(xb < 0 ? -xb : xb), ay = (uint8_t)(yb < 0 ? -yb : yb);
        if (zh < ax || zh < ay) safe = false;
    }
    if (!safe) { /* a1d1 */
        if (xsh) tshift(n, xsh, xdir, false);
        if (clip & 4) {
            n = clip_list(n, 0, -1);
            if (n <= 0) return;
        }
        if (clip & 8) { /* the original calls the left-plane clipper b5c7 again, never b6f3 */
            n = clip_list(n, 0, -1);
            if (n <= 0) return;
        }
        if (xsh) tshift(n, xsh, xdir, true); /* all vertices: originals keep the lost low bits */
    }
    for (int i = 0; i < n; i++) { /* a2ef */
        trec *t = &g_t[i];
        vrec tv = {t->x, t->y, t->z, NOT_PROJ, 0};
        if (t->isnew) project(&tv);
        else {
            vrec *s = &g_v[t->src];
            if (s->sx != NOT_PROJ) tv = *s;
            else {
                project(&tv);
                s->sx = tv.sx;
                s->sy = tv.sy;
            }
        }
        pts[2 * i] = tv.sx;
        pts[2 * i + 1] = tv.sy;
    }
    fill(fi, pts, n);
}

/* maybe_clip_line 7110: 16-bit integer coordinates, y planes only (x is left to the 2D line
 * clipper); returns -1 = reject, bit 0/1 = end 0/1 replaced by oa/ob */
static int16_t lerp_line(int16_t p, int16_t c, int16_t t)
{
    int32_t prod = (int32_t)(int16_t)(c - p) * t;
    return (int16_t)((int16_t)(prod >> 12) + ((prod >> 11) & 1) + p);
}

static int16_t clip_line16(const vrec *v0, const vrec *v1, vrec *oa, vrec *ob)
{
    int ysh = g_clip_shift[1], ydir = g_clip_dir[1];
    int16_t A[3] = {rnd(v0->x), rnd(v0->y), rnd(v0->z)}, B[3] = {rnd(v1->x), rnd(v1->y), rnd(v1->z)};
    if (ysh) {
        if (ydir) {
            A[2] = sar16(A[2], ysh);
            B[2] = sar16(B[2], ysh);
        } else
            for (int k = 0; k < 2; k++) {
                A[k] = sar16(A[k], ysh);
                B[k] = sar16(B[k], ysh);
            }
    }
    uint16_t flags = 0;
    for (int iter = 8; iter; iter--) {
        int ca = (A[1] > A[2] ? 1 : 0) | (A[1] < (int16_t)-A[2] ? 2 : 0);
        int cb = (B[1] > B[2] ? 1 : 0) | (B[1] < (int16_t)-B[2] ? 2 : 0);
        if (ca & cb) { flags = 0xffff; break; }
        if (!(ca | cb)) break;
        int16_t *P, *C;
        int s;
        if (ca) { P = A; C = B; s = (ca & 1) ? 1 : -1; flags |= 1; }
        else { P = B; C = A; s = (cb & 1) ? 1 : -1; flags |= 2; }
        int32_t pd = (int32_t)P[2] - s * (int32_t)P[1], cd = (int32_t)C[2] - s * (int32_t)C[1];
        int32_t num = shl32(pd, 12), den = pd - cd;
        uint32_t m = den < 0 ? (uint32_t)-den : (uint32_t)den;
        while (m >= 0x8000) { num >>= 1; den >>= 1; m >>= 1; } /* signed den: sar, not |den| */
        int16_t t = idiv_retry(num, (int16_t)den);
        P[0] = lerp_line(P[0], C[0], t);
        P[1] = lerp_line(P[1], C[1], t);
        P[2] = s > 0 ? P[1] : (int16_t)-P[1];
    }
    int16_t *src[2] = {A, B};
    vrec *dst[2] = {oa, ob};
    for (int e = 0; e < 2; e++) {
        if (!(flags & (1 << e))) continue;
        int16_t *p = src[e];
        int16_t x = p[0], y = p[1], z = p[2];
        if (ydir) z = shl16(z, ysh);
        else {
            x = shl16(x, ysh);
            y = shl16(y, ysh);
        }
        dst[e]->x = (int32_t)((uint32_t)(uint16_t)x << 16);
        dst[e]->y = (int32_t)((uint32_t)(uint16_t)y << 16);
        dst[e]->z = (int32_t)((uint32_t)(uint16_t)z << 16);
    }
    return (int16_t)flags;
}

/* maybe_clip_line 8c12: 32-bit (long projection), bisection a5f5/a748, at most 8 steps */
static int16_t clip_line32(const vrec *v0, const vrec *v1, vrec *oa, vrec *ob)
{
    int ysh = g_clip_shift[1] & 0xff, ydir = g_clip_dir[1];
    int32_t A[3] = {v0->x, v0->y, v0->z}, B[3] = {v1->x, v1->y, v1->z};
    for (int k = 0; k < 3; k++)
        if ((k == 2) == (ydir != 0)) {
            A[k] >>= ysh;
            B[k] >>= ysh;
        }
    int16_t flags = 0, res;
    for (int iter = 0;;) {
        int ca = (A[1] > A[2] ? 1 : 0) | (neg32(A[2]) > A[1] ? 2 : 0);
        int cb = (B[1] > B[2] ? 1 : 0) | (neg32(B[2]) > B[1] ? 2 : 0);
        if (ca & cb) { res = -1; break; }
        if (!ca && !cb) { res = flags; break; }
        if (ca) { flags |= 1; bisect(A, B, A, 1, (ca & 1) ? 1 : -1); }
        else { flags |= 2; bisect(A, B, B, 1, (cb & 1) ? 1 : -1); }
        if (++iter >= 8) { res = flags; break; }
    }
    for (int k = 0; k < 3; k++) /* 1000:05c8 long shl */
        if ((k == 2) == (ydir != 0)) {
            A[k] = shl32(A[k], ysh);
            B[k] = shl32(B[k], ysh);
        }
    if (res & 1) { oa->x = A[0]; oa->y = A[1]; oa->z = A[2]; }
    if (res & 2) { ob->x = B[0]; ob->y = B[1]; ob->z = B[2]; }
    return res;
}

/* draw_line a365 */
static void draw_line(int fi)
{
    uint32_t f = g_m->face_at[fi];
    int i0 = exe_u8(f + 5), i1 = exe_u8(f + 6);
    if (i0 >= g_m->nv || i1 >= g_m->nv) return;
    vrec p, q;
    if (!g_rec->clip) {
        p = *pv(i0);
        q = *pv(i1);
    } else {
        vrec oa = {0, 0, 0, NOT_PROJ, 0}, ob = oa;
        int16_t r = g_r.long_proj ? clip_line32(&g_v[i0], &g_v[i1], &oa, &ob)
                                  : clip_line16(&g_v[i0], &g_v[i1], &oa, &ob);
        if (r < 0) return;
        if (r & 1) { project(&oa); p = oa; }
        else p = *pv(i0);
        if (r & 2) { project(&ob); q = ob; }
        else q = *pv(i1);
    }
    if (getenv("RDEBUG"))
        fprintf(stderr, "  line %d: (%d,%d,%d)->(%d,%d) (%d,%d,%d)->(%d,%d) cw %04x\n", fi, hi(g_v[i0].x), hi(g_v[i0].y), hi(g_v[i0].z), p.sx, p.sy,
                hi(g_v[i1].x), hi(g_v[i1].y), hi(g_v[i1].z), q.sx, q.sy, cw_of(fi));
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
    if (getenv("RDEBUG")) fprintf(stderr, "  sphere %d %d r %d cw %04x v %d %d %d\n", v->sx, v->sy, R, cw_of(fi), g_v[i].x, g_v[i].y, g_v[i].z);
    rs_fill_circle(&g_r.rs, v->sx, v->sy, R, cw_of(fi));
    g_r.faces++;
}

/* type 4: far callback +3 (off, seg) at the projected vertex +7 (EXPLOSIO 1068:3c27; RUNWAY
 * lights 38bf:059d is not ported) */
render_hooks g_render_hooks;

static void draw_callback(int fi)
{
    uint32_t f = g_m->face_at[fi];
    int i = exe_u8(f + 7);
    if (!g_render_hooks.face_cb || i >= g_m->nv || g_v[i].z <= 0) return;
    vrec *v = pv(i);
    g_render_hooks.face_cb(g_rec->obj, exe_u16(f + 3), v->sx, v->sy);
    g_r.faces++;
}

void render_project(int32_t x, int32_t y, int32_t z, int *sx, int *sy) /* world_to_screen 1ec0:591f */
{
    if (g_render_hd) { /* gameplay draw callbacks during the modern pass */
        rhd_project(x, y, z, sx, sy);
        return;
    }
    vrec t = {x, y, z, NOT_PROJ, 0};
    project(&t);
    *sx = t.sx;
    *sy = t.sy;
}

void render_project_plain(int32_t x, int32_t y, int32_t z, int *sx, int *sy) /* 834b -> 8362 */
{
    bool lp = g_r.long_proj;
    g_r.long_proj = false;
    render_project(x, y, z, sx, sy);
    g_r.long_proj = lp;
}

const drec *render_cur_rec(void) { return g_render_hd ? rhd_cur_rec() : g_rec; }

static void dispatch(int fi)
{
    if (g_rec_img && g_rec_img->nf < MODEL_MAX_FACES) g_rec_img->face[g_rec_img->nf++] = (int16_t)fi;
    switch (exe_u8(g_m->face_at[fi]) & 7) {
    case 0: draw_polygon(fi); break;
    case 1: draw_line(fi); break;
    case 2: draw_point(fi); break;
    case 3: draw_sphere(fi); break;
    case 4: draw_callback(fi); break;
    default: break;
    }
}

/* the object centre DS:0d14 = (0:vx, 0:vy, 0:vz) projected */
static void centre(int16_t *sx, int16_t *sy)
{
    vrec t = {(int32_t)((uint32_t)(uint16_t)g_rec->vx << 16), (int32_t)((uint32_t)(uint16_t)g_rec->vy << 16),
              (int32_t)((uint32_t)(uint16_t)g_rec->vz << 16), NOT_PROJ, 0};
    project(&t);
    *sx = t.sx;
    *sy = t.sy;
}

/* 97f7: camera, object and vertex screen offsets of the frame just drawn */
static void image_record(rimage *img, const robj *o)
{
    img->yaw = (int16_t)g_r.yaw, img->pitch = (int16_t)g_r.pitch, img->roll = (int16_t)g_r.roll;
    img->zoom = (int16_t)g_r.zoom;
    img->desc = o->desc;
    img->model = g_m;
    img->frame = g_r.frame;
    img->n = g_rec->n;
    int16_t cx, cy;
    centre(&cx, &cy);
    img->nv = g_m->nv;
    for (int i = 0; i < g_m->nv; i++) {
        img->off[i][0] = (int16_t)(g_v[i].sx - cx);
        img->off[i][1] = (int16_t)(g_v[i].sy - cy);
    }
}

/* 987c: move the recorded vertices with the projected centre and draw the recorded faces */
static void image_replay(const rimage *img)
{
    g_rec->n = (uint8_t)img->n; /* DS:e02a */
    int16_t cx, cy;
    centre(&cx, &cy);
    for (int i = 0; i < g_m->nv; i++) {
        g_v[i].sx = (int16_t)(img->off[i][0] + cx);
        g_v[i].sy = (int16_t)(img->off[i][1] + cy);
    }
    for (int k = 0; k < img->nf; k++) dispatch(img->face[k]);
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
    rimage *img = r->img;
    r->img = NULL;
    if (img && !r->clip) { /* c7d0: replay while nothing changed */
        int32_t age = (int32_t)(g_r.frame - img->frame);
        int32_t c8 = (int32_t)exe_u32(d + 8);
        int16_t rh = (int16_t)(r->dist >> 16), ch = (int16_t)(c8 >> 16);
        bool far_ = rh > ch || (rh == ch && (uint16_t)r->dist < (uint16_t)c8);
        int tol = g_r.view->img_angle;
        if (age >= 0 && age <= g_r.view->img_age && abs((int16_t)(g_r.yaw - img->yaw)) < tol &&
            abs((int16_t)(g_r.pitch - img->pitch)) < tol && abs((int16_t)(g_r.roll - img->roll)) < tol &&
            far_ && img->desc == o->desc && img->model == g_m && img->zoom == g_r.zoom) {
            image_replay(img);
            r->img = img;
            return;
        }
    }
    /* c881: (re)record if cacheable (0x10), unclipped and far beyond the cache distance */
    if (g_r.view->img_on && (o->flags & 0x10) && !r->clip &&
        (int16_t)(exe_u16(d + 0xa) * 4 + 0x13) < (int16_t)(r->dist >> 16)) {
        if (img && (img->model != g_m || img->desc != o->desc)) {
            free(img);
            img = NULL;
        }
        if (!img) img = calloc(1, sizeof *img);
    } else {
        free(img);
        img = NULL;
    }
    memset(g_side, 0, sizeof g_side);
    build_tables(o);
    transform(g_m, r);
    r->img = img;
    if (img) img->nf = 0;
    g_rec_img = img;
    if (g_m->flags & 1) { /* custom draw: SPHERES (c9fc) draws every sphere, no tests */
        for (int i = 0; i < g_m->nf; i++)
            if ((exe_u8(g_m->face_at[i]) & 7) == 3) dispatch(i);
    } else {
        draw_bsp(g_m->root, 0);
    }
    g_rec_img = NULL;
    if (img) image_record(img, o);
}
