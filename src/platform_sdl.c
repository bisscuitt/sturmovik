#include "platform.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>

#include "controls.h"

static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex;
static bool g_headless;
static SDL_Gamepad *g_pad;
static SDL_Joystick *g_joy;

static int g_win_w, g_win_h;
static bool g_fullscreen;
static int g_tex_w = SCREEN_W, g_tex_h = SCREEN_H; /* current texture / logical presentation */

static void pad_open_first(void);
static bool pad_device_event(const SDL_Event *e);
static int pad_event_code(const SDL_Event *e, bool menu);

/* Alt+Enter: window <-> fullscreen (port addition; handled here so it works on every screen) */
static bool window_hotkey(const SDL_Event *e)
{
    if (e->type != SDL_EVENT_KEY_DOWN || !(e->key.mod & SDL_KMOD_ALT)) return false;
    if (e->key.key != SDLK_RETURN && e->key.key != SDLK_KP_ENTER) return false;
    if (g_win && !e->key.repeat) {
        g_fullscreen = !g_fullscreen;
        SDL_SetWindowFullscreen(g_win, g_fullscreen);
    }
    return true; /* swallowed: Enter must not also reach the game */
}

const char *plat_base_path(void) { return SDL_GetBasePath(); }

int plat_init(const char *title, int scale, bool headless)
{
    g_headless = headless;
    if (headless) {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return -1;
    }
    plat_break_handler_install(); /* platform_os.c: a second Ctrl-C ends the process at once */
    if (headless) return 0;
    SDL_InitSubSystem(SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK); /* optional: pads/flight sticks */
    int ww = g_win_w > 0 ? g_win_w : SCREEN_W * scale, wh = g_win_h > 0 ? g_win_h : SCREEN_H * scale * 6 / 5;
    if (!SDL_CreateWindowAndRenderer(title, ww, wh, SDL_WINDOW_RESIZABLE | (g_fullscreen ? SDL_WINDOW_FULLSCREEN : 0), &g_win, &g_ren)) {
        fprintf(stderr, "SDL window: %s\n", SDL_GetError());
        return -1;
    }
    /* 320x200 on a 4:3 CRT: stretch to 320x240 aspect */
    SDL_SetRenderLogicalPresentation(g_ren, SCREEN_W, SCREEN_H * 6 / 5, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
    SDL_SetTextureScaleMode(g_tex, SDL_SCALEMODE_NEAREST);
    pad_open_first(); /* devices already connected (their ADDED events are ignored as duplicates) */
    return 0;
}

void plat_shutdown(void)
{
    plat_audio_close();
    if (g_pad) SDL_CloseGamepad(g_pad);
    if (g_joy) SDL_CloseJoystick(g_joy);
    g_pad = NULL;
    g_joy = NULL;
    if (g_tex) SDL_DestroyTexture(g_tex);
    if (g_ren) SDL_DestroyRenderer(g_ren);
    if (g_win) SDL_DestroyWindow(g_win);
    SDL_Quit();
}

/* the texture and logical presentation for a w x h picture (pixels 1.2 times as tall as wide) */
static bool use_texture(int w, int h)
{
    if (g_tex && g_tex_w == w && g_tex_h == h) return true;
    if (g_tex) SDL_DestroyTexture(g_tex);
    g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!g_tex) return false;
    g_tex_w = w, g_tex_h = h;
    SDL_SetRenderLogicalPresentation(g_ren, w, h * 6 / 5, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    /* the original screen: nearest; a hi-res canvas: sharp but even pixels at any window size */
#if SDL_VERSION_ATLEAST(3, 4, 0)
    SDL_SetTextureScaleMode(g_tex, w == SCREEN_W && h == SCREEN_H ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_PIXELART);
#else
    SDL_SetTextureScaleMode(g_tex, w == SCREEN_W && h == SCREEN_H ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
#endif
    return true;
}

void plat_present_canvas(const uint8_t *src, int w, int h, const uint8_t *pal)
{
    if (g_headless || !use_texture(w, h)) return;
    void *px;
    int pitch;
    if (!SDL_LockTexture(g_tex, NULL, &px, &pitch)) return;
    for (int y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)px + (size_t)y * (size_t)pitch);
        const uint8_t *s = src + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            const uint8_t *c = pal + s[x] * 3;
            row[x] = (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
        }
    }
    SDL_UnlockTexture(g_tex);
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    SDL_RenderTexture(g_ren, g_tex, NULL, NULL);
    SDL_RenderPresent(g_ren);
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

void plat_set_window(int w, int h, bool fullscreen)
{
    g_win_w = w, g_win_h = h;
    g_fullscreen = fullscreen;
}

void plat_window_size(int *w, int *h)
{
    *w = *h = 0;
    if (g_win) SDL_GetWindowSizeInPixels(g_win, w, h);
}

bool plat_is_headless(void) { return g_headless; }

int plat_refresh_hz(void)
{
    const SDL_DisplayMode *m = g_win ? SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(g_win)) : NULL;
    return m && m->refresh_rate > 1 ? (int)lround(m->refresh_rate) : 60;
}

uint64_t plat_ticks_ns(void) { return SDL_GetTicksNS(); }

void plat_present(const framebuffer *fb)
{
    if (g_headless || !use_texture(SCREEN_W, SCREEN_H)) return;
    void *px;
    int pitch;
    if (!SDL_LockTexture(g_tex, NULL, &px, &pitch)) return;
    for (int y = 0; y < SCREEN_H; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)px + y * pitch);
        const uint8_t *src = fb->pixels + y * SCREEN_W;
        for (int x = 0; x < SCREEN_W; x++) {
            const uint8_t *c = fb->palette + src[x] * 3;
            row[x] = (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
        }
    }
    SDL_UnlockTexture(g_tex);
    SDL_RenderClear(g_ren);
    SDL_RenderTexture(g_ren, g_tex, NULL, NULL);
    SDL_RenderPresent(g_ren);
}

/* Auto-repeat of Enter/Esc would skip whole screens (the original flushes the
 * BIOS buffer on screen entry); other keys keep repeating like DOS typematic. */
static bool drop_repeat(const SDL_KeyboardEvent *k)
{
    return k->repeat && (k->key == SDLK_RETURN || k->key == SDLK_KP_ENTER || k->key == SDLK_ESCAPE);
}

bool plat_poll(int *key_out)
{
    SDL_Event e;
    *key_out = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) return false;
        if (pad_device_event(&e) || window_hotkey(&e)) continue;
        /* one key per call: later events stay queued for the next poll */
        if (e.type == SDL_EVENT_KEY_DOWN && !drop_repeat(&e.key)) {
            *key_out = (int)e.key.key;
            if (*key_out) break;
        }
        {
            /* pad in plain SDL-keycode screens: map the menu layout onto SDL keys */
            int c = pad_event_code(&e, true);
            *key_out = c == 0x0d ? SDLK_RETURN : c == 0x1b ? SDLK_ESCAPE : c == 0x4800 ? SDLK_UP
                     : c == 0x5000 ? SDLK_DOWN : c == 0x4b00 ? SDLK_LEFT : c == 0x4d00 ? SDLK_RIGHT : 0;
            if (*key_out) break;
        }
    }
    return true;
}

static int dos_code(SDL_Keycode k, SDL_Keymod mod)
{
    bool shift = (mod & SDL_KMOD_SHIFT) != 0, ctrl = (mod & SDL_KMOD_CTRL) != 0;
    switch (k) {
    case SDLK_RETURN: case SDLK_KP_ENTER: return 0x0d;
    case SDLK_ESCAPE: return 0x1b;
    case SDLK_BACKSPACE: return 0x08;
    case SDLK_TAB: return 0x09;
    case SDLK_UP: case SDLK_KP_8: return 0x4800;
    case SDLK_DOWN: case SDLK_KP_2: return 0x5000;
    case SDLK_LEFT: case SDLK_KP_4: return 0x4b00;
    case SDLK_RIGHT: case SDLK_KP_6: return 0x4d00;
    case SDLK_PAGEUP: case SDLK_KP_9: return 0x4900;
    case SDLK_PAGEDOWN: case SDLK_KP_3: return 0x5100;
    case SDLK_HOME: case SDLK_KP_7: return 0x4700;
    case SDLK_END: case SDLK_KP_1: return 0x4f00;
    case SDLK_KP_MINUS: return 0x4a00;
    case SDLK_KP_PLUS: return 0x4e00;
    default: break;
    }
    if (k >= 0x20 && k < 0x7f) {
        int c = (int)k;
        if (ctrl && c >= 'a' && c <= 'z') return c - 'a' + 1;
        if (shift) {
            static const char from[] = "1234567890-=[];'`\\,./", to[] = "!@#$%^&*()_+{}:\"~|<>?";
            if (c >= 'a' && c <= 'z') return c - 32;
            for (int i = 0; from[i]; i++)
                if (from[i] == c) return to[i];
        }
        return c;
    }
    return 0;
}

bool plat_poll_dos(int *key_out)
{
    SDL_Event e;
    *key_out = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) return false;
        if (pad_device_event(&e) || window_hotkey(&e)) continue;
        if (e.type == SDL_EVENT_KEY_DOWN && !drop_repeat(&e.key)) {
            *key_out = dos_code(e.key.key, e.key.mod);
            if (*key_out) break;
        }
        /* the front end always uses the menu button layout */
        *key_out = pad_event_code(&e, true);
        if (*key_out) break;
    }
    return true;
}

/* PC set-1 scancode for the keys kbd_get_key_nowait reports as scan<<8 (0x3b..0x53) */
static int pc_scan(SDL_Scancode sc)
{
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F10) return 0x3b + (sc - SDL_SCANCODE_F1);
    if (sc == SDL_SCANCODE_F11) return 0x85; /* BIOS extended codes */
    if (sc == SDL_SCANCODE_F12) return 0x86;
    switch (sc) {
    case SDL_SCANCODE_HOME: case SDL_SCANCODE_KP_7: return 0x47;
    case SDL_SCANCODE_UP: case SDL_SCANCODE_KP_8: return 0x48;
    case SDL_SCANCODE_PAGEUP: case SDL_SCANCODE_KP_9: return 0x49;
    case SDL_SCANCODE_KP_MINUS: return 0x4a;
    case SDL_SCANCODE_LEFT: case SDL_SCANCODE_KP_4: return 0x4b;
    case SDL_SCANCODE_KP_5: return 0x4c;
    case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_KP_6: return 0x4d;
    case SDL_SCANCODE_KP_PLUS: return 0x4e;
    case SDL_SCANCODE_END: case SDL_SCANCODE_KP_1: return 0x4f;
    case SDL_SCANCODE_DOWN: case SDL_SCANCODE_KP_2: return 0x50;
    case SDL_SCANCODE_PAGEDOWN: case SDL_SCANCODE_KP_3: return 0x51;
    case SDL_SCANCODE_INSERT: case SDL_SCANCODE_KP_0: return 0x52;
    case SDL_SCANCODE_DELETE: case SDL_SCANCODE_KP_PERIOD: return 0x53;
    default: return 0;
    }
}

static int game_code(const SDL_KeyboardEvent *k)
{
    int sc = pc_scan(k->scancode);
    if (sc) return sc << 8 | ((k->mod & SDL_KMOD_CTRL) ? 1 : (k->mod & SDL_KMOD_SHIFT) ? 2 : 0);
    int c = dos_code(k->key, k->mod);
    return c > 0xff ? 0 : c;
}

/* in flight the keys go through the bindings (controls.h: key ids, settings [keyboard]) */
static int flight_key(const SDL_KeyboardEvent *k)
{
    int id = pc_scan(k->scancode);
    if (id) id |= 0x100;
    else if (k->key == SDLK_RETURN || k->key == SDLK_KP_ENTER) id = 0x0d;
    else if (k->key == SDLK_ESCAPE) id = 0x1b;
    else if (k->key == SDLK_BACKSPACE) id = 0x08;
    else if (k->key == SDLK_TAB) id = 0x09;
    else if (k->key >= 0x20 && k->key < 0x7f) id = (int)k->key;
    int mods = ((k->mod & SDL_KMOD_SHIFT) ? CK_SHIFT : 0) | ((k->mod & SDL_KMOD_CTRL) ? CK_CTRL : 0);
    return id ? controls_key(id, mods, game_code(k)) : game_code(k);
}

/* ---- gamepads / joysticks ------------------------------------------------------------
 * The first connected pad (SDL gamepad mapping) or, failing that, the first plain joystick
 * is used. Devices present at start-up are opened in plat_init; hot-plug events are handled
 * by every poll function, so a pad plugged in on any screen works. Buttons arrive as keys:
 * one layout for menus (front end, in-flight menu, pause), another in flight. */
static bool g_pad_menu;   /* true: menu button layout (set by plat_set_pad_menu) */
static int g_menu_axis;   /* left-stick direction last reported as an arrow in menus */
static bool g_trig_down[2]; /* flight: LT/RT pressed past half way (bindable as buttons) */

/* SU25_PAD=<name substring> picks one device when several are connected (case-insensitive) */
static bool pad_wanted(const char *name)
{
    const char *want = SDL_getenv("SU25_PAD");
    if (!want || !*want) return true;
    if (!name) return false;
    size_t n = SDL_strlen(want);
    for (const char *p = name; *p; p++)
        if (SDL_strncasecmp(p, want, n) == 0) return true;
    return false;
}

static void pad_open_first(void)
{
    if (g_pad || g_joy) return;
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n && !g_pad; i++)
        if (pad_wanted(SDL_GetGamepadNameForID(ids[i]))) g_pad = SDL_OpenGamepad(ids[i]);
    SDL_free(ids);
    if (g_pad) {
        fprintf(stderr, "gamepad: %s\n", SDL_GetGamepadName(g_pad));
        return;
    }
    ids = SDL_GetJoysticks(&n);
    for (int i = 0; ids && i < n && !g_joy; i++)
        if (!SDL_IsGamepad(ids[i]) && pad_wanted(SDL_GetJoystickNameForID(ids[i]))) g_joy = SDL_OpenJoystick(ids[i]);
    SDL_free(ids);
    if (g_joy) fprintf(stderr, "joystick: %s\n", SDL_GetJoystickName(g_joy));
}

/* hot-plug; returns true if the event was a device event */
static bool pad_device_event(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        if (!g_pad && pad_wanted(SDL_GetGamepadNameForID(e->gdevice.which))) {
            if (g_joy) { /* prefer a proper gamepad over a raw joystick */
                SDL_CloseJoystick(g_joy);
                g_joy = NULL;
            }
            g_pad = SDL_OpenGamepad(e->gdevice.which);
            if (g_pad) fprintf(stderr, "gamepad: %s\n", SDL_GetGamepadName(g_pad));
        }
        return true;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (g_pad && SDL_GetGamepadID(g_pad) == e->gdevice.which) {
            SDL_CloseGamepad(g_pad);
            g_pad = NULL;
            pad_open_first();
        }
        return true;
    case SDL_EVENT_JOYSTICK_ADDED:
        if (!g_pad && !g_joy && !SDL_IsGamepad(e->jdevice.which) && pad_wanted(SDL_GetJoystickNameForID(e->jdevice.which))) {
            g_joy = SDL_OpenJoystick(e->jdevice.which);
            if (g_joy) fprintf(stderr, "joystick: %s\n", SDL_GetJoystickName(g_joy));
        }
        return true;
    case SDL_EVENT_JOYSTICK_REMOVED:
        if (g_joy && SDL_GetJoystickID(g_joy) == e->jdevice.which) {
            SDL_CloseJoystick(g_joy);
            g_joy = NULL;
            pad_open_first();
        }
        return true;
    default: return false;
    }
}

void plat_set_pad_menu(bool menu) { g_pad_menu = menu; g_menu_axis = 0; }

/* menu layout: d-pad / left stick = arrows, A/Start = Enter, B/Back = Esc,
 * shoulders = PgUp/PgDn, Y = 'y' (yes in prompts), X = 'n' */
static int pad_menu_code(int button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return 0x4800;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return 0x5000;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return 0x4b00;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return 0x4d00;
    case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_START: return 0x0d;
    case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_BACK: return 0x1b;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return 0x4900;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return 0x5100;
    case SDL_GAMEPAD_BUTTON_NORTH: return 'y';
    case SDL_GAMEPAD_BUTTON_WEST: return 'n';
    default: return 0;
    }
}

/* flight layout: the [gamepad] bindings (controls.c; defaults A fire, B next target, X gear,
 * Y brakes, LB/RB weapon -/+, d-pad up/down cockpit/chase, left/right airbrake/waypoint, Back
 * menu, Start pause, stick clicks flare / recentre the view). The stick, look and throttle
 * axes are read by the game loop (plat_pad_axes, plat_pad_extra). */
static int pad_flight_code(int button) { return controls_pad_button(button); }

/* a plain joystick (flight stick): [joystick] bindings (default trigger = fire, button 2 = next
 * target, then gear, brakes, weapon -/+, airbrake, waypoint) */
static int joy_code(int button)
{
    if (g_pad_menu) return button == 0 ? 0x0d : button == 1 ? 0x1b : 0;
    return controls_joy_button(button);
}

/* pad event -> key code (0 = none) */
static int pad_event_code(const SDL_Event *e, bool menu)
{
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (!g_pad || SDL_GetGamepadID(g_pad) != e->gbutton.which) return 0;
        return menu ? pad_menu_code(e->gbutton.button) : pad_flight_code(e->gbutton.button);
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
        if (!g_joy || SDL_GetJoystickID(g_joy) != e->jbutton.which) return 0;
        return joy_code(e->jbutton.button);
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (!g_pad || SDL_GetGamepadID(g_pad) != e->gaxis.which) return 0;
        if (!menu) { /* flight: a trigger pressed past half way is a button */
            int t = e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? 0 : e->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER ? 1 : -1;
            if (t < 0) return 0;
            bool down = e->gaxis.value > (g_trig_down[t] ? 12000 : 16000);
            bool press = down && !g_trig_down[t];
            g_trig_down[t] = down;
            return press ? controls_pad_button(t ? PADB_RT : PADB_LT) : 0;
        }
        /* menus: the left stick acts as arrow keys, one press per push */
        if (e->gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX && e->gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY) return 0;
        int v = e->gaxis.value, dir = 0;
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) dir = v < -20000 ? 0x4800 : v > 20000 ? 0x5000 : 0;
        else dir = v < -20000 ? 0x4b00 : v > 20000 ? 0x4d00 : 0;
        bool same_axis = (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) == (g_menu_axis == 0x4800 || g_menu_axis == 0x5000);
        if (!dir) {
            if (same_axis && (v > -8000 && v < 8000)) g_menu_axis = 0;
            return 0;
        }
        if (dir == g_menu_axis) return 0;
        g_menu_axis = dir;
        return dir;
    }
    default: return 0;
    }
}

bool plat_poll_game(int *key_out)
{
    SDL_Event e;
    *key_out = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) return false;
        if (pad_device_event(&e) || window_hotkey(&e)) continue;
        if (e.type == SDL_EVENT_KEY_DOWN) {
            if (!drop_repeat(&e.key)) *key_out = g_pad_menu ? game_code(&e.key) : flight_key(&e.key);
        } else {
            *key_out = pad_event_code(&e, g_pad_menu);
        }
        if (*key_out) break;
    }
    return true;
}

/* gamepad sticks drift: radial dead zone, then rescale so full deflection is still full */
static void pad_deadzone(int *x, int *y, int dz)
{
    double fx = *x, fy = *y, m = sqrt(fx * fx + fy * fy);
    if (m < dz || m == 0 || dz >= 32767) { /* (dz is a setting: 0 = no dead zone) */
        *x = *y = 0;
        return;
    }
    double k = (m - dz) / (32767.0 - dz) / m * 32767.0;
    fx *= k;
    fy *= k;
    *x = (int)(fx > 32767 ? 32767 : fx < -32767 ? -32767 : fx);
    *y = (int)(fy > 32767 ? 32767 : fy < -32767 ? -32767 : fy);
}

static int pad_axis(int axis)
{
    if (axis == PAD_AXIS_TRIGGERS)
        return SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) - SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    return axis >= 0 && axis < SDL_GAMEPAD_AXIS_COUNT ? SDL_GetGamepadAxis(g_pad, (SDL_GamepadAxis)axis) : 0;
}

static int joy_axis(int axis) { return axis >= 0 && axis < SDL_GetNumJoystickAxes(g_joy) ? SDL_GetJoystickAxis(g_joy, axis) : 0; }

/* [gamepad]/[joystick] response: sensitivity * |v|^curve (the identity at the defaults), inversion */
static int shape(int v, const controls_axes *c, bool invert)
{
    if (c->curve != 1.0 || c->sensitivity != 1.0) {
        double f = pow(fabs(v / 32767.0), c->curve) * c->sensitivity * 32767.0;
        f = f > 32767 ? 32767 : f;
        v = v < 0 ? -(int)f : (int)f;
    }
    return invert ? -v : v;
}

bool plat_pad_axes(int *x, int *y)
{
    const controls_axes *c = g_pad ? controls_pad_axes() : controls_joy_axes();
    if (g_pad) {
        *x = pad_axis(c->axis_x);
        *y = pad_axis(c->axis_y);
    } else if (g_joy && SDL_GetNumJoystickAxes(g_joy) >= 2) {
        *x = joy_axis(c->axis_x);
        *y = joy_axis(c->axis_y);
    } else {
        return false;
    }
    pad_deadzone(x, y, c->deadzone);
    *x = shape(*x, c, c->invert_x);
    *y = shape(*y, c, c->invert_y);
    return true;
}

/* an absolute throttle axis -> 0..100 %: centred axes (sticks, levers, RT-LT) forward/negative =
 * 100 %, a single trigger pulled = 100 % */
static int throttle_pct(int v, bool centred, bool invert, bool round)
{
    int pct = centred ? ((32767 - v) * 100 + (round ? 32767 : 0)) / 65534 : (v * 100 + (round ? 16383 : 0)) / 32767;
    pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    return invert ? 100 - pct : pct;
}

bool plat_pad_throttle_absolute(void)
{
    return (g_pad ? controls_pad_axes() : controls_joy_axes())->throttle == THR_ABSOLUTE;
}

int plat_pad_throttle_step_ms(void)
{
    int ms = (g_pad ? controls_pad_axes() : controls_joy_axes())->step_ms;
    return ms > 0 ? ms : 100;
}

bool plat_pad_extra(int *look_x, int *look_y, int *throttle_up, int *throttle_down, int *throttle_abs)
{
    *look_x = *look_y = *throttle_up = *throttle_down = 0;
    *throttle_abs = -1;
    if (g_pad) {
        const controls_axes *c = controls_pad_axes();
        *look_x = pad_axis(c->look_x);
        *look_y = pad_axis(c->look_y);
        pad_deadzone(look_x, look_y, c->look_deadzone);
        if (c->invert_look_x) *look_x = -*look_x;
        if (c->invert_look_y) *look_y = -*look_y;
        if (c->throttle == THR_STEP) {
            /* held triggers step the throttle (the game loop counts > 8000 as held) */
            int up = SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
            int dn = SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
            int t = c->trigger_threshold;
            *throttle_up = t == 8000 ? up : up > t ? 32767 : 0;
            *throttle_down = t == 8000 ? dn : dn > t ? 32767 : 0;
        } else if (c->throttle == THR_ABSOLUTE && c->throttle_axis >= 0) {
            int a = c->throttle_axis;
            if (a == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || a == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)
                *throttle_abs = throttle_pct(pad_axis(a), false, c->throttle_invert, true);
            else /* RT-LT is positive when pulled: negate it to "forward" */
                *throttle_abs = throttle_pct(a == PAD_AXIS_TRIGGERS ? -pad_axis(a) : pad_axis(a), true, c->throttle_invert, true);
        }
        return true;
    }
    if (g_joy) {
        /* flight sticks usually put the throttle lever on axis 2 (or 3 with a twist rudder) */
        const controls_axes *c = controls_joy_axes();
        int n = SDL_GetNumJoystickAxes(g_joy);
        int a = c->throttle_axis == -1 ? (n >= 4 ? 3 : 2) : c->throttle_axis;
        if (c->throttle != THR_OFF && (n >= 3 || c->throttle_axis != -1) && a >= 0 && a < n)
            *throttle_abs = throttle_pct(SDL_GetJoystickAxis(g_joy, a), true, c->throttle_invert, c->throttle == THR_ABSOLUTE); /* forward = 100% */
        return true;
    }
    return false;
}

uint64_t plat_ticks_ms(void) { return SDL_GetTicks(); }
void plat_delay(uint32_t ms) { SDL_Delay(ms); }

int plat_screenshot(const framebuffer *fb, const char *path)
{
    /* PPM (P6), dependency free; convert with ImageMagick if needed */
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) fwrite(fb->palette + fb->pixels[i] * 3, 1, 3, f);
    fclose(f);
    return 0;
}

/* ---- audio: an SDL3 audio stream; its callback pulls the samples from the fill function ---- */
static SDL_AudioStream *g_audio;
static plat_audio_fill g_audio_fill;
static void *g_audio_user;
static int g_audio_channels;

static void SDLCALL audio_cb(void *u, SDL_AudioStream *st, int additional, int total)
{
    (void)u;
    (void)total;
    /* SDL holds the stream's lock during the callback: plat_audio_lock takes the same lock */
    int16_t buf[1024];
    int frame_bytes = (int)sizeof(int16_t) * g_audio_channels;
    int max_frames = (int)(sizeof buf / sizeof buf[0]) / g_audio_channels;
    while (additional > 0) {
        int n = (additional + frame_bytes - 1) / frame_bytes;
        if (n > max_frames) n = max_frames;
        g_audio_fill(g_audio_user, buf, n);
        SDL_PutAudioStreamData(st, buf, n * frame_bytes);
        additional -= n * frame_bytes;
    }
}

bool plat_audio_open(int rate, int channels, plat_audio_fill fill, void *user)
{
    if (g_audio) return true;
    if (!fill || channels < 1 || channels > 2) return false;
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        fprintf(stderr, "sound: SDL audio: %s\n", SDL_GetError());
        return false;
    }
    g_audio_fill = fill;
    g_audio_user = user;
    g_audio_channels = channels;
    SDL_AudioSpec spec = {SDL_AUDIO_S16, channels, rate};
    g_audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_cb, NULL);
    if (!g_audio) {
        fprintf(stderr, "sound: SDL audio: %s\n", SDL_GetError());
        return false;
    }
    SDL_ResumeAudioStreamDevice(g_audio);
    return true;
}

void plat_audio_close(void)
{
    if (!g_audio) return;
    SDL_DestroyAudioStream(g_audio); /* stops the device; waits for a running callback */
    g_audio = NULL;
}

void plat_audio_lock(void)
{
    if (g_audio) SDL_LockAudioStream(g_audio);
}

void plat_audio_unlock(void)
{
    if (g_audio) SDL_UnlockAudioStream(g_audio);
}
