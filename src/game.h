/* In-flight game loop: port of game_main's sim loop 1068:038e..14a9 (docs/re/subsystems.md sec. 2).
 *
 * game_run() is called by the front end after the weapons loadout (g_mis loaded by mission_init,
 * g_stores filled). It creates the player aircraft, runs the loop until the mission ends
 * (Ctrl-Q, mission end time DS:cd88, death + 4 s) and fills the end-of-mission results
 * (g_career.fate/ditched..., mission_evaluate_end); the caller then runs debrief_screen().
 *
 * The state below mirrors the DGROUP globals the loop, the HUD and the cockpit share; the
 * DS addresses are given so the HUD/cockpit ports can be read against the disassembly. */
#ifndef SU_GAME_H
#define SU_GAME_H
#include <stdbool.h>
#include <stdint.h>

#include "fm.h"
#include "platform.h"
#include "render.h"

/* view modes DS:d970 (set_view_mode 1068:1593; camera table 1068:11b4) */
enum {
    VIEW_CHASE = 0,     /* F5 */
    VIEW_COCKPIT = 1,   /* F1 */
    VIEW_TRACK = 2,     /* F6 */
    VIEW_OVERHEAD = 3,  /* F9 */
    VIEW_ORBIT = 5,     /* shift-F6 */
    VIEW_TO_TARGET = 6, /* F7 */
    VIEW_FROM_TARGET = 7, /* F8 */
    VIEW_TARGET = 8,    /* F10 */
    VIEW_SIDE = 0xb,    /* F4 */
    VIEW_SIDE2 = 0xc,   /* shift-F4 */
    VIEW_FRONT = 0xe,   /* shift-F5 */
    VIEW_REVERSE = 0xf, /* F2 */
};

/* control devices DS:d956 */
enum { CTRL_JOYSTICK = 1, CTRL_KEYBOARD = 2, CTRL_MOUSE = 3 };

typedef struct {
    framebuffer *fb;
    /* --- player --- */
    fm_t fm;                 /* the live su25.fmd block (far ptr DS:e5fb) + player object */
    robj *player;            /* DS:011c player object (renderer copy, synced from fm every frame) */
    robj *shadow;            /* DS:0120 */
    robj *stars;             /* STARS object (active at evening/night), follows the camera */
    robj *spheres;           /* SPHERES (ground dots, MEDIUM detail and up), follows the camera */
    robj *subject;           /* DS:bab5 camera subject (player, or the ejection seat) */
    robj *seat, *canopy;     /* DS:ba71 / ba75 ejection seat (later the parachute) and canopy */
    uint8_t player_dead;     /* DS:d974: 0 flying, 1 crashing (wreck falls), 2 dead */
    uint8_t ejected;         /* DS:bab4 */
    /* --- controls --- */
    int control;             /* DS:d956 */
    int16_t stick_x, stick_y;/* DS:d95c / d95e (+-110) */
    uint8_t input_suppress;  /* DS:d957 */
    /* --- clock (game_clock_tick 1068:ae28) --- */
    uint32_t clock;          /* DS:e67f (+e681): 1/256 s */
    uint16_t clock_sec;      /* DS:e67d = clock >> 8 */
    int16_t frame_dt;        /* DS:e67b: ticks this frame, 1..128 */
    uint8_t time_accel;      /* DS:e665: 'T' doubles time (dt <<= 1) */
    uint16_t mission_end;    /* DS:cd88: 0xffff open, 0 = end now, clock_sec+4 after death */
    /* --- view --- */
    int view_mode;           /* DS:d970 */
    int zoom;                /* DS:cd9c (6..12), outside views add 1/2 */
    int zoom_bias;           /* bp-0x12 of game_main: 0 cockpit, 1 outside, 2 track */
    bool panel_on;           /* DS:b276: Backspace toggles the instrument panel */
    bool draw_cockpit;       /* DS:d960: this frame draws the cockpit (panel_on && cockpit_hud) */
    bool draw_cockpit_prev;  /* bp-0x8e: last frame's DS:d960 */
    bool cockpit_hud;        /* DS:d95b: in the cockpit view and not ejected */
    int16_t look_yaw, look_pitch; /* DS:d967 / d96d (pan with shift/ctrl-arrows or non-keyboard control) */
    int32_t overhead_alt;    /* DS:b268 (F9 altitude, units) */
    int16_t orbit_yaw;       /* DS:015a */
    int rwr_range;           /* DS:e2f9 0..9: RWR scope range shift (, and .), cockpit only */
    int16_t viewport[4];     /* DS:b26e..b274: x, y, w, h of the 3D view (gfx_set_clip) */
    rcamera cam;             /* DS:cd8a.. position, cd96.. angles, zoom */
    /* --- targeting (weapons stage) --- */
    uint16_t target;         /* DS:0118 locked target (mission object id, 0 = none) */
    uint16_t target_prev;    /* DS:011a */
    bool target_cycle_req, target_cycle_alt; /* DS:0115 / 0116 */
    /* --- navigation (current waypoint DS:e447 = g_mis.cur_waypoint) --- */
    bool waypoint_reached;   /* DS:0e86 (waypoint_reached_check 1068:771a, every 3 s) */
    uint16_t waypoint_check; /* DS:e449: clock_sec of the last check */
    /* --- countermeasures / jammers (weapons stage) --- */
    uint8_t jammer_a, jammer_b;   /* DS:e5f9 / e5fa */
    /* (fate DS:e3a3, score_disabled DS:d95a, mission_score DS:e60b... live in g_career) */
    /* --- world --- */
    rworld world;            /* DS:00e2 */
    robj **objmap;           /* mission object id -> renderer object (NULL if none) */
    int nobjmap;
    int tod;                 /* time of day 0..4 */
    int year;                /* campaign year 0..2 */
    /* --- frame bookkeeping --- */
    uint32_t frame;          /* frames run */
    bool paused;
    /* (HUD and cockpit keep their own module state in hud.c / cockpit.c; extra loop state they
     * need goes in these sections, append-only) */
    /* -- hud: -- */
    /* -- cockpit: -- */
    /* -- screen shake (seg 382d): -- */
    uint32_t shake_until[2]; /* DS:30c6 (x) / 30ca (y): game clock end */
    uint8_t shake_ph[2];     /* DS:30c4 (x, 0/1) / 30c5 (y, 0/0xff) */
    uint32_t shake_tick;     /* clock of the last 8-tick toggle step */
    /* -- aircraft shadow pool (1068:9e16 / 9e9e): -- */
    robj *ac_shadow[5];      /* DS:b69e..b6ae {shadow object, owner} slots */
    uint16_t ac_shadow_owner[5]; /* owner mission object id, 0 = free */
    uint8_t ac_shadow_detail;    /* DS:b6b2 */
    uint16_t ac_shadow_sec;      /* DS:1d8c */
} game_t;

extern game_t g_game;

/* headless/scripted runs. Script lines: "FRAME key K" (K = a char, 0xNNNN DOS code or a name:
 * Enter Esc BS Space Up Down Left Right Home End PgUp PgDn F1..F10 sF4 sF5 sF6 CtrlQ CtrlP...),
 * "FRAME stick X Y", "FRAME shot FILE.ppm", "FRAME end" (stop: like Ctrl-Q); test aids: "FRAME place DX DZ HDG"
 * (park at the start + DX, DZ units), "FRAME launch ID DEF" (object ID fires weapon DEF (hex) at the player),
 * "FRAME lever PCT" (an absolute throttle axis moved to PCT %, as with [gamepad] throttle = absolute). */
typedef struct {
    const char *script;      /* flight script file (NULL: interactive) */
    int ticks;               /* headless ticks per frame (default 6) */
    int min_ticks;           /* interactive: minimum ticks per frame (default 6, see game.c) */
    int max_frames;          /* headless safety stop */
    const char *shot_dir;    /* if set, every --shot-every frames a PPM is written there */
    int shot_every;
} game_options;
extern game_options g_game_opts;

/* Run one mission from the cockpit on the runway to the end. Returns false if the player quit
 * the program (window closed). */
bool game_run(framebuffer *fb);

/* for the menu (menu.c): blocking key (headless: the next scripted key), view change
 * (set_view_mode 1068:1593), key queue (1068:dc88), zoom (+1 in, -1 out) */
int game_wait_key(game_t *g);
void game_set_view(game_t *g, int mode);
void game_key_push(int key);
void game_zoom(game_t *g, int dir);

/* player_crash_begin 1068:9862 (damage: killed by hits or wounds) */
void game_player_crash(game_t *g, bool from_air);
/* shake_x_start 382d:01e3 (axis 0) / shake_y_start 020f (axis 1): shake the screen until
 * clock + ticks (the end only moves later) */
void game_shake_start(game_t *g, int axis, int ticks);

/* HUD messages (hud_message_4s / _n): text shown in the HUD message line for `seconds`. */
void game_message(const char *text, int seconds);

#endif
