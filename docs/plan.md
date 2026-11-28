# Plan

The approach is a faithful reimplementation that uses the disassembly as its reference, not a byte-matching decompile.
The new engine is C17 + SDL3. It renders the original 320×200, 256-colour look by default and loads data from the user's original files.

## Phase 0: Setup ✅
- git repo, `.gitignore` excludes EA data
- headless/silent DOSBox harness (`tools/dosbox-headless.sh`) for reference captures
- Ghidra 11.0.3 headless pipeline

## Phase 1: Asset tools ✅
- [x] EALIB + LZSS (`docs/formats/ealib.md`)
- [x] EXEPACK unpack (`SU25_UNP.EXE`: 2247 relocs, entry 0000:0018 = MSC crt0, DGROUP = 0x31d7)
- [x] PXPK pictures → PNG (`tools/pxpk.py`, all 51, 3 colour depths)
- [x] PNT models → OBJ + preview (`tools/pnt.py`, 106 models; faces+BSP live in the EXE)
- [x] fonts (`tools/fnt.py`), cockpit masks (`tools/msk.py`); `frg-*.bin` unused by the game
- [x] worlds `*.w` + missions `*.S` (`tools/world.py`, `tools/mission.py`; .S = placement stream + native x86 hook blob), `scenario.bin`
- [~] `su25.fmd` (live flight-model state block) / `su25.fme` (16 curves): loaders found, fields mostly unknown
- [ ] music `*.SNG` + `ADLDRIVE.DRV` (play via OPL emulation)

## Phase 2: Analysis ✅ (first pass)
- [x] import + auto-analysis: 1002 functions, about 160 KB code
- [x] DS=DGROUP pinned, 804 strings, near-call fixups for the 64K-straddling segs (`tools/ghidra/*.py`)
- [x] runtime separated (only seg 1000 is MSC; most low-level code is EA's asm library); 747 functions + 215 globals named (`docs/re/names.tsv`)
- [x] subsystem map → `docs/re/subsystems.md` (renderer 1ec0:3e5a, flight model 34b6:1005, game_main loop order, sound driver ABI, 256 Hz timer, copy protection + `tools/patch_protection.py`)
- [ ] still open: flight-model internals, AI (1068:472a/51e0/6d20), mission hook semantics, .sng format

## Phase 3: Engine (`src/`, C17 + SDL3), started
Done: EALIB/LZSS, PXPK pictures, DeluxeFont text, 8-bit framebuffer + palette, headless screenshot mode, copy-protection screen (**pixel-identical** to DOSBox, `tools/shotdiff.sh`).
Front end (`src/gfx.c`, `text.c`, `input.c`, `rng.c`, `career.c`, `mission.c`, `frontend.c`), all **0 px** against DOSBox
(`tools/frontend_regress.sh`, 24 cases):
- [x] shared UI layer: fills/dither, transparent/opaque blits, bevel popups, prop + 4x6 text, word wrap + paging,
  report template engine (codes 0..0x14), `edit_text_line`, `popup_ask_key`, `draw_rank_and_medals`
- [x] su25.cfg + pilot records (`$XDG_CONFIG_HOME/sturmovik/su25.cfg`, `--cfg`; falls back to reading `<data>/su25.cfg`)
- [x] roster, Pravda, mission select, briefing pages, campaign map, weapons loadout; `--screen frontend` chains them
  like `game_main` (title animation 2c44 not ported; copy protection is `--screen protect`)
- [x] headless testing: `--keys` (scripted DOS key codes; the frame shown when they run out is saved to `--shot`)
  and `--picks` (results of the game's RNG calls, to reproduce a capture)
- [ ] debrief/medal/funeral/brag screens (report engine and `draw_rank_and_medals(0)` are in place, untested)
- [ ] briefing text comes from a static parse of the overlay's entry 0; waypoints/place names from a simplified
  placement pass (`src/mission.c`) that the real mission loader should replace

3D renderer (`feature/renderer`): `src/exe.c` (EXEPACK unpack of the user's SU25.EXE), `fixmath.c`, `model.c` (PNT + EXE faces/trees via descriptors), `world.c` (.w/.S placement, RNG, 0x85 population), `render.c` (render_view: camera, frustum, grid, LOD, sort, horizon), `render_obj.c` (draw_object: shift-table/CSD vertex transform, side cache, draw tree, clip, primitives), `raster.c` (2D primitives, emulator-verified byte-identical to the original), `view.c` (`sturmovik --view`: headless `--shot` or fly-cam).
- Outside views of the RECON airbase match DOSBox structurally (same objects, colours, draw order, horizon, stars); differences are a few pixels on edges plus a handful of far ground objects (see subsystems.md §4 "Renderer details" and the open list below).
- Open: far forests/rivers crossing a side plane differ from the original (clipper arithmetic being ported exactly); control tower position; type-4 far callbacks (RUNWAY lights?, EXPLOSIO); pre-draw hooks (SU25/HOKUM/KC135/BRDM parts) and rotating parts (0x07 nodes); the image cache; the per-frame time-slicing (a still frame equals the stride-1 frame).
1. platform: window, 8-bit framebuffer + palette, input, timer, OPL audio
2. assets: C ports of the Python decoders
3. UI/career: roster, briefings, Pravda/medal/funeral screens
4. 3D software renderer, compared screenshot-by-screenshot with DOSBox
5. flight model → weapons/damage → AI → mission scripts

## Phase 4: Modern extras
Higher resolution and widescreen via an optional GL renderer, remappable controls, analogue sticks, readable save files.

## Notes
- The copy protection is a manual word lookup. Answers are in `strings2.bin` (English word + transliterated Russian in the Cyrillic font's encoding), e.g. ЭКИПАЖА = "cockpit".

## Hand-off: front end → gameplay/renderer
- **Map positions.** Positions are file units <<8. The map uses pos>>16: x = (x>>16)*211/1031 + {3,98,61}[year] - 4, y = 0xb6 - (z>>16)*183/1031.
- **Random locations.** "Random unused location of type t" = random(count of unused locations of that type), counted in table order. A slot's place name is that location's name byte (DS:e3d0[slot], template code `05 nn`). The landing waypoint is listed last.
- **`src/mission.c`** is a simplified placement pass. Replace it with a port of the real loader 1068:81d2. The briefing and map only need the waypoint list, slot place names, variant and briefing text.
- **Briefing text** is extracted statically from overlay entry 0 (a `rep movsb` of one of N texts). Once the 8086 overlay interpreter exists, run entry 0 there instead.
- **Loadout.** `apply_loadout` is a stub. It must copy the 5-byte entries from the per-hardpoint tables at DS:3138 into the stores at DS:e1ab/e1c3/e219 (weapon ids in `g_career.p.hardpoints[]`). Each empty hardpoint (weapon 12) adds 500 to DS:2c82, probably fuel.
- **Hand-off point.** `frontend_run()` in `src/frontend.c` prints "ready to fly" after the loadout; mission_init and the flight loop go there. Esc in briefing/loadout already returns to mission select.
- **Regression.** Run `tools/frontend_regress.sh` after any front-end change (24 cases, all 0 px).
