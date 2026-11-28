/* Cockpit (instrument panel): port of seg 1068 c06a..d884 and the needle gauges 17a2..2150, MCGA
 * path (video class 4, DS:dcf3 bit 1 clear = no hardware page flip). See cockpit.h for the page
 * model. DS addresses are true DGROUP offsets (Ghidra's _41db_ labels are 0x40 lower). */
#include "cockpit.h"
#include "modern.h"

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
#include "weapons.h"

uint8_t g_damage[0x1e];
uint8_t g_threat_illum[4];
int16_t g_threat_lock[4], g_threat_missile[4];
int16_t g_live_projectiles;

/* ------------------------------------------------------------------ pages and primitives */

static uint8_t s_front[SCREEN_W * SCREEN_H]; /* page 0: what the player sees */
static uint8_t *s_back;                       /* page 1: g->fb->pixels */
static raster s_r[2];                         /* rasterisers on page 0 / page 1 */
static int s_page;                            /* DS:d993 draw page */
static int s_saved_page;                      /* DS:b8d2 (cockpit_set_page_a) */
static uint8_t s_2f9a = 1;                    /* DS:2f9a: cockpit draws on page 0 */
static int16_t s_clip[4];                     /* clip x, y, w, h */
static game_t *s_g;

static uint8_t *page_px(int p) { return p ? s_back : s_front; }
static raster *R(void) { return &s_r[s_page]; }

static void set_clip(int x, int y, int w, int h) /* gfx_set_clip 1ec0:140f */
{
    s_clip[0] = (int16_t)x, s_clip[1] = (int16_t)y, s_clip[2] = (int16_t)w, s_clip[3] = (int16_t)h;
    rs_set_clip(&s_r[0], x, y, w, h);
    rs_set_clip(&s_r[1], x, y, w, h);
}
static void reset_clip(void) { set_clip(0, 0, SCREEN_W, SCREEN_H); } /* 1ec0:0590 */
static void set_page(int p) { s_page = p; }                           /* 1ec0:04dc */

static void cockpit_set_page_a(void) /* d603 */
{
    if (s_2f9a) {
        s_saved_page = s_page;
        set_page(0);
    }
}
static void cockpit_set_page_b(void) /* d620 */
{
    if (s_2f9a) set_page(s_saved_page);
}

static void fill(int x, int y, int w, int h, uint8_t c) { rs_fill_rect(R(), x, y, w, h, RS_CW(c, 0xff)); }
static void line(int x0, int y0, int x1, int y1, uint8_t c) { rs_line(R(), x0, y0, x1, y1, RS_CW(c, 0xff)); }

/* an off-screen bitmap (alloc_picture_or_die 2ea2:0872): w x h bytes, stride w */
typedef struct {
    int w, h;
    uint8_t *px;
} bmp;

static void bmp_alloc(bmp *b, int w, int h)
{
    b->w = w, b->h = h;
    b->px = calloc((size_t)w * (size_t)h, 1);
}
static void bmp_free(bmp *b)
{
    free(b->px);
    b->px = NULL;
}

/* bitmap_blit 1ec0:c0f5 (opaque, unclipped; guarded to the buffers) */
static void blit(const uint8_t *src, int sstride, int sw, int sh, int sx, int sy, uint8_t *dst, int dstride, int dw,
                 int dh, int dx, int dy, int w, int h)
{
    for (int j = 0; j < h; j++) {
        int ys = sy + j, yd = dy + j;
        if (ys < 0 || ys >= sh || yd < 0 || yd >= dh) continue;
        for (int i = 0; i < w; i++) {
            int xs = sx + i, xd = dx + i;
            if (xs < 0 || xs >= sw || xd < 0 || xd >= dw) continue;
            dst[yd * dstride + xd] = src[ys * sstride + xs];
        }
    }
}
static void screen_to_bmp(int p, int x, int y, bmp *b, int bx, int by, int w, int h)
{
    blit(page_px(p), SCREEN_W, SCREEN_W, SCREEN_H, x, y, b->px, b->w, b->w, b->h, bx, by, w, h);
}
static void bmp_to_screen(const bmp *b, int bx, int by, int p, int x, int y, int w, int h)
{
    blit(b->px, b->w, b->w, b->h, bx, by, page_px(p), SCREEN_W, SCREEN_W, SCREEN_H, x, y, w, h);
}

/* bitmap_blit_masked 1ec0:c2ed (MCGA): dst = mask ? src : dst, the mask indexed like the source */
static void blit_masked(const bmp *src, int p, int x, int y, int w, int h, const uint8_t *mask)
{
    uint8_t *d = page_px(p);
    for (int j = 0; j < h && j < src->h; j++)
        for (int i = 0; i < w && i < src->w; i++) {
            int xd = x + i, yd = y + j;
            if (xd < 0 || xd >= SCREEN_W || yd < 0 || yd >= SCREEN_H) continue;
            if (mask && mask[j * src->w + i]) d[yd * SCREEN_W + xd] = src->px[j * src->w + i];
        }
}

static picture s_misc; /* misc2.pic (DS:2f90) */

/* blit_rect 2c67:0004 (MCGA): clipped to the clip rectangle, colour 0 transparent */
static void blit_rect(const picture *src, int sx, int sy, int dx, int dy, int w, int h)
{
    if (!src->px) return;
    uint8_t *d = page_px(s_page);
    int x0 = s_clip[0], y0 = s_clip[1], x1 = s_clip[0] + s_clip[2] - 1, y1 = s_clip[1] + s_clip[3] - 1;
    for (int j = 0; j < h; j++) {
        int ys = sy + j, yd = dy + j;
        if (yd < y0 || yd > y1 || ys < 0 || ys >= src->h) continue;
        for (int i = 0; i < w; i++) {
            int xs = sx + i, xd = dx + i;
            if (xd < x0 || xd > x1 || xs < 0 || xs >= src->w) continue;
            uint8_t c = src->px[ys * src->w + xs];
            if (c) d[yd * SCREEN_W + xd] = c;
        }
    }
}

/* gfx_present 1ec0:0466 / vga_present 1242: copy the clip rectangle of the back page to the screen */
static void present_clip(void)
{
    for (int y = s_clip[1]; y < s_clip[1] + s_clip[3]; y++)
        if (y >= 0 && y < SCREEN_H)
            for (int x = s_clip[0]; x < s_clip[0] + s_clip[2]; x++)
                if (x >= 0 && x < SCREEN_W) s_front[y * SCREEN_W + x] = s_back[y * SCREEN_W + x];
}

/* ---- 4x6 text (draw_text4x6_aligned 2bc0:0004, draw_char4x6 046f, draw_text4x6 2b7e:03a0) ---- */
static uint8_t s_text_fg, s_text_bg; /* DS:0210 / 0211 */
static bool s_text_bg_on;            /* DS:dcfc */

static void char4x6(int x, int y, uint8_t c)
{
    if (s_text_bg_on) fill(x, y, 4, 6, s_text_bg);
    if (c < 0x16 || c > 0x7f || !g_font_cyr4x6.bits) return; /* font4x6_build_cache keeps 0x16..0x7f */
    const font *f = &g_font_cyr4x6;
    int gw = font_glyph_w(f, c), gx = f->x[c];
    uint8_t *d = page_px(s_page);
    for (int row = 0; row < 6 && row < f->height; row++)
        for (int i = 0; i < 4 && i < gw; i++) {
            int bx = gx + i;
            if (!(f->bits[row * f->stride + (bx >> 3)] & (0x80 >> (bx & 7)))) continue;
            int xx = x + i, yy = y + row;
            if (xx >= 0 && xx < SCREEN_W && yy >= 0 && yy < SCREEN_H) d[yy * SCREEN_W + xx] = s_text_fg;
        }
}
static void text4x6(int x, int y, const char *s)
{
    for (; *s; s++, x += 4) char4x6(x, y, (uint8_t)*s);
}

/* utoa_padded 2cc5:02c8 (value, buf, width, pad): right-justified, at most width digits */
static void utoa_padded(unsigned v, char *buf, int width, char pad)
{
    char t[8];
    int n = 0;
    v &= 0xffff;
    if (!v) t[n++] = '0';
    else {
        bool any = false;
        for (unsigned d = 10000; d; d /= 10) {
            unsigned q = v / d;
            if (q || any) {
                t[n++] = (char)('0' + q);
                any = true;
                v %= d;
            }
        }
    }
    if (n > width) n = width;
    int k = 0;
    for (; k < width - n; k++) buf[k] = pad;
    memcpy(buf + k, t, (size_t)n);
    buf[width] = 0;
}

static int16_t muldiv(int a, int b, int c) /* 2cc5:01b6: a * b / c (imul, idiv) */
{
    int32_t p = (int32_t)(int16_t)a * (int16_t)b;
    if (!(int16_t)c) return (int16_t)p;
    int32_t q = p / (int16_t)c;
    if (q > 32767 || q < -32768) return (int16_t)p; /* INT 0 handler: AX unchanged */
    return (int16_t)q;
}

/* ------------------------------------------------------------------ clock */
static int32_t clock_now(void) { return (int32_t)s_g->clock; } /* DS:e67f */

static int step_of(int period) /* period >> DS:e609 (cockpit speed), at least 1 */
{
    int s = (int16_t)period >> (g_career.cockpit_speed & 0x1f);
    return s ? s : 1;
}

/* ------------------------------------------------------------------ frame pieces (DS:2d7a) */
typedef struct {
    int16_t x, y, w, h;
    uint8_t *mask; /* +8 */
    bmp save;      /* +0xa */
    uint8_t flags; /* +0x14: 1 masked, 2 re-captured every frame, 4 EGA-only */
    const char *name;
} piece;

static piece s_piece[16];

static void pieces_init(void) /* the table DS:2d7a as the EXE has it */
{
    for (int i = 0; i < 16; i++) {
        uint32_t a = exe_dsa((uint16_t)(0x2d7a + i * 0x17));
        piece *p = &s_piece[i];
        p->x = exe_s16(a), p->y = exe_s16(a + 2), p->w = exe_s16(a + 4), p->h = exe_s16(a + 6);
        p->flags = exe_u8(a + 0x14);
        p->name = NULL;
        uint16_t np = exe_u16(a + 0x15);
        if (np) p->name = (const char *)&g_exe.img[exe_dsa(np)];
    }
}

/* load_pic_file 1068:c06a for a mask: read and expand each bit to a byte (0x00 / 0xff) */
static uint8_t *load_mask(const char *name, int w, int h)
{
    size_t n = 0;
    uint8_t *raw = ea_load(name, &n);
    uint8_t *m = calloc((size_t)w * (size_t)h, 1);
    int stride = (w + 7) / 8;
    if (!raw) {
        fprintf(stderr, "cockpit: cannot load %s\n", name);
        return m;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t o = (size_t)y * (size_t)stride + (size_t)(x >> 3);
            if (o < n && (raw[o] & (0x80 >> (x & 7)))) m[y * w + x] = 0xff;
        }
    free(raw);
    return m;
}

static void cockpit_blit_frame(void) /* d748: re-capture the flag-2 pieces from the screen */
{
    reset_clip();
    cockpit_set_page_a();
    for (int i = 15; i >= 0; i--)
        if (s_piece[i].flags & 2) screen_to_bmp(s_page, s_piece[i].x, s_piece[i].y, &s_piece[i].save, 0, 0, s_piece[i].w, s_piece[i].h);
    cockpit_set_page_b();
}

static void cockpit_blit_overlay(void) /* d790 (DS:2ef4|2ef6 = 0: no EGA latch path) */
{
    reset_clip();
    for (int i = 15; i >= 0; i--) {
        piece *p = &s_piece[i];
        for (int j = 0; j < p->h && j < p->save.h; j++) /* modern display: these pixels are 2D */
            for (int k = 0; k < p->w && k < p->save.w; k++)
                if (!(p->flags & 1) || (p->mask && p->mask[j * p->save.w + k])) modern_cover(p->x + k, p->y + j);
        if (p->flags & 1) blit_masked(&p->save, s_page, p->x, p->y, p->w, p->h, p->mask);
        else bmp_to_screen(&p->save, 0, 0, s_page, p->x, p->y, p->w, p->h);
    }
}

/* ------------------------------------------------------------------ displays (c2f6 / c3e3) */
enum { DISP_RWR = 0, DISP_HZ = 1, DISP_CMP = 2 };
typedef struct {
    uint8_t type;      /* +0: 0 RWR scope, 1 attitude ball, 2 compass */
    uint8_t flags;     /* +1: 1 drawn this period, 2 broken */
    int16_t x, y, w, h;/* +2 */
    int16_t cx, cy;    /* +0xa (p3) */
    int32_t next;      /* +0xe */
    int16_t period;    /* +0x12 */
    bmp save;          /* +0x14 */
    uint8_t *mask;     /* +0x1e */
    int16_t bx, by;    /* +0x20 (p1): where the broken-glass picture goes */
} display;

static display s_rwr, s_hz, s_cmp; /* DS:2f6c, 2f38, 2f08 */

static void display_init(display *d, uint16_t ds, int x, int y, int w, int h, int cx, int cy, int bx, int by,
                         const char *mask) /* c2f6 */
{
    d->type = exe_u8(exe_dsa(ds));
    d->period = exe_s16(exe_dsa((uint16_t)(ds + 0x12)));
    d->x = (int16_t)x, d->y = (int16_t)y, d->w = (int16_t)w, d->h = (int16_t)h;
    d->cx = (int16_t)cx, d->cy = (int16_t)cy;
    d->flags = 0;
    d->bx = (int16_t)bx, d->by = (int16_t)by;
    bmp_alloc(&d->save, w, h);
    screen_to_bmp(1, x, y, &d->save, 0, 0, w, h);
    d->mask = load_mask(mask, w, h);
    d->next = clock_now();
}

static void display_mask(display *d) { blit_masked(&d->save, s_page, d->x, d->y, d->w, d->h, d->mask); } /* c3b4 */

static void rwr_scope(display *d); /* maybe_draw_terrain 1068:bf2b */
static void compass_tape(int y, int x0, int w); /* draw_compass_tape 1068:ba58 */

/* the attitude ball: render_view(world DS:00f2, view 0xb8d6) with DS:076e = 1 (analytic horizon),
 * DS:e06b = 0x1e0, camera angles = the player's; the world has no objects, so only draw_horizon */
static void hz_render(display *d)
{
    rs_horizon h = {0};
    h.col_a = 9; /* DS:00f3 = world+1 (sky), set by cockpit_load */
    h.col_b = 6; /* DS:00f2 = world+0 (ground) */
    h.pitch = s_g->player->pitch;
    h.roll = s_g->player->roll;
    h.analytic = true;
    h.hfov = 0x1e0;
    h.viewport_h = d->h;
    h.aspect_x = 56987; /* DS:0690 */
    h.aspect_y = 75366; /* DS:0694 */
    rs_draw_horizon(R(), &h);
}

static void draw_cockpit_display(display *d) /* c3e3 */
{
    int32_t now = clock_now();
    if (d->next > now) return; /* (bit 0 + page flip: copy to the other page; not on MCGA) */
    d->flags |= 1;
    set_clip(d->x, d->y, d->w, d->h);
    if (d->flags & 2) { /* broken */
        cockpit_set_page_a();
        d->next = 0x7fffffff;
        if (d->type == DISP_HZ) {
            int half = d->h / 2;
            fill(s_clip[0], s_clip[1], s_r[0].view_w, half, 9);
            fill(s_clip[0], s_clip[1] + half, s_r[0].view_w, half + 1, 6);
        } else if (d->type == DISP_RWR) {
            fill(s_clip[0], s_clip[1], s_r[0].view_w, s_r[0].view_h, 0);
        }
        display_mask(d);
        if (d->h > 0x14) blit_rect(&s_misc, 0x10, 0, d->bx, d->by, 0x30, 0x2b);
        else blit_rect(&s_misc, 0x40, 0x20, d->bx, d->by, 0x20, 0x15);
        cockpit_set_page_b();
        return;
    }
    /* (rows y..y+h-1 marked dirty) */
    if (d->type == DISP_HZ) {
        hz_render(d);
    } else if (d->type == DISP_RWR) {
        rwr_scope(d);
        if (g_live_projectiles > 0) d->next = now;
    } else if (d->type == DISP_CMP) {
        uint8_t fg = s_text_fg, bg = s_text_bg;
        s_text_fg = 0x0f, s_text_bg = 0xff; /* DS:0210 = 0xff0f; HUD colour DS:e6dd = 0xff0f meanwhile */
        s_text_bg_on = false;
        bmp m = {s_misc.w, s_misc.h, s_misc.px};
        bmp_to_screen(&m, 0, 0, s_page, s_cmp.x, s_cmp.y, s_cmp.w, s_cmp.h);
        compass_tape(s_cmp.y + 4, s_cmp.x + 4, s_cmp.w - 0xc);
        (void)fg, (void)bg;
    }
    display_mask(d);
    present_clip();
    int step = step_of(d->period);
    if (d->next > now) return;
    do d->next += step;
    while (d->next <= now);
}

/* ------------------------------------------------------------------ compass tape (ba58) */
static void compass_tape(int y, int x0, int w)
{
    int left = x0 + 10, centre = x0 + (w >> 1), right = x0 + w;
    unsigned h = ((uint16_t)s_g->player->yaw) >> 3;
    unsigned a = (uint16_t)(0x168 - h);
    int r = (int)((a & 0xffff) % 5);                 /* div cl: AL = a / 5, AH = a % 5 */
    int deg = (int)(int16_t)(a - (unsigned)r);
    int si = centre - 2 * r;
    while (si >= left) {
        si -= 10;
        deg -= 5;
        if (deg < 0) deg += 0x168;
    }
    bool major = (deg % 10) == 0; /* (unsigned div bl of a word: deg is 0..359) */
    bool fresh = true;
    char buf[4] = "00";
    while (si <= right) {
        line(si, y + 6 + (major ? 0 : 1), si, y + 8, 0x0f);
        if (major) {
            if (fresh) {
                utoa_padded((unsigned)deg / 10, buf, 2, '0');
                fresh = false;
            }
            if (deg % 90 == 0) char4x6(si - 1, y, (uint8_t)"nesw"[deg / 90]);
            else text4x6(si - 3, y, buf);
            if (++buf[1] > '9') buf[1] = '0', buf[0]++;
            if (buf[0] == '3' && buf[1] == '6') buf[0] = buf[1] = '0';
        }
        deg += 5;
        if (deg >= 0x168) deg -= 0x168;
        major = !major;
        si += 10;
    }
}

/* ------------------------------------------------------------------ RWR scope (bf2b) */
typedef struct {
    robj *obj;       /* +0 */
    uint16_t brain;  /* +2: projectile record (37f0) or garbage */
    uint8_t colour;  /* +4 (bit 7: by altitude) */
    uint8_t kind;    /* +5 */
    int16_t x, y;    /* +6 / +8 */
} contact;

static contact s_contact[20]; /* DS:e231 */
static uint16_t s_scan4, s_scan1; /* DS:b45e / b460 */
static int16_t s_cell_lo_x, s_cell_hi_x, s_cell_lo_z, s_cell_hi_z; /* DS:0e2a..0e30 */
static int16_t s_sweep_x, s_sweep_z; /* DS:e341 / e343 */
static int32_t s_rng;                /* DS:e329 */
static int16_t s_ccx, s_ccy;         /* DS:e303 / e305 */
/* contact colours DS:0e32..0e36 (MCGA defaults: above, ground low, ground, locked, air) */
static const uint8_t k_rwr_col[5] = {11, 3, 6, 14, 12};

static bool on_scope(const robj *o)
{
    for (int i = 0; i < 20; i++)
        if (s_contact[i].obj == o) return true;
    return false;
}

/* mission id of each renderer object (for its class record) (world_create_object 1068:4234 gives class objects the
 * flags class+2 | 0x801 on top of the descriptor's; the RWR wants 0x2000 = shows on the scope) */
static uint16_t *s_cls;
static int s_ncls;
static rworld *s_cls_world;

static uint16_t cls_of(const robj *o)
{
    rworld *w = &s_g->world;
    if (s_cls_world != w || s_ncls != w->npool) {
        free(s_cls);
        s_ncls = w->npool;
        s_cls_world = w;
        s_cls = calloc((size_t)(s_ncls ? s_ncls : 1), sizeof *s_cls);
        for (int i = 1; i < s_g->nobjmap; i++) {
            robj *r = s_g->objmap[i];
            const mis_obj *m = mission_obj((uint16_t)i);
            if (r && m && r >= w->pool && r < w->pool + w->npool) s_cls[r - w->pool] = (uint16_t)i;
        }
    }
    long k = o - w->pool;
    /* the mission id; the class is read live (a destroyed object gets the wreck class 0x1d74) */
    const mis_obj *m = k >= 0 && k < s_ncls && s_cls[k] ? mission_obj(s_cls[k]) : NULL;
    return m ? m->cls : 0;
}

static uint16_t obj_flags(const robj *o)
{
    uint16_t c = cls_of(o), f = o->flags;
    if (c) f |= (uint16_t)(exe_u16(exe_dsa((uint16_t)(c + 2))) | 0x800);
    return f;
}

static bool project(const robj *o, int *px, int *py) /* bc9d */
{
    const robj *p = s_g->player;
    int x = (int16_t)((o->x - p->x) >> 8), z = (int16_t)((o->z - p->z) >> 8);
    int ang = (int)(uint16_t)fx_angle_norm(-p->yaw);
    rs_rotate2d(ang, 0, 0, &x, &z);
    int sh = s_g->rwr_range & 0x1f;
    *px = (int16_t)((int16_t)x >> sh) + s_ccx;
    *py = (int16_t)(-((int16_t)z >> sh)) + s_ccy;
    *px = (int16_t)*px, *py = (int16_t)*py;
    return *px >= s_clip[0] && *px <= s_clip[0] + s_clip[2] - 1 && *py >= s_clip[1] && *py <= s_clip[1] + s_clip[3] - 1;
}

static void contact_add(robj *o) /* bdb1 */
{
    int i = 19;
    while (i >= 0 && s_contact[i].obj) i--;
    if (i < 0) return;
    contact *c = &s_contact[i];
    c->obj = o;
    c->brain = 0;
    uint16_t fl = obj_flags(o);
    if (!(fl & 0x800)) {
        /* 37f0: the projectile record of o (with none AX is still o's flags: a nonzero
         * garbage record; the port keeps the projectile's own lock state instead) */
        c->brain = fl ? fl : 1;
        c->colour = k_rwr_col[4];
    } else {
        uint16_t cls = cls_of(o);
        c->kind = exe_u8(exe_dsa((uint16_t)(cls + 0x12)));
        c->colour = (int8_t)c->kind <= 1 ? (uint8_t)(k_rwr_col[1] | 0x80) : k_rwr_col[2];
    }
}

static void rwr_scan(robj *list) /* bd08 */
{
    const robj *p = s_g->player;
    for (robj *o = list; o; o = o->next) {
        if ((obj_flags(o) & 0x6001) != 0x2001 || on_scope(o)) continue;
        int32_t d = abs(o->z - p->z) + abs(o->x - p->x); /* dist_xz 1068:97ac */
        if (d > s_rng) continue;
        if (o->flags & OBJ_GROUP) { /* groups: their children (bd67) */
            rwr_scan(o->child);
            continue;
        }
        int x, y;
        if (project(o, &x, &y)) contact_add(o);
    }
}

static int cell_of(int32_t v, int n) /* (v >> 24) clamped */
{
    int c = (int)(v >> 24);
    if (c < 0) c = 0;
    if (c >= n) c = n - 1;
    return c;
}

static void rwr_update(void) /* 3f10 */
{
    rworld *w = &s_g->world;
    const robj *p = s_g->player;
    int here = cell_of(p->z, w->gh) * w->gw + cell_of(p->x, w->gw); /* world_cell_at 1ec0:58a6 */
    uint16_t sec = s_g->clock_sec;
    if (s_scan4 <= sec) {
        s_scan4 = (uint16_t)(sec + 4);
        rwr_scan(w->global);
        rwr_scan(w->cell[here]);
    }
    if (s_scan1 <= sec) {
        s_scan1 = (uint16_t)(sec + 1);
        int cell = w->gw * s_sweep_z + s_sweep_x;
        if (cell != here && cell >= 0 && cell < RW_GRID_MAX * RW_GRID_MAX) rwr_scan(w->cell[cell]);
        if (++s_sweep_x > s_cell_hi_x) {
            s_sweep_x = s_cell_lo_x;
            if (++s_sweep_z > s_cell_hi_z) s_sweep_z = s_cell_lo_z;
        }
    }
}

static void rwr_draw(void) /* be2d */
{
    const robj *p = s_g->player;
    fill(s_rwr.x, s_rwr.y, s_rwr.w, s_rwr.h, 0);
    for (int i = 19; i >= 0; i--) {
        contact *c = &s_contact[i];
        robj *o = c->obj;
        if (!o) continue;
        int x, y;
        if ((obj_flags(o) & 0x2001) != 0x2001 || !project(o, &x, &y)) {
            c->obj = NULL;
            continue;
        }
        c->x = (int16_t)x, c->y = (int16_t)y;
        uint8_t col = c->colour;
        if (c->brain) {
            col = c->colour = k_rwr_col[4];
            if (weapons_proj_locked(o) == 1) { /* record +8 (target) == +0xa, nonzero */
                col = c->colour = k_rwr_col[3];
                rs_put_pixel(R(), x, y, RS_CW(col & 0x7f, 0xff));
                continue;
            }
        }
        if ((col & 0x80) && o->y >= p->y) col = k_rwr_col[0];
        rs_put_pixel(R(), x, y, RS_CW(col & 0x7f, 0xff));
    }
    rs_put_pixel(R(), s_ccx, s_ccy, RS_CW(0x0f, 0xff));
}

static void rwr_scope(display *d) /* maybe_draw_terrain 1068:bf2b */
{
    rworld *w = &s_g->world;
    const robj *p = s_g->player;
    s_ccx = d->cx, s_ccy = d->cy;
    int sh = s_g->rwr_range;
    int32_t r = (int32_t)((uint16_t)(d->w + d->h)) << 8;
    for (int k = 1; k < sh; k++) r <<= 1;
    s_rng = r;
    int bx = cell_of(p->x - r, w->gw), cx = cell_of(p->x + r, w->gw);
    int si = cell_of(p->z - r, w->gh), dx = cell_of(p->z + r, w->gh);
    if (bx != s_cell_lo_x || cx != s_cell_hi_x || si != s_cell_lo_z || dx != s_cell_hi_z) {
        s_cell_lo_x = (int16_t)bx, s_cell_hi_x = (int16_t)cx, s_cell_lo_z = (int16_t)si, s_cell_hi_z = (int16_t)dx;
        s_sweep_x = (int16_t)bx;
        s_sweep_z = (int16_t)cx; /* sic: the row starts at the last column (1068:c047) */
    }
    set_clip(d->x, d->y, d->w, d->h);
    rwr_update();
    rwr_draw();
}

/* RWR threat finder 1068:40f0 (3fbc, 406a): a contact whose AI brain targets the player. The AI
 * (brain +8 target, class kind) is not ported: every contact is kind 3 (no threat). */
static int threat_kind(const contact *c)
{
    (void)c;
    return 3;
}

static int nearest_threat(const uint8_t *flag, const uint8_t *kind, int want) /* 406a */
{
    int best = -1, d = 0x7d00;
    for (int i = 0; i < 20; i++) {
        if (!flag[i] || kind[i] != want) continue;
        int16_t dx = (int16_t)(s_contact[i].x - 0xf1), dy = (int16_t)(s_contact[i].y - 0xb0);
        int16_t q = (int16_t)(dx * dx + dy * dy);
        if (q < d) d = q, best = i;
    }
    return best;
}

static int find_threats(int16_t a[2], int16_t b[2]) /* 40f0 */
{
    uint8_t flag[20], kind[20];
    int r = 0;
    for (int i = 0; i < 20; i++) {
        kind[i] = (uint8_t)threat_kind(&s_contact[i]);
        flag[i] = kind[i] == 2 || kind[i] == 0;
    }
    a[0] = a[1] = b[0] = b[1] = -1;
    int i = nearest_threat(flag, kind, 2);
    if (i > 0) { /* (index 0 counts as "none": jle) */
        a[0] = (int16_t)(s_contact[i].x - 0xf1), a[1] = (int16_t)(s_contact[i].y - 0xb0);
        r |= 4;
    }
    i = nearest_threat(flag, kind, 0);
    if (i > 0) {
        b[0] = (int16_t)(s_contact[i].x - 0xf1), b[1] = (int16_t)(s_contact[i].y - 0xb0);
        r |= 1;
    }
    return r;
}

/* ------------------------------------------------------------------ needle gauges (17a2..2150) */
typedef struct gauge gauge;
struct gauge {
    int16_t x, y, w, h;          /* +0: background rectangle */
    int16_t cx, cy;              /* +8: needle centre */
    uint8_t colour;              /* +0xc */
    int16_t vmin, vmax, voff;    /* +0xe / +0x10 / +0x12 */
    int16_t n;                   /* +0x14 needles (1) */
    int16_t px, py;              /* +0x16 / +0x18 needle tip */
    int16_t len;                 /* +0x1e */
    int16_t r[4];                /* +0x20 needle bounding box */
    bmp save;                    /* +0x30 */
    void (*cb)(gauge *, int16_t out[4]); /* +0x3a far callback (altimeter drum) */
    int16_t period;              /* +0x3e */
    int32_t next;                /* +0x40 */
    uint8_t drawn, broken;       /* +0x44 / +0x45 */
    int16_t thresh, range;       /* +0x46 / +0x48 */
    int16_t rmin[3], rmax[3], roff[3]; /* +0x4a / +0x50 / +0x56 */
};

static gauge s_asi, s_alt, s_vsi; /* DS:e06d, e0cb, e187 */
static uint16_t s_alt_hundreds;   /* DS:b2c2 */

static void gauge_reset(gauge *k) /* 1e6e */
{
    k->px = 0x2710;
    k->drawn = 0;
    k->next = clock_now();
}

static void gauge_init(gauge *k, int x, int y, int w, int h, int cx, int cy, uint8_t colour, int16_t vmin, int16_t vmax,
                       int16_t voff, int16_t len, int16_t period) /* 17a2 */
{
    bmp_free(&k->save);
    memset(k, 0, sizeof *k);
    k->x = (int16_t)x, k->y = (int16_t)y, k->w = (int16_t)w, k->h = (int16_t)h;
    k->r[0] = (int16_t)x, k->r[1] = (int16_t)y;
    k->cx = (int16_t)cx, k->cy = (int16_t)cy;
    k->n = 1;
    k->colour = colour;
    k->vmin = vmin, k->vmax = vmax, k->voff = voff;
    k->len = len;
    k->period = period;
    k->next = (int32_t)(int16_t)rng_random((unsigned)period); /* random 1ec0:8f5e */
    bmp_alloc(&k->save, w, h);
    screen_to_bmp(1, x, y, &k->save, 0, 0, w, h);
    gauge_reset(k);
}

static int16_t gauge_range(gauge *k, int v) /* 1ec2: switch scales above the threshold */
{
    v = (int16_t)v;
    int neg = v < 0;
    if (neg) v = (int16_t)-v;
    int idx = k->thresh < v;
    if (idx) {
        idx += neg;
        v = (int16_t)(v - k->thresh);
    }
    if (k->range != idx) {
        k->range = (int16_t)idx;
        k->vmin = k->rmin[idx], k->vmax = k->rmax[idx], k->voff = k->roff[idx];
        gauge_reset(k);
    }
    if (neg) v = (int16_t)-v;
    return (int16_t)v;
}

static bool needle(gauge *k, int16_t v) /* 2064: returns "moved" */
{
    if (v < k->vmin) v = k->vmin;
    else if (v > k->vmax) v = k->vmax;
    uint32_t num = (uint32_t)(uint16_t)(v - k->vmin) * 0xb40u;
    uint16_t den = (uint16_t)(k->vmax - k->vmin + 1);
    int a = (int16_t)(uint16_t)(num / den) + k->voff;
    a = (int16_t)a;
    while (a < 0) a = (int16_t)(a + 0xb40);
    while (a >= 0xb40) a -= 0xb40;
    /* y: (-cos * len) << 2, rounded high word */
    int32_t p = (int32_t)(int16_t)-rs_cos_q14(a) * k->len;
    uint32_t q = (uint32_t)p << 2;
    int16_t y = (int16_t)((int16_t)(q >> 16) + ((q >> 15) & 1) + k->cy);
    /* x: hi16((sin * len) << 2) * (DS:0694 >> 2), << 2 rounded */
    p = (int32_t)rs_sin_q14(a) * k->len;
    int16_t hx = (int16_t)(((uint32_t)p << 2) >> 16);
    p = (int32_t)hx * 0x4999;
    q = (uint32_t)p << 2;
    int16_t x = (int16_t)((int16_t)(q >> 16) + ((q >> 15) & 1) + k->cx);
    bool moved = x != k->px || y != k->py;
    k->px = x, k->py = y;
    return moved;
}

static void rect_union(int16_t a[4], const int16_t b[4]) /* 1ec0:3358: a = a u b */
{
    int x0 = a[0] < b[0] ? a[0] : b[0];
    int x1 = a[0] + a[2] - 1, bx1 = b[0] + b[2] - 1;
    if (x1 < bx1) x1 = bx1;
    int y0 = a[1] < b[1] ? a[1] : b[1];
    int y1 = a[1] + a[3] - 1, by1 = b[1] + b[3] - 1;
    if (y1 < by1) y1 = by1;
    a[0] = (int16_t)x0, a[2] = (int16_t)(x1 - x0 + 1);
    a[1] = (int16_t)y0, a[3] = (int16_t)(y1 - y0 + 1);
}

static void needle_box(gauge *k) /* 18e9 (rect_align_bytes is a no-op at 1 pixel per byte) */
{
    k->r[0] = k->cx, k->r[1] = k->cy, k->r[2] = 1, k->r[3] = 1;
    int16_t pt[4] = {k->px, k->py, 1, 1};
    rect_union(k->r, pt);
}

static void needle_restore(gauge *k) /* 1953 */
{
    bmp_to_screen(&k->save, k->r[0] - k->x, k->r[1] - k->y, s_page, k->r[0], k->r[1], k->r[2], k->r[3]);
}

static void needle_draw(gauge *k) { line(k->cx, k->cy, k->px, k->py, k->colour); } /* 1888 */

static void altimeter_drum(gauge *k, int16_t out[4]) /* 1c54 */
{
    out[0] = k->x;
    out[2] = k->w;
    out[3] = 6;
    int x = (k->cx & ~3) - 4;
    s_text_fg = 7, s_text_bg = 8; /* DS:0210 = 0x807 */
    s_text_bg_on = true;
    out[1] = (int16_t)(k->y + k->h - out[3]);
    char buf[8];
    utoa_padded(s_alt_hundreds, buf, 3, '0');
    text4x6(x, out[1], buf);
}

static void gauge_update(gauge *k, int16_t v) /* 19f0 (MCGA: no page flip) */
{
    int32_t now = clock_now();
    if (k->next > now) return; /* (1985 copies to the other page only with a page flip) */
    int step = step_of(k->period);
    while (k->next <= now) k->next += step;
    if (k->broken) {
        int old = s_page;
        set_page(0);
        k->next = 0x7fffffff;
        k->drawn = 1;
        needle_restore(k);
        needle(k, v);
        needle_draw(k);
        if (k->len == 0x12) blit_rect(&s_misc, 0x10, 0, k->cx - 0x18, k->cy - 0x15, 0x30, 0x2b);
        else if (k->len == 9) blit_rect(&s_misc, 0x40, 0x20, k->cx - 0xc, k->cy - 0xa, 0x20, 0x15);
        set_page(old);
        return;
    }
    bool moved = needle(k, v);
    if (!moved && !k->cb) return;
    k->drawn = 1;
    if (!k->cb) {
        int old = s_page;
        set_page(0);
        needle_restore(k);
        needle_box(k);
        needle_draw(k);
        set_page(old);
        return;
    }
    int16_t old_r[4] = {k->r[0], k->r[1], k->r[2], k->r[3]};
    bmp_to_screen(&k->save, 0, 0, s_page, k->x, k->y, k->w, k->h);
    needle_box(k);
    rect_union(old_r, k->r);
    int16_t t[4];
    k->cb(k, t);
    screen_to_bmp(s_page, t[0], t[1], &k->save, t[0] - k->x, t[1] - k->y, t[2], t[3]);
    rect_union(old_r, t);
    needle_draw(k);
    /* copy to page 0 (DS:db39) */
    blit(page_px(s_page), SCREEN_W, SCREEN_W, SCREEN_H, old_r[0], old_r[1], s_front, SCREEN_W, SCREEN_W, SCREEN_H, old_r[0],
         old_r[1], old_r[2], old_r[3]);
    memcpy(k->r, old_r, sizeof old_r);
}

static void gauges_reset(void) /* 1e90 */
{
    s_alt_hundreds = 0xffff;
    gauge_reset(&s_asi);
    gauge_reset(&s_vsi);
    gauge_reset(&s_alt);
}

static void gauges_init(void) /* 1d2f */
{
    uint8_t c = 0xe; /* 0xf on CGA */
    gauge_init(&s_vsi, 0x30, 0xa5, 0x30, 0x23, 0x4c, 0xb6, c, (int16_t)0xffc9, 0x37, 0x2d0, 9, 0x40);
    s_vsi.thresh = 0x19;
    s_vsi.rmin[0] = (int16_t)0xffc9, s_vsi.rmax[0] = 0x37, s_vsi.roff[0] = 0x2d0;
    s_vsi.rmin[1] = (int16_t)0xfea2, s_vsi.rmax[1] = 0x15e, s_vsi.roff[1] = 0x550;
    s_vsi.rmin[2] = (int16_t)0xfea2, s_vsi.rmax[2] = 0x15e, s_vsi.roff[2] = 0x50;
    gauge_init(&s_alt, 0x70, 0xa0, 0x30, 0x22, 0x81, 0xb0, c, 0, 0x64, 0, 9, 0x40);
    gauge_init(&s_asi, 0xa0, 0x9a, 0x30, 0x23, 0xb6, 0xaa, c, 0, 0xd2, 0, 9, 0x40);
    s_asi.thresh = 0x64;
    s_asi.rmin[0] = 0, s_asi.rmax[0] = 0xd2, s_asi.roff[0] = 0;
    s_asi.rmin[1] = 0, s_asi.rmax[1] = 0x855, s_asi.roff[1] = 0x550;
    gauges_reset();
}

static void gauges_draw(void) /* 2030 */
{
    reset_clip();
    /* 1f8e airspeed: brain +0x1b * 3600 / 3281 */
    int16_t spd = (int16_t)(uint16_t)(s_g->fm.brain_speed >> 8);
    gauge_update(&s_asi, gauge_range(&s_asi, muldiv(spd, 0xe10, 0xcd1)));
    /* 1fce altimeter (d854): object y in units (<= 30000) + descriptor +0x35, in metres */
    const robj *p = s_g->player;
    uint16_t u = (uint16_t)(p->y >> 8);
    if (u >= 0x7530) u = 0x7530;
    int16_t alt = (int16_t)(u + exe_u16(exe_dsa((uint16_t)(p->desc + 0x35))));
    if (alt < 0) alt = 0;
    uint16_t m = (uint16_t)(int16_t)(((int32_t)alt * 0xbe8) / 0x2710);
    if (s_alt_hundreds == m / 100 || s_alt.broken) {
        s_alt.cb = NULL;
    } else {
        s_alt.cb = altimeter_drum;
        s_alt_hundreds = (uint16_t)(m / 100);
        gauge_reset(&s_alt);
    }
    gauge_update(&s_alt, (int16_t)(m % 100));
    /* 1f59 vertical speed: DS:010b (climb >> 8) * 3048 / 10000 */
    int16_t climb = (int16_t)(uint16_t)(s_g->fm.climb >> 8);
    gauge_update(&s_vsi, gauge_range(&s_vsi, muldiv(climb, 0xbe8, 0x2710)));
}

/* ------------------------------------------------------------------ lamps */
/* caches of what is on the screen (0xffff = unknown): DS:b99e.. (c81a), b9f8.. (d13f), e7d6.. (ce7a) */
static uint16_t s_station_lamp[8];   /* DS:b99e */
static uint16_t s_cross[2];          /* DS:b95e / b960 */
static uint16_t s_gear, s_flares, s_chaff, s_wp, s_brake, s_abrake, s_fuel, s_wpreached; /* b962..b970 */
static uint16_t s_station_dmg[11];   /* DS:b9c6 */
static uint16_t s_station_load[11];  /* DS:b934 */
static uint16_t s_warn[6];           /* DS:b9f8 / b9fa / b9fc / ba02 / ba04 / ba06 */
static uint16_t s_jam_b, s_jam_a;    /* DS:b9fe / ba0a */
static uint8_t s_thr[5];             /* DS:e7d6..e7da: idx/colour of the two threat lamps, clear-all flag */
static uint16_t s_blink_a = 0x1a, s_blink_b = 0x12; /* DS:308a / 308c */
static uint16_t s_col_lit_b, s_col_off, s_col_lit_a; /* DS:b9e4, b9e0, b9ea */

static void lamp_caches_reset(void) /* d13f (+ c81a, ce7a) */
{
    memset(s_warn, 0xff, sizeof s_warn);
    s_jam_b = s_jam_a = 0xffff;
    memset(s_station_lamp, 0xff, sizeof s_station_lamp);
    memset(s_cross, 0xff, sizeof s_cross);
    s_gear = s_flares = s_chaff = s_wp = s_brake = s_abrake = s_fuel = s_wpreached = 0xffff;
    memset(s_station_dmg, 0xff, sizeof s_station_dmg);
    memset(s_station_load, 0xff, sizeof s_station_load);
    memset(s_thr, 0xff, sizeof s_thr);
}

static void lamp_colours(void) /* d0fe (VGA: DS:cd2d = 0, DS:cd2c = 1) */
{
    s_col_lit_a = 0xc;
    s_col_off = 8;
    s_col_lit_b = 6;
    lamp_caches_reset();
}

/* RWR threat lamps 305a/305c: 8 in an arc (3x3), 2 below (2x2) */
static void threat_lamp_rect(int i, uint8_t c)
{
    int x = exe_s16(exe_dsa((uint16_t)(0x305a + 4 * i))), y = exe_s16(exe_dsa((uint16_t)(0x305c + 4 * i)));
    int s = i < 8 ? 3 : 2;
    fill(x, y, s, s, c);
}

static void threat_lamp(uint8_t *pcol, uint8_t *pidx, uint8_t col, uint8_t idx) /* cf1e */
{
    if (*pidx == idx && (*pcol == col || idx == 0xff)) return;
    if (*pidx != 0xff) threat_lamp_rect(*pidx, 8);
    if (col != 0xff && idx != 0xff) threat_lamp_rect(idx, col);
    *pidx = idx;
    *pcol = col;
}

static uint8_t sector(int a, int b) /* ce94 */
{
    a = (int16_t)a, b = (int16_t)b;
    if (b > 0) return a > 0 ? 8 : 9;
    int A = a > 0 ? a : -a, B = b > 0 ? b : -b;
    int base = (a > 0) ? 4 : 0;
    int r;
    if (A < B) r = (3 * A < B ? 1 : 0) + 2;
    else r = 3 * B > A ? 1 : 0;
    return (uint8_t)(r + base);
}

static void threat_lamps(void) /* cfe7 */
{
    cockpit_set_page_a();
    reset_clip();
    if (s_thr[4]) {
        for (int i = 0; i < 10; i++) threat_lamp_rect(i, 8);
        s_thr[4] = 0;
    }
    int16_t a[2], b[2];
    int r = find_threats(a, b);
    uint8_t s1 = (r & 4) ? sector(a[0], a[1]) : 0xff;
    uint8_t s2 = (r & 1) ? sector(b[0], b[1]) : 0xff;
    if (s1 == s2 && s_thr[0] != s_thr[2]) threat_lamp(&s_thr[1], &s_thr[0], 0xff, 0xff);
    threat_lamp(&s_thr[3], &s_thr[2], (uint8_t)s_col_lit_a, s2);
    if (s1 != s2) threat_lamp(&s_thr[1], &s_thr[0], (uint8_t)s_col_lit_b, s1);
    cockpit_set_page_b();
}

static bool misc_switch(uint16_t *cache, int sx, int sy, int dx, int dy, int w, int h)
{
    if (*cache == (uint16_t)sx) return false;
    *cache = (uint16_t)sx;
    blit_rect(&s_misc, sx, sy, dx, dy, w, h);
    return true;
}

static void warn_lamp(uint16_t *cache, int state, int on, int x, int y, uint16_t lit)
{
    if (*cache == (uint16_t)state) return;
    *cache = (uint16_t)state;
    fill(x, y, 6, 3, (uint8_t)(state == on ? lit : s_col_off));
}

static void lamps_draw(void) /* d16f */
{
    game_t *g = s_g;
    cockpit_set_page_a();
    reset_clip();
    s_blink_a = s_blink_a == 0x17 ? 0x1a : 0x17;
    s_blink_b = s_blink_b == 0xf ? 0x12 : 0xf;
    if (g_damage[6] <= 1) {
        /* lower row (y 160): threat class 2 illumination / lock / missile (blinks) */
        warn_lamp(&s_warn[0], g_threat_illum[2] ? 0x17 : 0x1a, 0x17, 0x11a, 0xa0, s_col_lit_b);
        warn_lamp(&s_warn[1], g_threat_lock[2] ? 0x17 : 0x1a, 0x17, 0x125, 0xa0, s_col_lit_b);
        warn_lamp(&s_warn[2], g_threat_missile[2] ? s_blink_a : 0x1a, 0x17, 0x130, 0xa0, s_col_lit_b);
        /* upper row (y 152): class 0 */
        warn_lamp(&s_warn[3], g_threat_illum[0] ? 0xf : 0x12, 0xf, 0x11a, 0x98, s_col_lit_a);
        warn_lamp(&s_warn[4], g_threat_lock[0] ? 0xf : 0x12, 0xf, 0x125, 0x98, s_col_lit_a);
        warn_lamp(&s_warn[5], g_threat_missile[0] ? s_blink_b : 0x12, 0xf, 0x130, 0x98, s_col_lit_a);
    }
    bool dirty = false;
    dirty |= misc_switch(&s_jam_b, g->jammer_b ? 0 : 8, 0x11, 0x7f, 0x6f, 8, 0xf);
    dirty |= misc_switch(&s_jam_a, g->jammer_a ? 0x10 : 0x18, 0x11, 0x7f, 0x81, 8, 0xf);
    int wp = g_mis.cur_waypoint;
    dirty |= misc_switch(&s_wp, exe_s16(exe_dsa((uint16_t)(0x3082 + 2 * wp))), 0x27, 0xbc, 0x80, 0x10, 0xd);
    dirty |= misc_switch(&s_brake, (g->fm.b[0x2b4] & 0x10) ? 0x20 : 0x28, 0x11, 0x98, 0x6f, 8, 0xf);
    dirty |= misc_switch(&s_abrake, g->fm.b[0x1a7] ? 0x30 : 0x38, 0x11, 0x98, 0x81, 8, 0xf);
    /* fuel lamps (167, 112/123/135): full / low (< 250) / empty */
    int16_t fuel = fm_w(&g->fm, 0x1fb);
    int st = fuel == 0 ? 2 : fuel < 0xfa ? 1 : 0;
    if (s_fuel != (uint16_t)st) {
        s_fuel = (uint16_t)st;
        for (int k = 0; k < 3; k++) {
            int s = k == st ? st : 3;
            int y = exe_s16(exe_dsa((uint16_t)(0x308e + 2 * k)));
            fill(0xa7, y, 8, 8, 0);
            blit_rect(&s_misc, exe_s16(exe_dsa((uint16_t)(0x3094 + 4 * s))), exe_s16(exe_dsa((uint16_t)(0x3096 + 4 * s))),
                      0xa7, y, 8, 8);
        }
        dirty = true;
    }
    int wr = g->waypoint_reached;
    if ((uint16_t)wr != s_wpreached) {
        int s = wr ? 0 : 3;
        s_wpreached = (uint16_t)wr;
        fill(0xc7, 0x70, 8, 8, 0);
        blit_rect(&s_misc, exe_s16(exe_dsa((uint16_t)(0x3094 + 4 * s))), exe_s16(exe_dsa((uint16_t)(0x3096 + 4 * s))), 0xc7,
                  0x70, 8, 8);
        dirty = true;
    }
    if (dirty) { /* re-capture the centre strip (DS:2eea -> record DS:2d7a) */
        piece *p = &s_piece[0];
        screen_to_bmp(s_page, p->x, p->y, &p->save, 0, 0, p->w, p->h);
    }
    cockpit_set_page_b();
}

static void weapons_panel(void) /* c864 */
{
    cockpit_set_page_a();
    reset_clip();
    /* 8 system lamps (7..34, 149/157): damage e7e0[2ffc[i]]: 0 green, 1 yellow, >1 red */
    for (int i = 0; i < 8; i++) {
        uint16_t d = g_damage[exe_s16(exe_dsa((uint16_t)(0x2ffc + 2 * i)))];
        if (s_station_lamp[i] == d) continue;
        s_station_lamp[i] = d;
        int sx = d > 1 ? 0 : d == 1 ? 8 : 0x10;
        blit_rect(&s_misc, sx, 0x20, (i & 3) * 9 + 7, (i > 3 ? 8 : 0) + 0x95, 8, 7);
    }
    /* two crosses (e7f2 / e7f3) */
    for (int k = 0; k < 2; k++) {
        uint16_t d = g_damage[0x12 + k];
        if (s_cross[k] == d) continue;
        uint8_t c = d == 0 ? 0xa : d == 1 ? 0xe : 0xc;
        fill(0x14 + 8 * k, 0xb5, 2, 4, c);
        fill(0x13 + 8 * k, 0xb6, 4, 2, c);
        s_cross[k] = d;
    }
    /* station damage dots */
    for (int i = 0; i < 11; i++) {
        uint16_t d = g_damage[exe_s16(exe_dsa((uint16_t)(0x300c + 2 * i)))];
        if (s_station_dmg[i] == d) continue;
        s_station_dmg[i] = d;
        uint8_t c = d > 1 ? 0xc : d == 1 ? 0xe : 0xa;
        fill(exe_s16(exe_dsa((uint16_t)(0x3022 + 2 * i))), exe_s16(exe_dsa((uint16_t)(0x3038 + 2 * i))), 1, 2, c);
    }
    /* gear lights: down green (yellow above 100 units), up red (grey above) */
    int32_t y = s_g->player->y;
    uint16_t gc;
    if (s_g->fm.b[0x1a6]) gc = y > 0x6400 ? 0xe : 0xa;
    else gc = y > 0x6400 ? 7 : 0xc;
    if (s_gear != gc) {
        for (int k = 0; k < 3; k++)
            fill(exe_s16(exe_dsa((uint16_t)(0x304e + 2 * k))), exe_s16(exe_dsa((uint16_t)(0x3054 + 2 * k))), 2, 3, (uint8_t)gc);
        s_gear = gc;
    }
    /* flares (11..18, 176) */
    uint8_t f = g_stores.flares;
    if (s_flares != f) {
        line(0xb, 0xb0, 0x12, 0xb0, 0xa);
        for (int x = 0xc; x <= 0x12; x += 2) line(x, 0xaf, x, 0xaf, 0xa);
        int v = 0x12 - (int)((unsigned)(0x10f - f) >> 5);
        if (v < 0xb) v = 0xb;
        if (f < 0xff) line(v, 0xb0, 0x12, 0xb0, 0xc);
        if (f < 0x3f) line(0xc, 0xaf, 0xc, 0xaf, 0xc);
        if (f < 0x7f) line(0xe, 0xaf, 0xe, 0xaf, 0xc);
        if (f < 0xbf) line(0x10, 0xaf, 0x10, 0xaf, 0xc);
        if (f < 0xef) line(0x12, 0xaf, 0x12, 0xaf, 0xc);
        s_flares = f;
    }
    /* chaff (31..38, 176) */
    uint8_t c = g_stores.chaff;
    if (s_chaff != c) {
        line(0x1f, 0xb0, 0x26, 0xb0, 0xa);
        for (int x = 0x1f; x <= 0x25; x += 2) line(x, 0xaf, x, 0xaf, 0xa);
        int v = (int)((unsigned)(0x10f - c) >> 5) + 0x1f;
        if (v > 0x26) v = 0x26;
        if (c < 0xff) line(0x1f, 0xb0, v, 0xb0, 0xc);
        if (c < 0xef) line(0x1f, 0xaf, 0x1f, 0xaf, 0xc);
        if (c < 0xbf) line(0x21, 0xaf, 0x21, 0xaf, 0xc);
        if (c < 0x7f) line(0x23, 0xaf, 0x23, 0xaf, 0xc);
        if (c < 0x3f) line(0x25, 0xaf, 0x25, 0xaf, 0xc);
        s_chaff = c;
    }
    /* station load dots: none red, empty black, loaded white, selected green */
    for (int i = 0; i < 11; i++) {
        uint16_t col = !g_stores.def[i] ? 0xc : g_stores.rounds[i] ? 0xf : 0;
        if (col == 0xf && g_stores.station == i) col = 0xa;
        if (s_station_load[i] == col) continue;
        s_station_load[i] = col;
        fill(exe_s16(exe_dsa((uint16_t)(0x3022 + 2 * i))), exe_s16(exe_dsa((uint16_t)(0x3038 + 2 * i))) + 3, 1, 2,
             (uint8_t)col);
    }
    cockpit_set_page_b();
}

static void draw_cockpit(void) /* c7b3 */
{
    draw_cockpit_display(&s_rwr);
    if (g_damage[6] <= 1) {
        draw_cockpit_display(&s_hz);
        draw_cockpit_display(&s_cmp);
        gauges_draw();
        threat_lamps();
    }
    lamps_draw();
    weapons_panel();
}

/* ------------------------------------------------------------------ load / reset / frames */
static picture s_pic; /* cp_frg2.pic (kept: cockpit_reload reloads it) */
static bool s_loaded;

static void load_cockpit_pic(void) /* c195: into the draw page (the back page) */
{
    if (s_pic.px) blit(s_pic.px, s_pic.w, s_pic.w, s_pic.h, 0, 0, s_back, SCREEN_W, SCREEN_W, SCREEN_H, 0, 0, s_pic.w, s_pic.h);
}

static void contacts_reset(void) /* 3eda */
{
    memset(s_contact, 0, sizeof s_contact);
    s_scan4 = s_scan1 = 0;
}

bool cockpit_load(game_t *g) /* c6aa */
{
    s_g = g;
    s_back = g->fb->pixels;
    rs_init(&s_r[0], s_front, SCREEN_W, SCREEN_W, SCREEN_H);
    rs_init(&s_r[1], s_back, SCREEN_W, SCREEN_W, SCREEN_H);
    s_page = 1;
    reset_clip();
    if (!s_pic.px && !gfx_load_pic("cp_frg", &s_pic)) return false;
    load_cockpit_pic();
    /* d63a: the frame pieces, last record first */
    pieces_init();
    for (int i = 15; i >= 0; i--) {
        piece *p = &s_piece[i];
        bmp_alloc(&p->save, p->w, p->h);
        screen_to_bmp(1, p->x, p->y, &p->save, 0, 0, p->w, p->h);
        if (p->flags & 1) p->mask = load_mask(p->name, p->w, p->h);
    }
    if (!s_misc.px && !gfx_load_pic("misc", &s_misc)) return false;
    display_init(&s_cmp, 0x2f08, 272, 175, 48, 17, 296, 180, 272, 175, "cmp_frg.msk");
    contacts_reset();
    display_init(&s_rwr, 0x2f6c, 208, 158, 64, 38, 241, 176, 221, 158, "rwr_frg.msk");
    display_init(&s_hz, 0x2f38, 64, 126, 32, 26, 0, 0, 63, 126, "hz_frg.msk");
    lamp_colours();
    gauges_init();
    if (getenv("CKDEBUG")) { /* for tests/cockpit/fit.c hp= */
        fprintf(stderr, "cockpit: hardpoints");
        for (int i = 0; i < MIS_STATIONS; i++) fprintf(stderr, " %d", g_career.p.hardpoints[i]);
        fprintf(stderr, ", station %d\n", g_stores.station);
    }
    s_loaded = true;
    return true;
}

void cockpit_free(void) /* c759 */
{
    if (!s_loaded) return;
    display *ds[3] = {&s_rwr, &s_hz, &s_cmp};
    for (int i = 0; i < 3; i++) {
        bmp_free(&ds[i]->save);
        free(ds[i]->mask);
        ds[i]->mask = NULL;
    }
    gauge *gs[3] = {&s_asi, &s_alt, &s_vsi};
    for (int i = 0; i < 3; i++) bmp_free(&gs[i]->save);
    for (int i = 0; i < 16; i++) {
        bmp_free(&s_piece[i].save);
        free(s_piece[i].mask);
        s_piece[i].mask = NULL;
    }
    s_loaded = false;
}

void cockpit_reset(game_t *g) /* c792 */
{
    s_g = g;
    if (!s_loaded) return;
    gauges_reset();
    lamp_caches_reset();
    s_rwr.next = s_hz.next = s_cmp.next = clock_now();
}

void cockpit_rwr_add(robj *o) { if (s_g && s_loaded) contact_add(o); } /* launch_weapon 1068:2334 -> bdb1 */

void cockpit_break_display(int which) /* c688 */
{
    display *d = which == DISP_RWR ? &s_rwr : which == DISP_HZ ? &s_hz : &s_cmp;
    d->flags |= 2;
    if (s_g) d->next = clock_now();
}

void cockpit_break_gauges(void) /* 1d16 -> 1cf6 */
{
    gauge *gs[3] = {&s_asi, &s_alt, &s_vsi};
    for (int i = 0; i < 3; i++) {
        gs[i]->broken = 1;
        if (s_g) gs[i]->next = clock_now();
    }
}

void cockpit_frame_begin(game_t *g) /* 1068:12a0..12e5 */
{
    s_g = g;
    if (!s_loaded) return;
    s_back = g->fb->pixels;
    s_r[1].pix = s_back;
    s_page = 1;
    if (!g->draw_cockpit_prev) {
        load_cockpit_pic(); /* cockpit_reload c1f6 */
        cockpit_reset(g);
        s_2f9a = 0;
        cockpit_blit_frame();
        s_2f9a = 1;
    }
}

void cockpit_frame_end(game_t *g) /* 1068:138f..13d6, then the game's present 1462..147e */
{
    s_g = g;
    if (!s_loaded) return;
    if (!g->draw_cockpit_prev) {
        cockpit_blit_overlay();
        memcpy(s_front, s_back, sizeof s_front); /* gfx_copy_page */
    }
    draw_cockpit();
    cockpit_blit_frame();
    cockpit_blit_overlay();
    /* gfx_present with the clip = viewport DS:b26e (0, 0, 320, 131) */
    set_clip(g->viewport[0], g->viewport[1], g->viewport[2], g->viewport[3]);
    present_clip();
    reset_clip();
    /* the frame shown is page 0 */
    memcpy(g->fb->pixels, s_front, sizeof s_front);
}

#ifdef COCKPIT_TEST
/* tests/cockpit/fit.c: draw one display at once (0 RWR, 1 HZ, 2 compass); page 0 */
void cockpit_test_display(game_t *g, int which)
{
    s_g = g;
    display *d = which == DISP_RWR ? &s_rwr : which == DISP_HZ ? &s_hz : &s_cmp;
    d->next = clock_now();
    set_page(1);
    draw_cockpit_display(d);
    reset_clip();
}
const uint8_t *cockpit_test_front(void) { return s_front; }
#endif
