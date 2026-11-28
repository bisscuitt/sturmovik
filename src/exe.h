/* Access to the original SU25.EXE: EXEPACK unpack in memory (port of tools/unexepack.py).
 * The game's face tables, draw trees, model descriptors and trig tables live in the EXE's
 * data segments; the engine reads them from the user's own copy at runtime. */
#ifndef SU_EXE_H
#define SU_EXE_H
#include <stddef.h>
#include <stdint.h>

/* Image = the load module (relocations not applied). Ghidra seg S maps to image offset
 * (S - 0x1000) * 16; DGROUP (Ghidra 41d7) is at image offset EXE_DS. */
#define EXE_DS 0x31d70u

typedef struct {
    uint8_t *img;
    size_t len;
} exe_image;

extern exe_image g_exe;

/* Load <dir>/SU25.EXE (packed or unpacked). Returns 0 on success. */
int exe_load(const char *gamedir);
void exe_free(void);

static inline uint32_t exe_lin(uint16_t ghidra_seg, uint16_t off) { return (uint32_t)(ghidra_seg - 0x1000) * 16u + off; }
static inline uint8_t exe_u8(uint32_t a) { return a < g_exe.len ? g_exe.img[a] : 0; }
static inline uint16_t exe_u16(uint32_t a) { return (uint16_t)(exe_u8(a) | exe_u8(a + 1) << 8); }
static inline int16_t exe_s16(uint32_t a) { return (int16_t)exe_u16(a); }
static inline uint32_t exe_u32(uint32_t a) { return exe_u16(a) | (uint32_t)exe_u16(a + 2) << 16; }
static inline uint32_t exe_dsa(uint16_t dsoff) { return EXE_DS + dsoff; }

#endif
