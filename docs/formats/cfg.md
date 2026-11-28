# su25.cfg: options and pilot roster

The original keeps its options and the four pilots of the roster in one 0xeb-byte file
(`config_load` 3857:01bf, `config_save` 3857:056e; docs/re/subsystems.md sec. 8). The port reads and
writes the same bytes (`src/career.c`), so a file moves freely between the original and the port.
All multi-byte values are little-endian.

`sturmovik --export-save FILE` writes it as text and `sturmovik --import-save FILE` turns such a
text back into the binary file (`src/savetext.c`); `[save] text_copy = true` in settings.ini also
writes `su25.cfg.txt` next to it whenever the game saves. The binary file stays the real one: the
game never reads the text. Both work on `--cfg FILE` (default `$XDG_CONFIG_HOME/sturmovik/su25.cfg`;
export falls back to `<data>/su25.cfg` like the game does). The round trip is lossless: every byte
of the file has a field, including what the original leaves behind a shortened name
(`tests/save/run.sh`).

## Layout

| Offset | Size | Text key | Meaning |
|---|---|---|---|
| 0 | 1 | `[file] magic` | 0xbb; the game ignores a file without it |
| 1 | 1 | `[options] video` | DS:ba46: 0 CGA, 1 EGA, 4 MCGA/VGA, 5 Tandy |
| 2 | 1 | `control` | DS:d956: 1 joystick, 2 keyboard, 3 mouse, 4 hi-res mouse |
| 3 | 1 | `sound_flags` | DS:d973: the on/off switches of the in-flight SOUND menu (0xff = all on; `quiet` = 0) |
| 4 | 1 | `sound_device` | DS:d972: 1 PC speaker, 2 AdLib, 3 Tandy, 4 CMS (the original's own captures have 0xff) |
| 5 | 1 | `detail` | DS:e666: 0 low, 1 medium, 2 high |
| 6 | 1 | `cockpit_speed` | DS:e609 |
| 7 | 1 | `opt7` | DS:010e (1 in a fresh file) |
| 8 | 1 | `easy_landings` | DS:d958 (scores x 2/3) |
| 9 | 1 | `hud_outside_views` | DS:010f: HUD in the outside views (1 in a fresh file) |
| 10 | 1 | `flicker` | DS:0110 |
| 11 + 0x38·n | 0x38 | `[pilotN]`, N = n+1 | pilot record n = 0..3 (below) |

Pilot record (the current pilot lives in globals and is copied back by `pilot_store_current`):

| Offset | Size | Text key | Meaning |
|---|---|---|---|
| +00 | 1 | `active` | 1 = slot in use (death clears it) |
| +01 | 31 | `name`, `name_tail` | NUL-terminated name; the original `strcpy`s it, so the bytes after the NUL keep the end of an older name (`name_tail`, hex, only written when not all zero). A 31-character name has no NUL. |
| +20 | 1 | `pravda_ok` | DS:e3c4 |
| +21 | 4 | `total_score` | signed 32-bit, DS:e60f |
| +25 | 1 | `medals` | career medal bits DS:e615: 0x01 Superior Performance, 0x02 Soviet Hero's, 0x04 Aviation, 0x08 VVS Special Air Combat, 0x10 Supreme Soviet Medal of Honor |
| +26 | 1 | `win_streak` | successful missions in a row |
| +27 | 1 | `campaigns_won` | bits, one per campaign year |
| +28 | 1 | `year` | campaign 0..2 = 1991..1993 (DS:e668; the game reads > 2 as 0) |
| +29 | 1 | `rank` | 0..6 Jr. Lieutenant .. Colonel (DS:e693; > 6 read as 0); difficulty tier = {0,0,1,1,2,3,4}[rank] |
| +2a | 2 | `promo_points` | unsigned 16-bit; promotion offered above {1000,2000,2000,2000,2000,2000,1}[rank] |
| +2c | 1 | `loadout_custom` | 1 = the hardpoints were set on the loadout screen; 0 = the rank's default loadout |
| +2d | 11 | `hardpoints` | weapon index per hardpoint (station 0 is the cannon; weapon 12 is a drop tank) |

## Text form

ini-like, `key = value`, comments after `;`. Numbers are decimal or `0x..` hex. Strings are in
double quotes with `\"`, `\\` and `\xNN` escapes. A missing key imports as 0 (magic as 0xbb), so a
hand-written file only needs what it sets. Values out of range or malformed make `--import-save`
fail without writing anything.

```ini
[file]
magic = 0xbb

[options]
video              = 4     ; 0 CGA, 1 EGA, 4 MCGA/VGA, 5 Tandy
control            = 2     ; 1 joystick, 2 keyboard, 3 mouse, 4 hi-res mouse
...

[pilot1]
active         = 1     ; 1 = slot in use
name           = "Ivan"
pravda_ok      = 0
total_score    = 0
medals         = 0x00  ; bits: ...
win_streak     = 0
campaigns_won  = 0x00  ; bits, one per campaign year
year           = 0     ; campaign 0..2 = 1991..1993
rank           = 0     ; 0 Jr. Lieutenant .. 6 Colonel
promo_points   = 0
loadout_custom = 0
hardpoints     = 0 7 10 4 4 4 4 3 3 0 1
```
