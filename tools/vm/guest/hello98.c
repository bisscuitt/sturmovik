/* hello98.exe OUTFILE - tiny Win32 GUI smoke test for the Win98 VM.
   Opens a window, paints text, queries the display mode, writes a report
   to OUTFILE, closes itself after ~4 s. kernel32/user32/gdi32 only. */
#include <windows.h>
static char report[1024];
static int rlen;
static void add(const char *s) { while (*s && rlen < (int)sizeof report - 1) report[rlen++] = *s++; }
static void addnum(unsigned v) { char b[12]; int i = 11; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v); add(b + i); }
static LRESULT CALLBACK wp(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_PAINT) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        TextOutA(dc, 10, 10, "hello98: Win32 GUI works on this VM", 35);
        EndPaint(h, &ps); return 0;
    }
    if (m == WM_TIMER) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}
void __stdcall start(void)
{
    const char *cl = GetCommandLineA(); const char *out;
    HINSTANCE hi = GetModuleHandleA(0); WNDCLASSA wc = {0}; HWND h; MSG msg;
    HDC sdc; OSVERSIONINFOA vi; HANDLE f; DWORD n;
    if (*cl == '"') { cl++; while (*cl && *cl != '"') cl++; if (*cl) cl++; }
    else while (*cl && *cl != ' ') cl++;
    while (*cl == ' ') cl++;
    out = *cl ? cl : "HELLO98.TXT";
    wc.lpfnWndProc = wp; wc.hInstance = hi; wc.lpszClassName = "hello98";
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH); wc.hCursor = LoadCursorA(0, (LPCSTR)IDC_ARROW);
    RegisterClassA(&wc);
    h = CreateWindowA("hello98", "hello98", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 400, 120, 0, 0, hi, 0);
    SetTimer(h, 1, 4000, 0);
    vi.dwOSVersionInfoSize = sizeof vi; GetVersionExA(&vi);
    sdc = GetDC(0);
    add("hello98 ok\r\nversion "); addnum(vi.dwMajorVersion); add("."); addnum(vi.dwMinorVersion);
    add(" build "); addnum(vi.dwBuildNumber & 0xffff); add(" platform "); addnum(vi.dwPlatformId);
    add(" csd '"); add(vi.szCSDVersion); add("'\r\nscreen ");
    addnum(GetDeviceCaps(sdc, HORZRES)); add("x"); addnum(GetDeviceCaps(sdc, VERTRES));
    add("x"); addnum(GetDeviceCaps(sdc, BITSPIXEL)); add("bpp\r\n");
    ReleaseDC(0, sdc);
    while (GetMessageA(&msg, 0, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    add("window closed normally\r\n");
    f = CreateFileA(out, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f != INVALID_HANDLE_VALUE) { WriteFile(f, report, rlen, &n, 0); CloseHandle(f); }
    ExitProcess(0);
}
