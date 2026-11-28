# Sturmovik: a modern reimplementation of *Su-25 Stormovik* (EA, 1990)

This is a work-in-progress Linux reimplementation of the 1990 DOS flat-shaded flight simulator, guided by reverse engineering of the original program.
The engine is new code. **It needs your original game files**: put the original `SU25.*` files in `su25/`. They are EA copyright, so none of them are committed here.

## Layout
| path | what |
|---|---|
| `tools/ealib.py` | EALIB archive reader + LZSS decoder (`extract build/assets su25/SU25.[0-6]`) |
| `tools/unexepack.py` | Microsoft EXEPACK unpacker for `SU25.EXE` |
| `tools/pxpk.py` | PXPK picture → PNG |
| `tools/pnt.py` | PNT 3D model → OBJ / preview render |
| `tools/dosbox-headless.sh` | runs the original headless and silent (private Xvfb, no audio) for reference captures |
| `tools/frontend_regress.sh` | replays scripted front-end runs and compares each frame with DOSBox captures |
| `tools/ghidra/` | Ghidra headless scripts (`SetDS.py`, `ExportDecomp.py`) |
| `tools/spectrogram.py` | waveform/spectrogram PNG of rendered WAVs |
| `tests/sound/` | unicorn reference trace of the original sound drivers, write-stream comparison |
| `third_party/nuked-opl3/` | Nuked OPL3 by Nuke.YKT, **LGPL-2.1+** (YM3812/OPL2 emulation for the AdLib music) |
| `docs/` | plan, format specs, RE notes |
| `build/` | generated: extracted assets, PNGs, models, Ghidra project, decomp dump, screenshots (git-ignored) |

## Quick start
```sh
python3 tools/ealib.py extract build/assets su25/SU25.[0-6]
python3 tools/unexepack.py su25/SU25.EXE build/re/SU25_UNP.EXE
GH=~/ghidra/ghidra_11.0.3_PUBLIC/support/analyzeHeadless
$GH build/re/ghidra su25 -import build/re/SU25_UNP.EXE -overwrite \
    -scriptPath tools/ghidra -preScript SetDS.py 41d7 -postScript ExportDecomp.py build/re/decomp
```

## Running the engine
```sh
cmake -S . -B build/cmake && cmake --build build/cmake
./build/cmake/sturmovik --screen frontend          # roster -> Pravda -> missions -> briefing -> map -> loadout
./build/cmake/sturmovik --screen roster --headless --keys Enter,"Ivan",Enter --shot out.ppm
```
`--screen` also takes `protect`, `pravda`, `missions`, `briefing`, `map`, `weapons` (with `--mission N --variant N`).
Sound: the original `ADLDRIVE.DRV` / `IBMDRIVE.DRV` code from your archives runs on a small 8086 interpreter (`src/x86.c`) driving an emulated OPL2 or the PC speaker:
```sh
./build/cmake/sturmovik --play-song --wav song.wav            # ADLRUSSI.SNG (title music)
./build/cmake/sturmovik --sfx 9 --device pc --wav boom.wav    # sfx id 9 on the PC speaker
```
Without `--wav` they play through the default audio device. The vendored Nuked OPL3 is LGPL-2.1-or-later (see `third_party/nuked-opl3/LICENSE`); everything else is project code.

Pilots are saved to `$XDG_CONFIG_HOME/sturmovik/su25.cfg` (`--cfg FILE` to override); the files in `su25/` are never written.

## Controls
Run `./build/cmake/sturmovik --data su25` and the game starts at the pilot roster. Menus show their keys on screen; in flight, **F12** shows this table over the paused game.

**Flying (keyboard, as the original)**
| Key | Action |
|---|---|
| Arrows | nudge the stick (Down = nose up, Up = nose down, Left/Right = roll); it stays where you leave it |
| Keypad 5 | centre the stick |
| 1 2 3 4 5 | throttle 0 / 15 / 30 / 45 / 100 % |
| 6 / `` ` `` | throttle +5 % / −5 % |
| g / b / v | gear / wheel brakes / airbrake |
| Space, q / w | fire, previous / next weapon |
| Enter or a, s | next / previous target |
| d / f, e / r | flare / chaff, jammers |
| z / Z | next / previous waypoint |
| t | time ×2 |
| F1 F2 F3 | cockpit, reverse, campaign map |
| F4 / sF4, F5 / sF5, F6 / sF6 | side views, chase / front, track / orbit |
| F7 F8 F9 F10 | player→target, target→player, overhead, target cockpit |
| + / −, shift-arrows | zoom, look around |
| Backspace, h | panel on/off, HUD colour |
| , / . | terrain detail |
| Esc, Ctrl-P, Ctrl-Q, shift-C, Ctrl-C | menu bar, pause, end mission, eject, quit |

Take-off: `5` for full power, wait for speed, tap Down twice to rotate, `g` to raise the gear once climbing.

**Gamepad** (any SDL-supported pad; plug it in at any time)
| | Menus | Flight |
|---|---|---|
| Left stick | arrows | the stick (analogue) |
| Right stick | | look around (stick click: recentre view) |
| Triggers | | throttle down (LT) / up (RT) |
| A | Enter | fire |
| B | Esc | next target |
| X / Y | n / y (prompts) | gear / wheel brakes |
| LB / RB | PgUp / PgDn | previous / next weapon |
| D-pad | arrows | up: cockpit, down: chase, left: airbrake, right: next waypoint |
| Back / Start | Esc / Enter | menu bar / pause |
| Left stick click | | flare |

A flight stick works too: axes 0/1 are the stick, a throttle lever (axis 2, or 3 with a twist rudder) sets the throttle, and the buttons are fire, next target, gear, brakes, weapon −/+, airbrake, waypoint. With several controllers connected, pick one with `SU25_PAD=<part of its name>`.
