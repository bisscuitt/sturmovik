/* The AI's services (ai_ext.h) on top of the weapons stage (src/weapons.h). */
#include "ai_ext.h"

#include "cockpit.h"
#include "exe.h"
#include "game.h"
#include "sound.h"
#include "weapons.h"

bool ai_ext_launch(uint16_t def, uint16_t launcher, uint16_t target, const int32_t pos[3], int32_t speed,
                   int16_t heading, int16_t pitch)
{
    return weapons_launch(def, launcher, speed, pos, heading, pitch, target);
}
void ai_ext_threat_lock(uint16_t def, int delta) { weapons_threat_lock(def, delta); }
void ai_ext_threat_illuminate(uint16_t def) { weapons_threat_illuminate(def); }
void ai_ext_clock_tick(uint16_t clock_sec) { (void)clock_sec; } /* weapons.c expires DS:e64c */
int ai_ext_threat_locks(int seeker) { return seeker >= 0 && seeker < 4 ? g_threat_lock[seeker] : 0; }
bool ai_ext_threat_illuminated(int seeker) { return seeker >= 0 && seeker < 4 && g_threat_illum[seeker]; }
/* spawn_explosion 389f: [bp+0x10] -> record +0xd (smoke), [bp+0x12] -> +0xc (big) */
void ai_ext_explosion(const int32_t pos[3], int kind, int flag, uint16_t obj)
{
    (void)obj;
    weapons_explosion(pos, kind != 0, flag != 0);
}
void ai_ext_smoke(const int32_t pos[3], int kind) { weapons_puff(pos, kind); }
void ai_ext_crater(int32_t x, int32_t z) { weapons_crater(x, z); }
void ai_ext_ground_kill(uint16_t obj) { weapons_object_wrecked(obj); }
void ai_ext_message(const char *text) { game_message(text, 4); }
void ai_ext_launch_sound(uint16_t def) { sound_weapon_fired(exe_u16(exe_dsa((uint16_t)(def + 0x16)))); }
void ai_ext_sfx(int id) { sfx_play(id); }
