#include "fixmath.h"

#include "exe.h"

static int16_t g_sin[721]; /* sin(i/8 deg) * 16383, entry 0 is 1 in the shipped table */

int fx_init(void)
{
    uint32_t a = exe_lin(0x3af9, 5);
    if (a + 721 * 2 > g_exe.len) return -1;
    for (int i = 0; i <= 720; i++) g_sin[i] = exe_s16(a + 2u * (unsigned)i);
    return 0;
}

int16_t fx_sin(int a)
{
    if (a < 720) return g_sin[a];
    if (a < 1440) return g_sin[1440 - a];
    if (a < 2160) return (int16_t)-g_sin[a - 1440];
    return (int16_t)-g_sin[2880 - a];
}

int16_t fx_cos(int a)
{
    a += 720;
    if (a >= 2880) a -= 2880;
    return fx_sin(a);
}

int fx_angle_norm(int a)
{
    a %= ANG_FULL;
    if (a < 0) a += ANG_FULL;
    return a;
}
