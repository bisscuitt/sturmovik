/* Weapons, projectiles, targeting, countermeasures, explosions, smoke and kill scoring: ports of
 * seg 1068 (docs/re/subsystems.md sec. 6 "Weapons"):
 *
 *   projectile_pool_init 22c6 .. projectile_update 24d7 (10 records DS:b2c4, 0x1b bytes), the seeker
 *   helpers 27f4 / 28a8 / maybe_weapon_hit_probability 28f2 / 2a90 / guidance 2b61, targeting
 *   target_designate_cb 2d2f .. target_pick_next 32a3, weapon_select 334a/3358/339a, fire_weapon 33dd,
 *   jammer_break_locks 3652, decoy_missiles 36a2, explosions 3816..3c27 (9 records DS:b3d1), weapon_can_lock
 *   6ab6, decoys 91f2..9695, jammers 96d8/96fc, smoke puffs 9968..9c17 (14 records DS:b5e8) and emitters
 *   9ce4..9dc4, projectile_detonate a759, the threat counters aedc..aff6, maybe_score_ground_kill b02b,
 *   craters (maybe_effect_spawn 38bf:036d, 5 objects of the template DS:34b6).
 *
 * Objects are the game's mission objects (id = g_mis index + 1; the player is id 1) and the pool
 * objects this module adds to the renderer's world (projectiles, explosions, smoke, decoys, craters).
 * Positions/angles are read from and written to the renderer copies (g_game.objmap[id]), the runtime
 * flags of mission objects live in collide.c (collide_flags), the class in g_mis.obj[].cls. */
#ifndef SU_WEAPONS_H
#define SU_WEAPONS_H
#include <stdbool.h>
#include <stdint.h>

#include "game.h"

/* ---- game loop (game.c) ---- */
void weapons_world_add(game_t *g);   /* pools, at the place game_main creates them (before rworld_build) */
void weapons_world_built(game_t *g); /* after rworld_build: object handles */
void weapons_mission_start(game_t *g); /* per-mission state (mission_init 1068:aad5 parts, d884, ad42) */
void weapons_mission_end(game_t *g); /* copies the results into g_career (damage, kills, wounds) */
void weapons_fire(game_t *g);        /* Space: fire_weapon 1068:33dd */
void weapons_select(int dir);        /* q/w: weapon_select_prev/next 1068:3358/339a */
void weapons_flare(game_t *g);       /* d: drop_flare 1068:9651 */
void weapons_chaff(game_t *g);       /* f: drop_chaff 1068:9695 */
void weapons_jammer(game_t *g, int which); /* r (0) / e (1): toggle_jammer_a/b 96fc/96d8 */
void weapons_update_signature(game_t *g);  /* maybe_update_player_signature 9720 (stub: AI owns e411) */
void weapons_frame_projectiles(game_t *g); /* after the present: projectiles 24a4, explosions 39fd, smoke 9aeb */
void weapons_frame_late(game_t *g);  /* after eject_update: smoke emitters 9dc4, decoys 93da */
void weapons_player_explode(game_t *g);    /* player_explode 1068:3816 */
void weapons_player_crater(game_t *g);     /* maybe_effect_spawn at the player (player_death_finalize) */
/* render hooks: the main view sets DS:0114 (cockpit view) for target_designate_cb */
void weapons_render_begin(game_t *g, bool designate);
void weapons_render_end(void);
/* views 6/7/8 camera (game_main 1068:0fd6..11b1): true if it handled the view */
bool weapons_camera(game_t *g, rcamera *c, int *yaw, int *pitch, int *roll, int *zoom_bias);
/* the object hidden in view 8 (target cockpit), NULL otherwise */
robj *weapons_view_hidden(game_t *g);
int weapons_hit_prob(void);          /* DS:e6df: -1, or 0..100 for the locked target */
/* DS:e623 / e629: clock_sec + 10 after the last flare / chaff release (AI seekers read them) */
uint16_t weapons_flare_until(void);
uint16_t weapons_chaff_until(void);

/* ---- API for the AI (and anything else that fires at things) ---- */

/* launch_weapon 1068:2334: a projectile of weapon definition `def` (DS offset, see the tables in
 * docs/re/subsystems.md) from `launcher` (mission id) at pos (raw) with heading/pitch (1/8 deg),
 * launch speed = max(def +0x1a << 8, speed) where speed is the launcher brain +0x1a (24.8 units per
 * tick), guided weapons home on `target` (mission id, 0 = none). Missiles at the player raise the
 * DS:e673 counters (cockpit lamps, sound) until they are gone. Returns false if all 10 projectile
 * records are in use. The caller plays sound_weapon_fired() if it wants the sound (fire_weapon
 * does; ai_vehicle_move 6d20 only for the subject of views 7/8). */
bool weapons_launch(uint16_t def, uint16_t launcher, int32_t speed, const int32_t pos[3], int heading,
                    int pitch, uint16_t target);
/* weapon_can_lock 1068:6ab6 (aspect test, target, launcher, def) */
bool weapons_can_lock(bool aspect, uint16_t target, uint16_t launcher, uint16_t def);
/* maybe_weapon_hit_probability 1068:28f2 (target, launcher, def): 0..~0x1ff (the HUD shows *25/64) */
int weapons_hit_probability(uint16_t target, uint16_t launcher, uint16_t def);
/* threat counters: FUN_1068_af2c / af62 (a launcher with this weapon starts / stops tracking the
 * player: DS:e66b[seeker]), afad (radar illumination lamp DS:e64c for 3 s). The callers check
 * "brain target == player and state 2/3" like the original. */
void weapons_threat_lock(uint16_t def, int delta);
void weapons_threat_illuminate(uint16_t def);
/* spawn_explosion 1068:389f (big: 1 = missile/bomb fireball, 0 = small flash; smoke: a smoke
 * emitter starts when it ends) */
void weapons_explosion(const int32_t pos[3], bool smoke, bool big);
/* spawn_smoke_puff 1068:99ce (pos, kind): smoke trails of the AI wrecks (state 7: 1, state 0x16: 2) */
void weapons_puff(const int32_t pos[3], int type);
/* crater/rubble at x,z (maybe_effect_spawn 38bf:036d) */
void weapons_crater(int32_t x, int32_t z);
/* maybe_score_ground_kill 1068:b02b: the object becomes its wreck (DS:1df2 {model, wreck} pairs,
 * default 0x52c6 rubble), class 0x1d74, flags & 0x4aff (no longer collidable/targetable), lock
 * counters released. ai_behaviour calls it when a shot-down aircraft hits the ground. */
void weapons_object_wrecked(uint16_t id);
/* hit points (brain +4, class +0xb at creation); 0 = indestructible */
uint8_t weapons_object_hp(uint16_t id);

/* hooks the AI installs (all optional) */
typedef struct {
    /* ai_kill_object(0, how, brain) 1068:516c for objects whose class has an AI brain (+0x16 & 4):
     * how 4 = hit by a projectile (each hit), 5 = destroyed while airborne (an aircraft/helicopter
     * starts falling; the AI then calls weapons_object_wrecked when it lands). Without the hook
     * a destroyed airborne object is wrecked in place. */
    void (*ai_kill)(uint16_t id, int how);
    /* FUN_1068_a2fe: an enemy (class +0x16 & 2) was destroyed at pos: alert level DS:e62a and the
     * player-detection roll (state of player_detection_update a13f) */
    void (*enemy_killed)(const int32_t pos[3]);
} weapons_ai_hooks;
extern weapons_ai_hooks g_weapons_ai;

/* pure cores (tests/weapons compares them with the original under emulation) */
int wpn_hit_prob_core(const int32_t lp[3], const int32_t tp[3], uint16_t cls, uint16_t def, bool launcher_player, int tier,
                      bool jam_a, bool jam_b, const uint8_t eff_p[4], const uint8_t eff_e[4]);
bool wpn_can_lock_core(bool aspect, const int32_t lp[3], const int32_t tp[3], uint16_t cls, uint16_t def,
                       bool launcher_player, bool target_player, int tier, bool jam_a, bool jam_b, const uint8_t eff_p[4],
                       const uint8_t eff_e[4]);
void wpn_guide_core(int dt, uint16_t def, const int32_t pos[3], int16_t *yaw, int16_t *pitch, const int32_t target[3]);
void wpn_seeker_eff(int year, int tod, uint8_t eff_p[4], uint8_t eff_e[4]);

/* rwr_contact_add's projectile record (37f0) for the RWR colour: 1 locked (target == first
 * target, set), 0 not, -1 not a projectile */
int weapons_proj_locked(const robj *o);

#endif
