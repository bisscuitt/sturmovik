/* findrun.exe - write C:\STURM\SD.BAT containing "set SD=<letter>" for the
   first fixed/removable drive (D: .. Z:) that has \RUN.BAT, or "set SD=" if
   none. Critical-error prompts (empty CD drive) are suppressed, which plain
   COMMAND.COM "if exist" cannot do. kernel32 only. */
#include <windows.h>
void __stdcall start(void)
{
    char root[] = "D:\\", path[] = "D:\\RUN.BAT", out[16] = "set SD=";
    HANDLE f; DWORD n; char c; int len = 7;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    for (c = 'D'; c <= 'Z'; c++) {
        UINT t;
        root[0] = path[0] = c;
        t = GetDriveTypeA(root);
        if (t != DRIVE_FIXED && t != DRIVE_REMOVABLE) continue;
        if (GetFileAttributesA(path) != 0xFFFFFFFF) { out[len++] = c; break; }
    }
    out[len++] = '\r'; out[len++] = '\n';
    f = CreateFileA("C:\\STURM\\SD.BAT", GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f != INVALID_HANDLE_VALUE) { WriteFile(f, out, len, &n, 0); CloseHandle(f); }
    ExitProcess(0);
}
