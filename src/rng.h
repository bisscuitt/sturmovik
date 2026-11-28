/* The game's RNG (1ec0:8f08 rand_bits, 8f5e random): a 16-bit Galois LFSR, taps 0xb400.
 * For screenshot tests, results can be scripted: each rng_random()/rng_bits() call consumes the
 * next scripted value instead (--picks a,b,c). */
#ifndef SU_RNG_H
#define SU_RNG_H
#include <stdint.h>

void rng_seed(uint16_t seed);
/* current LFSR state (DS:0796) */
uint16_t rng_get_seed(void);
/* n bits, MSB first, as rand_bits(n) */
unsigned rng_bits(int n);
/* uniform 0..n-1 by rejection, as random(n) */
unsigned rng_random(unsigned n);
/* comma separated values; consumed in call order before falling back to the LFSR */
void rng_script(const char *list);
/* number of rng_bits/rng_random calls so far (debugging --picks scripts) */
unsigned long rng_calls(void);

#endif
