/* Music and sound effects: see sound.h.
 *
 * The driver file (ibmdrive.drv / adldrive.drv) is loaded the way sound_init 3402:0002 does:
 * file at DRV_SEG:0000, header u16 size, u16 hdrlen, entry = DRV_SEG + ((hdrlen+15)>>4):0000.
 * The driver keeps its data in its own segment (push cs / pop ds) and is called through
 * call_driver_far 2cc5:060f as far cdecl fn(int fn, int a, int b, int c). */
#include "sound.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ealib.h"
#include "platform.h"
#include "x86.h"
#include "../third_party/nuked-opl3/opl3.h"

#define DRV_SEG 0x1000
#define SONG_SEG 0x3000
#define STACK_SEG 0x5000
#define RATE 44100
#define PIT_HZ 1193182.0
/* PIT divisor 0x1233 set by timer_install 382d:0008: 1193182 / 4659 = 256.10 Hz */
#define TICK_HZ (PIT_HZ / 0x1233)
#define MAX_INSNS 2000000

typedef struct {
    const char *drv, *song;
    uint16_t slots;                  /* 4 sfx slot words (current sfx data, 0 = idle) */
    uint16_t song_on, song_ptr;      /* song-active word, current song offset */
    bool song_on_is_delay;           /* AdLib: active = delay counter != 0 */
} drv_info;

static const drv_info k_drv[5] = {
    [SND_PC] = {"ibmdrive.drv", "ibmrussi.sng", 0x415, 0x752, 0x754, false},
    [SND_ADLIB] = {"adldrive.drv", "adlrussi.sng", 0xb05, 0xec9, 0xecb, true},
};

static struct {
    int device;
    uint8_t flags;
    x86 cpu;
    bool cpu_ok;
    uint16_t entry_seg;
    bool song_loaded;
    uint32_t song_loops;
    uint16_t last_song_ptr;
    /* OPL */
    opl3_chip opl;
    uint8_t opl_addr;
    /* PC speaker: PIT channel 2 + port 0x61 */
    uint16_t pit_div;
    uint8_t pit_lo;
    bool pit_hi_next;
    uint8_t port61;
    double spk_phase;
    float spk_lp;
    /* timing */
    double frac;
    uint32_t tick;
    FILE *log;
    /* real-time output: the rest of the last rendered tick, handed out by audio_fill */
    int16_t carry[1024];
    int carry_n, carry_pos;
    /* hardware seam (sound_set_port_hook) */
    sound_port_hook hook;
    void *hook_user;
    /* sound_update_frame state DS:b8b6..b8ca, DS:e775, DS:2cc0 */
    int st_ir_lock, st_ir_msl, st_mech, st_radar_lock, st_radar_msl, st_subj_engine, st_rotor;
    int32_t mech_until;
    int engine_pitch;
    int subj_heading;
} S;

/* the audio device's lock (platform.h): excludes audio_fill on the device thread */
static void lock(void) { plat_audio_lock(); }
static void unlock(void) { plat_audio_unlock(); }

static uint16_t drv_word(uint16_t off) { return (uint16_t)(S.cpu.mem[x86_lin(S.entry_seg, off)] | S.cpu.mem[x86_lin(S.entry_seg, off) + 1] << 8); }

/* ---- port I/O from the driver ---- */
static uint8_t port_in(void *u, uint16_t port)
{
    (void)u;
    if (port == 0x61) return S.port61;
    if (port == 0x388) return 0x00; /* OPL status: no timers pending */
    return 0xff;
}

/* Every OUT of the driver comes through here: the AdLib pair 0x388 (address) / 0x389 (data),
 * PIT channel 2 (0x42 data, 0x43 command) and the speaker gate 0x61. This is the seam for a
 * real-hardware backend (an OPL2 at 0x388/0x389, the PC speaker): its hook sees the writes
 * first, in driver order, and may take them over. Without a hook they go to the emulation. */
static void port_out(void *u, uint16_t port, uint8_t v)
{
    (void)u;
    if (S.hook && S.hook(S.hook_user, port, v)) return;
    switch (port) {
    case 0x388: S.opl_addr = v; break;
    case 0x389:
        OPL3_WriteReg(&S.opl, S.opl_addr, v);
        if (S.log) fprintf(S.log, "%u %02x %02x\n", S.tick, S.opl_addr, v);
        break;
    case 0x42:
        if (!S.pit_hi_next) S.pit_lo = v;
        else {
            S.pit_div = (uint16_t)(S.pit_lo | v << 8);
            if (S.log) fprintf(S.log, "%u 42 %04x\n", S.tick, S.pit_div);
        }
        S.pit_hi_next = !S.pit_hi_next;
        break;
    case 0x43:
        if ((v & 0xc0) == 0x80) S.pit_hi_next = false; /* channel 2 command resets the lo/hi flip-flop */
        break;
    case 0x61:
        if (S.log && (v & 3) != (S.port61 & 3)) fprintf(S.log, "%u 61 %02x\n", S.tick, v & 3);
        S.port61 = v;
        break;
    default: break; /* PIT ch0 (0x40/0x43) and PIC EOI: the driver's own timer, unused */
    }
}

static int drv_call_raw(int fn, int a, int b, int c)
{
    if (!S.cpu_ok) return -1;
    uint16_t args[4] = {(uint16_t)fn, (uint16_t)a, (uint16_t)b, (uint16_t)c};
    S.cpu.s[X86_SS] = STACK_SEG;
    S.cpu.r[X86_SP] = 0xfff0;
    S.cpu.s[X86_DS] = S.cpu.s[X86_ES] = 0x41d7; /* game DGROUP (unused by the drivers) */
    int32_t r = x86_farcall(&S.cpu, S.entry_seg, 0, args, 4, MAX_INSNS);
    if (r < 0) {
        fprintf(stderr, "sound: driver fn %#x failed (error %d at %05x); sound disabled\n", fn, S.cpu.error, S.cpu.error_at);
        S.cpu_ok = false;
    }
    return r;
}

/* drv_call_if_enabled 3402:02a0 */
static void drv_call_en(int fn, int a, int b, int c)
{
    if (S.flags & SND_FLAG_ON) drv_call_raw(fn, a, b, c);
}

bool sound_init(int device)
{
    if (S.cpu_ok) sound_shutdown();
    if (device != SND_PC && device != SND_ADLIB) {
        if (device) fprintf(stderr, "sound: device %d (Tandy/CMS) is not emulated\n", device);
        return false;
    }
    size_t n;
    uint8_t *drv = ea_load(k_drv[device].drv, &n);
    if (!drv || n < 0x40) {
        fprintf(stderr, "sound: %s missing from the game archives\n", k_drv[device].drv);
        free(drv);
        return false;
    }
    if (!S.cpu.mem && !x86_init(&S.cpu)) return false;
    memset(S.cpu.mem, 0, X86_MEM_SIZE);
    if (n > 0xffff) n = 0xffff;
    memcpy(S.cpu.mem + x86_lin(DRV_SEG, 0), drv, n);
    uint16_t hdrlen = (uint16_t)(drv[2] | drv[3] << 8);
    free(drv);
    S.cpu.in = port_in;
    S.cpu.out = port_out;
    S.entry_seg = (uint16_t)(DRV_SEG + ((hdrlen + 15) >> 4));
    S.device = device;
    S.cpu_ok = true;
    S.song_loaded = false;
    S.flags = SND_FLAG_ON | SND_FLAG_ENGINE | SND_FLAG_WARNINGS;
    OPL3_Reset(&S.opl, RATE);
    S.pit_div = 0;
    S.port61 = 0;
    S.pit_hi_next = false;
    S.tick = 0;
    lock();
    drv_call_raw(0x12, 0, 0, 0);
    /* AdLib register-write delay from cpu_benchmark: clamp(x - 0x14, 0, 0xe) + 6.  Only the
     * driver's busy loops depend on it; use the fast-machine value. */
    if (device == SND_ADLIB) drv_call_raw(0x1e, 0, 6, 0);
    S.st_ir_lock = S.st_ir_msl = S.st_mech = S.st_radar_lock = S.st_radar_msl = 0;
    S.st_subj_engine = S.st_rotor = 0;
    S.engine_pitch = 0;
    S.mech_until = 0;
    unlock();
    return S.cpu_ok;
}

void sound_shutdown(void)
{
    sound_audio_close();
    if (!S.cpu_ok) return;
    lock();
    /* sound_shutdown 3402:00ed */
    if (S.song_loaded) drv_call_raw(0x18, 0, SONG_SEG, 0);
    S.song_loaded = false;
    drv_call_raw(0x0a, 0, 0, 0);
    drv_call_raw(0x08, 0, 0, 0);
    drv_call_raw(0x06, 0, 0, 0);
    drv_call_raw(0x06, 0, 0, 0);
    S.cpu_ok = false;
    unlock();
}

int sound_device(void) { return S.cpu_ok ? S.device : SND_NONE; }

void sound_set_flags(uint8_t flags)
{
    lock();
    S.flags = flags;
    /* sound_apply_enable 3402:01e8 */
    if (flags & SND_FLAG_ON) drv_call_raw(0x0c, 0, 0, 0);
    else {
        drv_call_raw(0x08, 0, 0, 0);
        drv_call_raw(0x0a, 0, 0, 0);
        S.song_loaded = false;
    }
    unlock();
}

uint8_t sound_flags(void) { return S.flags; }

void sound_mute(void)
{
    lock();
    drv_call_raw(0x0a, 0, 0, 0);
    drv_call_raw(0x06, 0, 0, 0);
    unlock();
}

void sound_unmute(void)
{
    lock();
    drv_call_raw(0x0c, 0, 0, 0);
    drv_call_raw(0x06, 0, 0, 0);
    unlock();
}

bool sound_song_play(const char *name)
{
    if (!S.cpu_ok) return false;
    if (!name) name = k_drv[S.device].song;
    size_t n;
    uint8_t *song = ea_load(name, &n);
    if (!song) {
        fprintf(stderr, "sound: song %s not found\n", name);
        return false;
    }
    lock();
    if (n > 0xfff0) n = 0xfff0;
    memset(S.cpu.mem + x86_lin(SONG_SEG, 0), 0, 0x10000);
    memcpy(S.cpu.mem + x86_lin(SONG_SEG, 0), song, n);
    free(song);
    S.song_loaded = true;
    S.song_loops = 0;
    S.last_song_ptr = 0;
    drv_call_en(0x16, 0, SONG_SEG, 0);
    unlock();
    return true;
}

void sound_song_stop(void)
{
    lock();
    if (S.song_loaded) drv_call_raw(0x18, 0, SONG_SEG, 0);
    S.song_loaded = false;
    unlock();
}

bool sound_song_playing(void)
{
    if (!S.cpu_ok || !S.song_loaded) return false;
    return drv_word(k_drv[S.device].song_on) != 0;
}

uint32_t sound_song_loops(void) { return S.song_loops; }

void sfx_play(int id)
{
    lock();
    drv_call_en(0, id, 0, 0);
    unlock();
}

void sfx_play_args(int id, int a, int b)
{
    lock();
    drv_call_en(0, id, a, b);
    unlock();
}

void sfx_update(int id, int a, int b)
{
    lock();
    drv_call_en(4, id, a, b);
    unlock();
}

void sfx_stop(int id)
{
    lock();
    drv_call_en(2, id, 0, 0);
    unlock();
}

bool sfx_busy(void)
{
    if (!S.cpu_ok) return false;
    for (int i = 0; i < 4; i++)
        if (drv_word((uint16_t)(k_drv[S.device].slots + 2 * i))) return true;
    return false;
}

static void tick_locked(void)
{
    /* sound_tick 3402:02e2 from the INT 8 handler */
    drv_call_en(6, 0, 0, 0);
    if (S.cpu_ok && S.song_loaded) {
        uint16_t p = drv_word(k_drv[S.device].song_ptr);
        if (p < S.last_song_ptr) S.song_loops++;
        S.last_song_ptr = p;
    }
    S.tick++;
}

void sound_tick(void)
{
    lock();
    tick_locked();
    unlock();
}

/* PC speaker: box-filtered square wave at PIT_HZ / divisor while port 0x61 bits 0-1 are set */
static int16_t spk_sample(void)
{
    if ((S.port61 & 3) != 3 || S.pit_div < 2) {
        S.spk_lp *= 0.995f; /* let the cone settle instead of clicking */
        return (int16_t)(S.spk_lp * 8000);
    }
    double half = S.pit_div / 2.0; /* PIT counts per half period */
    double step = PIT_HZ / RATE;   /* PIT counts per output sample */
    double t = S.spk_phase, end = t + step, acc = 0;
    while (t < end) {
        double seg_end = (floor(t / half) + 1) * half;
        if (seg_end > end) seg_end = end;
        int hi = ((long)floor(t / half) & 1) == 0;
        acc += (seg_end - t) * (hi ? 1 : -1);
        t = seg_end;
    }
    S.spk_phase = fmod(end, (double)S.pit_div);
    float v = (float)(acc / step);
    S.spk_lp = v;
    return (int16_t)(v * 8000);
}

/* Render the samples of one tick (after running it). */
static int render_tick_locked(int16_t *out)
{
    tick_locked();
    S.frac += RATE / TICK_HZ;
    int n = (int)S.frac;
    S.frac -= n;
    for (int i = 0; i < n; i++) {
        if (S.device == SND_ADLIB) {
            int16_t st[2];
            OPL3_GenerateResampled(&S.opl, st);
            int v = st[0] * 2;
            out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        } else {
            out[i] = S.device == SND_PC ? spk_sample() : 0;
        }
    }
    return n;
}

int sound_render(int16_t *out, int ticks)
{
    int total = 0;
    lock();
    for (int t = 0; t < ticks; t++) total += render_tick_locked(out + total);
    unlock();
    return total;
}

int sound_rate(void) { return RATE; }

void sound_log_writes(const char *path)
{
    lock();
    if (S.log) fclose(S.log);
    S.log = path ? fopen(path, "wb") : NULL;
    unlock();
}

/* ---- real-time output (platform.h plat_audio_*): the device thread runs the ticks ---- */
/* Called with the audio lock held. Ticks are rendered whole (about 172 samples); what the
 * device does not take now is kept for its next call. */
static void audio_fill(void *u, int16_t *out, int frames)
{
    (void)u;
    while (frames > 0) {
        if (S.carry_pos >= S.carry_n) {
            S.carry_pos = 0;
            S.carry_n = S.cpu_ok ? render_tick_locked(S.carry) : 0;
            if (S.carry_n == 0) { /* no driver: one tick's worth of silence */
                S.carry_n = 172;
                memset(S.carry, 0, sizeof(int16_t) * (size_t)S.carry_n);
            }
        }
        int k = S.carry_n - S.carry_pos;
        if (k > frames) k = frames;
        memcpy(out, S.carry + S.carry_pos, sizeof(int16_t) * (size_t)k);
        S.carry_pos += k;
        out += k;
        frames -= k;
    }
}

bool sound_audio_open(void)
{
    lock(); /* (a no-op unless a device is already open) */
    S.carry_n = S.carry_pos = 0;
    unlock();
    return plat_audio_open(RATE, 1, audio_fill, NULL);
}

void sound_audio_close(void) { plat_audio_close(); }

void sound_set_port_hook(sound_port_hook hook, void *user)
{
    lock();
    S.hook = hook;
    S.hook_user = user;
    unlock();
}

/* ---- game-side logic (segment 3402) ---- */

void sound_gear(bool long_motion, int32_t clock)
{
    sfx_play(SFX_MECH);
    S.st_mech = -1;
    S.mech_until = clock + (long_motion ? 0x100 : 0x40);
}

void sound_camera(void)
{
    sfx_play(SFX_CAMERA);
    S.st_rotor = 0;
}

void sound_weapon_fired(uint16_t model)
{
    if (model == 0x4e12) { /* cannon shell */
        sfx_play_args(SFX_GUN, 3, 0);
        S.st_rotor = 0;
    } else if (model == 0xa9e4) { /* unguided store */
        sfx_play_args(SFX_DROP, 3, 0);
    } else {
        if (!S.st_mech) sfx_play(SFX_LAUNCH);
        S.engine_pitch = 0; /* the launch sound took the engine's voices: restart it */
    }
}

void sound_impact_near(int manhattan, bool cockpit_hud, bool alt)
{
    if (cockpit_hud || manhattan >= 4) return;
    sfx_play(alt ? SFX_SPLASH : SFX_HIT_NEAR);
}

/* one of the four exclusive warning loops: start/stop it when its condition changes */
static void warn_loop(int want, int *cur, int id)
{
    if (want == *cur) return;
    drv_call_en(want ? 0 : 2, id, 0, 0);
    S.st_ir_msl = S.st_radar_msl = S.st_ir_lock = S.st_radar_lock = 0;
    *cur = want;
}

void sound_update_frame(const sound_frame_in *in)
{
    if (!S.cpu_ok) return;
    lock();
    if (!(S.flags & SND_FLAG_ON)) {
        S.st_mech = S.st_ir_lock = S.st_radar_lock = S.st_ir_msl = S.st_radar_msl = 0;
        S.st_subj_engine = S.engine_pitch = S.st_rotor = 0;
        unlock();
        return;
    }
    int mech = 0, subj_engine = 0, own_engine = 0, rotor = 0;
    if (S.flags & SND_FLAG_ENGINE) {
        switch (in->view_mode) {
        case 0: case 1: case 2: case 6: case 11: case 12: case 14: case 15:
            if (in->player_active && !in->player_dead) own_engine = -1;
            break;
        case 9: own_engine = -1; break;
        case 7: case 8:
            if (!in->subj_visible || !in->subj_has_brain) break;
            switch (in->subj_kind) {
            case 0: subj_engine = -1; break;
            case 1: rotor = -1; break;
            case 2: mech = -1; break;
            case 4:
                if (!in->subj_moving || in->subj_excluded) break;
                if (S.subj_heading / 8 != in->subj_heading / 8) { /* DS:2cc0 */
                    S.subj_heading = in->subj_heading;
                    S.mech_until = in->clock + 0x100;
                }
                break;
            }
            break;
        default: break;
        }
    }
    int radar_msl = 0, ir_msl = 0, radar_lock = 0, ir_lock = 0;
    if (in->cockpit_hud && !in->ejected) {
        if (S.flags & (SND_FLAG_ENGINE | SND_FLAG_WARNINGS)) {
            radar_msl = in->radar_msl != 0;
            ir_msl = in->ir_msl != 0 && !radar_msl;
        }
        if ((S.flags & SND_FLAG_WARNINGS) && !radar_msl && !ir_msl) {
            radar_lock = in->radar_lock != 0;
            ir_lock = in->ir_lock != 0 && !radar_lock;
        }
    }
    warn_loop(radar_lock, &S.st_radar_lock, SFX_RADAR_LOCK);
    warn_loop(ir_lock, &S.st_ir_lock, SFX_IR_LOCK);
    warn_loop(radar_msl, &S.st_radar_msl, SFX_RADAR_LAUNCH);
    warn_loop(ir_msl, &S.st_ir_msl, SFX_IR_LAUNCH);

    if (mech || in->clock < S.mech_until) {
        if (!S.st_mech) drv_call_en(0, SFX_MECH, 0, 0);
        S.st_mech = -1;
        S.st_subj_engine = S.engine_pitch = S.st_rotor = 0;
        unlock();
        return;
    }
    if (S.st_mech) {
        drv_call_en(2, SFX_MECH, 0, 0);
        S.st_mech = 0;
    }
    if (rotor) {
        if (!S.st_rotor) drv_call_en(0, SFX_ROTOR, 0, 0);
        S.st_rotor = rotor;
        subj_engine = own_engine = 0;
    } else if (S.st_rotor) {
        drv_call_en(2, SFX_ROTOR, 0, 0);
        S.st_rotor = 0;
    }
    if (subj_engine) {
        S.st_mech = S.engine_pitch = S.st_rotor = 0;
        if (!S.st_subj_engine) drv_call_en(0, SFX_ENGINE, 0x96 + (in->subj_speed >> 2), 0x96);
        S.st_subj_engine = subj_engine;
        own_engine = 0;
    } else if (S.st_subj_engine) {
        drv_call_en(2, SFX_ENGINE, 0, 0);
        S.st_subj_engine = 0;
    }
    if (own_engine) {
        int pitch = 0, vol = 200;
        if (own_engine == -1) {
            pitch = in->thrust;
            if (pitch >= 25) pitch += abs(in->speed) >> 4;
            pitch *= 2;
            if (pitch > 300) pitch = 300;
        }
        if (in->ejected) pitch = 0, vol = 50;
        if (!S.engine_pitch) drv_call_en(0, SFX_ENGINE, pitch, vol);
        else if (pitch != S.engine_pitch) drv_call_en(4, SFX_ENGINE, pitch, vol);
        S.st_mech = S.st_subj_engine = S.st_rotor = 0;
        S.engine_pitch = pitch;
    } else if (S.engine_pitch) {
        drv_call_en(2, SFX_ENGINE, 0, 0);
        S.engine_pitch = 0;
    }
    unlock();
}
