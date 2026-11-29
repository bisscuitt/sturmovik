/* Pilot career state and su25.cfg (seg 3857; docs/re/subsystems.md sec. 8).
 *
 * su25.cfg is 0xeb bytes: [0] magic 0xbb, [1..10] option bytes, [11..] four 0x38-byte pilot
 * records. The current pilot lives in globals (here: g_career.p) and is copied back to its slot
 * record by pilot_store_current. */
#ifndef SU_CAREER_H
#define SU_CAREER_H
#include <stdbool.h>
#include <stdint.h>

#define CFG_SIZE 0xeb
#define PILOT_REC 0x38
#define NUM_SLOTS 4
#define NUM_HARDPOINTS 11

typedef struct {
    uint8_t active;         /* +00 DS:e3a4 */
    char name[31];          /* +01 DS:e3a5 */
    uint8_t pravda_ok;      /* +20 DS:e3c4 */
    int32_t total_score;    /* +21 DS:e60f */
    uint8_t medals;         /* +25 DS:e615 */
    uint8_t win_streak;     /* +26 DS:e617 */
    uint8_t campaigns_won;  /* +27 DS:e618 */
    uint8_t year;           /* +28 DS:e668 campaign 0..2 = 1991..1993 */
    uint8_t rank;           /* +29 DS:e693 0..6 */
    uint16_t promo_points;  /* +2a DS:e694 */
    uint8_t loadout_custom; /* +2c DS:30d2 (sic) */
    uint8_t hardpoints[NUM_HARDPOINTS]; /* +2d DS:314e weapon index per hardpoint */
} pilot;

typedef struct {
    /* cfg option bytes 1..10 */
    uint8_t video, control, sound_flags, sound_device, detail, cockpit_speed, b7, easy_landings, b9, flicker;
    uint8_t slots[NUM_SLOTS][PILOT_REC];
    int slot;           /* DS:33b1 */
    pilot p;            /* current pilot */
    uint8_t difficulty; /* DS:e667 = tier[rank] */

    /* per-mission state used by the report templates (filled by gameplay; zero for now) */
    int32_t mission_score;     /* DS:e60b */
    uint8_t fate;              /* DS:e3a3: 0 ok .. >=3 dead, 7 missing */
    uint8_t landing;           /* DS:e5f8 */
    uint8_t weather;           /* DS:e669 0..4 */
    uint8_t weather_pending;   /* DS:1df3: pick weather on the next Pravda */
    uint8_t promotion_offered; /* DS:e613 */
    uint8_t mission_medals;    /* DS:e616 */
    int16_t damage;            /* DS:e7fe aircraft damage level */
    uint16_t damage_cost;      /* DS:e800 (thousands of rubles) */
    uint8_t ditched;           /* DS:bab4 */
    int16_t kills[2];          /* DS:e619 / DS:e61b kill counters (projectile_detonate) */
    uint8_t superior;          /* DS:e7fd superior performance */
    uint8_t easy_landings_used;/* DS:d959 score * 2/3 */
    uint8_t score_disabled;    /* DS:d95a score forced to 0 */
} career;

extern career g_career;
extern const uint8_t g_rank_tier[7]; /* DS:33b2 */

/* Where su25.cfg is read from / written to. Default: plat_config_dir()/su25.cfg ($XDG_CONFIG_HOME/
 * sturmovik or ~/.config/sturmovik; Windows %APPDATA%\sturmovik), falling back to reading
 * <datadir>/su25.cfg if that does not exist yet. */
void career_set_paths(const char *cfg_path, const char *datadir);
const char *career_cfg_path(void);

void career_defaults(void);           /* config_init without a cfg file */
bool config_load(bool apply_options); /* 3857:01bf */
bool config_save(void);               /* 3857:056e */
/* port addition: called after every successful config_save with the file's bytes and path
 * (main.c: the settings' [save] text_copy writes su25.cfg.txt) */
extern void (*g_career_saved)(const uint8_t *bin, const char *path);

void pilot_clear_current(void);       /* 3857:000a */
void pilot_store_current(void);       /* 3857:004d */
void pilot_load_slot(int slot);       /* 3857:00ec */
void pilot_switch_slot(int slot);     /* 3857:01a6 */
void init_default_loadout(void);      /* 2f5e:385f */
/* maybe_init_difficulty_flags 1068:aa92: if DS:1df3, weather (time of day) 0..4 from rand_bits(3)
 * against DS:1df4 {3,4,5,6,7} */
void career_pick_weather(void);

#endif
