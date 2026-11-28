/* render_view 1ec0:3e5a: camera, view setup, grid walk, culling, LOD, painter's sort, horizon.
 * Per-object drawing is in render_obj.c. Addresses refer to seg 1ec0 unless noted. */
#include "render_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exe.h"
#include "fixmath.h"

rstate g_r;

/* aspect: set_aspect_ratio(20, 23) from game_main -> DS:0690 = (20<<16)/23, DS:0694 = (23<<16)/20 */
#define ASPECT_0690 56987
#define ASPECT_0694 75366
#define ASPECT_K 28493 /* low word of (DS:0694 >> 1) */

static int16_t m14(int a, int b) { return (int16_t)(((int32_t)a * b) >> 14); }

/* ------------------------------------------------------------------ descriptors */
static inline uint32_t D(uint16_t desc) { return exe_dsa(desc); }
static inline int16_t desc_radius(uint16_t d) { return exe_s16(D(d) + 2); }
static inline int16_t desc_ry(uint16_t d) /* desc_apply_aspect 5444: +6 = hi16(r * DS:0690) */
{
    return (int16_t)(((int32_t)desc_radius(d) * ASPECT_0690) >> 16);
}

/* ------------------------------------------------------------------ matrices */
void rmat_mul3(const int16_t t[9], int16_t m[9])
{
    int16_t r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            int32_t s = 0;
            for (int k = 0; k < 3; k++) s += (int32_t)t[i * 3 + k] * m[k * 3 + j];
            r[i * 3 + j] = (int16_t)(s >> 14);
        }
    memcpy(m, r, sizeof r);
}

void rmat_from_angles(int16_t m[9], int yaw, int pitch, int roll)
{
    int c = fx_cos(roll), s = fx_sin(roll);
    int16_t rz[9] = {(int16_t)c, (int16_t)s, 0, (int16_t)-s, (int16_t)c, 0, 0, 0, 16384};
    /* the identity entry is never multiplied in a way that matters: use table-free 1.0 */
    rz[8] = 16384;
    memcpy(m, rz, sizeof rz);
    c = fx_cos(pitch), s = fx_sin(pitch);
    int16_t rx[9] = {16384, 0, 0, 0, (int16_t)c, (int16_t)s, 0, (int16_t)-s, (int16_t)c};
    rmat_mul3(rx, m);
    c = fx_cos(yaw), s = fx_sin(yaw);
    int16_t ry[9] = {(int16_t)c, 0, (int16_t)-s, 0, 16384, 0, (int16_t)s, 0, (int16_t)c};
    rmat_mul3(ry, m);
}

static int negang(int a)
{
    a = -a;
    if (a < 0) a += ANG_FULL;
    return a;
}

/* camera_matrices aff7 + camera_build_matrix 6e18 */
static void camera_build(int yaw, int pitch, int roll)
{
    int ny = negang(yaw), np = negang(pitch), nr = negang(roll);
    int cy = fx_cos(ny), sy = fx_sin(ny), cp = fx_cos(np), sp = fx_sin(np), cr = fx_cos(nr), sr = fx_sin(nr);
    int t1 = m14(sp, cr), t2 = m14(sp, sr);
    int16_t *F = g_r.full, *N = g_r.noyaw;
    F[0] = (int16_t)(((int32_t)t2 * sy + (int32_t)cy * cr) >> 14);
    F[1] = m14(cp, sr);
    F[2] = (int16_t)(((int32_t)t2 * cy - (int32_t)sy * cr) >> 14);
    F[3] = (int16_t)(((int32_t)t1 * sy - (int32_t)cy * sr) >> 14);
    F[4] = m14(cp, cr);
    F[5] = (int16_t)(((int32_t)t1 * cy + (int32_t)sy * sr) >> 14);
    F[6] = m14(sy, cp);
    F[7] = (int16_t)-sp;
    F[8] = m14(cy, cp);
    N[0] = (int16_t)cr; N[1] = m14(cp, sr); N[2] = (int16_t)t2;
    N[3] = (int16_t)-sr; N[4] = m14(cp, cr); N[5] = (int16_t)t1;
    N[6] = 0; N[7] = (int16_t)-sp; N[8] = (int16_t)cp;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) g_r.inv[i * 3 + j] = F[j * 3 + i];
    /* DS:0699 set: scale row 1 (y) by 20/23 */
    for (int j = 3; j < 6; j++) {
        F[j] = (int16_t)(((int32_t)(F[j] >> 1) * ASPECT_K) >> 14);
        N[j] = (int16_t)(((int32_t)(N[j] >> 1) * ASPECT_K) >> 14);
    }
}

/* matrix_mul_vec af61: out_i = hi16((sum_j M[i][j] * v_j) << 2) */
static void mat_vec(const int16_t m[9], const int16_t v[3], int16_t out[3])
{
    for (int i = 0; i < 3; i++) {
        int32_t s = (int32_t)m[i * 3] * v[0] + (int32_t)m[i * 3 + 1] * v[1] + (int32_t)m[i * 3 + 2] * v[2];
        out[i] = (int16_t)((uint32_t)s << 2 >> 16);
    }
}

/* ------------------------------------------------------------------ view setup */
static uint32_t isqrt32(uint32_t n) /* 7a8d, returns 16.16 */
{
    int k = 0;
    while ((n >> 16) >= 4) { n >>= 2; k++; }
    n <<= 12;
    uint32_t r = 0;
    for (uint32_t b = 0x8000; b; b >>= 1)
        if ((r | b) * (r | b) <= n) r |= b;
    return k <= 6 ? (r << 16) >> (6 - k) : (r << 16) << (k - 6);
}

static int32_t fixdiv(int32_t num, int32_t den) /* 2cc5:00fe */
{
    bool neg = (num < 0) != (den < 0);
    uint32_t a = (uint32_t)(num < 0 ? -num : num), b = (uint32_t)(den < 0 ? -den : den);
    while (b >> 16) { a >>= 1; b >>= 1; }
    uint32_t q;
    if (!b || (a >> 16) >= b) q = 0x7fff0000u;
    else q = (uint32_t)(((uint64_t)a << 16) / b);
    return neg ? -(int32_t)q : (int32_t)q;
}

static int32_t lmul(int32_t a, int32_t b) /* 2cc5:009c */
{
    bool neg = (a < 0) != (b < 0);
    uint64_t p = (uint64_t)(a < 0 ? -(int64_t)a : a) * (uint64_t)(b < 0 ? -(int64_t)b : b);
    int32_t r = (int32_t)(p >> 16);
    return neg ? -r : r;
}

static void view_setup(void)
{
    int32_t f = 1 << g_r.zoom;
    int32_t hw = g_r.vw >> 1, hh = g_r.vh >> 1;
    uint32_t L = isqrt32((uint32_t)(f * f + hw * hw));
    g_r.slope[0] = (int16_t)(fixdiv(f << 16, (int32_t)L) >> 2);
    g_r.slope[1] = (int16_t)(fixdiv(hw << 16, (int32_t)L) >> 2);
    L = isqrt32((uint32_t)(f * f + hh * hh));
    g_r.slope[2] = (int16_t)(fixdiv(f << 16, (int32_t)L) >> 2);
    g_r.slope[3] = (int16_t)(fixdiv(hh << 16, (int32_t)L) >> 2);

    /* 6f8c: frustum corner rays in world space -> 99de band tables for the 9958 test */
    int s = 9 - g_r.zoom;
    int32_t X = s >= 0 ? (int32_t)g_r.vw << s : (int32_t)g_r.vw >> -s;
    int32_t Y = s >= 0 ? (int32_t)g_r.vh << s : (int32_t)g_r.vh >> -s;
    X = (int32_t)(int16_t)X << 16;
    Y = (int32_t)(int16_t)Y << 16;
    Y = lmul(Y, ASPECT_0694);
    int16_t corner[4][3] = {{(int16_t)(-X >> 16), (int16_t)(Y >> 16), 0x400}, {(int16_t)(X >> 16), (int16_t)(Y >> 16), 0x400},
                            {(int16_t)(-X >> 16), (int16_t)(-Y >> 16), 0x400}, {(int16_t)(X >> 16), (int16_t)(-Y >> 16), 0x400}};
    int16_t w[4][3];
    bool up = true;
    int32_t minx = 0, maxx = 0, minz = 0, maxz = 0;
    for (int i = 0; i < 4; i++) {
        mat_vec(g_r.inv, corner[i], w[i]);
        if (w[i][1] <= 10) up = false;
        int32_t cx = (int32_t)w[i][0] << 16, cz = (int32_t)w[i][2] << 16;
        if (cx < minx) minx = cx;
        if (cx > maxx) maxx = cx;
        if (cz < minz) minz = cz;
        if (cz > maxz) maxz = cz;
    }
    g_r.sky_only = up;
    minx >>= 8; maxx >>= 8; minz >>= 8; maxz >>= 8;
    for (int i = 0; i < 10; i++) {
        g_r.bmin_x[i] = (minx << i) + g_r.cam[0];
        g_r.bmax_x[i] = (maxx << i) + g_r.cam[0];
        g_r.bmin_z[i] = (minz << i) + g_r.cam[2];
        g_r.bmax_z[i] = (maxz << i) + g_r.cam[2];
    }
}

/* maybe_view_setup_proj_shifts 3d26 / calc_norm_shift 3dde: guard-band clip shifts */
int16_t g_clip_shift[2], g_clip_dir[2];
static void norm_shift(int32_t v, int16_t *shift, int16_t *dir)
{
    if (v >= 0x10000) {
        int s = 0;
        while (((int64_t)1 << (16 + s)) < v) s++;
        *dir = 0;
        *shift = (int16_t)s;
    } else {
        *dir = 1;
        if (v <= 0) { *shift = 16; return; }
        int s = 0;
        while (((int64_t)v << (s + 1)) <= 0x10000) s++;
        *shift = (int16_t)s;
    }
}

/* draw_horizon 7cf6: horizon point = (0, 0, 30000) through the no-yaw matrix, projected long */
static int16_t hz_qlong(int32_t num, int32_t den, int zoom)
{
    if (!den) return num > 0 ? 0x7f00 : num == 0 ? 0 : (int16_t)0x8100;
    bool neg = (num < 0) != (den < 0);
    uint64_t A = (uint64_t)(num < 0 ? -(int64_t)num : num) << zoom;
    uint32_t b = (uint32_t)(den < 0 ? -(int64_t)den : den);
    int cnt = 0;
    while ((int16_t)(A >> 32) >= (int16_t)(b >> 16) && cnt < 64) {
        if ((int16_t)(b >> 16) < 0x4000) b <<= 1;
        else A >>= 1;
        cnt++;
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

static int16_t addov16(int a, int b)
{
    int r = a + b;
    return (r > 32767 || r < -32768) ? 0x7f00 : (int16_t)r;
}

static void rhorizon(uint8_t sky, uint8_t ground)
{
    int32_t v[3] = {0, 0, 30000};
    int32_t o[3];
    for (int i = 0; i < 3; i++) {
        int32_t s = 0;
        for (int j = 0; j < 3; j++) s += (int32_t)g_r.noyaw[i * 3 + j] * v[j];
        o[i] = (int32_t)((uint32_t)s << 2);
    }
    rs_horizon h = {0};
    h.col_a = sky;
    h.col_b = ground;
    h.pitch = g_r.pitch;
    h.roll = g_r.roll;
    h.hx = addov16(g_r.cx, hz_qlong(o[0], o[2], g_r.zoom));
    h.hy = addov16(g_r.cy, -hz_qlong(o[1], o[2], g_r.zoom));
    h.aspect_x = ASPECT_0690;
    h.aspect_y = ASPECT_0694;
    rs_draw_horizon(&g_r.rs, &h);
}

/* ------------------------------------------------------------------ detail */
static uint16_t g_cull[0x10000 / 2], g_lod[0x10000 / 2];
static bool g_detail_set;

void render_set_detail(int detail)
{
    int k = detail >= 2 ? 0xff : 0x7f;
    for (uint32_t d = 0; d < 0x10000; d += 2) {
        g_cull[d / 2] = exe_u16(D((uint16_t)d) + 0xe);
        g_lod[d / 2] = exe_u16(D((uint16_t)d) + 0x10);
    }
    for (int i = 0; i < 106; i++) {
        uint16_t d = exe_u16(0x2bed0u + 2u * (unsigned)i);
        int e = (int16_t)g_cull[d / 2], f = (int16_t)g_lod[d / 2];
        if (detail < 1)
            for (int j = 0; j < 38; j++)
                if (exe_u16(0x2bed0u + 0x122u + 2u * (unsigned)j) == d) f = 0;
        /* desc_init_lod 5aa7 */
        int fl = (int16_t)((exe_u32(D(d) + 8) << 3) >> 16);
        if (fl < 8) fl = 8;
        if (e < fl) fl = e;
        int e2 = e * k / 255;
        if (e2 < fl) e2 = fl;
        if (f > e2) f = e2;
        g_cull[d / 2] = (uint16_t)e2;
        g_lod[d / 2] = (uint16_t)f;
    }
    g_detail_set = true;
}

uint16_t render_cull_dist(uint16_t d)
{
    if (!g_detail_set) render_set_detail(2);
    return g_cull[d / 2];
}

uint16_t render_lod_dist(uint16_t d)
{
    if (!g_detail_set) render_set_detail(2);
    return g_lod[d / 2];
}

/* ------------------------------------------------------------------ world grid */
void rworld_init(rworld *w, int32_t size_x, int32_t size_z)
{
    memset(w, 0, sizeof *w);
    w->gw = (int)((size_x + 0xffff) >> 16);
    w->gh = (int)((size_z + 0xffff) >> 16);
    if (w->gw < 1) w->gw = 1;
    if (w->gh < 1) w->gh = 1;
    if (w->gw > RW_GRID_MAX) w->gw = RW_GRID_MAX;
    if (w->gh > RW_GRID_MAX) w->gh = RW_GRID_MAX;
    w->cappool = 4096;
    w->pool = calloc((size_t)w->cappool, sizeof *w->pool);
}

robj *rworld_add(rworld *w, uint16_t desc, int32_t x, int32_t y, int32_t z, int yaw, bool global)
{
    if (w->npool >= w->cappool) return NULL;
    robj *o = &w->pool[w->npool++];
    o->desc = desc;
    o->x = x;
    o->y = y;
    o->z = z;
    o->yaw = (int16_t)yaw;
    o->flags = (uint16_t)(OBJ_ACTIVE | exe_u16(D(desc) + 0x2a));
    if (!yaw) o->flags |= OBJ_STATIC; /* world_add_object_auto 4c02 */
    if (global) {
        o->flags |= 0x8000; /* marker: global list, linked in rworld_build */
    }
    return o;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void rworld_build(rworld *w)
{
    /* world_build_grid b80a: bin grid objects (list_push_head: reverse insertion order);
     * global objects are pushed to the front of world+0xc (descriptor_add_instance 4c3c). */
    for (int i = 0; i < w->npool; i++) {
        robj *o = &w->pool[i];
        if (o->flags & 0x8000) {
            o->flags &= ~0x8000;
            o->next = w->global;
            w->global = o;
            continue;
        }
        int col = clampi((int)((o->x >> 8) / 0x10000), 0, w->gw - 1);
        int row = clampi((int)((o->z >> 8) / 0x10000), 0, w->gh - 1);
        robj **c = &w->cell[row * w->gw + col];
        o->next = *c;
        *c = o;
    }
    /* neighbour lists: cell c lists every cell k holding an object whose cull range reaches c */
    int nc = w->gw * w->gh;
    uint32_t mask[RW_GRID_MAX * RW_GRID_MAX] = {0};
    for (int k = 0; k < nc; k++)
        for (robj *o = w->cell[k]; o; o = o->next) {
            int32_t e = (int16_t)render_cull_dist(o->desc);
            int32_t R = e << 16;
            int c0 = clampi((o->x - R) >> 24, 0, w->gw - 1), c1 = clampi((o->x + R) >> 24, 0, w->gw - 1);
            int r0 = clampi((o->z - R) >> 24, 0, w->gh - 1), r1 = clampi((o->z + R) >> 24, 0, w->gh - 1);
            for (int r = r0; r <= r1; r++)
                for (int c = c0; c <= c1; c++) {
                    int ci = r * w->gw + c;
                    if (ci == k) continue;
                    /* maybe_obj_within_range 7962 */
                    int32_t lx = (int32_t)c << 24, lz = (int32_t)r << 24, d = 0;
                    if (o->x < lx) d += lx - o->x;
                    else if (o->x > lx + (1 << 24)) d += o->x - (lx + (1 << 24));
                    if (o->z < lz) d += lz - o->z;
                    else if (o->z > lz + (1 << 24)) d += o->z - (lz + (1 << 24));
                    if ((int16_t)(d >> 16) <= e) mask[ci] |= 1u << k;
                }
        }
    for (int c = 0; c < nc; c++) {
        if (!mask[c]) continue;
        w->nbr[c] = malloc(sizeof(int16_t) * (size_t)(nc + 1));
        int n = 0;
        for (int k = 0; k < nc; k++)
            if (mask[c] & (1u << k)) w->nbr[c][n++] = (int16_t)k;
        w->nbr[c][n] = -1;
    }
}

void rworld_free(rworld *w)
{
    for (int i = 0; i < RW_GRID_MAX * RW_GRID_MAX; i++) free(w->nbr[i]);
    free(w->pool);
    memset(w, 0, sizeof *w);
}

/* ------------------------------------------------------------------ culling */
#define MAXREC 512
static drec g_rec[MAXREC];
static int g_nrec;
static drec *g_batch[MAXREC];
static int g_nbatch;
static drec *g_head;

/* bounds test 9958: world XZ box of the view pyramid out to the object's cull band */
static bool bounds_ok(const robj *o, uint16_t d)
{
    int s = exe_s16(D(d) + 0x16);
    if (s >= 20) return true;
    if (s < 10) s = 10;
    int i = s - 10;
    int32_t r = (int32_t)exe_u32(D(d) + 8);
    return o->x + r >= g_r.bmin_x[i] && o->x - r <= g_r.bmax_x[i] && o->z + r >= g_r.bmin_z[i] && o->z - r <= g_r.bmax_z[i];
}

/* object_to_view 67bf */
static void object_to_view(const robj *o, drec *r)
{
    uint16_t d = o->desc;
    int sh = (int8_t)exe_u8(D(d) + 0xc);
    int32_t p[3] = {o->x - g_r.cam[0], o->y - g_r.cam[1], o->z - g_r.cam[2]};
    uint32_t v[3];
    for (int a = 0; a < 3; a++) {
        int32_t t = sh > 0 ? p[a] >> sh : (int32_t)((uint32_t)p[a] << -sh);
        v[a] = (uint32_t)t << 8;
    }
    int m = 0;
    for (int a = 0; a < 3; a++) {
        int16_t h = (int16_t)(v[a] >> 16);
        m |= (uint16_t)(h < 0 ? -h : h);
    }
    int16_t mm = (int16_t)(m + desc_radius(d) + 1);
    int n;
    if (mm >= 0x2000) n = 0;
    else if (mm >= 0x1000) n = 1;
    else if (mm >= 0x800) n = 2;
    else if (mm >= 0x400) n = 3;
    else if (mm >= 0x200) n = 4;
    else if (mm >= 0x100) n = 5;
    else if (mm >= 0x80) n = 6;
    else {
        int8_t al = (int8_t)mm; /* the remaining compares use AL only */
        if (al >= 0x40) n = 7;
        else if (al >= 0x20) n = 8;
        else if (al >= 0x10) n = 9;
        else if (al >= 8) n = 10;
        else if (al >= 4) n = 11;
        else if (al >= 2) n = 12;
        else n = 13;
    }
    r->n = (uint8_t)n;
    int16_t h[3];
    for (int a = 0; a < 3; a++) h[a] = (int16_t)((v[a] << n) >> 16);
    int16_t out[3];
    mat_vec(g_r.full, h, out);
    r->vx = out[0];
    r->vy = out[1];
    r->vz = out[2];
}

static int32_t shn(int32_t p, int n) { return n >= 2 ? p >> (n - 2) : (int32_t)((uint32_t)p << (2 - n)); }

/* frustum_test_sphere 65f0 */
static bool frustum_test(const robj *o, drec *r)
{
    int16_t rad = desc_radius(o->desc), rx = rad, ry = desc_ry(o->desc);
    if ((r->vz >> r->n) + rad < 0) return false;
    int16_t P = (int16_t)(shn((int32_t)r->vx * g_r.slope[0], r->n) >> 16);
    int16_t Zx = (int16_t)(shn((int32_t)r->vz * g_r.slope[1], r->n) >> 16);
    int16_t Q = (int16_t)(shn((int32_t)r->vy * g_r.slope[2], r->n) >> 16);
    int16_t Zy = (int16_t)(shn((int32_t)r->vz * g_r.slope[3], r->n) >> 16);
    int A = Zx + P, B = Zx - P, C = Zy + Q, Dd = Zy - Q;
    if (Dd < -ry || C < -ry || A < -rx || B < -rx) return false;
    if (Dd > ry && C > ry && A > rx && B > rx) {
        r->clip = 0;
        return true;
    }
    r->clip = (uint8_t)((Dd <= ry) | (C <= ry) << 1 | (A <= rx) << 2 | (B <= rx) << 3);
    return true;
}

/* cull_object 6b0f (still frame: no skip-once / partial-last-time bookkeeping) */
static bool cull_object(robj *o, drec *r)
{
    if (!(o->flags & OBJ_ACTIVE)) return false;
    if (g_r.sky_only && (o->flags & OBJ_SKYHIDE)) return false;
    uint16_t d = o->desc;
    int32_t dx = o->x - g_r.cam[0], dy = o->y - g_r.cam[1], dz = o->z - g_r.cam[2];
    int32_t dist = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) + (dz < 0 ? -dz : dz);
    r->dist = dist;
    uint16_t Dh = (uint16_t)((uint32_t)dist >> 16) + 1;
    int lod = 1 - (render_cull_dist(d) < Dh) - (render_lod_dist(d) < Dh);
    if (lod < 0) return false;
    if (!bounds_ok(o, d)) return false;
    object_to_view(o, r);
    if (!frustum_test(o, r)) return false;
    const model *m = model_get(d);
    if (!m) return false;
    const msub *s = &m->sub[lod];
    if (!s->present) return false; /* header pointer 0: nothing to draw */
    r->model = s;
    r->mdl = m;
    return true;
}

/* drawrec_compare 6ca1 */
static int cmp(const drec *a, const drec *b)
{
    uint8_t la = exe_u8(D(a->obj->desc)), lb = exe_u8(D(b->obj->desc));
    if (la < lb) return -1;
    if (la > lb) return 1;
    if (la < 0x80) return 0;
    int16_t ah = (int16_t)(a->dist >> 16), bh = (int16_t)(b->dist >> 16);
    if (ah > bh) return -1;
    if (ah < bh) return 1;
    uint16_t al = (uint16_t)a->dist, bl = (uint16_t)b->dist;
    if (al > bl) return -1;
    return al == bl ? 0 : 1;
}

/* qsort_ptrs c652 (inclusive bounds), reproduced for identical tie order */
static void qsort_ptrs(drec **lo, drec **hi)
{
    drec **i = lo, **j = hi + 1, *t;
    for (;;) {
        if (lo >= hi) return;
    scan:
        for (;;) { i++; if (i >= hi) break; if (cmp(*i, *lo) > 0) break; }
        for (;;) { j--; if (j <= lo) break; if (cmp(*j, *lo) < 0) break; }
        if (j > i) { t = *i; *i = *j; *j = t; goto scan; }
        t = *lo; *lo = *j; *j = t;
        if ((j - lo) < (hi - j)) {
            qsort_ptrs(lo, j - 1);
            lo = j + 1;
            i = lo;
            j = hi + 1;
        } else {
            qsort_ptrs(j + 1, hi);
            hi = j - 1;
            i = lo;
        }
    }
}

static void batch_flush(void)
{
    int n = g_nbatch;
    g_nbatch = 0;
    if (n <= 0) return;
    /* drawlist_sort c5f0 */
    for (int i = 0; i < n - 1; i++)
        if (cmp(g_batch[i], g_batch[i + 1]) > 0) { qsort_ptrs(g_batch, g_batch + n - 1); break; }
    /* drawlist_merge 3c5e */
    drec **link = &g_head;
    for (int i = 0; i < n; i++) {
        drec *e = g_batch[i];
        while (*link && cmp(e, *link) > 0) link = &(*link)->next;
        e->next = *link;
        *link = e;
        link = &e->next;
    }
}

void (*g_render_drawn)(const robj *o);

/* cull_object_list 6cf6 with start 0 / stride 1 */
static void cull_list(robj *o)
{
    for (; o; o = o->next) {
        if (o->flags & OBJ_QUEUED) continue;
        if (g_nrec >= MAXREC) return;
        drec *r = &g_rec[g_nrec];
        memset(r, 0, sizeof *r);
        r->obj = o;
        if (cull_object(o, r)) {
            o->flags |= OBJ_QUEUED;
            g_nrec++;
            g_batch[g_nbatch++] = r;
            if (g_render_drawn) g_render_drawn(o);
        }
    }
}

/* Pre-draw hooks (model header +2/+4, called by draw_object c6fa) toggle draw-tree nodes between
 * 0x03 (list) and 0x01 (empty leaf). Only the Su-25's is ported: 38bf:02f2 shows the near
 * model's node DS:a487 (6 faces: landing gear) only for the player with FM +0x1a6 set. */
static void predraw_hook(const drec *r)
{
    const msub *m = r->model;
    if (m->hdr == exe_dsa(0xa007) && exe_dsa(0xa487) < g_exe.len)
        g_exe.img[exe_dsa(0xa487)] = (r->obj->flags & OBJ_GEAR) ? 3 : 1;
}

void render_view(framebuffer *fb, rworld *w, const rcamera *cam, rstats *st)
{
    raster *rs = &g_r.rs;
    rs_init(rs, fb->pixels, SCREEN_W, SCREEN_W, SCREEN_H);
    rs_set_clip(rs, cam->vx, cam->vy, cam->vw, cam->vh);
    g_r.cx = rs->view_cx;
    g_r.cy = rs->view_cy;
    g_r.vw = (int16_t)cam->vw;
    g_r.vh = (int16_t)cam->vh;
    g_r.cam[0] = cam->x;
    g_r.cam[1] = cam->y;
    g_r.cam[2] = cam->z;
    g_r.yaw = cam->yaw;
    g_r.pitch = cam->pitch;
    g_r.roll = cam->roll;
    g_r.zoom = cam->zoom;
    g_r.faces = 0;
    camera_build(cam->yaw, cam->pitch, cam->roll);
    view_setup();
    norm_shift((int32_t)(((int64_t)(cam->vw / 2) << 16) >> cam->zoom), &g_clip_shift[0], &g_clip_dir[0]);
    norm_shift((int32_t)(((int64_t)(cam->vh / 2) << 16) >> cam->zoom), &g_clip_shift[1], &g_clip_dir[1]);

    g_nrec = g_nbatch = 0;
    g_head = NULL;
    for (int i = 0; i < w->npool; i++) w->pool[i].flags &= ~OBJ_QUEUED;
    int col = clampi(cam->x >> 24, 0, w->gw - 1), row = clampi(cam->z >> 24, 0, w->gh - 1);
    int cell = row * w->gw + col;
    cull_list(w->cell[cell]);
    batch_flush();
    if (w->nbr[cell])
        for (int16_t *k = w->nbr[cell]; *k >= 0; k++) {
            cull_list(w->cell[*k]);
            batch_flush();
        }
    cull_list(w->global);
    batch_flush();

    /* draw_horizon 7cf6(sky = world+1, ground = world+0) */
    rhorizon(w->sky, w->ground);

    int n = 0;
    bool dbg = getenv("RDEBUG") != NULL;
    for (drec *r = g_head; r; r = r->next, n++) {
        if (dbg)
            fprintf(stderr, "obj %-8s rel %7d %6d %7d yaw %4d lod %d view %6d %6d %6d n%2d clip %x\n", r->mdl->name,
                    (r->obj->x - cam->x) >> 8, (r->obj->y - cam->y) >> 8, (r->obj->z - cam->z) >> 8, r->obj->yaw,
                    r->model == &r->mdl->sub[1], r->vx, r->vy, r->vz, r->n, r->clip);
        predraw_hook(r);
        if (g_render_hooks.predraw) g_render_hooks.predraw(r->obj);
        rdraw_object(r);
    }
    if (g_render_hooks.post) g_render_hooks.post(g_head); /* 1ec0:437b: DS:0114 -> 1068:2d2f */
    if (st) {
        st->objects_drawn = n;
        st->faces_drawn = g_r.faces;
    }
}
