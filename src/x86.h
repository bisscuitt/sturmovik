/* Minimal 16-bit real-mode x86 (8086/80186 integer subset) interpreter.
 *
 * Used to run the original sound drivers (*DRIVE.DRV, loaded from the user's own game
 * archives) exactly as the game does: see src/sound.c and docs/re/subsystems.md section 9.
 * 1 MiB flat memory, no protected mode, no FPU, no interrupts other than INT n being
 * reported to the host.  Port I/O goes to host callbacks.
 *
 * Also runs the mission overlays (src/overlay.c): the memchk/opcount/trace hooks give that user
 * its strict memory map, coverage statistics and instruction trace.  Unknown opcodes stop the run
 * (error 1) rather than being guessed at. */
#ifndef SU_X86_H
#define SU_X86_H
#include <stdbool.h>
#include <stdint.h>

enum { X86_AX, X86_CX, X86_DX, X86_BX, X86_SP, X86_BP, X86_SI, X86_DI };
enum { X86_ES, X86_CS, X86_SS, X86_DS };

#define X86_MEM_SIZE 0x110000u /* 1 MiB + HMA wrap slack */

typedef struct x86 {
    uint16_t r[8];
    uint16_t s[4];
    uint16_t ip, flags;
    uint8_t *mem;
    void *user;
    uint8_t (*in)(void *user, uint16_t port);
    void (*out)(void *user, uint16_t port, uint8_t v);
    bool (*intr)(void *user, struct x86 *cpu, uint8_t n); /* INT n; return false = unhandled */
    /* optional host hooks (all may be NULL) */
    bool (*memchk)(void *user, uint32_t lin, bool write); /* return false to refuse the access (error 5) */
    unsigned long *opcount;                                /* [256]: executed opcode histogram */
    void (*trace)(void *user, const struct x86 *cpu, uint16_t cs, uint16_t ip, uint8_t op); /* before each insn */
    uint64_t insns;
    int error; /* 0 ok, 1 bad opcode, 2 halted, 3 step limit, 4 unhandled int, 5 memory access refused by memchk */
    uint32_t error_at; /* linear address of the faulting instruction */
} x86;

bool x86_init(x86 *c);
void x86_free(x86 *c);

/* Far call cs:ip with the given words pushed (args[0] pushed last, i.e. at [sp+4] on entry,
 * like a C far call).  Runs until the callee returns to the sentinel.  Returns AX, or -1 on
 * error (c->error says why). */
int32_t x86_farcall(x86 *c, uint16_t cs, uint16_t ip, const uint16_t *args, int nargs, uint64_t max_insns);

static inline uint32_t x86_lin(uint16_t seg, uint16_t off) { return ((uint32_t)seg << 4) + off; }

#endif
