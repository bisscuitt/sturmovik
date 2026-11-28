/* Head-up display (see hud.h). Port of 1068:b0c0..bc9d, MCGA path; addresses in the comments.
 *
 * Primitives are the 1ec0 ones (raster.c: gfx_hline 05a2, gfx_vline 05c4, gfx_line 1d40,
 * gfx_rect_outline 0633) clipped to the 3D viewport, the text is the cached cyr4x6 font
 * (draw_text4x6_aligned 2bc0:0004 -> mode-4 routine 2bc0:004f; not clipped), fg = HUD colour. */
#include "hud.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "ealib.h"
#include "exe.h"
#include "fixmath.h"
#include "gfx.h"
#include "mission.h"
#include "pic.h"
#include "raster.h"
#include "rng.h"

/* ------------------------------------------------------------------ state */

static struct {
    int16_t color_idx;   /* DS:e6d9 */
    int16_t color_bg;    /* DS:e6db (0xffff on MCGA: no text background) */
    uint16_t color;      /* DS:e6dd */
    uint8_t damage;      /* DS:e7e5 */
    /* message line */
    char msg[96];        /* DS:b84c */
    int16_t msg_x;       /* DS:b84a */
    uint32_t msg_until;  /* DS:b846 */
    /* look marker */
    bool look_dirty;     /* DS:e6e5 */
    int16_t look_sx, look_sy; /* DS:e6e1 / e6e3 */
    int last_view;
    /* windscreen holes (DS:b880 count, b88a[2] first holes, b882[2] second holes; x = 0: none) */
    int nholes;
    int16_t hole1[2][2], hole2[2][2];
    picture bullet;      /* bullet.pic (two 48x38 sprites side by side) */
    uint8_t *bullet_mask;/* bulletm.msk, 96x38 1 bpp, 1 = sprite pixel */
    /* drawing */
    raster rs;
    bool rs_ok;
    int16_t cx, cy;      /* DS:d979 / d97b */
} H;

/* DS:250c (outside views / no panel) and DS:2524 (cockpit panel): 12 words copied to DS:b82e */
static const int16_t k_layout_out[12] = {4, 1, 316, 1, 4, 198, 316, 198, 1, 198, 4, 316};
static const int16_t k_layout_cp[12] = {4, 1, 316, 1, 16, 100, 304, 100, 1, 100, 4, 316};
static const int16_t *L; /* DS:b82e.. */
enum { L_X = 0, L_Y = 1, L_WPN_X = 4, L_WPN_Y = 5, L_T_X = 6, L_TOP = 8, L_TGT_Y = 9, L_RIGHT = 11 };

/* DS:253c: HUD colour by time of day (day, evening, night, haze, fog) */
static const uint8_t k_tod_color[5] = {0x04, 0x0e, 0x0e, 0x0e, 0x0e};

/* ------------------------------------------------------------------ primitives */

static void hline(int x0, int x1, int y) { rs_hline(&H.rs, x0, x1, y, H.color); }
static void vline(int x, int y0, int y1) { rs_vline(&H.rs, x, y0, y1, H.color); }
static void line(int x0, int y0, int x1, int y1) { rs_line(&H.rs, x0, y0, x1, y1, H.color); }

/* one cached 4x6 glyph (font4x6_build_cache 2b7e:0004 keeps cyr4x6 0x16..0x7f, 4 columns) */
static void glyph4x6(int x, int y, uint8_t c)
{
    const font *f = &g_font_cyr4x6;
    if (!f->bits || c < 0x16 || c > 0x7f) return;
    int gw = font_glyph_w(f, c);
    if (gw > 4) gw = 4;
    uint8_t *px = H.rs.pix;
    for (int row = 0; row < 6 && row < f->height; row++) {
        const uint8_t *src = f->bits + row * f->stride;
        for (int i = 0; i < gw; i++) {
            int bx = f->x[c] + i;
            if (!(src[bx >> 3] & (0x80 >> (bx & 7)))) continue;
            int xx = x + i, yy = y + row;
            if (xx >= 0 && xx < SCREEN_W && yy >= 0 && yy < SCREEN_H) px[yy * SCREEN_W + xx] = (uint8_t)H.color_idx;
        }
    }
}

/* draw_text4x6_aligned 2bc0:0004 (str, x, y) / draw_text4x6 2b7e:03a0 / draw_char4x6 2bc0:046f */
static void text(const char *s, int x, int y)
{
    for (; *s; s++, x += 4) glyph4x6(x, y, (uint8_t)*s);
}

/* maybe_draw_text4x6_centered 2b7e:0188 (str, y): x = (centre - 2*len + 1) & ~3 */
static void text_centered(const char *s, int y)
{
    int x = (H.cx - 2 * (int)strlen(s) + 1) & ~3;
    text(s, x, y);
}

/* utoa_padded 2cc5:02c8 (value, buf, width, pad): at most `width` digits (width -1: no limit),
 * right-aligned with `pad` when shorter */
static void utoa_padded(char *buf, uint16_t v, int width, char pad)
{
    char d[8];
    int n = 0;
    do d[n++] = (char)('0' + v % 10), v /= 10; while (v);
    int len = 0;
    while (n > 0 && (width < 0 || len < width)) buf[len++] = d[--n];
    buf[len] = 0;
    if (width >= 0 && len < width) {
        memmove(buf + (width - len), buf, (size_t)len + 1);
        memset(buf, pad, (size_t)(width - len));
    }
}

static int16_t muldiv(int16_t a, int16_t b, int16_t c) { return (int16_t)((int32_t)a * b / c); } /* 2cc5:01b6 */

/* ------------------------------------------------------------------ angles */

/* atan2_angle 1ec0:5b56 (x1, y1, x2, y2) with the table 3ab9:0003 */
static int atan2_angle(int16_t x1, int16_t y1, int16_t x2, int16_t y2)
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

/* bearing_between 1ec0:7afc (from x,z to x,z; raw s32): 1/8 degree */
static int bearing_between(int32_t fx, int32_t fz, int32_t tx, int32_t tz)
{
    int32_t dx = tx - fx, dz = tz - fz;
    for (;;) {
        bool okx = (dx >> 16) == 0 || (dx >> 16) == -1;
        bool okz = (dz >> 16) == 0 || (dz >> 16) == -1;
        if (okx && okz) break;
        dx >>= 8, dz >>= 8;
    }
    dx >>= 2, dz >>= 2;
    int a = atan2_angle((int16_t)dx, (int16_t)dz, 0, 0) - 0x2d0;
    if (a < 0) a += 0xb40;
    return a;
}

static void bind(const game_t *g);

/* ------------------------------------------------------------------ pieces */

/* hud_draw_number_tape 1068:bbab (x, value, label dx, label width); returns the top/bottom of
 * the scale line (DS:25b9 / 25bb) through *top / *bot */
static int tape_step(int v) { return v >= 200 ? 50 : 10; } /* FUN_1068_bb9e */

static void number_tape(int x, int16_t value, int lab_dx, int width, int *top, int *bot)
{
    int16_t si = value;
    int step = tape_step(si);
    uint16_t rem = (uint16_t)((uint16_t)si % (uint16_t)step);
    int16_t di = (int16_t)((int8_t)((uint8_t)(rem * 5) / step) + H.cy);
    si = (int16_t)(((uint16_t)si / (uint16_t)step) * (uint16_t)step);
    while (di >= H.cy - 0x16) {
        di = (int16_t)(di - 5);
        si = (int16_t)(si + tape_step(si));
    }
    bool major = (uint16_t)si % (uint16_t)(tape_step(si) * 2) == 0;
    *top = di;
    char buf[8];
    while (di <= H.cy + 0x1b) {
        line(x - 0x18, di, x - 0x17 + (major ? 1 : 0), di);
        if (major) {
            utoa_padded(buf, (uint16_t)si, width, ' ');
            text(buf, x - 0x14 + lab_dx, di - 2);
        }
        si = (int16_t)(si - tape_step(si - 1));
        if (si < 0) break;
        major = !major;
        di = (int16_t)(di + 5);
    }
    if (di <= H.cy) di = H.cy;
    if (si >= 5) di = (int16_t)(*top + 0x32);
    *bot = di;
}

/* draw_compass_tape 1068:ba58 (y, x0, width) */
static void compass_tape(int y, int x0, int w, int heading)
{
    int left = x0 + 10, right = x0 + w, centre = x0 + (w >> 1);
    int bx = 360 - ((uint16_t)heading >> 3);
    int rem = bx % 5;
    int si = centre - 2 * rem, di = bx - rem;
    while (si >= left) {
        si -= 10;
        di -= 5;
        if (di < 0) di += 360;
    }
    bool major = di % 10 == 0, first = true;
    char buf[4] = "00";
    static const char nesw[] = "nesw"; /* DS:25a2: cyrillic font = C B Ю З */
    for (; si <= right; si += 10) {
        line(si, y + 6 + (major ? 0 : 1), si, y + 8);
        if (major) {
            if (first) {
                utoa_padded(buf, (uint16_t)(di / 10), 2, '0');
                first = false;
            }
            if (di % 90 == 0) glyph4x6(si - 1, y, (uint8_t)nesw[di / 90]);
            else text(buf, si - 3, y);
            char a = buf[0], b = (char)(buf[1] + 1);
            if (b > '9') b = '0', a++;
            if (a == '3' && b == '6') a = b = '0';
            buf[0] = a, buf[1] = b;
        }
        di += 5;
        if (di >= 360) di -= 360;
        major = !major;
    }
}

/* hud_draw_vsi 1068:b68c: climb (DS:010b, units/s) in m/s / 4, +-25 px */
static void draw_vsi(const game_t *g)
{
    int16_t v = muldiv((int16_t)(fm_climb(&g->fm) >> 8), 3048, 10000);
    v = (int16_t)(v < 0 ? -((-v) >> 2) : v >> 2);
    if (v < -0x19) v = -0x19;
    if (v > 0x19) v = 0x19;
    text("<", 0x10, H.cy - v - 2);
    vline(0xf, H.cy - 0x19, H.cy + 0x19);
    for (int y = H.cy - 0x19; y <= H.cy + 0x19; y += 5) hline(0xc, 0xe, y);
    hline(0xc, 0x10, H.cy);
}

/* hud_draw_throttle 1068:b73b: engine thrust percent (FM +0x1a9) */
static void draw_throttle(const game_t *g)
{
    int16_t t = (int16_t)(fm_thrust(&g->fm) >> 8);
    int y = H.cy - t / 2 + 0x19;
    text(">", 0x12c, y - 2);
    vline(0x131, H.cy - 0x19, H.cy + 0x19);
    for (int yy = H.cy - 0x19; yy <= H.cy + 0x19; yy += 5) hline(0x132, 0x134, yy);
}

/* hud_draw_stick_cursor 1068:ba09: 3x3 box at the stick position (not with a joystick) */
static void draw_stick_cursor(const game_t *g)
{
    if (g->control == CTRL_JOYSTICK) return;
    int x = muldiv(g->stick_x, 6, 5) / 3 + H.cx - 1;
    int y = g->stick_y / 3 + H.cy - 1;
    rs_rect_outline(&H.rs, x, y, 3, 3, H.color);
}

/* hud_message_draw 1068:b871 */
static void draw_message(const game_t *g)
{
    if (!H.msg[0]) return;
    if (g->clock >= H.msg_until) H.msg[0] = 0;
    text(H.msg, H.msg_x, L[L_TOP] + 0x14);
}

/* gunsight_draw 1068:b97f: bitmap_blit_masked of the 48x38 hole sprites (newest first) */
static void blit_hole(int srcx, int x, int y)
{
    if (!H.bullet.px || !H.bullet_mask) return;
    for (int j = 0; j < 0x26 && j < H.bullet.h; j++)
        for (int i = 0; i < 0x30; i++) {
            int sx = srcx + i;
            if (sx >= H.bullet.w || !(H.bullet_mask[j * 12 + (sx >> 3)] & (0x80 >> (sx & 7)))) continue;
            int xx = x + i, yy = y + j;
            if (xx >= 0 && xx < SCREEN_W && yy >= 0 && yy < SCREEN_H)
                H.rs.pix[yy * SCREEN_W + xx] = H.bullet.px[j * H.bullet.w + sx];
        }
}

static void draw_holes(void)
{
    for (int i = H.nholes - 1; i >= 0; i--) {
        blit_hole(0, H.hole1[i][0], H.hole1[i][1]);
        if (H.hole2[i][0]) blit_hole(0x30, H.hole2[i][0], H.hole2[i][1]);
    }
}

void hud_windscreen_hit(void) /* FUN_1068_b8de (layout DS:2524 words 8..11) */
{
    if (H.nholes >= 2) return;
    const int16_t *c = k_layout_cp;
    int rx = c[11] - c[10] - 0x58, ry = c[9] - c[8] - 0x3a;
    int i = H.nholes++;
    H.hole1[i][0] = (int16_t)(((int)rng_random((unsigned)rx) + c[10] + 0x14) & ~0xf);
    H.hole1[i][1] = (int16_t)((int)rng_random((unsigned)ry) + c[8] + 10);
    if (rng_bits(1)) {
        H.hole2[i][0] = (int16_t)(((int)rng_random((unsigned)rx) + c[10] + 0x14) & ~0xf);
        H.hole2[i][1] = (int16_t)((int)rng_random((unsigned)ry) + c[8] + 10);
    } else {
        H.hole2[i][0] = 0;
    }
}

/* update_look_marker 1ec0:b2f0: where the aircraft's nose (0, 0, 30000) projects with the camera
 * turned by the look angles. The original runs it through camera_build_matrix 6e18 and
 * world_to_screen 591f; this is the same projection in floating point (approximate). */
static void update_look_marker(const game_t *g)
{
    if (g->look_yaw == 0 && g->look_pitch == 0) {
        H.look_sx = H.cx;
        H.look_sy = H.cy;
        return;
    }
    double ya = g->look_yaw * 3.14159265358979 / 1440.0, pa = g->look_pitch * 3.14159265358979 / 1440.0;
    /* nose direction in camera space: yaw then pitch of the camera, nose = world +z */
    double x = -sin(ya), z0 = cos(ya);
    double y = -z0 * sin(pa), z = z0 * cos(pa);
    if (z <= 0) {
        H.look_sx = H.look_sy = 10000;
        return;
    }
    double f = (double)(1 << g->zoom);
    H.look_sx = (int16_t)(H.cx - x * f / z);
    H.look_sy = (int16_t)(H.cy - y * 20.0 / 23.0 * f / z);
}

/* draw_target_bracket 1068:2f7f (x, y, a, b, colour): octagon with half-sides a (flat edges at
 * distance b), the diagonals from (a+1, b-1) to (b-1, a+1) */
static void target_bracket(int x, int y, int a, int b, uint16_t cw)
{
    int si = a + 1, di = b - 1;
    rs_line(&H.rs, x + a, y - b, x - a, y - b, cw);
    rs_line(&H.rs, x - si, y - di, x - di, y - si, cw);
    rs_line(&H.rs, x - b, y - a, x - b, y + a, cw);
    rs_line(&H.rs, x - di, y + si, x - si, y + di, cw);
    rs_line(&H.rs, x - a, y + b, x + a, y + b, cw);
    rs_line(&H.rs, x + si, y + di, x + di, y + si, cw);
    rs_line(&H.rs, x + b, y + a, x + b, y - a, cw);
    rs_line(&H.rs, x + di, y - si, x + si, y - di, cw);
}

void hud_target_designator(int x, int y, int hit, bool lock) /* 1068:30a7 (drawing part) */
{
    if (g_game.ejected) return;
    bind(&g_game);
    int16_t p = (int16_t)((int16_t)(hit * 0x19) >> 6);
    if (p > 100) p = 100;
    if (lock) {
        int r = (0x67 - p) / 6;
        target_bracket(x, y, (r >> 1) + 3, r + 10, H.color);
    }
    target_bracket(x, y, 3, 9, H.color);
}

/* ------------------------------------------------------------------ API */

void hud_message_clear(void) { H.msg[0] = 0; }

void hud_message(const char *text_, int seconds) /* hud_message_set 1068:b7ff */
{
    snprintf(H.msg, sizeof H.msg, "%s", text_);
    H.msg_x = (int16_t)(0xa0 - 2 * (int)strlen(H.msg));
    H.msg_until = g_game.clock + ((uint32_t)(seconds & 0xff) << 8);
}

uint16_t hud_color_word(void) { return H.color; }
void hud_look_reset(void) { H.look_dirty = true; }
void hud_set_damage(uint8_t level) { H.damage = level; }
void hud_set_color(int idx) { H.color_idx = (int16_t)idx; H.color = (uint16_t)(0xff00 | (idx & 0xff)); }
void hud_look_pos(int *x, int *y) { *x = H.look_sx; *y = H.look_sy; }

void hud_color_next(void)
{
    if (++H.color_idx >= 0x10) H.color_idx = 0;
    H.color = (uint16_t)(H.color_idx | 0xff00);
}

void hud_color_prev(void)
{
    if (--H.color_idx < 0) H.color_idx = 0xf;
    H.color = (uint16_t)(H.color_idx | 0xff00);
}

static void gunsight_load(void) /* 1068:b8a7 */
{
    if (!H.bullet_mask) {
        size_t n = 0;
        uint8_t *m = ea_load("bulletm.msk", &n);
        if (m && n >= 12 * 0x26) H.bullet_mask = m;
        else free(m);
    }
    if (!H.bullet.px && pic_load("bullet.pic", &H.bullet) != 0) H.bullet.px = NULL;
}

void hud_free(void) /* 1068:b11b -> gunsight_free b8c5 */
{
    free(H.bullet_mask);
    H.bullet_mask = NULL;
    if (H.bullet.px) pic_free(&H.bullet);
    H.bullet.px = NULL;
}

void hud_init(game_t *g) /* 1068:b0c0, MCGA branch */
{
    H.color_idx = k_tod_color[(unsigned)g->tod % 5];
    H.color = (uint16_t)(H.color_idx | 0xff00);
    H.color_bg = -1;
    H.damage = 0;
    H.nholes = 0;
    H.look_dirty = true; /* game_main 1068:035d */
    H.last_view = g->view_mode;
    hud_message_clear();
    gunsight_load();
}

static void bind(const game_t *g)
{
    if (!H.rs_ok) {
        rs_init(&H.rs, g->fb->pixels, SCREEN_W, SCREEN_W, SCREEN_H);
        H.rs_ok = true;
    }
    H.rs.pix = g->fb->pixels;
    rs_set_clip(&H.rs, g->viewport[0], g->viewport[1], g->viewport[2], g->viewport[3]);
    H.cx = H.rs.view_cx;
    H.cy = H.rs.view_cy;
}

void hud_draw(game_t *g) /* 1068:b1ae */
{
    bind(g);
    if (g->view_mode != H.last_view) H.look_dirty = true, H.last_view = g->view_mode;

    L = g->draw_cockpit ? k_layout_cp : k_layout_out;
    if (g->cockpit_hud) draw_holes();
    if (H.damage > 1 || g->ejected) return;
    bool show = g->cockpit_hud || g_career.b9; /* DS:d95b || DS:010f */
    if (show) {
        draw_message(g);
        draw_stick_cursor(g);
    }
    if (!show) return;

    /* look marker: flight-path "-v-" and the boresight cross below it (zoom dependent) */
    int off = (g->zoom >= 7 && g->zoom - 7 < 16 ? (1 << (g->zoom - 7)) : 0) * 10 + 4;
    if (H.look_dirty) {
        update_look_marker(g);
        H.look_dirty = false;
    }
    int sx = H.look_sx, sy = H.look_sy;
    hline(sx - 8, sx - 4, sy);
    hline(sx + 4, sx + 8, sy);
    line(sx - 4, sy, sx, sy + 4);
    line(sx + 4, sy, sx, sy + 4);
    hline(sx - 6, sx - 3, sy + off);
    hline(sx + 3, sx + 6, sy + off);
    vline(sx, sy + off - 5, sy + off - 3);
    vline(sx, sy + off + 5, sy + off + 3);

    /* "G:%d.%d" from the G record (FM +0x23e, 24.8, 0 = 1 G) */
    char buf[48];
    int32_t l = (int32_t)((uint32_t)fm_gload(&g->fm) * 100u + 0x6400u);
    int32_t q = l / 100;
    int16_t lo = (int16_t)(l >> 8);
    lo = (int16_t)(lo > 0 ? lo : -lo);
    snprintf(buf, sizeof buf, "G:%d.%d", (int16_t)(q >> 8), lo % 100);
    text(buf, L[L_X] + 0x30, L[L_Y]);

    /* altitude ladder (FUN_1068_d854: object +0xb capped at 30000, + desc +0x35, in metres) */
    uint16_t y16 = (uint16_t)(fm_y(&g->fm) >> 8);
    int16_t alt = (int16_t)(y16 >= 30000 ? 30000 : y16);
    alt = (int16_t)(alt + exe_s16(exe_dsa(g->player ? g->player->desc : 0x9ea0) + 0x35));
    if (alt < 0) alt = 0;
    alt = (int16_t)((int32_t)alt * 3048 / 10000);
    int lx = L[L_X] + 0x30, top, bot;
    number_tape(lx, alt, 0, -1, &top, &bot);
    hline(lx - 0x1b, lx - 0x19, H.cy);
    vline(L[L_X] + 0x18, top, bot);

    /* speed ladder (player brain +0x1b, km/h) */
    int16_t v = (int16_t)(g->fm.brain_speed >> 8);
    v = v < 0 ? 0 : muldiv(v, 3600, 3281);
    int rx = L[L_RIGHT] + 1;
    number_tape(rx, v, -0x14, 4, &top, &bot);
    hline(rx - 0x15, rx - 0x13, H.cy);
    vline(rx - 0x16, top, bot);

    draw_vsi(g);
    draw_throttle(g);
    compass_tape(L[L_TOP] + 6, 0x79, 0x50, fm_heading(&g->fm));

    /* waypoint direction above the compass */
    const char *arrow = "<|>";
    if (g_mis.cur_waypoint >= 0 && g_mis.cur_waypoint < MIS_WAYPOINTS) {
        const int32_t *wp = g_mis.wp[g_mis.cur_waypoint];
        int d = fx_angle_norm(bearing_between(fm_x(&g->fm), fm_z(&g->fm), wp[0], wp[2]) - fm_heading(&g->fm));
        d = (d >= 0x5a0 ? 0xb40 - d : -d) >> 3;
        arrow = d < -3 ? "<|" : d > 3 ? " |>" : "<|>";
    }
    text(arrow, 0x9c, L[L_TOP]);
    hline(0x74, 0xcd, L[L_TOP] + 0xf);
    vline(0x73, L[L_TOP] + 0xa, L[L_TOP] + 0xf);
    vline(0xce, L[L_TOP] + 0xa, L[L_TOP] + 0xf);

    /* locked target: class name (class +4) and "<< OBJECTIVE >>" (object flag 0x400) */
    if (g->target) {
        const mis_obj *o = mission_obj(g->target);
        if (o && o->cls) {
            char name[32];
            uint32_t a = exe_dsa(exe_u16(exe_dsa(o->cls) + 4));
            int i = 0;
            for (; i < 31 && exe_u8(a + (uint32_t)i); i++) name[i] = (char)exe_u8(a + (uint32_t)i);
            name[i] = 0;
            text_centered(name, L[L_TGT_Y] - 5);
        }
        if (o && o->objective) text_centered("<< OBJECTIVE >>", L[L_TGT_Y] - 0x11);
    }

    /* weapon line "%s:%d" (maybe_lookup_table_1efc 2ea2:037a: def -> name, 0 = "* DAMAGED *") */
    const char *wname = "* DAMAGED *";
    if (g_stores.cur_def) {
        wname = "";
        for (uint16_t p = 0x1efc; exe_u16(exe_dsa(p)); p += 4)
            if (exe_u16(exe_dsa(p)) == g_stores.cur_def) {
                static char nb[24];
                uint32_t a = exe_dsa(exe_u16(exe_dsa(p) + 2));
                int i = 0;
                for (; i < 23 && exe_u8(a + (uint32_t)i); i++) nb[i] = (char)exe_u8(a + (uint32_t)i);
                nb[i] = 0;
                wname = nb;
                break;
            }
    }
    int st = g_stores.station;
    int rounds = st >= 0 && st < MIS_STATIONS ? (int16_t)g_stores.rounds[st] : 0;
    snprintf(buf, sizeof buf, "%s:%d", wname, rounds);
    text(buf, L[L_WPN_X], L[L_WPN_Y] - 5);

    /* zoom "X%d" = 1 << (zoom - 6) */
    buf[0] = 'X';
    utoa_padded(buf + 1, (uint16_t)(g->zoom >= 6 && g->zoom - 6 < 16 ? 1 << (g->zoom - 6) : 0), -1, ' ');
    text(buf, L[L_X], L[L_Y]);
    if (g->time_accel) text("T", L[L_T_X], L[L_Y]);
    if (fm_status(&g->fm) == FM_STALLED) text_centered("STALL", L[L_TOP] + 0x14);
}
