/* Real OPL / PC speaker for the classic Windows backend: see hwsound_win32.h.
 *
 * The original drivers (adldrive.drv / ibmdrive.drv) run on the 8086 interpreter in sound.c;
 * every OUT they make is offered to the hook below first. With real hardware the hook writes
 * the port and returns true, so the emulation never sees it (its output is then silence).
 *
 * Register-write timing: the OPL2 needs ~3.3 us after an address write and ~23 us after a data
 * write before the next access. The AdLib driver waits by reading the status port a number of
 * times (driver fn 0x1e sets the count from the original's CPU benchmark), but on the
 * interpreter those reads are emulated and take no real time, so the hook makes the classic
 * delay itself: 6 status reads after the address and 35 after the data (an ISA read takes about
 * 1 us whatever the CPU speed). Port reads of the driver (OPL status, port 0x61) stay emulated:
 * the driver only uses them for these delays and to keep the other bits of port 0x61, which the
 * hook keeps from the real port instead. */
/* (only in the classic Windows build: the test harnesses compile all of src/ natively) */
#if defined(_WIN32) && defined(STURMOVIK_CLASSIC_WIN)
#include "hwsound_win32.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "compat.h"
#include "platform.h"
#include "settings.h"
#include "sound.h"

#define OPL_ADDR 0x388
#define OPL_DATA 0x389

static bool g_done;          /* hwsound_setup ran */
static bool g_opl, g_spk;    /* the hook takes the OPL / the PC speaker ports */
static bool g_reset_registered;

/* ---- port access: direct IN/OUT (Windows 9x) or inpout32.dll (NT) ---------------------- */
typedef void(__stdcall *out32_fn)(short port, short data);
typedef short(__stdcall *inp32_fn)(short port);
static out32_fn p_out32;
static inp32_fn p_inp32;

#if defined(__i386__) || defined(__x86_64__)
static inline void io_out(uint16_t port, uint8_t v) { __asm__ volatile("outb %0, %w1" : : "a"(v), "Nd"(port)); }
static inline uint8_t io_in(uint16_t port)
{
    uint8_t v;
    __asm__ volatile("inb %w1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
#define HAVE_IO 1
#else
static inline void io_out(uint16_t port, uint8_t v) { (void)port, (void)v; }
static inline uint8_t io_in(uint16_t port) { return (void)port, 0xff; }
#define HAVE_IO 0
#endif

static void port_out(uint16_t port, uint8_t v)
{
    if (p_out32) p_out32((short)port, (short)v);
    else io_out(port, v);
}

static uint8_t port_in(uint16_t port)
{
    if (p_inp32) return (uint8_t)p_inp32((short)port);
    return io_in(port);
}

static void status_reads(int n)
{
    for (int i = 0; i < n; i++) (void)port_in(OPL_ADDR);
}

static void opl_write(uint8_t reg, uint8_t v)
{
    port_out(OPL_ADDR, reg);
    status_reads(6);
    port_out(OPL_DATA, v);
    status_reads(35);
}

static void wait_us(unsigned us)
{
    LARGE_INTEGER f, t0, t;
    if (QueryPerformanceFrequency(&f) && f.QuadPart > 0 && QueryPerformanceCounter(&t0)) {
        do QueryPerformanceCounter(&t);
        while ((uint64_t)(t.QuadPart - t0.QuadPart) * 1000000u < (uint64_t)f.QuadPart * us);
    } else {
        status_reads((int)us * 2); /* ~1 us per ISA read */
    }
}

/* ---- the probe runs under a guard: an IN/OUT that faults (no I/O permission, e.g. Wine told
 * to be Windows 98) is skipped and counted instead of ending the program ------------------- */
static volatile LONG g_faults;

static LONG WINAPI io_fault_filter(EXCEPTION_POINTERS *ep)
{
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
#if defined(_WIN64)
    uint8_t *ip = (uint8_t *)ep->ContextRecord->Rip;
#elif defined(__i386__)
    uint8_t *ip = (uint8_t *)ep->ContextRecord->Eip;
#else
    uint8_t *ip = NULL;
#endif
    if (!ip) return EXCEPTION_CONTINUE_SEARCH;
    int len = (ip[0] >= 0xec && ip[0] <= 0xef) ? 1 : (ip[0] >= 0xe4 && ip[0] <= 0xe7) ? 2 : 0; /* in/out dx / imm8 */
    if (!len) return EXCEPTION_CONTINUE_SEARCH;
    InterlockedIncrement(&g_faults);
#if defined(_WIN64)
    ep->ContextRecord->Rip += len;
    if (ip[0] == 0xec || ip[0] == 0xe4) ep->ContextRecord->Rax |= 0xff; /* a read: open bus */
#elif defined(__i386__)
    ep->ContextRecord->Eip += len;
    if (ip[0] == 0xec || ip[0] == 0xe4) ep->ContextRecord->Eax |= 0xff;
#endif
    return EXCEPTION_CONTINUE_EXECUTION;
}

/* the standard AdLib detection: timer 1 must set status bits 7 and 6 after ~80 us */
static bool opl_detect(bool *opl3)
{
    opl_write(0x04, 0x60); /* mask and reset both timers */
    opl_write(0x04, 0x80); /* reset the IRQ flags */
    uint8_t s1 = port_in(OPL_ADDR);
    opl_write(0x02, 0xff); /* timer 1 count */
    opl_write(0x04, 0x21); /* start timer 1 */
    wait_us(100);
    uint8_t s2 = port_in(OPL_ADDR);
    opl_write(0x04, 0x60);
    opl_write(0x04, 0x80);
    *opl3 = (s2 & 0x06) == 0; /* OPL2 reads bits 1-2 set, OPL3 clear */
    return (s1 & 0xe0) == 0x00 && (s2 & 0xe0) == 0xc0;
}

static bool guarded_detect(bool *opl3)
{
    LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(io_fault_filter);
    g_faults = 0;
    bool found = opl_detect(opl3);
    SetUnhandledExceptionFilter(prev);
    return found && g_faults == 0;
}

/* ---- the hook ----------------------------------------------------------------------------- */
static bool port_hook(void *user, uint16_t port, uint8_t v)
{
    (void)user;
    switch (port) {
    case OPL_ADDR:
        if (!g_opl) return false;
        port_out(OPL_ADDR, v);
        status_reads(6);
        return true;
    case OPL_DATA:
        if (!g_opl) return false;
        port_out(OPL_DATA, v);
        status_reads(35);
        return true;
    /* the speaker ports are written to the hardware and still passed on (false), so the
     * emulation keeps the state the driver reads back (port 0x61); its output is discarded in
     * that mode (the pacer, platform_win32.c) */
    case 0x42: /* PIT channel 2 divisor (lo, hi) */
        if (g_spk) port_out(0x42, v);
        return false;
    case 0x43: /* PIT command: only channel 2's; channel 0 is the system timer */
        if (g_spk && (v & 0xc0) == 0x80) port_out(0x43, v);
        return false;
    case 0x61: /* speaker gate and data (bits 0-1); the other bits are the system's */
        if (g_spk) port_out(0x61, (uint8_t)((port_in(0x61) & ~3u) | (v & 3u)));
        return false;
    default: return false;
    }
}

void hwsound_reset(void)
{
    if (!g_opl && !g_spk) return;
    plat_audio_lock();
    if (g_opl) {
        for (uint8_t r = 0xb0; r <= 0xb8; r++) opl_write(r, 0x00); /* key off */
        for (unsigned r = 0x20; r <= 0xf5; r++) opl_write((uint8_t)r, (r >= 0x40 && r <= 0x55) ? 0x3f : 0x00);
        opl_write(0xbd, 0x00);
        opl_write(0x08, 0x00);
        opl_write(0x01, 0x00);
    }
    if (g_spk) port_out(0x61, (uint8_t)(port_in(0x61) & ~3u));
    plat_audio_unlock();
}

static void reset_at_exit(void) { hwsound_reset(); }

void hwsound_setup(void)
{
    if (g_done) return;
    g_done = true;
    const char *mode = settings_str("sound", "hardware", "auto");
    bool on = !strcasecmp(mode, "on") || !strcasecmp(mode, "true") || !strcasecmp(mode, "yes") || !strcmp(mode, "1");
    bool off = !strcasecmp(mode, "off") || !strcasecmp(mode, "false") || !strcasecmp(mode, "no") || !strcmp(mode, "0");
    if (!on && !off && strcasecmp(mode, "auto"))
        fprintf(stderr, "settings: [sound] hardware = %s: not auto, on or off; using auto\n", mode);
    bool win9x = (GetVersion() & 0x80000000u) != 0;
    if (off) {
        fprintf(stderr, "sound: hardware = off: AdLib and PC speaker are emulated\n");
        return;
    }
    const char *how;
    if (win9x) {
        if (!HAVE_IO) return;
        how = "Windows 9x, direct port I/O";
    } else {
        if (!on) {
            fprintf(stderr, "sound: emulated AdLib / PC speaker (Windows NT; [sound] hardware = on with inpout32.dll "
                            "next to the program drives a real OPL)\n");
            return;
        }
#ifdef _WIN64
        static const char *const dlls[] = {"inpoutx64.dll", "inpout32.dll"};
#else
        static const char *const dlls[] = {"inpout32.dll"};
#endif
        HMODULE lib = NULL;
        for (size_t i = 0; i < sizeof dlls / sizeof dlls[0] && !lib; i++) lib = LoadLibraryA(dlls[i]);
        if (lib) {
            p_out32 = (out32_fn)(void (*)(void))GetProcAddress(lib, "Out32");
            p_inp32 = (inp32_fn)(void (*)(void))GetProcAddress(lib, "Inp32");
        }
        if (!p_out32 || !p_inp32) {
            fprintf(stderr, "sound: hardware = on, but Windows NT needs inpout32.dll (with its driver) for port I/O; "
                            "AdLib and PC speaker are emulated\n");
            p_out32 = NULL, p_inp32 = NULL;
            return;
        }
        how = "Windows NT, inpout32.dll";
    }
    bool opl3 = false, io_ok = true;
    if (win9x) {
        g_opl = guarded_detect(&opl3);
        io_ok = g_faults == 0; /* (a 9x that faults on IN/OUT, e.g. Wine told to be 98: no ports at all) */
    } else {
        g_opl = opl_detect(&opl3);
    }
    (void)opl3;
    /* Only OPL2 registers are ever written (bank 0 through 0x388/0x389: the hook sees no other
     * ports), so an OPL3 is driven as an OPL2. OPL2 or OPL3 is not reported: the usual hint, status
     * bits 1-2 (set on a real OPL2, clear on an OPL3), reads 0 on emulated OPL2s such as QEMU's. */
    if (g_opl) fprintf(stderr, "sound: real OPL2-compatible FM chip at 0x388 (%s): AdLib music and effects play on it\n", how);
    else fprintf(stderr, "sound: no OPL answers at 0x388 (%s): AdLib is emulated\n", how);
    /* the speaker cannot be detected: real only when asked for */
    g_spk = on && io_ok;
    fprintf(stderr, "sound: PC speaker %s\n", g_spk ? "on the real speaker (ports 0x42/0x43/0x61)" : !io_ok ? "emulated (no port access)" : "emulated (hardware = on for the real one)");
    if (!g_opl && !g_spk) return;
    sound_set_port_hook(port_hook, NULL);
    if (!g_reset_registered) atexit(reset_at_exit);
    g_reset_registered = true;
}

bool hwsound_takes_device(int device)
{
    return (device == SND_ADLIB && g_opl) || (device == SND_PC && g_spk);
}

#else
typedef int su_empty_translation_unit;
#endif
