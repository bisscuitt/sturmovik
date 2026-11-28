/* PXPK pictures (docs/formats/pxpk.md). */
#ifndef SU_PIC_H
#define SU_PIC_H
#include <stdint.h>

typedef struct {
    int w, h;
    uint8_t *px; /* w*h palette indices (4/16-colour pictures are expanded to bytes) */
} picture;

/* Load from archives by name. Returns 0 on success. */
int pic_load(const char *name, picture *out);
void pic_free(picture *p);
/* Blit with optional transparent colour (-1 = opaque). */
void pic_blit(const picture *p, uint8_t *dst, int dst_w, int dst_h, int x, int y, int transparent);

#endif
