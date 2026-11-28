/* 2D layer for the front end: the MCGA (mode 4) paths of the 1ec0 primitives, the 2c67 rect blit
 * and the 2b7e text routines, drawing into one 320x200 8-bit framebuffer.
 *
 * The original draws on a back page and copies/wipes to the visible one; with one framebuffer
 * the screens simply draw in place, which yields the same final frames. */
#ifndef SU_GFX_H
#define SU_GFX_H
#include <stdbool.h>
#include <stdint.h>

#include "font.h"
#include "pic.h"
#include "platform.h"

/* Palette indices / flags the front end tests (DS:cd2c = 256-colour mode, DS:cd2d = 0 on VGA). */
enum { PATTERN_SOLID = 0xff };

void gfx_bind(framebuffer *fb);
uint8_t *gfx_pixels(void);

/* Clip rectangle (inclusive), gfx_set_clip 1ec0:140f / gfx_reset_clip 0590. */
void gfx_set_clip(int x, int y, int w, int h);
void gfx_reset_clip(void);

/* gfx_fill_rect 1ec0:31b8 (colour | pattern<<8). pattern 0xff = solid, else a 2x4 dither
 * (0x5a = checkerboard on even x+y... see gfx.c). */
void gfx_fill_rect(int x, int y, int w, int h, uint8_t colour, uint8_t pattern);
void gfx_hline(int x1, int x2, int y, uint8_t colour);
void gfx_vline(int x, int y1, int y2, uint8_t colour);
void gfx_rect_outline(int x, int y, int w, int h, uint8_t colour); /* 1ec0:0633 */
/* draw_bevel_box 2d62:02be (popups); fill = colour|pattern<<8 */
void gfx_bevel_box(int x, int y, int w, int h, uint16_t fill, bool shadow);

/* blit_rect 2c67:0004: MCGA copy skips colour 0 (transparent). */
void gfx_blit(const picture *src, int sx, int sy, int w, int h, int dx, int dy);
/* bitmap_blit 1ec0:c0f5: opaque copy. */
void gfx_blit_opaque(const picture *src, int sx, int sy, int w, int h, int dx, int dy);
/* load_pic_or_die 2ea2:088f into the screen: name without the "2" suffix (e.g. "enroll"). */
bool gfx_load_screen_pic(const char *name);
/* same, into a separate picture */
bool gfx_load_pic(const char *name, picture *out);

/* ---- text (2b7e) ---- */
extern font g_font_prop, g_font_4x6, g_font_cyr4x6, g_font_cyr;
bool gfx_fonts_load(void);
void gfx_set_font(const font *f);
const font *gfx_font(void);
extern uint8_t g_text_fg; /* DS:0210 */
int gfx_char_w(uint8_t c);
int gfx_text_w(const char *s);
/* draw_text 2b7e:031c: returns the x after the string */
int gfx_text(int x, int y, const char *s);
/* draw_text_centered 2ea2:007a: centred between x0 and x1 */
void gfx_text_centered(const char *s, int x0, int x1, int y);
/* draw_text4x6 2b7e:03a0: cached cyr4x6 glyphs, fixed 4 px advance */
void gfx_text4x6(int x, int y, const char *s);

#endif
