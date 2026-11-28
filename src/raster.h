/*
 * raster.h - pixel-exact port of the Su-25 Stormovik 2D rasteriser
 * (segment 1ec0 of SU25.EXE), MCGA/VGA 320x200x256 path (mode index 4) only.
 *
 * All primitives draw into a caller-provided 8-bit chunky buffer.  Internally
 * every coordinate is handled as a 16-bit signed integer exactly like the
 * original (overflow wraps, 16-bit IDIV overflow behaves like the game's
 * INT 0 handler 1ec0:81c8, which skips the IDIV and leaves AX/DX = dividend).
 * The only deliberate deviations are memory-safety guards: nothing is ever
 * written outside [0,width) x [0,height) of the buffer, and spans whose
 * clipped end is left of their start are dropped (the original would run a
 * REP STOS with a negative count).
 *
 * Coordinate conventions
 *   - Clip rectangle is INCLUSIVE on both ends: clip_x0..clip_x1,
 *     clip_y0..clip_y1 (DS:dcf4, dcf6, dcf8, dcfa).
 *   - A "colour word" (cw) is what the original passes on the stack:
 *     low byte = palette index, high byte = fill pattern (0xFF = solid).
 *     Model faces store them as +3 colour, +4 pattern, read as one word.
 *
 * Fill pattern (MCGA), from gfx_set_pattern 1ec0:302a mode 4:
 *     pat_even = (p & 0x0F) * 0x11      used on even rows (y & 1 == 0)
 *     pat_odd  = (p >> 4)   * 0x11      used on odd rows
 *   A pixel (x,y) is written iff bit (x & 3) of the row's nibble is set;
 *   0 bits leave the destination pixel unchanged (transparent).
 *   Spans, lines, rects, circles and polygons use that rule.  The single-pixel
 *   routine (1ec0:298f) uses the OPPOSITE row parity (odd rows use pat_even),
 *   and y-major lines that step towards -x rotate the pattern the wrong way
 *   (both are original quirks, reproduced).  Row fills (fill_rows, horizon)
 *   ignore the pattern.
 *   e.g. 0x5A: even rows draw x&3 in {1,3}, odd rows x&3 in {0,2} (checker);
 *        0xA5 is the other checker phase; 0x28 = even {3}, odd {1};
 *        0x14 = even {2}, odd {0}; 0x41 = even {0}, odd {2}.
 *   gfx_init_dither 3093 / gfx_define_dither 30f1 only build CGA/EGA/Tandy
 *   dither tables (DS:033a, 039a, EGA latches); they have no effect in mode 4
 *   and are not ported.
 */
#ifndef RASTER_H
#define RASTER_H

#include <stdbool.h>
#include <stdint.h>

#define RS_CW(colour, pattern) ((uint16_t)(((pattern) << 8) | ((colour) & 0xFF)))
#define RS_SOLID 0xFF

/* Edge state of gfx_fill_polygon (the original keeps it in DS:0242.. and in
 * self-modified immediates of the row loop 1ec0:189c..1917). */
typedef struct {
    int16_t x, err;       /* current x (DS:024a / 0252), error (DS:025c / 025a) */
    int16_t cur, next;    /* vertex indices (DS:0242/0244, 0246/0248)           */
    int16_t endx, endy;   /* next vertex (DS:024e/0250, 0256/0258)              */
    int16_t qn, qp;       /* x step when err<0 / err>=0                         */
    int16_t en, ep;       /* err add when err<0 / err>=0                        */
} rs_edge;

typedef struct {
    /* target buffer */
    uint8_t *pix;
    int stride, width, height;

    /* gfx_set_clip state (inclusive) */
    int16_t clip_x0, clip_y0, clip_x1, clip_y1; /* DS:dcf4 dcf8 dcf6 dcfa */
    int16_t view_w, view_h;                     /* DS:d975 d977 */
    int16_t view_cx, view_cy;                   /* DS:d979 d97b projection centre */
    int16_t fill_x0, fill_w;                    /* DS:d981 d97d (row fill origin/width) */

    /* colour state */
    uint8_t color;          /* DS:0230 */
    uint8_t pattern;        /* DS:048a, last pattern byte given to set_pattern */
    uint8_t pat_even, pat_odd; /* DS:048c / 048d */
    bool pattern_on;        /* DS:0488 (pattern != 0xFF)            */
    bool span_patterned;    /* DS:045a routine chosen by set_color  */

    /* sticky divide-overflow flag DS:0772 (set by every emulated IDIV
     * overflow, consumed by rs_horizon_edge_table) */
    bool div_overflow;

    /* state the original keeps between calls */
    uint16_t line_acc;      /* DS:02b8 */
    int16_t line_slope;     /* DS:02ba */
    rs_edge pl, pr;         /* polygon left/right edges */
    int16_t poly_prev_l, poly_prev_r; /* DS:0286 / 0288 */
    int16_t poly_edges;     /* DS:0234 */
} raster;

/* Initialise: buffer, colour 0, pattern solid, clip = whole 320x200 screen
 * (gfx_reset_clip 1ec0:0590 = set_clip(0,0,DS:0162,DS:0164)). */
void rs_init(raster *r, uint8_t *pix, int stride, int width, int height);

/* gfx_set_clip 1ec0:140f (x, y, w, h): clip = [x, x+w-1] x [y, y+h-1],
 * view_w/h = w/h, view centre = ((x + x+w-1) >> 1, (y + y+h-1) >> 1)
 * (unsigned 16-bit shift), row-fill origin = x, row-fill width = w. */
void rs_set_clip(raster *r, int x, int y, int w, int h);

/* gfx_set_pattern 1ec0:302a (pattern byte). */
void rs_set_pattern(raster *r, uint8_t pattern);

/* gfx_set_color 1ec0:1ca1 (colour word): colour = low byte; if the high
 * byte differs from the current pattern calls set_pattern; then selects the
 * solid or patterned span routine. */
void rs_set_color(raster *r, uint16_t cw);

/* gfx_span 1ec0:2a30 (x0, x1, y): y-clipped, x-clipped span in the current
 * colour/pattern; x0 must be <= x1 (not sorted). */
void rs_span(raster *r, int x0, int x1, int y);

/* gfx_hline 1ec0:05a2 (x0, x1, y, cw) = set_color + span. */
void rs_hline(raster *r, int x0, int x1, int y, uint16_t cw);

/* gfx_vline 1ec0:05c4 (x, y0, y1, cw) = gfx_line(x, y0, x, y1, cw). */
void rs_vline(raster *r, int x, int y0, int y1, uint16_t cw);

/* gfx_line 1ec0:1d40 (Pascal x0, y0, x1, y1, cw), both end points
 * inclusive.  Fixed point (1.0 = 0x4000) DDA on the minor axis; x-major
 * lines use dy' = dy +/- 1 and suppress the row step on the last pixel.
 * Clipping is iterative (move an end point to the clip edge, restart). */
void rs_line(raster *r, int x0, int y0, int x1, int y1, uint16_t cw);

/* gfx_put_pixel 1ec0:28ac (x, y, cw). */
void rs_put_pixel(raster *r, int x, int y, uint16_t cw);

/* gfx_fill_rect 1ec0:31b8 (x, y, w, h, cw). */
void rs_fill_rect(raster *r, int x, int y, int w, int h, uint16_t cw);

/* gfx_rect_outline 1ec0:0633 (x, y, w, h, cw). */
void rs_rect_outline(raster *r, int x, int y, int w, int h, uint16_t cw);

/* gfx_fill_circle 1ec0:08e0 (cx, cy, radius, cw). */
void rs_fill_circle(raster *r, int cx, int cy, int radius, uint16_t cw);

/* gfx_fill_polygon 1ec0:14d7 (cdecl: int pts[], n, cw): pts = n (x,y) pairs
 * of integer screen coordinates (no sub-pixel part, nothing is rounded).
 * Convex only: one span per row, between a "left" and a "right" chain.
 *   - Not drawn at all if max y <= clip_y0.
 *   - Rows: from the top vertex row (or exactly clip_y0, found by bisecting
 *     both chains if the top is above the clip) down to the bottom vertex row
 *     inclusive, stopping after clip_y1.  Flat tops/bottoms are included.
 *   - Each edge is a Bresenham-style DDA: q,rem = dx / (dy + sign) when
 *     |dx| >= |dy| (else dx / dy); err0 = 2rem - dy (dx>=0) or 2rem - dy - 1
 *     (dx<0); per row x += q (+1 / -1 when err >= 0).  A left edge going left
 *     and a right edge going right are pre-stepped once on their first row
 *     when |q| >= 1, so the start row covers the whole run.
 *   - Span ends are inclusive; each row's span is widened to overlap the
 *     previous drawn span (left = min(left, prev_right), right =
 *     max(right, prev_left)), so steep slivers stay connected.
 *   - x is clipped per span; y is clipped by the rasteriser itself; any
 *     16-bit coordinates are accepted (no pre-clipping needed).
 *   - The edge state persists in *r between calls, as in the original. */
void rs_fill_polygon(raster *r, const int *pts, int n, uint16_t cw);

/* gfx_fill_rows mode 4 = 1ec0:0c08 (y, h, colour): solid rows, no pattern. */
void rs_fill_rows(raster *r, int y, int h, uint8_t colour);

/* gfx_fill_split_rows mode 4 = 1ec0:0d92/0faf
 * (xtab, y0, y1, left, right): row y (y0..y1) uses xtab[y-y0]. */
void rs_fill_split(raster *r, const int16_t *xtab, int y0, int y1,
                   uint8_t left, uint8_t right);

/* maybe_horizon_edge_table 1ec0:7771 (table, &ybot, &ytop, ey, ex, cy, cx).
 * table is indexed by ABSOLUTE screen row and must have >= clip_y1+1 entries. */
void rs_horizon_edge_table(raster *r, int16_t *table, int cx, int cy, int ex,
                           int ey, int *ytop, int *ybot);

/* Inputs of draw_horizon 1ec0:7cf6. */
typedef struct {
    uint8_t col_a;     /* [bp+4] = world[+1]: fills the screen when pitch in [0,0x5a0) */
    uint8_t col_b;     /* [bp+6] = world[+0] */
    int pitch, roll;   /* camera pitch/roll, 1/8 degree (DS:de54 / de56) */
    bool analytic;     /* DS:076e: 1 = compute horizon point from pitch     */
    int hfov;          /* DS:e06b, half vertical FOV in 1/8 deg (analytic)  */
    int viewport_h;    /* g_rv_viewport[+6] (analytic)                      */
    int hx, hy;        /* !analytic: projected horizon point (see .c)       */
    int32_t aspect_x, aspect_y; /* DS:0690 / 0694, 16.16 (0x10000 = 1.0)    */
} rs_horizon;

/* draw_horizon 1ec0:7cf6 (fills the whole view area). */
void rs_draw_horizon(raster *r, const rs_horizon *h);

/* trig helpers used by the horizon (exact tables) */
int rs_sin_q14(int angle);   /* 1ec0:788e, angle 0..0xb3f */
int rs_cos_q14(int angle);   /* 1ec0:78db */
/* rotate2d 1ec0:79f5 (angle, centre, point): rotates *px,*py about cx,cy. */
void rs_rotate2d(int angle, int cx, int cy, int *px, int *py);

#endif
