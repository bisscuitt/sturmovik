/* w98shut.exe [r] - power off (or reboot with 'r') Windows 9x, forcing apps closed.
   Built -nostdlib: imports only kernel32/user32 so it loads on Windows 95/98. */
#include <windows.h>
void __stdcall start(void)
{
    const char *cl = GetCommandLineA();
    UINT f = EWX_SHUTDOWN | EWX_POWEROFF | EWX_FORCE;
    /* skip program name */
    if (*cl == '"') { cl++; while (*cl && *cl != '"') cl++; if (*cl) cl++; }
    else while (*cl && *cl != ' ') cl++;
    while (*cl == ' ') cl++;
    if (*cl == 'r' || *cl == 'R') f = EWX_REBOOT | EWX_FORCE;
    ExitWindowsEx(f, 0);
    ExitProcess(0);
}
