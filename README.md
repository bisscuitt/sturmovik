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
