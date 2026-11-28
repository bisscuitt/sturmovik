/* Enemy/friendly AI: port of the brain scheduler and behaviours of seg 1068 (docs/re/ai.md).
 *
 *   ai_scheduler_tick 4634, ai_think 472a (states 0..0x16), ai_behaviour 51e0 (events, per-object
 *   scripts), the weapon engagement 6d20 (search 66b2, lock 6ab6, fire), the flight / driving
 *   helpers 5a3c..7474, player_detection_update a13f, enemy_intercept_dispatch a360, the wake
 *   calls of the renderer (ai_wake_object 454a), the player's falling wreck (9862 / 98e1).
 *
 * Objects are mission ids (g_mis.obj index + 1, 1 = the player). The object header (desc, flags,
 * x/y/z, yaw/pitch/roll) is the renderer object (robj, g_game.objmap[id]); each brain object has a
 * 0x2b-byte brain in the original layout (ai_brain()). Fields that hold object or brain pointers
 * in the original hold object ids here. */
#ifndef SU_AI_H
#define SU_AI_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "render.h"

#define AI_BRAIN_SIZE 0x2b

/* Per-frame inputs (DS globals the AI reads that belong to other stages). */
typedef struct {
    uint32_t clock;          /* DS:e67f (1/256 s) */
    uint16_t clock_sec;      /* DS:e67d */
    int16_t frame_dt;        /* DS:e67b */
    int view_mode;           /* DS:d970 */
    uint16_t target;         /* DS:0118 */
    uint16_t target_prev;    /* DS:011a (the viewed object of views 7/8) */
    int32_t cam_x, cam_z;    /* DS:de46 / de4e */
    bool jammer_a, jammer_b; /* DS:e5f9 / e5fa */
    uint16_t flare_until;    /* DS:e623 (drop_flare: clock_sec + 10) */
    uint16_t chaff_until;    /* DS:e629 (drop_chaff) */
    int32_t player_speed;    /* player brain +0x1a (FM, fm_t.brain_speed) */
    int detail;              /* DS:e666 */
    int weather;             /* DS:e669 */
} ai_env;
extern ai_env g_ai_env;

/* DS:e60a player inside the mission's 0x88 rectangle (player_detection_update); feeds
 * mission_evaluate_end */
extern bool g_ai_player_detected;
/* DS:0118 / 011a cleared by the intercept spawn when it reuses the object */
extern bool g_ai_target_cleared, g_ai_target_prev_cleared;

/* Build the brains from g_mis after the world is built: objects[id] = renderer object (NULL for
 * none), ids 1..nobj. Runs the loader's first ai_behaviour pass (ai_kill_object(0, 0, brain) of
 * load_scenario_file / populate) and the wake list sort (443e). gw/gh/cells: the world grid for the
 * obstacle lists of seg 2e1c. */
bool ai_init(robj **objects, int nobj, const rworld *w);
void ai_free(void);
/* the renderer world was rebuilt (detail change): new object pointers */
void ai_rebind(robj **objects, const rworld *w);

/* per frame, in game_main order */
void ai_scheduler_tick(void);       /* 1068:4634 */
void ai_detection_update(void);     /* 1068:a13f */
void ai_intercept_dispatch(void);   /* 1068:a360 */
/* the renderer drew this object in the main view (1ec0:42ff / 6dfc -> ai_wake_object 454a) */
void ai_wake_object(uint16_t id);
void ai_wake_robj(const robj *o);

/* ai_kill_object 1068:516c (brain, event, delay): event 4 hit, 5 destroyed (-> falling wreck,
 * state 7), 0 re-run the script */
void ai_kill_object(uint16_t id, int event, int delay);

/* player_crash_begin 1068:9862 brain part: the player's brain enters the wreck state 7 (smoke:
 * the caller's argument, smoke puffs every 0.5 s; speed: the brain speed, 0 after an FM crash
 * (2e81:01ed), the flying speed when shot down) */
void ai_player_crash_begin(bool smoke, int32_t speed);
/* the FM's speed in the player's brain (+0x1a, 24.8), every frame while flying */
void ai_set_player_speed(int32_t speed);
/* player_wreck_update 1068:98e1: one ai_think of the player's wreck (state 7) */
void ai_player_wreck_update(void);

/* one line per brain (SU_AI_TRACE) */
void ai_debug_dump(FILE *f, uint32_t frame);

/* accessors (tests, cockpit/sound inputs) */
uint8_t *ai_brain(uint16_t id);      /* NULL if the object has no brain */
uint16_t ai_wake_list(void);         /* DS:e345 head */
int ai_state(uint16_t id);
/* the original's object offset of an id (used for a stray read; tests set their layout) */
extern uint16_t (*g_ai_obj_off)(uint16_t id);
/* line of sight 32e6:014e for the AI (exclude = the looker); NULL = always clear */
extern int (*g_ai_segment)(const int32_t p0[3], const int32_t p1[3], uint16_t exclude);
/* FUN_1068_a2fe: an enemy object was attacked at pos (alert and detection roll) */
void ai_enemy_attacked(const int32_t pos[3]);
/* hook: called after the AI stored an object (position / angles / flags may have changed) */
extern void (*g_ai_on_store)(uint16_t id);

#ifdef AI_TEST
/* test access: the working copy DS:e340..e3bf and single routines */
uint8_t *ai_test_ds(void);
void ai_test_load(uint16_t id);
void ai_test_store(uint16_t id);
void ai_test_think(void);
void ai_test_behaviour(int ev);
uint16_t ai_test_dt(void);
uint16_t ai_test_delay(void);
void ai_test_set_wake_list(uint16_t head);
void ai_test_setup(robj **objects, int nobj);
void ai_test_set_brain(uint16_t id, const uint8_t *b);
int ai_test_add_script(const uint8_t *b, int len);
void ai_test_set_globals(int alertness, const uint8_t det_player[3], const uint8_t det_other[3], bool e35f);
void ai_test_set_detection(bool alert, bool tracked, const int32_t last[3], uint16_t next_det, uint16_t next_icpt);
int ai_test_alertness(void);
int ai_test_script_len(int idx);
const uint8_t *ai_test_script(int idx);
int ai_test_airfield_scripts(void); /* returns the first script index */
#endif

#endif
