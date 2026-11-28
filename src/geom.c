/* Exact ports of the engine's geometry helpers (geom.h). */
#include "geom.h"

#include "exe.h"
#include "raster.h"

int geom_atan2(int16_t x1, int16_t y1, int16_t x2, int16_t y2) /* 1ec0:5b56 */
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
    case 0: return a;
    case 1: return 0x5a0 - a;
    case 3: return a + 0x5a0;
    default: return 0xb3f - a;
    }
}

uint32_t geom_isqrt(uint32_t n) /* 1ec0:7a8d */
{
    uint16_t si = (uint16_t)n, di = (uint16_t)(n >> 16);
    int k = 0;
    while ((int16_t)di >= 4) { /* signed compare (JL) */
        uint32_t v = ((uint32_t)di << 16 | si) >> 2;
        si = (uint16_t)v, di = (uint16_t)(v >> 16);
        k++;
    }
    uint32_t m = ((uint32_t)di << 16 | si) << 12;
    si = (uint16_t)m, di = (uint16_t)(m >> 16);
    uint16_t r = 0;
    for (uint16_t b = 0x8000; b; b >>= 1) {
        uint16_t t = (uint16_t)(r + b);
        uint32_t sq = (uint32_t)t * t;
        int16_t hi = (int16_t)(sq >> 16);
        if (hi > (int16_t)di) continue;
        if (hi == (int16_t)di && (uint16_t)sq > si) continue;
        r = t;
    }
    uint32_t res = (uint32_t)r << 16;
    int c = 6 - k;
    if (c > 0) res >>= c;
    else if (c < 0) res <<= -c;
    return res;
}

void geom_rotate2d(int angle, int16_t *x, int16_t *y) /* 1ec0:79f5 with centre DS:0106 = (0,0) */
{
    int px = *x, py = *y;
    rs_rotate2d(angle, 0, 0, &px, &py);
    *x = (int16_t)px;
    *y = (int16_t)py;
}

int16_t geom_angle_norm(int a) /* 1ec0:49c0 */
{
    int16_t v = (int16_t)a;
    if (v < 0) v = (int16_t)(v + ((0xb3f - v) / 0xb40) * 0xb40);
    if (v > 0xb3f) v = (int16_t)(v - (v / 0xb40) * 0xb40);
    return v;
}

int16_t geom_angle_approach(int16_t step, int16_t target, int16_t cur) /* 1068:2cb1 */
{
    if (step > 0xb3f) return target;
    int16_t s;
    if (cur < target) {
        int16_t d = (int16_t)(target - cur);
        if (d <= step || 0xb40 - step <= d) return target;
        s = d < 0x5a0 ? step : (int16_t)-step;
    } else {
        if (cur <= target) return cur;
        int16_t d = (int16_t)(cur - target);
        if (d < step || 0xb40 - step <= d) return target;
        s = d > 0x59f ? step : (int16_t)-step;
    }
    return geom_angle_norm(cur + s); /* angle_add */
}

static int32_t sar8(int32_t v) { return v >> 8; }
static int fits16(int32_t v) { int16_t h = (int16_t)((uint32_t)v >> 16); return h == 0 || h == -1; }

void geom_heading_pitch(const int32_t to[3], const int32_t from[3], int16_t *heading, int16_t *pitch) /* 1ec0:7b6b */
{
    int32_t dx = (int32_t)((uint32_t)to[0] - (uint32_t)from[0]);
    int32_t dy = (int32_t)((uint32_t)to[1] - (uint32_t)from[1]);
    int32_t dz = (int32_t)((uint32_t)to[2] - (uint32_t)from[2]);
    while (!(fits16(dx) && fits16(dy) && fits16(dz))) dx = sar8(dx), dy = sar8(dy), dz = sar8(dz);
    int16_t X = (int16_t)(dx >> 2), Y = (int16_t)(dy >> 2), Z = (int16_t)(dz >> 2);
    int h = geom_atan2(X, Z, 0, 0) - 0x2d0;
    if (h < 0) h += 0xb40;
    *heading = (int16_t)h;
    uint32_t s = (uint32_t)((int32_t)Z * Z) + (uint32_t)((int32_t)X * X);
    int16_t r = (int16_t)(geom_isqrt(s) >> 16);
    *pitch = (int16_t)geom_atan2(r, Y, 0, 0);
}

void geom_add_heading(int32_t pos[3], int32_t dist, int16_t pitch, int16_t heading) /* 2d2c:000c */
{
    if (dist <= 0) return;
    if (dist <= 0x4000) {
        int16_t h = (int16_t)dist, v = 0;
        if (pitch) {
            geom_rotate2d(pitch, &h, &v);
            pos[1] = (int32_t)((uint32_t)pos[1] + (uint32_t)(int32_t)v);
        }
        int16_t x = 0, z = h;
        geom_rotate2d(heading, &x, &z);
        pos[0] = (int32_t)((uint32_t)pos[0] + (uint32_t)(int32_t)x);
        pos[2] = (int32_t)((uint32_t)pos[2] + (uint32_t)(int32_t)z);
    } else {
        int16_t h = (int16_t)((uint32_t)dist >> 8), v = 0;
        if (pitch) {
            geom_rotate2d(pitch, &h, &v);
            pos[1] = (int32_t)((uint32_t)pos[1] + ((uint32_t)(int32_t)v << 8));
        }
        int16_t x = 0, z = h;
        geom_rotate2d(heading, &x, &z);
        pos[0] = (int32_t)((uint32_t)pos[0] + ((uint32_t)(int32_t)x << 8));
        pos[2] = (int32_t)((uint32_t)pos[2] + ((uint32_t)(int32_t)z << 8));
    }
}

int32_t geom_dist_xz(const int32_t a[3], const int32_t b[3]) /* 1068:97ac */
{
    int32_t dx = (int32_t)((uint32_t)b[0] - (uint32_t)a[0]), dz = (int32_t)((uint32_t)b[2] - (uint32_t)a[2]);
    if (dx < 0) dx = (int32_t)(0u - (uint32_t)dx);
    if (dz < 0) dz = (int32_t)(0u - (uint32_t)dz);
    return (int32_t)((uint32_t)dx + (uint32_t)dz);
}

void geom_mat_mul_long(const int16_t m[9], int32_t v[3]) /* 1ec0:af61 */
{
    int16_t x = (int16_t)((uint32_t)v[0] >> 16), y = (int16_t)((uint32_t)v[1] >> 16), z = (int16_t)((uint32_t)v[2] >> 16);
    for (int i = 0; i < 3; i++) {
        uint32_t s = (uint32_t)((int32_t)m[3 * i] * x) + (uint32_t)((int32_t)m[3 * i + 1] * y) + (uint32_t)((int32_t)m[3 * i + 2] * z);
        v[i] = (int32_t)(s << 2);
    }
}

int16_t geom_muldiv(int16_t a, int16_t b, int16_t c) /* 2cc5:01b6 */
{
    if (!c) return 0;
    return (int16_t)((int32_t)a * b / c);
}
