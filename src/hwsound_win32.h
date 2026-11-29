/* Real sound hardware for the classic Windows backend (platform_win32.c): an OPL2/OPL3 at
 * 0x388/0x389 and the PC speaker (PIT channel 2, port 0x61), driven by the original sound
 * drivers' own port writes through sound_set_port_hook (sound.h).
 *
 * Port access: Windows 9x lets user code execute IN/OUT directly; on NT (2000/XP) only through
 * inpout32.dll (a port driver, loaded at run time when present) and only when opted in.
 * Settings (settings.ini [sound]):
 *   hardware = auto   Windows 9x: real OPL when one answers the AdLib timer detection;
 *                     emulated PC speaker; NT: emulated (default)
 *   hardware = on     real OPL when detected and real PC speaker, on 9x directly, on NT
 *                     through inpout32.dll
 *   hardware = off    always the emulation
 * The choice is logged to stderr. */
#ifndef SU_HWSOUND_WIN32_H
#define SU_HWSOUND_WIN32_H
#include <stdbool.h>

/* Decide, detect and install the port hook (once; later calls do nothing). Call before the
 * first sound_init so that the drivers' initialisation writes reach the hardware. */
void hwsound_setup(void);
/* true when the hook takes over everything `device` (SND_*) outputs: the emulation then only
 * renders silence and the backend just keeps the 256 Hz driver ticks running */
bool hwsound_takes_device(int device);
/* silence the real chip and speaker (key off, registers cleared, speaker gate off) */
void hwsound_reset(void);

#endif
