/* Model loader: model_load 1ec0:4cfb + model_remap_colors 5a20, minus the x86 code generator.
 *
 * Descriptor (DS): +0 layer, +0xc s8 shift, +0x12/+0x14 low/high model header pointers,
 * +0x1e name pointer, +0x22 far data segment (image-relative paragraph; 0 = data in DGROUP).
 * Model header: +0 face count, +1 vertex count, +0xa draw-tree root, +0xd flags,
 * +0xe face records (each 7 + [+6] bytes: +0 type, +1 ref, +3 colour, +4 pattern, +5 side
 * cache, +6 data length). Header k pairs with PNT sub-model k (vertices h[1+k], links h[3+k],
 * VGA colours h[5+k]). */
#include "model.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ealib.h"
#include "exe.h"

#define DESC_TABLE 0x2bed0u /* 3bed:0000, u16 DS offsets of the 106 built-in descriptors */
#define NDESC 106

static model *g_models[NDESC];

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static int desc_slot(uint16_t desc)
{
    for (int i = 0; i < NDESC; i++)
        if (exe_u16(DESC_TABLE + 2u * (unsigned)i) == desc) return i;
    return -1;
}

static uint32_t desc_base(uint16_t desc)
{
    uint16_t seg = exe_u16(exe_dsa(desc) + 0x22);
    return seg ? (uint32_t)seg * 16u : EXE_DS;
}

static void desc_name(uint16_t desc, char *out, size_t n)
{
    uint32_t a = desc_base(desc) + exe_u16(exe_dsa(desc) + 0x1e);
    size_t i = 0;
    for (; i + 1 < n; i++) {
        uint8_t c = exe_u8(a + i);
        if (!c) break;
        out[i] = (char)c;
    }
    out[i] = 0;
}

uint16_t model_desc_by_name(const char *name)
{
    char nm[16];
    for (int i = 0; i < NDESC; i++) {
        uint16_t d = exe_u16(DESC_TABLE + 2u * (unsigned)i);
        desc_name(d, nm, sizeof nm);
        if (!strcasecmp(nm, name)) return d;
    }
    return 0;
}

int msub_face_index(const msub *s, uint16_t ptr)
{
    uint32_t a = s->base + ptr;
    for (int i = 0; i < s->nf; i++)
        if (s->face_at[i] == a) return i;
    return -1;
}

static uint32_t face_size(uint32_t f)
{
    switch (exe_u8(f) & 7) {
    case 0: return 7u + exe_u8(f + 6);
    case 1: return 7;
    case 2: return 6;
    default: return 8;
    }
}

/* model_compile 5c42: per-vertex canonical-signed-digit decomposition of the delta to the
 * link vertex (codegen_to_csd c050 + codegen_optimize_csd bfd4). */
static void build_csd(msub *s)
{
    int mx = 0;
    for (int i = 0; i < s->nv; i++)
        for (int c = 0; c < 3; c++) {
            int a = s->v[i][c] < 0 ? -s->v[i][c] : s->v[i][c];
            if (a > mx) mx = a;
        }
    int e = -1;
    for (int k = 0; k <= 14; k++)
        if ((1 << k) <= mx) e = k;
    s->e069 = e;
    s->dig = calloc((size_t)(s->nv ? s->nv : 1), sizeof *s->dig);
    for (int i = 0; i < s->nv; i++)
        for (int c = 0; c < 3; c++) {
            int8_t *dig = s->dig[i][c];
            int16_t d = s->v[i][c];
            if (s->link[i] != 0xff && s->link[i] < s->nv) d = (int16_t)(d - s->v[s->link[i]][c]);
            if (!d || e < 0) continue;
            int sg = d < 0 ? -1 : 1;
            unsigned u = (uint16_t)(d < 0 ? -d : d);
            for (int k = 0; k < 16; k++)
                if (u >> k & 1) {
                    if (k <= e) dig[k] = (int8_t)sg;
                    else dig[e] = (int8_t)(dig[e] + sg * (k - e + 1));
                }
            for (int j0 = 0; j0 < e;) {
                if (!dig[j0]) { j0++; continue; }
                int h = dig[j0] < 0 ? -1 : 1, j = j0, n = 0;
                while (j < e) {
                    j++;
                    n++;
                    if (!dig[j] || (dig[j] < 0 ? -1 : 1) != h) break;
                }
                if (n >= 3) {
                    dig[j0] = (int8_t)(dig[j0] - 2 * h);
                    for (int m = j0 + 1; m < j; m++) dig[m] = (int8_t)(dig[m] - h);
                    dig[j] = (int8_t)(dig[j] + h);
                } else j0++;
            }
        }
}

model *model_get(uint16_t desc)
{
    int slot = desc_slot(desc);
    if (slot < 0) return NULL;
    if (g_models[slot]) return g_models[slot]->loaded ? g_models[slot] : NULL;
    model *m = calloc(1, sizeof *m);
    g_models[slot] = m;
    m->desc = desc;
    uint32_t D = exe_dsa(desc);
    m->layer = exe_u8(D);
    m->shift = (int8_t)exe_u8(D + 0xc);
    desc_name(desc, m->name, sizeof m->name);
    char fn[24];
    snprintf(fn, sizeof fn, "%s.pnt", m->name);
    size_t n;
    uint8_t *p = ea_load(fn, &n);
    if (!p || n < 18) { fprintf(stderr, "model %s: no PNT\n", fn); free(p); return NULL; }
    uint16_t h[9];
    for (int i = 0; i < 9; i++) h[i] = rd16(p + 2 * i);
    uint32_t base = desc_base(desc);
    bool far = exe_u16(D + 0x22) != 0;
    for (int k = 0; k < 2; k++) {
        msub *s = &m->sub[k];
        uint16_t hp = exe_u16(D + 0x12 + 2 * k);
        if (!h[1 + k] || (!far && !hp)) continue;
        s->base = base;
        s->hdr = base + hp;
        s->nf = exe_u8(s->hdr);
        s->nv = exe_u8(s->hdr + 1);
        s->root = exe_u16(s->hdr + 0xa);
        s->flags = exe_u8(s->hdr + 0xd);
        int pnv = (h[3 + k] - h[1 + k]) / 6;
        if (pnv != s->nv) fprintf(stderr, "model %s/%d: PNT has %d verts, EXE %d\n", m->name, k, pnv, s->nv);
        if (s->nv > pnv) s->nv = pnv;
        s->v = malloc(sizeof *s->v * (size_t)(s->nv ? s->nv : 1));
        s->link = malloc((size_t)(s->nv ? s->nv : 1));
        for (int i = 0; i < s->nv; i++) {
            for (int c = 0; c < 3; c++) s->v[i][c] = (int16_t)rd16(p + h[1 + k] + 6 * i + 2 * c);
            s->link[i] = p[h[3 + k] + i];
        }
        uint32_t f = s->hdr + 0xe;
        const uint8_t *cols = h[5 + k] ? p + h[5 + k] : NULL;
        for (int i = 0; i < s->nf && i < MODEL_MAX_FACES; i++) {
            s->face_at[i] = f;
            /* 5a20: in MCGA mode every face except discs takes its PNT colour */
            uint8_t c = exe_u8(f + 3);
            if (cols && (exe_u8(f) & 7) != 4 && (size_t)(cols - p) + (size_t)i < n) c = cols[i];
            s->color[i] = c;
            f += face_size(f);
        }
        for (int i = 0; i < s->nf && i < MODEL_MAX_FACES; i++) s->ref[i] = (int16_t)msub_face_index(s, exe_u16(s->face_at[i] + 1));
        s->npoly = exe_u8(s->hdr + 0xc);
        s->wide = (h[0] >> (8 * k)) & 8;
        build_csd(s);
        s->present = true;
    }
    free(p);
    m->loaded = m->sub[0].present || m->sub[1].present;
    return m->loaded ? m : NULL;
}

void model_free_all(void)
{
    for (int i = 0; i < NDESC; i++) {
        model *m = g_models[i];
        if (!m) continue;
        for (int k = 0; k < 2; k++) { free(m->sub[k].v); free(m->sub[k].link); free(m->sub[k].dig); free(m->sub[k].hv); }
        free(m);
        g_models[i] = NULL;
    }
}
