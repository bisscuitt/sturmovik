/* Player damage: FUN_1068_d884 (reset), player_take_hit 1068:d901, damage_effects_tick 1068:dcbf.
 *
 * State (DS): e7e0[0x1e] damage bytes (g_damage, cockpit.h), e7fe hit count (debrief damage
 * level), e800 repair cost, ba2a accumulated damage (max DS:339a[tier]), ba26 engine-stop time
 * after an oil leak, ba32 next stick-jitter change, ba36 wound death time, e80b control authority %,
 * d961..d96b stick limits / e807 e809 stick offsets (fm_t stick_lim / trim_x/y).
 * A hit picks a system from the weighted table DS:[336c] (30 entries {weight, flags: bits 0-1 max
 * hits, 0x80 needs >= 40 damage (and counts double), 0x40 only <= 50}); the system index then
 * switches (jump table 1068:dc00): 0..4 / 12..17 stations 6..10 / 0..5 (destroyed on the second
 * hit), 5 HUD, 6 instruments, 18/19 engines, 20 oil, 21/22 hydraulics, 23 stick jitter, 25 jammers,
 * 27 flares, 28 chaff, 29 pilot wounded (windscreen hole; death timer). */
#ifndef SU_DAMAGE_H
#define SU_DAMAGE_H
#include <stdint.h>

#include "game.h"

void damage_reset(game_t *g);              /* FUN_1068_d884 (mission start) */
void damage_player_hit(game_t *g, int dmg); /* player_take_hit 1068:d901 */
void damage_tick(game_t *g);               /* damage_effects_tick 1068:dcbf (game loop) */
void damage_results(void);                 /* end of mission: g_career damage / cost / wounds */

/* tests/weapons */
void damage_test_set(int16_t total, uint16_t jitter_next, uint16_t wound_death);
void damage_test_get(int32_t out[5]); /* hits, cost, total, jitter_next, wound_death */

#endif
