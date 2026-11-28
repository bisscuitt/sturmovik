#include "controls.h"

#include <SDL3/SDL_gamepad.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "settings.h"

/* ---- the in-flight actions ------------------------------------------------------------
 * code = the key code the original's in-flight switch acts on (what the binding sends);
 * alt = other codes the switch treats the same (a plain-keyboard key producing one of them is
 * dropped once the action is rebound). Defaults = the port's fixed layouts before remapping. */
typedef struct {
    const char *name;
    int code;
    int alt[3];
    const char *keys, *pad, *joy;
    const char *what;
} action_def;

static const action_def k_actions[] = {
    {"stick_forward", 0x4800, {0}, "Up", "", "", "stick forward (nose down); with a pad/stick: look up"},
    {"stick_back", 0x5000, {0}, "Down", "", "", "stick back (nose up); with a pad/stick: look down"},
    {"stick_left", 0x4b00, {0}, "Left", "", "", "stick left (roll left)"},
    {"stick_right", 0x4d00, {0}, "Right", "", "", "stick right (roll right)"},
    {"stick_forward_left", 0x4700, {0}, "Home", "", "", "stick forward + left"},
    {"stick_forward_right", 0x4900, {0}, "PgUp", "", "", "stick forward + right"},
    {"stick_back_left", 0x4f00, {0}, "End", "", "", "stick back + left"},
    {"stick_back_right", 0x5100, {0}, "PgDn", "", "", "stick back + right"},
    {"stick_centre", 0x4c00, {'/'}, "Kp5, Slash", "", "", "centre the stick (with a pad/stick: centre the view)"},
    {"look_up", 0x4801, {0}, "Ctrl+Up", "", "", "look up"},
    {"look_down", 0x5001, {0}, "Ctrl+Down", "", "", "look down"},
    {"look_left", 0x4b01, {0}, "Ctrl+Left", "", "", "look left"},
    {"look_right", 0x4d01, {0}, "Ctrl+Right", "", "", "look right"},
    {"look_centre", 0x4c01, {0}, "Ctrl+Kp5", "rs", "", "centre the view"},
    {"throttle_0", '1', {0}, "1", "", "", "throttle 0 %"},
    {"throttle_15", '2', {0}, "2", "", "", "throttle 15 %"},
    {"throttle_30", '3', {0}, "3", "", "", "throttle 30 %"},
    {"throttle_45", '4', {0}, "4", "", "", "throttle 45 %"},
    {"throttle_100", '5', {0}, "5", "", "", "throttle 100 %"},
    {"throttle_up", '6', {0}, "6", "", "", "throttle +5 %"},
    {"throttle_down", '`', {0}, "`", "", "", "throttle -5 %"},
    {"gear", 'g', {'G'}, "g, Shift+g", "x", "joy2", "landing gear"},
    {"brakes", 'b', {'B'}, "b, Shift+b", "y", "joy3", "wheel brakes"},
    {"airbrake", 'v', {'V'}, "v, Shift+v", "dpleft", "joy6", "airbrake"},
    {"fire", ' ', {0}, "Space", "a", "joy0", "fire the selected weapon"},
    {"weapon_prev", 'q', {'Q'}, "q, Shift+q", "lb", "joy4", "previous weapon"},
    {"weapon_next", 'w', {'W'}, "w, Shift+w", "rb", "joy5", "next weapon"},
    {"target_next", 0x0d, {'a'}, "Enter, a", "b", "joy1", "next target"},
    {"target_prev", 's', {'\''}, "s, '", "", "", "previous target"},
    {"flare", 'd', {'D'}, "d, Shift+d", "ls", "", "drop a flare"},
    {"chaff", 'f', {'F'}, "f, Shift+f", "", "", "drop chaff"},
    {"jammer_e", 'e', {'E'}, "e, Shift+e", "", "", "jammer (E)"},
    {"jammer_r", 'r', {'R'}, "r, Shift+r", "", "", "jammer (R)"},
    {"waypoint_next", 'z', {0}, "z", "dpright", "joy7", "next waypoint"},
    {"waypoint_prev", 'Z', {0}, "Shift+z", "", "", "previous waypoint"},
    {"time_x2", 't', {'T'}, "t, Shift+t", "", "", "time x2 on/off"},
    {"view_cockpit", 0x3b00, {0}, "F1", "dpup", "", "cockpit view"},
    {"view_reverse", 0x3c00, {0}, "F2", "", "", "reverse view"},
    {"map", 0x3d00, {0}, "F3", "", "", "campaign map"},
    {"view_side", 0x3e00, {0}, "F4", "", "", "side view"},
    {"view_side2", 0x3e02, {0}, "Shift+F4", "", "", "other side view"},
    {"view_chase", 0x3f00, {0}, "F5", "dpdown", "", "chase view"},
    {"view_front", 0x3f02, {0}, "Shift+F5", "", "", "front view"},
    {"view_track", 0x4000, {0}, "F6", "", "", "tracking view"},
    {"view_orbit", 0x4002, {0}, "Shift+F6", "", "", "orbit view"},
    {"view_to_target", 0x4100, {0}, "F7", "", "", "player to target view"},
    {"view_from_target", 0x4200, {0}, "F8", "", "", "target to player view"},
    {"view_overhead", 0x4300, {0}, "F9", "", "", "overhead view"},
    {"view_overhead_lower", 0x4302, {0}, "Shift+F9", "", "", "overhead view, lower"},
    {"view_target", 0x4400, {0}, "F10", "", "", "target cockpit view"},
    {"zoom_in", '+', {'=', 0x4e00}, "Equals, Shift+Equals, KpPlus", "", "", "zoom in"},
    {"zoom_out", '-', {'_', 0x4a00}, "Minus, Shift+Minus, KpMinus", "", "", "zoom out"},
    {"panel", 0x08, {0}, "Backspace", "", "", "instrument panel on/off"},
    {"hud_colour_next", 'h', {0}, "h", "", "", "next HUD colour"},
    {"hud_colour_prev", 'H', {0}, "Shift+h", "", "", "previous HUD colour"},
    {"rwr_range_up", ',', {0}, "Comma", "", "", "RWR scope range +"},
    {"rwr_range_down", '.', {0}, "Period", "", "", "RWR scope range -"},
    {"menu", 0x1b, {0}, "Esc", "back", "", "menu bar"},
    {"pause", 0x10, {0}, "Ctrl+p", "start", "", "pause"},
    {"end_mission", 0x11, {0}, "Ctrl+q", "", "", "end the mission"},
    {"eject", 'C', {0}, "Shift+c", "", "", "eject"},
    {"rearm", 0x12, {0}, "Ctrl+r", "", "", "rearm (the mission scores nothing)"},
    {"quit", 0x03, {0}, "Ctrl+c", "", "", "quit to DOS (asks first)"},
    {"help", 0x8600, {0}, "F12", "", "", "this key help (port addition)"},
};
#define NACT ((int)(sizeof k_actions / sizeof k_actions[0]))

/* ---- names ------------------------------------------------------------------------------ */

static const struct {
    const char *name, *show;
    int id;
} k_keys[] = {
    {"Enter", "Enter", 0x0d}, {"Return", NULL, 0x0d}, {"Esc", "Esc", 0x1b}, {"Escape", NULL, 0x1b},
    {"Backspace", "Bksp", 0x08}, {"BS", NULL, 0x08}, {"Tab", "Tab", 0x09}, {"Space", "Space", ' '},
    {"Comma", ",", ','}, {"Period", ".", '.'}, {"Slash", "/", '/'}, {"Backslash", "\\", '\\'},
    {"Minus", "-", '-'}, {"Equals", "=", '='}, {"Backquote", "`", '`'}, {"Apostrophe", "'", '\''},
    {"Semicolon", ";", ';'}, {"LeftBracket", "[", '['}, {"RightBracket", "]", ']'}, {"Hash", "#", '#'},
    {"Up", "Up", 0x148}, {"Down", "Down", 0x150}, {"Left", "Left", 0x14b}, {"Right", "Right", 0x14d},
    {"Home", "Home", 0x147}, {"End", "End", 0x14f}, {"PgUp", "PgUp", 0x149}, {"PgDn", "PgDn", 0x151},
    {"Ins", "Ins", 0x152}, {"Del", "Del", 0x153}, {"Kp5", "Kp5", 0x14c}, {"KpMinus", "Kp-", 0x14a},
    {"KpPlus", "Kp+", 0x14e}, {"F11", "F11", 0x185}, {"F12", "F12", 0x186},
    /* the keypad's other names: the same PC keys as the cursor block (NumLock off) */
    {"Kp8", NULL, 0x148}, {"Kp2", NULL, 0x150}, {"Kp4", NULL, 0x14b}, {"Kp6", NULL, 0x14d}, {"Kp7", NULL, 0x147},
    {"Kp1", NULL, 0x14f}, {"Kp9", NULL, 0x149}, {"Kp3", NULL, 0x151}, {"Kp0", NULL, 0x152}, {"KpPeriod", NULL, 0x153},
};

static const struct {
    const char *name, *show;
    int b;
} k_buttons[] = {
    {"a", "A", SDL_GAMEPAD_BUTTON_SOUTH}, {"b", "B", SDL_GAMEPAD_BUTTON_EAST},
    {"x", "X", SDL_GAMEPAD_BUTTON_WEST}, {"y", "Y", SDL_GAMEPAD_BUTTON_NORTH},
    {"back", "Back", SDL_GAMEPAD_BUTTON_BACK}, {"guide", "Guide", SDL_GAMEPAD_BUTTON_GUIDE},
    {"start", "Start", SDL_GAMEPAD_BUTTON_START}, {"ls", "L click", SDL_GAMEPAD_BUTTON_LEFT_STICK},
    {"rs", "R click", SDL_GAMEPAD_BUTTON_RIGHT_STICK}, {"lb", "LB", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
    {"rb", "RB", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}, {"dpup", "Pad up", SDL_GAMEPAD_BUTTON_DPAD_UP},
    {"dpdown", "Pad dn", SDL_GAMEPAD_BUTTON_DPAD_DOWN}, {"dpleft", "Pad l", SDL_GAMEPAD_BUTTON_DPAD_LEFT},
    {"dpright", "Pad r", SDL_GAMEPAD_BUTTON_DPAD_RIGHT}, {"misc1", "Misc", SDL_GAMEPAD_BUTTON_MISC1},
    {"paddle1", "P1", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1}, {"paddle2", "P2", SDL_GAMEPAD_BUTTON_LEFT_PADDLE1},
    {"paddle3", "P3", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2}, {"paddle4", "P4", SDL_GAMEPAD_BUTTON_LEFT_PADDLE2},
    {"touchpad", "Touch", SDL_GAMEPAD_BUTTON_TOUCHPAD}, {"lt", "LT", PADB_LT}, {"rt", "RT", PADB_RT},
};

static const struct {
    const char *name, *show;
    int axis;
} k_axes[] = {
    {"leftx", "LX", SDL_GAMEPAD_AXIS_LEFTX}, {"lefty", "LY", SDL_GAMEPAD_AXIS_LEFTY},
    {"rightx", "RX", SDL_GAMEPAD_AXIS_RIGHTX}, {"righty", "RY", SDL_GAMEPAD_AXIS_RIGHTY},
    {"lt", "LT", SDL_GAMEPAD_AXIS_LEFT_TRIGGER}, {"rt", "RT", SDL_GAMEPAD_AXIS_RIGHT_TRIGGER},
    {"triggers", "RT-LT", PAD_AXIS_TRIGGERS}, {"none", "none", -1},
};

/* "Shift+Ctrl+x" -> id/mods; false if unknown */
static bool parse_key(const char *s, int *id, int *mods)
{
    *mods = 0;
    for (;;) {
        if (!strncasecmp(s, "Shift+", 6)) *mods |= CK_SHIFT, s += 6;
        else if (!strncasecmp(s, "Ctrl+", 5)) *mods |= CK_CTRL, s += 5;
        else break;
    }
    for (size_t i = 0; i < sizeof k_keys / sizeof k_keys[0]; i++)
        if (!strcasecmp(s, k_keys[i].name)) return *id = k_keys[i].id, true;
    if ((s[0] == 'F' || s[0] == 'f') && s[1] >= '1' && s[1] <= '9') {
        int n = atoi(s + 1);
        if (n >= 1 && n <= 10 && (s[2] == 0 || (n == 10 && s[3] == 0))) return *id = 0x100 | (0x3a + n), true;
    }
    if (s[0] > 0x20 && s[0] < 0x7f && !s[1]) return *id = tolower((unsigned char)s[0]), true;
    return false;
}

static void show_key(int id, int mods, char *buf, size_t n)
{
    const char *pre = (mods & CK_CTRL) ? ((mods & CK_SHIFT) ? "^sh-" : "^") : (mods & CK_SHIFT) ? "sh-" : "";
    for (size_t i = 0; i < sizeof k_keys / sizeof k_keys[0]; i++)
        if (k_keys[i].id == id && k_keys[i].show) {
            snprintf(buf, n, "%s%s", pre, k_keys[i].show);
            return;
        }
    if (id > 0x13a && id <= 0x144) snprintf(buf, n, "%sF%d", pre, id - 0x13a);
    else snprintf(buf, n, "%s%c", pre, toupper(id & 0x7f));
}

static int parse_button(const char *s)
{
    for (size_t i = 0; i < sizeof k_buttons / sizeof k_buttons[0]; i++)
        if (!strcasecmp(s, k_buttons[i].name)) return k_buttons[i].b;
    return -1;
}

static int parse_joy_button(const char *s)
{
    if (strncasecmp(s, "joy", 3) || !isdigit((unsigned char)s[3])) return -1;
    int b = atoi(s + 3);
    return b < 64 ? b : -1;
}

static int parse_pad_axis(const char *s, int def)
{
    for (size_t i = 0; i < sizeof k_axes / sizeof k_axes[0]; i++)
        if (!strcasecmp(s, k_axes[i].name)) return k_axes[i].axis;
    fprintf(stderr, "settings: unknown gamepad axis '%s'\n", s);
    return def;
}

const char *controls_axis_name(int axis)
{
    for (size_t i = 0; i < sizeof k_axes / sizeof k_axes[0]; i++)
        if (k_axes[i].axis == axis) return k_axes[i].show;
    return "?";
}

/* ---- bindings ---------------------------------------------------------------------------- */

#define MAXB 8
typedef struct {
    int n;
    int v[MAXB]; /* keyboard: id | mods << 16; buttons: the button */
} blist;

static blist g_bind[3][NACT];  /* [device][action] */
static bool g_custom[3][NACT];  /* differs from the default */
static controls_axes g_pad_axes, g_joy_axes;
static const char *const k_section[3] = {"keyboard", "gamepad", "joystick"};

static blist parse_list(int dev, const char *s, const char *action)
{
    blist l = {0};
    char tok[64];
    while (s && *s) {
        const char *e = strchr(s, ',');
        size_t n = e ? (size_t)(e - s) : strlen(s);
        while (n && isspace((unsigned char)*s)) s++, n--;
        while (n && isspace((unsigned char)s[n - 1])) n--;
        if (n && n < sizeof tok) {
            memcpy(tok, s, n);
            tok[n] = 0;
            int v = -1, id, mods;
            if (dev == 0) v = parse_key(tok, &id, &mods) ? id | mods << 16 : -1;
            else if (dev == 1) v = parse_button(tok);
            else v = parse_joy_button(tok);
            if (v < 0) fprintf(stderr, "settings: [%s] %s: unknown %s '%s'\n", k_section[dev], action,
                               dev ? "button" : "key", tok);
            else if (l.n < MAXB) l.v[l.n++] = v;
        }
        s = e ? e + 1 : NULL;
    }
    return l;
}

static const char *default_of(int dev, int a)
{
    return dev == 0 ? k_actions[a].keys : dev == 1 ? k_actions[a].pad : k_actions[a].joy;
}

static void read_axes(controls_axes *ax, const char *sec, bool pad)
{
    const char *s;
    if (pad) {
        ax->axis_x = parse_pad_axis(settings_str(sec, "stick_x", "leftx"), SDL_GAMEPAD_AXIS_LEFTX);
        ax->axis_y = parse_pad_axis(settings_str(sec, "stick_y", "lefty"), SDL_GAMEPAD_AXIS_LEFTY);
        ax->look_x = parse_pad_axis(settings_str(sec, "look_x", "rightx"), SDL_GAMEPAD_AXIS_RIGHTX);
        ax->look_y = parse_pad_axis(settings_str(sec, "look_y", "righty"), SDL_GAMEPAD_AXIS_RIGHTY);
        ax->invert_look_x = settings_bool(sec, "invert_look_x", false);
        ax->invert_look_y = settings_bool(sec, "invert_look_y", false);
        ax->look_deadzone = settings_int(sec, "look_deadzone", 8000);
        ax->deadzone = settings_int(sec, "deadzone", 6000);
        s = settings_str(sec, "throttle_axis", "triggers");
        ax->throttle_axis = parse_pad_axis(s, PAD_AXIS_TRIGGERS);
        ax->trigger_threshold = settings_int(sec, "trigger_threshold", 8000);
    } else {
        ax->axis_x = settings_int(sec, "stick_x", 0);
        ax->axis_y = settings_int(sec, "stick_y", 1);
        ax->look_x = ax->look_y = -1;
        ax->deadzone = settings_int(sec, "deadzone", 1500);
        s = settings_str(sec, "throttle_axis", "auto");
        ax->throttle_axis = !strcasecmp(s, "auto") ? -1 : !strcasecmp(s, "none") ? -2 : atoi(s);
    }
    ax->invert_x = settings_bool(sec, "invert_x", false);
    ax->invert_y = settings_bool(sec, "invert_y", false);
    ax->curve = settings_float(sec, "curve", 1.0);
    ax->sensitivity = settings_float(sec, "sensitivity", 1.0);
    if (ax->curve <= 0) ax->curve = 1.0;
    if (ax->sensitivity <= 0) ax->sensitivity = 1.0;
    s = settings_str(sec, "throttle", "step");
    ax->throttle = !strcasecmp(s, "absolute") ? THR_ABSOLUTE : !strcasecmp(s, "off") ? THR_OFF : THR_STEP;
    if (strcasecmp(s, "absolute") && strcasecmp(s, "off") && strcasecmp(s, "step"))
        fprintf(stderr, "settings: [%s] throttle: unknown mode '%s' (step, absolute or off)\n", sec, s);
    ax->throttle_invert = settings_bool(sec, "throttle_invert", false);
    ax->step_ms = settings_int(sec, "throttle_step_ms", 100);
}

void controls_init(void)
{
    for (int dev = 0; dev < 3; dev++)
        for (int a = 0; a < NACT; a++) {
            blist def = parse_list(dev, default_of(dev, a), k_actions[a].name);
            const char *v = settings_str(k_section[dev], k_actions[a].name, NULL);
            g_bind[dev][a] = v ? parse_list(dev, v, k_actions[a].name) : def;
            g_custom[dev][a] = v && memcmp(&g_bind[dev][a], &def, sizeof def) != 0;
        }
    /* unknown action names are probably typos */
    for (int dev = 0; dev < 3; dev++) {
        const char *k;
        for (int i = 0; (k = ini_key_at(settings(), k_section[dev], i)); i++) {
            bool known = false;
            for (int a = 0; a < NACT && !known; a++) known = !strcasecmp(k, k_actions[a].name);
            static const char *const axis_keys[] = {"stick_x", "stick_y", "invert_x", "invert_y", "deadzone", "curve",
                "sensitivity", "look_x", "look_y", "invert_look_x", "invert_look_y", "look_deadzone", "throttle",
                "throttle_axis", "throttle_invert", "throttle_step_ms", "trigger_threshold"};
            for (size_t j = 0; dev && j < sizeof axis_keys / sizeof axis_keys[0] && !known; j++)
                known = !strcasecmp(k, axis_keys[j]);
            if (!known) fprintf(stderr, "settings: [%s] unknown action '%s'\n", k_section[dev], k);
        }
    }
    /* the same input bound twice: say so (the rebound action wins, see lookup) */
    for (int dev = 0; dev < 3; dev++)
        for (int a = 0; a < NACT; a++)
            for (int i = 0; i < g_bind[dev][a].n; i++)
                for (int b = a + 1; b < NACT; b++)
                    for (int j = 0; j < g_bind[dev][b].n; j++)
                        if (g_bind[dev][a].v[i] == g_bind[dev][b].v[j])
                            fprintf(stderr, "settings: [%s] %s and %s share an input\n", k_section[dev], k_actions[a].name,
                                    k_actions[b].name);
    memset(&g_pad_axes, 0, sizeof g_pad_axes);
    memset(&g_joy_axes, 0, sizeof g_joy_axes);
    read_axes(&g_pad_axes, "gamepad", true);
    read_axes(&g_joy_axes, "joystick", false);
}

static bool g_ready;
static void ensure(void)
{
    if (!g_ready) controls_init(), g_ready = true;
}

/* the action bound to input v (rebound actions take precedence over defaults naming the same
 * input), -1 if none */
static int lookup(int dev, int v)
{
    for (int pass = 0; pass < 2; pass++)
        for (int a = 0; a < NACT; a++) {
            if (g_custom[dev][a] != (pass == 0)) continue;
            for (int i = 0; i < g_bind[dev][a].n; i++)
                if (g_bind[dev][a].v[i] == v) return a;
        }
    return -1;
}

static bool is_code_of(int a, int c)
{
    const action_def *d = &k_actions[a];
    return c && (d->code == c || d->alt[0] == c || d->alt[1] == c || d->alt[2] == c);
}

int controls_key(int id, int mods, int fallback)
{
    ensure();
    int a = lookup(0, id | mods << 16);
    /* a default binding sends what the plain keyboard sends ('=' stays '=', not '+'), so the
     * defaults are exactly the keyboard as it was */
    if (a >= 0) return !g_custom[0][a] && is_code_of(a, fallback) ? fallback : k_actions[a].code;
    /* a key no binding names: as the plain keyboard has it, unless that is a rebound action */
    for (a = 0; a < NACT; a++)
        if (is_code_of(a, fallback)) return g_custom[0][a] ? 0 : fallback;
    return fallback;
}

int controls_pad_button(int button)
{
    ensure();
    int a = lookup(1, button);
    return a < 0 ? 0 : k_actions[a].code;
}

int controls_joy_button(int button)
{
    ensure();
    int a = lookup(2, button);
    return a < 0 ? 0 : k_actions[a].code;
}

const controls_axes *controls_pad_axes(void) { return ensure(), &g_pad_axes; }
const controls_axes *controls_joy_axes(void) { return ensure(), &g_joy_axes; }

static int action_index(const char *name)
{
    for (int a = 0; a < NACT; a++)
        if (!strcmp(k_actions[a].name, name)) return a;
    return -1;
}

int controls_count(void) { return NACT; }
const char *controls_name(int i) { return i >= 0 && i < NACT ? k_actions[i].name : NULL; }
const char *controls_what(int i) { return i >= 0 && i < NACT ? k_actions[i].what : NULL; }

bool controls_is_default(const char *action, int device)
{
    ensure();
    int a = action_index(action);
    return a < 0 || !g_custom[device][a];
}

const char *controls_describe(const char *action, int device, bool all, char *buf, size_t n)
{
    ensure();
    buf[0] = 0;
    int a = action_index(action);
    if (a < 0) return buf;
    const blist *l = &g_bind[device][a];
    size_t len = 0;
    for (int i = 0; i < l->n && (all || i == 0); i++) {
        char one[32];
        if (device == 0) show_key(l->v[i] & 0xffff, l->v[i] >> 16, one, sizeof one);
        else if (device == 2) snprintf(one, sizeof one, "J%d", l->v[i]);
        else {
            snprintf(one, sizeof one, "?");
            for (size_t j = 0; j < sizeof k_buttons / sizeof k_buttons[0]; j++)
                if (k_buttons[j].b == l->v[i]) snprintf(one, sizeof one, "%s", k_buttons[j].show);
        }
        len += (size_t)snprintf(buf + len, len < n ? n - len : 0, "%s%s", i ? " " : "", one);
    }
    return buf;
}

/* ---- the default file ---------------------------------------------------------------- */

void controls_write_defaults(FILE *f)
{
    fprintf(f,
            "[keyboard]\n"
            "; In-flight keys: action = key, key, ... (an empty value unbinds the action). The menus,\n"
            "; the front end, pause and prompts keep their own keys. Key names: a single character\n"
            "; (letters a-z, digits, ` ' / and so on: the unshifted key), Space Enter Esc Backspace Tab\n"
            "; Comma Period Slash Minus Equals Backquote Apostrophe Semicolon, F1..F12, Up Down Left\n"
            "; Right Home End PgUp PgDn Ins Del Kp5 KpMinus KpPlus (Kp1..Kp9, Kp0, KpPeriod are the\n"
            "; same keys as the cursor block, as on the PC), with Shift+ and/or Ctrl+ in front (Ctrl+Up). A key that no binding\n"
            "; names keeps its plain meaning unless that action has been rebound.\n");
    for (int a = 0; a < NACT; a++) fprintf(f, "%-20s = %-30s ; %s\n", k_actions[a].name, k_actions[a].keys, k_actions[a].what);
    fprintf(f,
            "\n[gamepad]\n"
            "; In-flight buttons (the menus always use d-pad/stick = arrows, A/Start = Enter, B/Back = Esc,\n"
            "; LB/RB = PgUp/PgDn, Y/X = y/n). Buttons (Xbox names, by position): a b x y lb rb back start\n"
            "; guide ls rs (stick clicks) dpup dpdown dpleft dpright misc1 paddle1..4 touchpad, and lt rt\n"
            "; (a trigger pressed past half way). Actions not listed here have no button.\n");
    for (int a = 0; a < NACT; a++)
        if (*k_actions[a].pad) fprintf(f, "%-20s = %s\n", k_actions[a].name, k_actions[a].pad);
    fprintf(f,
            "; Axes: leftx lefty rightx righty lt rt, triggers (RT minus LT), none.\n"
            "stick_x = leftx\n"
            "stick_y = lefty\n"
            "invert_x = false\n"
            "invert_y = false              ; false: pull back (stick down) = nose up\n"
            "deadzone = 6000               ; radial dead zone, of 32767\n"
            "curve = 1.0                   ; response exponent: 1 linear, 2 = finer near the centre\n"
            "sensitivity = 1.0             ; output scale (above 1 reaches full stick before full travel)\n"
            "look_x = rightx               ; view panning (none: off)\n"
            "look_y = righty\n"
            "invert_look_x = false\n"
            "invert_look_y = false\n"
            "look_deadzone = 8000\n"
            "; throttle: step = held triggers step it like the 6 and ` keys (RT up, LT down);\n"
            ";   absolute = throttle_axis sets it (0..100 %% in the 5 %% steps the keys make), applied when\n"
            ";   the axis moves, so the keys still work; off = no throttle on the pad.\n"
            ";   throttle_axis for absolute: rt (released 0 %%), lt, triggers (RT-LT: both released = 50 %%),\n"
            ";   or a stick axis (pushed forward = 100 %%); throttle_invert flips it.\n"
            "throttle = step\n"
            "throttle_axis = triggers\n"
            "throttle_invert = false\n"
            "throttle_step_ms = 100        ; step mode: one 5 %% step per this many ms\n"
            "trigger_threshold = 8000      ; step mode: trigger travel (of 32767) that counts as held\n");
    fprintf(f,
            "\n[joystick]\n"
            "; A plain joystick / flight stick (used when no gamepad is connected). Buttons joy0, joy1, ...\n");
    for (int a = 0; a < NACT; a++)
        if (*k_actions[a].joy) fprintf(f, "%-20s = %s\n", k_actions[a].name, k_actions[a].joy);
    fprintf(f,
            "stick_x = 0                   ; axis numbers\n"
            "stick_y = 1\n"
            "invert_x = false\n"
            "invert_y = false\n"
            "deadzone = 1500\n"
            "curve = 1.0\n"
            "sensitivity = 1.0\n"
            "; throttle lever: step = the throttle steps 5 %% at a time towards the lever; absolute = the\n"
            "; lever sets it at once (in the keys' 5 %% steps, when the lever moves); off = no lever.\n"
            "; throttle_axis: auto (axis 2, or 3 with 4+ axes, i.e. after a twist rudder) or a number;\n"
            "; lever forward = 100 %% unless throttle_invert.\n"
            "throttle = step\n"
            "throttle_axis = auto\n"
            "throttle_invert = false\n"
            "throttle_step_ms = 100\n"
            "; The original has no rudder: there is no rudder/yaw axis to bind.\n");
}
