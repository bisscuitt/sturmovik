/* Su-25 flight model: exact port of seg 34b6 (fm_create 0042, fm_handle_key 00e9, fm_update 1005
 * and callees) plus the stick conditioning of player_aircraft_update 2e81:00bc.
 *
 * The state is the original memory image: the 0x2ba-byte su25.fmd block (field map in
 * docs/formats/fmd.md), the player object's position/attitude words and the handful of DGROUP
 * globals the FM reads or writes.  All arithmetic mirrors the 16-bit original (MSC long helpers,
 * EA's 24.8 lmul/fixdiv), so a run is bit-identical to the DOS game for the same inputs.
 *
 * Units: positions are file units << 8 ("raw"), +x east, +y up, +z north.  Angles in the player
 * object are 1/8 degree (2880 per turn); FM angle records are degrees in 24.8.  Speeds are 24.8
 * raw units per 1/256 s tick... see fm_speed_kts() for the HUD conversion.  Time is the 256 Hz
 * game clock (DS:e67f). */
#ifndef SU_FM_H
#define SU_FM_H
#include <stdint.h>

#define FM_BLOCK_SIZE 0x2ba /* su25.fmd */
#define FM_FME_SIZE 0x240   /* su25.fme: 16 curves of 0x24 bytes */
#define FM_OBJ_SIZE 0x18

enum fm_status { /* block +0x2a6 */
    FM_OFF = 0,
    FM_GROUND = 1,  /* rolling/parked on a runway (0b4c) */
    FM_CRASHED = 2, /* hit the ground or an object (no update) */
    FM_FLYING = 6,  /* 2331 */
    FM_STALLED = 7, /* 0b5b, back to 6 when the stall timer expires inside the envelope */
};

/* result of the collision query (32e6:014e) the FM makes every frame */
typedef struct {
    int16_t id;          /* object handle returned to the caller in +0x2a0 (0 = none) */
    uint16_t flags;      /* object +2; 0x8000 = landable surface (deck, bridge...) */
    int32_t x, y, z;     /* object position */
    int32_t x0, x1, top; /* model descriptor +0x2c, +0x30, +0x38 (box relative to x / y) */
    int32_t z0, z1;      /* descriptor +0x3c, +0x40 */
    int32_t hit[3];      /* hit point (written by the collider through its out pointer) */
} fm_hit;

typedef struct {
    void *user;
    /* 32e6:014e with the FM's arguments: point query at pos with vertical extent `gear`.
     * Return 0 / -1 for "nothing", else fill *h and return h->id (!= 0, != -1). */
    int (*collide)(void *user, const int32_t pos[3], int32_t gear, fm_hit *h);
    /* 1068:7d7e / 1068:7c52: signed distance from the player to the nearest runway of the
     * two runway lists (<= 0 means on a runway). Default: 0x7fffffff (no runway). */
    int32_t (*runway_a)(void *user);
    int32_t (*runway_b)(void *user);
    /* 1068:7cdb: player parked within the home-base radius (ends the mission 4 s later) */
    int (*near_home)(void *user);
    /* hud_message_4s/_n with the far string pointer 3bc8:off (0x1ce out of fuel, 0x246 ceiling) */
    void (*message)(void *user, int off, int seconds);
    /* sound effects 3402:xxxx (offset of the wrapper called) */
    void (*sfx)(void *user, int which);
} fm_hooks;

typedef struct {
    uint8_t b[FM_BLOCK_SIZE];   /* the live su25.fmd block */
    uint8_t obj[FM_OBJ_SIZE];   /* player object: +6 x, +a y, +e z (s32), +12 heading, +14 pitch, +16 roll */
    uint8_t fme[FM_FME_SIZE];   /* curves (block +0x2a2 points here in the original) */
    /* inputs (DGROUP) */
    int16_t stick_x, stick_y;   /* DS:d95c/d95e as written by joystick/mouse/keyboard (+-110 full) */
    int16_t stick_lim[4];       /* DS:d961/d963 (x min/max), d969/d96b (y), set to +-110 by 1068:d884 */
    int16_t trim_x, trim_y;     /* DS:e807/e809 (damage offsets) */
    uint8_t alt_key;            /* DS:2873 */
    int32_t clock;              /* DS:e67f, 1/256 s */
    int16_t clock_sec;          /* DS:e67d */
    int32_t world_min_x, world_max_x, world_min_z, world_max_z; /* DS:e62f/e637/e63b/e63f */
    uint8_t easy_landings;      /* DS:d958 */
    int16_t mission_end;        /* DS:cd88 (-1 = open; the FM sets clock_sec+4 when parked at home) */
    uint8_t ejected;            /* DS:e5f8-ish: player_aircraft_update zeroes the stick when set */
    /* FM globals (DS:e777..e7d4) */
    int16_t dt;                 /* e777 ticks this update (>= 1) */
    uint8_t alt;                /* e779 */
    int16_t sx, sy;             /* e77a/e77c working copies of the stick */
    int32_t force[3];           /* e7be/e7c2/e7c6: forward, side, vertical */
    int32_t accel[3];           /* e7ca/e7ce/e7d2 = force / mass */
    /* outputs */
    int32_t brain_speed;        /* player brain +0x1a (= +0xec) */
    int32_t climb;              /* DS:010a = -(+0x154) */
    int16_t last_roll, last_pitch; /* 1666's uninitialised stack slots when speed <= 0 (fm.c) */
    uint16_t stack_bp;          /* SP-relative frame pointer of the per-status step routines in
                                   the DOS game (leaks into 1666 at speed <= 0); harness: 0xef30 */
    fm_hooks hooks;
} fm_t;

/* fm_create 34b6:0042: fmd/fme are the file contents; gear = the aircraft model descriptor
 * +0x28 (Su-25: from the EXE's model table); extra_fuel = DS:2cc2 (500 per empty hardpoint).
 * Places nothing: set the object position/heading first with fm_place(). Returns 0 on success. */
int fm_init(fm_t *f, const uint8_t *fmd, int fmd_len, const uint8_t *fme, int fme_len,
            uint16_t gear, int16_t extra_fuel);
/* set position (raw units) and heading (1/8 deg) of the player object before fm_init's ground
 * attitude is applied; call fm_settle() afterwards to redo 34b6:0716's attitude */
void fm_place(fm_t *f, int32_t x, int32_t y, int32_t z, int heading);
void fm_settle(fm_t *f);

/* fm_handle_key 00e9: '1'..'5' throttle presets, '6'/'`' throttle +/-, 'g' gear, 'b' brakes,
 * 'v' airbrake (the codes the in-flight key switch passes on) */
void fm_key(fm_t *f, int key);
/* raw stick as the input layer writes DS:d95c/d95e (+-110 = full deflection) */
void fm_set_stick(fm_t *f, int x, int y);
/* 34b6:078e damage hook: what = 1 engine, 2 drag, 4 roll authority, 0x20 lift; pct 1..100 */
int fm_damage(fm_t *f, int what, int pct);

/* player_aircraft_update 2e81:00bc minus the crash consequences: clamp+trim the stick, run
 * fm_update 34b6:1005 at the current clock, restore the stick. Returns +0x2a0 (0, -1 on ground,
 * or a collided object id). */
int fm_update(fm_t *f);
/* advance the clock by `ticks` (1/256 s) and run one update */
int fm_step(fm_t *f, int ticks);

/* accessors */
int32_t fm_x(const fm_t *f);
int32_t fm_y(const fm_t *f);
int32_t fm_z(const fm_t *f);
int fm_heading(const fm_t *f); /* 1/8 deg, object +0x12 */
int fm_pitch(const fm_t *f);   /* object +0x14 */
int fm_roll(const fm_t *f);    /* object +0x16 */
int fm_status(const fm_t *f);
int32_t fm_speed(const fm_t *f);   /* +0xec, 24.8 */
int fm_speed_kts(const fm_t *f);   /* HUD "SPD:" value (brain speed * 3281 / 3600 of the int part) */
int32_t fm_climb(const fm_t *f);   /* DS:010a */
int fm_gear_down(const fm_t *f);   /* +0x1a6 */
int fm_airbrake(const fm_t *f);    /* +0x1a7 */
int fm_brakes(const fm_t *f);      /* +0x2b4 & 0x10 */
int32_t fm_fuel(const fm_t *f);    /* +0x1fa, 24.8 */
int32_t fm_thrust(const fm_t *f);  /* +0x1a8 percent 24.8 (engine), +0x1ac = throttle */
int32_t fm_throttle(const fm_t *f);
int32_t fm_gload(const fm_t *f);   /* +0x23e, G in 24.8 */
int fm_ground_height(const fm_t *f); /* +0x27c >> 8 */

/* raw little-endian access to the block (tests, HUD) */
static inline int32_t fm_l(const fm_t *f, int o) { return (int32_t)(f->b[o] | f->b[o + 1] << 8 | f->b[o + 2] << 16 | (uint32_t)f->b[o + 3] << 24); }
static inline int16_t fm_w(const fm_t *f, int o) { return (int16_t)(f->b[o] | f->b[o + 1] << 8); }

#ifdef FM_TEST
/* call one original routine by its 34b6 offset (unit tests against the emulator) */
int32_t fm_test_call(fm_t *f, int off, const int32_t *args);
#endif

#endif
