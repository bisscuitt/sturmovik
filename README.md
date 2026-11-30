# Sturmovik: a modern reimplementation of *Su-25 Stormovik* (EA, 1990)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

This is a work-in-progress reimplementation of the 1990 DOS flat-shaded flight simulator for Linux and Windows, guided by reverse engineering of the original program. It was built almost entirely by an AI and has not yet been thoroughly play-tested by humans; see "How this was made".
The engine is new code. **It needs your original game files**: put the original `SU25.*` files in `su25/`. They are EA copyright, so none of them are committed here.

## How this was made: an AI-driven project
Almost all of this project was done by an AI: Anthropic's Claude (Claude Code, Claude Opus models), working as a set of coding agents. That covers the reverse engineering of the original program (unpacking, disassembly, Ghidra analysis, file formats), the C code, the test harnesses (DOSBox captures and the unicorn emulator comparisons), the docs and this README. Nearly every commit carries a `Co-Authored-By: Claude` line.

The repository owner (paran01d) directed it: picked the goals and priorities, played the builds, reported bugs (with screenshots and descriptions of what the original does), reviewed the results and made the calls on scope, licence and releases. Credit for the engineering belongs mostly to the AI; credit for the original game belongs to its authors at Electronic Arts.

**Not yet thoroughly play-tested by humans.** Most of the checking so far is automated: scripted headless flights, pixel comparisons with DOSBox captures of the original, and the original's own code run under an emulator side by side with the port. Real play so far has been brief, by one person. Expect bugs in things the tests don't cover: whole campaigns, rarer missions and events, controls on other gamepads and joysticks, other Linux setups, Windows (not yet tested on real hardware: only under Wine and in Windows 10, 98 SE and XP virtual machines), and the modern display options. The Linux build has been played on a Steam Deck (SteamOS) and runs well there; see "Steam Deck".

If you find something wrong, an issue with details (and ideally a DOSBox comparison) is the most useful thing you can send.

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
| `tests/run_all.sh` | builds and runs every test suite (see "Running the tests") |
| `tools/setup-test-env.sh` | creates `.venv` with the test requirements (unicorn, pillow) |
| `cmake/mingw-w64-x86_64.cmake` | CMake toolchain file for the Windows cross build (see "Building for Windows") |
| `tools/wine-env.sh`, `tools/wine-sturmovik.sh`, `tools/wine-tests.sh` | private headless, silent Wine for testing the Windows build |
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
./build/cmake/sturmovik --screen frontend          # title -> roster -> Pravda -> missions -> briefing -> map -> loadout
./build/cmake/sturmovik --no-intro                 # straight to the roster (any key also skips the title)
./build/cmake/sturmovik --protect                  # ask the manual's copy-protection word after the title
./build/cmake/sturmovik --screen roster --headless --keys Enter,"Ivan",Enter --shot out.ppm
```
The title sequence (with its music) is shown when playing; headless/scripted runs skip it unless `--intro`. The copy-protection quiz is off unless `--protect` (three wrong answers quit, as in the original).
`--screen` also takes `title` (headless: `--title-at TICKS --shot OUT`), `protect`, `pravda`, `missions`, `briefing`, `map`, `weapons` (with `--mission N --variant N`).
Sound: the original `ADLDRIVE.DRV` / `IBMDRIVE.DRV` code from your archives runs on a small 8086 interpreter (`src/x86.c`) driving an emulated OPL2 or the PC speaker:
```sh
./build/cmake/sturmovik --play-song --wav song.wav            # ADLRUSSI.SNG (title music)
./build/cmake/sturmovik --sfx 9 --device pc --wav boom.wav    # sfx id 9 on the PC speaker
```
Without `--wav` they play through the default audio device. The vendored Nuked OPL3 is LGPL-2.1-or-later (see `third_party/nuked-opl3/LICENSE`); everything else is project code.

Pilots are saved to `$XDG_CONFIG_HOME/sturmovik/su25.cfg` (default `~/.config/sturmovik/su25.cfg`; on Windows `%APPDATA%\sturmovik\su25.cfg`; `--cfg FILE` to override); the files in `su25/` are never written.
The file is the original's binary format (the original game loads it too); for a readable copy:
```sh
./build/cmake/sturmovik --export-save roster.txt      # su25.cfg (or --cfg FILE) as text, - = stdout
./build/cmake/sturmovik --import-save roster.txt      # and back, byte for byte
```
The fields are described in the text itself and in `docs/formats/cfg.md`; `[save] text_copy = true` in the settings also writes `su25.cfg.txt` next to the roster whenever the game saves.

## Settings
Options the original does not have live in `$XDG_CONFIG_HOME/sturmovik/settings.ini` (Windows: `%APPDATA%\sturmovik\settings.ini`; `--settings FILE` to use another). The first windowed run writes it with every option at its default, commented; delete a line (or the file) to get the default back. Headless and scripted runs read no settings file unless `--settings` is given, so tests do not depend on yours.

| Section | What |
|---|---|
| `[keyboard]` | in-flight key for every action (below) |
| `[gamepad]` | in-flight buttons, stick/look axes, inversion, dead zones, response curve, throttle mode |
| `[joystick]` | the same for a plain joystick / flight stick (buttons `joy0`, `joy1`, ...; axes by number) |
| `[save]` | `text_copy`: also write `su25.cfg.txt` |
| `[video]` | display options (renderer) |
| `[sound]` | `hardware = auto\|on\|off`: real OPL / PC speaker, classic Windows build only (below) |

```ini
[keyboard]
fire = Space, Ctrl+x          ; several keys: comma-separated; empty = unbound
gear = g, Shift+g
throttle_up = 6, Shift+Up
look_up = Ctrl+Up

[gamepad]
fire = rt                     ; a trigger pressed past half way counts as a button
chaff = lt
throttle = absolute           ; step (default: held triggers step it) | absolute | off
throttle_axis = righty        ; rt, lt, triggers (RT-LT), leftx, lefty, rightx, righty
look_x = none                 ; the right stick is the throttle now
look_y = none
curve = 1.5                   ; finer control near the centre
invert_y = false
```
Key names: a single character (the unshifted key: `a`, `5`, `` ` ``, `'`...), `Space Enter Esc Backspace Tab Comma Period Slash Minus Equals`, `F1`..`F12`, `Up Down Left Right Home End PgUp PgDn Ins Del Kp5 KpMinus KpPlus` (the keypad digits are the same PC keys as the cursor block: `Kp8` = `Up`), with `Shift+` / `Ctrl+` in front. A key that no binding names keeps its plain meaning unless that action was rebound (rebinding `fire` to `x` frees Space). Bindings only apply in flight: the front end, the menu bar, pause and prompts keep their keys and pad layout. Action names: `stick_forward stick_back stick_left stick_right stick_forward_left stick_forward_right stick_back_left stick_back_right stick_centre look_up look_down look_left look_right look_centre throttle_0 throttle_15 throttle_30 throttle_45 throttle_100 throttle_up throttle_down gear brakes airbrake fire weapon_prev weapon_next target_next target_prev flare chaff jammer_e jammer_r waypoint_next waypoint_prev time_x2 view_cockpit view_reverse map view_side view_side2 view_chase view_front view_track view_orbit view_to_target view_from_target view_overhead view_overhead_lower view_target zoom_in zoom_out panel hud_colour_next hud_colour_prev rwr_range_up rwr_range_down menu pause end_mission eject rearm quit help` (the defaults file lists each with its key). **F12** in flight shows the current bindings.

**Absolute throttle.** With `throttle = absolute` the axis sets the throttle directly: when it moves to another 5 % mark the game sends the `6` / `` ` `` presses that take the throttle there, so the flight model sees exactly what the keys would do (same steps, same limits; replays stay deterministic) and the keys still work while the axis rests. A flight stick's lever (`[joystick] throttle_axis = auto`: axis 2, or 3 with a twist rudder) follows the lever in timed 5 % steps by default (`throttle = step`), or jumps with `absolute`. The original has no rudder, flaps or yaw control, so there is no rudder axis.

## Steam Deck
The Linux build runs natively on the Steam Deck (SteamOS has a newer glibc than the 2.35 it needs; don't use Proton for it).
1. In Desktop Mode, unpack `sturmovik-<ver>-linux-x86_64.tar.gz` (for example into `~/Games/sturmovik`) and copy your `SU25.EXE` and `SU25.0`-`SU25.6` into its `su25/` folder. Or keep the AppImage, with an `su25` folder next to it.
2. In Steam: *Add a Game* → *Add a Non-Steam Game*, and pick `sturmovik` (or the AppImage). Optional launch options: `--modern --aspect 16:10` for the sharper, wider picture on the Deck's 1280×800 screen.
3. Play from Gaming Mode. It starts full screen there by itself (Steam sets `SteamGamepadUI=1`; `fullscreen = 0` in `modern.cfg` keeps a window). Alt+Enter switches too.

Controls: the Deck's controls are an ordinary gamepad to the game. The left stick flies, the triggers work the throttle, A fires, and the rest are in `[gamepad]` in `~/.config/sturmovik/settings.ini` (F12 in flight lists them). **Back** opens the in-flight menu bar, where the D-pad and A reach every view, sound and detail option, *End Mission* and *Exit to DOS* (Y answers its question yes, X no); **Start** pauses. In the front end the D-pad, A and B move, choose and go back. Naming a new pilot needs text: Steam + X brings up the on-screen keyboard. Map the back buttons (L4/R4/L5/R5) to keys in Steam's controller settings for anything else you want on a button, such as the F1-F10 views. RecompLauncher also runs on the Deck: see the next section.

## RecompLauncher
The Linux and Windows x64 release packages carry a [`recomplauncher.json`](recomplauncher.json), so [RecompLauncher](https://recomplauncher.com) can install and update the game, ask for the folder of your original installation (the one with `SU25.EXE` and `SU25.0`-`SU25.6`) and start it with `--data`. It also shows the display options on the game's page: Original or Modern, sharpness, picture shape, view distance, smooth frames and full screen. When the launcher starts the game, it passes `RECOMPLAUNCHER_DATA`; the folder it names replaces the config folder above, so `su25.cfg`, `settings.ini` and `modern.cfg` all go there. `RECOMPLAUNCHER_MODE=bigpicture` (the launcher's controller mode) starts full screen. Without those variables nothing changes.

## Steam Deck
The Linux package runs on the Steam Deck (SteamOS 3; SDL3 is built in, so nothing else needs installing). Either install it through [RecompLauncher](#recomplauncher), or add it to Steam by hand:
1. In Desktop Mode, unpack `sturmovik-<ver>-linux-x86_64.tar.gz` somewhere permanent, e.g. `~/Games/sturmovik`, and copy your `SU25.EXE` and `SU25.0`-`SU25.6` into its `su25/` folder.
2. In Steam: **Games → Add a Non-Steam Game to My Library → Browse**, set the file type to "All Files" and pick `sturmovik`.
3. In the new entry's **Properties → Shortcut**, set the launch options to `--fullscreen` (add `--modern` for a sharper picture that fills the Deck's 16:10 screen).
4. Back in Gaming Mode it is under **Non-Steam** in the library.

Steam Input hands the Deck's controls to the game as a gamepad, so the gamepad layout under "Controls" applies: left stick flies, triggers set the throttle, A fires, B picks targets, X/Y gear and brakes, the bumpers change weapon. Actions with no default button (chaff, jammers, throttle presets, most views, time ×2, the campaign map) can go on the back grips (L4/L5/R4/R5) or the trackpads: map them to the game's keys in the controller settings, or rebind the game's `[gamepad]` / `[keyboard]` actions in `~/.config/sturmovik/settings.ini`. Saves are in `~/.config/sturmovik/` as on any Linux system. Artwork for the library entry can be set in Desktop Mode: right-click it, **Manage → Set custom artwork**.

## Running the tests
```sh
tools/setup-test-env.sh        # once: .venv with unicorn + pillow (tests/requirements.txt); optional
tests/run_all.sh               # cmake build, then every suite, PASS/FAIL table, non-zero exit on failure
tests/run_all.sh --quick       # skip the slow suites (cockpit, ~100 s)
tests/run_all.sh --only fm,ai  # chosen suites (--list shows them)
```
The suites compare the port with DOSBox captures of the original (`build/shots`, `build/dosbox-*`) and with the original code run under unicorn, so they need your game data in `su25/`, `build/assets` (`ealib.py extract`) and `build/re/SU25_UNP.EXE` (`unexepack.py`); the emulator suites (fm, collide, sound, weapons, ai) are skipped without unicorn. All Python-using scripts honour `PY` (alias `PYTHON`), defaulting to `.venv/bin/python` if it exists, else `python3`. Per-suite logs go to `build/test-logs/`. For CI, configure with `cmake -DSTURMOVIK_WERROR=ON` to make compiler warnings errors.

## Building for Windows
The Windows build (Windows 10/11 x64) is cross-compiled on Linux with a MinGW-w64 toolchain; the release workflow uses [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) 20261104 (UCRT) and SDL3 `release-3.4.20` built statically, so `sturmovik.exe` needs no DLLs besides Windows' own:
```sh
TC=$PWD/build/toolchain/llvm-mingw-20261104-ucrt-ubuntu-22.04-x86_64   # unpacked llvm-mingw-20261104-ucrt-ubuntu-22.04-x86_64.tar.xz
git clone --depth 1 --branch release-3.4.20 https://github.com/libsdl-org/SDL build/sdl-src
cmake -S build/sdl-src -B build/sdl-build-win64 -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/mingw-w64-x86_64.cmake -DMINGW_ROOT=$TC \
      -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DCMAKE_INSTALL_PREFIX=$PWD/build/sdl3-win64
cmake --build build/sdl-build-win64 && cmake --install build/sdl-build-win64
cmake -S . -B build/win64 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DMINGW_ROOT=$TC -DCMAKE_BUILD_TYPE=Release \
      -DSTURMOVIK_STATIC_SDL=ON -DSTURMOVIK_WERROR=ON -DCMAKE_PREFIX_PATH=$PWD/build/sdl3-win64
cmake --build build/win64                                               # -> build/win64/sturmovik.exe
```
A GCC mingw-w64 works too (`-DMINGW_CC=gcc`, compilers on `PATH` without `MINGW_ROOT`). The program is a GUI program (no console window); started from a command prompt it writes its messages there (`-DSTURMOVIK_WIN_CONSOLE=ON` builds a console program instead). It finds `su25\` next to the `.exe`; settings and saves go to `%APPDATA%\sturmovik\`.

Testing under Wine, headless and silent (a private prefix in `build/wine`, a private Xvfb on `:91`, Wine's audio driver off, `SDL_AUDIO_DRIVER=dummy`, no Mono/Gecko dialogs):
```sh
tools/wine-tests.sh                        # the suites against build/win64/sturmovik.exe, plus the pad test as a .exe
BIN=tools/wine-sturmovik.sh tests/run_all.sh --no-build --only frontend,save   # chosen suites
. tools/wine-env.sh; wine build/win64/sturmovik.exe --help; tools/wine-env.sh stop
```

## Classic Windows build (Windows 98 SE / XP)
A second Windows build for old PCs: 32-bit x86, Windows 98 SE, ME, 2000, XP and later, no SDL (SDL3 needs Windows 7, the UCRT is absent on 98). `-DSTURMOVIK_BACKEND=win32` replaces `src/platform_sdl.c` with `src/platform_win32.c`, plain Win32 with only the DLLs Windows 98 SE ships (KERNEL32 USER32 GDI32 WINMM MSVCRT; `ddraw.dll`, `dsound.dll`, `shell32.dll` are loaded at run time):
- **Video:** a window with the 8-bit picture blitted by GDI (`StretchDIBits`), 4:3 letterboxed (320x200 shown as 320x240); **Alt+Enter** switches to fullscreen with DirectDraw (640x480, 256 colours, the game palette; DirectX 1 interfaces), or a window covering the screen when DirectDraw is missing. `--modern` works through the same blit (needs a fast PC).
- **Input:** the keyboard from window messages, reporting exactly the codes of the SDL backend (`src/keymap.h` is shared by both, `src/sdl_keys.h` has SDL's key codes); a joystick through winmm `joyGetPosEx` as a plain joystick (`[joystick]` bindings; axes X, Y, R, Z, U, V so the automatic throttle lands on Z). No gamepad mappings.
- **Audio:** DirectSound (a looping buffer topped up by a thread), else `waveOut` (20 ms buffers refilled by a thread).
- **Real AdLib:** on Windows 98 / ME an OPL2/OPL3 at port 0x388 (AdLib, Sound Blaster FM) is found with the AdLib timer test and plays the original driver's own register writes (`sound_set_port_hook`), with the classic 6 / 35 status-read delays after address / data writes; without one the chip is emulated. Windows 2000 / XP do not let programs touch ports: there the chip is emulated, unless `[sound] hardware = on` and `inpout32.dll` (third-party port driver, not shipped) is next to the exe. `hardware = on` also drives the real PC speaker (ports 0x42/0x43/0x61) for the "PC speaker" choice; `off` always emulates. The choice is logged.
- **Files:** settings and saves in `%APPDATA%\sturmovik` (XP), the shell's Application Data folder on 98 (`C:\WINDOWS\Application Data\sturmovik`), else `config\` next to the exe; with no console, messages go to `sturmovik.log` next to the exe.

Build it with Debian/Ubuntu's i686 GCC mingw-w64, whose runtime is built for i686 with the x87 and links `msvcrt.dll` (llvm-mingw's msvcrt variant works as a compiler, but its prebuilt runtime libraries contain SSE2 code). The target is a Pentium II without SSE, PE subsystem/OS version 4.0:
```sh
sudo apt install gcc-mingw-w64-i686-win32      # or, without root: tools/get-classic-toolchain.sh (-> build/toolchain/mingw-w64-i686-gcc)
cmake -S . -B build/win98 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-i686-classic.cmake \
      -DSTURMOVIK_BACKEND=win32 [-DMINGW_ROOT=$PWD/build/toolchain/mingw-w64-i686-gcc/usr]
cmake --build build/win98                                              # -> build/win98/sturmovik.exe
tools/check-imports.sh build/win98/sturmovik.exe win98se --no-sse     # against build/vm/exports/win98se/*.txt
tools/check-imports.sh build/win98/sturmovik.exe xpsp3
tools/check-imports.sh build/win98/sturmovik.exe --allowlist packaging/windows-classic/imports-allowed.txt
WIN_EXE=$PWD/build/win98/sturmovik.exe tools/wine-tests.sh             # the suites under Wine (32-bit, WoW64)
```
`tools/check-imports.sh` compares every imported `dll!function` with the export lists of the real Windows 98 SE and XP SP3 DLLs (extracted from the install media into `build/vm/exports/<os>/<dll>.txt`, not in the repository), or with `packaging/windows-classic/imports-allowed.txt`, the set verified that way (what the release workflow checks); `--no-sse` also fails on SSE/MMX instructions. `src/crt_classic.c` supplies `strtoll`/`strtoull`, which mingw-w64 otherwise imports from msvcrt 7 (XP). Tested under Wine (all 17 suites pass pixel-exact against the classic exe) and in a Windows 98 SE VM under QEMU (window with the game palette on its 256-colour desktop, Alt+Enter, DirectDraw fullscreen, QEMU's emulated OPL2 found and driven) and a Windows XP SP3 VM (window, Alt+Enter, fullscreen, emulated AdLib through DirectSound); real hardware (real PCs, real sound cards and audio output, joysticks) is untested.

## Releases
Binary packages are built by GitHub Actions (`.github/workflows/release.yml`): pushing a tag `v*` builds a Linux x86_64 package (`sturmovik-<ver>-linux-x86_64.tar.gz`, SDL3 linked statically, glibc 2.35+) and the same folder as an AppImage (`sturmovik-<ver>-linux-x86_64.AppImage`, built by `tools/make-appimage.sh` with a pinned appimagetool and runtime; its `AppRun` looks for the game files in an `su25` folder next to the AppImage file), a Windows package (`sturmovik-<ver>-windows-x86_64.zip`, Windows 10/11 x64, cross-compiled as above and smoke-tested under Wine) and a classic Windows package (`sturmovik-<ver>-windows-classic-x86.zip`, Windows 98 SE / XP, 32-bit, import-checked against the allowlist and smoke-tested under 32-bit Wine), each with a `.sha256`, and attaches them to one GitHub release; "Run workflow" builds them as artifacts. Packages contain no game data: copy your `SU25.EXE` and `SU25.0`-`SU25.6` into the `su25/` folder next to the program (the game looks there when there is no `./su25` and no `--data`). Locally the Linux build is `cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DSTURMOVIK_STATIC_SDL=ON -DCMAKE_PREFIX_PATH=<static SDL3 install>`.

## Controls
Run `./build/cmake/sturmovik --data su25` and the game starts with the title sequence (any key: the pilot roster; Esc: quit prompt). The roster always comes first, even with a saved pilot (`--no-roster` skips it like the original does when a pilot is already active). Menus show their keys on screen; in flight, **F12** shows the current bindings over the paused game. These are the defaults; every in-flight key, button and axis can be changed in the settings file (see "Settings").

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
| + / −, ctrl-arrows | zoom, look around |
| Backspace, h / H | panel on/off, HUD colour next / previous |
| , / . | RWR scope range |
| Ctrl-R | rearm (the mission then scores nothing) |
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

**Modern display (optional).** By default the game looks exactly like the original: 320×200 at 4:3. These options change only what you see, never how the game plays: the flight model, AI, weapons and random numbers run exactly as without them.
| Option | What it does |
|---|---|
| `--res N` | draws the 3D world at N × 320×200 (1..8) with sub-pixel-precise projection; cockpit, HUD, menus and text stay original pixels, scaled up |
| `--aspect A` | `4:3` (original), `16:9`, `16:10`, `21:9`, any `W:H`, or `window` (follow the window's shape). Wider shows more to the sides (the vertical field of view is kept); the cockpit and HUD stay centred, the panel's sides get a plain fill. The front-end screens stay 4:3, letterboxed |
| `--view-dist M` | multiplies every object's draw and detail (LOD) distance by M (1..8); every object is checked every frame, so far objects do not pop in late |
| `--interp` / `--no-interp` | shows frames between simulation steps at the display's refresh rate (camera and objects interpolated; the simulation keeps the original's 256 Hz clock and ≥ 6-tick steps; adds one step, ~23 ms, of display delay) |
| `--modern` | preset: `--res 4 --aspect window --view-dist 2 --interp` |
| `--classic` | everything original, ignoring the settings file |
| `--window WxH`, `--fullscreen` | window size / fullscreen |

**F11** in flight switches between the modern and the original display; **Alt+Enter** (any screen) switches between a window and fullscreen. The same settings can be kept in `$XDG_CONFIG_HOME/sturmovik/modern.cfg` (default `~/.config/sturmovik/modern.cfg`; Windows `%APPDATA%\sturmovik\modern.cfg`), one `key = value` per line: `modern = 1` (the preset), `res`, `aspect`, `view_dist`, `interp`, `window` (e.g. `1600x900`), `fullscreen`; command-line options override it. The file is read only when playing, never by headless/scripted runs, which use only the options given on their command line. `--view` (the world viewer) takes the same options. Headless screenshots with modern options are the composited hi-res frame (e.g. 1278×600 for `--res 3 --aspect 16:9`).

A flight stick works too: axes 0/1 are the stick, a throttle lever (axis 2, or 3 with a twist rudder) sets the throttle, and the buttons are fire, next target, gear, brakes, weapon −/+, airbrake, waypoint (all of it, and the pad layout above, can be changed under `[gamepad]` / `[joystick]` in the settings). With several controllers connected, pick one with `SU25_PAD=<part of its name>`.

## Licence
Copyright (C) 2026 the sturmovik contributors. This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version (`LICENSE`). Bundled: Nuked-OPL3 (LGPL-2.1-or-later, `third_party/nuked-opl3/LICENSE`); release packages also include SDL3 (zlib licence); the Windows package also the statically linked mingw-w64 runtime and LLVM compiler-rt builtins (their notices are in its `licenses\`).

Su-25 Stormovik is (C) Electronic Arts. This project ships none of its game files (archives, executable, art, sound or text) and is not affiliated with EA; you need your own copy of the original game to play.
