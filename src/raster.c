/*
 * raster.c - pixel-exact port of the SU25.EXE 2D rasteriser, MCGA (mode 4).
 * See raster.h for conventions.  Every routine is a transliteration of the
 * hand-written asm in segment 1ec0; the original address is named above each
 * function.  Relies on two's-complement narrowing to int16_t and arithmetic
 * >> of negative values (true for all mainstream compilers).
 */
#include "raster.h"

#include <stdlib.h>
#include <string.h>

typedef int16_t i16;
typedef uint16_t u16;
typedef int32_t i32;
typedef uint32_t u32;

static inline i16 w16(i32 v) { return (i16)(u16)(u32)v; }
static inline i16 sar1(i16 v) { return (i16)(v >> 1); }
static inline i16 abs16(i16 v) { return v < 0 ? w16(-(i32)v) : v; }
static inline uint8_t ror8(uint8_t v, unsigned n)
{
    n &= 7;
    return n ? (uint8_t)((v >> n) | (v << (8 - n))) : v;
}

/* 16-bit SUB a-b with the overflow flag */
static inline bool sub_ovf(i16 a, i16 b, i16 *res)
{
    i32 d = (i32)a - (i32)b;
    *res = w16(d);
    return d < -32768 || d > 32767;
}

/* IDIV r/m16: DX:AX / d.  On overflow the game's INT 0 handler (1ec0:81c8)
 * sets DS:0772 and skips the instruction, so AX/DX keep the dividend. */
static void idiv16(raster *r, i32 dividend, i16 d, i16 *q, i16 *rem)
{
    if (d != 0) {
        i32 qq = dividend / d;
        if (qq >= -32768 && qq <= 32767) {
            *q = (i16)qq;
            *rem = w16(dividend % d);
            return;
        }
    }
    r->div_overflow = true;
    *q = w16(dividend);
    *rem = w16(dividend >> 16);
}

/* DX of __aFlmul (1000:0564): bits 16..31 of a 32x32 long multiply */
static inline i16 lmul_hi(i32 a, i32 b)
{
    return w16((i32)(((u32)a * (u32)b) >> 16));
}

static inline void plot(raster *r, int x, int y, uint8_t c)
{
    if (x >= 0 && x < r->width && y >= 0 && y < r->height)
        r->pix[(long)y * r->stride + x] = c;
}

/* ------------------------------------------------------------------------ */
/* trig (table 3af9:0005, 721 words, quarter wave, 16383 = 1.0)             */

static const i16 sin_tab[721] = {
    1, 35, 71, 107, 142, 178, 214, 250, 285, 321, 357, 393,
    428, 464, 500, 536, 571, 607, 643, 678, 714, 750, 786, 821,
    857, 893, 928, 964, 1000, 1035, 1071, 1107, 1142, 1178, 1214, 1249,
    1285, 1321, 1356, 1392, 1427, 1463, 1499, 1534, 1570, 1605, 1641, 1676,
    1712, 1748, 1783, 1819, 1854, 1890, 1925, 1961, 1996, 2032, 2067, 2103,
    2138, 2173, 2209, 2244, 2280, 2315, 2350, 2386, 2421, 2456, 2492, 2527,
    2562, 2598, 2633, 2668, 2704, 2739, 2774, 2809, 2844, 2880, 2915, 2950,
    2985, 3020, 3055, 3091, 3126, 3161, 3196, 3231, 3266, 3301, 3336, 3371,
    3406, 3441, 3476, 3511, 3546, 3580, 3615, 3650, 3685, 3720, 3755, 3789,
    3824, 3859, 3894, 3928, 3963, 3998, 4032, 4067, 4102, 4136, 4171, 4205,
    4240, 4274, 4309, 4343, 4378, 4412, 4447, 4481, 4515, 4550, 4584, 4618,
    4653, 4687, 4721, 4755, 4790, 4824, 4858, 4892, 4926, 4960, 4994, 5028,
    5062, 5096, 5130, 5164, 5198, 5232, 5266, 5300, 5333, 5367, 5401, 5435,
    5468, 5502, 5536, 5569, 5603, 5637, 5670, 5704, 5737, 5771, 5804, 5837,
    5871, 5904, 5938, 5971, 6004, 6037, 6071, 6104, 6137, 6170, 6203, 6236,
    6269, 6302, 6335, 6368, 6401, 6434, 6467, 6500, 6532, 6565, 6598, 6631,
    6663, 6696, 6729, 6761, 6794, 6826, 6859, 6891, 6924, 6956, 6988, 7021,
    7053, 7085, 7117, 7149, 7182, 7214, 7246, 7278, 7310, 7342, 7374, 7406,
    7437, 7469, 7501, 7533, 7565, 7596, 7628, 7660, 7691, 7723, 7754, 7786,
    7817, 7848, 7880, 7911, 7942, 7974, 8005, 8036, 8067, 8098, 8129, 8160,
    8191, 8222, 8253, 8284, 8315, 8346, 8376, 8407, 8438, 8468, 8499, 8529,
    8560, 8590, 8621, 8651, 8681, 8712, 8742, 8772, 8802, 8833, 8863, 8893,
    8923, 8953, 8983, 9012, 9042, 9072, 9102, 9131, 9161, 9191, 9220, 9250,
    9279, 9309, 9338, 9367, 9397, 9426, 9455, 9484, 9514, 9543, 9572, 9601,
    9630, 9658, 9687, 9716, 9745, 9774, 9802, 9831, 9859, 9888, 9916, 9945,
    9973, 10002, 10030, 10058, 10086, 10114, 10142, 10171, 10199, 10226, 10254, 10282,
    10310, 10338, 10365, 10393, 10421, 10448, 10476, 10503, 10531, 10558, 10585, 10613,
    10640, 10667, 10694, 10721, 10748, 10775, 10802, 10829, 10856, 10882, 10909, 10936,
    10962, 10989, 11015, 11042, 11068, 11094, 11121, 11147, 11173, 11199, 11225, 11251,
    11277, 11303, 11329, 11355, 11381, 11406, 11432, 11457, 11483, 11508, 11534, 11559,
    11584, 11610, 11635, 11660, 11685, 11710, 11735, 11760, 11785, 11810, 11834, 11859,
    11884, 11908, 11933, 11957, 11982, 12006, 12030, 12055, 12079, 12103, 12127, 12151,
    12175, 12199, 12223, 12246, 12270, 12294, 12317, 12341, 12364, 12388, 12411, 12434,
    12458, 12481, 12504, 12527, 12550, 12573, 12596, 12619, 12642, 12664, 12687, 12709,
    12732, 12754, 12777, 12799, 12821, 12844, 12866, 12888, 12910, 12932, 12954, 12976,
    12998, 13019, 13041, 13063, 13084, 13106, 13127, 13148, 13170, 13191, 13212, 13233,
    13254, 13275, 13296, 13317, 13338, 13358, 13379, 13400, 13420, 13441, 13461, 13481,
    13502, 13522, 13542, 13562, 13582, 13602, 13622, 13642, 13662, 13681, 13701, 13720,
    13740, 13759, 13779, 13798, 13817, 13836, 13856, 13875, 13894, 13913, 13931, 13950,
    13969, 13987, 14006, 14025, 14043, 14061, 14080, 14098, 14116, 14134, 14152, 14170,
    14188, 14206, 14224, 14241, 14259, 14277, 14294, 14312, 14329, 14346, 14363, 14381,
    14398, 14415, 14432, 14449, 14465, 14482, 14499, 14515, 14532, 14548, 14565, 14581,
    14597, 14614, 14630, 14646, 14662, 14678, 14694, 14709, 14725, 14741, 14756, 14772,
    14787, 14803, 14818, 14833, 14848, 14863, 14878, 14893, 14908, 14923, 14938, 14952,
    14967, 14981, 14996, 15010, 15024, 15039, 15053, 15067, 15081, 15095, 15109, 15122,
    15136, 15150, 15163, 15177, 15190, 15204, 15217, 15230, 15243, 15256, 15269, 15282,
    15295, 15308, 15320, 15333, 15346, 15358, 15371, 15383, 15395, 15407, 15419, 15431,
    15443, 15455, 15467, 15479, 15491, 15502, 15514, 15525, 15537, 15548, 15559, 15570,
    15581, 15592, 15603, 15614, 15625, 15636, 15646, 15657, 15667, 15678, 15688, 15698,
    15709, 15719, 15729, 15739, 15749, 15758, 15768, 15778, 15787, 15797, 15806, 15816,
    15825, 15834, 15843, 15852, 15861, 15870, 15879, 15888, 15897, 15905, 15914, 15922,
    15931, 15939, 15947, 15955, 15963, 15971, 15979, 15987, 15995, 16003, 16010, 16018,
    16025, 16033, 16040, 16047, 16054, 16061, 16068, 16075, 16082, 16089, 16096, 16102,
    16109, 16115, 16122, 16128, 16134, 16140, 16147, 16153, 16159, 16164, 16170, 16176,
    16182, 16187, 16193, 16198, 16203, 16208, 16214, 16219, 16224, 16229, 16234, 16238,
    16243, 16248, 16252, 16257, 16261, 16265, 16270, 16274, 16278, 16282, 16286, 16290,
    16293, 16297, 16301, 16304, 16308, 16311, 16314, 16318, 16321, 16324, 16327, 16330,
    16333, 16335, 16338, 16341, 16343, 16346, 16348, 16350, 16353, 16355, 16357, 16359,
    16361, 16363, 16364, 16366, 16368, 16369, 16371, 16372, 16373, 16374, 16376, 16377,
    16378, 16379, 16379, 16380, 16381, 16381, 16382, 16382, 16383, 16383, 16383, 16383,
    16383,
};

/* sin_q14 1ec0:788e (AX = angle, no range reduction beyond one turn) */
int rs_sin_q14(int angle)
{
    i16 a = w16(angle);
    if (a < 0x2d0) return sin_tab[a < 0 ? 0 : a];   /* original reads below table */
    if (a < 0x5a0) return sin_tab[0x5a0 - a];
    if (a < 0x870) return -sin_tab[a - 0x5a0];
    if (a > 0xb40) a = 0xb40;                        /* guard */
    return -sin_tab[0xb40 - a];
}

/* cos_q14 1ec0:78db */
int rs_cos_q14(int angle)
{
    i16 a = w16(angle + 0x2d0);
    if (a >= 0xb40) a = w16(a - 0xb40);
    return rs_sin_q14(a);
}

/* rotate2d 1ec0:79f5 (angle, &centre, &pt), Pascal.  s,c are Q15 (sin*2);
 * each product is rounded: (a*b*2 + 0x8000) >> 16. */
static inline i16 rot_mul(i16 a, i16 b)
{
    i32 p = (i32)((u32)((i32)a * (i32)b) << 1);
    i16 hi = w16(p >> 16);
    if ((u16)p & 0x8000) hi = w16(hi + 1);
    return hi;
}

void rs_rotate2d(int angle, int cx, int cy, int *px, int *py)
{
    i16 a = w16(angle);
    if (a < 0) a = w16(a + 0xb40);
    if (a >= 0xb40) a = w16(a - 0xb40);
    i16 s = w16(rs_sin_q14(a) * 2);
    i16 c = w16(rs_cos_q14(a) * 2);
    i16 dx = w16(*px - cx), dy = w16(*py - cy);
    i16 nx = w16(rot_mul(dx, c) - rot_mul(s, dy) + cx);
    i16 ny = w16(rot_mul(s, dx) + rot_mul(dy, c) + cy);
    *px = nx;
    *py = ny;
}

/* ------------------------------------------------------------------------ */
/* state                                                                    */

void rs_init(raster *r, uint8_t *pix, int stride, int width, int height)
{
    memset(r, 0, sizeof *r);
    r->pix = pix;
    r->stride = stride;
    r->width = width;
    r->height = height;
    r->pattern = 0xFF;          /* DS:048a initial value */
    r->pat_even = r->pat_odd = 0xFF;
    r->pattern_on = false;
    r->span_patterned = false;
    r->poly_prev_l = (i16)0x8000;
    r->poly_prev_r = 0x7fff;
    rs_set_clip(r, 0, 0, 320, 200);
}

/* gfx_set_clip 1ec0:140f (Pascal x,y,w,h) + mode-4 tail 1ec0:149d */
void rs_set_clip(raster *r, int x, int y, int w, int h)
{
    i16 X = w16(x), Y = w16(y), W = w16(w), H = w16(h);
    r->clip_x0 = X;
    r->clip_y0 = Y;
    r->view_w = W;
    r->view_h = H;
    r->clip_x1 = w16(X + W - 1);
    r->view_cx = (i16)(u16)((u16)(r->clip_x1 + X) >> 1);
    r->clip_y1 = w16(Y + H - 1);
    r->view_cy = (i16)(u16)((u16)(r->clip_y1 + Y) >> 1);
    r->fill_w = W;          /* DS:d97d (d97f = w >> 1 words) */
    r->fill_x0 = X;         /* DS:d981 (d983 = clip_x1)      */
}

/* gfx_set_pattern 1ec0:302a, mode 4 path 3043 */
void rs_set_pattern(raster *r, uint8_t p)
{
    r->pattern = p;
    r->pattern_on = (p != 0xFF);
    r->pat_even = (uint8_t)((p & 0x0F) * 0x11);   /* DS:048c */
    r->pat_odd = (uint8_t)((p >> 4) * 0x11);      /* DS:048d */
}

/* gfx_set_color 1ec0:1ca1 (Pascal, colour word) */
void rs_set_color(raster *r, uint16_t cw)
{
    r->color = (uint8_t)cw;
    if ((uint8_t)(cw >> 8) != r->pattern)
        rs_set_pattern(r, (uint8_t)(cw >> 8));
    /* DS:045a = table 045c[mode*2 (+0x0c if patterned)]: 2aff / 2d4d */
    r->span_patterned = r->pattern_on;
}

/* ------------------------------------------------------------------------ */
/* spans                                                                    */

/* mode-4 span routines 1ec0:2aff (solid) / 1ec0:2d4d (patterned):
 * AX = x0, DX = x1, BP = y.  Clips x only. */
static void span_raw(raster *r, i16 x0, i16 x1, i16 y)
{
    if (x0 < r->clip_x0) x0 = r->clip_x0;
    if (x0 > r->clip_x1) return;
    if (x1 < r->clip_x0) return;
    if (x1 > r->clip_x1) x1 = r->clip_x1;
    if (x1 < x0) return;            /* original: REP STOS with count <= 0 */
    if (y < 0 || y >= r->height) return;
    int a = x0 < 0 ? 0 : x0;
    int b = x1 >= r->width ? r->width - 1 : x1;
    if (b < a) return;
    uint8_t *row = r->pix + (long)y * r->stride;
    if (!r->span_patterned) {
        memset(row + a, r->color, (size_t)(b - a + 1));
    } else {
        uint8_t p = (y & 1) ? r->pat_odd : r->pat_even;
        for (int x = x0; x <= x1; x++) {
            /* SI = p:p ror (x0&3), then ror 1 per pixel, CF = draw */
            unsigned bit = (unsigned)((x0 & 3) + (x - x0)) & 7;
            if (((p >> bit) & 1) && x >= 0 && x < r->width)
                row[x] = r->color;
        }
    }
}

/* gfx_span 1ec0:2a30 (Pascal x0, x1, y) */
void rs_span(raster *r, int x0, int x1, int y)
{
    i16 Y = w16(y);
    if (Y > r->clip_y1 || Y < r->clip_y0) return;
    span_raw(r, w16(x0), w16(x1), Y);
}

/* gfx_hline 1ec0:05a2 (Pascal x0, x1, y, cw) */
void rs_hline(raster *r, int x0, int x1, int y, uint16_t cw)
{
    rs_set_color(r, cw);
    rs_span(r, x0, x1, y);
}

/* gfx_vline 1ec0:05c4 (Pascal x, y0, y1, cw) */
void rs_vline(raster *r, int x, int y0, int y1, uint16_t cw)
{
    rs_line(r, x, y0, x, y1, cw);
}

/* gfx_fill_rows, mode 4 = 1ec0:0c08 (Pascal y, h, colour).
 * Fills (fill_w >> 1) words per row starting at fill_x0; the row advance is
 * 320 - fill_w, so an odd fill width drifts one pixel left per row (original
 * quirk).  The DS:db63 "row already this colour" skip is not modelled. */
void rs_fill_rows(raster *r, int y, int h, uint8_t colour)
{
    i16 y0 = w16(y), y1 = w16(y + h - 1);
    if (y0 < r->clip_y0) y0 = r->clip_y0;
    if (y0 > r->clip_y1) return;
    if (y1 < r->clip_y0) return;
    if (y1 > r->clip_y1) y1 = r->clip_y1;
    int n = y1 - y0 + 1;
    long off = (long)y0 * r->stride + r->fill_x0;
    long bytes = 2L * ((u16)r->fill_w >> 1);
    long adv = r->stride - (long)(u16)r->fill_w;
    long size = (long)r->height * r->stride;
    for (; n > 0; n--) {
        for (long i = 0; i < bytes; i++) {
            long o = off + i;
            if (o >= 0 && o < size) r->pix[o] = colour;
        }
        off += bytes + adv;
    }
}

/* gfx_fill_split_rows 1ec0:0d92, mode-4 body 1ec0:0faf
 * (Pascal xtab, y0, y1, left [DS:01bc], right [DS:01be], ega-arg).
 * For each row: xs < clip_x0 -> whole row right colour (via fill_rows);
 * xs >= clip_x1 -> whole row left colour; else [clip_x0, xs-1] left,
 * [xs, clip_x1] right.  The split rows are not y-clipped. */
void rs_fill_split(raster *r, const int16_t *xtab, int y0, int y1,
                   uint8_t left, uint8_t right)
{
    i16 y = w16(y0), ye = w16(y1);
    for (; y <= ye; y++, xtab++) {
        i16 xs = *xtab;
        if (xs < r->clip_x0) {
            rs_fill_rows(r, y, 1, right);
        } else if (xs >= r->clip_x1) {
            rs_fill_rows(r, y, 1, left);
        } else {
            for (int x = r->fill_x0; x < xs; x++) plot(r, x, y, left);
            for (int x = xs; x <= r->clip_x1; x++) plot(r, x, y, right);
        }
    }
}

/* ------------------------------------------------------------------------ */
/* pixels, rects                                                            */

/* gfx_put_pixel 1ec0:28ac (Pascal x, y, cw) + mode-4 plot 1ec0:298f.
 * NB: odd rows use pat_even and even rows pat_odd (inverted vs spans). */
void rs_put_pixel(raster *r, int x, int y, uint16_t cw)
{
    if ((uint8_t)(cw >> 8) != r->pattern) rs_set_pattern(r, (uint8_t)(cw >> 8));
    i16 X = w16(x), Y = w16(y);
    if (X < r->clip_x0 || X > r->clip_x1 || Y < r->clip_y0 || Y > r->clip_y1) return;
    uint8_t dl = (Y & 1) ? r->pat_even : r->pat_odd;
    dl = ror8(dl, (unsigned)X & 3);
    if (dl & 1) plot(r, X, Y, (uint8_t)cw);
}

/* gfx_fill_rect 1ec0:31b8 (Pascal x, y, w, h, cw).  Rows below clip_y0 are
 * skipped; the loop stops after the first row past clip_y1, so a rect that
 * starts below clip_y1 still draws its first row (original quirk). */
void rs_fill_rect(raster *r, int x, int y, int w, int h, uint16_t cw)
{
    i16 x0 = w16(x), x1 = w16(x + w - 1), H = w16(h), Y = w16(y);
    if (H <= 0) return;
    rs_set_color(r, cw);
    for (i16 n = H; n > 0; n--) {
        if (Y >= r->clip_y0) span_raw(r, x0, x1, Y);
        Y = w16(Y + 1);
        if (Y > r->clip_y1) break;
    }
}

/* gfx_rect_outline 1ec0:0633 (Pascal x, y, w, h, cw) */
void rs_rect_outline(raster *r, int x, int y, int w, int h, uint16_t cw)
{
    int x1 = w16(x + w - 1), y1 = w16(y + h - 1);
    rs_hline(r, x, x1, y, cw);
    rs_vline(r, x1, y, y1, cw);
    rs_hline(r, x, x1, y1, cw);
    rs_vline(r, x, y, y1, cw);
}

/* ------------------------------------------------------------------------ */
/* circle: gfx_fill_circle 1ec0:08e0 (Pascal cx, cy, r, cw)                 */

#define RS_MAXROWS 4096

/* maybe_circle_plot_octants 1ec0:0804 (CX = a, DX = b), mode != 2 path 0882:
 * stores the LEFT x of rows cy+-b (cx-a) and cy+-a (cx-b), y-clipped. */
static void circ_octants(const raster *r, i16 *tab, i16 cx, i16 cy, i16 a, i16 b)
{
    i16 rows[4] = { w16(cy + b), w16(cy - b), w16(cy + a), w16(cy - a) };
    i16 vals[4] = { w16(cx - a), w16(cx - a), w16(cx - b), w16(cx - b) };
    for (int i = 0; i < 4; i++)
        if (rows[i] >= r->clip_y0 && rows[i] <= r->clip_y1 &&
            rows[i] >= 0 && rows[i] < RS_MAXROWS)
            tab[rows[i]] = vals[i];
}

void rs_fill_circle(raster *r, int cx, int cy, int radius, uint16_t cw)
{
    i16 CX = w16(cx), CY = w16(cy), R = w16(radius);
    if (R <= 1) {
        if (R < 0) return;
        if (R == 0) { rs_put_pixel(r, CX, CY, cw); return; }
        rs_set_color(r, cw);
        rs_span(r, CX, CX, CY - 1);
        rs_span(r, CX - 1, CX + 1, CY);
        rs_span(r, CX, CX, CY + 1);
        return;
    }
    i16 ymin = w16(CY - R);
    if (ymin < r->clip_y0) ymin = r->clip_y0;
    i16 ymax = w16(CY + R);
    if (ymax > r->clip_y1) ymax = r->clip_y1;
    if (ymax < ymin) return;
    if (w16(CX + R) < r->clip_x0) return;
    if (w16(CX - R) > r->clip_x1) return;

    static i16 tab[RS_MAXROWS];   /* the original uses 200 words of stack */
    for (int y = ymin; y <= ymax; y++)
        if (y >= 0 && y < RS_MAXROWS) tab[y] = CX;   /* never read unset in practice */

    i16 a = 0, b = R, d = w16(3 - 2 * R);
    while (a < b) {
        circ_octants(r, tab, CX, CY, a, b);
        if (d < 0) {
            d = w16(d + a * 4 + 5);
        } else {
            d = w16(d + (a - b) * 4 + 10);
            b--;
        }
        a++;
    }
    if (a == b) circ_octants(r, tab, CX, CY, a, b);

    rs_set_color(r, cw);
    for (i16 y = ymin; y <= ymax; y++) {
        if (y < 0 || y >= RS_MAXROWS) continue;
        i16 lx = tab[y];
        rs_span(r, lx, w16(lx + 2 * (CX - lx)), y);
    }
}

/* ------------------------------------------------------------------------ */
/* lines: gfx_line 1ec0:1d40 (Pascal x0, y0, x1, y1, cw)                    */

/* initial minor-axis accumulator: low16((((2v+1) << 14) - 1) >>> 1) */
static u16 line_acc_init(i16 v)
{
    i16 d = w16(v * 2 + 1);
    i32 t = (i32)d * 16384;
    t -= 1;
    return (u16)((u32)t >> 1);
}

/* DX of IMUL d*slope, shifted left 2: bits 14..29 of the product */
static inline i16 clip_mul(i16 d, i16 slope)
{
    return w16(((i32)d * slope) >> 14);
}

/* IDIV (d:0000)/slope, then SAR 2 */
static inline i16 clip_div(raster *r, i16 d, i16 slope)
{
    i16 q, rem;
    idiv16(r, (i32)((u32)(u16)d << 16), slope, &q, &rem);
    return (i16)(q >> 2);
}

/* mode-4 x-major drawer 1ec0:24b0: SI = x0, DI = y0, DS:02bc = count */
static void line_xmajor(raster *r, i16 x, i16 y, i16 cnt, uint8_t col)
{
    int dir = 1;
    if (r->line_slope < 0) {
        r->line_acc |= 0x3fff;
        dir = -1;
    }
    uint8_t dl = r->pat_even, dh = r->pat_odd, t;
    if (y & 1) { t = dl; dl = dh; dh = t; }
    dh = ror8(dh, (unsigned)x & 3);
    dl = ror8(dl, (unsigned)x & 3);
    u16 acc = r->line_acc;
    uint8_t ch = (uint8_t)((acc >> 8) & 0xc0);
    int X = x, Y = y;
    for (;;) {
        if (dl & 1) plot(r, X, Y, col);
        X++;
        dh = ror8(dh, 1);
        dl = ror8(dl, 1);
        acc = (u16)(acc + (u16)r->line_slope);
        cnt--;
        if (cnt < 0) break;
        uint8_t a = (uint8_t)((acc >> 8) & 0xc0);
        bool changed = a != ch;
        ch = a;
        if (changed && cnt != 0) {   /* no row step on the last pixel */
            Y += dir;
            t = dl; dl = dh; dh = t;
        }
    }
}

/* mode-4 y-major drawer 1ec0:2527 (also used for single points) */
static void line_ymajor(raster *r, i16 x, i16 y, i16 cnt, uint8_t col)
{
    int dir = r->line_slope < 0 ? -1 : 1;   /* patched INC/DEC DI at 2579 */
    uint8_t dl = r->pat_even, dh = r->pat_odd, t;
    if (y & 1) { t = dl; dl = dh; dh = t; }
    dh = ror8(dh, (unsigned)x & 3);
    dl = ror8(dl, (unsigned)x & 3);
    u16 acc = r->line_acc;
    uint8_t ch = (uint8_t)((acc >> 8) & 0xc0);
    int X = x, Y = y;
    for (;;) {
        if (dl & 1) plot(r, X, Y, col);
        acc = (u16)(acc + (u16)r->line_slope);
        Y++;
        t = dl; dl = dh; dh = t;
        cnt--;
        if (cnt < 0) break;
        uint8_t a = (uint8_t)((acc >> 8) & 0xc0);
        if (a != ch) {
            X += dir;
            dh = ror8(dh, 1);   /* always ROR, even when stepping -x */
            dl = ror8(dl, 1);
        }
        ch = a;
    }
}

/* overflow-safe deltas (shared by both majors): DS:02cc = dx, DS:02ce = dy */
static void line_deltas(i16 si, i16 di, i16 bx, i16 cx, i16 *ddx, i16 *ddy)
{
    if (sub_ovf(bx, si, ddx)) {
        *ddx = w16(sar1(bx) - sar1(si));
        *ddy = w16(sar1(cx) - sar1(di));
    } else if (sub_ovf(cx, di, ddy)) {
        *ddy = w16(sar1(cx) - sar1(di));
        *ddx = sar1(*ddx);
    }
}

static void line_halve(i16 *ddx, i16 *ddy)
{
    if (abs16(*ddx) > 0x3fff || abs16(*ddy) > 0x3fff) {
        *ddx = sar1(*ddx);
        *ddy = sar1(*ddy);
    }
}

void rs_line(raster *r, int x0, int y0, int x1, int y1, uint16_t cw)
{
    uint8_t col = (uint8_t)cw;
    if ((uint8_t)(cw >> 8) != r->pattern) rs_set_pattern(r, (uint8_t)(cw >> 8));
    i16 si = w16(x0), di = w16(y0), bx = w16(x1), cx = w16(y1);
    const i16 X0 = r->clip_x0, X1 = r->clip_x1, Y0 = r->clip_y0, Y1 = r->clip_y1;

    for (int guard = 0; guard < 256; guard++) {    /* restart label 1d86 */
        /* major-axis test; on 16-bit overflow the original computes the
         * halved differences but leaves DX = y1>>1 (asm quirk, kept) */
        i16 ax, dx;
        if (sub_ovf(si, bx, &ax)) {
            ax = w16(sar1(di) - sar1(cx));
            dx = sar1(cx);
        } else {
            dx = ax;
            if (sub_ovf(di, cx, &ax)) {
                ax = w16(sar1(di) - sar1(cx));
                dx = sar1(cx);
            }
        }
        ax = abs16(ax);
        dx = abs16(dx);

        if (ax < dx) {
            /* ---- x-major 1dcb ---- */
            if (!(si < bx)) { i16 t = si; si = bx; bx = t; t = di; di = cx; cx = t; }
            if (si > X1 || bx < X0) return;
            i16 ddx, ddy;
            line_deltas(si, di, bx, cx, &ddx, &ddy);
            if (ddy != 0) ddy = w16(ddy + (ddy < 0 ? -1 : 1));
            line_halve(&ddx, &ddy);
            r->line_acc = line_acc_init(di) & 0x8000;
            i16 q, rem;
            idiv16(r, (i32)ddy * 32768 + (u16)ddx, w16(ddx * 2), &q, &rem);
            r->line_slope = q;
            i16 s = q;
            if (si < X0) { i16 d = w16(X0 - si); si = X0; di = w16(di + clip_mul(d, s)); continue; }
            if (bx > X1) { i16 d = w16(X1 - bx); bx = X1; cx = w16(cx + clip_mul(d, s)); continue; }
            if (s >= 0) {
                if (di > Y1 || cx < Y0) return;
                if (di < Y0) { i16 d = w16(Y0 - di); di = Y0; si = w16(si + clip_div(r, d, s)); continue; }
                if (cx > Y1) { i16 d = w16(Y1 - cx); cx = Y1; bx = w16(bx + clip_div(r, d, s)); continue; }
            } else {
                if (cx > Y1 || di < Y0) return;
                if (cx < Y0) { i16 d = w16(Y0 - cx); cx = Y0; bx = w16(bx + clip_div(r, d, s)); continue; }
                if (di > Y1) { i16 d = w16(Y1 - di); di = Y1; si = w16(si + clip_div(r, d, s)); continue; }
            }
            line_xmajor(r, si, di, w16(bx - si), col);
            return;
        }

        /* ---- y-major 1fca ---- */
        if ((ax | dx) == 0) {
            if (si > X1 || di > Y1 || si < X0 || di < Y0) return;
            line_ymajor(r, si, di, 0, col);   /* uses stale DS:02b8/02ba */
            return;
        }
        if (!(di < cx)) { i16 t = si; si = bx; bx = t; t = di; di = cx; cx = t; }
        if (di > Y1 || cx < Y0) return;
        i16 ddx, ddy;
        line_deltas(si, di, bx, cx, &ddx, &ddy);
        line_halve(&ddx, &ddy);
        r->line_acc = line_acc_init(si);
        i16 q, rem;
        idiv16(r, (i32)ddx * 32768 + (u16)ddy, w16(ddy * 2), &q, &rem);
        r->line_slope = q;
        i16 s = q;
        if (di < Y0) { i16 d = w16(Y0 - di); di = Y0; si = w16(si + clip_mul(d, s)); continue; }
        if (cx > Y1) { i16 d = w16(Y1 - cx); cx = Y1; bx = w16(bx + clip_mul(d, s)); continue; }
        if (s >= 0) {
            if (si > X1 || bx < X0) return;
            if (si < X0) { i16 d = w16(X0 - si); si = X0; di = w16(di + clip_div(r, d, s)); continue; }
            if (bx > X1) { i16 d = w16(X1 - bx); bx = X1; cx = w16(cx + clip_div(r, d, s)); continue; }
        } else {
            if (bx > X1 || si < X0) return;
            /* no restart in this branch */
            if (bx < X0) { i16 d = w16(X0 - bx); bx = X0; cx = w16(cx + clip_div(r, d, s)); }
            if (si > X1) { i16 d = w16(X1 - si); si = X1; di = w16(di + clip_div(r, d, s)); }
        }
        i16 cnt = w16(cx - di);
        if (cnt < 0) return;
        line_ymajor(r, si, di, cnt, col);
        return;
    }
}

/* ------------------------------------------------------------------------ */
/* polygon: gfx_fill_polygon 1ec0:14d7 (cdecl far: int *pts, int n, cw)     */

typedef struct {
    const i16 *p;
    int last;
} poly_pts;

#define PX(i) (P->p[2 * (i)])
#define PY(i) (P->p[2 * (i) + 1])

static inline int pnext(const poly_pts *P, int i) { return i + 1 > P->last ? 0 : i + 1; }
static inline int pprev(const poly_pts *P, int i) { return i - 1 < 0 ? P->last : i - 1; }

/* 1ec0:17ea - bisect an edge for the row y = clip_y0.
 * In: (SI,DI) = upper point (y < clip_y0), (BX,CX) = lower point. */
static void poly_bisect(const raster *r, i16 *pDI, i16 *pSI, i16 BX, i16 CX)
{
    const i16 Y0 = r->clip_y0;
    i16 DI = *pDI, SI = *pSI, AX, DX;
    i16 hy = w16(sar1(CX) - sar1(DI));
    i16 hx = w16(sar1(BX) - sar1(SI));
    bool neg = hx < 0;
    if (!neg) AX = w16(SI + hx);
    else { hx = w16(-hx); AX = w16(SI - hx); }
    DX = w16(DI + hy);
    for (int guard = 0; guard < 64; guard++) {
        if (DX == Y0) { DI = Y0; SI = AX; break; }
        if (DX < Y0) { DI = DX; SI = AX; }
        else { CX = DX; BX = AX; }
        i16 t = w16(BX - SI), h;
        if (!neg) {
            h = sar1(t);
            if (h == 0) h = (i16)(t & 1);
            AX = w16(h + SI);
        } else {
            t = w16(-t);
            h = sar1(t);
            if (h == 0) h = (i16)(t & 1);
            AX = w16(SI - h);
        }
        i16 t2 = w16(CX - DI), h2 = sar1(t2);
        if (h2 == 0) break;
        DX = w16(h2 + DI);
    }
    *pDI = DI;
    *pSI = SI;
}

enum { SETUP_OK = 0, SETUP_DONE = 1, SETUP_FLAT = 2 };

/* maybe_poly_edge_setup_l 1ec0:19f1 / maybe_poly_edge_setup_r 1ec0:1b0e
 * AX = next vertex, BP = current row, edge x = start x. */
static int poly_setup(raster *r, const poly_pts *P, rs_edge *e, bool right,
                      int next, i16 BP)
{
    r->poly_edges = w16(r->poly_edges - 1);
    if (r->poly_edges < 0) return SETUP_DONE;
    i16 x1 = PX(next), y1 = PY(next);
    e->endx = x1;
    e->endy = y1;
    i32 dy32 = (i32)y1 - BP;
    u16 DI = (u16)dy32;
    i16 dyhi = w16(dy32 >> 16);
    if (dy32 == 0) return SETUP_FLAT;
    i32 dx32 = (i32)x1 - e->x;
    u16 CX = (u16)dx32;
    const i16 dxhi = w16(dx32 >> 16);   /* DS:0272, never updated */
    u16 AX = DI;
    bool sf = (i16)CX < 0;
    for (int guard = 0; guard < 32; guard++) {
        i16 sx = (i16)AX < 0 ? -1 : 0;
        if (sx == dyhi) {
            if (dyhi < 0) { if ((i16)AX > (i16)0xc001) break; }
            else if ((i16)AX < 0x3fff) break;
        }
        u16 c = (u16)dyhi & 1;
        dyhi = (i16)(dyhi >> 1);
        AX = (u16)((AX >> 1) | (c << 15));
        DI = AX;
        i16 dxr = dxhi;
        c = (u16)dxr & 1;
        dxr = (i16)(dxr >> 1);
        CX = (u16)((CX >> 1) | (c << 15));
        sf = dxr < 0;
    }
    /* 1a76 */
    i16 divisor = (i16)AX;
    i16 B = abs16(divisor), S = abs16((i16)CX);
    if (!(B > S)) divisor = w16(divisor + (divisor < 0 ? -1 : 1));
    i16 q, rem;
    idiv16(r, (i32)(((u32)(u16)dxhi << 16) | CX), divisor, &q, &rem);
    i16 dy = (i16)DI;
    e->qn = q;
    if (!sf) {
        i16 rem2 = w16(rem * 2);
        e->en = rem2;
        e->err = w16(rem2 - dy);
        e->ep = w16(rem2 - 2 * dy);
        e->qp = w16(q + 1);
        if (right && q >= 1) {             /* 1bda: tests ep, not err */
            if (e->ep < 0) { e->x = w16(e->x + q); e->err = w16(e->err + rem2); }
            else { e->x = w16(e->x + q + 1); e->err = w16(e->err + e->ep); }
        }
    } else {
        i16 rem2 = w16(-rem * 2);
        e->en = rem2;
        e->err = w16(rem2 - dy - 1);
        e->ep = w16(rem2 - 2 * dy);
        e->qp = w16(q - 1);
        if (!right && q <= -1) {           /* 1aea */
            if (e->err < 0) { e->x = w16(e->x + q); e->err = w16(e->err + rem2); }
            else { e->x = w16(e->x + q - 1); e->err = w16(e->err + e->ep); }
        }
    }
    return SETUP_OK;
}

/* row step of the self-modified loop 1ec0:18c0..1903 */
static inline void poly_step(rs_edge *e)
{
    if (e->err < 0) { e->err = w16(e->err + e->en); e->x = w16(e->x + e->qn); }
    else { e->err = w16(e->err + e->ep); e->x = w16(e->x + e->qp); }
}

void rs_fill_polygon(raster *r, const int *ipts, int n, uint16_t cw)
{
    rs_set_color(r, cw);
    if (n <= 0) return;
    i16 stackbuf[2 * 64];
    i16 *buf = n <= 64 ? stackbuf : malloc(sizeof(i16) * 2 * (size_t)n);
    if (!buf) return;
    for (int i = 0; i < 2 * n; i++) buf[i] = w16(ipts[i]);
    poly_pts PP = { buf, n - 1 }, *P = &PP;
    rs_edge *L = &r->pl, *R = &r->pr;
    const i16 CY0 = r->clip_y0, CY1 = r->clip_y1;
    int guard = 0;
    i16 BP;
    int rc;

    r->poly_edges = w16(n);

    /* find top (min y, last on ties) and max y */
    i16 miny = PY(0), maxy = miny;
    int topi = 0, tie = -1;
    for (int i = 1; i < n; i++) {
        if (!(miny < PY(i))) {
            tie = (miny == PY(i)) ? topi : -1;
            miny = PY(i);
            topi = i;
        }
        if (!(maxy > PY(i))) maxy = PY(i);
    }
    if (maxy <= CY0) goto out;

    if (tie != -1) {
        /* flat top 1557: leftmost (last) / rightmost (first) top vertex */
        i16 lx = PX(topi), rx = (i16)0x8000;
        int li = topi, ri = tie, cnt = 0;
        for (int i = 0; i < n; i++) {
            if (PY(i) != miny) continue;
            cnt++;
            if (!(lx < PX(i))) { lx = PX(i); li = i; }
            if (rx < PX(i)) { rx = PX(i); ri = i; }
        }
        L->cur = (i16)li;
        R->cur = (i16)ri;
        L->x = PX(li);
        BP = PY(li);
        R->x = PX(ri);
        if (cnt == n) {                        /* degenerate: one row */
            if (BP > CY1) goto out;
            i16 a = L->x, d = R->x;
            if (!(a < d)) { i16 t = a; a = d; d = t; }
            span_raw(r, a, d, BP);
            goto out;
        }
        int di, si, lnext, rnext;
        i16 cx;
    lw0:
        di = L->cur;
    lw1:
        if (++guard > 4 * n + 16) goto out;
        si = di; cx = PX(di); di = pprev(P, di);
        if (PY(di) != BP) { lnext = di; L->cur = (i16)si; goto lfound; }
        if (PX(di) == cx) goto lw1;
        di = L->cur;
    lw2:
        if (++guard > 8 * n + 16) goto out;
        si = di; di = pnext(P, di);
        if (PY(di) != BP) { lnext = di; L->cur = (i16)si; goto lfound; }
        if (PX(di) == cx) goto lw2;
        L->cur = (i16)pnext(P, L->cur);
        goto lw0;
    lfound:
        guard = 0;
    rw0:
        di = R->cur; cx = PX(di);
    rw1:
        if (++guard > 4 * n + 16) goto out;
        si = di; di = pnext(P, di);
        if (PY(di) != BP) { rnext = di; R->cur = (i16)si; goto rfound; }
        if (PX(di) == cx) goto rw1;
        di = R->cur;
    rw2:
        if (++guard > 8 * n + 16) goto out;
        si = di; di = pprev(P, di);
        if (PY(di) != BP) { rnext = di; R->cur = (i16)si; goto rfound; }
        if (PX(di) == cx) goto rw2;
        R->cur = (i16)pnext(P, R->cur);
        goto rw0;
    rfound:
        L->next = (i16)lnext;
        R->next = (i16)rnext;
    } else {
        /* single top vertex 167b: left = neighbour with smaller x */
        L->cur = R->cur = (i16)topi;
        L->x = R->x = PX(topi);
        BP = PY(topi);
        int a = pnext(P, topi), d = pprev(P, topi);
        if (!(PX(a) < PX(d))) { int t = a; a = d; d = t; }
        L->next = (i16)a;
        R->next = (i16)d;
    }

    /* 16d0: top above the clip -> walk + bisect both chains to clip_y0 */
    if (BP < CY0) {
        i16 top = BP;
        for (guard = 0; PY(L->next) <= CY0; ) {
            if (++guard > n + 2) goto out;
            int a = pnext(P, L->next);
            if (a == L->cur) a = pprev(P, L->next);
            int old = L->next;
            L->next = (i16)a; L->cur = (i16)old;
            L->x = PX(old); BP = PY(old);
            L->endx = PX(a); L->endy = PY(a);
        }
        { i16 yy = BP, xx = L->x;
          poly_bisect(r, &yy, &xx, PX(L->next), PY(L->next));
          L->x = xx; }                         /* y -> DS:024c (unused) */
        BP = top;
        for (guard = 0; PY(R->next) <= CY0; ) {
            if (++guard > n + 2) goto out;
            int a = pnext(P, R->next);
            if (a == R->cur) a = pprev(P, R->next);
            int old = R->next;
            R->next = (i16)a; R->cur = (i16)old;
            R->x = PX(old); BP = PY(old);
            R->endx = PX(a); R->endy = PY(a);
        }
        { i16 yy = BP, xx = R->x;
          poly_bisect(r, &yy, &xx, PX(R->next), PY(R->next));
          R->x = xx; BP = yy; }
    }

    /* 17b7 */
    rc = poly_setup(r, P, L, false, L->next, BP);
    if (rc == SETUP_DONE) goto final;
    if (rc == SETUP_FLAT) goto left_adv;
    rc = poly_setup(r, P, R, true, R->next, BP);
    if (rc == SETUP_DONE) goto final;
    if (rc == SETUP_FLAT) goto right_adv;
    if (BP > CY1) goto out;
    r->poly_prev_r = 0x7fff;
    r->poly_prev_l = (i16)0x8000;

    guard = 0;
row:                                            /* 189f */
    if (++guard > 100000) goto out;
    {
        i16 a = L->x, d = R->x;
        if (a > d) {                            /* 189c: swap edges */
            rs_edge t = *L; *L = *R; *R = t;
            goto row;
        }
        if (a > r->poly_prev_r) a = r->poly_prev_r;
        if (d < r->poly_prev_l) d = r->poly_prev_l;
        r->poly_prev_l = a;
        r->poly_prev_r = d;
        span_raw(r, a, d, BP);
        poly_step(L);
        poly_step(R);
        BP = w16(BP + 1);
        if (BP > CY1) goto out;
        if (BP >= R->endy) goto right_end;
    }
check_left:                                     /* 1911 */
    if (BP >= L->endy) goto left_end;
    goto row;

right_end:                                      /* 1919 */
    r->poly_prev_r = R->x;
right_adv:                                      /* 1921 */
    if (++guard > 100000) goto out;
    {
        int b = pnext(P, R->next);
        if (b == R->cur) b = pprev(P, R->next);
        R->cur = R->next;
        R->next = (i16)b;
        if (BP > PY(b)) { R->x = r->poly_prev_r; goto final; }
        R->x = R->endx;
        BP = R->endy;
        rc = poly_setup(r, P, R, true, R->next, BP);
        if (rc == SETUP_DONE) goto final;
        if (rc == SETUP_FLAT) goto right_adv;
        goto check_left;
    }

left_end:                                       /* 1980 */
    r->poly_prev_l = L->x;
left_adv:                                       /* 1986 */
    if (++guard > 100000) goto out;
    {
        int b = pnext(P, L->next);
        if (b == L->cur) b = pprev(P, L->next);
        L->cur = L->next;
        L->next = (i16)b;
        if (BP > PY(b)) { L->x = r->poly_prev_l; goto final; }
        L->x = L->endx;
        BP = L->endy;
        rc = poly_setup(r, P, L, false, L->next, BP);
        if (rc == SETUP_DONE) goto final;
        if (rc == SETUP_FLAT) goto left_adv;
        goto row;
    }

final:                                          /* 19c2 */
    {
        i16 a = L->x, d = R->x;
        if (BP > CY1) goto out;
        if (!(a < d)) { i16 t = a; a = d; d = t; }
        span_raw(r, a, d, BP);
    }
out:
    if (buf != stackbuf) free(buf);
}

#undef PX
#undef PY

/* ------------------------------------------------------------------------ */
/* horizon                                                                  */

/* maybe_horizon_edge_table 1ec0:7771 (near Pascal: table, &ybot, &ytop, ey,
 * ex, cy, cx).  (cx,cy) = horizon centre, (ex,ey) = one rotated end point.
 * Writes table[y] = x where the horizon crosses row y (8.8 DDA, rows cy..cy+n,
 * mirrored about the centre for cy-n..cy), only for rows inside the clip. */
void rs_horizon_edge_table(raster *r, int16_t *table, int cx, int cy, int ex,
                           int ey, int *ytop, int *ybot)
{
    i16 CX = w16(cx), CY = w16(cy), EX = w16(ex), EY = w16(ey);
    if (EY < CY) {
        EX = w16(CX * 2 - EX);
        EY = w16(CY * 2 - EY);
    }
    i16 n = w16(EY - CY);                      /* DS:075e */
    *ytop = w16(CY - n);
    *ybot = w16(CY + n);
    if (n == 0) return;
    i32 slope;                                 /* DS:0760/0762 */
    if (n == 1) {
        slope = (i32)((u32)(i32)w16(EX - CX) << 8);
    } else {
        i32 num = (i32)((u32)(i32)w16(EX - CX) << 9) + (u16)n;
        i16 dv = w16(n * 2), q, rem;
        idiv16(r, num, dv, &q, &rem);
        if (r->div_overflow) {                 /* sticky DS:0772 */
            r->div_overflow = false;
            q = 0x7fff;
            if (w16(num >> 16) < 0) q = w16(-q);
            if (dv < 0) q = w16(-q);
        }
        slope = q;
    }
    i32 acc = (i32)((u32)((i32)CX * 2 + 1) << 8);
    acc -= 1;
    acc >>= 1;
    i16 si = CY, di = CY, bp = w16(CX * 2);
    do {
        i16 xv = w16(acc >> 8);
        if (si >= r->clip_y0 && si <= r->clip_y1) table[si] = xv;
        if (di >= r->clip_y0 && di <= r->clip_y1) table[di] = w16(bp - xv);
        acc = (i32)((u32)acc + (u32)slope);
        si++;
        di--;
        n--;
    } while (n >= 0);
}

/* draw_horizon 1ec0:7cf6 (near, args [bp+4] = col_a, [bp+6] = col_b).
 *
 * Horizon centre point:
 *   analytic (DS:076e != 0; set only around the render_view call at
 *   1068:c54c with hfov DS:e06b = 0x1e0): pitch p is folded into
 *   [-0x2d0, 0x2d0] (p in [0x2d0,0x5a0] -> 0x5a0-p, flip; p in
 *   [0x5a0,0x870] -> 0x10e0-p, flip again; p >= 0x870 -> p-0xb40);
 *   |p| > hfov -> not visible.  Otherwise
 *     hy = view_cy +/- muldiv(viewport_h/2, p, hfov)   (- when flipped)
 *     hx = view_cx, then rotate2d(-roll) about the view centre and
 *     hx = view_cx + ((hx-view_cx) * aspect_y >> 16).
 *   3D (DS:076e == 0, the normal out-of-cockpit/world view): the vector
 *     (0, view[+0x50] << 16, 30000 << 16) with view[+0x50] =
 *     (world[+2] * 30000) >> zoom_shift (DS:de5a), multiplied by the inverse
 *     camera matrix DS:de78 (1ec0:af51) and projected by 1ec0:868a; that
 *     screen point is h->hx/h->hy here (caller computes it).
 * Then |hx| or |hy| > 15000 -> not visible; half length
 *   L = max((view_w*aspect_x)>>16, (view_h*aspect_y)>>16);
 * end points (hx-L,hy), (hx+L,hy) rotated by -roll about (hx,hy), their x
 * offsets scaled by aspect_y; the edge table gives rows ytop..ybot.
 * Rows above get col_a/col_b by end-point x order, rows below the other,
 * band rows are split; colours swap when 0x2d0 < pitch < 0x870 (inverted).
 * Not visible -> whole view col_a if 0 <= pitch < 0x5a0, else col_b. */
void rs_draw_horizon(raster *r, const rs_horizon *h)
{
    const uint8_t A = h->col_a, B = h->col_b;
    const i16 pitch = w16(h->pitch);
    i16 hx, hy;
    static i16 table[RS_MAXROWS];

    if (A == B) {
        rs_fill_rows(r, r->clip_y0, r->view_h, B);
        return;
    }
    if (h->analytic) {
        bool flipped = false;
        i16 p = pitch;
        if (p >= 0x2d0 && p <= 0x5a0) { p = w16(0x5a0 - p); flipped = true; }
        if (p >= 0x5a0 && p <= 0x870) { p = w16(0x10e0 - p); flipped = !flipped; }
        if (p >= 0x870) p = w16(p - 0xb40);
        i16 fov = w16(h->hfov);
        if (p > fov || p < w16(-fov)) goto fail;
        i16 vh = w16(h->viewport_h);
        i16 half = (i16)(vh / 2);              /* CWD; SUB AX,DX; SAR AX,1 */
        i16 d, rem;
        idiv16(r, (i32)half * p, fov, &d, &rem);   /* muldiv 1ec0:e206 */
        if (flipped) d = w16(-d);
        int px = r->view_cx, py = w16(r->view_cy + d);
        rs_rotate2d(-h->roll, r->view_cx, r->view_cy, &px, &py);
        /* NB: the original scales x by aspect_y (DS:0694) here, not aspect_x */
        hx = w16(lmul_hi(w16(px - r->view_cx), h->aspect_y) + r->view_cx);
        hy = (i16)py;
    } else {
        hx = w16(h->hx);
        hy = w16(h->hy);
    }

    /* 7ec3 */
    if (abs16(hx) > 15000 || abs16(hy) > 15000) goto fail;
    {
        i16 lw = lmul_hi(r->view_w, h->aspect_x);
        i16 lh = lmul_hi(r->view_h, h->aspect_y);
        i16 L = lw >= lh ? lw : lh;
        int e1x = w16(hx - L), e1y = hy, e2x = w16(hx + L), e2y = hy;
        rs_rotate2d(-h->roll, hx, hy, &e1x, &e1y);
        rs_rotate2d(-h->roll, hx, hy, &e2x, &e2y);
        e1x = w16(lmul_hi(w16(e1x - hx), h->aspect_y) + hx);
        e2x = w16(lmul_hi(w16(e2x - hx), h->aspect_y) + hx);
        int ytop, ybot;
        rs_horizon_edge_table(r, table, hx, hy, e2x, e2y, &ytop, &ybot);
        if (ytop > r->clip_y1) goto fail;
        if (ybot < r->clip_y0) goto fail;
        if (ytop < r->clip_y0) ytop = r->clip_y0;
        if (ybot > r->clip_y1) ybot = r->clip_y1;
        uint8_t s54, s48, above, below, t;
        if ((i16)e1y < (i16)e2y) { s54 = B; s48 = A; } else { s54 = A; s48 = B; }
        if (ytop > ybot) ytop = ybot;
        if ((i16)e1x <= (i16)e2x) { above = A; below = B; } else { above = B; below = A; }
        if (pitch > 0x2d0 && pitch < 0x870) {
            t = s54; s54 = s48; s48 = t;
            t = above; above = below; below = t;
        }
        (void)s48;
        if (ytop > r->clip_y0) rs_fill_rows(r, r->clip_y0, ytop - r->clip_y0, above);
        if (ybot < r->clip_y1) rs_fill_rows(r, ybot + 1, r->clip_y1 - ybot, below);
        if (ytop == ybot) {
            rs_fill_rows(r, ytop, 1, B);
            return;
        }
        if (ytop < 0 || ybot >= RS_MAXROWS) return;
        if (s54 == B) rs_fill_split(r, &table[ytop], ytop, ybot, B, A);
        else rs_fill_split(r, &table[ytop], ytop, ybot, A, B);
        return;
    }
fail:
    rs_fill_rows(r, r->clip_y0, r->view_h, (pitch >= 0 && pitch < 0x5a0) ? A : B);
}
