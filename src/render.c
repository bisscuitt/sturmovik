/* render_view 1ec0:3e5a: camera, view setup, grid walk, culling, LOD, painter's sort, horizon.
 * Per-object drawing is in render_obj.c. Addresses refer to seg 1ec0 unless noted. */
#include "render_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exe.h"
#include "fixmath.h"
#include "geom.h"

rstate g_r;

/* group descriptors: 0x4a bytes, near_alloc'd from the near heap DS:0684 at DS:ef70 + 0x60 k
 * (past the EXE image); it has room for RW_MAX_GROUPS of them */
#define GDESC_BASE 0xef70u
#define GDESC_STEP 0x60
#define GDESC_SIZE 0x4a
static unsigned g_gdesc_next = GDESC_BASE;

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

/* camera_matrices aff7(roll, pitch, yaw, noyaw, full): world->camera, unscaled */
static void camera_matrices(int yaw, int pitch, int roll, int16_t *F, int16_t *N)
{
    int ny = negang(yaw), np = negang(pitch), nr = negang(roll);
    int cy = fx_cos(ny), sy = fx_sin(ny), cp = fx_cos(np), sp = fx_sin(np), cr = fx_cos(nr), sr = fx_sin(nr);
    int t1 = m14(sp, cr), t2 = m14(sp, sr);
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
}

/* camera_build_matrix 6e18 */
static void camera_build(int yaw, int pitch, int roll)
{
    int16_t *F = g_r.full, *N = g_r.noyaw;
    camera_matrices(yaw, pitch, roll, F, N);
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

/* draw_horizon 7cf6: horizon point = (0, view+0x50, 30000) through the no-yaw matrix, projected
 * long; view+0x50 = (world+2 * 30000) >> zoom, world+2 (DS:00e4) is 1 */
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
    int32_t v[3] = {0, (int16_t)((30000 * 1) >> g_r.zoom), 30000};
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

/* update_look_marker 1ec0:b2f0: the camera matrix is rebuilt for (look yaw, look pitch, 0)
 * (camera_build_matrix 6e18, left in DS:de66 as in the original), the nose (0, 0, 30000) goes
 * through it (af51) and world_to_screen 591f projects it with the last view's settings. */
void render_look_marker(int yaw, int pitch, int *sx, int *sy)
{
    if (!yaw && !pitch) {
        *sx = g_r.cx;
        *sy = g_r.cy;
        return;
    }
    g_r.yaw = yaw, g_r.pitch = pitch, g_r.roll = 0;
    camera_build(yaw, pitch, 0);
    int32_t v[3] = {0, 0, 30000 << 16};
    geom_mat_mul_long(g_r.full, v);
    if ((int16_t)(v[2] >> 16) < 0 || v[2] == 0) {
        *sx = *sy = 10000;
        return;
    }
    render_project_plain(v[0], v[1], v[2], sx, sy);
}

/* maybe_rotate_vector_angles 1ec0:b174: the camera angles turned by the look offsets: the
 * forward (0,0,1000) and right (1000,0,0) vectors through the look matrix then the camera
 * matrix, back to yaw / pitch / roll with atan2_angle */
void render_look_angles(int yaw, int pitch, int roll, int ly, int lp, int *oy, int *op, int *orl)
{
    if (!ly && !lp) {
        *oy = yaw, *op = pitch, *orl = roll;
        return;
    }
    if ((int16_t)ly < 0) ly = (int16_t)(ly + 0xb40);
    if ((int16_t)lp < 0) lp = (int16_t)(lp + 0xb40);
    int32_t f[3] = {0, 0, 1000 << 16}, r[3] = {1000 << 16, 0, 0};
    int16_t m[9], n[9];
    rmat_from_angles(m, ly, lp, 0);
    geom_mat_mul_long(m, f);
    geom_mat_mul_long(m, r);
    rmat_from_angles(m, yaw, pitch, roll);
    geom_mat_mul_long(m, f);
    geom_mat_mul_long(m, r);
    int16_t Y = (int16_t)geom_atan2((int16_t)((uint32_t)f[2] >> 16), (int16_t)((uint32_t)-f[0] >> 16), 0, 0);
    camera_matrices(Y, 0, 0, m, n);
    int32_t v[3] = {f[0], f[1], f[2]};
    geom_mat_mul_long(m, v);
    int16_t P = (int16_t)geom_atan2((int16_t)((uint32_t)v[2] >> 16), (int16_t)((uint32_t)v[1] >> 16), 0, 0);
    camera_matrices(Y, P, 0, m, n);
    int32_t w[3] = {r[0], r[1], r[2]};
    geom_mat_mul_long(m, w);
    int16_t Rl = (int16_t)geom_atan2((int16_t)((uint32_t)w[0] >> 16), (int16_t)-(int16_t)((uint32_t)w[1] >> 16), 0, 0);
    *oy = Y, *op = P, *orl = Rl;
}

/* ------------------------------------------------------------------ detail */
/* Descriptor cull/LOD distances (+0xe/+0x10) and their templates (+0x46/+0x48) change at run
 * time, so they are kept here for every descriptor, starting from the EXE's values:
 *   desc_init_lod 5aa7: +0xe/+0x10 = template, +0xe = +0xe * k / 255 (k = DS:06ef), floored at
 *     min(template, max(8, hi16(radius << 3))), +0x10 = min(+0x10, +0xe)
 *   38bf:05a0(p) (set_detail_level, p = level > 1): when p differs from DS:34ce, the 38 built-in
 *     descriptors 3bed:0122 lose (p 0) or get back (p 1) their near-LOD template, then
 *     desc_init_lod
 *   model_load 4cfb (all built-ins once, after the config): template = current, desc_init_lod
 *   apply_detail_level 1068:ad02: k = 0xff at HIGH, else 0x7f, desc_init_lod for every object
 * The quirks follow: a game started at MEDIUM keeps its near LODs (the config zeroes the
 * templates before model_load copies them back), switching to MEDIUM in flight loses them. */
static uint16_t g_e[0x10000 / 2], g_f[0x10000 / 2], g_te[0x10000 / 2], g_tf[0x10000 / 2];
static uint16_t g_saved[38];   /* 3bed:00d6 */
static int g_tplstate;         /* DS:34ce */
static uint8_t g_k;            /* DS:06ef */
static bool g_detail_set;

#define BUILTIN_TABLE 0x2bed0u /* 3bed:0000, 0-terminated */
#define NEARLOD_TABLE (BUILTIN_TABLE + 0x122u)

static void desc_init_lod(uint16_t d)
{
    int i = d / 2;
    g_e[i] = g_te[i];
    g_f[i] = g_tf[i];
    int16_t e = (int16_t)((int16_t)g_e[i] * (int32_t)g_k / 0xff); /* muldiv 2cc5:01b6 */
    int16_t fl = (int16_t)((exe_u32(D(d) + 8) << 3) >> 16);
    if (fl < 8) fl = 8;
    if ((int16_t)g_te[i] < fl) fl = (int16_t)g_te[i];
    if (e < fl) e = fl;
    g_e[i] = (uint16_t)e;
    if ((int16_t)g_f[i] > e) g_f[i] = (uint16_t)e;
}

static void detail_templates(int p) /* 38bf:05a0 */
{
    if (p == g_tplstate || g_tplstate == -1) return;
    for (int j = 0; j < 38; j++) {
        uint16_t d = exe_u16(NEARLOD_TABLE + 2u * (unsigned)j);
        if (p == 1) {
            g_tf[d / 2] = g_saved[j];
        } else {
            g_saved[j] = g_tf[d / 2];
            g_tf[d / 2] = 0;
        }
        desc_init_lod(d);
    }
    g_tplstate = p;
}

static void detail_startup(int detail)
{
    for (uint32_t d = 0; d < 0x10000; d += 2) {
        g_e[d / 2] = exe_u16(D((uint16_t)d) + 0xe);
        g_f[d / 2] = exe_u16(D((uint16_t)d) + 0x10);
        g_te[d / 2] = exe_u16(D((uint16_t)d) + 0x46);
        g_tf[d / 2] = exe_u16(D((uint16_t)d) + 0x48);
    }
    g_tplstate = (int16_t)exe_u16(D(0x34ce));
    g_k = exe_u8(D(0x06ef));
    detail_templates(detail > 1); /* parse_config_and_args 3857:0302: set_detail_level */
    for (int i = 0; i < 256; i++) { /* maybe_models_load_all 38bf:000a */
        uint16_t d = exe_u16(BUILTIN_TABLE + 2u * (unsigned)i);
        if (!d) break;
        g_te[d / 2] = g_e[d / 2];
        g_tf[d / 2] = g_f[d / 2];
        desc_init_lod(d);
    }
    g_detail_set = true;
}

void render_detail_startup(int detail)
{
    if (!g_detail_set) detail_startup(detail);
}

static void each_object(robj *o, void (*fn)(robj *))
{
    for (; o; o = o->next) {
        fn(o);
        if (o->flags & OBJ_GROUP) each_object(o->child, fn);
    }
}

static int g_detail_now;
static void detail_flag(robj *o) /* maybe_set_object_detail_flag 2ea2:09d1 */
{
    uint16_t d = o->desc;
    if (d == 0x9396 || d == 0x8f48 || d == 0x9d64 || d == 0x517c || d == 0xa6a6 || d == 0xa7b4) {
        if (!g_detail_now) o->flags &= ~OBJ_ACTIVE;
        else o->flags |= OBJ_ACTIVE;
    }
}
static void detail_lod(robj *o) { desc_init_lod(o->desc); }

static void world_each(rworld *w, void (*fn)(robj *)) /* world_foreach_object 57ed */
{
    each_object(w->global, fn);
    for (int c = 0; c < w->gw * w->gh; c++) each_object(w->cell[c], fn);
}

void render_set_detail(rworld *w, int detail)
{
    render_detail_startup(detail);
    /* set_detail_level 2ea2:0a1d */
    g_detail_now = detail;
    detail_templates(detail > 1);
    if (w) world_each(w, detail_flag);
    /* apply_detail_level 1068:ad02 -> 1ec0:5b39 */
    g_k = detail > 1 ? 0xff : 0x7f;
    if (w) world_each(w, detail_lod);
}

#define DESC_STARS 0x9e56
#define DESC_SPHERES 0x9a7c

void render_add_sky_objects(rworld *w, int tod, int detail, robj **stars, robj **spheres)
{
    render_detail_startup(detail);
    *stars = rworld_add(w, DESC_STARS, 0, 0, 0, 0, true);
    (*stars)->flags = 0x201 | 0x8000; /* + the global-list marker */
    if (!((tod == 1 || tod == 2) && detail > 1)) (*stars)->flags &= ~OBJ_ACTIVE;
    *spheres = rworld_add(w, DESC_SPHERES, 0, 0, 0, 0, true);
    (*spheres)->flags |= 0x200; /* mission_init reuses STARS' template, flags 0x201 */
    if (detail < 1) (*spheres)->flags &= ~OBJ_ACTIVE;
    g_e[DESC_SPHERES / 2] = 9; /* 38bf:04d0(0x9c4, ...): hi16(2500 << 8) */
}

void render_sky_objects_update(robj *stars, robj *spheres, int tod, int detail) /* 1068:ac81 */
{
    if (stars) {
        if ((tod == 1 || tod == 2) && detail > 1) stars->flags |= OBJ_ACTIVE; /* 38bf:047e */
        else stars->flags &= ~OBJ_ACTIVE;
    }
    if (spheres) {
        if (detail >= 1) spheres->flags |= OBJ_ACTIVE; /* 1068:ad2a -> 38bf:057e */
        else spheres->flags &= ~OBJ_ACTIVE;
    }
}

void render_follow_camera(robj *stars, robj *spheres, const rcamera *c)
{
    if (spheres) {
        int sh = (int8_t)exe_u8(D(DESC_SPHERES) + 0xc);
        int32_t half = 1 - sh >= 0 ? 0x40000 >> (1 - sh) : 0x40000 << (sh - 1);
        int32_t mask = ~(int32_t)0x3ffff;
        spheres->x = (c->x + half) & mask;
        spheres->y = 0;
        spheres->z = (c->z + half) & mask;
    }
    if (stars) {
        stars->x = c->x;
        stars->y = c->y;
        stars->z = c->z;
    }
}

uint16_t render_cull_dist(uint16_t d)
{
    render_detail_startup(2);
    return g_e[d / 2];
}

uint16_t render_lod_dist(uint16_t d)
{
    render_detail_startup(2);
    return g_f[d / 2];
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
    g_gdesc_next = GDESC_BASE;
    rworld_set_context(w, true, 1, 0, false, 0x19, 0x10);
}

void rworld_set_context(rworld *w, bool cacheflag, int stride, int cap, bool img, int age, int angle)
{
    rview *v = &w->view;
    v->cacheflag = cacheflag;
    v->stride = stride;
    v->cap = cap < RVIEW_CAP ? cap : RVIEW_CAP;
    v->img_on = img;
    v->img_age = age;
    v->img_angle = angle;
}

void render_view_switch(rworld *w)
{
    rview *v = &w->view;
    for (int i = 0; i < v->n; i++) {
        v->ent[i]->flags &= ~OBJ_QUEUED; /* view_cache_clear_flags */
        free(v->img[i]);
        v->img[i] = NULL;
    }
    v->n = 0;
    if (!v->stride_saved) { /* 1068:16e2: DS:0102 = stride, stride = 1 until after the next frame */
        v->stride_saved = v->stride;
        v->stride = 1;
    }
}

void render_track(rworld *w, robj *o)
{
    rview *v = &w->view;
    int i = 0;
    while (i < 5 && v->tracked[i]) i++;
    if (i > 4) i = 0;
    v->tracked[i] = o;
    v->ttl[i] = 8;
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


robj *rworld_group_begin(rworld *w)
{
    if (w->npool >= w->cappool) return NULL;
    robj *g = &w->pool[w->npool++];
    memset(g, 0, sizeof *g);
    g->flags = 0x21;
    return g;
}

robj *rworld_add_child(rworld *w, robj *group, uint16_t desc, int32_t x, int32_t y, int32_t z, int yaw)
{
    robj *o = rworld_add(w, desc, x, y, z, yaw, false);
    if (!o) return NULL;
    o->parent = group;
    robj **p = &group->child; /* world_add_object 4afe: appended */
    while (*p) p = &(*p)->next;
    *p = o;
    return o;
}

static void poke16_ds(uint16_t ds, uint16_t v)
{
    uint32_t a = exe_dsa(ds);
    if (a + 1 < g_exe.len) g_exe.img[a] = (uint8_t)v, g_exe.img[a + 1] = (uint8_t)(v >> 8);
}

static void put16(uint32_t a, uint16_t v) { g_exe.img[a] = (uint8_t)v, g_exe.img[a + 1] = (uint8_t)(v >> 8); }
static void put32(uint32_t a, uint32_t v) { put16(a, (uint16_t)v), put16(a + 2, (uint16_t)(v >> 16)); }

/* group_end 1ec0:4efa: box, radius, shift and cull distance from the children (as in collide.c) */
void rworld_group_end(rworld *w, robj *g)
{
    (void)w;
    if (g_gdesc_next + GDESC_SIZE > 0x10000u) g_gdesc_next = GDESC_BASE; /* (callers stop at 44) */
    uint16_t d = (uint16_t)g_gdesc_next;
    g_gdesc_next += GDESC_STEP;
    uint32_t a = D(d);
    int32_t minx = 0x7f000000, maxx = (int32_t)0x81000000, miny = 0x7f000000, maxy = (int32_t)0x81000000;
    int32_t minz = 0x7f000000, maxz = (int32_t)0x81000000;
    int shift = -1000;
    uint16_t cull = 0, fl = 0;
    for (robj *c = g->child; c; c = c->next) {
        int sh = (int8_t)exe_u8(D(c->desc) + 0xc);
        if (sh > shift) shift = sh;
        uint16_t e = render_cull_dist(c->desc);
        if ((int16_t)e > (int16_t)cull) cull = e;
        int32_t r = (int32_t)exe_u32(D(c->desc) + 8);
        if (c->x - r < minx) minx = c->x - r;
        if (c->x + r > maxx) maxx = c->x + r;
        if (c->y - r < miny) miny = c->y - r;
        if (c->y + r > maxy) maxy = c->y + r;
        if (c->z - r < minz) minz = c->z - r;
        if (c->z + r > maxz) maxz = c->z + r;
        fl |= c->flags & (0x100 | 0x800 | 0x2000 | 0x1000);
    }
    if (shift < 0) shift = 0;
    memset(g_exe.img + a, 0, GDESC_SIZE);
    g_exe.img[a + 1] = 1;
    int32_t span = maxx - minx, t = maxy - miny;
    if (t > span) span = t;
    t = maxz - minz;
    if (t > span) span = t;
    int32_t rr = span >> 8;
    rr = shift >= 32 ? (rr < 0 ? -1 : 0) : rr >> shift;
    put16(a + 2, (uint16_t)rr);
    put32(a + 8, (uint32_t)(int32_t)(int16_t)(uint16_t)rr << 8);
    g_exe.img[a + 0xc] = (uint8_t)shift;
    put16(a + 0xe, cull);
    int n = 0;
    for (int32_t v = 0x100, lim = (int32_t)((uint32_t)cull << 16); !(v >= lim) && n < 32; n++) v = (int32_t)((uint32_t)v << 1);
    put16(a + 0x16, (uint16_t)n);
    memcpy(g_exe.img + a + 0x46, g_exe.img + a + 0xe, 4);
    g->desc = d;
    g->flags = (uint16_t)(fl | 0x21);
    g->x = (int32_t)(((int64_t)maxx + minx) / 2);
    g->y = (int32_t)(((int64_t)maxy + miny) / 2);
    g->z = (int32_t)(((int64_t)maxz + minz) / 2);
    g->yaw = 0;
    put32(a + 0x2c, (uint32_t)(minx - g->x));
    put32(a + 0x30, (uint32_t)(maxx - g->x));
    put32(a + 0x34, (uint32_t)(miny - g->y));
    put32(a + 0x38, (uint32_t)(maxy - g->y));
    put32(a + 0x3c, (uint32_t)(minz - g->z));
    put32(a + 0x40, (uint32_t)(maxz - g->z));
    g_e[d / 2] = g_te[d / 2] = cull;
    g_f[d / 2] = g_tf[d / 2] = 0;
}

void rworld_build(rworld *w)
{
    /* world_build_grid b80a: bin grid objects (list_push_head: reverse insertion order);
     * global objects are pushed to the front of world+0xc (descriptor_add_instance 4c3c). */
    for (int i = 0; i < w->npool; i++) {
        robj *o = &w->pool[i];
        if (o->parent) continue; /* group children stay in their group */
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
    for (int i = 0; i < w->view.n; i++) free(w->view.img[i]);
    for (int i = 0; i < RW_GRID_MAX * RW_GRID_MAX; i++) free(w->nbr[i]);
    free(w->pool);
    memset(w, 0, sizeof *w);
}

/* ------------------------------------------------------------------ culling */
/* Draw records come from a 3000-byte buffer (DS:cd9e): records are allocated downward from its
 * end, each batch's pointer array grows upward from its start; render_view stops culling when
 * they meet (DS:decc). */
#define RECBUF 3000
#define MAXREC (RECBUF / 0x16 + 8)
static drec g_rec[MAXREC];
static int g_nrec;
static drec *g_batch[MAXREC];
static int g_nbatch;
static drec *g_head;
static int g_rec_alloc, g_batch_ptr; /* DS:e021, DS:dfcf (byte offsets in the buffer) */
static uint8_t g_overflow;           /* DS:decc */
static bool g_cache_pass;            /* DS:06a0 */
static rview *g_view;                /* DS:de60 */
static uint8_t group_visibility(robj *g);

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

/* cull_object 6b0f. The context's cache flag (+0x10) is 0 in this game, so a failed distance /
 * band test marks the object to be skipped at its next test (0x40), and an object crossing a
 * frustum plane is drawn fully clipped at its next test without the frustum test (0x80). */
static bool cull_object(robj *o, drec *r)
{
    if (!(o->flags & OBJ_ACTIVE)) return false;
    if (o->flags & OBJ_SKIPONCE) {
        o->flags &= ~OBJ_SKIPONCE;
        return false;
    }
    if (g_r.sky_only && (o->flags & OBJ_SKYHIDE)) return false;
    uint16_t d = o->desc;
    int32_t dx = o->x - g_r.cam[0], dy = o->y - g_r.cam[1], dz = o->z - g_r.cam[2];
    int32_t dist = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) + (dz < 0 ? -dz : dz);
    r->dist = dist;
    uint16_t Dh = (uint16_t)((uint32_t)dist >> 16) + 1;
    int lod = (Dh <= render_cull_dist(d)) - (render_lod_dist(d) < Dh);
    if (lod < 0 || (!g_cache_pass && !bounds_ok(o, d))) {
        if (!g_view->cacheflag) o->flags |= OBJ_SKIPONCE;
        return false;
    }
    object_to_view(o, r);
    if (r->parent) {
        uint8_t gv = group_visibility(r->parent);
        if (gv == 0) { /* the group is fully inside: no frustum test */
            r->clip = 0;
            goto model;
        }
        if (gv == 0xff) return false;
    }
    if (!(o->flags & OBJ_PARTIAL)) {
        if (!frustum_test(o, r)) return false;
        if (r->clip && !g_view->cacheflag) o->flags |= OBJ_PARTIAL;
    } else {
        o->flags &= ~OBJ_PARTIAL;
        r->clip = 0xf;
    }
model:
    if (o->flags & OBJ_GROUP) return true; /* groups have no model */
    {
    const model *m = model_get(d);
    if (!m) return false;
    const msub *s = &m->sub[lod];
    if (!s->present) return false; /* header pointer 0: nothing to draw */
    r->model = s;
    r->mdl = m;
    }
    return true;
}

/* group_visibility 445e: the group's clip bits (0 inside, 0xff invisible), once per frame */
static uint8_t group_visibility(robj *g)
{
    if (g->gframe == g_view->frame + 1) return g->gvis;
    uint8_t v = 0;
    if (!g->parent || (v = group_visibility(g->parent)) != 0) {
        drec r;
        memset(&r, 0, sizeof r);
        r.obj = g;
        v = cull_object(g, &r) ? r.clip : 0xff;
    }
    g->gvis = v;
    g->gframe = g_view->frame + 1;
    return v;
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

static void batch_begin(void)
{
    g_nbatch = 0;
    g_batch_ptr = 0;
}

void render_sort_merge(drec **batch, int n, drec **head, bool sort)
{
    if (n <= 0) return;
    /* drawlist_sort c5f0 */
    if (sort)
        for (int i = 0; i < n - 1; i++)
            if (cmp(batch[i], batch[i + 1]) > 0) { qsort_ptrs(batch, batch + n - 1); break; }
    /* drawlist_merge 3c5e */
    drec **link = head;
    for (int i = 0; i < n; i++) {
        drec *e = batch[i];
        while (*link && cmp(e, *link) > 0) link = &(*link)->next;
        e->next = *link;
        *link = e;
        link = &e->next;
    }
}

static void batch_flush(bool sort) { render_sort_merge(g_batch, g_nbatch, &g_head, sort); }

static drec *rec_new(robj *o, robj *parent)
{
    drec *r = &g_rec[g_nrec < MAXREC ? g_nrec : MAXREC - 1];
    memset(r, 0, sizeof *r);
    r->obj = o;
    r->parent = parent;
    return r;
}

/* the record at DS:e021 joins the batch */
static void rec_push(drec *r)
{
    if (g_nrec < MAXREC) g_nrec++;
    g_rec_alloc -= 0x16;
    g_batch[g_nbatch++] = r;
    g_batch_ptr += 2;
}

void (*g_render_drawn)(const robj *o);
uint8_t *g_render_snapshot;

/* cull_object_list 6cf6(parent, stride, start, list) */
static void cull_list(robj *parent, robj *o, int stride, int start)
{
    if (!o) return;
    for (; start > 0; start--)
        if (!(o = o->next)) return;
    for (;;) {
        if (!(o->flags & OBJ_QUEUED)) {
            drec *r = rec_new(o, parent);
            bool vis = cull_object(o, r);
            if (o->flags & OBJ_GROUP) { /* the group's visibility for its children this frame */
                o->gvis = vis ? r->clip : 0xff;
                o->gframe = g_view->frame + 1;
                if (vis) cull_list(o, o->child, 1, 0);
            } else if (vis) {
                o->flags |= OBJ_QUEUED;
                rec_push(r);
                if (g_batch_ptr + 0x18 >= g_rec_alloc) {
                    g_overflow = 1;
                    return;
                }
                if (g_render_drawn) g_render_drawn(o);
            }
        }
        for (int k = stride; k > 0; k--)
            if (!(o = o->next)) return;
    }
}

/* ------------------------------------------------------------------ model animation */
static void poke8(uint16_t ds, uint8_t v)
{
    uint32_t a = exe_dsa(ds);
    if (a < g_exe.len) g_exe.img[a] = v;
}

/* maybe_blink_lights_select 38bf:00a9: six light faces (type 8 = never, 0 = always) cycle with
 * the clock in 1/4 s steps */
static void blink_select(uint32_t clock)
{
    static const uint16_t f[6] = {0x8349, 0x8334, 0x832a, 0x8320, 0x8316, 0x830c};
    for (int i = 0; i < 6; i++) poke8(f[i], 8);
    int32_t t = (int32_t)clock / 0x40;
    int si = t & 0xf, di = (int)((t >> 4) & 3);
    if (di == 0) {
        poke8(0x8349, 0);
        if (si < 8) poke8(0x8334, 0);
        else poke8(si & 1 ? 0x830c : 0x8316, 0);
    } else if (di == 2) {
        poke8(0x8334, 0);
        if (si < 8) poke8(0x8349, 0);
        else poke8(si & 1 ? 0x832a : 0x8320, 0);
    } else if (si < 8) {
        poke8(0x8349, 0), poke8(0x8334, 0);
    } else if (si & 1) {
        poke8(0x832a, 0), poke8(0x830c, 0);
    } else {
        poke8(0x8320, 0), poke8(0x8316, 0);
    }
}

static uint8_t g_anim2, g_anim3; /* DS:34b4 (0..1), DS:34b5 (0..2) */
static uint16_t g_radar_angle;   /* DS:92f2 */

/* maybe_blink_lights_update 38bf:016e, once per frame (game_main): lights, the radar dish
 * angle, and the rotor / beacon draw-tree nodes (1 = empty leaf, 3 = list) */
void render_animate(uint32_t clock, int detail)
{
    blink_select(clock);
    if (++g_anim2 >= 2) g_anim2 = 0;
    if (++g_anim3 >= 3) g_anim3 = 0;
    if (detail == 2) g_radar_angle = (uint16_t)geom_angle_norm(g_radar_angle + 0x78); /* angle_add 49a6 */
    else g_radar_angle = 0;
    poke16_ds(0x92f2, g_radar_angle);
    static const uint16_t rot[3][6] = {{0x6c4d, 0x6c27, 0x77a0, 0x77c6, 0x46d1, 0x3fc6},
                                       {0x6c55, 0x6c2f, 0x7798, 0x77be, 0x46c7, 0x3fd0},
                                       {0x6c5d, 0x6c37, 0x7790, 0x77b6, 0x46bd, 0x3fe1}};
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < 6; i++) poke8(rot[k][i], 1);
    for (int i = 0; i < 6; i++) poke8(rot[g_anim3][i], 3);
    static const uint16_t a[3] = {0x61a1, 0x45d3, 0x407a}, b[3] = {0x619b, 0x45cd, 0x4074};
    for (int i = 0; i < 3; i++) {
        poke8(a[i], g_anim2 ? 1 : 3);
        poke8(b[i], g_anim2 ? 3 : 1);
    }
}

/* Pre-draw hooks (model header +2/+4, far, called by draw_object c6fa before the image check)
 * switch draw-tree nodes between 0x03 (list) and 0x01 (empty leaf). The 38bf ones are here; the
 * 1068 ones (flare 95de, smoke 9c17, ...) are gameplay hooks (g_render_hooks.predraw). */
void render_predraw(const drec *r)
{
    const msub *m = r->model;
    uint16_t off = exe_u16(m->hdr + 2), seg = exe_u16(m->hdr + 4);
    if (seg != 0x28bf) return; /* 38bf before relocation */
    const robj *o = r->obj;
    int16_t cls = g_render_hooks.obj_word ? g_render_hooks.obj_word(o, 0x18) : 0;
    switch (off) {
    case 0x0270: { /* KC135: the parts of class 0x1b50 */
        uint8_t v = cls == 0x1b50 ? 3 : 1;
        poke8(0x7cf4, v), poke8(0x7a30, v), poke8(0x7cb3, v), poke8(0x7ca8, v);
        break;
    }
    case 0x02a6: { /* BRDM: the parts of class 0x19ce */
        uint8_t v = cls == 0x19ce ? 3 : 1;
        poke8(0x4cd8, v), poke8(0x4b4e, v);
        break;
    }
    case 0x02d8: /* HOKUM near model: node 6b87 (38bf:0647) only below 100 units and not falling */
        if (m->hdr == exe_dsa(0x6672)) {
            int st = g_render_hooks.obj_word ? (uint8_t)g_render_hooks.obj_word(o, 0x24) : 0;
            poke8(0x6b87, o->y < 0x6400 && st != 7 ? 3 : 1);
        }
        break;
    case 0x02f2: /* Su-25 near model: the landing gear (node a487) for the player with FM +0x1a6 */
        if (m->hdr == exe_dsa(0xa007)) poke8(0xa487, (o->flags & OBJ_GEAR) ? 3 : 1);
        break;
    default: break; /* 016d, 02d6, 02d7, 02f1, 031a: empty */
    }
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

    rview *v = &w->view;
    g_view = v;
    g_r.frame = v->frame;
    g_r.view = v;
    if (getenv("RDUMPW") && !v->frame) { /* debug: the world's lists (tests/render) */
        fprintf(stderr, "world gw %d gh %d\nglobal\n", w->gw, w->gh);
        for (robj *o = w->global; o; o = o->next)
            fprintf(stderr, "%04x %04x %d %d\n", o->desc, o->flags, o->x >> 8, o->z >> 8);
        for (int c = 0; c < w->gw * w->gh; c++) {
            fprintf(stderr, "cell %d nbr [", c);
            for (int16_t *k = w->nbr[c]; k && *k >= 0; k++) fprintf(stderr, "%s%d", k == w->nbr[c] ? "" : ", ", *k);
            fprintf(stderr, "]\n");
            for (robj *o = w->cell[c]; o; o = o->next)
                fprintf(stderr, "%04x %04x %d %d\n", o->desc, o->flags, o->x >> 8, o->z >> 8);
        }
    }
    g_nrec = 0;
    g_head = NULL;
    g_overflow = 0;
    g_rec_alloc = RECBUF - 0x16;
    int col = clampi(cam->x >> 24, 0, w->gw - 1), row = clampi(cam->z >> 24, 0, w->gh - 1);
    int cell = row * w->gw + col;
    int stride = v->stride, start = (stride - 1) & (uint16_t)v->frame;
    if (v->cacheflag) /* view_cache_set_flags 572b */
        for (int i = 0; i < v->n; i++) v->ent[i]->flags |= OBJ_QUEUED;
    /* the camera's cell: every stride-th object from frame & (stride - 1) */
    batch_begin();
    cull_list(NULL, w->cell[cell], stride, start);
    batch_flush(true);
    /* its neighbour cells: every stride-th cell from entry `start`, each completely */
    if (w->nbr[cell]) {
        int16_t *k = w->nbr[cell];
        int si = 0, c;
        do {
            if (*k < 0) goto nbr_done;
            c = *k++;
        } while (start >= ++si);
        for (;;) {
            if (g_overflow) break;
            batch_begin();
            cull_list(NULL, w->cell[c], 1, 0);
            batch_flush(true);
            for (si = 0; si < stride; si++) {
                if (*k < 0) goto nbr_done;
                c = *k++;
            }
        }
    }
nbr_done:
    /* the global list (dynamic objects) */
    if (!g_overflow) {
        batch_begin();
        cull_list(NULL, w->global, stride, start);
        batch_flush(true);
    }
    /* last frame's draw list, without the band test; sorted on odd frames only */
    g_cache_pass = true;
    batch_begin();
    for (int i = 0; i < v->n; i++) {
        robj *o = v->ent[i];
        if (!g_overflow) {
            drec *r = rec_new(o, v->parent[i]);
            if (cull_object(o, r)) {
                r->img = v->img[i];
                v->img[i] = NULL;
                rec_push(r);
                if (g_batch_ptr + 2 >= g_rec_alloc - 0x16) g_overflow = 1;
                continue;
            }
        }
        o->flags &= ~OBJ_QUEUED;
        free(v->img[i]);
        v->img[i] = NULL;
    }
    g_cache_pass = false;
    batch_flush(v->frame & 1);
    /* tracked objects (new effects, the view subject) */
    batch_begin();
    for (int i = 0; i < 5; i++) {
        robj *o = v->tracked[i];
        if (!o) continue;
        if (!(o->flags & OBJ_ACTIVE) || (o->flags & OBJ_QUEUED) || v->ttl[i]-- == 0) {
            v->tracked[i] = NULL;
            continue;
        }
        drec *r = rec_new(o, NULL);
        if (cull_object(o, r)) {
            o->flags |= OBJ_QUEUED;
            rec_push(r);
            if (g_batch_ptr + 2 >= g_rec_alloc - 0x16) g_overflow = 1;
            if (g_render_drawn) g_render_drawn(o);
        }
    }
    batch_flush(true);

    /* draw_horizon 7cf6(sky = world+1, ground = world+0) */
    rhorizon(w->sky, w->ground);

    int n = 0;
    bool dbg = getenv("RDEBUG") != NULL;
    if (dbg)
        fprintf(stderr, "cam %d %d %d hpr %d %d %d zoom %d\nmat full [%d, %d, %d, %d, %d, %d, %d, %d, %d] noyaw [%d, %d, %d, %d, %d, %d, %d, %d, %d]\n",
                cam->x, cam->y, cam->z, cam->yaw, cam->pitch, cam->roll, cam->zoom, g_r.full[0], g_r.full[1], g_r.full[2],
                g_r.full[3], g_r.full[4], g_r.full[5], g_r.full[6], g_r.full[7], g_r.full[8], g_r.noyaw[0], g_r.noyaw[1],
                g_r.noyaw[2], g_r.noyaw[3], g_r.noyaw[4], g_r.noyaw[5], g_r.noyaw[6], g_r.noyaw[7], g_r.noyaw[8]);
    for (drec *r = g_head; r; r = r->next, n++) {
        if (dbg)
            fprintf(stderr, "obj %-8s rel %7d %6d %7d yaw %4d lod %d view %6d %6d %6d n%2d clip %x e %d f %d desc %04x\n", r->mdl->name,
                    (r->obj->x - cam->x) >> 8, (r->obj->y - cam->y) >> 8, (r->obj->z - cam->z) >> 8,
                    (r->obj->flags & OBJ_STATIC) ? 0 : r->obj->yaw,
                    r->model == &r->mdl->sub[1], r->vx, r->vy, r->vz, r->n, r->clip, (int16_t)g_e[r->obj->desc / 2],
                    (int16_t)g_f[r->obj->desc / 2], r->obj->desc);
        render_predraw(r);
        if (g_render_hooks.predraw) g_render_hooks.predraw(r->obj);
        rdraw_object(r);
    }
    if (g_render_snapshot) { /* modern compositing: the 3D picture before the 2D post hook */
        memcpy(g_render_snapshot, fb->pixels, sizeof fb->pixels);
        g_render_snapshot = NULL;
    }
    if (g_render_hooks.post) g_render_hooks.post(g_head); /* 1ec0:437b: DS:0114 -> 1068:2d2f */
    /* the draw list becomes the cache; the objects keep flag 8 (the context's +0x10 is 0) */
    int i = 0;
    for (drec *r = g_head; r; r = r->next, i++) {
        if (i < v->cap) {
            v->ent[i] = r->obj;
            v->parent[i] = r->parent;
            v->img[i] = r->img;
        } else {
            r->obj->flags &= ~OBJ_QUEUED;
            free(r->img);
        }
    }
    v->n = i < v->cap ? i : v->cap;
    if (v->cacheflag) /* view_cache_clear_flags 56db */
        for (int k = 0; k < v->n; k++) v->ent[k]->flags &= ~OBJ_QUEUED;
    v->frame++;
    if (v->stride_saved) { /* game_main 1068:1379 */
        v->stride = v->stride_saved;
        v->stride_saved = 0;
    }
    if (st) {
        st->objects_drawn = n;
        st->faces_drawn = g_r.faces;
    }
}
