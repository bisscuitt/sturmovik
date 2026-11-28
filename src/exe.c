/* EXEPACK ("RB" header) unpacker for SU25.EXE; see tools/unexepack.py. */
#include "exe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

exe_image g_exe;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static uint8_t *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = sz > 0 ? malloc((size_t)sz) : NULL;
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); b = NULL; }
    fclose(f);
    *n = b ? (size_t)sz : 0;
    return b;
}

/* Returns the malloc'd load image or NULL. */
static uint8_t *unpack(const uint8_t *d, size_t n, size_t *out_len)
{
    if (n < 0x40 || d[0] != 'M' || d[1] != 'Z') return NULL;
    size_t cblp = rd16(d + 2), cp = rd16(d + 4), hdr = (size_t)rd16(d + 8) * 16;
    size_t fsize = cp * 512 - (cblp ? 512 - cblp : 0);
    if (fsize > n) fsize = n;
    if (hdr >= fsize) return NULL;
    const uint8_t *image = d + hdr;
    size_t ilen = fsize - hdr;
    size_t epk = (size_t)rd16(d + 0x16) * 16;
    if (epk + 18 > ilen || memcmp(image + epk + 16, "RB", 2) != 0) {
        /* not packed: the image is the load module */
        uint8_t *b = malloc(ilen);
        memcpy(b, image, ilen);
        *out_len = ilen;
        return b;
    }
    const uint8_t *eh = image + epk;
    size_t dest_len = rd16(eh + 12), skip_len = rd16(eh + 14);
    size_t blen = dest_len * 16 > epk ? dest_len * 16 : epk;
    uint8_t *buf = calloc(1, blen);
    memcpy(buf, image, epk);
    size_t src = epk - (skip_len - 1) * 16;
    for (int i = 0; i < 16 && buf[src - 1] == 0xFF; i++) src--;
    size_t dst = dest_len * 16;
    for (;;) {
        if (src < 3) goto bad;
        uint8_t cmd = buf[--src];
        src -= 2;
        size_t len = rd16(buf + src);
        if ((cmd & 0xFE) == 0xB0) {
            uint8_t fill = buf[--src];
            if (len > dst) goto bad;
            dst -= len;
            memset(buf + dst, fill, len);
        } else if ((cmd & 0xFE) == 0xB2) {
            if (len > dst || len > src) goto bad;
            for (size_t i = 0; i < len; i++) buf[--dst] = buf[--src];
        } else goto bad;
        if (cmd & 1) break;
    }
    *out_len = dest_len * 16;
    return buf;
bad:
    free(buf);
    return NULL;
}

int exe_load(const char *gamedir)
{
    char path[1024];
    size_t n = 0;
    uint8_t *d = NULL;
    const char *names[] = {"SU25.EXE", "su25.exe", "Su25.exe"};
    for (int i = 0; i < 3 && !d; i++) {
        snprintf(path, sizeof path, "%s/%s", gamedir, names[i]);
        d = read_file(path, &n);
    }
    if (!d) return -1;
    g_exe.img = unpack(d, n, &g_exe.len);
    free(d);
    if (!g_exe.img) return -1;
    /* the whole 64 KB of DGROUP: the renderer keeps its group descriptors past the image, where
     * the original's near heap is */
    if (g_exe.len < EXE_DS + 0x10000u) {
        uint8_t *b = realloc(g_exe.img, EXE_DS + 0x10000u);
        if (!b) { exe_free(); return -1; }
        memset(b + g_exe.len, 0, EXE_DS + 0x10000u - g_exe.len);
        g_exe.img = b;
        g_exe.len = EXE_DS + 0x10000u;
    }
    /* sanity: the Q14 sine table at 3af9:0005 (entry 0 is 1, entry 720 is 16383) */
    uint32_t s = exe_lin(0x3af9, 5);
    if (exe_u16(s + 2) != 35 || exe_u16(s + 720 * 2) != 16383) {
        fprintf(stderr, "SU25.EXE: unexpected layout (not the 1990 EA release?)\n");
        exe_free();
        return -1;
    }
    return 0;
}

void exe_free(void)
{
    free(g_exe.img);
    g_exe.img = NULL;
    g_exe.len = 0;
}
