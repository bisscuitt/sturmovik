/* What the AI needs from the weapons / effects stage (docs/re/ai.md "Interface to weapons").
 *
 * The AI port (src/ai.c) calls these at the points where the original calls into the weapons,
 * effects and scoring code. ai_ext_stub.c has do-nothing stand-ins (weak symbols) until the
 * weapons branch provides the real ones (launch_weapon 1068:2334 and the projectile code,
 * spawn_explosion 389f, smoke 99ce, craters 38bf:036d, maybe_score_ground_kill b02b, the threat
 * counters af2c/af62/afad). Object ids are mission ids (g_mis.obj index + 1; 1 = player). */
#ifndef SU_AI_EXT_H
#define SU_AI_EXT_H
#include <stdbool.h>
#include <stdint.h>

/* launch_weapon 1068:2334 (target, pitch, heading, &pos, speed, launcher, def): a projectile of
 * weapon definition `def` (DS offset) from `pos` (raw) with the launcher's speed (brain +0x1a,
 * 24.8; 0 for ground launchers), heading and pitch (1/8 deg). Guided weapons (def +0x21) home on
 * `target`; when target is the player the projectile counts in DS:e673[def+6] (aedc) and is
 * removed through threat_missile_gone (aefe). Returns false if the pool (10) is full; the AI
 * ignores the result (ammo is spent either way). */
bool ai_ext_launch(uint16_t def, uint16_t launcher, uint16_t target, const int32_t pos[3], int32_t speed,
                   int16_t heading, int16_t pitch);
/* threat counters for the player (cockpit RWR lamps / sound warnings):
 * af2c (+1) / af62 (-1): DS:e66b[def+6] tracking radars; afad: DS:e64c[def+0] = 1 for 3 s
 * (DS:b6b6[def+0] = clock_sec + 3). The AI makes the "target is the player" checks. */
void ai_ext_threat_lock(uint16_t def, int delta);
void ai_ext_threat_illuminate(uint16_t def);
/* DS:e66b[seeker] (locks) and DS:e64c[seeker] (illuminated) as read by player_detection_update */
int ai_ext_threat_locks(int seeker);
bool ai_ext_threat_illuminated(int seeker);
/* spawn_explosion 1068:389f (pos, kind, flag, source object) */
void ai_ext_explosion(const int32_t pos[3], int kind, int flag, uint16_t obj);
/* spawn_smoke_puff 1068:99ce (pos, kind) */
void ai_ext_smoke(const int32_t pos[3], int kind);
/* maybe_effect_spawn 38bf:036d (x, z): ground scar / crater (only with detail >= 1 for wrecks) */
void ai_ext_crater(int32_t x, int32_t z);
/* maybe_score_ground_kill 1068:b02b: a ground object destroyed by a script (op 0xee): wreck model
 * and score */
void ai_ext_ground_kill(uint16_t obj);
/* hud_message_4s 1068:b849 */
void ai_ext_message(const char *text);
/* the view subject's launch sound (3402:044c -> 03d5) for view 7/8 */
void ai_ext_launch_sound(uint16_t def);
/* sfx 0 / 1 / 9 (touchdown seen from view 7/8, wreck impact) */
void ai_ext_sfx(int id);
/* game_clock_tick: expire the 3 s illuminations */
void ai_ext_clock_tick(uint16_t clock_sec);

#endif
