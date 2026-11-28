#include "rng.h"

#include <stdlib.h>

static uint16_t g_seed = 1;
static int g_picks[256];
static int g_npicks, g_pos;
static unsigned long g_calls;

unsigned long rng_calls(void) { return g_calls; }

void rng_seed(uint16_t seed) { g_seed = seed ? seed : 1; }
uint16_t rng_get_seed(void) { return g_seed; }

void rng_script(const char *s)
{
    g_npicks = g_pos = 0;
    while (s && *s && g_npicks < 256) {
        char *e;
        g_picks[g_npicks++] = (int)strtol(s, &e, 0);
        s = (*e == ',') ? e + 1 : e;
        if (e == s && *s != ',') break;
    }
}

static unsigned lfsr_bits(int n)
{
    unsigned r = 0;
    while (n-- > 0) {
        unsigned bit = g_seed & 1;
        g_seed >>= 1;
        if (bit) g_seed ^= 0xb400;
        r = r * 2 + bit;
    }
    return r;
}

unsigned rng_bits(int n)
{
    g_calls++;
    if (g_pos < g_npicks) return (unsigned)g_picks[g_pos++] & ((1u << n) - 1);
    return lfsr_bits(n);
}

unsigned rng_random(unsigned n)
{
    g_calls++;
    if (g_pos < g_npicks) {
        unsigned v = (unsigned)g_picks[g_pos++];
        return n ? v % n : 0;
    }
    if (n == 0) return 0;
    int k = 1;
    for (unsigned u = 2; u < n; u <<= 1) k++;
    unsigned v;
    do v = lfsr_bits(k);
    while (v >= n);
    return v;
}
