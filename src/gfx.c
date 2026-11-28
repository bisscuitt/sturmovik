#include "gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *g_px;
static int cx1, cy1, cx2 = SCREEN_W - 1, cy2 = SCREEN_H - 1;

font g_font_prop, g_font_4x6, g_font_cyr4x6, g_font_cyr;
static const font *g_font;
uint8_t g_text_fg;

void gfx_bind(framebuffer *fb) { g_px = fb->pixels; }
uint8_t *gfx_pixels(void) { return g_px; }

void gfx_set_clip(int x, int y, int w, int h)
{
    cx1 = x < 0 ? 0 : x;
    cy1 = y < 0 ? 0 : y;
    cx2 = x + w - 1 >= SCREEN_W ? SCREEN_W - 1 : x + w - 1;
    cy2 = y + h - 1 >= SCREEN_H ? SCREEN_H - 1 : y + h - 1;
}

void gfx_reset_clip(void) { gfx_set_clip(0, 0, SCREEN_W, SCREEN_H); }

static inline void put(int x, int y, uint8_t c)
{
    if (x >= cx1 && x <= cx2 && y >= cy1 && y <= cy2) g_px[y * SCREEN_W + x] = c;
}

/* gfx_set_pattern: a pattern byte holds two 4-pixel rows; odd rows use the high nibble, even rows
 * the low one, bit (x & 3) set = draw. 0x5a gives the 50% checkerboard used for the roster strip
 * and popup shadows (verified against DOSBox captures). */
static inline bool pattern_on(uint8_t p, int x, int y)
{
    if (p == PATTERN_SOLID) return true;
    unsigned nib = (y & 1) ? p >> 4 : p & 0x0f;
    return (nib >> (x & 3)) & 1;
}

void gfx_fill_rect(int x, int y, int w, int h, uint8_t colour, uint8_t pattern)
{
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            if (pattern_on(pattern, i, j)) put(i, j, colour);
}

void gfx_hline(int x1, int x2, int y, uint8_t colour)
{
    if (x1 > x2) { int t = x1; x1 = x2; x2 = t; }
    for (int x = x1; x <= x2; x++) put(x, y, colour);
}

void gfx_vline(int x, int y1, int y2, uint8_t colour)
{
    if (y1 > y2) { int t = y1; y1 = y2; y2 = t; }
    for (int y = y1; y <= y2; y++) put(x, y, colour);
}

void gfx_rect_outline(int x, int y, int w, int h, uint8_t colour)
{
    int x2 = x + w - 1, y2 = y + h - 1;
    gfx_hline(x, x2, y, colour);
    gfx_vline(x2, y, y2, colour);
    gfx_hline(x, x2, y2, colour);
    gfx_vline(x, y, y2, colour);
}

void gfx_bevel_box(int x, int y, int w, int h, uint16_t fill, bool shadow)
{
    int x2 = x + w - 1, y2 = y + h - 1;
    gfx_fill_rect(x, y, w, h, (uint8_t)fill, (uint8_t)(fill >> 8));
    gfx_hline(x, x2, y2, 8);
    gfx_vline(x2, y, y2, 8);
    gfx_hline(x, x2, y, 4);
    gfx_vline(x, y, y2, 4);
    if (shadow) {
        gfx_fill_rect(x + w, y + 4, 4, h, 0, 0x5a);
        gfx_fill_rect(x + 4, y + h, w - 4, 4, 0, 0x5a);
    }
}

static void blit(const picture *src, int sx, int sy, int w, int h, int dx, int dy, bool transparent)
{
    if (!src || !src->px) return;
    for (int j = 0; j < h; j++) {
        int yy = sy + j;
        if (yy < 0 || yy >= src->h) continue;
        for (int i = 0; i < w; i++) {
            int xx = sx + i;
            if (xx < 0 || xx >= src->w) continue;
            uint8_t c = src->px[yy * src->w + xx];
            if (transparent && c == 0) continue;
            put(dx + i, dy + j, c);
        }
    }
}

void gfx_blit(const picture *src, int sx, int sy, int w, int h, int dx, int dy)
{
    blit(src, sx, sy, w, h, dx, dy, true);
}

void gfx_blit_opaque(const picture *src, int sx, int sy, int w, int h, int dx, int dy)
{
    blit(src, sx, sy, w, h, dx, dy, false);
}

bool gfx_load_pic(const char *name, picture *out)
{
    char fn[32];
    snprintf(fn, sizeof fn, "%s2.pic", name); /* MCGA suffix "2" (load_pic_or_die 2ea2:088f) */
    if (pic_load(fn, out) != 0) {
        fprintf(stderr, "cannot load %s\n", fn);
        out->w = out->h = 0;
        out->px = NULL;
        return false;
    }
    return true;
}

bool gfx_load_screen_pic(const char *name)
{
    picture p;
    if (!gfx_load_pic(name, &p)) return false;
    int sx1 = cx1, sy1 = cy1, sx2 = cx2, sy2 = cy2;
    gfx_reset_clip();
    gfx_blit_opaque(&p, 0, 0, p.w, p.h, 0, 0);
    cx1 = sx1, cy1 = sy1, cx2 = sx2, cy2 = sy2;
    pic_free(&p);
    return true;
}

/* ---- text ---- */

bool gfx_fonts_load(void)
{
    if (g_font_prop.bits) return true;
    if (font_load("prop.fnt", &g_font_prop) || font_load("4x6.fnt", &g_font_4x6) ||
        font_load("cyr4x6.fnt", &g_font_cyr4x6)) {
        fprintf(stderr, "fonts missing\n");
        return false;
    }
    g_font = &g_font_prop;
    return true;
}

void gfx_set_font(const font *f) { g_font = f; }
const font *gfx_font(void) { return g_font; }

int gfx_char_w(uint8_t c) { return font_glyph_w(g_font, c); }

int gfx_text_w(const char *s)
{
    int w = 0;
    for (; *s; s++) w += gfx_char_w((uint8_t)*s);
    return w;
}

static void glyph(const font *f, int x, int y, int gx, int gw, uint8_t colour)
{
    for (int row = 0; row < f->height; row++) {
        const uint8_t *src = f->bits + row * f->stride;
        for (int i = 0; i < gw; i++) {
            int bx = gx + i;
            if (src[bx >> 3] & (0x80 >> (bx & 7))) put(x + i, y + row, colour);
        }
    }
}

int gfx_text(int x, int y, const char *s)
{
    for (; *s; s++) {
        uint8_t c = (uint8_t)*s;
        int gw = font_glyph_w(g_font, c);
        glyph(g_font, x, y, g_font->x[c], gw, g_text_fg);
        x += gw;
    }
    return x;
}

void gfx_text_centered(const char *s, int x0, int x1, int y)
{
    gfx_text(((x0 + x1) >> 1) - (gfx_text_w(s) >> 1), y, s);
}

void gfx_text4x6(int x, int y, const char *s)
{
    for (; *s; s++, x += 4) {
        uint8_t c = (uint8_t)*s;
        if (c < 0x16 || c > 0x7f) continue; /* font4x6_build_cache keeps 0x16..0x7f */
        int gw = font_glyph_w(&g_font_cyr4x6, c);
        glyph(&g_font_cyr4x6, x, y, g_font_cyr4x6.x[c], gw > 4 ? 4 : gw, g_text_fg);
    }
}
