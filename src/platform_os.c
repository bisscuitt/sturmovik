/* Operating-system services of the platform layer that do not need SDL (platform.h, "OS"):
 * config directory, directory creation, the console / Ctrl-C fallback. POSIX and Win32. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L /* sigaction */
#endif
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#else
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ---- config directory ------------------------------------------------------------------ */

const char *plat_config_dir(void)
{
    static char dir[1024];
    if (dir[0]) return dir;
#ifdef _WIN32
    /* %APPDATA%\sturmovik (C:\Users\NAME\AppData\Roaming\sturmovik) */
    const char *a = getenv("APPDATA"), *u = getenv("USERPROFILE");
    if (a && *a) snprintf(dir, sizeof dir, "%s\\sturmovik", a);
    else if (u && *u) snprintf(dir, sizeof dir, "%s\\AppData\\Roaming\\sturmovik", u);
    else snprintf(dir, sizeof dir, ".\\sturmovik");
#else
    /* $XDG_CONFIG_HOME/sturmovik, or ~/.config/sturmovik */
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x) snprintf(dir, sizeof dir, "%s/sturmovik", x);
    else snprintf(dir, sizeof dir, "%s/.config/sturmovik", h ? h : ".");
#endif
    return dir;
}

void plat_config_path(char *buf, size_t n, const char *name)
{
    snprintf(buf, n, "%s" PLAT_SEP "%s", plat_config_dir(), name);
}

/* ---- directories ----------------------------------------------------------------------- */

bool plat_is_sep(char c)
{
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

static int make_dir(const char *path)
{
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0755);
#endif
}

void plat_mkdirs(const char *path)
{
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (plat_is_sep(*p)) {
            char c = *p;
            *p = 0;
#ifdef _WIN32
            bool drive = p - tmp == 2 && tmp[1] == ':'; /* "C:" is not a directory to create */
            if (!drive) make_dir(tmp);
#else
            make_dir(tmp);
#endif
            *p = c;
        }
}

/* ---- console / interrupt ------------------------------------------------------------------
 * SDL turns SIGINT/SIGTERM (Windows: Ctrl-C / Ctrl-Break) into a quit event, which only works
 * while the game polls input. A second signal ends the process at once, so a stuck loop can
 * still be stopped from the terminal. */
#ifdef _WIN32
static volatile LONG g_breaks;
static BOOL WINAPI on_console_ctrl(DWORD ev)
{
    if (ev != CTRL_C_EVENT && ev != CTRL_BREAK_EVENT) return FALSE; /* close/logoff: default */
    if (InterlockedIncrement(&g_breaks) >= 2) ExitProcess(128 + 2);
    return FALSE; /* the first one: on to the CRT's handler, which raises SIGINT for SDL */
}

void plat_break_handler_install(void)
{
    /* handlers added later run first: this one sits in front of the CRT/SDL SIGINT handler */
    SetConsoleCtrlHandler(on_console_ctrl, TRUE);
}

/* The program is linked as a GUI application (no console window when started from Explorer).
 * Started from a console, attach to it so that messages and --export-save - still show there;
 * handles that were redirected (pipes, files, wine's unix stdio) are kept as they are. */
static void reopen_std(DWORD which, FILE *f, const char *mode)
{
    HANDLE h = GetStdHandle(which);
    if (h && h != INVALID_HANDLE_VALUE) return; /* redirected / inherited: use it */
    if (!freopen(which == STD_INPUT_HANDLE ? "CONIN$" : "CONOUT$", mode, f)) return;
    setvbuf(f, NULL, f == stderr ? _IONBF : _IOLBF, 0);
}

void plat_os_init(void)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE), err = GetStdHandle(STD_ERROR_HANDLE);
    bool all = in && in != INVALID_HANDLE_VALUE && out && out != INVALID_HANDLE_VALUE && err && err != INVALID_HANDLE_VALUE;
    if (!all && AttachConsole(ATTACH_PARENT_PROCESS)) {
        reopen_std(STD_INPUT_HANDLE, stdin, "r");
        reopen_std(STD_OUTPUT_HANDLE, stdout, "w");
        reopen_std(STD_ERROR_HANDLE, stderr, "w");
    }
    /* binary stdio, as on POSIX: --export-save - writes the same bytes as to a file, and
     * messages end in "\n" (the console starts a new line on it, pipes see the Linux bytes) */
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
}
#else
static struct sigaction g_prev_sigint, g_prev_sigterm;
static volatile sig_atomic_t g_signals;
static void on_signal(int sig)
{
    if (++g_signals >= 2) _exit(128 + sig);
    const struct sigaction *prev = sig == SIGINT ? &g_prev_sigint : &g_prev_sigterm;
    if (!(prev->sa_flags & SA_SIGINFO) && prev->sa_handler != SIG_DFL && prev->sa_handler != SIG_IGN) prev->sa_handler(sig);
    else _exit(128 + sig);
}

void plat_break_handler_install(void)
{
    struct sigaction sa = {0};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, &g_prev_sigint);
    sigaction(SIGTERM, &sa, &g_prev_sigterm);
}

void plat_os_init(void) {}
#endif
