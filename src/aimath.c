/* Engine math used by the AI: exact ports (see aimath.h). */
#include "aimath.h"

#include <stdlib.h>

#include "exe.h"

static inline int16_t w16(int32_t v) { return (int16_t)(uint16_t)(uint32_t)v; }
static inline int16_t hi16(int32_t v) { return (int16_t)(uint16_t)((uint32_t)v >> 16); }

static int16_t qtab(int16_t i) { return exe_s16(exe_lin(0x3af9, (uint16_t)((uint16_t)i * 2u + 5u))); }

int16_t am_sin(int16_t a)
{
    if (a < 0x2d0) return qtab(a);
    if (a < 0x5a0) return qtab(w16(0x5a0 - a));
    if (a < 0x870) return w16(-qtab(w16(a - 0x5a0)));
    return w16(-qtab(w16(0xb40 - a)));
}

int16_t am_cos(int16_t a)
{
    a = w16(a + 0x2d0);
    if (a >= 0xb40) a = w16(a - 0xb40);
    return am_sin(a);
}

int16_t am_norm(int16_t a)
{
    int16_t si = a;
    if (si < 0) {
        int16_t t = w16(-si + 0xb3f);
        si = w16(si + w16(0xb40 * (t / 0xb40)));
    }
    if (si >= 0xb40) {
        int16_t t = w16(-si);
        si = w16(si + w16(-0xb40 * (t / -0xb40)));
    }
    return si;
}

int16_t am_atan2(int16_t x1, int16_t y1, int16_t x2, int16_t y2)
{
    int q = 0;
    int16_t ax = x1, bx = x2;
    if (ax < bx) q = 1, ax = x2, bx = x1;
    uint16_t dx = (uint16_t)(ax - bx);
    int16_t b = y1, d = y2;
    if (b < d) q |= 2, b = y2, d = y1;
    uint16_t dy = (uint16_t)(b - d);
    int a;
    uint32_t tab = exe_lin(0x3ab9, 3);
    if ((int16_t)dy < (int16_t)dx) {
        uint16_t r = dx ? (uint16_t)(((uint32_t)dy << 9) / dx) : 0;
        a = exe_u16(tab + 2u * r);
    } else {
        uint16_t r = dy ? (uint16_t)(((uint32_t)dx << 9) / dy) : 0;
        a = 0x2d0 - exe_u16(tab + 2u * r);
    }
    switch (q) {
    case 0: return w16(a);
    case 1: return w16(0x5a0 - a);
    case 3: return w16(a + 0x5a0);
    default: return w16(0xb3f - a);
    }
}

static int fits(int32_t v) { return hi16(v) == 0 || hi16(v) == -1; }

int16_t am_bearing(int32_t fx, int32_t fz, int32_t tx, int32_t tz)
{
    int32_t dx = (int32_t)((uint32_t)tx - (uint32_t)fx), dz = (int32_t)((uint32_t)tz - (uint32_t)fz);
    while (!(fits(dx) && fits(dz))) dx >>= 8, dz >>= 8;
    dx >>= 2, dz >>= 2;
    int16_t a = w16(am_atan2(w16(dx), w16(dz), 0, 0) - 0x2d0);
    if (a < 0) a = w16(a + 0xb40);
    return a;
}

uint16_t am_isqrt(uint32_t v)
{
    int n = 0;
    while ((int16_t)(v >> 16) >= 4) v >>= 2, n++;
    v <<= 12;
    uint16_t bx = 0;
    for (uint16_t cx = 0x8000; cx; cx >>= 1) {
        uint16_t t = (uint16_t)(bx + cx);
        uint32_t p = (uint32_t)t * t;
        int16_t ph = (int16_t)(p >> 16), vh = (int16_t)(v >> 16);
        if (ph > vh || (ph == vh && (uint16_t)p > (uint16_t)v)) continue;
        bx = t;
    }
    uint32_t r = (uint32_t)bx << 16;
    int c = 6 - n;
    if (c > 0) r >>= c;
    else if (c < 0) r <<= -c; /* the original's loop only terminates for c == -1 */
    return (uint16_t)(r >> 16);
}

int16_t am_pitch(const int32_t f[3], const int32_t t[3])
{
    int32_t dx = (int32_t)((uint32_t)t[0] - (uint32_t)f[0]);
    int32_t dy = (int32_t)((uint32_t)t[1] - (uint32_t)f[1]);
    int32_t dz = (int32_t)((uint32_t)t[2] - (uint32_t)f[2]);
    while (!(fits(dx) && fits(dy) && fits(dz))) dx >>= 8, dy >>= 8, dz >>= 8;
    dx >>= 2, dy >>= 2, dz >>= 2;
    int32_t sx = (int32_t)w16(dx) * w16(dx), sz = (int32_t)w16(dz) * w16(dz);
    uint16_t h = am_isqrt((uint32_t)sx + (uint32_t)sz);
    return am_atan2((int16_t)h, w16(dy), 0, 0);
}

static int16_t rot_mul(int16_t a, int16_t b)
{
    int32_t p = (int32_t)((uint32_t)((int32_t)a * (int32_t)b) << 1);
    int16_t h = hi16(p);
    if ((uint16_t)p & 0x8000) h = w16(h + 1);
    return h;
}

void am_rotate(int16_t angle, int16_t *px, int16_t *py)
{
    int16_t a = angle;
    if (a < 0) a = w16(a + 0xb40);
    if (a >= 0xb40) a = w16(a - 0xb40);
    int16_t s = w16(am_sin(a) * 2), c = w16(am_cos(a) * 2);
    int16_t dx = *px, dy = *py;
    int16_t nx = w16(rot_mul(dx, c) - rot_mul(s, dy));
    int16_t ny = w16(rot_mul(s, dx) + rot_mul(dy, c));
    *px = nx, *py = ny;
}

int16_t am_approach(int16_t cur, int16_t target, int16_t step)
{
    if (step >= 0xb40) return target;
    if (cur < target) {
        int16_t di = w16(target - cur);
        if (di <= step) return target;
        if (w16(0xb40 - step) <= di) return target;
        return am_norm(w16(di < 0x5a0 ? cur + step : cur - step));
    }
    if (cur <= target) return cur;
    int16_t di = w16(cur - target);
    if (di < step) return target;
    if (w16(0xb40 - step) <= di) return target;
    return am_norm(w16(di < 0x5a0 ? cur - step : cur + step));
}

void am_move(int32_t pos[3], int32_t dist, int16_t pitch, int16_t yaw)
{
    if (dist <= 0) return;
    int big = dist > 0x4000;
    int16_t v = big ? w16(dist >> 8) : w16(dist);
    int sh = big ? 8 : 0;
    if (pitch) {
        int16_t x = v, y = 0;
        am_rotate(pitch, &x, &y);
        pos[1] = (int32_t)((uint32_t)pos[1] + (uint32_t)((int32_t)y << sh));
        v = x;
    }
    int16_t x = 0, y = v;
    am_rotate(yaw, &x, &y);
    pos[0] = (int32_t)((uint32_t)pos[0] + (uint32_t)((int32_t)x << sh));
    pos[2] = (int32_t)((uint32_t)pos[2] + (uint32_t)((int32_t)y << sh));
}

static int32_t labs32(int32_t v) { return v < 0 ? (int32_t)(0u - (uint32_t)v) : v; }

int32_t am_dist_xz(int32_t ax, int32_t az, int32_t bx, int32_t bz)
{
    return (int32_t)((uint32_t)labs32((int32_t)((uint32_t)bx - (uint32_t)ax)) +
                     (uint32_t)labs32((int32_t)((uint32_t)bz - (uint32_t)az)));
}

/* ---- seg 2e1c obstacle lists ----
 * maybe_build_cell_list 2e1c:007f walks the 3x3 neighbourhood of a cell but always lists the
 * objects of the cell itself (it indexes the grid with its own arguments); the centre pass adds
 * every object whose top (descriptor +0x38 plus y) is above 0xfa00 raw, the other passes only add
 * duplicates. The query takes a maximum, so a list of the cell's tall objects is equivalent. */
typedef struct {
    int16_t top;   /* (desc+0x38 + y) >> 8 */
    int32_t x, z;
} obst;
static obst **s_cell;
static int *s_ncell;
static int s_gw, s_gh;

void am_obstacles_free(void)
{
    if (s_cell)
        for (int i = 0; i < s_gw * s_gh; i++) free(s_cell[i]);
    free(s_cell);
    free(s_ncell);
    s_cell = NULL;
    s_ncell = NULL;
    s_gw = s_gh = 0;
}

void am_obstacles_build(int gw, int gh, const am_obstacle *const *cells, const int *ncell)
{
    am_obstacles_free();
    s_gw = gw, s_gh = gh;
    s_cell = calloc((size_t)(gw * gh), sizeof *s_cell);
    s_ncell = calloc((size_t)(gw * gh), sizeof *s_ncell);
    for (int i = 0; i < gw * gh; i++) {
        s_cell[i] = malloc(sizeof(obst) * (size_t)(ncell[i] ? ncell[i] : 1));
        for (int k = 0; k < ncell[i]; k++) {
            const am_obstacle *o = &cells[i][k];
            int32_t top = (int32_t)(exe_u32(exe_dsa((uint16_t)(o->desc + 0x38))) + (uint32_t)o->y);
            if (top <= 0xfa00) continue;
            obst *b = &s_cell[i][s_ncell[i]++];
            b->top = w16(top >> 8);
            b->x = o->x, b->z = o->z;
        }
    }
}

uint16_t am_obstacle_height(int32_t x, int32_t z)
{
    int16_t col = w16(x >> 24), row = w16(z >> 24);
    if (col < 0 || col >= s_gw || row < 0 || row >= s_gh) return 0;
    int i = row * s_gw + col;
    if (!s_ncell || !s_ncell[i]) return 0;
    int16_t h = 0;
    for (int k = 0; k < s_ncell[i]; k++) {
        const obst *o = &s_cell[i][k];
        if (o->top <= h) continue;
        int32_t d = am_dist_xz(o->x, o->z, x, z) >> 8;
        int32_t t4 = w16(o->top * 4);
        if (t4 > d) {
            int16_t di = w16(o->top - d / 4);
            if (di > h) h = di;
        }
    }
    return (uint16_t)h;
}
