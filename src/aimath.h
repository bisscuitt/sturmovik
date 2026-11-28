/* Engine math used by the AI (seg 1ec0 / 2d2c / 2e1c), exact ports (tests/ai compares them with
 * the original under emulation). Angles are 1/8 degree (0..2879), positions raw s32 (units << 8). */
#ifndef SU_AIMATH_H
#define SU_AIMATH_H
#include <stdint.h>

/* sin_q14 1ec0:788e / cos_q14 78db including out-of-range arguments */
int16_t am_sin(int16_t a);
int16_t am_cos(int16_t a);
/* angle_norm 1ec0:49c0 (16-bit) */
int16_t am_norm(int16_t a);
/* atan2_angle 1ec0:5b56 (x1, y1, x2, y2) with the table 3ab9:0003 */
int16_t am_atan2(int16_t x1, int16_t y1, int16_t x2, int16_t y2);
/* bearing_between 1ec0:7afc: heading from (fx, fz) to (tx, tz) */
int16_t am_bearing(int32_t fx, int32_t fz, int32_t tx, int32_t tz);
/* maybe_pitch_between 1ec0:7c35: pitch from f to t */
int16_t am_pitch(const int32_t f[3], const int32_t t[3]);
/* isqrt32 1ec0:7a8d (returns the DX result) */
uint16_t am_isqrt(uint32_t v);
/* rotate2d 1ec0:79f5 about (0, 0) */
void am_rotate(int16_t angle, int16_t *px, int16_t *py);
/* angle_approach 1068:2cb1 (current, target, max step) */
int16_t am_approach(int16_t cur, int16_t target, int16_t step);
/* maybe_add_heading_vector 2d2c:000c: pos += dist along (yaw, pitch) */
void am_move(int32_t pos[3], int32_t dist, int16_t pitch, int16_t yaw);
/* dist_xz 1068:97ac (Manhattan, raw) */
int32_t am_dist_xz(int32_t ax, int32_t az, int32_t bx, int32_t bz);

/* obstacle lists of seg 2e1c (maybe_build_cell_neighbor_lists 0008 over the world grid) and
 * maybe_query_obstacle_height 033d. Objects: id, descriptor, x, y, z per grid cell (5x5). */
typedef struct {
    uint16_t desc;
    int32_t x, y, z;
} am_obstacle;
void am_obstacles_build(int gw, int gh, const am_obstacle *const *cells, const int *ncell);
void am_obstacles_free(void);
uint16_t am_obstacle_height(int32_t x, int32_t z);

#endif
