/* Fixed-point trig as in the original engine (seg 1ec0): angles in 1/8 degree (2880 per turn),
 * Q14 sine/cosine from the quarter-wave table at 3af9:0005 (721 words, read from SU25.EXE). */
#ifndef SU_FIXMATH_H
#define SU_FIXMATH_H
#include <stdint.h>

#define ANG_FULL 2880
#define ANG_HALF 1440
#define ANG_QUARTER 720

int fx_init(void); /* copy the table out of g_exe; 0 on success */

/* sin_q14 1ec0:788e / cos_q14 78db: argument 0..2879 (no wrap in sin; cos wraps once). */
int16_t fx_sin(int a);
int16_t fx_cos(int a);
/* angle_norm 1ec0:49c0: wrap into 0..2879 */
int fx_angle_norm(int a);

#endif
