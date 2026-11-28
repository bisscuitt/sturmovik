/* [DeluxeFont] v2 bitmap fonts (docs/formats/fnt.md). */
#ifndef SU_FONT_H
#define SU_FONT_H
#include <stdint.h>

typedef struct {
    int line, stride, height, maxw;
    uint16_t x[257];
    uint8_t *bits; /* stride*height, 1bpp MSB-first */
} font;

int font_load(const char *name, font *f);
void font_free(font *f);
int font_glyph_w(const font *f, uint8_t c);
int font_text_w(const font *f, const char *s);
/* Draws into an 8-bit buffer; returns the x after the last glyph. */
int font_draw(const font *f, uint8_t *dst, int dst_w, int dst_h, int x, int y, const char *s, uint8_t colour);

#endif
