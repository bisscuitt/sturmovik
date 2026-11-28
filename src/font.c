#include "font.h"

#include <stdlib.h>
#include <string.h>

#include "ealib.h"

static unsigned rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

int font_load(const char *name, font *f)
{
    size_t n;
    uint8_t *d = ea_load(name, &n);
    if (!d) return -1;
    if (n < 0x22C || memcmp(d, "[DeluxeFont]", 12) != 0 || d[0x0D] != 2) { free(d); return -1; }
    f->line = (int)rd16(d + 0x20);
    f->stride = (int)rd16(d + 0x22);
    f->height = (int)rd16(d + 0x24);
    f->maxw = (int)rd16(d + 0x26);
    for (int i = 0; i < 257; i++) f->x[i] = (uint16_t)rd16(d + 0x2A + 2 * i);
    size_t bl = (size_t)f->stride * (size_t)f->height;
    if (n < 0x22C + bl) { free(d); return -1; }
    f->bits = malloc(bl);
    memcpy(f->bits, d + 0x22C, bl);
    free(d);
    return 0;
}

void font_free(font *f)
{
    free(f->bits);
    f->bits = NULL;
}

int font_glyph_w(const font *f, uint8_t c)
{
    int w = (int)f->x[c + 1] - (int)f->x[c];
    return w > 0 ? w : 0;
}

int font_text_w(const font *f, const char *s)
{
    int w = 0;
    for (; *s; s++) w += font_glyph_w(f, (uint8_t)*s);
    return w;
}

int font_draw(const font *f, uint8_t *dst, int dst_w, int dst_h, int x, int y, const char *s, uint8_t colour)
{
    for (; *s; s++) {
        uint8_t c = (uint8_t)*s;
        int gw = font_glyph_w(f, c), gx = f->x[c];
        for (int row = 0; row < f->height; row++) {
            int dy = y + row;
            if (dy < 0 || dy >= dst_h) continue;
            const uint8_t *src = f->bits + row * f->stride;
            for (int i = 0; i < gw; i++) {
                int bx = gx + i, dx = x + i;
                if (dx < 0 || dx >= dst_w) continue;
                if (src[bx >> 3] & (0x80 >> (bx & 7))) dst[dy * dst_w + dx] = colour;
            }
        }
        x += gw;
    }
    return x;
}
