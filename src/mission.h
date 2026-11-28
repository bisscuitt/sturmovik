/* Mission runtime: world + mission loader, the mission overlay hooks, end-of-mission evaluation
 * and scoring (docs/re/subsystems.md sec. 5 and 8, docs/formats/world.md, missions.md).
 *
 * Ports of: mission_init 1068:aad5 (the loading part), mission_load_world 1068:7e8e,
 * load_scenario_file 1068:81d2 and its helpers (location picks, slots 77c9, waypoints 7699,
 * markers 7e34, airfield labels 7a54, airbases 7d41, populate 904b/8ec1/8fa5),
 * mission_briefing 1068:7494 (text part), mission_notify_kill 762a / mission_notify_event 765e,
 * evaluate_mission_end 2f5e:0b48, score_mission 2f5e:0e2f and the decision part of
 * mission_debrief 1068:7529.
 *
 * Positions are kept as the game keeps them: raw s32 with 8 fraction bits (file units << 8),
 * y is the altitude. RNG calls are made in the game's order through rng.c (random(n),
 * rand_bits(n)), so --picks can reproduce a DOSBox capture. */
#ifndef SU_MISSION_H
#define SU_MISSION_H
#include <stdbool.h>
#include <stdint.h>

#include "overlay.h"

#define MIS_SLOTS 5          /* DS:e3c6[5] objects, DS:e3d0[5] names, DS:b466.. positions */
#define MIS_WAYPOINTS 4      /* DS:e3d7[4] (12 bytes), names DS:e407[4][16] */
#define MIS_MARKERS 5        /* far list DS:0e88, 0x2b-byte records (type 0x28 objects) */
#define MIS_AIRFIELDS 7      /* DS:e468[7], 0x31-byte records (type 0x0f objects) */
#define MIS_FRIENDS 5        /* DS:e353[5] brains (player + attr 0x87) */
#define MIS_NO_NAME 0xff

/* location of a world file: 11 bytes in the far table DS:0e78 {t, name, used, s32 x, s32 z} */
typedef struct {
    uint8_t type, name, used;
    int32_t x, z;
} mis_loc;

/* An object created by the loader (world_create_object 1068:4234 / world_add_object_auto
 * 1ec0:4c02 / descriptor_add_instance 1ec0:4c3c). id = index + 1 (0 = no object). */
typedef struct {
    uint8_t type;          /* object type byte of the stream (0xff: populated by 0x85) */
    uint16_t cls;          /* class record (DS offset), 0 for scenery */
    uint16_t desc;         /* model descriptor (DS offset) */
    int32_t x, y, z;       /* raw; y includes the descriptor's ground offset desc+0x28 */
    uint16_t heading;      /* 1/8 degree */
    bool global;           /* on the world's global (dynamic) list DS:00e2 */
    bool brain;            /* class+0x16 & 4: has a scheduled AI brain */
    bool objective;        /* attr 0x85: object flags |= 0x400 */
    uint8_t brain_flags;   /* attr 0x8a -> brain+5 |= 1, attr 0x8b -> |= 2 */
    bool friend_;          /* attr 0x87: brain registered in DS:e353 (1068:6688) */
    int8_t slot;           /* attr 0x86, -1 if none */
    int16_t group;         /* populated group (1068:8fa5 group_begin), -1 if none */
    uint8_t wake;          /* brain +0xa: rand_bits(4) from world_create_object */
    uint8_t brain_r12;     /* brain +0x12 (weapon timer): rand_bits(4) of maybe_ai_init_brain 4336 */
    uint16_t script_len;   /* attr 0x89: per-object AI script, slot references resolved (1068:8074) */
    const uint8_t *script; /* points into g_mis.scripts */
} mis_obj;

typedef struct {
    /* scenario.bin record */
    char file[16];
    int year;              /* DS:e668 campaign year 0..2 */
    int tier;              /* DS:e667 difficulty tier */
    /* world tables (load_scenario_file(0,1,"199N.w")) */
    mis_loc *loc;          /* DS:0e78 */
    int nloc;              /* DS:b4ae */
    int type_first[9], type_count[9]; /* DS:b4fa far ptrs, DS:b4e8 counts */
    char **names;          /* DS:0e7c string table */
    int nnames;            /* DS:b4ac */
    int32_t airbase[8][2]; /* DS:b4d0: type-6 locations (x, z) */
    int nairbase;          /* DS:b4ce */
    /* stream state and directives */
    char title[48];        /* 0x87 -> DS:e5de */
    int variants;          /* 0x84 n (0 = none) */
    int variant;           /* DS:b4a6 = random(n) */
    int variant3, variant3_count; /* 0x83: DS:b4a2 / b4a4 (position mode 3) */
    uint8_t cmd82;         /* DS:e5d0 */
    int32_t bounds[4];     /* 0x88: DS:e61f/e625/e62b/e633 x min, x max, z min, z max (player_detected_test 1068:a0f8) */
    bool flag_e35f;        /* set to 1 by mission_init, 0x89 clears it */
    bool no_score;         /* 0x8a: DS:e614 (+ DS:00e0); evaluate_mission_end scores 0 (FREE.S) */
    bool debrief_flag;     /* 0x8b: DS:e3c5; debrief even when dead, square instead of brag (SHIP.S) */
    int32_t prev[3];       /* DS:b4b0 position of the previous kept object */
    int32_t start[3];      /* DS:b4bc player start (z already moved back 1500 units) */
    uint16_t start_heading;/* DS:0e84 */
    int32_t landing[3];    /* DS:e5d2 */
    /* slots (attr 0x86) */
    uint16_t slot_obj[MIS_SLOTS];  /* DS:e3c6, the mission's "targets" (kill hook index) */
    uint8_t slot_name[MIS_SLOTS];  /* DS:e3d0 name index (template code 05 nn) */
    int32_t slot_pos[MIS_SLOTS][3];/* DS:b466 / b47a / b48e */
    /* waypoints (type 0x43: u8 index, name) */
    int nwaypoints;        /* DS:e3d5 */
    int32_t wp[MIS_WAYPOINTS][3];
    char wp_name[MIS_WAYPOINTS][16];
    int cur_waypoint;      /* DS:e447 = 1 */
    /* markers (type 0x28) */
    int nmarkers;          /* DS:e5c1 */
    int32_t marker[MIS_MARKERS][3];
    char marker_name[MIS_MARKERS][32];
    /* airfields (type 0x0f: RUNWAY object + label) */
    int nairfields;        /* DS:b4c8 */
    struct { uint16_t obj; int32_t pos[3]; char name[32]; } airfield[MIS_AIRFIELDS];
    /* friendly brains (DS:e353) */
    uint16_t friends[MIS_FRIENDS];
    int nfriends;
    /* objects; [0] is the player (mission_load_world), [1] its shadow */
    mis_obj *obj;
    int nobj, capobj;
    int ngroups;
    /* resolved 0x89 scripts (storage for mis_obj.script) */
    uint8_t *scripts;
    int scripts_len, scripts_cap;
    /* overlay */
    uint8_t *blob;         /* DS:0e80 */
    int blob_len;
    overlay *code;
    /* briefing text (entry 0) */
    char briefing[OVL_TEXT_SIZE + 1];
    /* scratch for name lookups */
    const char *place[MIS_SLOTS];
} mission_state;

extern mission_state g_mis;

/* object id -> object (NULL for 0 / out of range) */
mis_obj *mission_obj(uint16_t id);
/* name table entry (1068:7850); "" if out of range */
const char *mission_name(int index);
/* place name of slot n as template code 05 nn shows it (1068:789e of DS:e3d0[n]) */
const char *mission_slot_place(int slot);

/* mission_init (loading part): rand16 -> srand16(seed ^ ticks), player + shadow, the world
 * 199N.w, the mission .S (with its overlay). tier: DS:e667, year: DS:e668.
 * ticks: the BIOS tick/idle value mixed into the seed (0 for tests). In --picks mode the
 * reseed does not touch the scripted values. */
bool mission_init(const char *file, int year, int tier, uint16_t ticks);
/* the same without the rand16/srand16 reseed and the weather pick (the caller seeded rng.c);
 * file may be NULL for the world alone. Used by the 3D viewer. */
bool mission_load(const char *file, int year, int tier);
/* test hook: if >= 0, replaces the raw score returned by overlay entry 3 */
extern int g_mission_raw_override;
/* force the 0x84 variant (-1 = random as the game does; the random call is still made) */
extern int g_mission_force_variant;
void mission_free(void);

/* mission_briefing 1068:7494: runs overlay entry 0 into g_mis.briefing (calls rand16). */
bool mission_make_briefing(void);

/* ---- per-frame hooks used by the game loop ---- */
/* object destroyed: mission_notify_kill 1068:762a (calls entry 1 if it is in a slot) */
void mission_notify_kill(uint16_t obj_id);
/* mission_notify_event 1068:765e (entry 2): 0x45 camera photo of a locked objective (fire_weapon with
 * def 0x1176), 0x46 pilot died (debrief of 0x8b missions), others from AI scripts (ai_behaviour) */
void mission_notify_event(int code);

/* ---- end of mission ---- */
typedef struct {
    int32_t x, z;          /* player position (raw) */
    int fm_status;         /* FM +0x2a6 (1 = on the ground, stopped) */
    bool e60a;             /* DS:e60a (set in flight; enables the bail-out roll) */
    /* nearest friendly / enemy brain-object distances for the bail-out roll (scan_nearest_airfields
     * 2f5e:0c38 over the world grid): hi16 of the XZ Manhattan distance; 0x7fff = none */
    uint16_t near_friend, near_enemy;
} mission_end_input;

/* per-mission results (DS:e3a3 fate, DS:e5f8 landing, ...) live in g_career (career.h) */

/* evaluate_mission_end 2f5e:0b48: sets g_career.landing (3 home, 2 other airbase, 0 elsewhere)
 * and clears the pilot if he died */
void mission_evaluate_end(const mission_end_input *in);
/* distance helpers: dist to the landing point within 2x the runway radius (1068:7cdb), and
 * hi16 of the XZ distance to the nearest airbase runway box (1068:7d7e) */
bool mission_near_landing(int32_t x, int32_t z);
uint16_t mission_nearest_airbase(int32_t x, int32_t z);

/* overlay entry 3 -> raw score; text into dst (the debrief report) */
bool mission_run_debrief(char dst[OVL_TEXT_SIZE], int16_t *raw);
/* score_mission 2f5e:0e2f: returns success (raw >= 1000), updates g_career (mission score, total,
 * promotion points / offer, streak, campaigns won, mission medals) */
bool mission_score(int32_t raw);

/* which full-screen picture mission_debrief 1068:7529 shows before the report:
 * "brag" (2f5e:10bc), "solitud" (10c8), "funeral" (10d4), "square" (10e5) or NULL */
typedef struct {
    const char *pic1;      /* first picture (funeral directly when dead without 0x8b) */
    bool report;           /* the debrief report follows */
    bool success;
    bool dead;
} mission_debrief_plan;
mission_debrief_plan mission_debrief_begin(char dst[OVL_TEXT_SIZE]);

/* ---- loadout (apply_loadout 2f5e:33a2) ---- */
#define MIS_STATIONS 11
typedef struct {
    int count;              /* DS:e1e9 = DS:30d3 (11) */
    uint16_t def[MIS_STATIONS];   /* DS:e1eb: weapon definition (DS offset; 0 = empty) */
    uint16_t rounds[MIS_STATIONS];/* DS:e203: rounds/count */
    uint16_t kind[MIS_STATIONS];  /* DS:e219: 5th byte of the entry (1 store, 10 cannon) */
    int station;            /* DS:e201 selected station */
    uint16_t cur_def;       /* DS:e1e5 */
    uint8_t flares, chaff;  /* DS:e22f / DS:e230 (0xff = full) */
    int fuel_bonus;         /* DS:2cc2: +500 per drop tank (weapon 12), set when leaving the loadout
                             * screen; fm_create: FM +0x1fa fuel = +0x202 (750) + bonus (24.8) */
} mission_stores;
extern mission_stores g_stores;
/* hardpoints: weapon id per hardpoint (g_career.p.hardpoints) */
void mission_apply_loadout(const uint8_t hardpoints[MIS_STATIONS], bool reset_station);

/* debug */
bool mission_dump(const char *file, int year, int tier);

#endif
