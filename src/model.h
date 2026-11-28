/* 3D models: vertices from *.PNT + face records and draw trees from the EXE's data segments
 * (docs/formats/pnt.md). Face records and tree nodes are read in place from g_exe, exactly
 * like the original walks them; only the per-face runtime bytes (VGA colour, side cache) are
 * kept in our own arrays. */
#ifndef SU_MODEL_H
#define SU_MODEL_H
#include <stdbool.h>
#include <stdint.h>

#define MODEL_MAX_FACES 256
#define MODEL_MAX_VERTS 256

typedef struct {
    bool present;
    uint32_t base;           /* image offset of the segment the header's pointers are relative to */
    uint32_t hdr;            /* image offset of the model header */
    int nf, nv;
    uint8_t flags;           /* header +0xd */
    uint16_t root;           /* header +0xa: draw tree root (segment-relative) */
    int16_t (*v)[3];         /* nv PNT vertices (x, y, z) */
    uint8_t *link;           /* nv link bytes (0xff = absolute) */
    uint32_t face_at[MODEL_MAX_FACES];  /* image offset of each face record */
    uint8_t color[MODEL_MAX_FACES];     /* face colour: PNT VGA colour remapped like 1ec0:5a20 */
    int16_t ref[MODEL_MAX_FACES];       /* face index of each face's +1 reference (-1 = none) */
    int npoly;               /* header +0xc */
    bool wide;               /* PNT h0 byte k & 8: 32-bit compiled transform */
    int e069;                /* largest k <= 14 with 2^k <= max |coord| (-1 if all 0) */
    int8_t (*dig)[3][16];    /* per vertex, per axis CSD digits (codegen_to_csd + optimize) */
    float (*hv)[3];          /* modern pass: model-space vertices as the transform computes them
                              * (render_hd.c, made on first use) */
} msub;

typedef struct {
    uint16_t desc;           /* descriptor DS offset */
    char name[16];           /* lower-case, from descriptor +0x1e */
    uint8_t layer;           /* +0 */
    int8_t shift;            /* +0xc: world = PNT << shift */
    msub sub[2];             /* [0] = descriptor +0x12 (low), [1] = +0x14 (high) */
    bool loaded;
} model;

/* Load (or return cached) model for a descriptor DS offset. NULL if unavailable. */
model *model_get(uint16_t desc);
/* Descriptor DS offset for a PNT name (e.g. "SU25"), via the table at file 0x2E210. 0 if none. */
uint16_t model_desc_by_name(const char *name);
void model_free_all(void);

/* face index for a segment-relative face pointer, -1 if it is not a face of this sub-model */
int msub_face_index(const msub *s, uint16_t ptr);

#endif
