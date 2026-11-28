/* Exact ports of the engine's small geometry helpers that gameplay code (weapons, AI) needs with
 * the original's 16/32-bit arithmetic. Angles are 1/8 degree (0..2879), positions raw s32
 * (file units << 8, y = altitude). Verified against the original under emulation
 * (tests/weapons/run.sh). */
#ifndef SU_GEOM_H
#define SU_GEOM_H
#include <stdbool.h>
#include <stdint.h>

/* atan2_angle 1ec0:5b56 (x1, y1, x2, y2), table 3ab9:0003: the angle of (x1-x2, y1-y2) measured
 * from +x towards +y, 0..2879 */
int geom_atan2(int16_t x1, int16_t y1, int16_t x2, int16_t y2);
/* isqrt32 1ec0:7a8d: 16.16 square root of a u32 */
uint32_t geom_isqrt(uint32_t n);
/* rotate2d 1ec0:79f5 (angle, &centre (0,0), &pt) */
void geom_rotate2d(int angle, int16_t *x, int16_t *y);
/* angle_norm 1ec0:49c0 */
int16_t geom_angle_norm(int a);
/* FUN_1068_2cb1 (step, target, cur): turn cur toward target the short way by at most step */
int16_t geom_angle_approach(int16_t step, int16_t target, int16_t cur);
/* maybe_heading_pitch_between 1ec0:7b6b: heading (atan2(dx, dz) - 90 deg, 0 = +z) and pitch of
 * to - from */
void geom_heading_pitch(const int32_t to[3], const int32_t from[3], int16_t *heading, int16_t *pitch);
/* maybe_add_heading_vector 2d2c:000c (dist, pitch, heading, pos): pos += dist along the
 * direction (only for dist > 0) */
void geom_add_heading(int32_t pos[3], int32_t dist, int16_t pitch, int16_t heading);
/* dist_xz 1068:97ac: |dx| + |dz| (raw, 32-bit) */
int32_t geom_dist_xz(const int32_t a[3], const int32_t b[3]);
/* matrix_mul_vec 1ec0:af51: Q14 3x3 matrix (rows, rmat_from_angles) times the high words of a
 * long vector, each component << 2 */
void geom_mat_mul_long(const int16_t m[9], int32_t v[3]);
/* muldiv 2cc5:01b6: a * b / c (16-bit result) */
int16_t geom_muldiv(int16_t a, int16_t b, int16_t c);

#endif
