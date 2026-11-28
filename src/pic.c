#include "pic.h"

#include <stdlib.h>
#include <string.h>

#include "ealib.h"

static unsigned rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

int pic_load(const char *name, picture *out)
{
    size_t n;
    uint8_t *d = ea_load(name, &n);
    if (!d) return -1;
    if (n < 20 || memcmp(d, "PXPK", 4) != 0) { free(d); return -1; }
    unsigned colours = rd16(d + 4), w = rd16(d + 6), words = rd16(d + 8), h = rd16(d + 10);
    uint32_t ul = d[16] | d[17] << 8 | (uint32_t)d[18] << 16 | (uint32_t)d[19] << 24;
    unsigned stride = words * 2;
    if (ul < stride * h) { free(d); return -1; }
    uint8_t *raw = malloc(ul);
    size_t got = ea_lzss(d + 20, n - 20, raw, ul);
    free(d);
    if (got != ul) { free(raw); return -1; }

    out->w = (int)w;
    out->h = (int)h;
    out->px = malloc((size_t)w * h);
    for (unsigned y = 0; y < h; y++) {
        const uint8_t *row = raw + y * stride;
        uint8_t *o = out->px + y * w;
        for (unsigned x = 0; x < w; x++) {
            if (colours == 256) o[x] = row[x];
            else if (colours == 16) o[x] = (row[x >> 1] >> ((x & 1) ? 0 : 4)) & 0x0F;
            else o[x] = (row[x >> 2] >> (6 - 2 * (x & 3))) & 0x03;
        }
    }
    free(raw);
    return 0;
}

void pic_free(picture *p)
{
    free(p->px);
    p->px = NULL;
}

void pic_blit(const picture *p, uint8_t *dst, int dst_w, int dst_h, int x, int y, int transparent)
{
    for (int j = 0; j < p->h; j++) {
        int dy = y + j;
        if (dy < 0 || dy >= dst_h) continue;
        for (int i = 0; i < p->w; i++) {
            int dx = x + i;
            if (dx < 0 || dx >= dst_w) continue;
            uint8_t c = p->px[j * p->w + i];
            if ((int)c == transparent) continue;
            dst[dy * dst_w + dx] = c;
        }
    }
}
