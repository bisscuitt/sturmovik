/* EALIB archive access (see docs/formats/ealib.md). */
#ifndef SU_EALIB_H
#define SU_EALIB_H
#include <stddef.h>
#include <stdint.h>

/* Open all SU25.0..SU25.9 archives in gamedir. Returns 0 on success. */
int ea_open(const char *gamedir);
void ea_close(void);

/* Load a file by name (case-insensitive). Returns malloc'd buffer, sets *len. NULL if missing. */
uint8_t *ea_load(const char *name, size_t *len);

/* Raw LZSS decode, exposed for tests. Returns bytes written. */
size_t ea_lzss(const uint8_t *src, size_t srclen, uint8_t *dst, size_t dstlen);

#endif
