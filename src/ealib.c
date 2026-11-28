#include "ealib.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    char name[14];
    uint8_t method;
    uint32_t offset, size;
    int archive;
} ea_entry;

static uint8_t *g_arc[10];
static size_t g_arclen[10];
static ea_entry *g_ent;
static int g_nent;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static uint8_t *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) *len = (size_t)n;
    return b;
}

size_t ea_lzss(const uint8_t *src, size_t srclen, uint8_t *dst, size_t dstlen)
{
    enum { N = 4096, F = 18, TH = 2 };
    uint8_t ring[N];
    memset(ring, ' ', N);
    unsigned r = N - F, flags = 0;
    size_t i = 0, o = 0;
    while (o < dstlen && i < srclen) {
        flags >>= 1;
        if (!(flags & 0x100)) flags = src[i++] | 0xFF00u;
        if (flags & 1) {
            if (i >= srclen) break;
            uint8_t c = src[i++];
            dst[o++] = c;
            ring[r] = c;
            r = (r + 1) & (N - 1);
        } else {
            if (i + 1 >= srclen) break;
            unsigned pos = src[i] | ((src[i + 1] & 0xF0u) << 4);
            unsigned ln = (src[i + 1] & 0x0Fu) + TH + 1;
            i += 2;
            for (unsigned k = 0; k < ln && o < dstlen; k++) {
                uint8_t c = ring[(pos + k) & (N - 1)];
                dst[o++] = c;
                ring[r] = c;
                r = (r + 1) & (N - 1);
            }
        }
    }
    return o;
}

int ea_open(const char *gamedir)
{
    char path[1024];
    for (int a = 0; a < 10; a++) {
        snprintf(path, sizeof path, "%s/SU25.%d", gamedir, a);
        uint8_t *d = slurp(path, &g_arclen[a]);
        if (!d) {
            snprintf(path, sizeof path, "%s/su25.%d", gamedir, a);
            d = slurp(path, &g_arclen[a]);
        }
        if (!d) continue;
        if (g_arclen[a] < 7 || memcmp(d, "EALIB", 5) != 0) { free(d); continue; }
        g_arc[a] = d;
        int count = rd16(d + 5);
        g_ent = realloc(g_ent, sizeof *g_ent * (size_t)(g_nent + count));
        for (int k = 0; k < count; k++) {
            const uint8_t *e = d + 7 + k * 18, *nx = e + 18;
            ea_entry *t = &g_ent[g_nent++];
            memcpy(t->name, e, 13);
            t->name[13] = 0;
            t->method = e[13];
            t->offset = rd32(e + 14);
            t->size = rd32(nx + 14) - t->offset;
            t->archive = a;
        }
    }
    return g_nent ? 0 : -1;
}

void ea_close(void)
{
    for (int a = 0; a < 10; a++) { free(g_arc[a]); g_arc[a] = NULL; }
    free(g_ent);
    g_ent = NULL;
    g_nent = 0;
}

uint8_t *ea_load(const char *name, size_t *len)
{
    for (int k = 0; k < g_nent; k++) {
        ea_entry *e = &g_ent[k];
        if (strcasecmp(e->name, name) != 0) continue;
        const uint8_t *p = g_arc[e->archive] + e->offset;
        if (e->offset + e->size > g_arclen[e->archive]) return NULL;
        if (e->method == 1) {
            uint32_t ul = rd32(p);
            uint8_t *out = malloc(ul ? ul : 1);
            if (ea_lzss(p + 4, e->size - 4, out, ul) != ul) { free(out); return NULL; }
            *len = ul;
            return out;
        }
        uint8_t *out = malloc(e->size ? e->size : 1);
        memcpy(out, p, e->size);
        *len = e->size;
        return out;
    }
    return NULL;
}
