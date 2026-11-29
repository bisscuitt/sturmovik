/* ddtest.exe OUTFILE - probe DirectDraw / DirectSound / waveOut / midiOut on
   the Win98 VM and write a plain-text report. Built -nostdlib (kernel32,
   user32, gdi32, ddraw, dsound, winmm imports only) so it runs on Win95/98.
   Steps: list display modes, try fullscreen 320x200x8 (Mode X) and
   640x480x8 with a palette and test pattern, list sound devices. */
#define COBJMACROS
#define DIRECTDRAW_VERSION 0x0300
#define DIRECTSOUND_VERSION 0x0300
#include <windows.h>
#include <mmsystem.h>
#include <ddraw.h>
#include <dsound.h>

/* the compiler emits memset for ZeroMemory/struct init; no CRT, so supply it */
void *memset(void *d, int c, unsigned n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }

static char rep[16384];
static int rl;
static void add(const char *s) { while (*s && rl < (int)sizeof rep - 1) rep[rl++] = *s++; }
static void num(unsigned v) { char b[12]; int i = 11; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v); add(b + i); }
static void hex(unsigned v) { char b[11]; int i; b[0] = '0'; b[1] = 'x'; for (i = 0; i < 8; i++) b[2 + i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 15]; b[10] = 0; add(b); }
static void nl(void) { add("\r\n"); }

static HRESULT WINAPI modecb(LPDDSURFACEDESC d, LPVOID ctx)
{
    (void)ctx;
    add("  "); num(d->dwWidth); add("x"); num(d->dwHeight); add("x"); num(d->ddpfPixelFormat.dwRGBBitCount);
    if (d->dwFlags & DDSD_REFRESHRATE && d->dwRefreshRate) { add(" @"); num(d->dwRefreshRate); }
    nl();
    return DDENUMRET_OK;
}

static BOOL CALLBACK dscb(LPGUID g, LPCSTR desc, LPCSTR mod, LPVOID ctx)
{
    (void)g; (void)ctx;
    add("  dsound: "); add(desc); add(" ("); add(mod); add(")"); nl();
    return TRUE;
}

static LRESULT CALLBACK wp(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcA(h, m, w, l); }

static void tryfs(LPDIRECTDRAW dd, HWND hw, int w, int h)
{
    HRESULT r; DDSURFACEDESC sd; LPDIRECTDRAWSURFACE ps = 0; LPDIRECTDRAWPALETTE pal = 0;
    PALETTEENTRY pe[256]; int i, y, x;
    add("set "); num(w); add("x"); num(h); add("x8: ");
    r = IDirectDraw_SetDisplayMode(dd, w, h, 8);
    hex(r); add(r == DD_OK ? " OK" : " FAIL");
    if (r != DD_OK) { nl(); return; }
    for (i = 0; i < 256; i++) { pe[i].peRed = (BYTE)i; pe[i].peGreen = (BYTE)(255 - i); pe[i].peBlue = (BYTE)(i * 4); pe[i].peFlags = 0; }
    ZeroMemory(&sd, sizeof sd); sd.dwSize = sizeof sd; sd.dwFlags = DDSD_CAPS; sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    r = IDirectDraw_CreateSurface(dd, &sd, &ps, 0);
    add(", primary "); hex(r);
    if (r == DD_OK) {
        if (IDirectDraw_CreatePalette(dd, DDPCAPS_8BIT | DDPCAPS_ALLOW256, pe, &pal, 0) == DD_OK)
            IDirectDrawSurface_SetPalette(ps, pal);
        ZeroMemory(&sd, sizeof sd); sd.dwSize = sizeof sd;
        r = IDirectDrawSurface_Lock(ps, 0, &sd, DDLOCK_WAIT, 0);
        add(", lock "); hex(r);
        if (r == DD_OK) {
            add(" pitch "); num(sd.lPitch);
            for (y = 0; y < h; y++) {
                BYTE *row = (BYTE *)sd.lpSurface + y * sd.lPitch;
                for (x = 0; x < w; x++) row[x] = (BYTE)((x * 256 / w) ^ ((y / 16) & 1 ? 0x80 : 0));
            }
            IDirectDrawSurface_Unlock(ps, 0);
        }
        Sleep(4000); /* host screenshots this */
        if (pal) IDirectDrawPalette_Release(pal);
        IDirectDrawSurface_Release(ps);
    }
    nl();
    IDirectDraw_RestoreDisplayMode(dd);
}

void __stdcall start(void)
{
    const char *cl = GetCommandLineA(), *out;
    HINSTANCE hi = GetModuleHandleA(0); WNDCLASSA wc; HWND hw; LPDIRECTDRAW dd = 0; HRESULT r;
    DDCAPS hc, he; HANDLE f; DWORD n; UINT i, nd; WAVEOUTCAPSA woc; MIDIOUTCAPSA moc;
    if (*cl == '"') { cl++; while (*cl && *cl != '"') cl++; if (*cl) cl++; } else while (*cl && *cl != ' ') cl++;
    while (*cl == ' ') cl++;
    out = *cl ? cl : "DDTEST.TXT";

    ZeroMemory(&wc, sizeof wc); wc.lpfnWndProc = wp; wc.hInstance = hi; wc.lpszClassName = "ddtest";
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassA(&wc);
    hw = CreateWindowExA(WS_EX_TOPMOST, "ddtest", "ddtest", WS_POPUP | WS_VISIBLE, 0, 0,
                         GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), 0, 0, hi, 0);

    r = DirectDrawCreate(0, &dd, 0);
    add("DirectDrawCreate "); hex(r); nl();
    if (r == DD_OK) {
        ZeroMemory(&hc, sizeof hc); ZeroMemory(&he, sizeof he); hc.dwSize = he.dwSize = sizeof hc;
        r = IDirectDraw_GetCaps(dd, &hc, &he);
        add("GetCaps "); hex(r); add(" hw caps "); hex(hc.dwCaps); add(" hw vidmem "); num(hc.dwVidMemTotal); nl();
        add("display modes:"); nl();
        IDirectDraw_EnumDisplayModes(dd, 0, 0, 0, modecb);
        r = IDirectDraw_SetCooperativeLevel(dd, hw, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_ALLOWMODEX);
        add("SetCooperativeLevel(fullscreen|modex) "); hex(r); nl();
        add("display modes incl. Mode X:"); nl();
        IDirectDraw_EnumDisplayModes(dd, 0, 0, 0, modecb);
        tryfs(dd, hw, 320, 200);
        tryfs(dd, hw, 320, 240);
        tryfs(dd, hw, 640, 480);
        IDirectDraw_SetCooperativeLevel(dd, hw, DDSCL_NORMAL);
        IDirectDraw_Release(dd);
    }
    add("DirectSoundEnumerate:"); nl();
    r = DirectSoundEnumerateA(dscb, 0);
    add("  -> "); hex(r); nl();
    nd = waveOutGetNumDevs(); add("waveOut devices: "); num(nd); nl();
    for (i = 0; i < nd; i++) if (waveOutGetDevCapsA(i, &woc, sizeof woc) == 0) { add("  "); add(woc.szPname); nl(); }
    nd = midiOutGetNumDevs(); add("midiOut devices: "); num(nd); nl();
    for (i = 0; i < nd; i++) if (midiOutGetDevCapsA(i, &moc, sizeof moc) == 0) {
        add("  "); add(moc.szPname); add(" tech "); num(moc.wTechnology); nl(); }

    f = CreateFileA(out, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f != INVALID_HANDLE_VALUE) { WriteFile(f, rep, rl, &n, 0); CloseHandle(f); }
    DestroyWindow(hw);
    ExitProcess(0);
}
