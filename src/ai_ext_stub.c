/* Stand-ins for the weapons/effects services of ai_ext.h until the weapons stage provides them
 * (weak symbols: a real definition elsewhere wins). The threat counters drive the cockpit lamps
 * and the sound warnings already; launches, explosions and smoke do nothing yet. */
#include "ai_ext.h"

#include "cockpit.h"
#include "exe.h"
#include "game.h"
#include "sound.h"

#define WEAK __attribute__((weak))

static uint16_t s_illum_until[4]; /* DS:b6b6[4] */

WEAK bool ai_ext_launch(uint16_t def, uint16_t launcher, uint16_t target, const int32_t pos[3], int32_t speed,
                        int16_t heading, int16_t pitch)
{
    (void)def, (void)launcher, (void)target, (void)pos, (void)speed, (void)heading, (void)pitch;
    return true;
}

WEAK void ai_ext_threat_lock(uint16_t def, int delta)
{
    unsigned i = exe_u8(exe_dsa((uint16_t)(def + 6)));
    if (i >= 4) return;
    g_threat_lock[i] = (int16_t)(g_threat_lock[i] + delta);
    if (g_threat_lock[i] < 0) g_threat_lock[i] = 0;
}

WEAK void ai_ext_threat_illuminate(uint16_t def)
{
    unsigned i = exe_u8(exe_dsa(def));
    if (i >= 4) return;
    g_threat_illum[i] = 1;
    s_illum_until[i] = (uint16_t)(g_game.clock_sec + 3);
}

/* game_clock_tick 1068:ae28 clears the expired illuminations (DS:e64c against DS:b6b6) */
WEAK void ai_ext_clock_tick(uint16_t clock_sec)
{
    for (int i = 0; i < 4; i++)
        if (g_threat_illum[i] && s_illum_until[i] <= clock_sec) g_threat_illum[i] = 0;
}

WEAK int ai_ext_threat_locks(int seeker) { return seeker >= 0 && seeker < 4 ? g_threat_lock[seeker] : 0; }
WEAK bool ai_ext_threat_illuminated(int seeker) { return seeker >= 0 && seeker < 4 && g_threat_illum[seeker]; }
WEAK void ai_ext_explosion(const int32_t pos[3], int kind, int flag, uint16_t obj) { (void)pos, (void)kind, (void)flag, (void)obj; }
WEAK void ai_ext_smoke(const int32_t pos[3], int kind) { (void)pos, (void)kind; }
WEAK void ai_ext_crater(int32_t x, int32_t z) { (void)x, (void)z; }
WEAK void ai_ext_ground_kill(uint16_t obj) { (void)obj; }
WEAK void ai_ext_message(const char *text) { game_message(text, 4); }
WEAK void ai_ext_launch_sound(uint16_t def) { sound_weapon_fired(exe_u16(exe_dsa((uint16_t)(def + 0x16)))); }
WEAK void ai_ext_sfx(int id) { sfx_play(id); }
