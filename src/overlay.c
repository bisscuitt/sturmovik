/* Mission overlays: the native 8086 code blob of each mission (see overlay.h).
 *
 * The code runs on the shared 8086 core in x86.c (the same one that runs the sound drivers); this
 * file only lays out the memory map and the call frame. sturmovik --overlay-test runs every entry
 * of every mission over all argument values and prints the opcode coverage. The overlays are
 * supposed to be self-contained, so an unknown opcode or an access outside the four segments
 * below stops the run loudly: it means the interpreter, not the data, is wrong. */
#include "overlay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "x86.h"

enum { SEG_BLOB = 0x1000, SEG_GAME = 0x2000, SEG_DST = 0x3000, SEG_STACK = 0x4000 };
#define MAX_STEPS 2000000

struct overlay {
    x86 cpu;
    size_t len;
};

static unsigned long g_opcount[256];
static bool g_trace;

const unsigned long *overlay_opcode_counts(void) { return g_opcount; }
void overlay_set_trace(bool on) { g_trace = on; }

/* the memory map: blob, DST and stack are read/write; the game's DGROUP is read-only */
static bool memchk(void *user, uint32_t lin, bool write)
{
    (void)user;
    switch (lin >> 4 & 0xf000) {
    case SEG_BLOB: case SEG_DST: case SEG_STACK: return true;
    case SEG_GAME: return !write;
    default: return false;
    }
}

static void trace(void *user, const x86 *c, uint16_t cs, uint16_t ip, uint8_t op)
{
    (void)user;
    if (g_trace)
        fprintf(stderr, "%04x:%04x %02x  ax=%04x bx=%04x cx=%04x dx=%04x si=%04x di=%04x sp=%04x bp=%04x\n", cs, ip, op,
                c->r[X86_AX], c->r[X86_BX], c->r[X86_CX], c->r[X86_DX], c->r[X86_SI], c->r[X86_DI], c->r[X86_SP],
                c->r[X86_BP]);
}

#define BLOB(o) ((o)->cpu.mem + ((uint32_t)SEG_BLOB << 4))
#define GAME(o) ((o)->cpu.mem + ((uint32_t)SEG_GAME << 4))
#define DST(o) ((o)->cpu.mem + ((uint32_t)SEG_DST << 4))

overlay *overlay_create(const uint8_t *blob, size_t len)
{
    if (!blob || len < 10 || len > 0x10000) return NULL;
    overlay *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    if (!x86_init(&o->cpu)) {
        free(o);
        return NULL;
    }
    o->cpu.memchk = memchk;
    o->cpu.opcount = g_opcount;
    o->cpu.trace = trace;
    memcpy(BLOB(o), blob, len);
    o->len = len;
    return o;
}

void overlay_destroy(overlay *o)
{
    if (!o) return;
    x86_free(&o->cpu);
    free(o);
}

const uint8_t *overlay_state(const overlay *o, size_t *len)
{
    if (len) *len = o->len > 8 ? o->len - 8 : 0;
    return BLOB(o) + 8;
}

/* far call entry k with the given cdecl word arguments (left to right) */
static bool call_entry(overlay *o, int k, const uint16_t *args, int nargs, uint16_t *ax)
{
    x86 *c = &o->cpu;
    const uint8_t *blob = BLOB(o);
    uint16_t ip = (uint16_t)(blob[2 * k] | blob[2 * k + 1] << 8);
    if (ip < 8 || ip >= o->len) {
        fprintf(stderr, "overlay: entry %d offset %#x outside the blob\n", k, ip);
        return false;
    }
    memset(c->r, 0, sizeof c->r);
    c->flags = 2;
    c->s[X86_ES] = SEG_GAME;
    c->s[X86_DS] = SEG_GAME; /* the entries save DS (game DGROUP) to cs:[8] and then set DS = CS */
    c->s[X86_SS] = SEG_STACK;
    c->r[X86_SP] = 0xfff0;
    c->r[X86_BP] = 0xfff0;
    int32_t r = x86_farcall(c, SEG_BLOB, ip, args, nargs, MAX_STEPS);
    if (r < 0 && c->error) {
        static const char *const why[] = {"", "unknown opcode", "halted", "does not return", "unhandled interrupt",
                                           "memory access outside the overlay's segments (or a write to the game's DS)"};
        fprintf(stderr, "overlay: entry %d: %s at %04x:%04x\n", k, c->error < 6 ? why[c->error] : "error",
                c->s[X86_CS], (unsigned)(c->error_at - ((uint32_t)c->s[X86_CS] << 4)) & 0xffff);
        return false;
    }
    if (c->r[X86_SP] != 0xfff0 || c->s[X86_DS] != SEG_GAME) {
        fprintf(stderr, "overlay: entry %d returned with SP %#x (want 0xfff0), DS %#x\n", k, c->r[X86_SP], c->s[X86_DS]);
        return false;
    }
    if (ax) *ax = (uint16_t)r;
    return true;
}

#define GAME_SLOTS 0xe3c6
#define GAME_NAMES 0xe3d0

bool overlay_briefing(overlay *o, char dst[OVL_TEXT_SIZE], const uint16_t slots[5], const uint8_t names[5],
                      int variant, int rnd, int year)
{
    for (int i = 0; i < 5; i++) {
        GAME(o)[GAME_SLOTS + 2 * i] = (uint8_t)slots[i];
        GAME(o)[GAME_SLOTS + 2 * i + 1] = (uint8_t)(slots[i] >> 8);
        GAME(o)[GAME_NAMES + i] = names[i];
    }
    memset(DST(o), 0, OVL_TEXT_SIZE);
    uint16_t a[6] = {0, SEG_DST, GAME_SLOTS, (uint16_t)variant, (uint16_t)rnd, (uint16_t)year};
    bool ok = call_entry(o, 0, a, 6, NULL);
    memcpy(dst, DST(o), OVL_TEXT_SIZE);
    return ok;
}

bool overlay_kill(overlay *o, int target_index)
{
    uint16_t a[1] = {(uint16_t)target_index};
    return call_entry(o, 1, a, 1, NULL);
}

bool overlay_event(overlay *o, int code)
{
    uint16_t a[1] = {(uint16_t)code};
    return call_entry(o, 2, a, 1, NULL);
}

bool overlay_debrief(overlay *o, char dst[OVL_TEXT_SIZE], int landing, int year, int16_t *score)
{
    memset(DST(o), 0, OVL_TEXT_SIZE);
    uint16_t a[4] = {0, SEG_DST, (uint16_t)landing, (uint16_t)year}, ax = 0;
    bool ok = call_entry(o, 3, a, 4, &ax);
    memcpy(dst, DST(o), OVL_TEXT_SIZE);
    if (score) *score = (int16_t)ax;
    return ok;
}
