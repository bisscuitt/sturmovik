/* Classic Windows backend (STURMOVIK_BACKEND=win32): platform.h on plain Win32, no SDL, for
 * Windows 98 SE / ME / 2000 / XP and later. Selected instead of platform_sdl.c at configure
 * time; it reports exactly the codes the SDL backend does (keymap.h, sdl_keys.h).
 *
 *  video   a window, the 8-bit picture blitted with GDI StretchDIBits (works on every display),
 *          letterboxed with pixels 1.2 times as tall as wide (320x200 shown as 320x240).
 *          Fullscreen: DirectDraw (ddraw.dll loaded at run time, the DirectX 1 interfaces) in
 *          640x480 with 8 bits per pixel and the game palette; if that fails, a borderless
 *          window over the whole screen with the same GDI blit. Alt+Enter switches.
 *  input   keyboard from window messages (the PC scancodes in lParam); joystick through
 *          winmm joyGetPosEx (every Windows since 95). A joystick is a plain joystick to
 *          controls.c ([joystick] bindings), as SDL treats one without a gamepad mapping.
 *  audio   DirectSound (dsound.dll at run time, a looping buffer topped up by a thread), else
 *          winmm waveOut (a thread refilling 20 ms buffers); the audio lock is a critical
 *          section. With a real OPL / PC speaker (hwsound_win32.c) a pacer thread just runs
 *          the driver ticks in real time.
 *  timing  QueryPerformanceCounter (timeGetTime if it is missing), timeBeginPeriod(1).
 *  headless (--headless, the test suites): no window, no devices, nothing but the clock and
 *          the screenshots, like the SDL backend with its dummy drivers.
 *
 * Only ANSI (...A) functions are used and every DLL besides KERNEL32 / USER32 / GDI32 / WINMM /
 * MSVCRT is loaded with LoadLibrary, so the program loads on Windows 98 SE
 * (tools/check-imports.sh). */
/* (only in the classic Windows build: the test harnesses compile all of src/ natively) */
#if defined(_WIN32) && defined(STURMOVIK_NO_SDL)
#include "platform.h"

#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#define DIRECTSOUND_VERSION 0x0500
#define DIRECTDRAW_VERSION 0x0300
#include <windows.h>
#include <mmsystem.h>
#include <ddraw.h>
#include <dsound.h>
#include <process.h>

#include "controls.h"
#include "hwsound_win32.h"
#include "keymap.h"
#include "sdl_keys.h"
#include "sound.h"

static bool g_headless;
static HINSTANCE g_inst;
static HWND g_hwnd;
static int g_win_w, g_win_h; /* plat_set_window: client size wanted (0 = default) */
static bool g_fullscreen;    /* wanted / current mode */
static bool g_timer_period;

/* ---- clock ----------------------------------------------------------------------------- */
static bool g_clock_init, g_have_qpc;
static LARGE_INTEGER g_qpf, g_qp0;
static DWORD g_tgt0;

static void clock_init(void)
{
    if (g_clock_init) return;
    g_clock_init = true;
    g_have_qpc = QueryPerformanceFrequency(&g_qpf) && g_qpf.QuadPart > 0 && QueryPerformanceCounter(&g_qp0);
    g_tgt0 = timeGetTime();
}

uint64_t plat_ticks_ns(void)
{
    clock_init();
    if (g_have_qpc) {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        uint64_t d = t.QuadPart > g_qp0.QuadPart ? (uint64_t)(t.QuadPart - g_qp0.QuadPart) : 0, f = (uint64_t)g_qpf.QuadPart;
        uint64_t ns = d / f * 1000000000u + d % f * 1000000000u / f;
        static uint64_t last; /* (a QPC that steps back on some multi-CPU XP machines: stay monotonic) */
        if (ns < last) ns = last;
        last = ns;
        return ns;
    }
    return (uint64_t)(DWORD)(timeGetTime() - g_tgt0) * 1000000u;
}

uint64_t plat_ticks_ms(void) { return plat_ticks_ns() / 1000000u; }

static void timer_period(void)
{
    if (!g_timer_period) timeBeginPeriod(1);
    g_timer_period = true;
}

void plat_delay(uint32_t ms)
{
    timer_period();
    Sleep(ms);
}

const char *plat_base_path(void)
{
    static char path[MAX_PATH + 1];
    if (path[0]) return path;
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return path[0] = 0, NULL;
    path[n] = 0;
    char *s = strrchr(path, '\\');
    if (!s) return path[0] = 0, NULL;
    s[1] = 0;
    return path;
}

/* ---- events -----------------------------------------------------------------------------
 * The window procedure and the joystick poll queue events; the poll functions take them one
 * key at a time, as from SDL's queue (later events stay queued for the next poll). */
enum { EV_KEY = 1, EV_QUIT, EV_JOYBUTTON };
typedef struct {
    uint8_t type;
    bool shift, ctrl, repeat;
    unsigned key; /* SDL key code */
    int scan;     /* keymap.h scan (0 if none) */
    int button;
} event;
static event g_q[256];
static unsigned g_qhead, g_qtail;
static volatile LONG g_signals; /* SIGINT / SIGTERM, turned into one quit event each */

static void push_event(const event *e)
{
    if (g_qtail - g_qhead >= sizeof g_q / sizeof g_q[0]) return; /* full: drop */
    g_q[g_qtail++ % (sizeof g_q / sizeof g_q[0])] = *e;
}

static bool pop_event(event *e)
{
    if (g_qhead == g_qtail) return false;
    *e = g_q[g_qhead++ % (sizeof g_q / sizeof g_q[0])];
    return true;
}

static void on_signal(int sig)
{
    InterlockedIncrement(&g_signals);
    signal(sig, on_signal); /* (the CRT resets it to the default) */
}

/* SDL key code and keymap scan of a key from its PC scancode (lParam bits 16-24) and virtual key */
static unsigned sdl_key(int sc, bool ext, WPARAM vk, int *scan)
{
    *scan = 0;
    if (!ext) {
        if (sc >= 0x3b && sc <= 0x44) return *scan = sc, SDLK_F1 + (unsigned)(sc - 0x3b);
        if (sc >= 0x47 && sc <= 0x53) { /* the keypad (NumLock either way, like SDL's KP_ codes) */
            static const unsigned kp[] = {SDLK_KP_7, SDLK_KP_8, SDLK_KP_9, SDLK_KP_MINUS, SDLK_KP_4, SDLK_KP_5,
                                          SDLK_KP_6, SDLK_KP_PLUS, SDLK_KP_1, SDLK_KP_2, SDLK_KP_3, SDLK_KP_0, SDLK_KP_PERIOD};
            *scan = sc;
            return kp[sc - 0x47];
        }
        switch (sc) {
        case 0x57: return *scan = 0x85, SDLK_F11;
        case 0x58: return *scan = 0x86, SDLK_F12;
        case 0x01: return SDLK_ESCAPE;
        case 0x0e: return SDLK_BACKSPACE;
        case 0x0f: return SDLK_TAB;
        case 0x1c: return SDLK_RETURN;
        case 0x39: return SDLK_SPACE;
        case 0x37: return SDLK_KP_MULTIPLY;
        case 0x1d: return SDLK_LCTRL;
        case 0x2a: return SDLK_LSHIFT;
        case 0x36: return SDLK_RSHIFT;
        case 0x38: return SDLK_LALT;
        case 0x3a: return SDLK_CAPSLOCK;
        case 0x45: return vk == VK_PAUSE ? SDLK_PAUSE : SDLK_NUMLOCKCLEAR;
        case 0x46: return SDLK_SCROLLLOCK;
        default: break;
        }
    } else {
        if (sc >= 0x47 && sc <= 0x53) { /* the cursor block: same scancodes as the keypad */
            *scan = sc;
            switch (sc) {
            case 0x47: return SDLK_HOME;
            case 0x48: return SDLK_UP;
            case 0x49: return SDLK_PAGEUP;
            case 0x4b: return SDLK_LEFT;
            case 0x4d: return SDLK_RIGHT;
            case 0x4f: return SDLK_END;
            case 0x50: return SDLK_DOWN;
            case 0x51: return SDLK_PAGEDOWN;
            case 0x52: return SDLK_INSERT;
            case 0x53: return SDLK_DELETE;
            default: *scan = 0; return 0;
            }
        }
        switch (sc) {
        case 0x1c: return SDLK_KP_ENTER;
        case 0x35: return SDLK_KP_DIVIDE;
        case 0x1d: return SDLK_RCTRL;
        case 0x38: return SDLK_RALT;
        case 0x5b: return SDLK_LGUI;
        case 0x5c: return SDLK_RGUI;
        case 0x5d: return SDLK_APPLICATION;
        case 0x37: return SDLK_PRINTSCREEN;
        case 0x45: return SDLK_NUMLOCKCLEAR; /* (NumLock is extended, Pause is not) */
        default: break;
        }
    }
    /* the rest: the layout's unshifted character (SDL's key codes are the same) */
    if (vk >= 'A' && vk <= 'Z') return (unsigned)(vk - 'A' + 'a');
    if (vk >= '0' && vk <= '9') return (unsigned)vk;
    UINT ch = MapVirtualKeyA((UINT)vk, 2 /* MAPVK_VK_TO_CHAR */) & 0x7fffu; /* (dead key: bit 31 on NT, bit 15 on 9x) */
    if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    return ch >= 0x20 && ch != 0x7f ? ch : 0;
}

/* ---- video ------------------------------------------------------------------------------ */
typedef HRESULT(WINAPI *ddcreate_fn)(GUID *, LPDIRECTDRAW *, IUnknown *);
static struct {
    HMODULE lib;
    LPDIRECTDRAW dd;
    LPDIRECTDRAWSURFACE prim;
    LPDIRECTDRAWPALETTE pal;
    PALETTEENTRY entries[256];
    int w, h;
    bool active;
} g_dd;

static struct {
    BITMAPINFOHEADER h;
    RGBQUAD colors[256];
} g_bmi;
/* the same header with palette indices (DIB_PAL_COLORS) for desktops with 256 colours or fewer */
static struct {
    BITMAPINFOHEADER h;
    WORD index[256];
} g_bmi_pal;
/* 8-bit desktops: a logical palette from the game palette (PC_NOCOLLAPSE: as many own system
 * palette entries as Windows gives besides its 20 static colours), selected and realised before
 * every blit, the DIB pixels naming its entries; WM_QUERYNEWPALETTE / WM_PALETTECHANGED realise
 * it again when the focus or another program's palette changes the system palette */
static HPALETTE g_hpal;
static uint8_t g_hpal_rgb[768];
static uint8_t *g_dib;       /* the last frame, bottom-up rows of DWORD-aligned stride */
static size_t g_dib_size;
static int g_pic_w, g_pic_h; /* its size */
static RECT g_saved_rect;    /* the window's place before fullscreen */
static bool g_gdi_full;      /* fullscreen without DirectDraw: a borderless window */

#define WINDOW_STYLE (WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN)

/* the letterbox of a w x h picture (pixels 1.2 times as tall) in a cw x ch area */
static void letterbox(int w, int h, int cw, int ch, RECT *r)
{
    int ah = h * 6 / 5;
    int dw = cw, dh = (int)((long long)cw * ah / w);
    if (dh > ch) dh = ch, dw = (int)((long long)ch * w / ah);
    r->left = (cw - dw) / 2, r->top = (ch - dh) / 2;
    r->right = r->left + dw, r->bottom = r->top + dh;
}

static bool palette_display(HDC dc) { return (GetDeviceCaps(dc, RASTERCAPS) & RC_PALETTE) != 0; }

/* the logical palette of the current game palette (created or updated), NULL on failure */
static HPALETTE game_palette(void)
{
    const uint8_t *pal = g_hpal_rgb;
    struct {
        WORD version, n;
        PALETTEENTRY e[256];
    } lp;
    lp.version = 0x300, lp.n = 256;
    for (int i = 0; i < 256; i++) lp.e[i] = (PALETTEENTRY){pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2], PC_NOCOLLAPSE};
    if (!g_hpal) g_hpal = CreatePalette((LOGPALETTE *)&lp);
    else SetPaletteEntries(g_hpal, 0, 256, lp.e);
    return g_hpal;
}

/* select and realise the game palette into dc; returns the realised count (-1 = no palette) */
static int realize(HDC dc, bool background)
{
    if (!g_hpal || !palette_display(dc)) return -1;
    SelectPalette(dc, g_hpal, background);
    return (int)RealizePalette(dc);
}

static void gdi_paint(HDC dc)
{
    RECT cr;
    GetClientRect(g_hwnd, &cr);
    int cw = cr.right, ch = cr.bottom;
    if (cw <= 0 || ch <= 0) return;
    if (!g_dib) {
        PatBlt(dc, 0, 0, cw, ch, BLACKNESS);
        return;
    }
    RECT r;
    letterbox(g_pic_w, g_pic_h, cw, ch, &r);
    if (r.top > 0) PatBlt(dc, 0, 0, cw, r.top, BLACKNESS);
    if (r.bottom < ch) PatBlt(dc, 0, r.bottom, cw, ch - r.bottom, BLACKNESS);
    if (r.left > 0) PatBlt(dc, 0, r.top, r.left, r.bottom - r.top, BLACKNESS);
    if (r.right < cw) PatBlt(dc, r.right, r.top, cw - r.right, r.bottom - r.top, BLACKNESS);
    SetStretchBltMode(dc, COLORONCOLOR);
    if (palette_display(dc) && g_hpal) {
        HPALETTE old = SelectPalette(dc, g_hpal, FALSE);
        RealizePalette(dc);
        g_bmi_pal.h = g_bmi.h;
        for (int i = 0; i < 256; i++) g_bmi_pal.index[i] = (WORD)i;
        StretchDIBits(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, 0, 0, g_pic_w, g_pic_h, g_dib,
                      (const BITMAPINFO *)&g_bmi_pal, DIB_PAL_COLORS, SRCCOPY);
        if (old) SelectPalette(dc, old, TRUE);
    } else {
        StretchDIBits(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, 0, 0, g_pic_w, g_pic_h, g_dib,
                      (const BITMAPINFO *)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
    }
}

static void dd_release(void)
{
    if (g_dd.pal) g_dd.pal->lpVtbl->Release(g_dd.pal);
    if (g_dd.prim) g_dd.prim->lpVtbl->Release(g_dd.prim);
    if (g_dd.dd) {
        g_dd.dd->lpVtbl->RestoreDisplayMode(g_dd.dd);
        g_dd.dd->lpVtbl->SetCooperativeLevel(g_dd.dd, g_hwnd, DDSCL_NORMAL);
        g_dd.dd->lpVtbl->Release(g_dd.dd);
    }
    g_dd.pal = NULL, g_dd.prim = NULL, g_dd.dd = NULL;
    g_dd.active = false;
}

/* exclusive fullscreen, 640x480x8 with the game palette */
static bool dd_enter(void)
{
    if (!g_dd.lib) g_dd.lib = LoadLibraryA("ddraw.dll");
    ddcreate_fn create = g_dd.lib ? (ddcreate_fn)(void (*)(void))GetProcAddress(g_dd.lib, "DirectDrawCreate") : NULL;
    HRESULT hr = create ? create(NULL, &g_dd.dd, NULL) : E_FAIL;
    if (FAILED(hr)) {
        fprintf(stderr, "video: DirectDrawCreate: %s (%#lx)\n", create ? "failed" : "no ddraw.dll", (unsigned long)hr);
        g_dd.dd = NULL;
        return false;
    }
    g_dd.w = 640, g_dd.h = 480;
    DDSURFACEDESC sd;
    memset(&sd, 0, sizeof sd);
    sd.dwSize = sizeof sd;
    sd.dwFlags = DDSD_CAPS;
    sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    for (int i = 0; i < 256; i++) g_dd.entries[i] = (PALETTEENTRY){0, 0, 0, 0};
    const char *step = "SetCooperativeLevel";
    hr = g_dd.dd->lpVtbl->SetCooperativeLevel(g_dd.dd, g_hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    if (SUCCEEDED(hr)) step = "SetDisplayMode 640x480x8", hr = g_dd.dd->lpVtbl->SetDisplayMode(g_dd.dd, (DWORD)g_dd.w, (DWORD)g_dd.h, 8);
    if (SUCCEEDED(hr)) step = "CreateSurface", hr = g_dd.dd->lpVtbl->CreateSurface(g_dd.dd, &sd, &g_dd.prim, NULL);
    if (SUCCEEDED(hr))
        step = "CreatePalette", hr = g_dd.dd->lpVtbl->CreatePalette(g_dd.dd, DDPCAPS_8BIT | DDPCAPS_ALLOW256, g_dd.entries, &g_dd.pal, NULL);
    if (SUCCEEDED(hr)) step = "SetPalette", hr = g_dd.prim->lpVtbl->SetPalette(g_dd.prim, g_dd.pal);
    if (FAILED(hr)) {
        fprintf(stderr, "video: DirectDraw %s failed (%#lx)\n", step, (unsigned long)hr);
        dd_release();
        return false;
    }
    g_dd.active = true;
    return true;
}

static void dd_blit(const uint8_t *src, int w, int h, const uint8_t *pal)
{
    PALETTEENTRY e[256];
    for (int i = 0; i < 256; i++) e[i] = (PALETTEENTRY){pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2], 0};
    if (memcmp(e, g_dd.entries, sizeof e)) {
        memcpy(g_dd.entries, e, sizeof e);
        g_dd.pal->lpVtbl->SetEntries(g_dd.pal, 0, 0, 256, g_dd.entries);
    }
    DDSURFACEDESC sd;
    memset(&sd, 0, sizeof sd);
    sd.dwSize = sizeof sd;
    HRESULT hr = g_dd.prim->lpVtbl->Lock(g_dd.prim, NULL, &sd, DDLOCK_WAIT, NULL);
    if (hr == DDERR_SURFACELOST) {
        g_dd.prim->lpVtbl->Restore(g_dd.prim);
        memset(g_dd.entries, 0xff, sizeof g_dd.entries);
        hr = g_dd.prim->lpVtbl->Lock(g_dd.prim, NULL, &sd, DDLOCK_WAIT, NULL);
    }
    if (FAILED(hr)) return;
    RECT r;
    letterbox(w, h, g_dd.w, g_dd.h, &r);
    int dw = r.right - r.left, dh = r.bottom - r.top;
    static int xmap[2048];
    for (int x = 0; x < dw && x < 2048; x++) xmap[x] = (int)((long long)x * w / dw);
    uint8_t *base = (uint8_t *)sd.lpSurface;
    for (int y = 0; y < g_dd.h; y++) {
        uint8_t *row = base + (size_t)y * (size_t)sd.lPitch;
        if (y < r.top || y >= r.bottom) {
            memset(row, 0, (size_t)g_dd.w);
            continue;
        }
        const uint8_t *s = src + (size_t)((long long)(y - r.top) * h / dh) * (size_t)w;
        memset(row, 0, (size_t)r.left);
        for (int x = 0; x < dw; x++) row[r.left + x] = s[xmap[x]];
        memset(row + r.right, 0, (size_t)(g_dd.w - r.right));
    }
    g_dd.prim->lpVtbl->Unlock(g_dd.prim, sd.lpSurface);
}

static void set_fullscreen(bool on)
{
    if (!g_hwnd) return;
    bool now = g_dd.active || g_gdi_full;
    if (on == now) return;
    if (on) {
        GetWindowRect(g_hwnd, &g_saved_rect);
        SetWindowLongA(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
        SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, sw, sh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        if (dd_enter()) {
            SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, g_dd.w, g_dd.h, SWP_SHOWWINDOW);
        } else {
            g_gdi_full = true; /* no DirectDraw: the window covers the screen */
            fprintf(stderr, "video: DirectDraw 640x480x8 not available; fullscreen window\n");
        }
    } else {
        dd_release();
        g_gdi_full = false;
        SetWindowLongA(g_hwnd, GWL_STYLE, WINDOW_STYLE | WS_VISIBLE);
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, g_saved_rect.left, g_saved_rect.top, g_saved_rect.right - g_saved_rect.left,
                     g_saved_rect.bottom - g_saved_rect.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    g_fullscreen = on;
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void present(const uint8_t *src, int w, int h, const uint8_t *pal)
{
    if (g_headless || !g_hwnd || w <= 0 || h <= 0) return;
    if (g_dd.active) {
        dd_blit(src, w, h, pal);
        return;
    }
    size_t stride = ((size_t)w + 3) & ~(size_t)3, need = stride * (size_t)h;
    if (need > g_dib_size) {
        uint8_t *p = realloc(g_dib, need);
        if (!p) return;
        g_dib = p, g_dib_size = need;
    }
    for (int y = 0; y < h; y++) memcpy(g_dib + (size_t)(h - 1 - y) * stride, src + (size_t)y * (size_t)w, (size_t)w);
    g_pic_w = w, g_pic_h = h;
    g_bmi.h.biSize = sizeof g_bmi.h;
    g_bmi.h.biWidth = w;
    g_bmi.h.biHeight = h; /* bottom-up (top-down DIBs are not reliable on Windows 9x GDI) */
    g_bmi.h.biPlanes = 1;
    g_bmi.h.biBitCount = 8;
    g_bmi.h.biCompression = BI_RGB;
    g_bmi.h.biClrUsed = 256;
    for (int i = 0; i < 256; i++) g_bmi.colors[i] = (RGBQUAD){pal[i * 3 + 2], pal[i * 3 + 1], pal[i * 3], 0};
    HDC dc = GetDC(g_hwnd);
    if (dc && palette_display(dc) && (!g_hpal || memcmp(g_hpal_rgb, pal, sizeof g_hpal_rgb))) {
        memcpy(g_hpal_rgb, pal, sizeof g_hpal_rgb); /* the game palette changed: new logical palette */
        game_palette();
    }
    if (dc) {
        gdi_paint(dc);
        ReleaseDC(g_hwnd, dc);
    }
}

void plat_present(const framebuffer *fb) { present(fb->pixels, SCREEN_W, SCREEN_H, fb->palette); }
void plat_present_canvas(const uint8_t *px, int w, int h, const uint8_t *pal) { present(px, w, h, pal); }

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CLOSE: {
        event e = {.type = EV_QUIT};
        push_event(&e);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        int sc = (int)((lp >> 16) & 0xff), scan;
        bool ext = (lp >> 24) & 1, repeat = (lp >> 30) & 1, alt = (lp >> 29) & 1;
        if (alt && wp == VK_RETURN) { /* Alt+Enter: window <-> fullscreen; Enter not passed on */
            if (!repeat) set_fullscreen(!g_fullscreen);
            return 0;
        }
        if (msg == WM_SYSKEYDOWN && alt && wp == VK_F4) break; /* Alt+F4: close */
        event e = {.type = EV_KEY, .repeat = repeat};
        e.key = sdl_key(sc, ext, wp, &scan);
        e.scan = scan;
        e.shift = GetKeyState(VK_SHIFT) < 0;
        e.ctrl = GetKeyState(VK_CONTROL) < 0;
        if (e.key) push_event(&e);
        return 0; /* (no menu activation by Alt / F10) */
    }
    case WM_SYSKEYUP:
    case WM_SYSCHAR:
        return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU || (wp & 0xfff0) == SC_SCREENSAVE || (wp & 0xfff0) == SC_MONITORPOWER) return 0;
        break;
    case WM_SETCURSOR:
        if (g_fullscreen && LOWORD(lp) == HTCLIENT) {
            SetCursor(NULL);
            return TRUE;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_QUERYNEWPALETTE:
    case WM_PALETTECHANGED: {
        if (msg == WM_PALETTECHANGED && (HWND)wp == hwnd) return 0;
        HDC dc = GetDC(hwnd);
        int n = dc && !g_dd.active ? realize(dc, msg == WM_PALETTECHANGED) : -1;
        if (dc) ReleaseDC(hwnd, dc);
        if (n > 0 || msg == WM_PALETTECHANGED) InvalidateRect(hwnd, NULL, FALSE);
        return msg == WM_QUERYNEWPALETTE ? (n >= 0) : 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (!g_dd.active) gdi_paint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ACTIVATEAPP:
        if (g_dd.active && g_dd.prim) {
            if (wp) {
                g_dd.prim->lpVtbl->Restore(g_dd.prim);
                memset(g_dd.entries, 0xff, sizeof g_dd.entries); /* (set the palette again) */
            } else {
                ShowWindow(hwnd, SW_MINIMIZE); /* Alt+Tab: do not cover the desktop */
            }
        }
        break;
    default: break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int plat_init(const char *title, int scale, bool headless)
{
    g_headless = headless;
    clock_init();
    timer_period();
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    plat_break_handler_install(); /* platform_os.c: a second Ctrl-C ends the process at once */
    if (headless) return 0;
    g_inst = GetModuleHandleA(NULL);
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.hIcon = LoadIconA(g_inst, MAKEINTRESOURCEA(1));
    wc.lpszClassName = "SturmovikClassic";
    if (!RegisterClassA(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        fprintf(stderr, "window: RegisterClass failed (%lu)\n", (unsigned long)GetLastError());
        return -1;
    }
    int ww = g_win_w > 0 ? g_win_w : SCREEN_W * scale, wh = g_win_h > 0 ? g_win_h : SCREEN_H * scale * 6 / 5;
    /* a 98-era desktop (800x600) is smaller than the default 960x720: shrink in 4:3 steps */
    RECT work;
    if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0)) {
        int aw = work.right - work.left - 2 * GetSystemMetrics(SM_CXFRAME);
        int ah = work.bottom - work.top - GetSystemMetrics(SM_CYCAPTION) - 2 * GetSystemMetrics(SM_CYFRAME);
        while ((ww > aw || wh > ah) && ww > 320) ww -= 160, wh = ww * 3 / 4;
    }
    RECT r = {0, 0, ww, wh};
    AdjustWindowRect(&r, WINDOW_STYLE, FALSE);
    g_hwnd = CreateWindowExA(0, wc.lpszClassName, title, WINDOW_STYLE, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                             r.bottom - r.top, NULL, NULL, g_inst, NULL);
    if (!g_hwnd) {
        fprintf(stderr, "window: CreateWindow failed (%lu)\n", (unsigned long)GetLastError());
        return -1;
    }
    ShowWindow(g_hwnd, SW_SHOWNORMAL);
    UpdateWindow(g_hwnd);
    bool fs = g_fullscreen;
    g_fullscreen = false;
    if (fs) set_fullscreen(true);
    hwsound_setup(); /* before the first sound_init: real OPL / speaker (settings [sound]) */
    return 0;
}

/* ---- joystick (winmm) --------------------------------------------------------------------
 * Axes in the order X, Y, R, Z, U, V (those present), so that the SDL backend's automatic
 * throttle choice (axis 2, or 3 when there are 4 or more) lands on Z, winmm's throttle. */
static struct {
    int id; /* -1 = none */
    JOYCAPSA caps;
    int naxes;
    int which[6]; /* 0 X 1 Y 2 Z 3 R 4 U 5 V */
    DWORD buttons;
    DWORD next_scan; /* timeGetTime of the next look for a device */
    JOYINFOEX info;
    bool info_ok;
} g_joy = {.id = -1};
static bool g_pad_menu;

static bool pad_wanted(const char *name)
{
    const char *want = getenv("SU25_PAD");
    if (!want || !*want) return true;
    size_t n = strlen(want);
    for (const char *p = name; *p; p++)
        if (strncasecmp(p, want, n) == 0) return true;
    return false;
}

static bool joy_read(int id, JOYINFOEX *ji)
{
    memset(ji, 0, sizeof *ji);
    ji->dwSize = sizeof *ji;
    ji->dwFlags = JOY_RETURNALL;
    return joyGetPosEx((UINT)id, ji) == JOYERR_NOERROR;
}

static void joy_open_first(void)
{
    if (g_headless || g_joy.id >= 0) return;
    DWORD now = timeGetTime();
    if (g_joy.next_scan && (LONG)(now - g_joy.next_scan) < 0) return;
    g_joy.next_scan = (now + 2000) | 1; /* (an absent device can be slow to ask; 0 = scan now) */
    UINT n = joyGetNumDevs();
    for (UINT id = 0; id < n && id < 16; id++) {
        JOYCAPSA caps;
        JOYINFOEX ji;
        if (joyGetDevCapsA(id, &caps, sizeof caps) != JOYERR_NOERROR || !joy_read((int)id, &ji)) continue;
        if (!pad_wanted(caps.szPname)) continue;
        g_joy.id = (int)id;
        g_joy.caps = caps;
        g_joy.naxes = 0;
        g_joy.which[g_joy.naxes++] = 0;
        g_joy.which[g_joy.naxes++] = 1;
        if (caps.wCaps & JOYCAPS_HASR) g_joy.which[g_joy.naxes++] = 3;
        if (caps.wCaps & JOYCAPS_HASZ) g_joy.which[g_joy.naxes++] = 2;
        if (caps.wCaps & JOYCAPS_HASU) g_joy.which[g_joy.naxes++] = 4;
        if (caps.wCaps & JOYCAPS_HASV) g_joy.which[g_joy.naxes++] = 5;
        g_joy.buttons = ji.dwButtons;
        fprintf(stderr, "joystick: %s\n", caps.szPname);
        return;
    }
}

/* -32768..32767 like SDL_GetJoystickAxis */
static int joy_axis(int axis)
{
    if (g_joy.id < 0 || !g_joy.info_ok || axis < 0 || axis >= g_joy.naxes) return 0;
    const JOYCAPSA *c = &g_joy.caps;
    DWORD v, lo, hi;
    switch (g_joy.which[axis]) {
    case 0: v = g_joy.info.dwXpos, lo = c->wXmin, hi = c->wXmax; break;
    case 1: v = g_joy.info.dwYpos, lo = c->wYmin, hi = c->wYmax; break;
    case 2: v = g_joy.info.dwZpos, lo = c->wZmin, hi = c->wZmax; break;
    case 3: v = g_joy.info.dwRpos, lo = c->wRmin, hi = c->wRmax; break;
    case 4: v = g_joy.info.dwUpos, lo = c->wUmin, hi = c->wUmax; break;
    default: v = g_joy.info.dwVpos, lo = c->wVmin, hi = c->wVmax; break;
    }
    if (hi <= lo) return 0;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return (int)((long long)(v - lo) * 65535 / (hi - lo)) - 32768;
}

/* read the device; new button presses become events */
static void joy_poll(void)
{
    joy_open_first();
    if (g_joy.id < 0) return;
    g_joy.info_ok = joy_read(g_joy.id, &g_joy.info);
    if (!g_joy.info_ok) { /* unplugged */
        g_joy.id = -1;
        g_joy.next_scan = (timeGetTime() + 2000) | 1;
        return;
    }
    DWORD now = g_joy.info.dwButtons, pressed = now & ~g_joy.buttons;
    g_joy.buttons = now;
    for (int b = 0; b < 32; b++)
        if (pressed & (1u << b)) {
            event e = {.type = EV_JOYBUTTON, .button = b};
            push_event(&e);
        }
}

void plat_set_pad_menu(bool menu) { g_pad_menu = menu; }

/* a plain joystick: [joystick] bindings; in menus button 1 = Enter, button 2 = Esc */
static int joy_code(int button)
{
    if (g_pad_menu) return button == 0 ? 0x0d : button == 1 ? 0x1b : 0;
    return controls_joy_button(button);
}

/* ---- the poll functions ------------------------------------------------------------------- */
static void pump(void)
{
    MSG m;
    if (g_hwnd)
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
    joy_poll();
    while (g_signals > 0) {
        InterlockedDecrement(&g_signals);
        event e = {.type = EV_QUIT};
        push_event(&e);
    }
}

/* Auto-repeat of Enter/Esc would skip whole screens (the original flushes the BIOS buffer on
 * screen entry); other keys keep repeating like DOS typematic. */
static bool drop_repeat(const event *e)
{
    return e->repeat && (e->key == SDLK_RETURN || e->key == SDLK_KP_ENTER || e->key == SDLK_ESCAPE);
}

bool plat_poll(int *key_out)
{
    event e;
    *key_out = 0;
    pump();
    while (pop_event(&e)) {
        if (e.type == EV_QUIT) return false;
        if (e.type == EV_KEY && !drop_repeat(&e)) {
            *key_out = (int)e.key;
            if (*key_out) break;
        }
        if (e.type == EV_JOYBUTTON) { /* the menu layout's Enter / Esc as SDL keys */
            int c = joy_code(e.button);
            *key_out = c == 0x0d ? (int)SDLK_RETURN : c == 0x1b ? (int)SDLK_ESCAPE : c == 0x4800 ? (int)SDLK_UP
                     : c == 0x5000 ? (int)SDLK_DOWN : c == 0x4b00 ? (int)SDLK_LEFT : c == 0x4d00 ? (int)SDLK_RIGHT : 0;
            if (*key_out) break;
        }
    }
    return true;
}

bool plat_poll_dos(int *key_out)
{
    event e;
    *key_out = 0;
    pump();
    while (pop_event(&e)) {
        if (e.type == EV_QUIT) return false;
        if (e.type == EV_KEY && !drop_repeat(&e)) {
            *key_out = keymap_dos_code(e.key, e.shift, e.ctrl);
            if (*key_out) break;
        }
        if (e.type == EV_JOYBUTTON) { /* (as platform_sdl.c: joy_code, whose layout follows plat_set_pad_menu) */
            *key_out = joy_code(e.button);
            if (*key_out) break;
        }
    }
    return true;
}

bool plat_poll_game(int *key_out)
{
    event e;
    *key_out = 0;
    pump();
    while (pop_event(&e)) {
        if (e.type == EV_QUIT) return false;
        if (e.type == EV_KEY) {
            if (!drop_repeat(&e))
                *key_out = g_pad_menu ? keymap_game_code(e.scan, e.key, e.shift, e.ctrl) : keymap_flight_key(e.scan, e.key, e.shift, e.ctrl);
        } else if (e.type == EV_JOYBUTTON) {
            *key_out = joy_code(e.button);
        }
        if (*key_out) break;
    }
    return true;
}

/* ---- stick axes (the SDL backend's plain-joystick path) ----------------------------------- */
static void pad_deadzone(int *x, int *y, int dz)
{
    double fx = *x, fy = *y, m = sqrt(fx * fx + fy * fy);
    if (m < dz || m == 0 || dz >= 32767) {
        *x = *y = 0;
        return;
    }
    double k = (m - dz) / (32767.0 - dz) / m * 32767.0;
    fx *= k;
    fy *= k;
    *x = (int)(fx > 32767 ? 32767 : fx < -32767 ? -32767 : fx);
    *y = (int)(fy > 32767 ? 32767 : fy < -32767 ? -32767 : fy);
}

static int shape(int v, const controls_axes *c, bool invert)
{
    if (c->curve != 1.0 || c->sensitivity != 1.0) {
        double f = pow(fabs(v / 32767.0), c->curve) * c->sensitivity * 32767.0;
        f = f > 32767 ? 32767 : f;
        v = v < 0 ? -(int)f : (int)f;
    }
    return invert ? -v : v;
}

static bool joy_fresh(void)
{
    if (g_joy.id < 0) return false;
    g_joy.info_ok = joy_read(g_joy.id, &g_joy.info);
    return g_joy.info_ok;
}

bool plat_pad_axes(int *x, int *y)
{
    if (!joy_fresh() || g_joy.naxes < 2) return false;
    const controls_axes *c = controls_joy_axes();
    *x = joy_axis(c->axis_x);
    *y = joy_axis(c->axis_y);
    pad_deadzone(x, y, c->deadzone);
    *x = shape(*x, c, c->invert_x);
    *y = shape(*y, c, c->invert_y);
    return true;
}

static int throttle_pct(int v, bool centred, bool invert, bool round)
{
    int pct = centred ? ((32767 - v) * 100 + (round ? 32767 : 0)) / 65534 : (v * 100 + (round ? 16383 : 0)) / 32767;
    pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    return invert ? 100 - pct : pct;
}

bool plat_pad_throttle_absolute(void) { return controls_joy_axes()->throttle == THR_ABSOLUTE; }

int plat_pad_throttle_step_ms(void)
{
    int ms = controls_joy_axes()->step_ms;
    return ms > 0 ? ms : 100;
}

bool plat_pad_extra(int *look_x, int *look_y, int *throttle_up, int *throttle_down, int *throttle_abs)
{
    *look_x = *look_y = *throttle_up = *throttle_down = 0;
    *throttle_abs = -1;
    if (g_joy.id < 0) return false;
    const controls_axes *c = controls_joy_axes();
    int n = g_joy.naxes;
    int a = c->throttle_axis == -1 ? (n >= 4 ? 3 : 2) : c->throttle_axis;
    if (c->throttle != THR_OFF && (n >= 3 || c->throttle_axis != -1) && a >= 0 && a < n)
        *throttle_abs = throttle_pct(joy_axis(a), true, c->throttle_invert, c->throttle == THR_ABSOLUTE);
    return true;
}

/* ---- window queries, screenshots ------------------------------------------------------------ */
void plat_set_window(int w, int h, bool fullscreen)
{
    g_win_w = w, g_win_h = h;
    g_fullscreen = fullscreen;
}

void plat_window_size(int *w, int *h)
{
    *w = *h = 0;
    if (!g_hwnd) return;
    if (g_dd.active) {
        *w = g_dd.w, *h = g_dd.h;
        return;
    }
    RECT r;
    if (GetClientRect(g_hwnd, &r)) *w = r.right, *h = r.bottom;
}

bool plat_is_headless(void) { return g_headless; }

int plat_refresh_hz(void)
{
    if (!g_hwnd) return 60;
    HDC dc = GetDC(g_hwnd);
    int hz = dc ? GetDeviceCaps(dc, VREFRESH) : 0; /* (0 or 1 = "default" on Windows 9x) */
    if (dc) ReleaseDC(g_hwnd, dc);
    return hz > 1 ? hz : 60;
}

int plat_screenshot_canvas(const uint8_t *src, int w, int h, const uint8_t *pal, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) fwrite(pal + src[i] * 3, 1, 3, f);
    fclose(f);
    return 0;
}

int plat_screenshot(const framebuffer *fb, const char *path)
{
    return plat_screenshot_canvas(fb->pixels, SCREEN_W, SCREEN_H, fb->palette, path);
}

/* ---- audio ------------------------------------------------------------------------------- */
static CRITICAL_SECTION g_alock;
static bool g_alock_init;
static plat_audio_fill g_fill;
static void *g_fill_user;
static int g_arate, g_achannels;
static HANDLE g_athread;
static volatile LONG g_astop;
static enum { AUD_NONE, AUD_DSOUND, AUD_WAVEOUT, AUD_PACER } g_aout;

void plat_audio_lock(void)
{
    if (!g_alock_init) InitializeCriticalSection(&g_alock), g_alock_init = true;
    EnterCriticalSection(&g_alock);
}

void plat_audio_unlock(void)
{
    if (g_alock_init) LeaveCriticalSection(&g_alock);
}

static void fill_locked(int16_t *out, int frames)
{
    plat_audio_lock();
    g_fill(g_fill_user, out, frames);
    plat_audio_unlock();
}

/* DirectSound: a looping secondary buffer of 0.5 s, kept filled to ~60 ms (more if the
 * driver's write cursor runs further ahead, as with emulated drivers on Windows 9x) */
typedef HRESULT(WINAPI *dscreate_fn)(LPCGUID, LPDIRECTSOUND *, LPUNKNOWN);
static struct {
    HMODULE lib;
    LPDIRECTSOUND ds;
    LPDIRECTSOUNDBUFFER prim, buf;
    DWORD size, wpos;
} g_ds;

static void ds_release(void)
{
    if (g_ds.buf) g_ds.buf->lpVtbl->Stop(g_ds.buf), g_ds.buf->lpVtbl->Release(g_ds.buf);
    if (g_ds.prim) g_ds.prim->lpVtbl->Release(g_ds.prim);
    if (g_ds.ds) g_ds.ds->lpVtbl->Release(g_ds.ds);
    g_ds.buf = g_ds.prim = NULL;
    g_ds.ds = NULL;
}

static void ds_write(DWORD bytes)
{
    void *p1, *p2;
    DWORD n1, n2;
    HRESULT hr = g_ds.buf->lpVtbl->Lock(g_ds.buf, g_ds.wpos, bytes, &p1, &n1, &p2, &n2, 0);
    if (hr == DSERR_BUFFERLOST) {
        g_ds.buf->lpVtbl->Restore(g_ds.buf);
        hr = g_ds.buf->lpVtbl->Lock(g_ds.buf, g_ds.wpos, bytes, &p1, &n1, &p2, &n2, 0);
    }
    if (FAILED(hr)) return;
    int fb = 2 * g_achannels;
    if (p1 && n1) fill_locked(p1, (int)n1 / fb);
    if (p2 && n2) fill_locked(p2, (int)n2 / fb);
    g_ds.buf->lpVtbl->Unlock(g_ds.buf, p1, n1, p2, n2);
    g_ds.wpos = (g_ds.wpos + n1 + n2) % g_ds.size;
}

static unsigned __stdcall ds_thread(void *u)
{
    (void)u;
    DWORD fb = (DWORD)(2 * g_achannels), min_ahead = (DWORD)g_arate * 60 / 1000 * fb, margin = (DWORD)g_arate * 30 / 1000 * fb;
    while (!g_astop) {
        DWORD play, write;
        DWORD status = 0;
        if (SUCCEEDED(g_ds.buf->lpVtbl->GetStatus(g_ds.buf, &status)) && (status & DSBSTATUS_BUFFERLOST)) {
            if (SUCCEEDED(g_ds.buf->lpVtbl->Restore(g_ds.buf))) g_ds.buf->lpVtbl->Play(g_ds.buf, 0, 0, DSBPLAY_LOOPING);
            Sleep(5);
            continue;
        }
        if (FAILED(g_ds.buf->lpVtbl->GetCurrentPosition(g_ds.buf, &play, &write))) {
            Sleep(5);
            continue;
        }
        DWORD cursor_gap = (write - play + g_ds.size) % g_ds.size;
        DWORD target = cursor_gap + margin > min_ahead ? cursor_gap + margin : min_ahead;
        DWORD ahead = (g_ds.wpos - play + g_ds.size) % g_ds.size;
        if (ahead > g_ds.size / 2 || ahead < cursor_gap) { /* underrun: start again at the write cursor */
            g_ds.wpos = write - write % fb; /* (frame-aligned) */
            ahead = cursor_gap;
        }
        if (ahead < target) {
            DWORD n = (target - ahead) / fb * fb;
            if (n) ds_write(n);
        }
        Sleep(5);
    }
    return 0;
}

static bool ds_open(void)
{
    if (!g_ds.lib) g_ds.lib = LoadLibraryA("dsound.dll");
    dscreate_fn create = g_ds.lib ? (dscreate_fn)(void (*)(void))GetProcAddress(g_ds.lib, "DirectSoundCreate") : NULL;
    if (!create || FAILED(create(NULL, &g_ds.ds, NULL))) {
        g_ds.ds = NULL;
        return false;
    }
    HWND w = g_hwnd ? g_hwnd : GetDesktopWindow();
    if (FAILED(g_ds.ds->lpVtbl->SetCooperativeLevel(g_ds.ds, w, DSSCL_PRIORITY))) {
        ds_release();
        return false;
    }
    WAVEFORMATEX fmt;
    memset(&fmt, 0, sizeof fmt);
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = (WORD)g_achannels;
    fmt.nSamplesPerSec = (DWORD)g_arate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = (WORD)(2 * g_achannels);
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    /* the primary buffer in our format (else Windows 9x mixes at 22 kHz 8-bit); failure is fine */
    DSBUFFERDESC1 d; /* (the DirectX 5/6 size of the descriptor, accepted by every version) */
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DSBCAPS_PRIMARYBUFFER;
    if (SUCCEEDED(g_ds.ds->lpVtbl->CreateSoundBuffer(g_ds.ds, (LPCDSBUFFERDESC)&d, &g_ds.prim, NULL)))
        g_ds.prim->lpVtbl->SetFormat(g_ds.prim, &fmt);
    g_ds.size = (DWORD)g_arate / 2 * fmt.nBlockAlign;
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_GLOBALFOCUS;
    d.dwBufferBytes = g_ds.size;
    d.lpwfxFormat = &fmt;
    if (FAILED(g_ds.ds->lpVtbl->CreateSoundBuffer(g_ds.ds, (LPCDSBUFFERDESC)&d, &g_ds.buf, NULL))) {
        ds_release();
        return false;
    }
    g_ds.wpos = 0;
    ds_write((DWORD)g_arate * 60 / 1000 * fmt.nBlockAlign);
    if (FAILED(g_ds.buf->lpVtbl->Play(g_ds.buf, 0, 0, DSBPLAY_LOOPING))) {
        ds_release();
        return false;
    }
    return true;
}

/* waveOut: 6 buffers of 20 ms, refilled by a thread as they come back */
#define WO_BUFS 6
static struct {
    HWAVEOUT h;
    HANDLE ev;
    WAVEHDR hdr[WO_BUFS];
    int16_t *mem;
} g_wo;

static unsigned __stdcall wo_thread(void *u)
{
    (void)u;
    while (!g_astop) {
        WaitForSingleObject(g_wo.ev, 100);
        for (int i = 0; i < WO_BUFS && !g_astop; i++) {
            WAVEHDR *h = &g_wo.hdr[i];
            if (!(h->dwFlags & WHDR_DONE)) continue;
            fill_locked((int16_t *)h->lpData, (int)(h->dwBufferLength / (DWORD)(2 * g_achannels)));
            h->dwFlags &= ~(DWORD)WHDR_DONE;
            waveOutWrite(g_wo.h, h, sizeof *h);
        }
    }
    return 0;
}

static void wo_release(void)
{
    if (g_wo.h) {
        waveOutReset(g_wo.h);
        for (int i = 0; i < WO_BUFS; i++)
            if (g_wo.hdr[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(g_wo.h, &g_wo.hdr[i], sizeof g_wo.hdr[i]);
        waveOutClose(g_wo.h);
    }
    if (g_wo.ev) CloseHandle(g_wo.ev);
    free(g_wo.mem);
    memset(&g_wo, 0, sizeof g_wo);
}

static bool wo_open(void)
{
    WAVEFORMATEX fmt;
    memset(&fmt, 0, sizeof fmt);
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = (WORD)g_achannels;
    fmt.nSamplesPerSec = (DWORD)g_arate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = (WORD)(2 * g_achannels);
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    g_wo.ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!g_wo.ev || waveOutOpen(&g_wo.h, WAVE_MAPPER, &fmt, (DWORD_PTR)g_wo.ev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        g_wo.h = NULL;
        wo_release();
        return false;
    }
    int frames = g_arate / 50;
    size_t bytes = (size_t)frames * fmt.nBlockAlign;
    g_wo.mem = malloc(bytes * WO_BUFS);
    if (!g_wo.mem) {
        wo_release();
        return false;
    }
    for (int i = 0; i < WO_BUFS; i++) {
        WAVEHDR *h = &g_wo.hdr[i];
        h->lpData = (LPSTR)g_wo.mem + bytes * (size_t)i;
        h->dwBufferLength = (DWORD)bytes;
        if (waveOutPrepareHeader(g_wo.h, h, sizeof *h) != MMSYSERR_NOERROR) {
            wo_release();
            return false;
        }
        fill_locked((int16_t *)h->lpData, frames);
        waveOutWrite(g_wo.h, h, sizeof *h);
    }
    return true;
}

/* real hardware takes every write: just run the driver ticks in real time (~1 ms jitter) */
static unsigned __stdcall pacer_thread(void *u)
{
    (void)u;
    int16_t scratch[512];
    int chunk = (int)(sizeof scratch / sizeof scratch[0]) / g_achannels;
    uint64_t t0 = plat_ticks_ns(), done = 0;
    while (!g_astop) {
        uint64_t due = (plat_ticks_ns() - t0) / 1000u * (uint64_t)g_arate / 1000000u;
        if (due > done + (uint64_t)g_arate / 2) done = due - (uint64_t)chunk; /* stalled: catch up, do not race */
        while (done < due && !g_astop) {
            int n = due - done > (uint64_t)chunk ? chunk : (int)(due - done);
            fill_locked(scratch, n);
            done += (uint64_t)n;
        }
        Sleep(1);
    }
    return 0;
}

bool plat_audio_open(int rate, int channels, plat_audio_fill fill, void *user)
{
    if (g_aout != AUD_NONE) return true;
    if (!fill || channels < 1 || channels > 2) return false;
    plat_audio_lock(); /* (creates the lock before any thread) */
    plat_audio_unlock();
    timer_period();
    hwsound_setup(); /* (normally done by plat_init already) */
    g_fill = fill, g_fill_user = user, g_arate = rate, g_achannels = channels;
    g_astop = 0;
    unsigned (__stdcall *thread)(void *) = NULL;
    const char *what = "";
    if (hwsound_takes_device(sound_device())) {
        g_aout = AUD_PACER, thread = pacer_thread, what = "real hardware (driver ticks paced in real time)";
    } else if (ds_open()) {
        g_aout = AUD_DSOUND, thread = ds_thread, what = "DirectSound";
    } else if (wo_open()) {
        g_aout = AUD_WAVEOUT, thread = wo_thread, what = "waveOut";
    } else {
        fprintf(stderr, "sound: no audio device (DirectSound and waveOut both failed)\n");
        return false;
    }
    g_athread = (HANDLE)_beginthreadex(NULL, 0, thread, NULL, 0, NULL);
    if (!g_athread) {
        fprintf(stderr, "sound: cannot start the audio thread\n");
        plat_audio_close();
        return false;
    }
    SetThreadPriority(g_athread, THREAD_PRIORITY_HIGHEST);
    fprintf(stderr, "sound: output through %s\n", what);
    return true;
}

void plat_audio_close(void)
{
    if (g_aout == AUD_NONE) return;
    InterlockedExchange(&g_astop, 1);
    if (g_athread) {
        if (g_wo.ev) SetEvent(g_wo.ev);
        WaitForSingleObject(g_athread, INFINITE); /* (the buffers are freed below) */
        CloseHandle(g_athread);
        g_athread = NULL;
    }
    if (g_aout == AUD_DSOUND) ds_release();
    if (g_aout == AUD_WAVEOUT) wo_release();
    g_aout = AUD_NONE;
}

void plat_shutdown(void)
{
    plat_audio_close();
    hwsound_reset();
    if (g_hwnd) {
        set_fullscreen(false);
        DestroyWindow(g_hwnd);
        g_hwnd = NULL;
    }
    free(g_dib);
    if (g_hpal) DeleteObject(g_hpal);
    g_hpal = NULL;
    g_dib = NULL, g_dib_size = 0;
    if (g_timer_period) timeEndPeriod(1);
    g_timer_period = false;
}

#else
typedef int su_empty_translation_unit;
#endif
