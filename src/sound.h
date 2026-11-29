/* Music and sound effects (segment 3402 of the original, plus the *DRIVE.DRV drivers).
 *
 * The original sound drivers are machine code loaded from the user's game archives; they
 * run here unchanged on a small 8086 interpreter (x86.c) and their port writes drive an
 * emulated YM3812 (third_party/nuked-opl3, LGPL-2.1) or a PC-speaker square wave.
 * The driver is ticked at the original 256 Hz.  See docs/re/subsystems.md section 9 and
 * docs/formats/sng.md.
 *
 * This file only produces samples and knows nothing of the audio device: sound_audio_open()
 * hands a fill function to the platform layer (platform.h plat_audio_*, SDL3 today).
 * Threading: with sound_audio_open() the ticks run on the device's thread; all calls here
 * take the platform's audio lock and may be made from the game thread.  Without it
 * (headless / WAV rendering) the caller advances time with sound_render(). */
#ifndef SU_SOUND_H
#define SU_SOUND_H
#include <stdbool.h>
#include <stdint.h>

/* DS:d972 sound device; 3/4 (Tandy, CMS) are not emulated */
enum { SND_NONE = 0, SND_PC = 1, SND_ADLIB = 2, SND_TANDY = 3, SND_CMS = 4 };

/* DS:d973 bits */
#define SND_FLAG_ON 0x01       /* sound enabled (the "quiet" option clears it) */
#define SND_FLAG_ENGINE 0x02   /* engine / external-view sounds in sound_update_frame */
#define SND_FLAG_WARNINGS 0x04 /* lock/launch warning tones */

/* sfx ids: driver fn 0 (play), 2 (stop), 4 (update args).  Names from the call sites. */
enum {
    SFX_SELECT = 0x00,        /* front-end/HUD click (2e81:017b, 34b6:04c3) */
    SFX_01 = 0x01,            /* not used by the game */
    SFX_RADAR_LOCK = 0x03,    /* loop: radar SAM/AAA tracking the player (DS:e66b) */
    SFX_RADAR_LAUNCH = 0x04,  /* loop: radar missile in the air at the player (DS:e673) */
    SFX_IR_LOCK = 0x05,       /* loop: IR launcher tracking the player (DS:e66f) */
    SFX_MECH = 0x06,          /* gear/flaps/airbrake motor; also viewed vehicles */
    SFX_GUN = 0x07,           /* cannon burst (arg a = 3) */
    SFX_EXPLOSION = 0x09,     /* big explosion: player killed, bomb/missile impacts */
    SFX_0E = 0x0e,            /* 1068:1cf6 / 1068:c688 (object flag +0x45 set) */
    SFX_HIT_NEAR = 0x0f,      /* impact close to the camera */
    SFX_HIT = 0x10,           /* projectile impact */
    SFX_SPLASH = 0x12,        /* impact close to the camera, alternative (water/ground) */
    SFX_ENGINE = 0x14,        /* loop with args (pitch 0..300, volume 0..200) */
    SFX_DROP = 0x15,          /* flare/chaff release; unguided store released (arg a = 3) */
    SFX_LAUNCH = 0x16,        /* guided weapon launched */
    SFX_ROTOR = 0x17,         /* loop: viewed helicopter */
    SFX_CAMERA = 0x18,        /* reconnaissance camera shutter */
    SFX_IR_LAUNCH = 0x19,     /* loop: IR missile in the air at the player (DS:e677) */
    SFX_COUNT = 0x1a
};

/* Load and initialise the driver for `device` (SND_PC or SND_ADLIB) from the opened game
 * archives (ea_open).  Equivalent of sound_init 3402:0002.  Returns false if unsupported. */
bool sound_init(int device);
void sound_shutdown(void);
int sound_device(void);

/* Real-time output through the platform's audio device, mono s16 at sound_rate() (never
 * called by the headless tools). */
bool sound_audio_open(void);
void sound_audio_close(void);

/* Hardware seam: every port write of the driver (0x388/0x389 AdLib address/data, 0x42/0x43
 * PIT channel 2, 0x61 speaker gate) is offered to the hook first, in driver order, on the
 * thread that runs the driver (with the audio lock held). Returning true takes the write
 * over (e.g. a real OPL2 at 0x388/0x389 on a classic Windows backend); false lets the
 * emulation see it as well. NULL (the default) = emulation only. Port reads (OPL status,
 * port 0x61) are still answered by the emulation. */
typedef bool (*sound_port_hook)(void *user, uint16_t port, uint8_t value);
void sound_set_port_hook(sound_port_hook hook, void *user);

/* DS:d973 (SND_FLAG_*).  Calls the driver like sound_apply_enable 3402:01e8. */
void sound_set_flags(uint8_t flags);
uint8_t sound_flags(void);
void sound_mute(void);   /* 3402:0222 (fns 0x0a, 6) */
void sound_unmute(void); /* 3402:0245 (fns 0x0c, 6) */

/* Music: NULL = the device's song (DS:2cb6[dev]: IBMRUSSI.SNG / ADLRUSSI.SNG).
 * sound_song_play = music_load 3402:0138 + music_play 01ba; sound_song_stop = 017d. */
bool sound_song_play(const char *name);
void sound_song_stop(void);
bool sound_song_playing(void);
uint32_t sound_song_loops(void); /* times the song jumped back to its start */

/* Sound effects (only while SND_FLAG_ON, like drv_call_if_enabled 3402:02a0). */
void sfx_play(int id);
void sfx_play_args(int id, int a, int b); /* fn 0 with the two optional args */
void sfx_update(int id, int a, int b);    /* fn 4 (engine pitch/volume) */
void sfx_stop(int id);                    /* fn 2 */
bool sfx_busy(void);                      /* any driver sfx slot active */

/* One 256 Hz tick of the driver (fn 6), as the INT 8 handler does.  Only needed when no
 * audio device is open; sound_render() calls it. */
void sound_tick(void);

/* Headless: advance `ticks` ticks and write the audio (mono s16, sound_rate() Hz) to out.
 * Returns the number of samples written (out must hold ticks * 256 samples). */
int sound_render(int16_t *out, int ticks);
int sound_rate(void);

/* Log every OPL / speaker port write as "tick reg val" lines (NULL to stop). */
void sound_log_writes(const char *path);

/* ---- game-side logic of segment 3402 ---- */

/* Wrappers with side effects on the 3402 state (DS:b8ba/b8c8 "sfx 6 until"). */
void sound_gear(bool long_motion, int32_t clock); /* sfx_6_long 030a (0x100 ticks) / sfx_6_short 0341 (0x40) */
void sound_camera(void);                          /* sfx_18 03b2 */
/* fire_weapon / AI launches seen from view 7/8: weapon def +0x16 model (03d5) */
void sound_weapon_fired(uint16_t weapon_model);
/* projectile impact near the camera (04f9): manhattan distance < 4 and not cockpit view */
void sound_impact_near(int manhattan, bool cockpit_hud, bool alt);

/* Inputs of sound_update_frame 3402:059d, read once per frame by the original. */
typedef struct {
    int view_mode;           /* DS:d970 */
    bool cockpit_hud;        /* DS:d95b */
    bool ejected;            /* DS:bab4 */
    bool player_active;      /* player object +2 bit 0 */
    bool player_dead;        /* DS:e806 != 0 */
    int radar_lock, ir_lock; /* DS:e66b, DS:e66f (trackers on the player, seeker 0 / 2) */
    int radar_msl, ir_msl;   /* DS:e673, DS:e677 (missiles in the air at the player) */
    int thrust;              /* FM +0x1a9 */
    int speed;               /* player brain +0x1b */
    int32_t clock;           /* DS:e67f */
    /* views 7/8: the viewed object DS:011a */
    bool subj_visible;       /* object +2 & 0x801 == 0x801 */
    bool subj_has_brain;     /* its brain +0x0c != 0 */
    int subj_kind;           /* class +0x12: 0 aircraft, 1 helicopter, 2 machine, 4 vehicle */
    int subj_speed;          /* brain +0x1b */
    bool subj_moving;        /* kind 4: brain +0x0d != 0 */
    bool subj_excluded;      /* kind 4: descriptor 0x7db2 / 0x83a4 / 0x82b4 */
    int subj_heading;        /* kind 4: object +0x12 */
} sound_frame_in;
void sound_update_frame(const sound_frame_in *in);

#endif
