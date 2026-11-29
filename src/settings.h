/* Settings file (port addition, not in the original): a small ini reader/writer and the game's
 * settings.ini (plat_config_dir()/settings.ini, or --settings FILE).
 *
 * Format: "[section]" lines, "key = value" lines, comments are lines starting with ';' or '#'.
 * Section and key names are case-insensitive; values are trimmed. A missing file or key means
 * the built-in default, so callers always pass one.
 *
 * Sections: [keyboard] [gamepad] [joystick] (controls.c), [save] (savetext.c),
 * [video] (reserved for the renderer), [sound] (hwsound_win32.c). Headless runs read no file unless --settings is given. */
#ifndef SU_SETTINGS_H
#define SU_SETTINGS_H
#include <stdbool.h>
#include <stdio.h>

/* ---- generic ini ---------------------------------------------------------------------- */
typedef struct ini ini;

ini *ini_new(void);
ini *ini_parse(const char *text);   /* never NULL */
ini *ini_load(const char *path);    /* NULL if the file cannot be read */
void ini_free(ini *f);
bool ini_save(const ini *f, const char *path); /* plain "key = value" lines, no comments */
const char *ini_get(const ini *f, const char *section, const char *key); /* NULL if absent */
void ini_set(ini *f, const char *section, const char *key, const char *value);
/* typed getters; def when absent or unparsable. ints accept 0x.. hex; bools true/false,
 * yes/no, on/off, 1/0 */
int ini_get_int(const ini *f, const char *section, const char *key, int def);
double ini_get_float(const ini *f, const char *section, const char *key, double def);
bool ini_get_bool(const ini *f, const char *section, const char *key, bool def);
const char *ini_get_str(const ini *f, const char *section, const char *key, const char *def);
/* keys of a section in file order: returns the i-th key name or NULL past the end */
const char *ini_key_at(const ini *f, const char *section, int i);

/* ---- the game's settings ---------------------------------------------------------------- */
/* path: --settings FILE or NULL. With a path the file is read (and created with the commented
 * defaults if it does not exist). Without one the default path is used only when use_default
 * (interactive runs); otherwise no file is read and every getter returns its default. */
void settings_init(const char *path, bool use_default);
void settings_init_text(const char *text); /* tests: settings from a string */
const char *settings_path(void);           /* "" when no file is in use */
const ini *settings(void);                 /* never NULL */
int settings_int(const char *section, const char *key, int def);
double settings_float(const char *section, const char *key, double def);
bool settings_bool(const char *section, const char *key, bool def);
const char *settings_str(const char *section, const char *key, const char *def);
/* the commented default file */
void settings_write_defaults(FILE *f);
/* plat_config_dir()/NAME into buf ($XDG_CONFIG_HOME/sturmovik, ~/.config/sturmovik, %APPDATA%\sturmovik) */
void settings_config_path(char *buf, size_t n, const char *name);
void settings_mkdirs(const char *path); /* create the parent directories of path */

#endif
